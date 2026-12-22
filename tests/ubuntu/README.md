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

### Kylin and other Linux desktops

For the Kylin Desktop V10 SP1 and openKylin 2.0 SP1 ARM64 previews, see [building, installing and updating the 530 packages](../../installer/linux/README.md). Build the engine with the target distribution's libraries and use separate APT channels. The offline ZIP contains both debs, version-specific installation commands and a local frame time reporter. The system launcher runs as an ordinary user and keeps worlds and settings separate from the package files.

Use the [Linux build requirements](../../docs/build-system.md) and a desktop OpenGL driver. On ARM64 use native development packages for Boost, curl, OpenSSL, JPEG and SDL2. On Debian-based systems the last four are typically `libcurl4-openssl-dev`, `libssl-dev`, `libjpeg-dev` and `libsdl2-dev`. Install `pkg-config` for distributions without SDL2 CMake targets. The ARM64 client builds the NPL runtime dependency from source. Keep separate build directories for different CPU architectures.

ARM64 desktop builds use shared Boost by default. The openKylin 2.0 SP1 static Boost 1.74 archives lack the position-independent code needed to link the client. Only specify `-DBoost_USE_STATIC_LIBS=ON` with a PIC build. Use a fresh build directory if switching Boost linkage. Check `ldd build-client/bin/ParaCraftSDL2` for missing dependencies on the target machine. The tested openKylin build requires glibc 2.38 and OpenSSL 3. Rebuild on an older distribution with its own development libraries.

The native launcher also checks `../paracraft_script`. The game directory must contain both the matching NPL scripts and game assets. Set `PARAWORLD_ROOT` explicitly if several checkouts are available.

For BLE support install `libglib2.0-dev` before configuring the desktop target. Check the CMake output for `Linux BlueZ client enabled via GIO`. This build links GIO, GObject and GLib. Without those development files, the desktop build omits the BlueZ backend. At runtime the system bus must provide `org.bluez` and the user needs access to a powered adapter. The NPL discovery and GATT workers use their own bus connections. The client leaves existing connections and adapter power settings alone.

For embedded pages on X11 install the distribution's `libwebkit2gtk-4.1-0` package with all runtime dependencies. The client loads `libwebkit2gtk-4.1.so.0` on demand. Check both this library and its `WebKitWebProcess` helper with `ldd` if pages fail to load. The game can start without WebKitGTK. The X11 implementation accepts HTTP, HTTPS and `about:blank`. Use `System.os.WebView.HasNativeView()` for basic page support. Native Wayland embedding is unavailable.

For two-way NPL messages configure `NplBrowserPlugin.Start` with a per-view `bridge.origin` and a `bridge.receivers` table of named functions. The origin must be HTTPS or HTTP on 127.0.0.1. After the page loads check `IsSupportFullWebView(id)` for that window. The global `WebViewVersion` remains zero. The WebKit handler accepts messages from the injected main-frame closure and dispatches to a fixed NPL module. The payload limit is 64 KiB including the envelope. Verify the packaged `NPL.js` with the application before distribution.

For Chinese fonts outside the usual system directories, install Fontconfig development files (`libfontconfig1-dev` on Debian) before configuring, and a font covering Simplified Chinese. Check `fc-match 'sans-serif:lang=zh-cn:charset=4e2d'` and verify Chinese menus and chat input. Fontconfig is optional when the bundled or known fallback fonts are available.

```bash
JOBS=2 ./build_linux.sh client --configure --no-robotics
./build_linux.sh run opengl 530 linuxprofile=auto
# Close the previous process before testing another profile.
./build_linux.sh run opengl 530 linuxprofile=low
./build_linux.sh run opengl 530 linuxprofile=normal
```

Check the `LinuxRenderProfile` log entry for the selected profile and adapter. The default `auto` checks hardware and the distribution ID. Use `low` for a 30 FPS foreground target with up to 64 blocks of view distance, or 48 on software adapters. Explicit channel FPS settings take priority. Only `auto` can shorten the current session's view to 48 and then 32 blocks in response to sustained low frame rates. Use `normal` to keep the original world preferences. Compare the same camera and resolution after loading finishes.

