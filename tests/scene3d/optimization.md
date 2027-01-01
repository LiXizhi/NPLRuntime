# Scene3D world rendering at matched resolution

## Findings

**Parity remains open at 12 and 100 birds.** At 1,000, each of the four Paracraft paths beat the instanced Three.js reference on total and incremental p50 and p95 in all three rounds. The timing checks and visual comparisons address different questions.

- **WebAssembly.** The empty courtyard ranged from 4.10 to 4.20 ms across the three layouts, down from 7.05 to 7.10 ms in the pre-change control. The reference took 2.60 ms. At 12 birds, removing all bird work would still leave the courtyard 1.20 ms slower than the entire Three.js frame. At 100, the added time beat the reference in all three rounds. At 1,000, total frame time was 12.10 ms versus 19.65 ms.
- **Mac OpenGL.** Total and added p50 beat the reference at every size in every round. Total p95 at 12 and 100 exceeded the reference in two rounds each. The empty camera views already took roughly 6 ms at p95.
- **Mac Metal.** Windowed frame intervals stayed near 8 ms even with no birds. The display constrained that comparison. Do not interpret a near-zero difference as free animation. Offscreen p50 was 3.49, 4.16 and 10.57 ms. At 100 the total p95 of 6.24 ms was close to the reference’s 6.20 ms. At 12 total p50 and p95 were slower.

In a diagnostic run, removing all five composite draws left windowed Metal near 8 ms. Removing those draws offscreen reduced the median from 4.36 to 1.28 ms. Omitting the lighting pass alone reduced it to 3.00 ms. These bypasses were diagnostic only. The final measurements below retain all rendering stages.

The next target is the empty world. At the 12-bird angle the median Web frame gap between empty scenes was 1.50 ms. The difference in median end-of-turn waits was 0.60 ms. The residual warrants separate profiling of block draw submission and host updates. A diagnostic WebGL trace counted 78 block shadow draws and 88 opaque block draws before post-processing. The readback includes queued work, so it cannot precisely split CPU and GPU costs.

## Changes under test

- Deferred lighting reads the existing screen-sized color attachment. Tone mapping writes the FXAA input directly. Other render targets keep the previous copy path. This removes two full-screen copies from the HDR path. The initial background copy and final presentation copy remain.
- On WebGL2 the renderer validates full-size nearest blits to and from the default framebuffer once in each direction for each render target. Other blits keep their checked paths. This avoids repeated synchronous error queries in the browser. OpenGL and Metal clear three matching G-buffer attachments together. All three are released from the active binding in one call.
- Lighting uses fixed disk indices for ambient occlusion and literal radii for soft shadows. The filter keeps the same sampling pattern, depth tests and sample counts. The shape shadow shader only needs position and three transform rows. Block light queries are shared across nearby parts within a single pass.
- The NPL (Neural Parallel Language) geometry builder drops zero-area faces at lathe seams, caps and poles. A 16 × 8 sphere now submits 224 triangles instead of 256. An eight-sector cylinder uses 32 triangles and a cone uses 16. Deformation retains the original vertex layout.

## Method

See [the reproduction commands](README.md). Apple M3 Pro, Chrome with hardware ANGLE Metal, Three.js 0.185.1. All cases use 1280 × 720 backing pixels. The historic native window was 1280 × 720 points on a Retina display with 2560 × 1440 backing pixels. The correction affects the test window only. The pre-change control below was remeasured at 720p. Do not compare the old 1440p figures to estimate savings.

The final comparison uses three rounds in one launch per backend, with independently rebuilt scenes and reversed control order on the second round. Each case discards 30 warm-up frames and measures 120 intervals. Three.js uses a fresh page per case. The control has no birds and keeps the same camera, courtyard, light and falling petals. The Paracraft test keeps the block world, shader preset 5, 2048 × 2048 shadow map, deferred shading and bloom. The browser cases include one synchronous pixel read each rendering turn. Metal-sync uses a separate offscreen target, full-frame GPU completion and a pixel read. Metal and OpenGL use the native window. They have different presentation costs.

The visual treatments differ. Paracraft uses PCSS, FXAA, local block lighting and animation LOD. Three.js uses PCF shadows and full-rate matrix updates. The camera and models are comparable, with differences in shading, tone mapping, highlights and motion sampling. Static images cannot prove equal animated quality. The figures are for rigid-part animation in an idle flock.

## Matched pre-change control

