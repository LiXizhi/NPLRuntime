# Automatic geometry detail and Web rendering cost

## What changed

Scene3D chooses geometry from the size of a shape on the screen. One set of shared meshes serves large and small scenes, including shapes built by Code Blocks and Mods. The WebGL device also avoids repeated state changes in the ordinary world renderer. A separate test runs that renderer with no Scene3D geometry.

See [the Scene3D renderer](../../NPLRuntime/ParaEngine/3dengine/Scene3D/Renderer.cpp), [WebGL device](../../NPLRuntime/RenderSystem/opengl/RenderDeviceOpenGL.cpp), [Film compositor](../../NPLRuntime/ParaEngine/shaders/fx/composite.fx) and [NPL primitive builder](../../../ParaEngine/paraworld/script/ide/System/Scene/Scene3D/Geometry.lua).

**The 1,000-bird result is consistent across the synchronized Mac and Web comparisons. Smaller scenes still vary.** At 1,000 birds every paired round beat Three.js on added p50 and p95. At 12 and 100, Metal beat both medians but lost one paired round at each size. Web met both added-time medians in the browser repeat and missed one or both in the main series. Total Web times still trailed Three.js at the two smaller sizes in both series.

## Film 9 on Apple M3 Pro

The benchmark ran at 1786 × 782 on macOS 26.6.2 with Chrome 159.0.8154.113 and Three.js 0.185.1. The SHA-256 prefixes are `ce986a974b2f` for Web and `c77ee841439c` for Mac. Times are in milliseconds. The last column counts rounds that matched or beat Three.js on **both added-time measures in the same round**.

| Birds | Renderer | Empty p50 | Total p50 | Total p95 | Added p50 | Added p95 | Both |
|---:|---|---:|---:|---:|---:|---:|---:|
| 12 | Three.js | 5.75 | 6.20 | 8.00 | 0.45 | 0.50 | — |
| 12 | Web | 7.10 | 8.10 | 22.70 | 1.30 | 2.20 | 1/3 |
| 12 | Mac Metal offscreen | 4.39 | 4.78 | 6.21 | 0.33 | 0.17 | 2/3 |
| 12 | Mac OpenGL | 4.92 | 5.33 | 9.17 | 0.28 | 1.15 | 0/3 |
| 12 | Mac Metal window | 8.26 | 8.27 | 9.72 | 0.01 | -0.15 | 3/3 |
| 100 | Three.js | 4.80 | 6.45 | 8.50 | 1.65 | 2.40 | — |
| 100 | Web | 6.95 | 8.10 | 12.80 | 1.30 | 4.40 | 1/3 |
| 100 | Mac Metal offscreen | 4.67 | 5.46 | 7.02 | 1.15 | 0.97 | 2/3 |
| 100 | Mac OpenGL | 4.98 | 5.75 | 8.82 | 0.77 | 0.21 | 3/3 |
| 100 | Mac Metal window | 8.21 | 8.25 | 9.99 | 0.09 | -0.07 | 3/3 |
| 1,000 | Three.js | 4.60 | 17.60 | 20.00 | 12.75 | 13.30 | — |
| 1,000 | Web | 6.90 | 14.80 | 17.10 | 8.20 | 8.80 | 3/3 |
| 1,000 | Mac Metal offscreen | 4.37 | 10.45 | 12.28 | 6.13 | 6.72 | 3/3 |
| 1,000 | Mac OpenGL | 5.26 | 7.63 | 10.37 | 2.34 | 1.44 | 3/3 |
| 1,000 | Mac Metal window | 8.21 | 8.46 | 9.31 | 0.18 | -0.26 | 3/3 |

## What changed on Web

The earlier Web build (`aad4bd20a442`) runs the same scripts and already includes reduced indirect lighting. The full-geometry control is the new build with geometry LOD and unit-mesh sharing disabled. Draw and triangle counts combine the color and shadow passes.

| Birds | Earlier empty p50 | New empty p50 | Earlier total p50 | New full p50 | New auto p50 | Draws full → auto | Triangles full → auto |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 12 | 6.80 | 7.10 | 7.40 | 7.35 | 8.10 | 122 → 82 | 400,444 → 281,624 |
| 100 | 7.25 | 6.95 | 9.10 | 9.05 | 8.10 | 122 → 81 | 3,014,948 → 1,080,844 |
| 1,000 | 6.80 | 6.90 | 24.40 | 24.45 | 14.80 | 122 → 78 | 29,712,548 → 4,630,864 |

The large flock benefited most. Automatic detail reduced submitted Web triangles by 84.4% at 1,000 birds. The median paired reduction in total frame time was 9.55 ms on Web and 9.67 ms on synchronized Metal. The 12-bird Web control was faster than the automatic path during this run. Even with fewer calls, the base world did not consistently get faster.

The Web readback p95 reached 18.3 ms in the empty 12-bird layout and 22.9 ms in the populated 100-bird layout. In the last round the empty 1,000-bird layout took 14.75 ms at p50 while the populated scene took 14.80 ms. This illustrates why a single subtraction can be misleading. The results include those samples. The synchronized tests are the primary comparison. Windowed Metal often stayed close to an 8.3 ms display interval.

