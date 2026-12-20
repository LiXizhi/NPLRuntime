# RealWorld models

The original model owns animations, bone transforms, attachments, collision, picking, serialization and export. Only the draw call can substitute a surface or draw extra details. A pending, stale, unsupported or over-budget model draws its source. RealWorld starts disabled.

## Compare the two renderers

In a world with the companion ParaWorld scripts, use `/realworld on`, then alternate `/realworld models off` and `/realworld models auto` without moving the camera. This holds terrain, scene lights, sky, water and post-processing constant. Use `/realworld toggle` to switch the whole scene. `/realworld cache 0` disables warm retention when leaving RealWorld.

The NPL commands check `RealWorldModelVersion >= 2` and the required block-world fields before making changes. An older native client receives a version notice. See `docs/aries/realworld.md` in ParaWorld for controls and the isolated lakeside test.

## Object overrides

`/realworld auto` enables whole-world reconstruction. `/refine` opens a separate editor for one BMax or voxel entity, even in block mode. The toolbar, region inspector, optional AI request and entity persistence live in ParaWorld. The native renderer accepts only the approved data format. No per-species registrations or remote calls are involved in the native path.

* An empty `RealWorldAppearance` on the scene object follows the world. A valid nonempty value owns an optional `ModelLook`. Original suppresses automatic replacement for this object. Other values route the primary BMax or voxel draw to the per-world refinement cache. Ordinary draws do not create looks, enqueue extra work or query the chat service.
* `BMaxModel/ModelAppearance.h` reads `R1 kind finish eyes eyeSize iris relief detail count` followed by up to 32 groups of `role minX minY minZ maxX maxY maxZ`. The packet is at most 1,536 bytes. Fields are unsigned decimal integers. Bounds are half-open, normalized to 0 through 1024 within the occupied shape. Decoding failure preserves the previous appearance.
* In enum order the shape is original, automatic, rigid, smooth or creature. Finish is inherited, coat, scales, paint or plain. Eye mode is off, detected or explicitly paired. Size is 40–160 percent, iris is RGB24, relief and detail are 0–100. Region roles start at 1 for eye, then fur, feather, skin and scale. Only creature mode accepts regions. Marked eyes require two small, horizontally distinct exposed patches. Ambiguous tip normals use the pair axis and the body's center of mass. Suppressing eye geometry preserves the inferred anatomy.
* Object fields `RealWorldAppearanceState` and `RealWorldAppearanceTriangles` report the override. States are 0 for follow, 1 for original, 2 for waiting, 3 for a general surface, 4 for an animal and 5 for fallback. They describe the build, independent of whether a distant draw currently uses the original LOD. The asset's `RealWorldAnimal` and `RealWorldTriangles` refer to its automatic mesh.
* Identical source revisions and recipes share one slot. Changing a recipe affects only that instance. Source reloads and voxel edits change the revision, so stale jobs cannot replace edited geometry. The separate cache is lazy and holds up to 32 entries or 24 MiB of accounted mesh data. `RefinedModelCount`, `RefinedModelPending`, `RefinedModelBuilds` and `RefinedModelBytes` on the block world expose reuse. Both caches share the two-job limit. Leaving the world clears both.

## Drawing and editing

| Input | How the display mesh is chosen |
| --- | --- |
| Local BMax | Inspect exposed faces. Material tags, bones and the proportion of coplanar edges guide automatic selection. Explicit `#standard` and `#marching_cubes` requests keep the selected renderer. |
| Author hints | On `pe:blocktemplate`, set `realworld` to `organic`, `animal`, `field`, `hard` or `off`. In auto mode `realworld_finish` can select `coat`, `scales` or `paint` on plain color faces. Glass and metal retain their material. |
| Voxel editor | Snapshot the octree on the render thread. Workers recover a common grid. Edits invalidate the slot before mutation. The transient `VoxelModel.RealWorldFinish` field selects automatic (0), coat (1), scales (2) or enamel (3) in auto mode. |
| Untextured voxel rig | Reconstruct eligible axis-aligned rest quads. Remove opposing caps on touching joints, blend their strongest weights and use the source bone matrices at draw time. |
| Nature, Vehicle and SimCity recipes | The companion scripts bind bounded numeric profiles derived from the original drawing, themes, part coordinates or city seed. Generated vehicle parts are checked against their recipe. Editing a part invalidates that recipe. |

