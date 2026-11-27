#include "pch.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <zlib.h>

#include "config.hpp"
#include "diagnostics.h"
#include "log.hpp"
#include "mapping.hpp"
#include "records.hpp"
#include "recorddefs.hpp"
#include "scanner.hpp"
#include "utils.hpp"

namespace fs = std::filesystem;

// ============================================================================
// On-disk structures (Fallout 4 plugin format)
//
//   Record header (24 bytes): type, dataSize, flags, formID, vcInfo, version, unk
//   GRUP header   (24 bytes): "GRUP", groupSize (INCLUDES the 24-byte header),
//                             label, groupType, stamp, unk, version, unk
//
// The previous scanner treated every 24-byte header as a plain record and
// skipped "dataSize" bytes. For a GRUP that skips the whole group *plus* 24
// bytes, which desynchronised the stream on the very first top-level group.
// In practice no records were ever found. Groups are now handled explicitly.
// ============================================================================

#pragma pack(push, 1)
struct RecordHeader
{
    std::uint32_t type;
    std::uint32_t dataSize;     // GRUP: total group size incl. header
    std::uint32_t flags;        // GRUP: label
    std::uint32_t formID;       // GRUP: group type
    std::uint32_t vcInfo;
    std::uint16_t version;
    std::uint16_t unknown;
};

struct SubrecordHeader
{
    std::uint32_t type;
    std::uint16_t dataSize;
};
#pragma pack(pop)

static_assert(sizeof(RecordHeader) == 24, "RecordHeader must be 24 bytes");
static_assert(sizeof(SubrecordHeader) == 6, "SubrecordHeader must be 6 bytes");

namespace
{
    constexpr std::uint32_t fourcc(const char (&s)[5])
    {
        return std::uint32_t(std::uint8_t(s[0])) |
               (std::uint32_t(std::uint8_t(s[1])) << 8) |
               (std::uint32_t(std::uint8_t(s[2])) << 16) |
               (std::uint32_t(std::uint8_t(s[3])) << 24);
    }

    constexpr std::uint32_t kTES4 = fourcc("TES4");
    constexpr std::uint32_t kGRUP = fourcc("GRUP");
    constexpr std::uint32_t kMAST = fourcc("MAST");
    constexpr std::uint32_t kEDID = fourcc("EDID");
    constexpr std::uint32_t kXXXX = fourcc("XXXX");
    constexpr std::uint32_t kLVLO = fourcc("LVLO");
    constexpr std::uint32_t kKWDA = fourcc("KWDA");

    constexpr std::uint32_t kKYWD = fourcc("KYWD");
    constexpr std::uint32_t kWEAP = fourcc("WEAP");
    constexpr std::uint32_t kARMO = fourcc("ARMO");
    constexpr std::uint32_t kLVLI = fourcc("LVLI");

    constexpr std::uint32_t kWRLD = fourcc("WRLD");
    constexpr std::uint32_t kCELL = fourcc("CELL");

    constexpr std::uint32_t kRecordFlag_Deleted    = 0x00000020u;
    constexpr std::uint32_t kRecordFlag_Compressed = 0x00040000u;

    // Sanity limit for a single record's data (corrupt-file guard).
    constexpr std::uint32_t kMaxRecordSize = 64u * 1024u * 1024u;

    // Every record type the compiler can compile (recorddefs.cpp).
    bool IsWantedType(std::uint32_t sig)
    {
        return recdefs::IsSupportedType(sig);
    }

    bool read_exact(std::ifstream& in, void* buf, std::size_t len)
    {
        in.read(static_cast<char*>(buf), static_cast<std::streamsize>(len));
        return in.gcount() == static_cast<std::streamsize>(len);
    }

    bool skip_bytes(std::ifstream& in, std::uint64_t count)
    {
        in.seekg(static_cast<std::streamoff>(count), std::ios::cur);
        return static_cast<bool>(in);
    }

    bool inflate_payload(const std::vector<std::uint8_t>& src, std::vector<std::uint8_t>& dst)
    {
        if (src.size() < 4)
            return false;

        std::uint32_t uncompressedSize = 0;
        std::memcpy(&uncompressedSize, src.data(), 4);

        if (uncompressedSize == 0 || uncompressedSize > kMaxRecordSize)
            return false;

        const Bytef* compData = reinterpret_cast<const Bytef*>(src.data() + 4);
        uLong compSize = static_cast<uLong>(src.size() - 4);

        dst.resize(uncompressedSize);
        uLongf destLen = uncompressedSize;

        int zres = uncompress(reinterpret_cast<Bytef*>(dst.data()), &destLen, compData, compSize);
        if (zres != Z_OK)
            return false;

        dst.resize(destLen);
        return true;
    }