Cells give p50 milliseconds for a single 100-interval pre-change run and the median of the three new runs. OS and GPU clock variation can affect this comparison. Metal-sync was introduced for this investigation and has no pre-change row.

| Backend | Birds | Empty before | Empty now | Total before | Total now | Added before | Added now |
|---|---:|---:|---:|---:|---:|---:|---:|
| three | 12 | 3.00 | 2.60 | 3.45 | 2.90 | 0.45 | 0.25 |
| three | 100 | 3.20 | 2.60 | 5.10 | 4.25 | 1.90 | 1.65 |
| three | 1000 | 3.10 | 2.60 | 20.15 | 19.65 | 17.05 | 15.75 |
| web | 12 | 7.05 | 4.10 | 7.30 | 4.50 | 0.25 | 0.10 |
| web | 100 | 7.10 | 4.15 | 8.30 | 5.30 | 1.20 | 1.10 |
| web | 1000 | 7.10 | 4.20 | 16.55 | 12.10 | 9.45 | 7.80 |
| metal | 12 | 7.97 | 8.23 | 8.15 | 8.12 | 0.18 | 0.10 |
| metal | 100 | 8.14 | 8.14 | 8.20 | 8.24 | 0.06 | 0.11 |
| metal | 1000 | 8.06 | 8.20 | 8.37 | 8.17 | 0.31 | 0.06 |
| opengl | 12 | 3.17 | 2.46 | 3.63 | 2.55 | 0.46 | 0.11 |
| opengl | 100 | 2.90 | 2.50 | 4.68 | 2.95 | 1.78 | 0.41 |
| opengl | 1000 | 3.01 | 2.42 | 8.23 | 6.17 | 5.22 | 3.74 |

## Quality and gameplay checks

All 35 Mac CTest cases passed. The NPL regression suite passed 33 checks in the native and browser worlds, including cap picking and the counts for sphere, cylinder and cone triangles. The interaction tests verified takeoff, landing, block occlusion of clicks, the Code Block example and cleanup, plus joint-driven motion on Metal and OpenGL.

With the same paused 12-bird pose, switching between direct color and the fallback two-copy route gave zero mean absolute RGB difference in all three capture paths. Repeating the direct capture gave zero drift. This check isolates the copy change. A separate Metal development comparison across the filter rewrite gave mean absolute differences of 0.051, 0.043 and 0.051 on a 0–255 scale in the captured image. The maximum channel difference was 49. The latter comparison uses separate application launches and encoded captures, so it includes other sources of variation. The native QA client saved a 1024 × 576 image of the 1280 × 720 target. These checks do not prove equivalence to the Three.js rendering.

## Browser synchronization cost

These are median wall times around the end-of-turn readback, including any wait for queued rendering. They are diagnostics from the same cases, measured independently of the frame timer. They include driver and browser overhead. No time has been subtracted from the frame measurements.

| Backend | Birds | Empty readback p50 | Populated readback p50 |
|---|---:|---:|---:|
| three | 12 | 2.30 | 2.50 |
| three | 100 | 2.30 | 3.20 |
| three | 1000 | 2.30 | 10.10 |
| web | 12 | 2.90 | 3.10 |
| web | 100 | 2.90 | 3.50 |
| web | 1000 | 2.95 | 7.20 |

## Empty courtyard

| Renderer | Camera layout | Empty p50 | Empty p95 |
|---|---:|---:|---:|
| three | 12 | 2.60 [2.60, 4.30] | 4.50 [4.20, 6.60] |
| metal | 12 | 8.23 [8.00, 8.30] | 9.94 [9.73, 9.95] |
| metal-sync | 12 | 3.32 [3.28, 3.55] | 5.42 [5.28, 5.59] |
| opengl | 12 | 2.46 [2.40, 2.48] | 5.95 [5.79, 6.06] |
| web | 12 | 4.10 [4.00, 4.55] | 6.30 [5.90, 6.50] |
| three | 100 | 2.60 [2.60, 3.65] | 4.60 [4.20, 6.70] |
| metal | 100 | 8.14 [8.08, 8.27] | 9.42 [9.33, 9.71] |
| metal-sync | 100 | 3.22 [3.19, 3.27] | 5.21 [5.15, 5.27] |
| opengl | 100 | 2.50 [2.47, 2.57] | 6.17 [6.07, 6.45] |
| web | 100 | 4.15 [4.10, 4.30] | 6.40 [6.20, 6.60] |
| three | 1000 | 2.60 [2.60, 3.90] | 4.60 [4.40, 6.40] |
| metal | 1000 | 8.20 [8.11, 8.21] | 9.75 [9.46, 9.79] |
| metal-sync | 1000 | 3.25 [3.16, 3.28] | 5.13 [5.09, 5.14] |
| opengl | 1000 | 2.42 [2.39, 2.43] | 6.30 [6.22, 6.65] |
| web | 1000 | 4.20 [4.00, 4.30] | 6.40 [5.60, 6.40] |