`BMaxModel/VoxelSurfaceCage.h` connects faces by shared edges. Checkerboard edges pair by owner, so a corner contact cannot weld unrelated solids. Thin spans have tighter displacement limits. The smoothed surface uses local curvature for recess shading and keeps high-contrast markings separate. On small organic drawings four child quads per face smooth the contour. On larger drawings, selecting the even grid endpoint of each edge around a paint turn produces local closed rings of cuts. A face receives zero, one or two opposite selected corners and emits one, three or four quads. A cut that exceeds the budget is rolled back before emission. The result has no unmatched half-edges along those cuts.

Hard panels follow the coplanar fan at each corner. A round barrel requires a closed cap with a square footprint and a radial threshold separating included cell centers from excluded neighbors. The fit stops at an incomplete ring. A concentric paint border must pass the same separation check. Neither operation adds a material nor requires a known vehicle type.

`BMaxModel/RealWorldLoft.h` evaluates the numeric cross sections in bind space. Version 1 encodes rings, materials and finishes. Version 2 adds projected paint volumes. Version 3 adds bounded stripe or cell patterns before optional paint volumes. A profile contains no asset paths or executable instructions. The shader uses the rest position to keep fine detail attached to moving skin. Rigid and skinned variants share the procedural coat and scale code. Enamel samples the scene sun and, in high quality, the existing roof height grid. Only automatic RealWorld mode loads these effects.

## Anonymous BMax animals

Use `/realworld on` and `/realworld models auto` with a local, unprofiled BMax or a voxel model block (289). No species registration or NPL callback is required. Both use the same native geometry and paint analysis. The existing profile system and exported rest meshes remain separate.

* With no shape hint, `BMaxModel/AnimalSurface.h` checks both horizontal mirror axes. It looks for a compact pair of dark lateral marks with local contrast or two matched pairs of narrow legs, plus independent body evidence such as a raised head or a distinct taper at the other end. It rejects broad level decks. Low symmetry, very flat sides and ambiguous markings reduce coverage. A miss retains the existing cage selection. A false positive can be overridden with `/refine hard` or `/refine original`.
* `realworld="field"` uses the fixed-radius radial field for comparison. `realworld="animal"` requests the adaptive field even without recognizable anatomy. Both use surface nets and transfer local paint and up to four normalized skin influences. The adaptive path combines fine and wider filtered density, shapes narrow ground contacts and fits eye geometry only at detected markings. It defaults to the procedural coat. Use `realworld="animal" realworld_finish="paint"` for an unmarked smooth drawing or just `realworld_finish="scales"` to keep shape detection automatic and select scales.
* Source coordinates are Y-up. The detector has no species labels. Diagonal poses, asymmetric designs, dark masks and fine gaps between antlers can defeat these heuristics. Small gaps can close under filtering. Reload the changed asset after editing its XML. For a matched comparison, load copies under different asset keys with the same camera and finish.
* The additional path accepts a closed, ordinary painted boundary of at most 4,608 faces, up to 64 cells per axis and 600,000 density samples at 2–4 samples per cell. A failed fit, invalid boundary, folded triangle or exceeded budget falls back before any quads are submitted. The existing draw distance, worker and cache limits apply. There are no learned weights, texture downloads or per-frame field evaluations.

### Medial graph and surface detail

`AnimalAnatomy.h` estimates a spine from thickness-weighted sections along the inferred forward axis. Horizontal connected components on successive levels track feet and paired tips above the eyes. The inferred branches drive shoulder and haunch bulges, ear taper, splay and inner curvature. This temporary graph does not create an animation rig or replace authored bones. For inspection, set `realworld="skeleton"` or `realworld="parts"` on separate BMax copies. The graph view is a bind-space diagnostic. The part view uses teal for torso, orange for head, purple for tail, blue for legs, tan for feet, pink for ears and green for wings.

