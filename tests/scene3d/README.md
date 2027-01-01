# Scene3D courtyard comparison

The game runs inside the active Paracraft block world. The companion checkout contains [the NPL reference](../../../ParaEngine/paraworld/docs/scene3d.md), [the courtyard](../../../ParaEngine/paraworld/script/test/Scene3DCourtyard.lua), [a weighted character](../../../ParaEngine/paraworld/script/test/Scene3DRig.lua) and [the in-world checks](../../../ParaEngine/paraworld/script/test/TestScene3D.lua). Use matching versions of both repositories. The application has no Three.js dependency.

See [shared deferred lighting and moving point light tests](points.md) for the current HDR path. See [the material build results](materials.md) for visual checks and timing gaps. The [earlier matched-resolution analysis](optimization.md) used the original instance layout before physical materials.

## Film materials

[Lanterns at dusk](../../../ParaEngine/paraworld/script/test/Scene3DLanterns.lua) is a separate 12-bird visual example using preset 9. Run the following NPL (Neural Parallel Language) in a test world. This changes graphics settings, the player, camera and toolbar. To keep the current world settings, call `Scene3DLanterns.build(scene)` on an existing Scene3D scene.

```npl
NPL.load("(gl)script/test/Scene3DLanterns.lua")
local scene = Scene3DLanterns.start(9)
```

After building and starting the Paracraft server below, run `python3 tests/scene3d/materials.py --out build/paracraft-qa/scene3d/film` with a fresh output directory. Use `--backends metal opengl` to run just the Mac tests. The test checks 1786 × 782 backing, depth and HDR sizes, Film and temporal processing, center picking, flight, repeated preset changes and seven finishes sharing one sphere geometry. It checks the color of the red and blue emitters independently of the base paint, compares the highlight on glossy and matte teal spheres, and checks the sheen response. Add `--movie` to record a six-second flight at 24 frames per second on each selected Mac renderer. Check the idle, flight and material captures alongside the JSON statistics. The native screenshot service scales previews to 1024 pixels wide. The Web capture retains the full drawable size.

See [automatic geometry LOD results and compatibility checks](lod.md) and the [earlier Film 9 lighting experiment](film.md). Use `Scene3DLanterns.start(9,100)` or `Scene3DLanterns.start(9,1000)` for the crowd layouts. The original benchmark without `--film` still runs the preset 5 courtyard.

## Build and run

From the engine repository root on macOS, build the canonical client and browser targets. Use the normal SDK and Boost setup described in [the web workflow](../../docs/web-dev-workflow.md).

```sh
./build_linux.sh client
JOBS=5 scripts/dev_web.sh build
npm install --prefix build/scene3d --no-audit --no-fund three@0.185.1
python3 -m pip install playwright pillow tiktoken==0.14.0
```

The comparison requires Chrome on Apple Silicon. Start the following loopback servers in separate terminals. The first serves local Paracraft packages and scripts. The second serves the original comparison and the pinned library.

```sh
python3 scripts/serve_webparacraft.py --host 127.0.0.1 --port 18318 --searchroot "$(cd ../ParaEngine/paraworld && pwd)"
python3 -m http.server 18319 --bind 127.0.0.1
```

