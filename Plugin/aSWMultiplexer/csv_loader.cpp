#include "pch.h"
#include "csv_loader.hpp"
#include "log.hpp"
#include "utils.hpp"

#include <fstream>
#include <sstream>
#include <algorithm>
#include <cctype>

std::vector<std::string> split_csv_line(const std::string& line)
{
    std::vector<std::string> fields;
    std::string field;
    bool inQuotes = false;

    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];

        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    field.push_back('"'); // escaped quote
                    ++i;
                }
                else {
                    inQuotes = false;
                }
            }
            else {
                field.push_back(c);
            }
            continue;
        }

        if (c == '"') {
            inQuotes = true;
        }
        else if (c == ',') {
            fields.push_back(trim(field));
            field.clear();
        }
        else if (c != '\r' && c != '\n') {
            field.push_back(c);
        }
    }

    fields.push_back(trim(field));
    return fields;
}

// Split a comma-separated list into vector<string>
static std::vector<std::string> split_mod_list(const std::string& mods)
{
    std::vector<std::string> result;
    std::stringstream ss(mods);
    std::string item;

    while (std::getline(ss, item, ',')) {
        item = trim(item);
        if (!item.empty())
            result.push_back(item);
    }

    return result;
}

static int find_column(const std::vector<std::string>& header, const char* name)
{
    for (std::size_t i = 0; i < header.size(); ++i) {
        if (iequals(header[i], name))
            return static_cast<int>(i);
    }
    return -1;
}

bool load_csv_slots(const std::string& path, std::vector<CSVSlot>& out)
{
    out.clear();

    std::ifstream file(path);
    if (!file.is_open()) {
        logf("CSV ERROR: Could not open file '%s'", path.c_str());
        return false;
    }

    std::string line;
    if (!std::getline(file, line)) {
        logf("CSV ERROR: '%s' is empty.", path.c_str());
        return false;
    }

    // BOM is on the header line (the old code looked for it on line 2).
    if (line.size() >= 3 &&
        (unsigned char)line[0] == 0xEF &&
        (unsigned char)line[1] == 0xBB &&
        (unsigned char)line[2] == 0xBF)
    {
        line.erase(0, 3);
    }

    const std::vector<std::string> header = split_csv_line(line);

    int colDummy = find_column(header, "DummySlot");
    int colVirtual = find_column(header, "Virtual_ID");
    int colCategory = find_column(header, "Category");
    int colMods = find_column(header, "Mods");

    // Legacy 3-column format: DummySlot, Virtual_ID, Mods
    if (colDummy < 0 || colVirtual < 0 || colMods < 0) {
        logf("CSV WARNING: Unrecognised header in '%s'; assuming DummySlot,Virtual_ID,[Category,]Mods.",
            path.c_str());
        colDummy = 0;
        colVirtual = 1;
        colCategory = header.size() >= 4 ? 2 : -1;
        colMods = header.size() >= 4 ? 3 : 2;
    }

    const int maxCol = std::max({ colDummy, colVirtual, colCategory, colMods });

    std::size_t lineNum = 1;
    while (std::getline(file, line)) {
        ++lineNum;

        if (trim(line).empty())
            continue;

        const std::vector<std::string> fields = split_csv_line(line);
        if (static_cast<int>(fields.size()) <= maxCol) {
            logf("CSV WARNING: Too few columns on line %zu", lineNum);
            continue;
        }

        CSVSlot slot;
        slot.dummyPlugin = fields[colDummy];
        slot.category = colCategory >= 0 ? fields[colCategory] : std::string();
        slot.sourceMods = split_mod_list(fields[colMods]);

        if (slot.dummyPlugin.empty() || fields[colVirtual].empty() || slot.sourceMods.empty()) {
            logf("CSV WARNING: Empty field on line %zu", lineNum);
            continue;
        }

        try {
            slot.virtualID = static_cast<std::uint32_t>(std::stoul(fields[colVirtual], nullptr, 10));
        }
        catch (...) {
            logf("CSV ERROR: Invalid Virtual_ID '%s' on line %zu", fields[colVirtual].c_str(), lineNum);
            continue;
        }

        out.push_back(std::move(slot));
    }

    logf("CSV: Loaded %zu dummy slot entries from '%s'", out.size(), path.c_str());
    return true;
}

const CSVSlot* find_csv_slot_for_plugin(const std::vector<CSVSlot>& slots, const std::string& pluginName)
{
    for (const auto& slot : slots) {
        for (const auto& mod : slot.sourceMods) {
            if (iequals(mod, pluginName))
                return &slot;
        }
    }
    return nullptr;
}
