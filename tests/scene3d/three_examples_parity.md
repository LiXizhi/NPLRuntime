# ParaScene3D ↔ Three.js Examples 1-to-1 Alignment Matrix

This tracker aligns ParaScene3D (`System.Scene.Scene3D` + `ParaScene3D` native runtime) 1-to-1 with canonical examples from [https://threejs.org/examples/](https://threejs.org/examples/).

## Entry Points

- **In-world interactive Three.js-style gallery (MCML2):**
  ```npl
  NPL.load("(gl)script/test/Scene3D/ThreeExamplesGallery.lua")
  Scene3DThreeGallery.Show()
  ```
- **In-world automated self-checks (33 examples):**
  ```npl
  NPL.load("(gl)script/test/Scene3D/TestScene3DThreeExamples.lua")
  return TestScene3DThreeExamples.runAll()
  ```
- **Multi-backend automated visual regression & HTML report:**
  ```sh
  python tests/scene3d/three_examples_runner.py --launch --backend d3d11 --capture --out build/paracraft-qa/scene3d/three-d3d11
  python tests/scene3d/three_examples_runner.py --launch --backend opengl --capture --out build/paracraft-qa/scene3d/three-opengl
  python tests/scene3d/three_examples_runner.py --launch --backend d3d11-fl93 --capture --out build/paracraft-qa/scene3d/three-fl93
  ```

## 1-to-1 Example Coverage (33 Examples across 8 Categories)

| # | Three.js Example ID | Category | ParaScene3D APIs Exercised | Known Engine Differences |
|---|---|---|---|---|
| 1 | `webgl_geometry_cube` | Geometries | `box`, `dataTexture` crate map, `physical`, `onUpdate` | World sun + studio stage |
| 2 | `webgl_geometries` | Geometries | All 15 primitives (`sphere`, `icosahedron`, `octahedron`, `tetrahedron`, `dodecahedron`, `plane`, `box`, `roundedBox`, `circle`, `ring`, `cylinder`, `lathe`, `torus`, `torusKnot`, `capsule`) + procedural UV grid | None |
| 3 | `webgl_geometry_shapes` | Geometries | `Scene3D.Shape` (`bezierCurveTo`, `quadraticCurveTo`, `absarc`, `addHole`), `shape`, `extrude`, `line` | Ear-clipping hole bridging |
| 4 | `webgl_geometry_extrude_shapes` | Geometries | Beveled `extrude` with hole, closed Catmull-Rom `tube` | Analytic bevel rings |
| 5 | `webgl_geometry_dynamic` | Geometries | Subdivided `planeGeometry(..., {dynamic=true})`, in-place `geo:updatePositions(pos, true)` | CPU normal recompute into Dynamic VB |
| 6 | `webgl_geometry_colors` | Geometries | Per-vertex RGBA8 `colors` (`BINORMAL` `UBYTE4N`), `bufferGeometry` | Packed 8-bit sRGB per vertex (36B `Vertex`) |
| 7 | `webgl_geometry_spline_editor` | Geometries | Interactive clickable control handles, `tube`, `line`, `onClick` rebuild | Click cycles handle elevation |
| 8 | `webgl_materials_variations_standard` | Materials | 5×5 `roughness` × `metalness` shared-geometry matrix (Film 9) | Analytic sky/ground IBL instead of PMREM cubemap |
| 9 | `webgl_materials_variations_physical` | Materials | `clearcoat`, `sheen`/`sheenColor`, `iridescence`, `ior`, `emissive`, `reflection` (SSR) | Analytic IBL + SSR |
| 10 | `webgl_materials_physical_clearcoat` | Materials | Procedural flakes/carbon/golf/brick normal maps + `clearcoat` + `clearcoatRoughness` | Procedural 128² `DataTexture` |
| 11 | `webgl_materials_physical_transmission` | Materials | `transmission`, `ior`, Fresnel-weighted translucent shell over nested `torusKnot` | Forward alpha Fresnel approximation (no screen refraction copy) |
| 12 | `webgl_materials_normalmap` | Materials | Cotangent-frame `normalMap` + `normalScale` vs unmapped sphere + orbiting `pointLight` | Cotangent frame disabled on `PARA_FL_9_3` |
| 13 | `webgl_materials_blending` | Materials | `normal`, `additive`, `subtractive` (`D3DBLENDOP_REVSUBTRACT`), `multiply` over checker backdrop | `subtractive` uses `dest - src*alpha` |
| 14 | `webgl_materials_wireframe` | Materials | Portable `wireframe = true` (`LINELIST` IB cache), `wireframeGeometry`, `edgesGeometry` | Portable on WebGL2/GLES3 (no `glPolygonMode`) |
| 15 | `webgl_materials_toon` | Materials | `:toon()` cel-shading (`shaderMode = 3`) across spheres & torus knots | Stepped diffuse + rim/spec (simplified on FL9.3) |
| 16 | `webgl_materials_normal` | Materials | `:normal()` (`shaderMode = 2`) smooth vs `flat = true` normals | World-space normals mapped to RGB |
| 17 | `webgl_materials_alphahash` | Materials | `alphaTest = 0.5` cutout rendering + `shadow_cutout` pass | Deterministic `clip(alpha - alphaTest)` |
| 18 | `webgl_lights_pointlights` | Lights | 4 orbiting colored `pointLight` nodes + emissive orbs on Film 9 | Squared radial falloff |
| 19 | `webgl_lights_spotlight` | Lights | Dual sweeping `spotLight` nodes (cone `angle` + `penumbra`) + `spotLightHelper` | No per-spotlight shadow map (shares sun shadow map) |
| 20 | `webgl_lights_hemisphere` | Lights | `scene:environment(sky, ground, intensity)` + `directionalLight` + `directionalLightHelper` | Analytic hemisphere fill |
| 21 | `webgl_shadowmap` | Lights | World sun shadow map casting/receiving on solid, animated & cutout meshes | Shares world cascaded/sun shadow map |
| 22 | `webgl_instancing_dynamic` | Instancing | 10×10×10 (1,000) animated `instancedMesh` cubes in 1 draw call | Dynamic instance buffer partial diff upload |
| 23 | `webgl_instancing_raycast` | Instancing | 125-sphere `instancedMesh` with native per-instance raycast returning `hit.instanceId` | Lazy per-instance bounding-sphere acceleration |
| 24 | `webgl_lines_colors` | Lines/Points | 3D Hilbert space-filling curves with per-vertex rainbow RGB colors | 1 draw call per curve (`LINESTRIP`) |
| 25 | `webgl_lines_dashed` | Lines/Points | 3D dashed Hilbert curve + dashed cube via `lineDashed` (`dashSize`/`gapSize`) | Cumulative arc length in `uv.x` |
| 26 | `webgl_points_waves` | Lines/Points | 30×30 (900) animated sinusoidal point cloud via `:points()` | Portable GPU-instanced camera-facing billboard quads |
| 27 | `webgl_sprites` | Lines/Points | 28 spherical (`billboard="full"`) & cylindrical (`billboard="y"`) sprites with glow/orb `DataTexture` | Back-to-front depth sorted |
| 28 | `webgl_animation_keyframes` | Animation | Multi-track timed/eased/material/layered/pingpong keyframe clips | Native C++ sampling |
| 29 | `webgl_animation_skinning_ik` | Animation | 4-joint `solveFABRIK` IK arm + 2-joint weighted `skin` ribbon + live `skeletonHelper` | CPU vertex skinning |
| 30 | `webgl_morphtargets` | Animation | Subdivided cube morphing to sphere & twist via `morphTargets` + `morph0`/`morph1` clip tracks | Up to 8 morph targets per node |
| 31 | `webgl_interactive_cubes` | Interactive | 64 cubes with `onPointerEnter`, `onPointerLeave`, `onClick` tween & raycast picking | Shared mouse raycaster |
| 32 | `webgl_clipping` | Misc | Animated hardware `clippingPlanes` slicing double-sided nested meshes + shadows | Up to 4 planes (2 on `PARA_FL_9_3`) |
| 33 | `webgl_helpers` | Misc | `axesHelper`, `gridHelper`, `boxHelper`, `point/spot/directionalLightHelper`, `layerMask`, `geometryLOD` | Helpers use dynamic/static `lineSegments` |

## Architecture & Compatibility Notes

- **Vertex layout (`36 B`):** `POSITION(12B) + NORMAL(12B) + TEXCOORD0(8B) + BINORMAL UBYTE4N(4B)`. `UBYTE4N` maps cleanly to `R8G8B8A8_UNORM` across D3D11 (including FL 9_3), D3D12, OpenGL/WebGL2, Metal, Vulkan, and WebGPU without BGRA swizzling.
- **OpenGL / WebGL2 attribute slots:** `FxCompiler.cpp` + `GLProgram.cpp` explicitly bind `a_tangent(11)`, `a_binormal(12)`, `a_texCoord4(13)`, `a_texCoord5(14)`, `a_texCoord6(15)` to match `VertexDeclarationOpenGL.cpp` and `RenderDeviceOpenGL::MapGLAttribSlot`.
- **OpenGL & Metal deferred MRT contract:** Pre-lit `DeferredPS` branches (extended PBR, `normal`, `toon`, `unlit`, `clipPlanes`, `spotLight`/`directionalLight`) emit sentinel slot `1023` (`code = 254`, `color.a = 1.0`) and `MaxLayeredMaterials` is capped at `1023`, so `composite.fx` skips `PointData` lookup on pre-lit Scene3D pixels while preserving SSR, indirect bounce, sunlight shadows, and the zero-overhead tiled deferred point-light fast path for plain `scene:physical` meshes.
- **GLSL `pow` safety & FL 9_3 register budget:** `scene3d.fx` clamps `pow` bases to `>= 1e-7` to prevent undefined GLSL `pow(0, y)` NaN propagation, and guards `shapesClipPlane2..3` and full multi-band `EvalToon` under `#ifndef PARA_FL_9_3` to stay within the 31-register `ps_4_0_level_9_3` limit.

## Verified Multi-Backend Results (Windows 11, RTX 4090 Laptop, 1280×720)

| Backend / Feature Level | `TestScene3D.run()` | Three.js Suite | Leaked Scenes | Notes |
|---|---|---|---|---|
| **D3D11 (`0xb100`, SM 5)** | 74/74 PASS | **33/33 PASS** | 0 | Full Film 9 PBR, clearcoat, SSR, normalMap, 4 clip planes, cutout shadows |
| **OpenGL (`0x1cc`, SM 4)** | 74/74 PASS | **33/33 PASS** | 0 | Verified pixel-identical to D3D11; `sharedPoints` + pre-lit sentinel `1023` + high-slot attribs (`11..15`) |
| **D3D11 FL 9_3 (`0x9300`, SM 2)** | 74/74 PASS | **33/33 PASS** | 0 | 2 clip planes, simplified FL9.3 toon shading, vertex colors, dashed lines, 4 blend modes |
| **Existing Regressions** | — | `Scene3DLanterns` & `Scene3DCourtyard` PASS | 0 | Visual & functional parity verified; zero regression |

### Representative Frame-Time Performance (D3D11 SM 5, 1280×720 VSync 60 Hz)

| Example | Draws | Instances | Triangles | Median Frame | P95 Frame |
|---|---:|---:|---:|---:|---:|
| `webgl_instancing_dynamic` (1,000 cubes) | 5 | 1,002 | 12,024 | 17.23 ms | 18.14 ms |
| `webgl_points_waves` (900 billboards) | 2 | 901 | 1,812 | 17.07 ms | 18.41 ms |
| `webgl_materials_variations_standard` (5×5 Film 9) | 5 | 27 | 23,824 | 16.94 ms | 17.62 ms |
| `webgl_materials_physical_clearcoat` (4 normal-mapped Film 9) | 9 | 7 | 8,888 | 16.97 ms | 17.50 ms |
| `webgl_geometry_dynamic` (live dynamic VB) | 3 | 2 | 1,580 | 16.59 ms | 18.44 ms |
