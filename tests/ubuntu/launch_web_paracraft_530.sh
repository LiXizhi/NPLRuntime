#!/usr/bin/env bash
# Build and launch Web Paracraft from any working directory.
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
mode=both
nvidia=0
usage() {
    echo "Usage: $0 [--build-only|--run-only|--serve-only] [--nvidia]"
    echo "Defaults to building and opening Project 530 in Chrome. Use --nvidia for remote X11."
    echo "--serve-only serves the existing build in the foreground without Chrome."
}
for arg in "$@"; do
    case "$arg" in
        -h|--help) usage; exit 0 ;;
        --build-only|--run-only|--serve-only)
            if [[ "$mode" != both ]]; then usage >&2; exit 2; fi
            mode="$arg" ;;
        --nvidia) nvidia=1 ;;
        *) usage >&2; exit 2 ;;
    esac
done

if [[ "$mode" == both || "$mode" == --build-only ]]; then
    WEB_ROBOT=OFF WEBGPU=OFF JOBS="${JOBS:-12}" EMCC_CORES=4 nice -n 6 "$root/scripts/dev_web.sh" build
    if [[ "$mode" == --build-only ]]; then exit 0; fi
fi

for ext in js wasm; do
    if [[ ! -s "$root/web/auto_generate_files/ParaCraftSingleThread.$ext" ]]; then
        echo "Missing ParaCraftSingleThread.$ext. Run $0 --build-only first." >&2
        exit 1
    fi
done
world="${PARAWORLD_ROOT:-$root/../ParaEngine/ParaWorld}"
if [[ ! -d "$world/script" ]]; then
    echo "Set PARAWORLD_ROOT to the ParaWorld checkout containing script/ and game assets." >&2
    exit 1
fi
world="$(realpath "$world")"
server=http://127.0.0.1:8088/npl/webparacraft
encoded="$(python3 -c 'import sys, urllib.parse; print(urllib.parse.quote(sys.argv[1]))' "$world")"
url="$server/index.html?searchroot=$encoded/&searchpath=script/&pid=530"
echo "$url"
serve=(python3 -u "$root/scripts/serve_webparacraft.py" --host 127.0.0.1 --port 8088 --searchroot "$world")
if [[ "$mode" == --serve-only ]]; then
    exec "${serve[@]}"
fi

flags=(--user-data-dir="$HOME/.local/share/paracraft-web530/chrome" --no-first-run --no-default-browser-check)
if (( nvidia )); then
    export VK_DRIVER_FILES="${VK_DRIVER_FILES:-/usr/share/vulkan/icd.d/nvidia_icd.json}"
    if [[ ! -r "$VK_DRIVER_FILES" ]]; then
        echo "Cannot read NVIDIA Vulkan driver manifest at $VK_DRIVER_FILES." >&2
        exit 1
    fi
    export MESA_LOADER_DRIVER_OVERRIDE=zink GALLIUM_DRIVER=zink LIBGL_KOPPER_DRI2=true
    flags+=(--ozone-platform=x11 --use-gl=angle --use-angle=vulkan --enable-features=Vulkan --ignore-gpu-blocklist)
fi

unit=paracraft-530-local
if ! systemctl --user is-active --quiet "$unit"; then
    systemd-run --user --unit="$unit" --collect "${serve[@]}"
fi
for attempt in {1..25}; do
    if curl -fsS --max-time 1 -o /dev/null "$server/index.html" 2>/dev/null &&
        systemctl --user is-active --quiet "$unit"; then
        exec google-chrome "${flags[@]}" "$url"
    fi
    sleep 0.2
done
echo "Project 530 server did not start on port 8088. Check journalctl --user -u $unit." >&2
exit 1
