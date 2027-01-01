# Paracraft Scene3D implementation and measurements

> **Measurement correction.** See [the updated 720p results](optimization.md). The historical native figures below used a 1280 × 720 point window on a Retina display, with 2560 × 1440 render targets. Browser renders were 1280 × 720. Do not use the historical native numbers to estimate performance gains at matched resolution.

## What ships in these working trees

The engine adds a main-runtime scene registry, batched NPL (Neural Parallel Language) bindings, a retained hierarchy and indexed instancing through the render device. It renders in the world’s shadow, opaque and translucent stages. Each rigid instance carries an affine transform, color and surface data. The NPL layer creates indexed geometry once per parameter set. Edited nodes submit together. Native playback samples transforms without an NPL callback per part. Parents update before children. A group’s projected radius selects full, 30 or 15 Hz target sampling with hysteresis. Animation time advances between samples. Rendering and picking use the evaluated pose.

Code Blocks and Mods share the [NPL interface](../../../ParaEngine/paraworld/docs/scene3d.md). Code Blocks register cleanup on stop. The in-world example is in **Looks → Create a 3D scene**. Ray tests use scene-space bounds and intersect individual triangles. Pointer selection respects the world pick distance. Two-bone inverse kinematics and CPU skinning support a separate procedural walking character. Weighted meshes use private vertex buffers and are outside the rigid instancing figures below.

## Workload and limitations

See [reproduction instructions](README.md). The measurements used Apple M3 Pro, Chrome 159.0.8154.113 with hardware ANGLE Metal, WebGL2 on the WebAssembly build, and native Metal and OpenGL. The comparison used Three.js 0.185.1, a 1280 × 720 viewport, preset 5 in Paracraft, 30 warm-up frames, 84 measured intervals per case and five rounds with reversed platform order on alternate rounds. Each population has a separate zero-bird control at its own angle. The first browser round overlapped part of a short native setup check. Run ranges retain outliers. The comparison captures idle flocks with independent phases and a stationary camera. Interaction and camera changes are tested separately.

The browser test includes one synchronous pixel read per rendering turn for both games. Native timing is uncapped and does not include that read. **Native and browser timings do not have identical synchronization costs.** The browser reference uses instancing and updates matrices every frame. The Paracraft game uses automatic visual sampling. The games share modeling dimensions and framing, with differences in tessellation, shading, exposure, reflections, shadow filtering and motion sampling. These numbers cannot establish equal-quality parity. No separate GPU timer result is claimed.

## Authoring comparison

Counted with tiktoken 0.14.0 and o200k_base using [authoring.py](authoring.py). The reference includes all its shape and material helpers. The separate instancing adapter is excluded from the readable example. Both examples include their own setup, effects, motion and input. These are two authored implementations of one brief, so the result does not estimate the savings for an arbitrary game.

| Feature | NPL tokens | Three.js tokens |
|---|---:|---:|
| Setup and helpers | 151 | 881 |
| Bird and motion | 758 | 814 |
| Scenery and petals | 1,310 | 1,229 |
| Flock and interaction | 490 | 556 |
| **Total** | **2,709** | **3,480** |
| Nonblank code lines | 147 | 234 |

The NPL game used 77.8% of the reference token count. Most of the difference came from setup. The NPL scenery section was 81 tokens longer.

## Reading the results

**The all-platform performance gate remains open.** In Chrome the WebAssembly version used less time at 1,000 birds in all five synchronized pairs. Its median total time at 12 and 100 was higher. At 100, the median extra time for birds was lower. The 12-bird result illustrates why the full-world comparison matters. Even the empty Paracraft courtyard exceeded the complete Three.js 12-bird game. Reducing the bird cost to zero would still leave a gap.

The Metal and OpenGL captures show the same model assemblies and lighting design. Native frame intervals in these runs are higher for the small flocks than the browser reference. Several late runs slowed substantially across renderers. The ranges below include them. The large-flock results are promising, but the native runs use a different presentation path. They do not demonstrate parity. The next profiling work should isolate presentation, world postprocessing and shadow costs using backend GPU timings.

The 1,000-bird Paracraft scene usually submitted about 32,335 visible mesh instances, including the courtyard. The native scene counters reported 98 draw calls across color and shadow passes, versus 68 without birds. These are Scene3D counts. The host world's other draws are separate. In a separate single Metal stress probe, 10,000 birds reached 320,334 visible instances in 98 calls with 48.83 ms p50 and 54.46 ms p95 over 30 measured frames. That short probe ran during development and is outside the acceptance matrix.

## Frame intervals

Each cell gives the median of 5 runs in ms, with [minimum, maximum] across runs. Added time is the paired change in each percentile from the empty courtyard.

