# RuntimeBaker over-limit patch

A personal patch for [RuntimeBaker](https://github.com/1001Bits/RuntimeBaker) 1.0.0 (upstream commit `850d30f`, MIT). It:

1. bakes a whole load order, **including more than 254 full (or 4096 light) plugins**, and **warns every time** that Fallout 4
   cannot load the order as it is;
2. **exports** the bake in a load-order independent form, so
   [Fallout 4 Multiplexer Renewed](https://github.com/LordRichardCL/Fallout_4_Multiplexer_Renewed) can remap it onto its compiled
   output plugins.

## What the public RuntimeBaker source can build

The public source does **not** include RuntimeBaker's previs builder (`umbra/`). `runtime/CMakeLists.txt` stops with
*"Runtime Baker needs its previs builder (umbra/), which is not part of the public source"*, so the in-game DLL and the offline
baker cannot be built from it. These two parts build on their own:

| Tool | Folder | Does |
|---|---|---|
| `fobj_scan` | `scan/` | Reads the load order, classifies every cell, writes bake plans. With this patch, it also writes the export |
| `fobj_bake` | `baker/` | Bakes precombined meshes (`_OC.nif`) from those plans |

So the export covers **precombines**. **Previs (`.uvd`) cannot be produced** from the public source. If you obtain `umbra/` from
the author, the patch's changes to the pipeline, offline baker and runtime also apply (warnings, virtual IDs, stable plan keys).

## Apply and build

```bash
git clone https://github.com/1001Bits/RuntimeBaker
cd RuntimeBaker
git checkout 850d30f
git apply /path/to/runtimebaker-over-limit.patch     # or: git am runtimebaker-over-limit.patch
```

Build `fobj_scan` and `fobj_bake` with CMake + MSVC, as their CMake files describe (`cmake -S scan -B build/scan ...`). Both
need zlib: set `FOBJ_ZLIB_ROOT` to a vcpkg tree that has it.

## Workflow

```bat
rem 1. Scan the whole order (any number of plugins) and write plans
fobj_scan --plugins "%LOCALAPPDATA%\Fallout4\plugins.txt" --data "D:\Games\Fallout 4\Data" ^
          --cache C:\rb\cache --plans C:\rb\plans --select wiped,stale,missing,augmented

rem 2. Bake the precombined meshes, one run per plan file
for %%p in (C:\rb\plans\plan-*.json) do fobj_bake --plan %%p --out C:\rb\baked

rem 3. Export, with the same load order as step 1
fobj_scan --plugins "%LOCALAPPDATA%\Fallout4\plugins.txt" --data "D:\Games\Fallout 4\Data" ^
          --cache C:\rb\cache --export C:\rb\export --from-plans C:\rb\plans --baked C:\rb\baked
```

Step 3 reads the scan cache, so it is quick. It refuses plans made for a different load order.

## The export

```
C:\rb\export\
  Data\meshes\precombined\<plugin>\<cell object id>_<key>_oc.nif   (Fallout4.esm's cells directly in precombined\)
  precombines.tsv     cell_plugin  cell_object_id  key  ref_plugin  ref_object_id  keep3d  mesh
  cells.tsv           cell_plugin  cell_object_id  bake_id  virtual  keys  meshes
  formmap.tsv         every plugin's slot in this bake, and every virtual id
  README.txt
```

- **Mesh names and paths** follow the Creation Kit layout, using the cell's object ID in **its own plugin**, never a load-order or
  virtual ID. Each mesh's root node (`<cell>_<key>_OC`) is renamed in place to match.
- **`precombines.tsv`** lists, for each cell, its mesh keys and the references in each: what the cell's XCRI must hold for the
  meshes to load. Each ID is *plugin + object ID* (6 hex digits), the same identity as Multiplexer Renewed's `FormKey` and
  `Multiplexer_FormMap.tsv`.
- **`cells.tsv`** marks the cells of over-limit plugins (`virtual` = 1).

When Multiplexer Renewed moves a cell into an output plugin, it can rename the mesh to the cell's new object ID and write the XCRI
in the output's numbering from `precombines.tsv`, the same way it already translates previs.

## Over-limit handling

Form IDs are 32-bit and the top byte is the load-order slot (`00`–`FD` full, `FE` light). The patch handles orders that don't fit:

- **Who goes over the limit.** Plugins with no `CELL`/`WRLD` groups go first, latest first. Plugins with cells or worldspaces, and
  their masters, keep real slots for as long as possible.
- **Virtual IDs.** Every form an over-limit plugin defines gets its own ID in `FF` (`FF000001`, …), one per *(plugin, object ID)*.
  Nothing collides, and over-limit plugins' cells are planned and baked like any other.
- **Overrides keep their owner's ID.** An over-limit plugin's edit to an earlier record still uses that record's ID.
- **Form map.** `overlimit-formmap.tsv` is written to the scan cache folder (and `formmap.tsv` to the export), mapping every ID back
  to plugin + object ID.
- **Warnings.** The scanner warns with the list of over-limit plugins, and separately lists those that hold cells. With `umbra/`
  present, the offline baker also asks before baking (a Yes/No dialog, or `[y/N]` in the console; `--no-limit-prompt` skips it)
  and the pipeline log gets a warning.
- **Cache rebuild.** The scan cache layout changed (`kResultSchema` 2 → 3), so cached results are rebuilt once.

## Testing

- **On Linux, with stubbed Windows headers:**
  - unit tests of slot assignment, virtual IDs and the form map;
  - an end-to-end export test using a synthetic 256-plugin world, the real plan loader and fake baked meshes. It checks the paths,
    root renaming, the TSV rows, and refusal of plans made for a different load order.
  - `World.cpp`, `Classify.cpp`, `ScanMain.cpp` and `Export.cpp` pass syntax checks.
- **Not yet done:** an MSVC build and a run on a real load order. `scan/tests/ScanSelfTest.cpp` has the new tests.

## Caveats

- **Game loading.** The game itself still cannot load more than 254 full plugins. Over-limit plugins' bakes work in game only once
  remapped to a real slot.
- **ESL cells.** Exported mesh names use the light plugin's object ID (`000800`–`000FFF`). The engine names an ESL cell's meshes
  by its load-order ID (FE + slot), so they need renaming for wherever the cell finally loads, which Multiplexer Renewed's remap
  does anyway.
- **Capacity.** The `FF` range holds about 16.7 million forms across all over-limit plugins. A scan that needs more fails with a
  clear error.
