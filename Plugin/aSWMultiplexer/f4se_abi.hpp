#pragma once

// ============================================================================
// The small part of the F4SE plugin interface this plugin uses, declared here
// so the build needs no F4SE source tree (same approach as the Multiplexer
// Renewed Diagnostic Recorder / Archive Loader). Layouts follow F4SE's
// PluginAPI.h (0.6.23 Old Gen; F4SEPluginVersionData from 0.7.x Next Gen).
// ============================================================================

#include <cstdint>

namespace f4se_abi
{
    using PluginHandle = std::uint32_t;
    constexpr PluginHandle kPluginHandleInvalid = 0xFFFFFFFF;

    enum : std::uint32_t {
        kInterfaceInvalid = 0,
        kInterfaceMessaging = 1,
    };

    // F4SE packs versions as major << 24 | minor << 16 | build << 4 | sub.
    constexpr std::uint32_t packVersion(std::uint32_t major, std::uint32_t minor, std::uint32_t build, std::uint32_t sub = 0)
    {
        return ((major & 0xFF) << 24) | ((minor & 0xFF) << 16) | ((build & 0xFFF) << 4) | (sub & 0xF);
    }

    constexpr std::uint32_t kRuntime_1_10_163 = packVersion(1, 10, 163, 0);

    struct PluginInfo {
        enum : std::uint32_t { kInfoVersion = 1 };
        std::uint32_t infoVersion;
        const char* name;
        std::uint32_t version;
    };

    struct F4SEInterface {
        std::uint32_t f4seVersion;
        std::uint32_t runtimeVersion;
        std::uint32_t editorVersion;
        std::uint32_t isEditor;
        void* (*QueryInterface)(std::uint32_t id);
        PluginHandle (*GetPluginHandle)();
        std::uint32_t (*GetReleaseIndex)();
    };

    struct F4SEMessagingInterface {
        struct Message {
            const char* sender;
            std::uint32_t type;
            std::uint32_t dataLen;
            void* data;
        };
        using EventCallback = void (*)(Message* msg);

        enum : std::uint32_t {
            kPostLoad = 0,
            kPostPostLoad = 1,
            kPreLoadGame = 2,
            kPostLoadGame = 3,
            kPreSaveGame = 4,
            kPostSaveGame = 5,
            kDeleteGame = 6,
            kInputLoaded = 7,
            kNewGame = 8,
            kGameLoaded = 9,
            kGameDataReady = 10, // data: bool, false before the plugins load, true after
        };

        std::uint32_t interfaceVersion;
        bool (*RegisterListener)(PluginHandle listener, const char* sender, EventCallback handler);
        bool (*Dispatch)(PluginHandle sender, std::uint32_t messageType, void* data, std::uint32_t dataLen,
                         const char* receiver);
    };

    // Read by F4SE 0.7.x (Next Gen) from the exported F4SEPlugin_Version symbol.
    // Declaring only 1.10.163 makes Next Gen F4SE decline this DLL with a clear
    // message instead of loading Old Gen code into the wrong executable.
    struct F4SEPluginVersionData {
        enum : std::uint32_t { kVersion = 1 };

        std::uint32_t dataVersion;
        std::uint32_t pluginVersion;
        char name[256];
        char author[256];
        std::uint32_t addressIndependence;
        std::uint32_t structureIndependence;
        std::uint32_t compatibleVersions[16];
        std::uint32_t seVersionRequired;
        std::uint32_t reservedNonBreaking;
        std::uint32_t reservedBreaking;
        std::uint8_t reserved[512];
    };

    static_assert(sizeof(F4SEPluginVersionData) == 4 + 4 + 256 + 256 + 4 + 4 + 64 + 4 + 4 + 4 + 512,
                  "F4SEPluginVersionData must match F4SE's layout");
}
