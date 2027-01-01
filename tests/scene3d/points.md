# Shared deferred point lights

The opaque HDR pass on Metal and OpenGL (including WebGL 2) accepts both world point lights and Scene3D lights. The [NPL (Neural Parallel Language) reference](../../../ParaEngine/paraworld/docs/scene3d.md#shared-point-lights) covers authoring, units, and fallback behavior.

## Frame contract

1. [BlockWorldClient](../../NPLRuntime/ParaEngine/BlockEngine/BlockWorldClient.cpp) builds the existing deferred light plan before drawing Scene3D. The plan retains native light visibility, coefficients and separate spot, directional, street and beam paths. It also collects lights from every Scene3D, including scenes with no geometry. The new point path skips the legacy reduction to 32 stencil volumes.
2. [DeferredPointGrid](../../NPLRuntime/ParaEngine/BlockEngine/DeferredPointGrid.h) projects each sphere to a conservative screen rectangle. Tiles are at most 32 × 32 pixels. A floating-point texture holds the sun, point data, tile offsets and counts, layered material parameters and packed indices. Four or fewer lights use a direct list. Oversized index lists revert to scanning all projected points. Unsupported views and failed uploads keep the previous MRT and stencil path.
3. Opaque shapes write base color, view depth, sky and torch levels, world normals and reflection controls. The model finish codes 251–254 and color alpha address up to 1,024 layered finishes. A distinct base tint does not need another slot. Additional finishes retain the common roughness and metalness response. Other opaque surfaces retain their existing G-buffer encoding.
4. The [HDR composite](../../NPLRuntime/ParaEngine/shaders/fx/composite.fx) reconstructs the surface position and evaluates the relevant point lights after opaque rendering. [Shared surface lighting](../../NPLRuntime/ParaEngine/shaders/fx/surface_lighting.h) evaluates the same GGX response for block and model materials, with additional coating and sheen where present. Scene3D environment, world sunlight, ambient occlusion, reflection and post-processing remain separate from the point light list. There are no point shadow maps or changes to voxel light propagation.

For diagnostics use `ParaTerrain.GetBlockAttributeObject()`. The `DeferredPointGrid` vector reports tile columns, rows, projected points and reciprocal texture height. Zero height means the shared path is inactive. `DeferredPointStats` reports candidate points after native light selection, index references, highest list length and the number of finishes using the overflow fallback. With a direct list the reference count and maximum are the projected light count.

## Reproduction

Use the [local test setup](README.md) and matching engine and script checkouts. Build the active clients in the canonical locations. Run the following commands sequentially on an idle Mac. Use a new output directory on each run.

```sh
python3 tests/scene3d/benchmark.py --film --mode sync --require-direct --frames 150 --runs 3 --runs-per-launch 3 --out "$out/film" --backends web metal-sync
python3 tests/scene3d/report.py "$out/film"
python3 tests/scene3d/points.py --out "$out/lights" --frames 150 --runs 3
python3 tests/scene3d/lod.py --out "$out/compat" --backends metal web
python3 tests/scene3d/materials.py --out "$out/materials" --backends metal web
```

The mixed fixture imports the repository's [generated binary ParaX and BMax models](../windows/make_skinning_probe.py) into a private world. It tests a light-only scene at a different scale, native lights, simultaneous sources, cleanup and offscreen rejection. The first and last material pages must yield the same visible swatch. One lamp and 1,000 coincident lamps with the same combined energy must light the same wall patch. A dropped index or an accidental cap changes that patch even when the CPU counters look correct.

The movement test uses an NPL callback for each rendered frame. It includes position generation, batch submission or individual native object updates, culling, rendering, post-processing and a synchronous GPU readback. Scene3D sources move in a grid or in a compact cluster with lower intensity to avoid clipping. Their radius is 0.53 scene units in both layouts. The native source test updates individual deferred CLightObjects over the distributed grid with native attenuation. All lights fit the current view. Overlap is localized even in the cluster. These timings do not describe 1,000 lights each covering the entire screen.

## Measurements on Apple M3 Pro

Metal offscreen sync and Chrome 159.0.8154.113 using ANGLE Metal on macOS 26.6.2. Values are milliseconds per frame, the median of three runs after 30 warm-up frames and 150 sampled frames per case. The baseline used the app and WebAssembly builds staged before the change. Both builds used Film 9, the original four authored lights, matching views, geometry LOD, shadow maps and post-processing. The builds ran separately, so changes in system load may contribute to differences.

For the bird test, added time is the paired percentile difference from the same view of the empty courtyard. RGB error uses the original locked animation pose on a scale from 0 to 255. Web's 12-bird close-up had the largest change, with the largest differences on the reflective floor. All six total and incremental medians stayed below the corresponding baseline medians.

For dynamic lights, added time is the paired difference from the zero-light frame. The last column reports the largest tile list observed when reading the counters after each run. The zero-light scene still has daylight, shadows, mixed receivers and post-processing. The single-lamp versus 1,000-lamp check had mean absolute channel error below 0.001 on both backends.

## Film 9 at 1786 × 782

| Backend | Birds | Before p50 | Added | Before p95 | Added | After p50 | Added | After p95 | Added | RGB MAE | RGB p99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| metal-sync | 12 | 5.01 | 0.61 | 7.22 | 0.44 | 4.74 | 0.20 | 4.98 | 0.23 | 0.53 | 2 |
| metal-sync | 100 | 5.64 | 1.41 | 8.75 | 2.04 | 5.42 | 0.96 | 6.02 | 1.15 | 0.55 | 2 |
| metal-sync | 1000 | 10.88 | 6.66 | 13.49 | 6.77 | 9.48 | 5.05 | 10.02 | 5.14 | 0.55 | 2 |
| web | 12 | 7.10 | 0.70 | 9.80 | 0.40 | 6.30 | 0.30 | 7 | 0.20 | 1.57 | 10 |
| web | 100 | 8.00 | 1.80 | 10.50 | 1.60 | 7.20 | 1.30 | 7.70 | 1.20 | 0.68 | 4 |
| web | 1000 | 14.70 | 8.60 | 17.90 | 9.50 | 12.60 | 6.80 | 14.20 | 8.00 | 0.69 | 4 |

## Moving points at 1280 × 720

| Backend | Layout | Lights | p50 | p95 | Added p50 | Peak lights per tile |
|---|---|---:|---:|---:|---:|---:|
| metal | spread | 0 | 3.75 | 4.02 | 0.00 | 0 |
| metal | spread | 4 | 3.80 | 4.01 | 0.05 | 4 |
| metal | spread | 32 | 3.80 | 4.03 | 0.07 | 4 |
| metal | spread | 128 | 3.89 | 4.06 | 0.15 | 9 |
| metal | spread | 512 | 4.25 | 4.42 | 0.50 | 28 |
| metal | spread | 1000 | 4.72 | 4.90 | 0.99 | 55 |
| metal | cluster | 128 | 3.88 | 4.33 | 0.13 | 128 |
| metal | cluster | 512 | 4.33 | 4.66 | 0.59 | 512 |
| metal | cluster | 1000 | 5.43 | 6.26 | 1.71 | 1000 |
| metal | native | 128 | 3.89 | 4.18 | 0.14 | 9 |
| metal | native | 1000 | 5.01 | 5.32 | 1.26 | 55 |
| web | spread | 0 | 4.70 | 5.10 | 0.00 | 0 |
| web | spread | 4 | 4.70 | 5.40 | 0.00 | 4 |
| web | spread | 32 | 4.70 | 5.30 | 0.00 | 4 |
| web | spread | 128 | 4.80 | 5.30 | 0.10 | 9 |
| web | spread | 512 | 5.60 | 6.20 | 0.85 | 28 |
| web | spread | 1000 | 6.50 | 7 | 1.80 | 56 |
| web | cluster | 128 | 4.90 | 5.40 | 0.20 | 128 |
| web | cluster | 512 | 5.80 | 6.50 | 1.00 | 512 |
| web | cluster | 1000 | 7.20 | 8 | 2.50 | 1000 |
| web | native | 128 | 5.10 | 5.50 | 0.30 | 9 |
| web | native | 1000 | 7.10 | 7.70 | 2.50 | 55 |