## Six-round browser repeat

The main Web series showed large readback spikes even in the empty courtyard. A second series used the same binaries, settings and scene files, with the normal automatic setting throughout. Each browser ran three rounds of 150 frames per case, then another three rounds with the browser order reversed. All six rounds are included. The repeat has its own Three.js measurements.

| Birds | Browser | Empty p50 | Total p50 | Total p95 | Added p50 | Added p95 | Both |
|---:|---|---:|---:|---:|---:|---:|---:|
| 12 | Three.js | 4.40 | 4.90 | 6.90 | 0.58 | 0.70 | — |
| 12 | Web | 6.65 | 6.95 | 8.80 | 0.28 | 0.35 | 4/6 |
| 100 | Three.js | 4.28 | 6.10 | 7.95 | 1.85 | 2.30 | — |
| 100 | Web | 6.60 | 8.10 | 9.75 | 1.50 | 1.35 | 6/6 |
| 1,000 | Three.js | 4.40 | 17.20 | 18.55 | 12.80 | 12.75 | — |
| 1,000 | Web | 6.60 | 14.82 | 17.45 | 8.12 | 9.05 | 6/6 |

The empty Web courtyard still costs 2.20–2.32 ms more at p50 than Three.js in the repeat. Reducing the cost of the background has a direct effect on total time. A saving common to both versions of the courtyard cancels out when measuring the added cost of the flock.

## Checks outside the courtyard

[The block-world test](web_world_cost.py) creates a stepped wall with the normal player, shadows, terrain and HUD at 1280 × 720. It uses the engine frame timer with zero Scene3D draws. Each Web build ran five rounds of 180 frames. Per-frame WebGL calls were counted separately afterward.

| Web measurement | Previous | Current |
|---|---:|---:|
| p50 in ms [range] | 6.70 [6.50, 7.10] | 6.50 [6.50, 7.00] |
| p95 in ms [range] | 8.10 [7.90, 8.90] | 8.00 [7.80, 9.50] |
| Framebuffer texture attachments | 68 | 24 |
| Draw buffer selections | 18 | 7 |
| Buffer bindings | 246 | 246 |
| Vertex attribute pointers | 802 | 802 |
| Indexed + array draws | 155 + 36 | 155 + 36 |

The timing ranges overlap. The reduction in WebGL state changes is reproducible in this scene. The timing data alone do not establish a general speedup. The player was at a slightly different idle pose in the two captures. The full-frame mean difference was 0.69 per 8-bit channel.

[The mixed-world tests](lod.py) use a separate 1280 × 720 world on WebGL 2, Mac OpenGL and Mac Metal. They load the public NPL API directly. All three backends passed.

- Seven close-up ellipsoids had distinct axes and finishes and a 23-segment, 13-ring mesh. Draws went from 7 to 1, retaining all 3,864 triangles. The full-frame mean difference was 0.07 per channel.
- A kinetic sculpture contained 201 shapes under rotating, nonuniformly scaled groups. The renderer reduced 187 smooth ellipsoids and retained the boxes, cylinder, cone and custom profile. Calls went from 382 to 12 and triangles from 359,624 to 50,176–50,280, including shadows. Mean differences were 0.15–0.17 per channel.
- In the five-object test the camera moved through a switch point and reversed one step. The current level held. The opt-out, translucent, mirrored and deliberately faceted objects kept their detail. The test checked ray distances, disabling and re-enabling LOD, wall occlusion under presets 1, 5 and 9, and returning to the player view.

The native suite passed all 35 tests. The Film benchmark ran 45 NPL checks on each current Paracraft backend. The Web material test passed the emissive color, finish, flight and preset checks. The Mac interaction test confirmed that a wall intercepted clicks, a Code Block started a hop and released its scene on stop, and a weighted mesh still responded to joint motion. These checks cover the tested paths on this Mac. Windows, DirectX and mobile hardware were not measured.

## Image comparison

The main suite captured 54 PNGs. I checked the same camera and the same frozen animation time on Web and Mac against the full-geometry controls and the Three.js export. The eyes, feather layers, railings and lanterns retain their silhouettes. The lighting implementations differ most visibly in shadow placement, the brightness of the floor and small reflections.

Each entry below gives mean absolute difference / 99th percentile across all 8-bit RGB channels in the full frame. The averages include the background. They do not bound the change at a single highlight or during a transition.

| Birds | Web vs full | Mac Metal offscreen vs full | Web vs Three.js | Mac Metal offscreen vs Three.js |
|---:|---:|---:|---:|---:|
| 12 | 0.06 / 1 | 0.06 / 1 | 4.63 / 19 | 4.86 / 19 |
| 100 | 0.30 / 7 | 0.30 / 7 | 5.60 / 23 | 5.87 / 25 |
| 1,000 | 0.91 / 21 | 0.90 / 20 | 6.15 / 33 | 6.56 / 37 |

The previous build and the current build with automatic detail disabled differed by less than 0.01 per channel on average in each populated view. This check isolates changes outside geometry LOD under these lighting conditions.