    // Iterate the subrecords of a record buffer, handling XXXX size overrides.
    template <class Fn>
    void for_each_subrecord(const std::uint8_t* buffer, std::size_t bufferSize, Fn&& fn)
    {
        std::size_t offset = 0;
        std::uint32_t pendingLargeSize = 0;

        while (offset + sizeof(SubrecordHeader) <= bufferSize)
        {
            SubrecordHeader sh;
            std::memcpy(&sh, buffer + offset, sizeof(sh)); // no unaligned/aliasing reads
            offset += sizeof(SubrecordHeader);

            std::size_t size = sh.dataSize;
            if (pendingLargeSize != 0) {
                size = pendingLargeSize;
                pendingLargeSize = 0;
            }

            if (offset + size > bufferSize)
                break;

            const std::uint8_t* data = buffer + offset;
            offset += size;

            if (sh.type == kXXXX) {
                if (size >= 4)
                    std::memcpy(&pendingLargeSize, data, 4);
                continue;
            }

            fn(sh.type, data, size);
        }
    }

    std::string read_zstring(const std::uint8_t* data, std::size_t size)
    {
        std::size_t len = 0;
        while (len < size && data[len] != 0)
            ++len;
        return std::string(reinterpret_cast<const char*>(data), len);
    }

    void parse_record_payload(std::uint32_t recordType, const std::uint8_t* buffer, std::size_t size, RecordPayload& out)
    {
        for_each_subrecord(buffer, size, [&](std::uint32_t subType, const std::uint8_t* data, std::size_t subSize) {
            if (subType == kEDID) {
                out.editorName = read_zstring(data, subSize);
                return;
            }

            if (recordType == kLVLI && subType == kLVLO && subSize >= 12) {
                // Fallout 4 LVLO layout:
                //   uint16 level, uint16 pad, formid reference, int16 count,
                //   uint8 chanceNone, uint8 pad
                // (The old code read the FormID from offset 0, which is the level.)
                RecordPayload::LvliEntry entry;
                std::memcpy(&entry.level, data + 0, 2);
                std::memcpy(&entry.formID, data + 4, 4);
                std::memcpy(&entry.count, data + 8, 2);
                entry.chanceNone = data[10];
                out.lvliEntries.push_back(entry);
                return;
            }

            if (subType == kKWDA && (subSize % 4) == 0) {
                for (std::size_t i = 0; i < subSize / 4; ++i) {
                    std::uint32_t id = 0;
                    std::memcpy(&id, data + i * 4, 4);
                    out.keywordFormIDs.push_back(id);
                }
            }
        });
    }
} // namespace

// ============================================================================
// PluginHeaderInfo
// ============================================================================

bool PluginHeaderInfo::IsLight(const std::string& fileName) const
{
    return (flags & kTES4Flag_Light) != 0 || iends_with(fileName, ".esl");
}

bool PluginHeaderInfo::IsMaster(const std::string& fileName) const
{
    return (flags & kTES4Flag_Master) != 0 ||
           iends_with(fileName, ".esm") || iends_with(fileName, ".esl");
}

// ============================================================================
// Paths
// ============================================================================

namespace
{
    std::vector<std::pair<std::string, std::string>> s_ba2Index;
    bool s_indexed = false;
}

void ResetScannerCaches()
{
    s_ba2Index.clear();
    s_indexed = false;
}

std::string FourCCToString(std::uint32_t sig)
{
    char s[5] = { char(sig & 0xFF), char((sig >> 8) & 0xFF), char((sig >> 16) & 0xFF), char((sig >> 24) & 0xFF), 0 };
    return s;
}

fs::path find_plugin_path(const std::string& moduleName)
{
    fs::path p = ResolveDataPath(moduleName);

    std::error_code ec;
    if (p.empty() || !fs::is_regular_file(p, ec))
        return {};

    return p;
}

