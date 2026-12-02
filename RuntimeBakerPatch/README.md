# RuntimeBaker over-limit patch

A personal patch for [RuntimeBaker](https://github.com/1001Bits/RuntimeBaker) 1.0.0 (upstream commit `850d30f`, MIT). It lets the
scanner and the offline baker bake previs and precombines for a whole load order, **including more than 254 full plugins** (or
more than 4096 light plugins). It **warns every time** that Fallout 4 cannot load the order as it is.

It is meant for orders that [Fallout 4 Multiplexer Renewed](https://github.com/LordRichardCL/Fallout_4_Multiplexer_Renewed)
compiles back under the limit. Every plugin is baked, and every form in the bake can be traced back to its plugin and object ID, so
the bake can be remapped onto the compiled output plugins.

## Apply

```bash
git clone https://github.com/1001Bits/RuntimeBaker
cd RuntimeBaker
git checkout 850d30f
git apply /path/to/runtimebaker-over-limit.patch     # or: git am runtimebaker-over-limit.patch
```

Then build as upstream describes (CMake + MSVC, Windows only).

## How the over-limit plugins are baked

Form IDs are 32-bit and the top byte is the load-order slot (`00`–`FD` full, `FE` light), so a 255th full plugin has no slot to use.
The patch handles this as follows:

1. **Choosing which plugins go over the limit.** Plugins with no `CELL`/`WRLD` groups go first, latest first. Plugins with cells
   or worldspaces, and their masters, keep real slots for as long as possible, so as much of the bake as possible uses ordinary
   load-order IDs.
2. **Virtual IDs.** Every form that an over-limit plugin defines gets its own virtual ID in `FF` (`FF000001`, `FF000002`, …),
   one per *(plugin, object ID)*. `FF` is the engine's runtime-form range, which no plugin uses. No two forms share an ID, so
   nothing collides, and the over-limit plugins' cells are scanned, planned and baked like any other.
3. **Overrides keep their owner's ID.** An over-limit plugin's edit to a vanilla or earlier record still uses that record's ID.
4. **The form map** `overlimit-formmap.tsv` is written to the scan cache folder after every scan of an over-limit order, and
   removed once the order fits again:

   ```
   [plugins]
   0	00	Fallout4.esm          position, slot (00..FD, FEsss, or FF = virtual), plugin
   ...
   260	FF	SomeMod.esp
   [virtual]
   FF000001	SomeMod.esp	000801   virtual id, plugin, object id in that plugin
   ```

   Any ID in the bake (cell, reference, base, or the low 24 bits in a precombined or previs file name) translates through the map to
   *plugin + object ID*. That is the same identity Multiplexer Renewed uses (`FormKey`) and writes to `Multiplexer_FormMap.tsv`
   (`source_plugin`, `source_object_id`).

Two internal checks that used to compare top bytes now tell over-limit plugins apart (`FormMap::SameFileByte`). Plan keys use the
plugin's own object ID, so they stay stable when a plugin moves.

## Warnings

| Where | What you see |
|---|---|
| Scanner (`scan.json`, console) | `OVER THE FALLOUT 4 PLUGIN LIMIT`, the list of over-limit plugins, and a separate list of those that hold cells. Their slot shows as `over-limit` |
| Offline baker, window | Clicking **Bake** shows a Yes/No warning. The default button is No |
| Offline baker, console | Prints the warning and asks `[y/N]`. Pass `--no-limit-prompt` to skip the prompt in scripts |
| Pipeline log | A `Warn` line when the order read from plugins.txt is over the limit |

The scan cache layout changed (`kResultSchema` 2 → 3), so cached scan results are rebuilt once.

## Before Multiplexer Renewed can use these bakes

RuntimeBaker does not write previs the way the Creation Kit does, and Multiplexer Renewed reads it the way the Creation Kit writes it:

- **RuntimeBaker** keeps bakes in its own cache (`vis\fobj\…`, `meshes\precombined\fobj\…`, plan files). They are keyed by
  load-order IDs, and the game is handed them through F4SE hooks, along with the cells' XCRI/XPRI data, at runtime. No plugin
  records are written.
- **Multiplexer Renewed** reads `vis\<plugin>\<cell>.uvd` and `Precombined\<plugin>\<cell>_<key>_OC.nif` with IDs in the
  plugin's own **master numbering**, and translates them using the cells' XPRI/XCRI records in the plugins.

This patch makes every ID unique and traceable, which an export needs. Exporting itself (writing standard-layout files in each
plugin's numbering, plus the XCRI/XPRI records Multiplexer Renewed expects) is a separate step that is not included here.

## Caveats

- **Not tested on Windows.** The slot and virtual-ID code was unit-tested on Linux with stubbed Windows headers. `World.cpp` and
  `Classify.cpp` pass a syntax check. The rest has not been compiled with MSVC. `scan/tests/ScanSelfTest.cpp` has the new tests.
- **Game loading.** Virtual IDs and over-limit plugins' bakes do nothing in game until they have been remapped to a real slot. The
  game itself still cannot load more than 254 full plugins.
- **Capacity.** The `FF` range holds about 16.7 million forms across all over-limit plugins. A scan that needs more fails with a
  clear error.
