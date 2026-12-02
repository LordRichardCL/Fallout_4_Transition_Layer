# Importing RuntimeBaker Precombines (design)

Status: proposal. Written for Fallout 4 Multiplexer Renewed's `docs/` and meant to sit beside `PRECOMBINED_CELLS_DESIGN.md`
(PC1–PC3), which it extends. The input is the export written by the patched RuntimeBaker (`fobj_scan --export`, see
`RuntimeBakerPatch/README.md`).

## The problem

Multiplexer Renewed keeps a plugin in the load order when compiling would break precombined data it cannot rebuild:
- **Precombined Cell:** a new cell with `PCMB`/`VISI`/`XCRI`/`XPRI`;
- **Precombined Reference:** a new reference in another cell's previs file.

It also compiles cells whose precombines are already **stale or wiped** in the source load order (RuntimeBaker's model E: WIPED,
STALE, MISSING). Compiling carries that breakage into the outputs unchanged.

RuntimeBaker can bake precombined meshes for any cell of the **whole** load order, including more than 254 plugins. The patched
export writes them in a load-order independent form. This design takes those meshes into the outputs, so that:
1. fewer plugins are kept out for their precombines (PC2, using baked meshes when the plugin's own cannot be moved);
2. cells that are broken today get working precombines in the compiled build (an opt-in repair).

## What Umbra is, and why there is no previs here

- **Umbra 3** is commercial occlusion-culling middleware from Umbra Software (Finland; bought by Amazon in 2021). It voxelises a
  scene, groups empty space into cells and portals, and stores the result as a **tome**, which the runtime queries.
- **The Creation Kit's previs generator is built on it.** The `.uvd` files under `vis\<plugin>\` are Umbra tomes with an ID table
  in front: reference FormIDs, and combined objects as `0xFD000000 + index`. Multiplexer Renewed's `PrevisFile` reads that table.
- **RuntimeBaker's `umbra/` folder** is its own port of the CK's scene builder and Umbra optimizer (`umbra::SceneBuilder`,
  `umbra::BakeTome`). It is **not in the public source**, and the build stops without it. It is probably held back because it is
  derived from licensed middleware.
- **So the export holds precombined meshes but no previs.** This design therefore covers precombines only. How it treats each
  cell's previs (below) is the part with the most risk.

## The input (RuntimeBaker export)

| File | Columns / layout | Used for |
|---|---|---|
| `cells.tsv` | `cell_plugin cell_object_id bake_id virtual keys meshes` | which cells were baked |
| `precombines.tsv` | `cell_plugin cell_object_id key ref_plugin ref_object_id keep3d mesh` | the cell's new XCRI, and the mesh each key names |
| `formmap.tsv` | `[plugins] position slot plugin`, `[virtual] id plugin object_id` | the load order the bake was made for |
| `Data\meshes\precombined\[<plugin>\]<cell object id>_<key>_oc.nif` | root node renamed to `<cell object id>_<key>_OC` | the meshes |

Every ID is **plugin name + 6-digit object ID**. That resolves directly to a `FormKey` through the session's plugin table: no
load-order byte or virtual ID ever has to be interpreted.

## Facts this relies on

| # | Fact | Source |
|---|---|---|
| F1 | A precombined mesh holds no FormIDs. The engine finds it by the cell's defining plugin and FormID; its root node is named after the file | PC design (C2, P1) |
| F2 | XCRI lists the mesh keys and (reference, key) pairs. The mesh key in the file name is the value XCRI lists | PC design; xEdit CELL definition |
| F3 | The engine wipes a cell's precombines at load when a listed reference's Version Control date is newer than the cell's `PCMB`, and when a winning CELL from a non-master has `PCMB` 0 | RuntimeBaker `Classify.h` (Ghidra-checked, OG 1.10.163) |
| F4 | fobj_bake puts collision inside each `_OC.nif` (HavokRoot), not in `<cell>_physics.nif`. The vanilla physics file then holds the old collision, so RuntimeBaker replaces it with an empty one (`bake::WriteEmptyPhysicsNif`) | RuntimeBaker `Pipeline.cpp`, `Baker.cpp` |
| F5 | Previs chunk IDs follow XCRI's key order (`0xFD…` + grid + index). New precombines invalidate the cell's previs unless the tome is rebuilt | RuntimeBaker `Plan.h`, `Seat.h` |
| F6 | `keep3d` references (non-STAT/SCOL) are combined by RuntimeBaker only because its F4SE plugin hides their drawn shapes at runtime. Plugin data cannot express that: in XCRI they would lose their own 3D and collision | RuntimeBaker `Plan.h` (`PlanRef::keep3d`) |

## Design

### Stage I1: read and check (read only, like PC1)

`importBakedPrecombines(Session&, path bundle)` reads the bundle and records a **Baked Precombine Check** row (Info) per cell.
Nothing changes what compiles.

1. **Load order.** The `[plugins]` names, in order, must be the session's plugins in order. Disabled outputs and compiled plugins
   are matched by name, case-insensitively. The bake reads the order *before* compiling, so it matches the scan's source order,
   not the proposed `plugins.txt`. Any difference means the whole bundle is **stale**: one summary row, no cells used.
2. **Cells.** For each `cells.tsv` row, resolve `FormKey{plugin, object_id}`, which must be a CELL. Note whether it is interior,
   whether it is new (defined by a compiled plugin), and what `RVIS` points to.
3. **References.** Every `precombines.tsv` reference must resolve to a placed reference whose **winning** version is in that cell
   and not deleted or disabled. If one doesn't, the bake is stale for the cell.
4. **Meshes.** Every key's mesh must exist in the bundle and have a readable NIF header. Its root node name must be
   `<cell object id>_<key>_OC` (the same check PC1 makes).
5. **keep3d.** A cell with any `keep3d = 1` row is **not importable** (F6). The row says so, and the fix is to bake with
   RuntimeBaker's "more object types" option off.
6. **Comparison.** For a cell that already has XCRI, report keys and references added, removed or unchanged. Classify the cell
   as the scan would (or read `--out cells.json` if present): intact, stale, wiped, missing.

The rows end with "could import" or the reasons not, plus a summary count. This shows on real data what I2 would do before it
writes anything.

### Stage I2: use the bake for cells the outputs write

Two uses, each opt-in in `CompileOptions`:

```cpp
// Use RuntimeBaker precombines (a bundle from fobj_scan --export) for new cells whose plugin would otherwise
// stay out for its precombine data (PC2 with baked meshes). Interior cells only until PC3.
std::filesystem::path bakedPrecombines;   // empty: off
bool bakedForNewCells = true;             // with a bundle: free Precombined Cell keep-outs
bool bakedForBrokenCells = false;         // also replace WIPED / STALE / MISSING precombines of cells an output writes
```

For each cell an output writes that I1 marked importable:

1. **XCRI.** Build the list from the bundle: the meshes in the bake's key order (F5), then the (reference, key) pairs. Express
   each reference in the output's numbering with the same function the compiler already uses for XCRI and XPRI. Sort the pairs
   by FormID, as for compiled cells today. A reference that can't be expressed fails the cell, and the plugin stays out as today.
2. **PCMB.** Set the date to the newest Version Control date of any listed reference, or the export date if later, so that F3
   never wipes the new data. Never 0 (outputs are not masters).
3. **Meshes.** Copy each mesh to the path the game will look for:
   - **Override of an existing cell** (the cell keeps its plugin and FormID):
     `meshes\precombined\[<defining plugin>\]<object id>_<key>_oc.nif`, loose, so it wins over the archive copy. For a light
     defining plugin, use the cell's final in-game ID (`session.loadOrderFormId`), as the engine does.
   - **New cell moved into output O with FormID C′:**
     `meshes\precombined\<O>\<C′ object id>_<key>_oc.nif`, with the root node renamed to C′ by a same-size substitution,
     exactly as PC2 already plans.
4. **Physics.** Write an empty `<cell>_physics.nif` beside the meshes (F4), or the old collision stays alongside the new.
   Port `WriteEmptyPhysicsNif`, or have the RuntimeBaker export write one per cell (simpler; a small change to the patch).
5. **Previs (F5).** The bundle has no previs, so a cell whose precombines are replaced gets previs it can no longer rely on. Per
   cell:
   - **Interior with its own `.uvd`:** write no translated `.uvd`, and switch the cell's previs off (see Q1). The cell renders
     correctly, a little slower.
   - **Exterior:** I2 imports exterior cells only when the cell's whole `RVIS` cluster is handled the same way (PC3), because one
     tome covers 3×3 cells.
   - **No previs today** (MISSING or WIPED with no `.uvd`): nothing to do.
6. **Manifest.** List every file written in `Multiplexer_Precombined.tsv`, the manifest PC2 proposes, with an extra source
   column: `runtimebaker:<bundle path>`, plus the cell and content hash. A later export removes copies it no longer makes, and
   Switch Back removes them with the outputs.
7. **Report.** Add a Compilation issue (Info) per imported cell: what replaced what, and that its previs is off. Add a summary
   line to the dashboard.

### Stage I3: previs

Once previs can be built, either from RuntimeBaker's `umbra/` (if its author shares it) or from a CK run on the compiled output,
the export gains `vis\<plugin>\<cell>.uvd` with an ID table in plugin + object ID. I2's step 5 then becomes
`translatePrevisInto(...)`, the P2b path that already exists. The cell keeps its previs, and exterior clusters follow PC3.

## Where it goes in the code

| Piece | File | Notes |
|---|---|---|
| Bundle reader, I1 rows | new `engine/BakedPrecombines.{hpp,cpp}` | TSV reading like `readFormMap`; mesh header and root name check shared with `assessNewCell` |
| Options | `CompilationEngine.hpp` `CompileOptions` | the three fields above; saved with the settings like `translatePrevis` |
| Keep-out relief | `CompilationEngine.cpp`, the "New cells (W4)" block | Skip the **Precombined Cell** error when the bundle covers the cell and I1 passed; record it in a new `std::map<FormKey, BakedCell> bakedCells` on `CompiledOutput` |
| XCRI / PCMB rewrite | where compiled cells' XCRI is rewritten and sorted (P2a) | use the bundle's list instead of the winner's for cells in `bakedCells` |
| Previs off | "Previs numbering (P2b)" block | skip `translatePrevis` for those cells and apply Q1's switch |
| Files | `Exporter.cpp`, beside the `Multiplexer_Previs.tsv` block | write meshes, physics and the manifest; same `sameContent` / remove-stale pattern |
| UI | Compilation page | a "RuntimeBaker bundle" folder picker, the two checkboxes, and the I1 summary |

## Fail closed

A cell is **not** imported, and is handled exactly as today, when:
- the bundle's load order differs from the session's (the whole bundle is ignored);
- any reference, mesh or root name check fails;
- it has a `keep3d` row;
- it is exterior and its `RVIS` cluster is not handled whole (until PC3);
- the defining plugin has `- Geometry.csg` or `.cdx` (already a keep-out);
- the output it goes to is ESL-flagged (as in PC2).

## Open questions (answer in I1 or on a test save)

- **Q1. Switching previs off for one cell.** Options:
  - (a) Drop `XPRI` and set `VISI` to 0;
  - (b) keep `VISI` but ship no `.uvd` under the name the cell asks for. RuntimeBaker notes that the engine "finds nothing and
    zeroes its date" in that case.

  Check (b) first, because it changes no record data. Confirm with a cell walk-through: no holes, no flicker.
- **Q2.** Are `_physics.nif` files read when the cell has XCRI but the physics file is absent? If the engine tolerates absence,
  step 4 can delete instead of writing an empty file. Writing an empty one is safe either way.
- **Q3.** Should `bakedForBrokenCells` also cover cells the outputs **don't** write (plugins that stay)? That needs a cell
  override in an output just to carry XCRI and PCMB: possible with the cell configuration merge, but out of scope for v1.

## Tests

- **Unit tests (no game data):**
  - a synthetic bundle plus a two-plugin session: I1 accepts it, and rejects a changed load order, a missing reference, a
    keep3d row, a bad root name;
  - XCRI built in key order, with references sorted;
  - PCMB at least the newest reference date;
  - a root rename that keeps the file size.
- **Real load order:**
  - run I1 only, and compare its counts with RuntimeBaker's `plan-index.json`;
  - then I2 with `bakedForNewCells` on one interior cell: compile, export, read back.
- **In game** (the Testing Guide's previs section): walk each imported cell with the output and after Switch Back. Expect no
  missing walls, no doubled geometry (F4), no flicker, and no lost collision, and compare the frame rate.

## Sources

- Umbra 3 and tomes: [Umbra (3D technology company), Wikipedia](https://en.wikipedia.org/wiki/Umbra_(3D_technology_company));
  [Solving visibility and streaming in The Witcher 3 with Umbra 3](https://fr.slideshare.net/Umbra3/solving-visibility-and-streaming-in-the-the-witcher-3-wild-hunt-with-umbra-3)
- Fallout 4 previs/precombines and Umbra (community): [Fallout 4 Optimization and Performance Systems Explained](https://forums.nexusmods.com/topic/5522717-fallout-4-optimization-and-performance-systems-explained/page/47);
  [Precombined References, Fallout CK wiki](https://falloutck.uesp.net/wiki/Precombined_References)
- [Runtime Baker on Nexus](https://www.nexusmods.com/fallout4/mods/111987) (the page refuses automated reads; not quoted here)
- RuntimeBaker source: `runtime/CMakeLists.txt`, `scan/src/Classify.h`, `runtime/src/inject/Plan.h`,
  `runtime/src/pipeline/Pipeline.cpp`
