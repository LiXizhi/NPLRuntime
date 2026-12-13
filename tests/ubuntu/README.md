# Project 530 on Ubuntu

Run these commands from the NPLRuntimeUnified root. Both launchers look for the game scripts and assets in `../ParaEngine/ParaWorld`. Set `PARAWORLD_ROOT` to override it.

## Web Paracraft

Use the [WebAssembly prerequisites](../../docs/web-dev-workflow.md) for the first build. From an Ubuntu desktop, build and open Project 530 in Google Chrome with

```bash
./tests/ubuntu/launch_web_paracraft_530.sh
```

The launcher uses `scripts/dev_web.sh build` with up to 12 jobs by default. Set `JOBS` to adjust the limit. Fresh builds default to WebGL 2 with robotics disabled. Existing builds reuse the CMake cache.

```bash
# Build without starting the server or browser
JOBS=6 ./tests/ubuntu/launch_web_paracraft_530.sh --build-only
# Open the existing build on a remote NVIDIA X11 desktop
./tests/ubuntu/launch_web_paracraft_530.sh --run-only --nvidia
```

The desktop launcher uses curl to check the local server and systemd to start or reuse it on `127.0.0.1:8088`. Chrome uses a separate profile in `~/.local/share/paracraft-web530/chrome`. Stop the background server with `systemctl --user stop paracraft-530-local`.

For a foreground server without systemd or Chrome, run `./tests/ubuntu/launch_web_paracraft_530.sh --serve-only` with port 8088 free. Open the printed Project 530 URL on the same machine. Press Ctrl+C to stop the server.

## Native Paracraft

```bash
./tests/ubuntu/launch_paracraft_530.sh
# For an NVIDIA remote X11 desktop with Mesa Zink
./tests/ubuntu/launch_paracraft_530.sh --nvidia
```

## Build level 10

The Linux SDL client uses OpenGL for the frame and Vulkan compute for sky occlusion and water and metal reflections. The `--nvidia` option selects Zink for OpenGL on remote X11. It is independent of the ray-query feature.

Install Vulkan-Hpp headers including `vulkan/vulkan_raii.hpp` (tested with Ubuntu 24.04 `libvulkan-dev` 1.3.275) and a Linux DXC with SPIR-V support. CMake searches system paths, `VULKAN_SDK` and sibling directories `../deps/vulkan-rt/include` and `../deps/vulkan-rt/dxc/bin`. Reconfigure after installing the tools.

```bash
cmake -S NPLRuntime -B build-client -DCMAKE_BUILD_TYPE=Release -DNPLRUNTIME_SERVER=OFF \
    -DLINUX=ON -DNPLRUNTIME_RENDERER=OPENGL -DNPLRUNTIME_VULKAN_BLOCK_TRACING=ON
JOBS=6 ./tests/ubuntu/launch_paracraft_530.sh --build-only
PARACRAFT_RT_STATS=1 ./tests/ubuntu/launch_paracraft_530.sh --run-only --nvidia
```

On a fresh machine with custom dependencies, run the launcher's `--build-only` step first to initialize the build directory. Use `-DVULKAN_HPP_INCLUDE_DIR=/path/to/include` and `-DNPLRUNTIME_DXC=/path/to/dxc` for nonstandard locations. Check the configure output for `Linux Vulkan block tracing enabled`. DXC compiles the existing `BlockSky.hlsl` and `BlockReflection.hlsl` into the client. Builds without the tools still support the existing OpenGL presets.

The driver must provide a Vulkan 1.2 compute queue, buffer device addresses, nonuniform sampled image indexing, acceleration structures and ray queries. The Vulkan loader is opened at runtime. The native Vulkan backend currently creates a Win32 surface. The Linux client registers the SDL OpenGL backend, and Zink translates its GL commands to Vulkan. The ray-query device remains separate.

## Reflection performance

When both APIs expose the same device and driver UUIDs, the client can exchange reflection inputs and output in a device-local pixel buffer. This requires GL_EXT_memory_object_fd, GL_EXT_semaphore_fd and the corresponding Vulkan FD export extensions. Binary semaphores synchronize the GPU work. The CPU waits before reusing a pending Vulkan command buffer. Sky visibility still uses a small host buffer when the scene changes.

- Look for `[BlockRT] Reflection transfer: shared GPU buffer` in stderr. Drivers without compatible sharing use host staging automatically. Set `PARACRAFT_RT_STAGING=1` to test that fallback.
- Compare the same camera and resolution with `PARACRAFT_RT_STATS=1`. Let the scene settle and compare several consecutive 120-frame samples. The reported CPU time measures the reflection call including any waits. It excludes the periodic diagnostic pixel readback and does not measure GPU execution time. Camera moves, preset changes and pauses can affect the FPS sample.
- Supported BC1 and BC3 player textures stay compressed on both paths. RGBA8 inputs retain their native precision.

## Verify the in-game result

1. Open Project 530. Enter `/shader 9 skyview=on` to see the unoccluded reference, then `/shader 10 skyview=on`. Sheltered areas near opaque blocks should darken.
2. Enter `/shader 10` and `/shader status`. Check that the active preset is 10 and both Vulkan effects are enabled. Keep water reflections on.
3. In the tested CodeBlockTest world, use `/goto 19177 6 19191` and `/lookat 19176 4 19187` to view the pool. Compare `/shader 9` and `/shader 10`. With stats enabled, check stderr for `[BlockRT]` lines with nonzero water and metal counts and zero hits on other materials.
4. Resize the window to a width that is not a multiple of 64, switch presets again and verify correct alignment. Return to `/shader 9` when finished.
5. To test the unsupported path, relaunch with `PARACRAFT_DISABLE_VULKAN_RT=1`. Select level 9, then request level 10. The client should explain the missing capability and remain on level 9.

For Vulkan validation, install the Khronos validation layer and set `PARACRAFT_RT_VALIDATE=1`. This enables validation only for the ray-query instance. A process-wide `VK_INSTANCE_LAYERS` setting can also affect Zink. Leave diagnostic environment variables unset during normal use.

## Compare with Web Paracraft

Start [the local WebAssembly build and server](../../docs/web-dev-workflow.md) with the same ParaWorld assets and Project 530. Use the same viewport size and pool coordinates as the native test.

1. Enter `/shader 9` and check that the water shows screen-space reflections.
2. Enter `/shader 10`. The browser should explain that ray tracing is unavailable and suggest level 9.
3. Run `/shader status` and confirm that level 9 is still active. Repeat from a lower preset to check that the rejected request preserves it.

Chrome may identify the WebGL 2 renderer as ANGLE on Vulkan. That describes the browser's graphics backend. The WebAssembly client does not have access to the native Vulkan ray-query device.