## How detail is chosen

The new geometry path runs inside Scene3D. It takes the current viewport size, projection and transformed bounds as inputs on each draw. The camera and the shadow map each choose a level, with a small hysteresis band to reduce switching as objects move. The switch points use an approximate quarter-pixel chord error for a circular arc. This is a sizing heuristic. Perspective, shear, partial coverage, shadows and small highlights can cause larger pixel differences. No draw is suppressed for being small.

Each scene builds a unit sphere on first use for each pair of segment and ring counts. This batches shapes of different dimensions and materials even at full detail. Ellipsoid axes are folded into the instance transform. The shader's inverse transpose handles nonuniform scales. Detail never exceeds the supplied segment and ring counts. Picking, bounds and skin weights use the authored mesh. A low-poly shape, custom profile, reversed winding, transparent mesh, skinned surface or unsafe projection stays on the original path. The implementation currently reduces smooth spheres and ellipsoids. It has no mesh decimator for arbitrary assets. ParaX, BMax and block mesh selection are unchanged.

The [NPL API](../../../ParaEngine/paraworld/docs/scene3d.md#automatic-geometry-detail) exposes scene and primitive opt-outs. Animation sampling has its own control. The same selection runs at every object count and resolution. The test scene scripts and fixture data live outside the renderer.

## Base rendering

WebGL2 combines intermediate stream offsets before submitting vertex attributes for a draw. It tracks whether a framebuffer previously used multiple render targets, so it can keep a single color attachment across rebinds. The engine still detaches the other targets when leaving MRT. This applies to the normal render device. The OpenGL state changes are guarded by `__EMSCRIPTEN__`.

The Film compositor can return the resolved physical material color before evaluating water and terrain effects. The shortcut requires a physical G-buffer pixel, successful depth-aware reconstruction, volumetric lighting, no active probe blend, no debug view, no submersion and no outstanding sharp reflection. The existing shader handles disocclusions, strong reflections and other surfaces. The lighting kernels, bloom atlas, render resolution, sun shadow resolution and FXAA stay unchanged.

## Measurement

The Three.js renderer uses the complete authored geometry from the same NPL (Neural Parallel Language) builders. Both renderers use the [Film lighting setup](film.md#matched-workload). Each empty courtyard retains the same camera, 545 environment components and moving petals. The Three.js shader approximates the engine lighting. Its shadow projection and temporal processing differ. The full-geometry capture on the same engine build isolates the visual effect of geometry selection and batching.

The main suite uses three rounds of 150 timed frames after 30 warm-up frames in each case. It reverses the order on alternating rounds. All per-size timing entries are medians across rounds. Added time subtracts the corresponding empty interval in each round before taking the median. Subtracting p95 estimates the difference in the two tails. It does not give a percentile of individual paired frames. The two browser paths use Chrome with a one-pixel synchronous readback. Metal offscreen waits for completion. Windowed Metal and OpenGL include presentation behavior and may overlap CPU and GPU work. See [the benchmark method](README.md) for details.

## Reproduction

Follow the [build and server setup](README.md#build-and-run) and install the Python dependencies in [Film 9](film.md#reproducing-the-comparison). Use a new output directory and run each command separately. Keep the candidate in the canonical Mac and Web directories. For the earlier Web comparison, serve a staged copy of the previous Web client at port 18320 as described in the Film setup. The old client in this comparison already has the reduced indirect lighting pass.

```sh
out=build/paracraft-qa/scene3d/film/lod
python3 tests/scene3d/export_film.py
python3 tests/scene3d/benchmark.py --film --out "$out/baseline-web" --mode sync --frames 150 --runs 3 --runs-per-launch 3 --require-direct --web http://127.0.0.1:18320 --backends web
python3 tests/scene3d/report.py "$out/baseline-web" > "$out/baseline-web/report.md"
python3 tests/scene3d/benchmark.py --film --out "$out/final" --mode sync --frames 150 --runs 3 --runs-per-launch 3 --require-direct --backends three web metal-sync opengl metal --compare-lod
python3 tests/scene3d/report.py "$out/final" > "$out/final/report.md"
python3 tests/scene3d/benchmark.py --film --out "$out/repeat" --mode sync --frames 150 --runs 6 --runs-per-launch 3 --require-direct --backends three web
python3 tests/scene3d/report.py "$out/repeat" > "$out/repeat/report.md"
python3 tests/scene3d/web_world_cost.py --out "$out/world"
python3 tests/scene3d/lod.py --out "$out/mobile"
python3 tests/scene3d/materials.py --out "$out/finishes" --backends web
python3 tests/scene3d/verify.py --out "$out/interaction"
python3 tests/scene3d/film_movie.py --out "$out/camera"
python3 tests/scene3d/film_check.py "$out/final" --viewer > "$out/final/quality.md"
```

Open `final/index.html` in a browser to compare frozen captures with a draggable divider. Select **Full geometry** to isolate LOD, or **Three.js** to compare the two lighting implementations. The MP4 is captured separately at a fixed simulation step and does not measure frame time. The viewer links to the repeat, block world and other scene reports if they exist when it is generated.