| Renderer | Birds | Total p50 | Total p95 | Added p50 | Added p95 |
|---|---:|---:|---:|---:|---:|
| three | 12 | 3.25 [2.90, 4.45] | 4.80 [4.30, 12.90] | 0.20 [-0.05, 1.00] | 0.20 [-1.10, 2.70] |
| metal | 12 | 14.11 [13.55, 19.12] | 16.29 [15.71, 24.80] | 0.12 [-0.88, 0.53] | 0.19 [-0.82, 0.88] |
| opengl | 12 | 10.22 [10.03, 18.29] | 13.77 [13.11, 27.35] | 0.10 [-0.57, 1.01] | -0.81 [-2.92, 3.12] |
| web | 12 | 7.50 [5.70, 12.00] | 10.00 [7.70, 18.30] | 0.30 [0.00, 1.05] | 1.00 [0.30, 3.60] |
| three | 100 | 4.30 [4.10, 7.30] | 5.90 [5.50, 13.00] | 1.60 [1.30, 3.55] | 1.40 [0.20, 1.90] |
| metal | 100 | 13.95 [13.46, 20.51] | 16.00 [15.13, 27.82] | 0.61 [-0.86, 1.41] | 0.47 [-2.31, 2.73] |
| opengl | 100 | 11.13 [10.64, 18.92] | 15.11 [14.59, 24.21] | 0.22 [-0.10, 1.12] | 0.12 [-3.44, 3.93] |
| web | 100 | 8.45 [6.90, 12.30] | 10.80 [8.50, 16.20] | 1.10 [0.75, 2.10] | 0.90 [0.50, 2.80] |
| three | 1000 | 18.45 [17.80, 26.35] | 20.60 [19.40, 32.70] | 15.15 [15.00, 22.70] | 16.00 [15.10, 20.80] |
| metal | 1000 | 18.07 [16.50, 24.60] | 19.83 [17.76, 31.16] | 4.58 [3.40, 5.02] | 4.69 [2.98, 8.99] |
| opengl | 1000 | 14.38 [12.60, 21.24] | 17.49 [16.29, 37.09] | 3.76 [1.92, 4.18] | 3.08 [1.71, 11.58] |
| web | 1000 | 15.90 [14.05, 20.70] | 19.20 [17.80, 26.80] | 8.80 [8.45, 9.30] | 10.60 [7.60, 13.10] |

## Paired differences from Three.js

Positive values indicate slower frames. A range spanning zero has mixed results.

| Renderer | Birds | Total p50 | Total p95 | Added p50 | Added p95 |
|---|---:|---:|---:|---:|---:|
| metal | 12 | 11.11 [10.41, 15.36] | 11.89 [10.92, 13.09] | -0.13 [-1.88, 0.56] | 0.67 [-3.52, 1.09] |
| opengl | 12 | 7.23 [6.28, 13.84] | 9.47 [2.31, 14.45] | -0.05 [-0.82, 0.15] | -0.81 [-5.62, 3.02] |
| web | 12 | 4.50 [2.45, 8.15] | 3.40 [3.20, 5.60] | 0.10 [-0.25, 0.15] | 0.90 [0.10, 1.60] |
| metal | 100 | 9.84 [9.16, 14.11] | 10.50 [9.23, 14.82] | -0.83 [-4.41, -0.06] | -0.93 [-4.01, 2.53] |
| opengl | 100 | 6.83 [5.24, 11.62] | 9.21 [2.29, 11.21] | -1.50 [-3.33, -0.18] | -1.18 [-5.14, 2.53] |
| web | 100 | 4.15 [2.80, 6.60] | 3.20 [2.70, 4.90] | -0.45 [-1.90, 0.50] | -0.50 [-1.00, 1.50] |
| metal | 1000 | -1.70 [-2.44, 0.27] | -1.81 [-2.26, 0.43] | -11.65 [-18.12, -9.98] | -12.12 [-16.08, -10.71] |
| opengl | 1000 | -5.06 [-11.75, -3.87] | -2.21 [-15.56, 6.09] | -13.23 [-18.60, -11.29] | -12.43 [-17.41, -8.22] |
| web | 1000 | -4.40 [-6.00, -1.90] | -2.70 [-5.90, -0.20] | -6.60 [-14.25, -6.20] | -7.70 [-9.70, -4.50] |

## Separate diagnostics

- A normal-paced browser check clustered around 16.7 ms. At 1,000 birds the medians were 16.9 ms for Paracraft and 16.7 ms for Three.js. Pacing obscured the underlying difference. The five-round table uses the synchronized diagnostic mode instead.
- A separate native probe advanced the 41,402-node courtyard 120 times at a fixed 1/60 second without drawing inside that loop. Pose and bounds updates took about 1.2–1.3 ms per step at 1,000 birds. This excludes GPU work, scripting outside the loop and presentation. A 12-character wing deformation probe reached 136 total scene draws with its private skin buffers. This is a CPU fallback. An instanced GPU skinning implementation and a full weighted crowd performance comparison remain open.
- In a separate Metal probe the empty block world took 8.3 ms at preset 2 and 20.1 ms at preset 5. Adding the empty courtyard at preset 5 yielded 20.6 ms. Other QA was active during this diagnostic. It indicates where to profile next, without isolating individual shaders. Lower presets were excluded from the acceptance comparison.
- The original readable and instanced Three.js first frames differed by less than one 8-bit level per channel on average. This check compares the two JavaScript renderers only.
- All 35 macOS CTest cases passed. The in-world NPL regression suite reached 30 checks with the final foot-orientation test. The five-round measurements ran before that extra test was added. The rigid benchmark does not use the two-link solver. The Mac input checks exercised a complete press and release, flight and landing, an actual wall occluding the bird and the clickable Looks example. The Code Block harness uses the real compiler and coroutine with a test host entity.
- The Mac executable and WebAssembly hashes for the five rounds are respectively `c4200978ab76974a382251753542c3fc9c2e90fd00e03d11397051d5e0de1dc5` and `8d72471e7d7479dab882ee6bed2897e905c85306395f77bd2042bb27ed887c4b`. The working trees were based on engine `defe1cbb94` and ParaWorld `3f61675ee5`.
- Windows hardware verification, device loss and restoration, GPU stage timings and a separate large animated skin test remain outstanding. The original comparison used one point light in addition to world lighting. [Physical materials](README.md#film-materials) now support four. Transparent sorting is per scene. Rendering requires instancing support.
- Chrome could download Project 530 but reported that the project could not be saved locally. The project-specific regression is unverified. The same WebGL2 shader assertions ran on the isolated superflat world using hardware Chrome. All 17 preset requests and both resize checks passed, including the expected rejection of unsupported levels 10 and 11.