On a machine with at most two logical processors and at most 3 GiB of RAM, `auto` starts at up to 48 blocks. Manual view changes take precedence. Compare performance under the default process scheduler and record CPU affinity if overridden.

Add `linuxframestats=true` to log `LinuxFrameStats` for each group of 120 foreground frame intervals. The report includes average FPS, median and 95th percentile wall time in milliseconds, the number of intervals longer than 40 ms (`over40Ms`), and mean draw calls and triangles per frame. Frame times include presentation and pacing. Focus loss discards the current partial group. For uncapped comparisons only, add `profile_unlimited_fps=true` to both runs and return to normal pacing afterwards.

Set `PE_LINUX_FRAME_TRACE=1` for per-stage mean and peak milliseconds over 120 presentations. The SDL trace separates event polling, WebKit work, NPL, 3D, GUI, pacing and swap time. Compare the same 720p camera motion and keyboard input after each cold start. Keep the host scheduler and guest CPU count fixed. Use `ALSOFT_DRIVERS=null ./AudioPlaybackTest` in the guest to exercise replay, seeking, streaming and looping without a physical audio device.

Check `LinuxSkinPalette` in the trace for large skeletons whose weighted bone indices fit the OpenGL palette. `characters` is part of `scene3D` and `nplMain` is part of `npl`. Their peaks can occur on different frames. Repeat with the trace variable unset to measure ordinary play. Keep `linuxframestats=true` enabled in both cases. Save each log before restarting and run `python3 installer/linux/frame_report.py --last 6 run1.txt run2.txt run3.txt` to compare the final six complete windows per run.

SDL selects the display driver. For session-specific tests set `SDL_VIDEODRIVER=x11` or `SDL_VIDEODRIVER=wayland` if supported. Verify window resizing, focus, minimize/restore, text input and the mouse wheel. On Mesa, `LIBGL_ALWAYS_SOFTWARE=1` can exercise software rendering. Check stderr for video initialization, GL context or framebuffer errors.

#### ARM64 guest with accelerated OpenGL

For a QEMU build with SDL, OpenGL and virglrenderer, attach a virtio GPU to the ARM64 guest using these additional options. The host needs a working OpenGL driver.

```text
-display sdl,gl=on -device virtio-gpu-gl-pci,xres=1280,yres=800,max_outputs=1
```

Use the guest kernel's `virtio_gpu` DRM driver and Mesa's [VirGL driver](https://docs.mesa3d.org/drivers/virgl.html). On openKylin 2.0 SP1 the tested Xorg session used the modesetting driver. Run the checks from that session with access to the render node.

```bash
ls -l /dev/dri
unset LIBGL_ALWAYS_SOFTWARE GALLIUM_DRIVER
glxinfo -B
SDL_VIDEODRIVER=x11 ./build_linux.sh run opengl 530 linuxprofile=auto linuxframestats=true
```

Confirm `Accelerated: yes`, a VirGL renderer backed by the intended host GPU, and the same adapter in the NPL client log. A host software renderer can also sit behind a virtual GPU. Retain the CPU model, vCPU count, view distance, window size, driver and frame statistics with the results. TCG translates guest CPU instructions and can affect frame times even when the host GPU renders the scene.

On a hybrid CPU, compare the default scheduler with a separate run that restricts only the QEMU process to the host's performance cores. Keep the guest vCPU count and memory unchanged. Record the affinity with the results. CPU masks are host-specific. On the tested Windows host, the performance class was selected from `GetSystemCpuSetInformation` and the mask was applied to the new QEMU child process for that run only.

With `NPLRUNTIME_BUILD_TESTS=ON` in the client configuration, build and run the desktop tests separately.

```bash
cmake --build build-client --target LinuxDesktopTest FramePacingTest --parallel 2
ctest --test-dir build-client -R 'linux_desktop_unit|frame_pacing_unit' --output-on-failure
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
