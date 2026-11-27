# aSWMultiplexer tests

`run_tests.sh` builds and runs three suites on Linux (g++, zlib, AddressSanitizer/UBSan).
`linux_stub/windows.h` is a minimal Win32 shim so the shared core compiles on Linux;
the game folder and `%LOCALAPPDATA%` come from `TEST_GAME_EXE` / `TEST_LOCALAPPDATA`.

| Suite | Covers |
|---|---|
| `test_pipeline.cpp` | load order (masters first, light slots, CC), CSV parsing, slot.cfg, scanner (GRUPs, compression, ESL flag, owned vs override, LVLO), auto-routing, legacy FormID redirect table, x64 prologue decoder |
| `test_compiler.cpp` | launch-time compiler on a small load order (incl. COBJ with a condition and OMOD data, pool packing, light plugins, the per-type archive limit): what compiles and why the rest stays (master of a plugin that stays, VMAD, unsupported groups, winner change), FormID and reference rewriting (KWDA, DNAM, OBTS, LVLO), ESL sources, override folding, served plugins.txt, archive list, cache fingerprint, stable FormIDs across rebuilds |
| `test_setup.cpp` | setup flag lifecycle: runtime setup, nothing-to-do, reverted plugins.txt, mod-list change, version bump, protecting a compiled plugin, long archive list, Restore |
| `test_builder.cpp` | CSV Builder engine: MO2 instance discovery and paths, modlist priority (higher mod's copy wins, disabled mods ignored), profile-local INIs (archive list budget), CSV/slot.cfg/INI/protected list writing |

With MinGW (`x86_64-w64-mingw32-g++-posix`) it also builds `aSWMultiplexer.dll`,
`csvbuilder_gui.exe` and `Fallout4.exe` from `win_host.cpp`.

`win_host.cpp` is a stand-in for the game for a manual check on Windows: put it as
`Fallout4.exe` in a folder with `Data\` (plugins + `Dummy_*.esp` + `F4SE\Plugins\aSWMultiplexer.dll`)
and `AppData\Fallout4\plugins.txt`, run it, and it prints what the game would read through its own
imports: the compiled dummy plugin, the served plugins.txt, and the archive-list supply (it keeps a
stand-in for the game's `sResourceArchiveList2` setting object and prints its length before and after
the first `.ba2` is opened - with a setup whose list is longer than 1,023 characters the length grows to
the full list, and goes back at "game data ready").
