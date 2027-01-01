# Scene3D physical materials

## Visual checks

The [Film courtyard](../../../ParaEngine/paraworld/script/test/Scene3DLanterns.lua) ran in an isolated Paracraft world on Apple M3 Pro hardware. Both Mac renderers and WebGL 2 in Chrome 159 used 1786 × 782 backing, depth and HDR targets. Preset 9, a 2048 × 2048 shadow map, temporal processing and bloom were active. The twelve birds and their surroundings produced 901–902 visible shape instances and 122 Scene3D draws across passes. The count varies as petals move.

- All 39 in-world checks passed on each renderer. They include Code Block creation and cleanup, cloning, changing a physical finish back to plain paint, independent emission and rejecting invalid material and light inputs.
- The seven test spheres used a single geometry. The two boxes and seven spheres required six draws including shadows. Red and blue emitters stayed distinct on a black base. The glossy teal sphere had a brighter highlight than the matte one. Sheen lifted the color on the third teal sphere.
- The Metal renderer cleared dead texture bindings during repeated preset changes. All 35 Mac CTest cases passed. The Metal input test also exercised the Looks example and checked that a wall intercepts clicks.

See the [NPL material API](../../../ParaEngine/paraworld/docs/scene3d.md#materials-and-lights) and [capture instructions](README.md#film-materials).

## Frame times after the material change

The [performance courtyard](../../../ParaEngine/paraworld/script/test/Scene3DCourtyard.lua) uses preset 5 at 1280 × 720. It includes the new per-instance layout and emissive lights. It has a simpler flock and fewer lighting effects than the Film demo. These timings cannot establish Film performance or equal visual quality.

Each cell gives the median over three runs in milliseconds, with 100 frame intervals per case after 30 warm-up frames. Added time is the difference within each run between the populated scene and its matching empty camera view, then the median across runs. The last column counts runs that met the Three.js reference for all four timings at once.

| Renderer | Birds | Empty p50 | Total p50 | Added p50 | Total p95 | Added p95 | Passing runs |
|---|---:|---:|---:|---:|---:|---:|---:|
| Three.js | 12 | 3.30 | 4.20 | 0.90 | 5.50 | 0.40 | ref |
| WebAssembly | 12 | 5.10 | 5.20 | 0.50 | 7.30 | 0.50 | 0/3 |
| Metal offscreen | 12 | 5.04 | 5.97 | 0.52 | 8.43 | 0.13 | 0/3 |
| Metal window | 12 | 8.13 | 8.13 | -0.01 | 9.44 | -0.34 | 0/3 |
| Mac OpenGL | 12 | 2.61 | 2.69 | 0.12 | 7.23 | 0.24 | 0/3 |
| Three.js | 100 | 3.85 | 4.90 | 1.55 | 6.50 | 1.40 | ref |
| WebAssembly | 100 | 4.85 | 6.50 | 1.65 | 9.00 | 1.80 | 0/3 |
| Metal offscreen | 100 | 6.23 | 7.73 | 1.59 | 9.63 | 1.04 | 0/3 |
| Metal window | 100 | 8.17 | 8.15 | -0.02 | 9.54 | 0.08 | 0/3 |
| Mac OpenGL | 100 | 2.50 | 3.82 | 1.36 | 8.02 | 0.72 | 0/3 |
| Three.js | 1000 | 3.60 | 20.30 | 16.75 | 22.70 | 17.10 | ref |
| WebAssembly | 1000 | 4.80 | 15.85 | 11.20 | 20.40 | 13.00 | 3/3 |
| Metal offscreen | 1000 | 5.91 | 16.94 | 10.61 | 20.76 | 12.47 | 3/3 |
| Metal window | 1000 | 8.21 | 8.30 | 0.09 | 9.12 | -0.36 | 3/3 |
| Mac OpenGL | 1000 | 2.62 | 8.27 | 5.62 | 12.03 | 5.73 | 3/3 |

All four Paracraft paths passed the four timing checks at 1,000 birds in all three rounds. None passed all checks in one round at 12 or 100 birds. The empty Web view at 12 birds took 5.10 ms, already more than the 4.20 ms Three.js total. OpenGL had a faster median at those two sizes but slower 95th-percentile total times.

Both browser games use one synchronous WebGL readback per rendering turn. Metal offscreen waits for GPU completion. Windowed Metal includes display scheduling. Negative added times indicate sampling variation. Do not use these numbers to attribute a change to one shader. The [earlier build](optimization.md) was timed separately.

Reproduce with the [loopback servers](README.md#build-and-run) running. Executable SHA-256 prefixes were `70f6c310a122` on Mac and `2431e05d1044` on Web.

```sh
python3 tests/scene3d/benchmark.py --out build/paracraft-qa/scene3d/material-run --mode sync --frames 100 --require-direct --runs 3 --runs-per-launch 3 --backends three metal-sync web opengl metal
python3 tests/scene3d/report.py build/paracraft-qa/scene3d/material-run
```
