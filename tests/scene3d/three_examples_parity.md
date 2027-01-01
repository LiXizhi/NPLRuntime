# ParaScene3D ↔ Three.js Examples 1-to-1 Alignment Matrix (80 Examples)

This tracker aligns **ParaScene3D** (`System.Scene.Scene3D` + `ParaScene3D` native runtime) 1-to-1 with canonical examples from [https://threejs.org/examples/](https://threejs.org/examples/) across **80 interactive examples in 10 categories** (Wave 1: 33 + Wave 2: 47).

## Entry Points

- **WebParacraft Three.js-style Studio (single-instance instant switching + Example/NPL/C++/HLSL Core Source Drawer):**
  ```text
  http://127.0.0.1:8088/npl/webparacraft/scene3d_examples.html
  ```
- **In-world interactive Three.js-style gallery (MCML2):**
  ```npl
  NPL.load("(gl)script/test/Scene3D/ThreeExamplesGallery.lua")
  Scene3DThreeGallery.Show()
  ```
- **In-world automated self-checks (80 examples):**
  ```npl
  NPL.load("(gl)script/test/Scene3D/TestScene3DThreeExamples.lua")
  return TestScene3DThreeExamples.runAll()
  ```
- **Multi-backend automated visual regression & HTML report:**
  ```sh
  python tests/scene3d/three_examples_runner.py --launch --backend d3d11 --capture --out build/paracraft-qa/scene3d/wave2-d3d11
  python tests/scene3d/three_examples_runner.py --launch --backend opengl --capture --out build/paracraft-qa/scene3d/wave2-opengl
  python tests/scene3d/three_examples_runner.py --launch --backend d3d11-fl93 --capture --out build/paracraft-qa/scene3d/wave2-fl93
  ```

## 1-to-1 Example Coverage (80 Examples across 10 Categories)

### 1. Geometries (18)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 1 | `webgl_geometry_cube` | `box`, `dataTexture` crate map, `physical`, `onUpdate` | World sun + studio stage |
| 2 | `webgl_geometries` | All 15 primitives + procedural UV grid | None |
| 3 | `webgl_geometry_shapes` | `Scene3D.Shape` (`bezierCurveTo`, `quadraticCurveTo`, `absarc`, `addHole`), `shape`, `extrude` | Ear-clipping hole bridging |
| 4 | `webgl_geometry_extrude_shapes` | Beveled `extrude` with hole, closed Catmull-Rom `tube` | Analytic bevel rings |
| 5 | `webgl_geometry_dynamic` | Subdivided `planeGeometry(..., {dynamic=true})`, in-place `geo:updatePositions(pos, true)` | CPU normal recompute into Dynamic VB |
| 6 | `webgl_geometry_colors` | Per-vertex RGBA8 `colors` (`BINORMAL` `UBYTE4N`), `bufferGeometry` | Packed 8-bit sRGB per vertex (36B `Vertex`) |
| 7 | `webgl_geometry_spline_editor` | Interactive clickable control handles, `tube`, `line`, `onClick` rebuild | Click cycles handle elevation |
| 8 | `webgl_geometries_parametric` | `parametricGeometry` (Klein bottle, Möbius strip, wave saddle, seashell) | Pure-NPL `ProceduralGeometry.parametric` |
| 9 | `webgl_geometry_convex` | `convexGeometry` (3D incremental QuickHull) + wireframe + vertex point cloud | Pure-NPL `ProceduralGeometry.convexHull` |
| 10 | `webgl_geometry_terrain` | Procedural fBm heightmap mesh with elevation-mapped per-vertex biome colors | Smooth normal shading |
| 11 | `webgl_geometry_terrain_raycast` | Live terrain raycasting aligning a beacon cone on hover/click | Uses native `scene:raycast` |
| 12 | `webgl_geometry_extrude_splines` | 3D Catmull-Rom spline tube with colored Frenet T/N/B frame vectors | Parallel-transport sweep |
| 13 | `webgl_geometry_text` | `text3D` extruded metallic typography (`PARACRAFT` / `SCENE 3D`) + SSR floor | Face-culled 5×7 procedural block font |
| 14 | `webgl_geometry_text_shapes` | Flat `textGeometry(..., {depth=0})` + `edgesGeometry` wireframe outline | Crisp vector silhouettes |
| 15 | `webgl_geometry_teapot` | Utah Teapot lathe body + curved spout + handle + lid + porcelain/SSR finish | Multi-part classic showcase |
| 16 | `webgl_geometry_nurbs` | Bicubic Bézier/NURBS surface via `parametricGeometry` + control-cage lines | Real-time rotating patch |
| 17 | `webgl_geometry_minecraft` | Face-culled 16×16 voxel island merged into 1 draw call with corner AO vertex colors | Zero hidden interior faces |
| 18 | `webgl_geometry_csg` | `csgGeometry` (`union`, `intersect`, `subtract`) on box & sphere primitives | Pure-NPL 3D BSP boolean CSG |

### 2. Materials (20)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 19 | `webgl_materials_variations_standard` | 5×5 `roughness` × `metalness` shared-geometry matrix (Film 9) | Analytic sky/ground IBL |
| 20 | `webgl_materials_variations_physical` | `clearcoat`, `sheen`/`sheenColor`, `iridescence`, `ior`, `emissive`, `reflection` (SSR) | Analytic IBL + SSR |
| 21 | `webgl_materials_physical_clearcoat` | Flakes/carbon/golf/brick normal maps + `clearcoat` + `clearcoatRoughness` | Procedural 128² `DataTexture` |
| 22 | `webgl_materials_physical_transmission` | `transmission`, `ior`, Fresnel-weighted translucent shell over nested `torusKnot` | Forward alpha Fresnel approximation |
| 23 | `webgl_materials_normalmap` | Cotangent-frame `normalMap` + `normalScale` + orbiting `pointLight` | Cotangent frame disabled on `PARA_FL_9_3` |
| 24 | `webgl_materials_blending` | `normal`, `additive`, `subtractive` (`D3DBLENDOP_REVSUBTRACT`), `multiply` | Cross-backend blend ops |
| 25 | `webgl_materials_wireframe` | Portable `wireframe = true` (`LINELIST` IB cache), `wireframeGeometry`, `edgesGeometry` | Portable on WebGL2/GLES3 |
| 26 | `webgl_materials_toon` | `:toon()` cel-shading (`shaderMode = 3`) | Stepped diffuse + rim/spec (simplified on FL9.3) |
| 27 | `webgl_materials_normal` | `:normal()` (`shaderMode = 2`) smooth vs `flat = true` normals | World-space normals mapped to RGB |
| 28 | `webgl_materials_alphahash` | `alphaTest = 0.5` cutout rendering + `shadow_cutout` pass | Deterministic `clip(alpha - alphaTest)` |
| 29 | `webgl_materials_matcap` | Hardware `:matcap()` (`shaderMode = 4`) across ceramic, chrome, clay & pearl spherical maps | View-basis MatCap fallback on FL9.3 (0 extra registers) |
| 30 | `webgl_materials_bumpmap` | Height-derived relief normal map comparing `normalScale` 0.0 → 1.8 | Cotangent-frame bump/normal shading |
| 31 | `webgl_materials_displacementmap` | Live animated vertex displacement via dynamic `updatePositions(pos, true)` | Real-time normal recomputation |
| 32 | `webgl_materials_physical_sheen` | Velvet/microfiber cushions with grazing `sheen`, `sheenColor` & `sheenRoughness` | Film 9 layered PBR |
| 33 | `webgl_materials_physical_iridescence` | Thin-film iridescent soap/titanium spheres (`iridescence` 0.0 → 1.0) | Analytic phase shift |
| 34 | `webgl_materials_car` | Showroom sports car: metallic flake clearcoat, carbon fiber, glass cabin, LEDs & spinning rims | SSR showroom floor |
| 35 | `webgl_materials_texture_filters` | Side-by-side `dataTexture(..., {nearest = true})` vs linear filtering | Hardware `D3DTEXF_POINT` + `GL_NEAREST` across all backends |
| 36 | `webgl_materials_texture_rotation` | Live animated `uvRepeat` & `uvOffset` texture matrix updates via `material:set()` | Zero geometry rebuild |
| 37 | `webgl_materials_channels` | 5-channel inspection: Physical PBR, Normal, Depth (`shaderMode = 5`), MatCap & Wireframe | Single shared `torusKnotGeometry` |
| 38 | `webgl_materials_envmaps` | Mirror-chrome, brushed gold & clearcoat spheres reflecting studio environment & floor | Analytic sky/ground + SSR |

### 3. Lights & Shadows (8)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 39 | `webgl_lights_pointlights` | 4 orbiting colored `pointLight` nodes + emissive orbs on Film 9 | Squared radial falloff |
| 40 | `webgl_lights_spotlight` | Dual sweeping `spotLight` nodes (cone `angle` + `penumbra`) + `spotLightHelper` | Shares sun shadow map |
| 41 | `webgl_lights_hemisphere` | `scene:environment(sky, ground, intensity)` + `directionalLight` + helper | Analytic hemisphere fill |
| 42 | `webgl_shadowmap` | World sun shadow map casting/receiving on solid, animated & cutout meshes | Shares world shadow map |
| 43 | `webgl_lights_rectarealight` | 3 RGB `rectAreaLight` (`type = 4`, Karis representative-point specular) + `rectAreaLightHelper` | Point-light specular fallback on FL 9_3 |
| 44 | `webgl_lights_physical` | Physically balanced tungsten bulb + skylight over matte & metallic spheres | Film 9 HDR tone response |
| 45 | `webgl_shadowmap_pointlight` | Dual orbiting point lights inside perforated enclosure | Tiled/local lighting |
| 46 | `webgl_lightprobe` | Hemisphere ambient light probe + key/rim physical balance | Studio sphere cluster |

### 4. Instancing & LOD (6)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 47 | `webgl_instancing_dynamic` | 10×10×10 (1,000) animated `instancedMesh` cubes in 1 draw call | Dynamic partial diff upload |
| 48 | `webgl_instancing_raycast` | 125-sphere `instancedMesh` with native per-instance raycast (`hit.instanceId`) | Bounding-sphere acceleration |
| 49 | `webgl_lod` | `scene:lodGroup()` with 4 icosahedron detail tiers (`detail 3 → 2 → 1 → 0`) across depth | Auto-queries `ParaCamera` eye position |
| 50 | `webgl_instancing_performance` | **10,000** faceted octahedron gems in 1 GPU `InstancedMesh` draw call (`draws = 5` total) | 0.01 ms CPU parent spin |
| 51 | `webgl_instancing_scatter` | 360 normal-aligned swaying instanced flowers (stems + blossoms) on rolling terrain | 2 instanced batches |
| 52 | `webgl_instancing_morph` | 16 staggered morph-target pods + 48-instance animated halo ring | Native `morphWeights` |

### 5. Lines, Points & Sprites (8)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 53 | `webgl_lines_colors` | 3D Hilbert space-filling curves with per-vertex rainbow RGB colors | 1 draw per curve (`LINESTRIP`) |
| 54 | `webgl_lines_dashed` | 3D dashed Hilbert curve + dashed cube via `lineDashed` (`dashSize`/`gapSize`) | Arc-length in `uv.x` |
| 55 | `webgl_points_waves` | 30×30 (900) animated sinusoidal point cloud via `:points()` | Portable GPU-instanced billboards |
| 56 | `webgl_sprites` | 28 spherical (`billboard="full"`) & cylindrical (`billboard="y"`) glow sprites | Depth-sorted back-to-front |
| 57 | `webgl_lines_fat` | Volumetric wide 3D rainbow lines (`fatLine`) for Hilbert curve & trefoil knot | Portable arbitrary line width on all GPUs |
| 58 | `webgl_lines_fat_wireframe` | Thick volumetric `WireframeGeometry2` (`fatLine` per edge) on icosahedron & dodecahedron | Merged into 1 draw per mesh |
| 59 | `webgl_lines_sphere` | 5 concentric glowing radial starburst line spheres rotating in opposition | Additive `lineSegments` |
| 60 | `webgl_points_sprites` | **1,200** falling textured snowflakes batched in 1 additive `:points()` draw call (`draws = 4` total) | Procedural 6-point snowflake `DataTexture` |

### 6. Animation, IK & Morph (5)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 61 | `webgl_animation_keyframes` | Multi-track timed/eased/material/layered/pingpong keyframe clips | Native C++ sampling |
| 62 | `webgl_animation_skinning_ik` | 4-joint `solveFABRIK` IK arm + weighted `skin` ribbon + live `skeletonHelper` | CPU vertex skinning |
| 63 | `webgl_morphtargets` | Subdivided cube morphing to sphere & twist via `morphTargets` + `morph0`/`morph1` tracks | Up to 8 targets per node |
| 64 | `webgl_animation_multiple` | 6 cloned articulated characters (`Node:clone`) playing independent `idle`/`walk`/`wave` clips | Shared geometry & clip definitions |
| 65 | `webgl_animation_skinning_blending` | Articulated bot + skinned cape cross-fading (`fade = 0.45`) via FSM + additive layer | Native C++ pose blending |

### 7. Interactive (4)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 66 | `webgl_interactive_cubes` | 64 cubes with `onPointerEnter`, `onPointerLeave`, `onClick` tween & picking | Shared mouse raycaster |
| 67 | `webgl_interactive_voxelpainter` | 10×10 voxel grid painter: rollover ghost, left-click add voxel, right-click delete voxel | Normal-snapped grid placement |
| 68 | `webgl_interactive_raycasting_points` | Raycasting 400-point 3D wave cloud with hover marker orb & click color painting | `hit.instanceId` on `:points()` |
| 69 | `webgl_interactive_lines` | 20 intersecting 3D Lissajous `fatLine` curves with hover highlight & marker orb | Volumetric picking |

### 8. Clipping & Helpers (4)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 70 | `webgl_clipping` | Animated hardware clipping plane slicing nested double-sided meshes + shadows | Up to 4 planes (2 on FL 9_3) |
| 71 | `webgl_helpers` | `axesHelper`, `gridHelper`, `boxHelper`, `point/spot/directionalLightHelper`, `layerMask`, `geometryLOD` | Live bounds updates |
| 72 | `webgl_clipping_advanced` | 4 simultaneous animated hardware clipping planes forming a spinning tetrahedral clip cage | Union-discard mode (`intersection = false`) |
| 73 | `webgl_clipping_intersection` | Hardware `clipIntersection = true`: 3 orthogonal planes carving 1/8th octant into 10 rainbow shells | Zero extra shader uniforms (`shapesFogColor.w` sign bit) |

### 9. Effects & Marching Cubes (3)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 74 | `webgl_marchingcubes` | Watertight Marching Tetrahedra (MT6) multi-lobe organic metaballs + smooth gradient normals | Iridescent metallic clearcoat + SSR |
| 75 | `webgl_decals` | 6-plane Sutherland-Hodgman `decalGeometry` projecting splatters onto a curved TorusKnot | Click sculpture to stamp new decals |
| 76 | `webgl_mirror` | Gold-framed planar mirror companion reflection + SSR floor | Dual mirror + floor reflections |

### 10. Physics, Camera & Postprocessing (4)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 77 | `physics_jolt_instancing` | 120 tumbling rigid bodies (60 boxes + 60 spheres) in 2 `InstancedMesh` draws | Deterministic elastic impulse physics (Desktop & WASM) |
| 78 | `webgl_camera` | Dual perspective & ortho `CameraHelper` frustum gizmos orbiting a wireframe planet & starfield | Live `lookAt` orbit |
| 79 | `webgl_postprocessing_unreal_bloom` | High-emissive HDR neon sculpture (`emissiveIntensity 3.4..4.2`) + soft bloom halos (Film 9) | Shines on both Film 9 HDR & Preset 5/WebGL2 |
| 80 | `webgl_postprocessing_dof` | Receding colonnade with sweeping focus ring, bokeh halos & live `:depthMaterial()` preview | Combines depth shader + focus sweep |

## Architecture & Compatibility Notes

- **Vertex layout (`36 B`):** `POSITION(12B) + NORMAL(12B) + TEXCOORD0(8B) + BINORMAL UBYTE4N(4B)` — maps cleanly to `R8G8B8A8_UNORM` across D3D11 (including FL 9_3), D3D12, OpenGL/WebGL2, Metal, Vulkan, and WebGPU without BGRA swizzling.
- **Zero-overhead shader packing (Wave 2):**
  - Extended shader modes (`SHADER_MATCAP = 4`, `SHADER_DEPTH = 5`) pack into exact 24-bit integer space in `extra.z` using unused `billboard == 3` with zero extra vertex/instance bytes.
  - `RectAreaLight` (`type = 4`) packs width/height into existing light uniforms (`pos.w = -2 - halfW`, `dir.xyz = normal * halfH`, `dir.w = invRadius`) and evaluates Karis representative-point specular (graceful point-light fallback on `PARA_FL_9_3`).
  - Hardware `clipIntersection` packs into the sign of `shapesFogColor.w` (`-1` vs `+1`), keeping `ps_4_0_level_9_3` within its 31-register constant budget.
  - `EvalMatCap` uses `shapesView` on SM4+/OpenGL/WebGL2/Metal/Vulkan/WebGPU and a register-free eye-vector right/up basis on `PARA_FL_9_3`.
- **Nearest-neighbor `DataTexture` filtering:** `dataTexture(..., {nearest = true})` calls `TextureEntity::SetSamplerStateBlocky(true)`, honored by `Renderer.cpp` (`D3DTEXF_POINT` override on D3D11/FL9.3) and `TextureEntityOpenGL.cpp` (`GL_NEAREST` in `LoadUint8Buffer` & `SetSamplerStateBlocky` on OpenGL/WebGL2).
- **OpenGL & Metal deferred MRT contract:** All pre-lit `DeferredPS` modes (including MatCap and Depth) write sentinel slot `1023` (`code = 254`, `color.a = 1.0`), ensuring `composite.fx` preserves exact pre-lit radiance while keeping tiled deferred point lights active for plain `scene:physical` meshes.

## Verified Multi-Backend Results (Windows 11, RTX 4090 Laptop, 1280×720 / WebGL2 1440×860)

| Backend / Feature Level | `TestScene3D.run()` | Three.js Suite | Leaked Scenes | Notes |
|---|---|---|---|---|
| **D3D11 (`0xb100`, SM 5)** | **79/79 PASS** | **80/80 PASS** | 0 | Full Film 9 PBR, RectAreaLight, MatCap, Depth, NearestFilter, 4 clip planes + intersection, 10k instancing |
| **OpenGL (`0x1cc`, SM 4)** | **79/79 PASS** | **80/80 PASS** | 0 | Pixel-identical to D3D11 SM5 across MatCap, RectAreaLight, Clipping, MarchingCubes, Bloom & NearestFilter |
| **D3D11 FL 9_3 (`0x9300`, SM 2)** | **79/79 PASS** | **80/80 PASS** | 0 | Register-free FL 9_3 MatCap, Depth, NearestFilter, 2-plane `clipIntersection`, point fallback for RectAreaLight |
| **WebParacraft (WASM / WebGL2)** | **79/79 PASS** | **80/80 PASS** | 0 | Single-instance Studio (`web/scene3d_examples.html`), 8–93 ms switching, 0 iframe reloads, tabbed NPL + C++/HLSL core source drawer |
