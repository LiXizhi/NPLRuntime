# RealWorld models

The original model owns animations, bone transforms, attachments, collision, picking, serialization and export. Only the draw call can substitute a surface or draw extra details. A pending, stale, unsupported or over-budget model draws its source. RealWorld starts disabled.

## Compare the two renderers

In a world with the companion ParaWorld scripts, use `/realworld on`, then alternate `/realworld models off` and `/realworld models auto` without moving the camera. This holds terrain, scene lights, sky, water and post-processing constant. Use `/realworld toggle` to switch the whole scene. `/realworld cache 0` disables warm retention when leaving RealWorld.

The NPL command checks `RealWorldModelVersion >= 1` and the required block-world fields before making changes. An older native client receives a version notice. See `docs/aries/realworld.md` in ParaWorld for controls and the isolated lakeside test.

## Drawing and editing

| Input | How the display mesh is chosen |
| --- | --- |
| Local BMax | Inspect exposed faces. Material tags, bones and the proportion of coplanar edges guide automatic selection. Explicit `#standard` and `#marching_cubes` requests keep the selected renderer. |
| Author hints | On `pe:blocktemplate`, set `realworld` to `organic`, `hard` or `off`. In auto mode `realworld_finish` can select `coat`, `scales` or `paint` on plain color faces. Glass and metal retain their material. |
| Voxel editor | Snapshot the octree on the render thread. Workers expand visible faces to a common grid, checking for equivalent child masks before increasing depth. Edits invalidate the slot before mutation. The transient `VoxelModel.RealWorldFinish` field selects ordinary paint (0), coat (1), scales (2) or enamel (3) in auto mode. |
| Untextured voxel rig | Reconstruct eligible axis-aligned rest quads. Remove opposing caps on touching joints, blend their strongest weights and use the source bone matrices at draw time. |
| Nature, Vehicle and SimCity recipes | The companion scripts bind bounded numeric profiles derived from the original drawing, themes, part coordinates or city seed. Generated vehicle parts are checked against their recipe. Editing a part invalidates that recipe. |

`BMaxModel/VoxelSurfaceCage.h` connects faces by shared edges. Checkerboard edges pair by owner, so a corner contact cannot weld unrelated solids. Thin spans have tighter displacement limits. The smoothed surface uses local curvature for recess shading and keeps high-contrast markings separate. On small organic drawings four child quads per face smooth the contour. On larger drawings, selecting the even grid endpoint of each edge around a paint turn produces local closed rings of cuts. A face receives zero, one or two opposite selected corners and emits one, three or four quads. A cut that exceeds the budget is rolled back before emission. The result has no unmatched half-edges along those cuts.

Hard panels follow the coplanar fan at each corner. A round barrel requires a closed cap with a square footprint and a radial threshold separating included cell centers from excluded neighbors. The fit stops at an incomplete ring. A concentric paint border must pass the same separation check. Neither operation adds a material nor requires a known vehicle type.

`BMaxModel/RealWorldLoft.h` evaluates the numeric cross sections in bind space. Version 1 encodes rings, materials and finishes. Version 2 adds projected paint volumes. Version 3 adds bounded stripe or cell patterns before optional paint volumes. A profile contains no asset paths or executable instructions. The shader uses the rest position to keep fine detail attached to moving skin. Rigid and skinned variants share the procedural coat and scale code. Enamel samples the scene sun and, in high quality, the existing roof height grid. Only automatic RealWorld mode loads these effects.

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
