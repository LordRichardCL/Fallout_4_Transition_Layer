#pragma once

// ============================================================================
// CSV Builder engine (UI-independent, so it is unit-tested on its own).
//
// Runs exactly the routing and compile planning the DLL runs at launch, on
// the user's real setup (Mod Organizer 2 profile or standalone install),
// without writing anything - then lets the user pin that routing (CSV +
// slot.cfg), protect plugins, and see why each plugin stays or compiles.
// ============================================================================

#include <filesystem>
#include <string>
#include <vector>

#include "csv_loader.hpp"
#include "mo2.hpp"
#include "setup.hpp"

namespace builder
{
    enum class InstallKind { ModOrganizer2, Standalone };

    struct Config
    {
        InstallKind kind = InstallKind::ModOrganizer2;
        std::filesystem::path gamePath;          // standalone (MO2 reads it from the instance)
        std::filesystem::path mo2Instance;       // folder or ModOrganizer.ini
        std::string mo2Profile;
        std::filesystem::path outputDir;         // empty = default for the install kind
        std::filesystem::path localAppData;      // %LOCALAPPDATA%
        std::filesystem::path documentsFallout4; // Documents\My Games\Fallout4
    };

    enum class Status { Compiles, Stays, NotRouted };

    struct Row
    {
        std::string index;          // "0A" or "FE:003"
        std::string plugin;
        std::string category;
        std::size_t newRecords = 0;
        std::size_t overrides = 0;
        std::string dummy;
        Status status = Status::NotRouted;
        std::string reason;
        bool isProtected = false;
        bool isLight = false;
    };

    struct Preview
    {
        bool ok = false;
        std::string error;
        std::vector<Row> rows;
        std::vector<CSVSlot> compiledRoutes;     // plugin -> dummy for everything that compiles
        std::size_t activePlugins = 0, fullPlugins = 0, lightPlugins = 0;
        std::size_t compiled = 0, compiledFull = 0, dummiesUsed = 0, dummiesInstalled = 0;
        std::size_t archiveBudget = 0;
        std::filesystem::path outputDir;
        std::filesystem::path pluginsTxt;
        std::vector<std::filesystem::path> dataRoots;
        SetupCheck setup;                        // flag state for this install
        // Plugins the current setup compiled that a new setup would leave in the
        // load order (their records get their old FormIDs back: saves lose them).
        std::vector<std::string> wouldLeave;
    };

    // Where the CSV Builder writes: <overwrite>\F4SE\Plugins\Multiplexer for
    // MO2 (so every profile's game sees it), <game>\Data\F4SE\Plugins\Multiplexer otherwise.
    std::filesystem::path DefaultOutputDir(const Config& cfg, std::string* error = nullptr);

    Preview RunPreview(const Config& cfg);

    // The files a setup reads and writes for this install (MO2: the profile's
    // plugins.txt / loadorder.txt / INIs, compiled dummies into overwrite).
    SetupPaths ResolveSetupPaths(const Config& cfg, std::string& error);

    // Current setup flag + whether a setup is needed (same check the game runs).
    SetupCheck CurrentSetupStatus(const Config& cfg, std::string& error);

    struct ApplyResult
    {
        bool ok = false;
        std::string error;
        SetupOutcome outcome;
    };

    // Perform the setup now (preferred workflow): CSV data, compiled dummy
    // plugins, plugins.txt, loadorder.txt, archive list, setup flag. The game
    // then finds a completed setup and does nothing at launch.
    ApplyResult ApplySetup(const Config& cfg);

    // Undo the setup (plugins re-enabled, dummies and archive list restored).
    std::string RestoreOriginal(const Config& cfg);

    // Add/remove a plugin from protected_plugins.json in the output folder.
    std::string SetProtected(const Preview& preview, const std::string& plugin, bool isProtected);

}
