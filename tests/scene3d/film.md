# Film 9 courtyard before automatic geometry LOD

See the [current geometry LOD measurements](lod.md). This page records the earlier full-mesh comparison. On the current engine use `--full-geometry` to retain the original mesh detail. The renderer itself has changed since these measurements.

**Film 9 still misses the full performance target.** Each size must match or beat Three.js on total and added frame time at both p50 and p95. Three rounds measured 90 animated frames per case after 30 warm-up frames. All renderers used the same Apple M3 Pro.

- Synchronized Metal beat the Three.js medians at 12 birds, but added p95 was 0.97 ms versus 0.90 ms. It trailed on all four medians at 100 and 1,000.
- Web beat both added-time medians at 12 birds. Its slower empty courtyard kept total time higher at every size. At 1,000 birds the median total gap was 7.80 ms and the added-time gap was 5.60 ms. Eliminating the base gap alone would leave a substantial cost per flock.
- Windowed Metal at 1,000 was the only case to pass all four timing checks in all three rounds. Mac OpenGL at 1,000 passed all four by median, with one slower round for total p95. Both windowed paths allow the CPU and GPU to overlap work, so these results cannot establish synchronized parity.

With the same build and camera, reducing the indirect lighting work saved 1.15–1.50 ms per empty Web frame and 1.07–1.48 ms on offscreen Metal. Windowed Metal stayed near an 8.2 ms presentation interval. Compared with the earlier Web build, empty time fell by 10–15%. At 1,000 birds, total time improved by only 0.25 ms and added time increased by 1.25 ms.

Across populated frames the mean absolute difference from the full-resolution lighting control was 0.14–0.23 per 8-bit channel, with a 99th percentile of 3. Against the independent Three.js reference the means were 4.62–6.25 and the 99th percentiles were 19–32. Inspect shadows and highlights in the viewer when judging visual parity. These measurements cover fixed poses and do not test temporal artifacts.

At 1,000 birds the reference submitted 29,718,520 triangles across the color and shadow workload. The median time inside the synchronous browser readback rose from 5.45 to 18.20 ms for Paracraft and from 4.35 to 14.45 ms for Three.js. This includes pending GPU work and browser synchronization. It cannot identify the cost of a single shader. Separate CPU instance preparation, rendering and GPU waits before attributing the remaining gap to a pass.

## Apple M3 Pro measurements

The build used macOS 26.6.2, Chrome 159.0.8154.113 with ANGLE Metal and Three.js 0.185.1. Executable SHA-256 prefixes were `5beb66a6b5ce` on Mac and `aad4bd20a442` on Web. Times below are in milliseconds.

| Renderer | Birds | Empty p50 | Total p50 | Added p50 | Total p95 | Added p95 |
|---|---:|---:|---:|---:|---:|---:|
| Three.js | 12 | 5.00 | 5.90 | 0.75 | 7.70 | 0.90 |
| Metal offscreen | 12 | 5.02 | 5.41 | 0.59 | 7.56 | 0.97 |
| WebAssembly | 12 | 7.20 | 7.80 | 0.60 | 9.40 | 0.40 |
| Metal window | 12 | 8.14 | 8.24 | 0.19 | 9.57 | -0.04 |
| Mac OpenGL | 12 | 4.97 | 5.15 | 0.09 | 8.51 | -0.46 |
| Three.js | 100 | 4.95 | 6.75 | 1.80 | 8.70 | 1.80 |
| Metal offscreen | 100 | 5.11 | 7.29 | 2.19 | 9.92 | 2.04 |
| WebAssembly | 100 | 7.00 | 9.80 | 2.90 | 11.60 | 2.90 |
| Metal window | 100 | 8.27 | 8.40 | 0.16 | 9.47 | -0.08 |
| Mac OpenGL | 100 | 5.19 | 6.04 | 0.80 | 9.50 | 0.68 |
| Three.js | 1000 | 4.75 | 18.00 | 13.00 | 19.90 | 12.90 |
| Metal offscreen | 1000 | 5.10 | 21.23 | 16.17 | 23.57 | 17.09 |
| WebAssembly | 1000 | 7.20 | 25.80 | 18.60 | 27.60 | 18.50 |
| Metal window | 1000 | 8.18 | 12.93 | 4.85 | 15.34 | 5.67 |
| Mac OpenGL | 1000 | 4.76 | 14.71 | 9.95 | 17.53 | 8.91 |

### Empty courtyard

Median of the paired p50 differences on the same build in milliseconds. Positive values favor the reduced path. The 100 and 1,000 layouts have the same empty camera, measured separately for each flock.

| Renderer | 12 layout | 100 layout | 1000 layout |
|---|---:|---:|---:|
| Metal offscreen | 1.48 | 1.36 | 1.07 |
| WebAssembly | 1.15 | 1.50 | 1.50 |
| Metal window | 0.09 | -0.05 | -0.11 |
| Mac OpenGL | 2.55 | 1.19 | 1.61 |

### Web build comparison

A separate three-round run loaded the staged pre-change WASM (`2431e05d1044`) with the same NPL camera and scene scripts. The server returned the expected binary hash in both runs. Compare the same-build lighting experiment above for a narrower test with less exposure to variation between launches.