std::vector<std::string> discover_ba2s(const std::string& moduleName)
{
    std::vector<std::string> result;

    // List Data\*.ba2 once per session (lower-case stem, full path). With
    // auto-routing every active plugin is examined, and listing the whole
    // Data folder per plugin was quadratic on large installs.
    if (!s_indexed) {
        s_indexed = true;
        for (const auto& kv : ListDataFolder("")) {
            if (iends_with(kv.first, ".ba2"))
                s_ba2Index.emplace_back(kv.first.substr(0, kv.first.size() - 4), kv.second.string());
        }
    }

    // FO4 loads "<plugin> - Main.ba2", "<plugin> - Textures.ba2", etc.
    // Match "<stem> - *.ba2" exactly so "Foo.esp" does not claim "FooBar - Main.ba2".
    const std::string prefix = to_lower(fs::path(moduleName).stem().string()) + " - ";
    for (const auto& kv : s_ba2Index) {
        if (kv.first.rfind(prefix, 0) == 0)
            result.push_back(kv.second);
    }

    return result;
}

// ============================================================================
// Header
// ============================================================================

bool read_plugin_header(const fs::path& path, PluginHeaderInfo& out)
{
    out = PluginHeaderInfo{};

    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;

    RecordHeader header{};
    if (!read_exact(in, &header, sizeof(header)) || header.type != kTES4)
        return false;

    out.flags = header.flags;

    if (header.dataSize > kMaxRecordSize)
        return false;

    std::vector<std::uint8_t> data(header.dataSize);
    if (!data.empty() && !read_exact(in, data.data(), data.size()))
        return false;

    for_each_subrecord(data.data(), data.size(), [&](std::uint32_t type, const std::uint8_t* sub, std::size_t size) {
        if (type == kMAST)
            out.masters.push_back(read_zstring(sub, size));
    });

    return true;
}

bool scan_plugin_metadata(const std::string& moduleName, ModuleDescriptor& out)
{
    out.name = moduleName;
    out.headerScanned = false;
    out.isESL = false;
    out.isMaster = false;
    out.masters.clear();
    out.ba2Paths.clear();

    fs::path path = find_plugin_path(moduleName);
    if (path.empty())
        return false;

    PluginHeaderInfo info;
    if (!read_plugin_header(path, info))
        return false;

    // NOTE: the ESL flag in Fallout 4 is 0x200. The old code tested 0x2,
    // which is not the light flag, so ESPFE plugins were never detected.
    out.headerFlags = info.flags;
    out.isESL = info.IsLight(moduleName);
    out.isMaster = info.IsMaster(moduleName);
    out.masters = std::move(info.masters);
    out.headerScanned = true;

    // The FE slot is NOT derived here any more. It used to be a hash of the
    // file name, which never matches the slot the engine actually assigns.
    // The real slot comes from the load order resolver (loadorder.cpp).

    out.ba2Paths = discover_ba2s(moduleName);
    return true;
}

// ============================================================================
// Records
// ============================================================================

std::vector<RawRecord> scan_plugin_records(const std::string& moduleName)
{
    ModuleDescriptor tmp;
    tmp.name = moduleName;
    return scan_plugin_records(moduleName, tmp);
}