## Frame intervals

Each cell gives the median of 3 runs in ms, with [minimum, maximum] across runs. Added time is the paired change in each percentile from the empty courtyard.

| Renderer | Birds | Total p50 | Total p95 | Added p50 | Added p95 |
|---|---:|---:|---:|---:|---:|
| three | 12 | 2.90 [2.80, 4.55] | 4.70 [4.60, 6.50] | 0.25 [0.20, 0.30] | 0.10 [-0.10, 0.50] |
| metal | 12 | 8.12 [8.10, 8.34] | 9.87 [9.63, 10.34] | 0.10 [-0.18, 0.11] | 0.14 [-0.32, 0.40] |
| metal-sync | 12 | 3.49 [3.36, 3.52] | 5.50 [5.38, 5.96] | 0.04 [-0.03, 0.21] | -0.04 [-0.08, 0.68] |
| opengl | 12 | 2.55 [2.55, 2.58] | 6.12 [5.73, 6.31] | 0.11 [0.09, 0.16] | 0.33 [-0.33, 0.36] |
| web | 12 | 4.50 [4.20, 4.60] | 6.30 [6.10, 6.50] | 0.10 [0.05, 0.50] | 0.00 [-0.20, 0.40] |
| three | 100 | 4.25 [3.80, 6.40] | 6.20 [5.70, 8.60] | 1.65 [1.20, 2.75] | 1.60 [1.50, 1.90] |
| metal | 100 | 8.24 [8.19, 8.44] | 9.57 [9.46, 9.60] | 0.11 [0.10, 0.17] | 0.15 [-0.24, 0.27] |
| metal-sync | 100 | 4.16 [4.15, 4.18] | 6.24 [6.21, 6.27] | 0.93 [0.91, 0.97] | 1.03 [0.94, 1.12] |
| opengl | 100 | 2.95 [2.90, 2.96] | 6.72 [6.42, 6.79] | 0.41 [0.39, 0.49] | 0.33 [0.26, 0.65] |
| web | 100 | 5.30 [5.00, 5.40] | 7.00 [6.90, 7.20] | 1.10 [0.90, 1.15] | 0.80 [0.30, 0.80] |
| three | 1000 | 19.65 [17.50, 21.35] | 24.40 [19.70, 24.40] | 15.75 [14.90, 18.75] | 18.00 [15.30, 19.80] |
| metal | 1000 | 8.17 [8.15, 8.45] | 9.57 [9.17, 9.59] | 0.06 [-0.06, 0.25] | -0.22 [-0.58, 0.13] |
| metal-sync | 1000 | 10.57 [10.28, 10.58] | 13.06 [12.66, 13.21] | 7.30 [7.12, 7.33] | 7.94 [7.52, 8.12] |
| opengl | 1000 | 6.17 [6.01, 6.21] | 9.09 [9.09, 9.14] | 3.74 [3.61, 3.78] | 2.79 [2.44, 2.92] |
| web | 1000 | 12.10 [11.50, 12.10] | 14.80 [14.40, 15.50] | 7.80 [7.50, 7.90] | 8.80 [8.40, 9.10] |

## Paired differences from Three.js

Positive values indicate slower frames. A range spanning zero has mixed results.