Open [the instanced reference](http://127.0.0.1:18319/tests/scene3d/?birds=12) or [the readable version](http://127.0.0.1:18319/tests/scene3d/?birds=12&plain). Click a bird twice to fly and land. Enter the commands below in a third terminal. Each invocation requires a fresh output directory. Set `--scripts` if your checkout is elsewhere.

```sh
out=build/paracraft-qa/scene3d
python3 tests/scene3d/authoring.py
python3 tests/scene3d/motion.py --out "$out/motion"
python3 tests/scene3d/verify.py --out "$out/interaction" --movies
python3 tests/scene3d/benchmark.py --out "$out/paired" --mode sync --frames 120 --runs 3 \
  --runs-per-launch 3 --require-direct --check-color --backends three web metal-sync metal opengl
python3 tests/scene3d/report.py "$out/paired"
python3 tests/scene3d/benchmark.py --out "$out/paced" --mode paced --runs 1
python3 tests/scene3d/benchmark.py --out "$out/stress" --backends metal --birds 10000 --mode unlimited --runs 1 --frames 30
```

The reference motion test needs ffmpeg on PATH. It checks the readable and instanced first frames before writing the clip. Use `--renderer opengl` with the interaction test for the second Mac backend. The native launcher signs a private copy of the canonical app and creates an isolated profile. The browser uses a temporary superflat world under the scripts checkout. The runner checks the active backend, physical drawable, HDR and depth target sizes, shadow map, preset, bloom, deferred shading, a lower bound on visible parts and the regression suite. On macOS it scales the test window in points to match 1280 × 720 pixels on each display. The game’s normal resolution is unchanged. A screenshot by itself cannot verify the render resolution. A nonempty browser error list invalidates the report. Review each image, since counters cannot prove equivalent appearance. Use the in-world regression suite alone with the following NPL (Neural Parallel Language) snippet.

```npl
NPL.load("(gl)script/test/TestScene3D.lua")
return TestScene3D.run()
```

## What the measurements mean

- Both games use a fixed 1280 × 720 view, the same grid of bird positions, deterministic colors, moving petals and independently phased motion. The wider 100 and 1,000 views use smaller birds and a steeper angle. The empty control uses that size's exact camera. There is no asset loading in the timed loop. The browser comparison uses instanced meshes, per-instance color, cached materials and shared geometry. The readable version provides the code-size baseline. The script counter excludes comments, blank lines and benchmark adapters on both sides.
- Timed scenes use rigid parts and native clips. A separate walker probes weighted deformation and two-bone inverse kinematics. Do not infer throughput for 1,000 independently skinned characters from the rigid flock. Paracraft reduces visual sampling at distance. The JavaScript adapter updates every bird each frame. For both games, timed flocks remain in idle motion. Click and transition checks run separately.
- `paced` uses normal presentation pacing. A refresh ceiling can hide a difference. `unlimited` enables engine profiling and uncaps Chrome. Submitted frames in headless Chrome may queue ahead of the GPU. `sync` adds one synchronous pixel read after each browser rendering turn with instanced draws, outside the two game sources. This bounds the queue and adds readback overhead to both browser renderers. The `metal` and `opengl` rows use ordinary uncapped presentation. On the test Mac, Metal drawable availability can still impose an approximately 8 ms floor. Comparing these windowed measurements to a headless browser is diagnostic only.
- `metal-sync` opts into a separate offscreen Metal test via `PE_METAL_OFFSCREEN_SYNC=1` and `ProfileUnlimitedFPS`. The renderer uses a same-size BGRA8 target, completes the frame through the UI, copies a pixel and waits for GPU completion. This excludes the window compositor. The runner checks the profile log to ensure the offscreen surface was created. All other launches leave this behavior off. Readback, scheduling and API overhead still differ across native and browser renderers.
- `--require-direct` fails if a deferred scene unexpectedly falls back to copying color. The native interaction test and `--check-color` in Web compare a paused scene through both routes, then repeat the direct capture to rule out drift. Inspect the three saved images if mean absolute error reaches one level per channel. Color checks run outside timed measurements.
- The NPL binding records steady-clock intervals between calls to the engine scene advance hook. JavaScript uses wall time at callback entry. Timing excludes at least 30 warm-up frames. The first round saves captures. Each new launch batch reverses the previous batch’s platform order. Even rounds reverse camera and control order. By default every round gets fresh clients. `--runs-per-launch` reuses a client for several rounds and recreates each scene independently. Keep builds, profilers and other games idle. The report uses the median and nearest-rank 95th percentile per run. It subtracts the matching empty statistic within each pair, then reports the median and full range across runs. Negative added time is possible under noise.
- Acceptance requires comparable appearance and motion, plus no slower total and added p50 and p95 at **each** of 12, 100 and 1,000. Count ambiguous results as unresolved. The 10,000 case is a separate stress probe. Native screenshots may be downscaled by the CLI. Per-frame statistics include color instance count and Scene3D draw calls across color and shadow passes. Three.js draw counts include postprocessing and use different pass boundaries.
- The two lighting implementations differ. The world uses shader preset 5, block lighting and the current sun. Three.js uses a directional shadow, hemisphere and point lights, SSAO, bloom and tone mapping. A matched preset number, identical triangle topology, GPU timer support or exact photometric equivalence is not assumed. The benchmark reports configuration and observed timings. It does not certify a parity result by itself.