`AnimalDetails.h` attaches tapered claws to supported foot contacts on drawings with eye landmarks. It estimates folded wings from body width, head height, muzzle projection and limb count. Projected bins on the two flanks seed overlapping feather patches. These are heuristics. Toes, hooves and talons are not reliably distinguishable. Feather growth can cross paint boundaries, and a projecting crest can be classified as ears. Generated patches inherit the bone influences at their roots. They do not animate independently.

The material hints use existing entries in ParaWorld's `config/Aries/creator/block_types.xml`. They apply only to detected or explicitly requested animal surfaces.

| Drawing input | Effect |
| --- | --- |
| ColorBlock (10) | Body volume and pigment. Shape inference also works on these alone. |
| Wool (133, 94, 25, 21, 27, 93, 96, 134, 135, 20, 24, 19, 136, 137, 23, 71) | Solid cells. Exposed faces add short tufts in the block color. |
| Carpet (234–249) | Attach a single plate directly outside the desired solid face. The supporting cell supplies the attachment, the plate supplies orientation and dye. The plate adds no body volume. Valid feather marks replace automatic wing coverage. Combined plates, soil and glass carpet are excluded. |
| VoxelModelBlock (289) | Occupancy and RGB only. No block IDs are stored per voxel. No extra hint or finish setting is needed. |

For ordinary carpet the low byte 0, 1, 2, 3, 4 or 5 maps to the support's outward +Y, +Z, −Y, +X, −X or −Z normal respectively. Keep the high byte for dye on colorable carpet. Up to 180 feathers and 150 tufts are attempted within the common quad budget. A marker must touch the correct face. A carpet on a building does not by itself select animal reconstruction.

In automatic mode `VoxelBoundary.h` recomputes the exposed faces of occupied leaves through depth 6 (64³). This handles partially occluded faces at mixed resolutions after merging or painting. Deeper volumes retain the sparse mask reader. The editor can lower sampling to one sample per cell to stay within its 8,192-quad ceiling. A recognized model gets the coat by default. Inspect the read-only `VoxelModel.RealWorldAnimal` field on the current cached result. Nonzero finish overrides remain explicit. The octree, collision carrier and editor undo history stay authoritative.

## Budgets and invalidation

* `ParaXModelCanvas` considers eligible models at LOD 0, within 14 world units or 48 scaled bounding radii when distance LOD is enabled. A live octree can continue drawing its native lower LOD.
* Input is capped at 3 MiB per BMax file, 65,536 cells and 256 bones. The cage accepts at most 16,384 exposed unit faces and emits at most 24,576 BMax quads or 8,192 editor quads. The editor accepts up to 96 chunks and depth 8.
* `RealWorldModels.cpp` schedules at most two builds through the async loader. Completion uses a weak destination handle. An edit, reload, world change or eviction can detach a job while it runs. Only a live handle may publish a result. Buffers are created on the render thread.
* The active cache budgets 32 entries and 32 MiB including up to 128 profiles, at most 96 KiB each and 3 MiB combined. The inactive budget is half the configured cache in whole MiB, capped at 12 MiB. Worker scratch, the original assets and driver allocations are outside these accounting limits. Pressure can defer a build until an eviction is possible.
* Inspect `RealWorldModelCount`, `RealWorldModelPending`, `RealWorldModelBytes` and `RealWorldModelBuilds` on the block world. The byte counter includes bound recipe text. Use the build counter to test mesh reuse. `RealWorldTriangles` on a ParaX asset reports a ready generated model. Editor buffers are tracked by the world counters.

## Verify

From a configured desktop build with tests enabled, run

```sh
cmake --build build-client --target ParaCraftSDL2 RealWorldModelTest RealWorldGeometryTest
ctest --test-dir build-client -R 'realworld_(geometry|models)' --output-on-failure
```

`RealWorldModelTest` covers all nonempty 2×2×2 occupancies, winding, normals, weight quantization, paint boundaries, rotated cylinders, budgets and malformed streams. Its optional file argument accepts one profile per line with a name, expected bone count, expected quad count and the numeric stream. In ParaWorld, `ModelProfileRegression.Run(callback)` supplies each name, stream and metadata object. Flatten whitespace in the stream when writing the file. Keep captures and generated fixtures outside the redistributable.