| Renderer | Birds | Total p50 | Total p95 | Added p50 | Added p95 |
|---|---:|---:|---:|---:|---:|
| metal | 12 | 5.22 [3.55, 5.54] | 5.03 [3.84, 5.17] | -0.15 [-0.48, -0.09] | -0.36 [-0.42, 0.50] |
| metal-sync | 12 | 0.56 [-1.03, 0.59] | 0.68 [-1.00, 1.36] | -0.16 [-0.28, -0.09] | 0.02 [-0.54, 0.58] |
| opengl | 12 | -0.32 [-2.00, -0.25] | 1.03 [-0.38, 1.71] | -0.11 [-0.19, -0.09] | 0.26 [-0.83, 0.43] |
| web | 12 | 1.40 [-0.05, 1.70] | 1.40 [-0.20, 1.90] | -0.10 [-0.25, 0.25] | -0.10 [-0.70, 0.50] |
| metal | 100 | 4.19 [1.84, 4.39] | 3.37 [1.00, 3.76] | -1.48 [-2.65, -1.09] | -1.63 [-1.74, -1.45] |
| metal-sync | 100 | -0.09 [-2.25, 0.38] | 0.07 [-2.36, 0.51] | -0.68 [-1.82, -0.29] | -0.56 [-0.87, -0.48] |
| opengl | 100 | -1.35 [-3.45, -0.84] | 0.22 [-1.81, 1.02] | -1.24 [-2.37, -0.71] | -1.34 [-1.57, -0.85] |
| web | 100 | 0.75 [-1.00, 1.50] | 0.80 [-1.40, 1.20] | -0.75 [-1.65, -0.05] | -1.10 [-1.20, -0.80] |
| metal | 1000 | -11.48 [-13.20, -9.05] | -14.81 [-14.83, -10.53] | -15.69 [-18.81, -14.65] | -18.22 [-19.67, -15.88] |
| metal-sync | 1000 | -9.07 [-10.78, -7.22] | -11.19 [-11.74, -6.64] | -8.45 [-11.42, -7.78] | -10.48 [-11.68, -7.36] |
| opengl | 1000 | -13.44 [-15.34, -11.33] | -15.31 [-15.31, -10.56] | -11.97 [-15.14, -11.16] | -15.56 [-17.01, -12.38] |
| web | 1000 | -7.55 [-9.25, -6.00] | -8.90 [-9.60, -5.30] | -7.85 [-10.95, -7.40] | -8.90 [-11.40, -6.50] |

## Timing checks

Each entry counts paired rounds at or below the reference. All four columns must pass at all sizes. Visual review is separate.

| Renderer | Birds | Total p50 | Total p95 | Added p50 | Added p95 |
|---|---:|---:|---:|---:|---:|
| metal | 12 | 0/3 | 0/3 | 3/3 | 2/3 |
| metal-sync | 12 | 1/3 | 1/3 | 3/3 | 1/3 |
| opengl | 12 | 3/3 | 1/3 | 3/3 | 1/3 |
| web | 12 | 1/3 | 1/3 | 2/3 | 2/3 |
| metal | 100 | 0/3 | 0/3 | 3/3 | 3/3 |
| metal-sync | 100 | 2/3 | 1/3 | 3/3 | 3/3 |
| opengl | 100 | 3/3 | 1/3 | 3/3 | 3/3 |
| web | 100 | 1/3 | 1/3 | 3/3 | 3/3 |
| metal | 1000 | 3/3 | 3/3 | 3/3 | 3/3 |
| metal-sync | 1000 | 3/3 | 3/3 | 3/3 | 3/3 |
| opengl | 1000 | 3/3 | 3/3 | 3/3 | 3/3 |
| web | 1000 | 3/3 | 3/3 | 3/3 | 3/3 |

## Build fingerprints

The harness records file hashes alongside the local raw frames.

| File | SHA-256 |
|---|---|
| `Paracraft` | `d72a5e91ca61eef548f8b9020925745758f2105540ee79f4f90d2cf58ef76502` |
| `ParaCraftSingleThread.wasm` | `063e36bf62eef4889f8bc6b28345dc35491bff9e3dc53ffac99db3b7fee4377e` |
| `Scene3DCourtyard.lua` | `d375ea30e25c8e214b45b6080e820d608f553f73b70eff912c62e070dc5a28b8` |
| `Geometry.lua` | `43b1ce536d036819241cbddaa4d8b38d3aff6507ff52dff6161e44aaa5af7bdd` |
| `FancyPostProcessing.lua` | `2e94c471c5aad206d07ee707734f7d9ad511a8d8ff3226f8a8f45e51b3abda65` |
| `courtyard.js` | `bb3ea2a7d74f8ed8a8a1901a86dcbb106c801ae327bf4b6407a252bb203fe65a` |
| `instancing.js` | `7249affe32e7ef5eb05e8a9c2c095a6436291e792f2731e850955da9d334a47c` |
| `benchmark.py` | `eb41c5c8c7a4de7b8aa49d2d8da41f5e432ed5683e06dc71c73d29755bddc9c9` |
