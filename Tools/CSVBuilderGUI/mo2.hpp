#pragma once

// ============================================================================
// Mod Organizer 2 support for the CSV Builder.
//
// Inside the game MO2's USVFS already presents a single virtual Data folder,
// so the DLL needs nothing special. The CSV Builder runs outside the game and
// therefore resolves an MO2 instance itself, the way MO2 does (resolution
// ported from Multiplexer Renewed's GameInstall):
//   * instance:  %LOCALAPPDATA%\ModOrganizer\<name>\ModOrganizer.ini, or a
//                portable folder containing ModOrganizer.ini
//   * paths:     [General] gamePath, selected_profile; [Settings]
//                base_directory, mod_directory, overwrite_directory,
//                profiles_directory (%BASE_DIR% and @ByteArray(...) decoded)
//   * profile:   modlist.txt (first line = highest priority, +enabled,
//                -disabled, *unmanaged), plugins.txt, settings.ini
//                LocalSettings (profile-specific INIs)
//   * Data:      overwrite, then enabled mods highest priority first, then
//                the game's real Data folder
// ============================================================================

#include <filesystem>
#include <string>
#include <vector>

namespace mo2
{
    struct Instance
    {
        std::filesystem::path dir;     // folder that holds ModOrganizer.ini
        std::string name;              // display name
        bool portable = false;
    };

    struct Setup
    {
        std::filesystem::path instanceDir;
        std::filesystem::path gamePath;
        std::filesystem::path modsPath;
        std::filesystem::path overwritePath;
        std::filesystem::path profilesPath;
        std::vector<std::string> profiles;
        std::string selectedProfile;
    };

    struct Mod
    {
        std::string name;
        bool enabled = false;
    };

    // Global instances for Fallout 4 (not Fallout 4 VR).
    std::vector<Instance> FindInstances(const std::filesystem::path& localAppData);

    // Read an instance (folder or ModOrganizer.ini path). Returns an error message or "".
    std::string Load(const std::filesystem::path& instanceDirOrIni, Setup& out);

    // Mods of a profile, highest priority first (unmanaged and separators skipped).
    std::vector<Mod> ReadModList(const Setup& setup, const std::string& profile);

    // Data folders in priority order: overwrite, enabled mods (highest first), game Data.
    std::vector<std::filesystem::path> DataRoots(const Setup& setup, const std::string& profile);

    std::filesystem::path PluginsTxt(const Setup& setup, const std::string& profile);

    // Folder whose Fallout4.ini / Fallout4Custom.ini the game uses for this
    // profile: the profile itself when it has LocalSettings, otherwise empty
    // (meaning Documents\My Games\Fallout4).
    std::filesystem::path ProfileIniDir(const Setup& setup, const std::string& profile);

    // "@ByteArray(C:\\\\Games)" -> "C:\\Games" (exposed for tests).
    std::string DecodeValue(std::string value);
}