| Birds | Earlier empty p50 | Current empty p50 | Earlier total p50 | Current total p50 | Earlier added p50 | Current added p50 |
|---:|---:|---:|---:|---:|---:|---:|
| 12 | 8.00 | 7.20 | 8.25 | 7.80 | 0.20 | 0.60 |
| 100 | 8.20 | 7.00 | 11.10 | 9.80 | 2.90 | 2.90 |
| 1000 | 8.15 | 7.20 | 26.05 | 25.80 | 17.35 | 18.60 |

## Reproducing the comparison

Use the matching ParaWorld script checkout. Follow the [build and run instructions](README.md#build-and-run) for the engine, Three.js and the two loopback servers. Install Lupa with its 5.1 runtime and put FFmpeg with libx264 and drawtext on PATH for video capture.

```sh
python3 -m pip install lupa
python3 tests/scene3d/export_film.py
out=build/paracraft-qa/scene3d/film
python3 -u tests/scene3d/benchmark.py --film --out "$out/final" --mode sync --frames 90 --runs 3 --runs-per-launch 3 --backends three web metal-sync opengl metal --require-direct --compare-indirect --full-geometry
python3 tests/scene3d/report.py "$out/final" > "$out/final/report.md"
python3 tests/scene3d/film_movie.py --out "$out/camera"
python3 tests/scene3d/film_check.py "$out/final" --viewer > "$out/final/quality.md"
```

Choose fresh output folders on each run. Run the movie capture separately from timing. The MP4 uses a moving Metal camera at 24 fps with the simulation advanced by 1/24 second per frame. The first shot triggers the hero's flight and landing. The second and third shots move over the two larger flocks. The benchmark uses fixed cameras and continuous animation.

Open `$out/final/index.html` locally to compare the frozen frames. The viewer links to the camera tour and the previous Web report when they exist. It reads all timings from the recorded JSON at generation time.

To measure a previous Web build, keep its JS and WASM files together under `build/ab-baseline/film/`. Stage the shell in its `web/` subdirectory without `auto_generate_files/` so the canonical client cannot shadow the selected build. Start the server as above with `--port 18320 --root build/ab-baseline/film/web --engine-dir build/ab-baseline/film`. Run the same benchmark with `--web http://127.0.0.1:18320 --backends web --full-indirect --out "$out/baseline-web"`, omitting both `--compare-indirect` and `--full-geometry` on builds that predate automatic detail. Compare the hash from the server in `metadata.json` to the staged binary before interpreting the results.

## Matched workload

The exporter runs the same NPL (Neural Parallel Language) builders as the in-world demo, recording the geometry, materials, hierarchy, light positions and idle tracks at the native binding boundary. Run it again after editing the builders. Three.js uses instanced meshes, per-frame hierarchical animation and custom WebGL 2 shaders. No Paracraft frames are used as inputs. Each control removes only the birds, keeping 545 background parts, including the moving petals, and the paired camera. There are 511, 4,031 and 40,031 bird parts respectively. The two larger flocks share a higher camera angle.

Both render at 1786 × 782 with a 2048-square sun shadow map, soft shadows, four local lights, layered materials, ambient occlusion, diffuse bounce, rough screen-space reflections, volumetric light, five bloom scales, Film grading and FXAA. The reference approximates the world lighting and its shadow projection. Three.js renders current-frame radiance directly because the Film history pass rejects moving Scene3D surfaces. Paracraft still runs the integrated world and its temporal pass. Rasterization, shadow texels and post-processing can differ. Compare the one-second frozen PNGs in the quality report.

The comparison uses the [synchronized measurement method](README.md). A one-pixel readback bounds the browser GPU queue for both games. Metal offscreen waits for completion. The Metal window and native OpenGL results include presentation behavior and are supplementary. These are wall-clock frame intervals, including host work. Each cell uses the median of the per-round statistics. Incremental time subtracts the same round's empty courtyard before taking the median. Negative differences can reflect noise and reduced shading of the floor behind the birds.

## Lighting control

The reduced path evaluates diffuse bounce and broad, weak material reflections at half width and height. It rejects depth discontinuities when reconstructing the result and falls back to the full gather on unmatched pixels. Strong or sharp reflections remain full resolution. Metal reuses the buffer for the five bloom tiles at their original pixel pitch. OpenGL and WebGL retain the full atlas because a cropped atlas changed the glow in the OpenGL capture. The default enables the pass on Metal, native OpenGL and WebGL. In the initial OpenGL test the downsampled pass was slower and the cropped bloom image diverged from its control. The full-window viewport was clipping the quad into a smaller render target. The engine now maps the viewport edges to the render target while preserving source UVs. The `--compare-indirect` flag records an additional full-resolution control. The control sets `FullResolutionIndirect` on the fancy shader, leaving the other engine changes active. It disables both the indirect pass and the bloom atlas crop. The order of the two lighting paths reverses on alternating runs. Empty-scene timings go into `full-indirect.jsonl`. Image comparisons use the same frozen pose for both paths at every scale.
