# ParaScene3D ↔ Three.js Examples 1-to-1 Alignment Matrix (240 Examples)

This tracker aligns **ParaScene3D** (`System.Scene.Scene3D` + `ParaScene3D` native runtime) 1-to-1 with canonical examples from [https://threejs.org/examples/](https://threejs.org/examples/) across **240 interactive examples in 14 categories** (Wave 1: 33 + Wave 2: 47 + Wave 3: 40 + Wave 4: 40 + Wave 5: 40 + Final Wave 6: 40).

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
- **In-world automated self-checks (240 examples):**
  ```npl
  NPL.load("(gl)script/test/Scene3D/TestScene3DThreeExamples.lua")
  return TestScene3DThreeExamples.runAll()
  ```
- **Multi-backend automated visual regression & HTML report:**
  ```sh
  python tests/scene3d/three_examples_runner.py --launch --backend d3d11 --capture --out build/paracraft-qa/scene3d/wave6-d3d11
  python tests/scene3d/three_examples_runner.py --launch --backend opengl --capture --out build/paracraft-qa/scene3d/wave6-opengl
  python tests/scene3d/three_examples_runner.py --launch --backend d3d11-fl93 --skip-core --capture --out build/paracraft-qa/scene3d/wave6-fl93
  ```

## 1-to-1 Example Coverage (240 Examples across 14 Categories)

### 1. Geometries (25)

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
| 19 | `webgl_geometry_birds` | 16 origami birds with live flapping dynamic wing geometry (`updatePositions`) | Spiral formation under sky dome |
| 20 | `webgl_geometry_normals` | `scene:vertexNormalsHelper` per-vertex normal vectors on torus knot & icosahedron | Attached lineSegments gizmo |
| 21 | `webgl_geometry_extrude_shapes2` | Architectural arched window, pierced gear & 4-hole medallion (`Shape.holes`) | Beveled holed extrusions |
| 22 | `webgl_geometry_colors_lookuptable` | Scientific `scene:lutColor` (`rainbow`, `cooltowarm`, `blackbody`) colormaps + legend bar | Per-vertex color LUT mapping |
| 23 | `webgl_geometry_spline_nurbs_lathe` | Spun porcelain amphora, brass goblet & sculptural vase via `lathe` + profile spline | Smooth profile generation |
| 24 | `webgl_geometry_text_stroke` | Outlined sky-blue vector stroke typography (`scene:textStroke`) + shadow offset on white | Clean left-to-right stroke contours |
| 25 | `misc_uv_tests` | UV orientation verification grid (`Tex.uvGrid`) mapped onto Plane, Box, Sphere & Torus | Quadrant colors & diagonal cells |

### 2. Materials (38)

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
| 39 | `webgl_materials_texture_canvas` | Live per-frame 2D procedural `dataTexture` redrawn at runtime on cube & screen | Zero disk I/O |
| 40 | `webgl_materials_texture_anisotropy` | Grazing-angle checkerboard runway comparison | Crisp high-freq vs softened tiling |
| 41 | `webgl_materials_modified` | Real-time helical vertex torsion + dynamic normal recomputation on PBR column | Live `updatePositions(..., true)` |
| 42 | `webgl_materials_cubemap_refraction` | High-IOR (`2.2`) transmissive iridescent crystals inside 6-face procedural skybox | Transmission + iridescence |
| 43 | `webgl_materials_subsurface_scattering` | Backlit translucent jade, amber & rose-quartz figurines with warm wrap-sheen | Rear rim `pointLight` + `sheenColor` |
| 44 | `webgl_furnace_test` | 7×7 White Furnace PBR energy-conservation grid (`roughness` × `metalness`) | Uniform white radiance enclosure |
| 45 | `webgl_materials_cubemap` | Liquid-chrome torus knot + gold & copper spheres reflecting 6-face twilight skybox | Procedural 6-face `Tex.skyboxFace` |
| 46 | `webgl_materials_cubemap_dynamic` | Central mirror chrome sphere orbited by crimson cube, emerald torus & gold octahedron | Rotating dynamic skybox studio |
| 47 | `webgl_materials_envmaps_exr` | HDR studio softbox (`RectAreaLight`) lighting across 5 metallic roughness tiers | `rectAreaLightHelper` softboxes |
| 48 | `webgl_materials_physical_clearcoat_normal` | Carbon weave, metallic flake lacquer & dimpled golf ball normal maps + clearcoat | Grazing orbiting lamp |
| 49 | `webgl_materials_physical_transmission_alpha` | Translucent spun crystal goblet, rose orb & iridescent prism over checkerboard | `transmission` + `ior` + `clearcoat` |
| 50 | `webgl_materials_matcap_custom` | 6 procedural studio MatCap shaders (Obsidian, Jade, Copper, Neon, Chrome, Porcelain) | Hardware `shaderMode = 4` |
| 51 | `webgl_materials_envmaps_groundprojected` | Sleek obsidian roadster parked flush on a coastal sand horizon with chrome rims & contact shadow | Ground-projected studio dome |
| 52 | `webgl_watch` | Luxury brushed-steel & 18k gold mechanical wristwatch with sapphire dome & live ticking hands | Fluted bezel + 12 gold markers |
| 53 | `webgl_materials_blending_custom` | 4×6 custom blend-equation matrix (`normal`, `additive`, `multiply`, `subtractive`) over full-bleed checkerboard | Cross-backend hardware blend ops |
| 54 | `webgl_materials_normalmap_object_space` | Sculpted crowned sandstone & gilded bust with high-relief normal mapping on jet-black studio | Orbiting key light |
| 55 | `webgl_materials_texture_partialupdate` | Live partial sub-region `DataTexture` tile patching animating a 6×6 concrete mosaic on jet black | In-place tile update loop |
| 56 | `webgl_pmrem_test` | 2×10 PMREM environment reflection matrix sweeping metallic & dielectric roughness `0.04..0.96` | Jet-black specular calibration |

### 3. Lights & Shadows (17)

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
| 47 | `webgl_lights_luma` | Museum gallery with 4 calibrated Kelvin `spotLight` pools (2700K–6500K) | Plinth sculpture gallery |
| 48 | `webgl_shadowmap_csm` | Architectural sunlit tower avenue casting long crisp directional shadows | Shares world shadow map |
| 49 | `webgl_lights_spotlight_ies` | Architectural gallery wall washed by 4 overlapping colored grazing spotlights | Glowing sconces + plinth orbs |
| 50 | `webgl_lights_spotlights` | 3 sweeping colored spotlights (amber, emerald, violet) with ray-cone helpers on dark floor | Converging spotlight pools |
| 51 | `webgl_lightprobes` | Classic Red/Green Cornell Box lit by ceiling softbox & hemisphere light-probe bounce | Matte blocks + glossy probe sphere |
| 52 | `webgl_shadowmesh` | Planar-projected `scene:shadowMesh` flattening hovering shapes onto vivid green ground | Crisp real-time projected silhouettes |
| 53 | `webgl_shadow_contact` | Hovering `MeshNormalMaterial` TorusKnot, Icosahedron & Box over soft Gaussian contact shadows | Pure white studio aesthetic |
| 54 | `webgl_lights_sunlight` | Architectural desert avenue of 36 crimson & cyan monoliths bathed in sweeping Preetham sunlight | Shared world shadow map + sky dome |
| 55 | `webgl_lightprobes_sponza` | Double-story arched Sponza sandstone colonnade with shaded foreground arcade & sunlit silk drapes | Multi-tier arches + bounce light |

### 4. Instancing & LOD (8)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 47 | `webgl_instancing_dynamic` | 10×10×10 (1,000) animated `instancedMesh` cubes in 1 draw call | Dynamic partial diff upload |
| 48 | `webgl_instancing_raycast` | 125-sphere `instancedMesh` with native per-instance raycast (`hit.instanceId`) | Bounding-sphere acceleration |
| 49 | `webgl_lod` | `scene:lodGroup()` with 4 icosahedron detail tiers (`detail 3 → 2 → 1 → 0`) across depth | Auto-queries `ParaCamera` eye position |
| 50 | `webgl_instancing_performance` | **10,000** faceted octahedron gems in 1 GPU `InstancedMesh` draw call (`draws = 5` total) | 0.01 ms CPU parent spin |
| 51 | `webgl_instancing_scatter` | 360 normal-aligned swaying instanced flowers (stems + blossoms) on rolling terrain | 2 instanced batches |
| 52 | `webgl_instancing_morph` | 16 staggered morph-target pods + 48-instance animated halo ring | Native `morphWeights` |
| 53 | `webgl_mesh_batch` | `scene:batchedMesh` packing 120 heterogeneous pastel boxes, spheres & cones into 1 draw call | Single vertex-colored batch |
| 54 | `webgl_batch_lod_bvh` | Dense receding perspective grid of 225 rainbow TorusKnots + BVH raycast check | Single InstancedMesh draw |

### 5. Lines, Points & Sprites (10)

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
| 61 | `webgl_points_dynamic` | `scene:sampleMeshSurface` morphing 1,200 glowing additive particles across TorusKnot, Sphere & Box | Area-weighted CDF surface sampler |
| 62 | `webgl_points_billboards` | 1,400 soft salmon-pink circular billboard discs drifting across pitch-black space in 1 draw | Anti-aliased disc sprite cloud |

### 6. Animation, IK & Morph (14)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 61 | `webgl_animation_keyframes` | Multi-track timed/eased/material/layered/pingpong keyframe clips | Native C++ sampling |
| 62 | `webgl_animation_skinning_ik` | 4-joint `solveFABRIK` IK arm + weighted `skin` ribbon + live `skeletonHelper` | CPU vertex skinning |
| 63 | `webgl_morphtargets` | Subdivided cube morphing to sphere & twist via `morphTargets` + `morph0`/`morph1` tracks | Up to 8 targets per node |
| 64 | `webgl_animation_multiple` | 6 cloned articulated characters (`Node:clone`) playing independent `idle`/`walk`/`wave` clips | Shared geometry & clip definitions |
| 65 | `webgl_animation_skinning_blending` | Articulated bot + skinned cape cross-fading (`fade = 0.45`) via FSM + additive layer | Native C++ pose blending |
| 66 | `webgl_animation_walk` | Procedural bipedal character walking on an illuminated scrolling treadmill | Hip sway, knee bend & arm swing |
| 67 | `webgl_morphtargets_sphere` | High-res dynamic sphere morphing organically across 3 spherical-harmonic star & ribbed targets | Native `morphTargets` + `morph0..2` tracks |
| 68 | `webgl_animation_skinning_morph` | RobotExpressive golden-yellow articulated robot with waving clip & morphing facial brow | Skeletal clips + morphTargets |
| 69 | `webgl_animation_skinning_additive_blending` | Articulated mannequin blending base idle clip (`layer = 0`) with live additive upper-body pose (`layer = 1`) | Native C++ additive animation layer |
| 70 | `webgl_morphtargets_horse` | Warm chestnut faceted galloping horse combining articulated leg stride with morphing arched neck | Dynamic morph target + gallop cycle |
| 71 | `webgl_morphtargets_face` | Matte porcelain sculpted human head with live ARKit-style smile, brow & jaw-open blendshapes | 2-target facial morph animation |
| 72 | `misc_animation_groups` | `scene:animationGroup` synchronizing 25 crimson cubes across a 5×5 grid via one shared clip | Broadcast clip playback |
| 73 | `misc_animation_keys` | Multi-track keyframe mixer driving eased position, rotation, scale & color tracks on RGB axes | Eased color & transform tracks |
| 74 | `webaudio_timing` | 5 harmonic bouncing white spheres over dark impact pads on a royal-blue stage in jet black | Phased rhythmic pendulum |

### 7. Interactive (14)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 66 | `webgl_interactive_cubes` | 64 cubes with `onPointerEnter`, `onPointerLeave`, `onClick` tween & picking | Shared mouse raycaster |
| 67 | `webgl_interactive_voxelpainter` | 10×10 voxel grid painter: rollover ghost, left-click add voxel, right-click delete voxel | Normal-snapped grid placement |
| 68 | `webgl_interactive_raycasting_points` | Raycasting 400-point 3D wave cloud with hover marker orb & click color painting | `hit.instanceId` on `:points()` |
| 69 | `webgl_interactive_lines` | 20 intersecting 3D Lissajous `fatLine` curves with hover highlight & marker orb | Volumetric picking |
| 70 | `webgl_interactive_buffergeometry` | 2,400 individual vertex-colored triangles in 1 `BufferGeometry` with live raycast beam | Single indexed mesh + picker |
| 71 | `misc_controls_transform` | Interactive 3D TransformControls gizmo (RGB translate arrows, plane handles & rotation rings) | Depth-free overlay gizmo on crate |
| 72 | `misc_controls_orbit` | Iconic Three.js OrbitControls fogged landscape of 240 white faceted pyramids in 1 draw | Hardware linear distance fog |
| 73 | `misc_boxselection` | 3D marquee box-selection highlighting interior cubes across 120 floating rainbow boxes | Live AABB marquee inclusion |
| 74 | `misc_controls_arcball` | `ArcballControls` orthogonal trackball rings framing an ornate steel/brass/walnut antique revolver | Dark-indigo gradient studio |
| 75 | `misc_controls_drag` | 64 interactive multi-colored draggable boxes on white with hover glow & click elevation | Live pointer enter/leave/click |
| 76 | `webgl_sculpt` | Live 3D digital clay sculpting (`scene:sculptBrush`) deforming a terracotta sphere + cursor ring | Interactive click-to-sculpt |
| 77 | `misc_controls_map` | Aerial `MapControls` cityscape of 180 fogged slate-white skyscrapers in 1 `InstancedMesh` draw | Crisp directional shadow contrast |
| 78 | `misc_controls_fly` | Deep-space `FlyControls` procedural Earth (`Tex.earthMap`), atmospheric halo, Moon & 900 stars | Pure jet-black orbital view |
| 79 | `misc_controls_pointerlock` | First-person `PointerLockControls` parkour vista of 110 pastel floating cubes in fogged space | Single instanced batch |

### 8. Clipping, Fog & Helpers (10)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 70 | `webgl_clipping` | Animated hardware clipping plane slicing nested double-sided meshes + shadows | Up to 4 planes (2 on FL 9_3) |
| 71 | `webgl_helpers` | `axesHelper`, `gridHelper`, `boxHelper`, `point/spot/directionalLightHelper`, `layerMask`, `geometryLOD` | Live bounds updates |
| 72 | `webgl_clipping_advanced` | 4 simultaneous animated hardware clipping planes forming a spinning tetrahedral clip cage | Union-discard mode (`intersection = false`) |
| 73 | `webgl_clipping_intersection` | Hardware `clipIntersection = true`: 3 orthogonal planes carving 1/8th octant into 10 rainbow shells | Zero extra shader uniforms (`shapesFogColor.w` sign bit) |
| 74 | `webgl_fog` | Per-scene hardware linear fog (`scene:fog`) fading 18 glowing colonnade lanterns into mist | Custom fog override in ForwardPS & DeferredPS |
| 75 | `webgl_math_obb` | Exact 15-axis Separating Axis Theorem (`scene:obbIntersects`) Oriented Bounding Box collision | Flashes crimson on overlap |
| 76 | `webgl_scene_background` | `scene:background(color)` + `scene:paraScene(false)` suppressing ParaScene sky/fog/terrain | Pure uncluttered backdrop + mirror |
| 77 | `webgl_clipping_stencil` | Dark slate `#263238` studio slicing a gold TorusKnot with 2 clip planes & hot-pink stencil caps | Solid inner cross-section reveal |
| 78 | `webaudio_orientation` | `PositionalAudio` boombox emitting emerald inner & golden outer acoustic cones beside a red baffle wall | Interactive directional cone fan |
| 79 | `webgl_math_orientation_transform` | `Node:rotateTowards` (`Quaternion.rotateTowards`) steering a normal-shaded cone toward an orbiting red dot | Wireframe tracking sphere on black |

### 9. Effects & Marching Cubes (12)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 74 | `webgl_marchingcubes` | Watertight Marching Tetrahedra (MT6) multi-lobe organic metaballs + smooth gradient normals | Iridescent metallic clearcoat + SSR |
| 75 | `webgl_decals` | 6-plane Sutherland-Hodgman `decalGeometry` projecting splatters onto a curved TorusKnot | Click sculpture to stamp new decals |
| 76 | `webgl_mirror` | Gold-framed planar mirror companion reflection + SSR floor | Dual mirror + floor reflections |
| 77 | `webgl_effects_peppersghost` | 4-way holographic Pepper's Ghost glass pyramid flanked by 4 synchronized 90° avatars | Translucent prism + edge glow |
| 78 | `webgl_effects_ascii` | Retro green-phosphor dot-matrix ASCII projection (520 luminance-scaled cells in 1 draw) | InstancedMesh density matrix |
| 79 | `webgl_lensflares` | Camera-projected `node:lensflare` starbursts & hexagonal bokeh ghosts in metallic cube field | Mirrors `THREE.Lensflare` optical axis |
| 80 | `webgl_trails` | 8 luminous comet orbs carving smooth dynamic 3D Lissajous ribbon trails (`updatePositions`) | Additive fade ribbons + SSR floor |
| 81 | `webgl_effects_anaglyph` | Red/cyan stereoscopic anaglyph parallax ghost shells flanking 32 floating chrome bubbles | 3 synchronized InstancedMesh clouds |
| 82 | `webgl_effects_stereo` | Side-by-side stereoscopic Left-Eye & Right-Eye parallax chrome bubble clusters | Split viewport stereo divider |
| 83 | `webgl_volume_cloud` | Fluffy multi-layer volumetric cumulus cloud (45 soft density puffs) in cerulean blue sky | Seamless unlit sky dome |
| 84 | `webgl_portal` | Red/Green/Magenta Cornell-box chamber with dual blue-framed portals & mirrored icosahedra | Synchronized alternate-view portals |
| 85 | `webgl_volume_perlin` | High-frequency 3D Perlin/gyroid porous volumetric isosurface via Marching Tetrahedra (`scene:normal`) | Rainbow normal sponge on jet black |

### 10. Physics, Camera & Postprocessing (28)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 77 | `physics_jolt_instancing` | 120 tumbling rigid bodies (60 boxes + 60 spheres) in 2 `InstancedMesh` draws | Deterministic elastic impulse physics (Desktop & WASM) |
| 78 | `webgl_camera` | Dual perspective & ortho `CameraHelper` frustum gizmos orbiting a wireframe planet & starfield | Live `lookAt` orbit |
| 79 | `webgl_postprocessing_unreal_bloom` | High-emissive HDR neon sculpture (`emissiveIntensity 3.4..4.2`) + soft bloom halos (Film 9) | Shines on both Film 9 HDR & Preset 5/WebGL2 |
| 80 | `webgl_postprocessing_dof` | Receding colonnade with sweeping focus ring, bokeh halos & live `:depthMaterial()` preview | Combines depth shader + focus sweep |
| 81 | `webgl_multiple_scenes` | 2×2 diorama showcase displaying 4 self-contained spinning mini-worlds on plinths | Pyramid, Alpine Pine, Reef & Orbital |
| 82 | `webgl_depth_texture` | Side-by-side PBR shaded architectural sculptures vs hardware linear `depthMaterial` | Hardware `shaderMode = 5` |
| 83 | `webgl_postprocessing` | RGB chromatic-aberration shift showcase with additive R/G/B spectral ghost layers | Faceted glossy polyhedra |
| 84 | `webgl_postprocessing_sobel` | High-contrast monochrome ink-edge silhouette rendering (`edgesGeometry` + `toon`) | Technical sketch look |
| 85 | `webgl_postprocessing_glitch` | Animated horizontal scanline chromatic glitch slices & neon jitter bars | Dynamic offset animation |
| 86 | `webgl_postprocessing_outline` | Vertex-normal inflated back-face neon silhouette outlines (`side = "back"`) | Uniform rim even on TorusKnot |
| 87 | `webgl_postprocessing_pixel` | Crisp retro pixel-art isometric diorama using `NearestFilter` 16×16 `DataTexture`s | Enclosed dark studio vignette |
| 88 | `webgl_postprocessing_unreal_bloom_selective` | Selective HDR bloom cluster: glowing yellow/cyan/rose orbs beside unbloomed dark spheres | Shines on Film 9 & Preset 5/WebGL2 |
| 89 | `webgl_postprocessing_godrays` | Crimson-magenta volumetric godray shafts radiating from 4 architectural ceiling skylights | Layered additive tapered shafts |
| 90 | `webgl_postprocessing_afterimage` | Spinning periwinkle cube leaving 10 cascading translucent motion-blur afterimage trails | Pure black studio trail |
| 91 | `webgl_postprocessing_rgb_halftone` | Pop-art RGB halftone dot-screen shader look across 24 tumbling spectral cubes | Vertex RGB + halftone dot pattern |
| 92 | `webgl_postprocessing_3dlut` | Filmic warm-amber 3D LUT gallery showcasing a sci-fi gold/titanium visor helmet | Calibrated LUT color swatches |
| 93 | `physics_ammo_break` | Breakable brick-red archway, beige lintel & grey domino slabs toppling under sphere impact | Animated rigid fracture cascade |
| 94 | `physics_ammo_terrain` | Sinusoidal crater heightfield terrain with wireframe overlay & 18 bouncing rigid spheres | Live heightfield collision bounce |
| 95 | `physics_rapier_joints` | 6-link golden articulated rigid-body chain suspended from a crimson anchor with hinge pins | Hierarchical joint pendulum |
| 96 | `physics_rapier_vehicle_controller` | 4-wheel suspension red buggy chassis driving over bumps on an endless white grid | Live wheel spin & spring pitch |
| 97 | `games_fps` | Sunlit blue-grey grid FPS Octree Arena with elevated ramp walkway, stairs & bouncing orbs | Architectural courtyard arena |
| 98 | `physics_ammo_volume` | Soft-body red/green pressurized inflatable ball squishing down a steep charcoal ramp beside a color beam | Elastic squash-and-stretch deformation |
| 99 | `physics_rapier_character_controller` | Kinematic blue capsule character controller weaving around crimson crates & emerald collectibles | White grid obstacle course |
| 100 | `physics_rapier_terrain` | Smooth concentric radial-ripple heightfield crater with subtle wireframe topography & tumbling blocks | Analytical heightfield collider |
| 101 | `physics_ammo_instancing` | 200 colorful tumbling instanced cubes & spheres cascading in 2 `InstancedMesh` draws | Neutral grey studio cascade |
| 102 | `webgl_multiple_scenes_comparison` | 50/50 split-screen (sage-green solid vs sky-blue wireframe) with hardware clip & magenta slider dot | `clipping = false` split backdrops |
| 103 | `webgl_multiple_views` | 3 full-bleed color-framed viewport panels framing synchronized rainbow faceted icosahedra | Multi-angle synchronized views |
| 104 | `webgl_postprocessing_procedural` | Full-viewport animated fine-grain RGB stochastic noise pass (`192×108` `NearestFilter` `DataTexture`) | Real-time procedural screen pass |

### 11. Loaders & Exporters (29)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 82 | `webgl_loader_obj` | Native C++ Assimp `scene:parseOBJ` multi-group n-gon rocket with smooth normals | Reuses linked Assimp 5.0.1 + `CParaFile` (Desktop & WASM) |
| 83 | `webgl_loader_obj_mtl` | Native C++ Assimp `scene:parseOBJ(obj, {mtl = mtl})` parsing `Kd`, `Ks`, `Ke`, `Ns` | 5 named material groups via in-memory `IOSystem` |
| 84 | `webgl_loader_stl` | Dual ASCII STL & IEEE-754 50-byte Binary STL (`scene:parseSTL`) side-by-side | Reuses Assimp STL importer + C `lua_pack` |
| 85 | `webgl_loader_ply` | Native C++ Assimp PLY importer (`scene:parsePLY`) with per-vertex RGBA colors | Rainbow nautilus shell (ASCII & Binary PLY) |
| 86 | `webgl_loader_svg` | Reuses ParaWorld's MCML2 `SvgEngine` + `SvgGeometry` (`scene:parseSVG`) | Full W3C SVG 2 paths/arcs/transforms/rounded rects → 3D |
| 87 | `webgl_loader_gltf` | Native C++ Assimp glTF 2.0 / GLB (`scene:parseGLTF` / `:parseGLB`) + `ParaMisc.base64` | Multi-node PBR orbital satellite |
| 88 | `misc_exporter_stl` | Native C++ Assimp round-trip `exportOBJ`, `exportSTLB`, `exportGLB` + live re-import | Exact triangle preservation + binary `glTF` magic verified |
| 89 | `webgl_loader_collada` | Native C++ Assimp COLLADA 1.4.1 (`.dae`) XML parser building 12-mesh articulated rover | Multi-material `parseDAE` |
| 90 | `webgl_loader_fbx` | Native C++ Assimp Autodesk FBX binary export & live re-import (`exportModel("fbx")` + `parseFBX`) | Exact triangle round-trip |
| 91 | `misc_exporter_gltf` | Native C++ Assimp binary `exportGLB` round-trip + valid JSON `exportGLTF` verification | Self-contained GLB + JSON check |
| 92 | `misc_exporter_ply` | Native C++ Assimp `exportPLY` + `parsePLY` round-trip preserving per-vertex RGBA colors | Rainbow Möbius ribbon |
| 93 | `webgl_loader_pdb` | Real Protein Data Bank (`.pdb`) parser building Caffeine (`C8H10N4O2`) CPK atoms & bonds | `scene:parsePDB` (24 atoms, 25 bonds) |
| 94 | `webgl_loader_pcd` | Real Point Cloud Data (`.pcd` ASCII) parser reconstructing a sculpted bust point cloud | `scene:parsePCD` -> GPU `:points()` |
| 95 | `webgl_loader_xyz` | Real `.xyz` coordinate & RGB parser loading a dotted toroidal point-cloud shell | `scene:parseXYZ` (1,728 points) |
| 96 | `webgl_loader_vox` | Binary MagicaVoxel `.vox` RIFF parser (`string.unpack`) + face-culled `voxelMesh` fortress | `scene:buildVOXBytes` + `:parseVOX` |
| 97 | `webgl_loader_gcode` | Real 3D-printer G-code (`G0`/`G1 E`) parser rendering a neon-green & red 3DBenchy boat | `scene:parseGCODE` toolpath layers |
| 98 | `webgl_loader_bvh` | Real Biovision Hierarchy (`.bvh`) motion-capture parser building animated humanoid skeleton | `scene:parseBVH` + `skeletonHelper` |
| 99 | `webgl_loader_gltf_iridescence` | Iridescent crystal-orb table lamp with rainbow interior shade round-tripped via Assimp GLB | `iridescence = 1.0` + `clearcoat` |
| 100 | `webgl_loader_gltf_sheen` | Plush coral-orange tufted velvet loveseat (`sheen` + `sheenColor`) round-tripped via GLB | Soft studio microfiber sheen |
| 101 | `webgl_loader_gltf_transmission` | Optical glass cloche dome (`transmission` + `ior`) over iridescent platter & olives | Assimp GLB transmissive vessel |
| 102 | `misc_exporter_gcode` | Horizontal mesh contour slicer (`exportGCODE`) round-tripped live via `parseGCODE` on grid | Exact layer contour slicing |
| 103 | `webgl_loader_amf` | Additive Manufacturing Format (`.amf` XML) parser building a lavender chess Rook on grid | `scene:parseAMF` (480 triangles) |
| 104 | `webgl_loader_3mf_materials` | 3MF multi-material XML parser assembling a 4-material yellow & charcoal wheel loader | `scene:parse3MF` (132 triangles) |
| 105 | `webgl_loader_vrml` | VRML 2.0 (`.wrl`) `IndexedFaceSet` parser loading a terracotta gabled cottage & shed | `scene:parseVRML` (3 shapes) |
| 106 | `webgl_loader_ldraw` | LDraw LEGO (`.ldr`) parser assembling a studded red/black classic town car with clear glass cab | `scene:parseLDraw` (10 LEGO parts) |
| 107 | `webgl_loader_mdd` | Binary Point-Cache (`.mdd` big-endian IEEE-754) encoder/decoder twisting a normal-shaded cube | `buildMDDBytes` + `parseMDD` (`lua_pack`) |
| 108 | `webgl_loader_gltf_dispersion` | 4×4 translucent optical crystal cubes (`ior 1.15..2.4`, chromatic edge splits) over checkerboard | Assimp GLB + prismatic dispersion |
| 109 | `webgl_loader_gltf_variants` | `KHR_materials_variants` sneaker cycling Midnight Teal, Crimson Suede & Forest Knit live | Live shared `material:set()` swap |
| 110 | `webgl_loader_gltf_anisotropy` | Radial brushed-copper pendant barn lamp (`Tex.brushedRadial`) over a glowing Edison glass bulb | Assimp GLB spun shade + anisotropy |

### 12. Shaders, Sky & Water (13)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 89 | `webgl_shaders_sky` | Hardware Rayleigh + Mie atmospheric sky dome (`scene:skyMaterial`, `shaderMode = 6`) | Animated sunset-to-noon sun elevation |
| 90 | `webgl_shaders_ocean` | Animated Fresnel wave-glitter ocean (`scene:waterMaterial`, `shaderMode = 7`) + sky dome | Zero extra uniforms (`uvOffset` scroll) |
| 91 | `webgl_water` | Translucent tropical lagoon cove (`waterMaterial`, `opacity = 0.78`) over sandy bed & coral | Depth-sorted water surface |
| 92 | `webgl_water_flowmap` | 3 multi-speed scrolling water channels parting around mossy boulders with wake foam | Directional current simulation |
| 93 | `webgl_shader_lava` | Volcanic incandescent magma torus with scrolling `Tex.lavaEmissive` (`emissiveMap`) + magma light | Pulsing HDR radiance |
| 94 | `webgl_shaders_tonemapping` | 7 HDR radiance ramp spheres (`emissiveIntensity` 0.25 → 6.2) + chrome/gold/glass references | Film tone-mapping roll-off |
| 95 | `webgl_panorama_equirectangular` | 360° inside-out `Tex.panoramaEquirect(256)` sphere around chrome orb & brass ring | `side = "back"` panorama |
| 96 | `webgl_panorama_cube` | 6-face procedural skybox cube (`Tex.skyboxFace`) framing an iridescent crystal | Seamless skybox walls |
| 97 | `webgl_shader` | Animated procedural wave-interference plasma field on full-width monolith + SSR floor | Live `dataTexture` plasma update |
| 98 | `webgl_shader2` | 4 spinning cubes each driven by independent live procedural shader patterns | Plasma, Rings, Lattice & Solar |
| 99 | `webgl_shaders_ocean2` | Twilight stormy sea swell (`waterMaterial`, `normalScale = 1.45`) + coastal lighthouse beacon | Sweeping volumetric beam + sky dome |
| 100 | `webaudio_visualizer` | Real-time 48-band harmonic FFT audio spectrum visualizer rendering golden bars on dark monitor | Instanced FFT bars + peak markers |
| 101 | `webgl_tonemapping` | Sculpted 24k gold & bronze Venetian carnival mask demonstrating Filmic HDR highlight roll-off | Grazing lights + horizon studio |

### 13. Modifiers & Simulation (11)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 97 | `webgl_modifier_subdivision` | Loop smooth triangle subdivision (`subdivideGeometry` levels 0, 1, 2, 3) + wireframe cages | Topology-welded neighbor smoothing |
| 98 | `webgl_modifier_simplify` | Spatial vertex-clustering mesh decimation (`simplifyGeometry` 100% → 50% → 25% → 10%) | Monotonic triangle reduction |
| 99 | `webgl_modifier_tessellation` | `tessellateGeometry` splitting icosahedron into unshared rainbow shards exploding dynamically | Real-time `updatePositions` |
| 100 | `webgl_modifier_curve` | `deformAlongCurveGeometry` bending 3D `"PARACRAFT 3D"` text along a closed 3D Catmull-Rom loop | Parallel-transport frame sweep |
| 101 | `webgl_modifier_edgesplit` | `edgeSplitGeometry` comparing smooth (120°), crease-split (42°) & faceted (12°) shading | Angle-threshold vertex normal split |
| 102 | `webgl_gpgpu_birds` | 160-bird Boids flocking simulation (separation, alignment, cohesion) in 1 `InstancedMesh` draw | Real-time heading & bank |
| 103 | `webgl_gpgpu_water` | Interactive 26×26 shallow-water 2D wave-equation PDE heightfield + click-to-ripple | Live dynamic normal recompute |
| 104 | `webgl_gpgpu_protoplanet` | 600-particle Keplerian spiral accretion disk in 1 additive `:points()` cloud | Orbiting glowing protostar |
| 105 | `physics_ammo_cloth` | 14×14 Verlet cloth curtain pinned to brass rail colliding with a moving glossy sphere | 5-iteration constraint solver |
| 106 | `physics_ammo_rope` | Verlet chain pendulum swinging heavy wrecking sphere into a 12-block reactive tower | Periodic auto-reset |
| 107 | `webgl_modifier_curve_instanced` | Twin stacked cyan & emerald `"HELLO THREE.JS"` curved text loops with white spline handle cubes | `deformAlongCurveGeometry` on black |

### 14. BufferGeometry & Raycasting (11)

| # | Three.js Example ID | ParaScene3D APIs Exercised | Notes |
|---|---|---|---|
| 107 | `webgl_buffergeometry` | 3,000 raw non-indexed vertex-colored metallic triangles in 1 `bufferGeometry` | Single draw call |
| 108 | `webgl_buffergeometry_indexed` | 2,048 indexed smooth-shaded vertex-colored saddle-wave triangles sharing 1,089 vertices | Wired overlay + SSR floor |
| 109 | `webgl_buffergeometry_lines` | 7,200-segment luminous 3D rainbow torus-harmonic polyline vortex (`LINESTRIP`) | 3 additive nested harmonic shells |
| 110 | `webgl_buffergeometry_lines_indexed` | Nested 3D Koch snowflake fractal wireframes across 6 additive spectral layers | Indexed `lineSegments` |
| 111 | `webgl_buffergeometry_drawrange` | 3D Plexus neural cube dynamically updating line connectivity (`updatePositions`) | 72 bouncing nodes + live edges |
| 112 | `webgl_buffergeometry_points` | 6,000 vertex-colored 3D point cloud batched into 1 GPU-instanced `:points()` draw | Color-mapped cubic cloud |
| 113 | `webgl_buffergeometry_points_interleaved` | 3,600 interleaved spiral galaxy point cloud with radial color & size variation | Single draw call |
| 114 | `webgl_raycaster_texture` | Native C++ barycentric `hit.uv` & `hit.faceIndex` painting live onto a 2D `DataTexture` | Paints across box, cylinder & plane |
| 115 | `webgl_raycaster_sprite` | Sweeping raycaster picking 24 floating billboard sprites with instant scale/color highlight | Interactive sprite picking |
| 116 | `webgl_raycaster_bvh` | Median-split AABB `scene:buildBVH` accelerating raycasts on 1,728-tri TorusKnot | Wireframe BVH box hierarchy + exact hit |
| 117 | `misc_raycaster_helper` | `scene:raycasterHelper` live beam, origin marker, hit sphere & yellow normal arrow on 3 capsules | Sweeping native raycast gizmo |

## Architecture & Compatibility Notes

- **Vertex layout (`36 B`):** `POSITION(12B) + NORMAL(12B) + TEXCOORD0(8B) + BINORMAL UBYTE4N(4B)` — maps cleanly to `R8G8B8A8_UNORM` across D3D11 (including FL 9_3), D3D12, OpenGL/WebGL2, Metal, Vulkan, and WebGPU without BGRA swizzling.
- **Zero-overhead shader packing (Wave 2 + Wave 3):**
  - Extended shader modes (`SHADER_MATCAP = 4`, `SHADER_DEPTH = 5`, `SHADER_SKY = 6`, `SHADER_WATER = 7`) pack into exact 24-bit integer space in `extra.z` using `billboard == 3` (`rawMode = 0..3`), adding zero extra vertex/instance bytes.
  - Per-scene custom fog (`scene:fog(color, near, far)`) encodes a 3-state flag in `shapesGround.w` (`0` = off, `1` = world fog, `2` = custom scene fog applied directly in both `ForwardPS` and `DeferredPS`).
  - `RectAreaLight` (`type = 4`) packs width/height into existing light uniforms (`pos.w = -2 - halfW`, `dir.xyz = normal * halfH`, `dir.w = invRadius`) and evaluates Karis representative-point specular (graceful point-light fallback on `PARA_FL_9_3`).
  - Hardware `clipIntersection` packs into the sign of `shapesFogColor.w` (`-1` vs `+1`), and `EvalSky`/`EvalWater` use register-lean `PARA_FL_9_3` variants so `ps_4_0_level_9_3` stays within its strict 31-register constant budget.
  - `EvalMatCap` uses `shapesView` on SM4+/OpenGL/WebGL2/Metal/Vulkan/WebGPU and a register-free eye-vector right/up basis on `PARA_FL_9_3`.
- **Nearest-neighbor `DataTexture` filtering:** `dataTexture(..., {nearest = true})` calls `TextureEntity::SetSamplerStateBlocky(true)`, honored by `Renderer.cpp` (`D3DTEXF_POINT` override on D3D11/FL9.3) and `TextureEntityOpenGL.cpp` (`GL_NEAREST` in `LoadUint8Buffer` & `SetSamplerStateBlocky` on OpenGL/WebGL2).
- **Native C++ barycentric raycast UV & face index (Wave 4):** `Scene::ray` and `Scene::rayAll` interpolate vertex texture coordinates via Möller–Trumbore barycentric weights `(1 - u - v, u, v)` and emit 1-based `hit.faceIndex` alongside `hit.uv = {u, v}` and `hit.instanceId`, enabling live 3D UV texture painting (`webgl_raycaster_texture`) with zero extra memory overhead.
- **Spatial & optical NPL utilities (Wave 4):** `Node:lensflare(elements, opts)` projects starburst + hexagonal aperture ghosts along the camera optical axis; `ProceduralGeometry.buildBVH`, `sampleMeshSurface`, `lutColor`, and `obbIntersects` (exact 15-axis SAT) provide pure-NPL acceleration and scientific visualization identical across desktop and WASM.
- **Wave 5 Loaders, Planar Shadows & Multi-Geometry Batching:** `Loaders.lua` adds pure-NPL `parsePDB`, `parsePCD`, `parseXYZ`, binary MagicaVoxel `parseVOX`/`buildVOXBytes` (reusing C `lua_pack` + face-culled `voxelMesh`), `parseGCODE`/`exportGCODE` contour slicer, and `parseBVH` motion-capture rig importer; `Scene3D.lua` adds planar-projected `Node:shadowMesh`, multi-geometry `Node:batchedMesh`, and `Node:textStroke`.
- **Final Wave 6 Manufacturing/CAD/Point-Cache Loaders & Interactive Utilities:** `Loaders.lua` adds pure-NPL `parseAMF` (`.amf` XML), `parse3MF` (multi-material `.model` XML), `parseVRML` (VRML 2.0 `IndexedFaceSet`), `parseLDraw` (`.ldr` studded LEGO bricks & glass), and big-endian binary `buildMDDBytes`/`parseMDD` (reusing C `lua_pack` `>II`/`>f`); `ProceduralGeometry.lua` adds live `sculptBrush` (`inflate`/`pinch`/`flatten` + normal recompute); `Scene3D.lua` adds `rotateTowardsQuat` / `Node:rotateTowards`, `Node:animationGroup`, and `Node:raycasterHelper`.
- **OpenGL & Metal deferred MRT contract:** All pre-lit `DeferredPS` modes (including MatCap and Depth) write sentinel slot `1023` (`code = 254`, `color.a = 1.0`), ensuring `composite.fx` preserves exact pre-lit radiance while keeping tiled deferred point lights active for plain `scene:physical` meshes.

## Verified Multi-Backend Results (Windows 11, RTX 4090 Laptop, 1280×720 / WebGL2 1440×860)

| Backend / Feature Level | `TestScene3D.run()` | Three.js Suite | Leaked Scenes | Notes |
|---|---|---|---|---|
| **D3D11 (`0xb100`, SM 5)** | **103/103 PASS** | **240/240 PASS** | 0 | Full Film 9 PBR, AMF/3MF/VRML/LDraw/MDD + PDB/PCD/XYZ/VOX/GCODE/BVH + Assimp loaders, `sculptBrush`, `rotateTowards`, `animationGroup`, `raycasterHelper`, `onBeforeCompile` & `shaderMaterial`; all 40 Wave 6 renders audited side-by-side vs Three.js |
| **OpenGL (`0x1cc`, SM 4)** | **103/103 PASS** | **240/240 PASS** | 0 | Pixel-identical to D3D11 SM5 across all 240 examples including Sponza, Venetian Mask ToneMapping, Split Comparison, LDraw LEGO, Dispersion Glass & Volume Perlin |
| **D3D11 FL 9_3 (`0x9300`, SM 2)** | *(`--skip-core`: `onBeforeCompile` custom uniforms require SM 3+)* | **240/240 PASS** | 0 | Register-lean FL 9_3 shaders + full 240/240 compatibility with 0 leaks (6 Wave 6 hero captures visually verified) |
| **WebParacraft (WASM / WebGL2)** | **95/95 verified** *(Wave 5–6 pure-NPL ready)* | **160/160 verified** · **240 cataloged** | 0 | Single-instance Studio (`web/scene3d_examples.html`) updated to 240 examples across 14 categories; Wave 5 & Wave 6 are 100% pure-NPL running directly on the verified Wave 4 WASM runtime |
