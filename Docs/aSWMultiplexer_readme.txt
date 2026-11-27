⭐ aSWMultiplexer – Automated Slot & Weapon Multiplexer (F4SE Plugin)
Version: 1.3.0
Author: Romewolf
Requirements: Fallout 4 (Old‑Gen) + F4SE

📘 Overview
aSWMultiplexer is an advanced F4SE plugin that automatically scans your Fallout 4 load order, extracts supported records, and remaps them into category‑specific dummy ESP plugins for multiplexer‑based workflows.
It is designed for:
- Mod authors
- Patch creators
- Large modlist maintainers
- Advanced users who want automated record extraction and mapping
The plugin runs silently and safely, requiring no user interaction unless you choose to customize it via the included multiplexer.ini.

⚙ How it works (1.3.0)
aSWMultiplexer is the RUNTIME alternative to Fallout 4 Multiplexer Renewed.
It supports two ways of setting up, with the same result:

1. CSV Builder (preferred)
   Run Tools\csvbuilder_gui.exe, Scan, then "Apply setup". Everything is
   prepared before the game starts, and the game finds a completed setup
   and does nothing at launch.

2. Runtime fallback (plug and play)
   Just install the mod and start the game. During startup the plugin looks
   for a completed setup; if there is none it performs the setup itself and
   then lets the game continue.

A setup:
  - routes each plugin to a Dummy_*.esp of its category and writes the CSV
    data (loadorder_mapped_filtered_clean.csv, slot.cfg);
  - compiles every plugin that can be reproduced exactly into the Dummy
    plugins (new records get new FormIDs, kept stable in FormMap.tsv;
    overrides keep theirs; references are rewritten);
  - updates plugins.txt (compiled plugins off, used Dummy plugins on, at the
    end) and loadorder.txt;
  - adds the compiled plugins' BA2 archives to sResourceArchiveList2 in
    Fallout4Custom.ini so their assets still load;
  - records the result in setup_state.ini.

📈 What can be compiled
Record types (50, layouts ported from Multiplexer Renewed / xEdit):
  Items:        WEAP AMMO OMOD ARMO ARMA OTFT MISC CMPO COBJ KEYM BOOK NOTE
                ALCH INGR FLST INNR EQUP ZOOM AMDL
  Lists:        LVLI LVLN LVSP KYWD
  Effects:      MGEF ENCH SPEL DUAL AVIF
  World/art:    STAT SCOL MSTT ACTI LIGH FLOR TREE CONT TXST MSWP MATO ARTO
                PROJ EXPL IPCT IPDS DMGT
  Other:        GLOB MESG SOUN KSSM LCRT TRNS EYES AORU LSCR
