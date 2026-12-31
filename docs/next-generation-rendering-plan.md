# NPLRuntime next-generation rendering roadmap

**Status — proposal for future implementation.** The baseline is NPLRuntime `unified-crossplatform` at `b010a730` and ParaWorld at `ba09766e2`. The new flags, interfaces, asset format, estimates and performance targets below are proposals. Recheck the baseline before starting development.

Modernize ParaEngine so it can render dense imported models and large editable worlds while existing Paracraft worlds, Haqi, NPL (Neural Parallel Language) scripts, effects and native plugins continue to work unchanged. Keep the legacy renderer available throughout development and after release.

Use [Unreal Engine 5.9](https://www.unrealengine.com/news/unreal-engine-5-9-is-now-available?lang=en) as an architectural reference. Build the implementation independently on ParaRHI. **ParaRender Next** and **ParaGeometry** are working names for the renderer and its Nanite-style virtualized geometry subsystem.

Prioritize phases 0–3. The first delivery should demonstrate a dense static scene with continuous level of detail (LOD), bounded memory and a working legacy fallback. Editable blocks and advanced lighting follow as separate milestones.

## Architecture

| Subsystem | Baseline | Proposed direction |
|---|---|---|
| GPU abstraction | Multi-backend ParaRHI | Optional compute, storage, barrier and indirect draw interfaces |
| Frame scheduling | Sequential calls in the viewport and scene code | Render graph with explicit resource dependencies |
| Scene representation | Scene objects and per-frame render lists | Persistent render proxies and GPU instance data |
| Geometry | Conventional meshes and manual LOD | Streamed clusters with continuous LOD |
| Visibility | CPU frustum, portals and software hierarchical depth tests | GPU instance and cluster culling with CPU fallback |
| Submission | Direct and instanced draws | Cached commands and indirect draws |
| Materials | `.fx` effects and parameter blocks | Cached pipelines with existing effect semantics |
| Lighting | Deferred lighting and selected ray-traced effects | Dynamic global illumination (GI) and reflections |
| Shadows | Conventional shadow maps | Cached virtual shadow pages |
| Anti-aliasing | Post-processing and temporal effects | Temporal reconstruction and upscaling |
| Distant worlds | Terrain cache and impostors | Hierarchical geometry streaming with a transition to existing distant terrain |

```mermaid
flowchart TD
    API["Existing NPL and C++ APIs"] --> Scene["Existing scene objects"]
    Scene --> Legacy["Legacy renderer"]
    Scene --> Proxies["Persistent render scene"]
    Proxies --> GPU["GPU scene and visibility"]
    Proxies --> Mesh["Conventional mesh renderer"]
    GPU --> VG["ParaGeometry"]
    GPU --> Blocks["Block world renderer"]
    GPU --> Mesh
    VG --> Graph["Render graph"]
    Blocks --> Graph
    Mesh --> Graph
    Graph --> Passes["Geometry, shadows, lighting and temporal passes"]
    Passes --> Hooks["NPL post-processing and UI"]
    Hooks --> RHI["ParaRHI"]
    Passes --> RHI
    Legacy --> RHI
    RHI --> Modern["D3D12 / Vulkan / Metal"]
    RHI --> Other["D3D11 / OpenGL / WebGL / WebGPU"]
```

The diagram shows responsibilities. The graph must retain the current ordering of script calls, target changes and other observable side effects in each view.

## Compatibility contract

| Existing interface | Behavior to preserve |
|---|---|
| `ParaScene.*` | Object creation, attachment, visibility, selection and lifetime |
| `ParaAsset.*` | Asset names, handles, loading, replacement and reload |
| `ParaTerrain.*` | Block editing, rendering settings and world queries |
| `ParaEngine.*` | Render targets, drawing commands, readback and device behavior |
| `ParaCamera.*` | Camera transforms, projection and changes of render origin |
| `ParaUI.*` | Composition, clipping and rendering order |
| `ParaMiniSceneGraph` and viewports | Independent cameras, named targets, dirty state, render scripts and pipeline order |
| Attribute objects | Field names, types, defaults and side effects of reads and writes |
| `.fx` effects | Parameters, texture slots, techniques and pass indices |
| Public C++ and binary plugins | Source compatibility, exported names and ordinals, class layouts and virtual tables |
| Worlds and assets | No required conversion, migration or resave |

In the companion ParaWorld checkout, inspect `script/apps/Aries/Creator/Game/Shaders/FancyPostProcessing.lua` and its `test/FancyPostProcessingRegression.lua` fixture. The script binds multiple targets and reads attributes that trigger sky, GI and reflection work. Preserve the contents and availability of targets such as `_DepthTexRT_R32F` and `_BlockInfoRT`. Treat externally visible targets as persistent resources. Finish pending work required by a callback before running it, then respect any bindings and state it leaves for later passes.

Keep existing assets authoritative for picking, collision, serialization, animation and export. Substitute geometry only for eligible draws. Expose new controls through additive, versioned attribute fields after the internal implementation stabilizes.

## Implementation phases

### 0. Capture compatibility and performance baselines

**Effort — 2–3 person-weeks.**

- Inventory [NPL bindings](../NPLRuntime/ParaEngine/ParaScriptBindings/), attribute fields, shader parameters, public headers and [native exports](../NPLRuntime/ParaEngine/ParaEngineClient.def). Archive representative pre-change plugin binaries for testing.
- Record camera paths, callback traces, target captures and performance measurements for Project 530, Haqi town, RealWorld, distant terrain and a dense static benchmark.
- Add a pipeline selector independent of the existing [backend selection](../NPLRuntime/RenderSystem/rhi_core/RHIBackendRegistry.h). Proposed `--render-pipeline=legacy|graph|virtual|auto` selects the original path, graph with conventional draws, graph with eligible virtual geometry, or capability-based selection. Keep `legacy` as the development default. Preserve `--renderer` behavior.

**Exit criterion.** Selecting the legacy path restores the baseline without a world or script change.

### 1. Introduce a render dependency graph

**Effort — 4–6 person-weeks.** Reference Epic's [Render Dependency Graph](https://dev.epicgames.com/documentation/en-us/unreal-engine/render-dependency-graph-in-unreal-engine).

Extract scheduling from [CSceneObject::AdvanceScene](../NPLRuntime/ParaEngine/3dengine/SceneObject.cpp) behind an internal graph. Keep [frame lifecycle](../NPLRuntime/ParaEngine/Core/ParaEngineAppBase.cpp) and [viewport callbacks](../NPLRuntime/ParaEngine/3dengine/Viewport.cpp) intact.

| Private component | Responsibility |
|---|---|
| `RenderGraph` | Compile dependencies and schedule execution |
| `RenderPass` | Declare inputs, outputs and side effects |
| `RenderResourcePool` | Reuse transient textures and buffers after their last use |
| `RenderView` | Track camera, viewport, render origin and per-view state |
| `RenderGraphProfiler` | Report pass timings and resource lifetimes |

Wrap existing calls in ordered passes first. Preserve the conditional order within these groups, including owner draws, mini-scenes, sky, selection, reflections and captures.

```text
Frame
 ├── Scene preparation and shadow passes
 ├── Distant terrain, opaque and alpha-tested geometry
 ├── Characters and deferred lighting
 ├── Water, reflections, transparency and particles
 ├── NPL post-processing
 ├── GUI
 └── Post-UI 3D scenes
```

Validate dependencies before enabling unused-pass elimination, transient resource reuse or parallel recording. Keep NPL callbacks on the existing runtime thread. Preserve single-threaded Web execution and skip callbacks and capture when scene startup fails.

**Exit criterion.** Graph and legacy runs match in callback order, target contents and rendered output within the baseline's measured variation.

### 2. Build a persistent render scene and GPU-driven submission

**Effort — 6–8 person-weeks.** Reference Epic's [Mesh Drawing Pipeline](https://dev.epicgames.com/documentation/en-us/unreal-engine/mesh-drawing-pipeline-in-unreal-engine).

- Use stable handles with generation counters for render proxies. Incrementally update transforms, bounds, materials, mesh references and instance buffers. Invalidate cached draw commands on changes to assets, effects, parameters or device state.
- Add compute-based frustum and hierarchical depth culling, then issue indirect draws. Keep visibility per view and compute shadow casters independently of main-camera occlusion. Retain CPU visibility and conventional drawing for unsupported objects and devices.
- Add optional internal `IRHIComputeDevice`, `IRHIIndirectDrawDevice`, `IRHIStorageBufferDevice` and `IRHIResourceBarrierDevice` interfaces following the [IBlockSkyRayTracer](../NPLRuntime/ParaEngine/Framework/Interface/Render/IBlockSkyRayTracer.h) pattern. Preserve the [IRenderDevice](../NPLRuntime/ParaEngine/Framework/Interface/Render/IRenderDevice.h) virtual table and [RHIDeviceCaps](../NPLRuntime/ParaEngine/Framework/Interface/Render/RHITypes.h) layout.
- Prove the path on D3D12, then port to Vulkan and Metal. Implement native SDL window-surface creation for Linux [Vulkan presentation](../NPLRuntime/RenderSystem/vulkan/RenderContextVulkan.cpp) before measuring that backend.

**Exit criterion.** Render 100,000 repeated static instances with equivalent visibility and meet the CPU submission target below.

### 3. Stream virtualized static geometry

**Effort — 12–18 person-weeks.** Reference Epic's [Nanite overview](https://dev.epicgames.com/documentation/en-us/unreal-engine/nanite-virtualized-geometry-in-unreal-engine).

#### Import and preprocessing

```mermaid
flowchart LR
    A["FBX / GLB / static mesh"] --> B["32-bit geometry import"]
    B --> C["Triangle clustering"]
    C --> D["Hierarchical simplification"]
    D --> E["Cluster dependency graph"]
    E --> F["Compressed geometry pages"]
    B --> G["Compatible fallback mesh"]
```

Capture 32-bit geometry before conversion into legacy structures. The [X file parser](../NPLRuntime/ParaEngine/ParaXModel/XFileParser.cpp) narrows face indices to 16 bits, and the [static model loader](../NPLRuntime/ParaEngine/ParaXModel/ParaXStaticModel.cpp) rejects 65,535 or more indices. Test both vertex addressability and total index count.

Use [meshoptimizer](https://github.com/zeux/meshoptimizer/releases) and its hierarchical clustering implementation as the initial preprocessing foundation. Start with approximately 128 triangles per cluster and 64 KiB pages. Store conservative bounds and geometric error. Preserve material boundaries, UV seams, hard normals and shared edges through simplification.

Write versioned optional `.pgeom` detail data alongside a conventional fallback mesh that fits the existing loader. Keep existing assets usable without preprocessing. Key derived data by source fingerprint and builder version. Validate the fallback in an older client.

#### Runtime rendering

```text
Visible instances → hierarchy traversal → screen-space error selection
    → cluster frustum and depth tests → resident geometry selection
    → indirect rasterization → existing G-buffer and lighting
```

Load missing pages asynchronously through the engine's file and asset abstractions. Keep coarse roots resident, bound upload work and evict pages only after GPU use completes. Draw a complete coarser representation until all required child pages are ready. Fall back to conventional geometry for unavailable, stale, corrupt or unsupported data.

Start with opaque static architecture, scans and repeated detailed objects. Validate rigid BMax models next. Keep skinned characters, transparency, custom vertex deformation and unsupported effects on conventional paths. Begin with hardware rasterization and indirect indexed draws. Add a visibility buffer and compute rasterization for small triangles only if profiling justifies them.

**Exit criterion.** Traverse a scene with at least 100 million source triangles under the residency budget, with continuous LOD, no visible cracks and no synchronous page waits.

### 4. Extend the system to editable block worlds

**Effort — 8–12 person-weeks.**

Reuse [chunk tessellation and rendering](../NPLRuntime/ParaEngine/BlockEngine/), [RealWorld reconstruction](realworld-models.md), the [distant terrain cache](../NPLRuntime/ParaEngine/BlockEngine/DistantTerrainCache.cpp) and existing impostors.

| Distance | Representation |
|---|---|
| Near | Exact editable block geometry |
| Medium | GPU-culled opaque chunk clusters |
| Far | Simplified hierarchical chunk meshes |
| Extreme | Existing terrain hierarchy and impostors |

Build clusters from completed opaque chunk meshes. After edits, invalidate affected clusters and neighboring boundaries, reject stale asynchronous results and use current conventional chunks until replacements are ready. Keep one active representation for each covered region. Handle water, glass and special blocks separately.

**Exit criterion.** Edits remain immediately visible with no holes, double drawing or seams. Block picking, lighting, physics, undo, save/load and multiplayer behavior remain consistent with the authoritative block database.

### 5. Add lighting, virtual shadows and temporal reconstruction

**Effort — 12–20 person-weeks.**

Build on [deferred lighting and block-world effects](../NPLRuntime/ParaEngine/BlockEngine/BlockWorldClient.cpp) and [D3D12 ray-traced sky, irradiance and reflections](../NPLRuntime/RenderSystem/d3d12/BlockSkyD3D12.cpp).

| Reference | Proposed implementation |
|---|---|
| [Lumen](https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-global-illumination-and-reflections-in-unreal-engine) | Surface caches, screen traces and world-space probes for dynamic diffuse GI and reflections |
| Hardware ray tracing | Optional acceleration on capable devices |
| [Virtual Shadow Maps](https://dev.epicgames.com/documentation/en-us/unreal-engine/virtual-shadow-maps-in-unreal-engine) | Sparse shadow pages, cached visibility and local invalidation |
| [Temporal Super Resolution](https://dev.epicgames.com/documentation/en-us/unreal-engine/temporal-super-resolution-in-unreal-engine) | Motion vectors, history rejection and temporal upscaling |

Use block occupancy to accelerate lighting. Invalidate nearby lighting and shadow caches on edits. Keep temporal histories per view and reset them on camera cuts, resize and world changes. Preserve NPL-controlled post-processing and make each new feature independently switchable.

**Exit criterion.** Verify lighting changes after edits, shadow cache invalidation, temporal stability during motion and independent fallback for each feature.

## Platform strategy

Select features by measured capabilities and available memory. Keep conventional rendering available on every existing client.

| Platform | Initial path | Advanced target |
|---|---|---|
| Windows D3D12 | First implementation | Virtual geometry and advanced lighting |
| Linux Vulkan | Enable native presentation | Virtual geometry and advanced lighting |
| macOS Metal | Existing renderer | GPU-driven geometry and advanced lighting |
| Windows D3D11 | Compatible render graph | Selected GPU-driven features |
| Android and iOS | Existing mobile rendering | Geometry under reduced memory budgets |
| WebGL2 | Existing renderer | CPU-selected hierarchical LOD |
| WebGPU | Capability-dependent | Compute-driven geometry where supported |
| Headless server | Null renderer | Unchanged |

## Verification and rollout

### Proposed acceptance targets

Calibrate the hardware, camera paths, image tolerances and run-to-run variation in phase 0. These figures are engineering goals pending measurement.

| Metric | Target |
|---|---:|
| NPL API regression failures | 0 |
| Required world migrations | 0 |
| Pre-change binary plugin compatibility failures | 0 |
| Legacy path frame-time regression | ≤ 3% |
| CPU submission time reduction in the dense instance benchmark | ≥ 70% |
| Source geometry benchmark | ≥ 100 million triangles |
| Reference desktop rendering at 1080p | 60 FPS |
| Initial desktop geometry residency budget | 512 MiB |
| Main-thread waits for streamed geometry | 0 |

### Regression suite

- Exercise [Project 530](../README.md) loading, construction and shader switching, plus [Haqi town](haqi-testing.md) with 36 companion characters, UI, particles and combat.
- Test RealWorld models, editable blocks, distant terrain, [large models crossing tile boundaries](../tests/paracraft/large_model_culling.lua) and a dense static camera fly-through.
- Compare custom effects, callback traces, named render targets, offscreen output, movie capture, multiple viewports, stereo, WebXR and render-origin changes.
- Stress missing or corrupt pages, memory pressure, reload, resize, device loss, world changes and delayed jobs. Check for leaks, stale geometry and incomplete coverage.
- Run [ParaRHI tests](../NPLRuntime/tests/rhi_tests/), pre-change native plugins and unchanged NPL scripts. Verify fallback worlds in older clients and the headless server.

Keep the candidate in the canonical build directory and stage the baseline separately. Alternate runs on the same hardware at the same resolution, settings and camera path. Separate cold streaming from warm runs. Record CPU and GPU pass times, p50/p95/p99 frame times, draw counts, geometry residency, page requests, stalls and image differences.

### Estimated effort

| Milestone | Cumulative person-weeks |
|---|---:|
| Compatibility baseline | 2–3 |
| Render graph | 6–9 |
| GPU-driven submission | 12–17 |
| Virtualized static geometry | 24–35 |
| Editable virtualized worlds | 32–47 |
| Advanced lighting and shadows | 44–67 |
| Cross-platform optimization and stabilization | 52–83 |

These preliminary estimates assume experienced graphics engineers. They cover the proposed milestones. Full UE 5.9 feature parity would require additional research and production validation.

### Release sequence

1. Ship the graph behind an experimental switch with legacy rendering as the default.
2. Enable GPU-driven submission on verified hardware.
3. Release virtualized geometry as an optional asset enhancement.
4. Expand coverage to editable block worlds.
5. Release lighting, shadow and temporal features independently.
6. Promote each feature to automatic selection only after it passes its compatibility and performance gates on the target platform. Keep explicit legacy selection available for rollback.