const std::vector<RawRecord>& scan_plugin_records(const std::string& moduleName, ModuleDescriptor& module)
{
    if (module.recordsScanned)
        return module.records;

    module.recordsScanned = true;
    module.records.clear();
    module.otherGroups.clear();
    module.overrideCount = 0;
    module.compressedCount = 0;

    fs::path path = find_plugin_path(moduleName);
    if (path.empty()) {
        logf("Scanner: '%s' not found in Data folder.", moduleName.c_str());
        return module.records;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in)
        return module.records;

    RecordHeader tes4{};
    if (!read_exact(in, &tes4, sizeof(tes4)) || tes4.type != kTES4) {
        logf("Scanner: '%s' has no TES4 header.", moduleName.c_str());
        return module.records;
    }

    // Parse masters if the metadata pass has not run.
    std::uint32_t masterCount = static_cast<std::uint32_t>(module.masters.size());
    if (!module.headerScanned) {
        std::vector<std::uint8_t> data(tes4.dataSize);
        if (!data.empty() && !read_exact(in, data.data(), data.size()))
            return module.records;

        masterCount = 0;
        for_each_subrecord(data.data(), data.size(), [&](std::uint32_t type, const std::uint8_t*, std::size_t) {
            if (type == kMAST)
                ++masterCount;
        });
    }
    else if (!skip_bytes(in, tes4.dataSize)) {
        return module.records;
    }

    std::vector<std::uint8_t> payload;
    std::vector<std::uint8_t> decompressed;

    auto readRecord = [&](const RecordHeader& rh) -> bool {
        if (rh.dataSize > kMaxRecordSize)
            return false;

        if (!IsWantedType(rh.type)) {
            return skip_bytes(in, rh.dataSize);
        }
        // A deleted NEW record simply does not exist; a deleted OVERRIDE
        // deletes a master's record and is kept (the compiler carries it).
        if ((rh.flags & kRecordFlag_Deleted) && (rh.formID >> 24) >= masterCount) {
            return skip_bytes(in, rh.dataSize);
        }

        payload.resize(rh.dataSize);
        if (!payload.empty() && !read_exact(in, payload.data(), payload.size()))
            return false;

        RawRecord rec;
        rec.fileFormID = rh.formID;
        rec.localFormID = rh.formID & 0x00FFFFFFu;
        rec.type = rh.type;
        rec.flags = rh.flags;
        rec.isOwned = (rh.formID >> 24) >= masterCount;
        rec.vcInfo = rh.vcInfo;
        rec.formVersion = rh.version;
        rec.unknown = rh.unknown;

        if (rh.flags & kRecordFlag_Compressed) {
            rec.wasCompressed = true;
            ++module.compressedCount;
            if (!inflate_payload(payload, decompressed)) {
                logf("Scanner: failed to inflate record %08X in '%s'.", rh.formID, moduleName.c_str());
                return true; // skip this record, keep scanning
            }
            parse_record_payload(rh.type, decompressed.data(), decompressed.size(), rec.payload);
            rec.data = decompressed;
        }
        else {
            parse_record_payload(rh.type, payload.data(), payload.size(), rec.payload);
            rec.data = payload;
        }

        if (!rec.isOwned)
            ++module.overrideCount;

        module.records.push_back(std::move(rec));
        return true;
    };

    // Top-level loop: everything after TES4 is a sequence of top-level GRUPs.
    while (true)
    {
        RecordHeader gh{};
        if (!read_exact(in, &gh, sizeof(gh)))
            break; // EOF

        if (gh.type != kGRUP) {
            // Stray top-level record (non-standard); skip it.
            if (gh.dataSize > kMaxRecordSize || !skip_bytes(in, gh.dataSize))
                break;
            continue;
        }

        if (gh.dataSize < sizeof(RecordHeader)) {
            logf("Scanner: corrupt GRUP size in '%s'; stopping scan.", moduleName.c_str());
            break;
        }

        const std::uint32_t label = gh.flags;
        const std::uint32_t groupType = gh.formID;
        const std::uint64_t contentSize = std::uint64_t(gh.dataSize) - sizeof(RecordHeader);

        if (groupType == 0 && (label == kWRLD || label == kCELL)) {
            if (contentSize > 0)
                module.containsWorldspace = true;
            if (!skip_bytes(in, contentSize))
                break;
            continue;
        }

        if (groupType != 0 || !IsWantedType(label)) {
            if (groupType == 0 && contentSize > 0)
                module.otherGroups.push_back(label);
            if (!skip_bytes(in, contentSize))
                break;
            continue;
        }

        // Walk the records of a wanted top-level group.
        const std::streampos groupEnd = in.tellg() + static_cast<std::streamoff>(contentSize);
        bool ok = true;

        while (ok && in.tellg() < groupEnd)
        {
            RecordHeader rh{};
            if (!read_exact(in, &rh, sizeof(rh))) {
                ok = false;
                break;
            }

            if (rh.type == kGRUP) {
                // KYWD/WEAP/ARMO/LVLI groups have no sub-groups; skip defensively.
                if (rh.dataSize < sizeof(RecordHeader) ||
                    !skip_bytes(in, std::uint64_t(rh.dataSize) - sizeof(RecordHeader)))
                    ok = false;
                continue;
            }

            ok = readRecord(rh);
        }

        if (!ok) {
            logf("Scanner: read error inside group in '%s'; stopping scan.", moduleName.c_str());
            break;
        }

        in.seekg(groupEnd); // resynchronise on the group boundary
        if (!in)
            break;
    }

    if (g_debugLogging) {
        logf("Scanner: '%s' -> %zu records (%zu owned, %zu overrides, %zu compressed)%s",
            moduleName.c_str(),
            module.records.size(),
            module.records.size() - module.overrideCount,
            module.overrideCount,
            module.compressedCount,
            module.containsWorldspace ? ", WORLDSPACE" : "");
    }

    return module.records;
}