Including object templates, object-mod data, crafting conditions (with
xEdit's full condition-function table) and book data.

A plugin stays in your load order untouched - with the reason shown in the
CSV Builder and Multiplexer_Status.txt - when it:
  - contains other record types (quests, NPCs, dialogue, cells, perks,
    packages, scripts on records...), unknown subrecords or owner data;
  - is localized, or named by an MCM config or an F4SE DLL;
  - is a master of a plugin that stays;
  - would change which plugin wins a record if compiled;
  - is light (ESL): it uses no full slot (bCompileLightPlugins=1 to include);
  - is the only full plugin for its dummy (nothing would be freed);
  - would need more archives than the engine accepts (see below).

📦 Packing
All dummy plugins form one pool. Compiled plugins fill the first dummy until
its 254-master or FormID limit is reached - usually one dummy holds
everything, so N compiled plugins free N-1 slots. A plugin compiled before
goes back into the same dummy, so its FormIDs never change.

🗃 Archives
Compiled plugins no longer load their own BA2s, so setup adds them to
sResourceArchiveList2. The game only reads 1,023 characters of that line;
the plugin supplies the rest at runtime (bExtendArchiveList=1, start the
game through F4SE). Over 256 archives of one type need BSA Limit Expander;
without it setup stops before the limit. If Multiplexer Renewed's
MultiplexerArchiveLoader.dll is installed it is used instead.

⚠ Running playthroughs: if a later setup has to switch a compiled plugin back
on (for example a new patch uses it as a master), its records get their
original FormIDs back and saves made before lose them. The CSV Builder asks
first; the runtime records it in Multiplexer_Status.txt.

🚩 Setup flag (setup_state.ini)
Kept in Data\F4SE\Plugins\Multiplexer (MO2: the overwrite folder). It holds
a setup VERSION, the method (CSV Builder / Runtime), the date, a fingerprint
of the mod list, and what was compiled and installed. At each launch:
  - completed, current version, mod list unchanged, files in place
        -> the plugin does nothing;
  - not done / made by an older version / mod list changed / plugins.txt
    reverted by a mod manager -> the setup runs again (bAutoSetup=1);
  - restored with the CSV Builder -> nothing happens until you Apply again.
Future updates raise the setup version, so existing setups are rebuilt
automatically without rerunning the CSV Builder.

Backups of plugins.txt, loadorder.txt and Fallout4Custom.ini are kept in
Multiplexer\Backup. "Restore original" in the CSV Builder undoes everything.

⚠ Saves: compiled records have new FormIDs. Start a NEW GAME after the first
setup and keep FormMap.tsv (it keeps FormIDs stable when you add mods later).

🗂 Mod Organizer 2
The CSV Builder sets up the selected MO2 profile directly: the profile's
plugins.txt and loadorder.txt, its own INIs if the profile uses them, and the
compiled Dummy plugins in the overwrite folder (they win over the mod's empty
copies, the mod itself is never changed). Close MO2 before Apply setup.
In game, MO2's virtual Data folder is used. If MO2 writes its own plugin list
back over plugins.txt, the plugin notices at the next launch and repairs it.

🖥 CSV Builder (GUI)
Tools\csvbuilder_gui.exe shows, BEFORE you start the game, exactly what the
plugin will do with your setup:
- Mod Organizer 2: pick the instance (global ones are found automatically,
  portable ones with Browse…) and the profile; the tool resolves mods,
  overwrite, profile plugins.txt and profile-specific INIs like MO2 does.
- Standalone / Vortex / manual: the Fallout 4 folder is detected from the
  registry or your Steam libraries.
- Every plugin with its load index, category, new/override record counts, the
  Dummy plugin it goes to, and "Compiled by setup" or why it stays.
- Tick a plugin to protect it (protected_plugins.json).
- "Apply setup" performs the setup now; "Restore original" undoes it.
- The status line shows the setup flag: who set up, when, which version, and
  whether the game will do anything at the next launch.

🧱 Base Collection Requirement (StoryWealth)
aSWMultiplexer is designed to operate on top of a stable base collection, such as StoryWealth.
StoryWealth provides:
- A stable worldspace
- Predictable masters
- A consistent load order
- A safe foundation for runtime rewrite
The Multiplexer does not modify or replace the base collection.
Instead, it layers additional mods on top of it, safely and dynamically.
Plugins containing worldspace records are automatically skipped to ensure the base collection remains stable.

🧩 Dummy Plugin Architecture (5 ESPs per Category)
aSWMultiplexer distributes extracted records into five dummy ESP plugins per category, allowing the system to scale safely across large modlists.
These dummy plugins are included in:
Tools\Dummy Plugins\


IMPORTANT: Users must copy these dummy ESPs into their Data folder:
Fallout 4\Data\


The Multiplexer will not function correctly unless these dummy plugins are present and active.

📦 Full Dummy Plugin List
🔫 Weapons (5 ESPs)
Dummy_Weapons_01.esp
Dummy_Weapons_02.esp
Dummy_Weapons_03.esp
Dummy_Weapons_04.esp
Dummy_Weapons_05.esp


🛡 Armor (5 ESPs)
Dummy_Armor_01.esp
Dummy_Armor_02.esp
Dummy_Armor_03.esp
Dummy_Armor_04.esp
Dummy_Armor_05.esp


🧩 Keywords (5 ESPs)
Dummy_Keywords_01.esp
Dummy_Keywords_02.esp
Dummy_Keywords_03.esp
Dummy_Keywords_04.esp
Dummy_Keywords_05.esp


📦 Leveled Lists (5 ESPs)
Dummy_LeveledLists_01.esp
Dummy_LeveledLists_02.esp
Dummy_LeveledLists_03.esp
Dummy_LeveledLists_04.esp
Dummy_LeveledLists_05.esp


This structure ensures:
- High capacity
- Predictable routing
- Clean category separation
- Safe FormID spacing
- Future‑proof scalability

🧠 Should Dummy Plugins Be ESL‑Flagged?
✔ Recommended: Do NOT ESL‑flag dummy plugins
Reasons:
- ESL plugins use compact FormIDs (0x000–0xFFF)
Dummy plugins need the full 0x000000–0xFFFFFF range for large modlists.
- ESL plugins occupy FE slots
This complicates runtime rewrite and increases collision risk.
- The Plugin already handles ESL mods correctly
ESL FormIDs are rewritten into dummy ESPs — this only works cleanly if the dummy plugins are not ESL.
- ESL‑flagged dummy plugins would drastically reduce capacity
Only ~4096 compact IDs per plugin.
- ESP dummy plugins are stable and predictable
They behave consistently across all mod managers.
⭐ Final Recommendation:
Keep dummy plugins as ESPs.
This gives maximum stability, capacity, and compatibility.

🚀 Features
• Automatic scanning of all loaded plugins
• Extracts WEAP, ARMO, KYWD, LVLI
• Full zlib support (compressed records)
• Full ESL support
• Worldspace‑safe scanning
• CSV‑driven dummy plugin routing
• Runtime FormID rewrite system
• Whitelist support
• SkippedModules.txt generation
• Lightweight, safe, and fast

📦 Installation
Simple install (recommended):
- Install F4SE (Fallout 4 1.10.163).
- Install this mod with your mod manager (or extract it into Fallout 4\Data).
- Enable the Dummy_*.esp plugins.
- Start the game through F4SE. That's it: the plugin works out the routing
  from your load order at every launch. No csvbuilder run, nothing to
  regenerate after you add or remove mods.
- Open Data\F4SE\Plugins\Multiplexer\Multiplexer_Status.txt to see what it
  did and whether anything still needs your attention.

Manual / legacy steps (only needed for bAutoRoute=0 or a manual install):
- Extract this mod’s ZIP archive into your Fallout 4 directory.
Your folder structure should look like:
Fallout 4/
└─ Data/
   └─ F4SE/
      └─ Plugins/
         ├─ aSWMultiplexer.dll
         └─ Multiplexer/
             ├─ multiplexer.ini                       (optional, defaults are safe)
             ├─ protected_plugins.json                (optional)
             ├─ loadorder_mapped_filtered_clean.csv   (optional, bAutoRoute=0 only)
             └─ slot.cfg                              (optional, bAutoRoute=0 only)
└─ Tools/
   └─ Dummy Plugins/
       ├─ Dummy_Weapons_01.esp
       ├─ Dummy_Weapons_02.esp
       ├─ ...
       └─ Dummy_LeveledLists_05.esp


3. Copy all dummy ESPs from:
Tools\Dummy Plugins\


…into:
Fallout 4\Data\


- Launch the game using f4se_loader.exe.

⚙ Configuration (multiplexer.ini)
Located at:
Data\F4SE\Plugins\Multiplexer\multiplexer.ini


Default contents:
[General]
bEnableDebugLogging=0
bEnableESLDebug=0
bShowConsole=0
bScanOnStartup=1
bEnableRuntimeRewrite=1
bWriteSkippedModules=1
bAutoRoute=1
sCSVPath=
bEnableExperimentalFeatures=0

[Hooks]
uLookupFormByIDRVA=          ; required for runtime rewrite, see multiplexer.ini
bEnableAliasHooks=0
uLookupModByNameRVA=
uGetLoadedModIndexRVA=

The plugin only runs on Fallout 4 1.10.163 (Old-Gen) and refuses to load
on any other runtime, because hook addresses are version specific.



🧪 CSV Builder Tool (csvbuilder.exe) - optional since 1.2.0
Only needed to pin a hand-made routing (set bAutoRoute=0).
Located in:
Tools\csvbuilder.exe


Outputs to:
Data\F4SE\Plugins\Multiplexer\output\



📄 Logging
All logs are written to:
Data\F4SE\Plugins\Multiplexer\Multiplexer.log

Additional reports in the same folder:
diagnostics.txt, SkippedModules.txt



🗑 Uninstallation
Delete:
Data\F4SE\Plugins\aSWMultiplexer.dll
Data\F4SE\Plugins\Multiplexer\   (whole folder)
Tools\csvbuilder.exe


This plugin does not modify saves or game data.

🔧 Compatibility
• Fully compatible with ESP, ESM, and ESL plugins
• Correctly handles compact FormIDs and FE‑range references
• Safe to add or remove at any time
• Works with MO2, Vortex, and manual installs

⚠ Known Issues
• Some plugins may contain malformed or unusual subrecords
• Runtime indices / FE slots are resolved from plugins.txt + Fallout4.ccc at
  startup (the engine's own load order is not built yet when F4SE plugins load)
• Record injection into the dummy plugins is still a logging stub; until it is
  implemented, lookups fall back to the original FormID
• Worldspace‑containing plugins are skipped by design

🧭 Future Plans
• Expanded record type support
• Automatic dummy plugin generation
• Optional JSON export
• Multiplexer profile system
• Advanced CSV builder automation

📜 Permissions
You may use this plugin in your own mods, patches, or tools.
Credit is appreciated and required.
