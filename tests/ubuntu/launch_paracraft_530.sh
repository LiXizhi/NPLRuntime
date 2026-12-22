#!/usr/bin/env bash
# Build and launch the native SDL2 client from any working directory.
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
mode=both
renderer=opengl
project=530
nvidia=0
extra=()
while (( $# )); do
    case "$1" in
        -h|--help)
            echo "Usage: $0 [--build-only|--run-only] [--nvidia] [auto|opengl] [world_pid] [linuxprofile=auto|low|normal] [linuxframestats=true] [extra_args...]"
            echo "Defaults to building and running Project 530. Use --nvidia for Zink on X11."
            exit 0 ;;
        --build-only) mode=build ;;
        --run-only) mode=run ;;
        --nvidia) nvidia=1 ;;
        auto|opengl|null) renderer="$1" ;;
        --) shift; extra+=("$@"); break ;;
        *)
            if [[ "$1" =~ ^[0-9]+$ ]]; then project="$1"; else extra+=("$1"); fi ;;
    esac
    shift
done

# Also support Ubuntu packages extracted per user alongside the two checkouts.
deps="${LINUX_DEPS_ROOT:-$root/../.linux-deps/root/usr}"
if [[ -d "$deps" ]]; then
    deps="$(cd "$deps" && pwd)"
    if command -v dpkg-architecture >/dev/null; then
        multiarch="$(dpkg-architecture -qDEB_HOST_MULTIARCH)"
    else
        multiarch="$(cc -print-multiarch 2>/dev/null || true)"
    fi
    lib="$deps/lib${multiarch:+/$multiarch}"
    export PATH="$deps/bin:$PATH"
    export LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    export LIBRARY_PATH="$lib${LIBRARY_PATH:+:$LIBRARY_PATH}"
    export CMAKE_PREFIX_PATH="$deps${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
    export BOOST_ROOT="${BOOST_ROOT:-$deps}" SDL_ROOT="${SDL_ROOT:-$deps}"
fi

if [[ "$mode" != run ]]; then
    BUILD_DIR="$root/build-client" CMAKE_EXPORT_COMPILE_COMMANDS=ON "$root/build_linux.sh" client
    if [[ "$mode" == build ]]; then exit 0; fi
fi

exe="${PARAENGINE_EXE:-$root/build-client/bin/ParaCraftSDL2}"
if [[ -z "${PARAENGINE_EXE:-}" && ! -x "$exe" ]]; then
    exe="$root/ParaWorld/bin64/ParaCraftSDL2"
fi
if [[ ! -x "$exe" ]]; then
    echo "ParaCraftSDL2 missing. Run $0 --build-only or set PARAENGINE_EXE." >&2
    exit 1
fi
exe="$(realpath "$exe")"

if [[ -z "${PARAWORLD_ROOT:-}" ]]; then
    for dir in "$root"/../ParaEngine/{ParaWorld,paraworld,Paraworld} "$root/../paracraft_script" "$root/ParaWorld" "$PWD"; do
        if [[ -d "$dir/script" || -f "$dir/paraengine.sig" ]]; then
            PARAWORLD_ROOT="$dir"
            break
        fi
    done
fi
if [[ -z "${PARAWORLD_ROOT:-}" || ( ! -d "$PARAWORLD_ROOT/script" && ! -f "$PARAWORLD_ROOT/paraengine.sig" ) ]]; then
    echo "Set PARAWORLD_ROOT to the ParaWorld checkout containing script/ and game assets." >&2
    exit 1
fi
cd "$PARAWORLD_ROOT"

if (( nvidia )); then
    # Remote X11 desktops can expose only software GL. Use OpenGL over NVIDIA Vulkan.
    export VK_DRIVER_FILES="${VK_DRIVER_FILES:-/usr/share/vulkan/icd.d/nvidia_icd.json}"
    if [[ ! -r "$VK_DRIVER_FILES" ]]; then
        echo "Cannot read NVIDIA Vulkan driver manifest at $VK_DRIVER_FILES." >&2
        exit 1
    fi
    export MESA_LOADER_DRIVER_OVERRIDE=zink GALLIUM_DRIVER=zink LIBGL_KOPPER_DRI2=true
    export SDL_VIDEODRIVER=x11
fi
# Let SDL probe the session unless the caller selected a driver. Older SDL2
# treats a comma-separated driver list as a single unknown driver name.

echo "Launching Project $project from $PWD with $exe ($renderer)"
exec "$exe" "--renderer=$renderer" "dev=$PWD" mc=true debug=main isDevEnv=true \
    noupdate=true noclientupdate=true bootstrapper=script/apps/Aries/main_loop.lua \
    "pid=$project" "${extra[@]}" "paracraft://cmd/loadworld/$project"
