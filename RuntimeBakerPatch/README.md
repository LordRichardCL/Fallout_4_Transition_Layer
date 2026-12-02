# RuntimeBaker over-limit patch

A personal patch for [RuntimeBaker](https://github.com/1001Bits/RuntimeBaker) 1.0.0 (upstream commit `850d30f`, MIT). It lets the
scanner and the offline baker work on a load order with **more than 254 full plugins** (or more than 4096 light plugins). Unpatched,
RuntimeBaker refuses such an order. With the patch it scans and bakes the order but **warns every time** that Fallout 4 cannot load
it as it is.

It is meant for the aSWMultiplexer workflow: bake previs and precombines on the full pre-multiplex order, then let the Multiplexer
fold the item mods back under the limit.

## Apply

```bash
git clone https://github.com/1001Bits/RuntimeBaker
cd RuntimeBaker
git checkout 850d30f
git apply /path/to/runtimebaker-over-limit.patch     # or: git am runtimebaker-over-limit.patch
```

Then build as upstream describes (CMake + MSVC, Windows only).

## What changes

| Where | Before | After |
|---|---|---|
| `scan/src/LoadOrder.*` `FormMap::Assign` | Fails: "more than 254 full plugins" | Succeeds. The plugins that don't fit are put **over the limit** and named in a warning |
| `scan/src/Scan.cpp` | — | When there are too many full plugins, each plugin is checked for top-level `CELL`/`WRLD` groups. Plugins with no world data (weapons, armor, keywords, leveled lists: the Multiplexer's categories) go over the limit first, latest first. Plugins with world data, and their masters, keep real slots |
| Scanner warnings / `scan.json` | — | A loud `OVER THE FALLOUT 4 PLUGIN LIMIT` warning, a list of the over-limit plugins, and `"slot":"over-limit"` for each of them |
| Offline baker, window | — | Clicking **Bake** shows a Yes/No warning. The default button is No |
| Offline baker, console | — | Prints the warning and asks `[y/N]`. Pass `--no-limit-prompt` to skip the prompt in scripts. The warning is still printed |
| Pipeline log | — | A `Warn`-level log line when the order read from plugins.txt is over the limit |
| `ScanCache.h` `kResultSchema` | 2 | 3. Cached scan results are rebuilt once |

### How over-limit plugins are handled

Form IDs are 32-bit and the top byte is the load-order slot (`00`–`FD` full, `FE` light), so a 255th full plugin has no slot to use.
The patch gives over-limit plugins the `FF` byte, the engine's runtime-form space, which no plugin uses:

- **Overrides still count.** If an over-limit plugin edits a vanilla or earlier record, the edit keeps the owner's ID, so the scanner
  still sees it.
- **New forms are set aside.** Records an over-limit plugin adds get `FF` IDs, which belong to no plugin. For item mods this has no
  effect on previs or precombines.
- **New cells aren't planned.** A cell first added by an over-limit plugin is skipped, as a cell with an unknown owner already is.

## Caveats

- **Over-limit plugins with world data.** This only happens if more than 254 full plugins contain cells or worldspaces, or are
  masters of plugins that do. The extra warning names those plugins. Their new references all share `FF`, so references from two such
  plugins can collide and give wrong results in those cells. ESL-flag them or keep them under the limit.
- **Slots follow the patched order.** Plugins after an over-limit plugin move up a slot, which roughly matches the order once the
  Multiplexer has disabled the folded plugins. If your final in-game order differs (for example, the 20 dummy ESPs sit somewhere
  else), RuntimeBaker sees a different load order in game and may bake again. That is upstream behaviour, not something this patch
  changes.
- **Not tested on Windows.** The slot logic was compiled and unit-tested on Linux with stubbed Windows headers. The rest has not been
  compiled with MSVC here. `scan/tests/ScanSelfTest.cpp` has new tests for the over-limit cases.
- **For your own use.** The game itself still cannot load more than 254 full plugins. This patch only lets the bake tools work on such
  an order.
