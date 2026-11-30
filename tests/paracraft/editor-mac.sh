#!/usr/bin/env bash
# Record a single batch or select the run language at the fresh welcome screen.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd -P)"
build="$here/../../build/paracraft-qa/tools"
run="$(cd "$1" && pwd -P)"
case_id="$2"
shift 2
case "$case_id" in *[!a-z0-9-]*|'') exit 2;; esac
app="$run/Paracraft QA.app/Contents/MacOS/Paracraft"
pid="$(ps -axo pid=,command= | awk -v app="$app" 'index(substr($0,index($0,$2)),app " ")==1 {if (!found++) print $1}')"
test -n "$pid"
mkdir -p "$build" "$run/videos"
for tool in input record; do
    if [[ ! -x "$build/$tool" || "$here/$tool-mac.swift" -nt "$build/$tool" ]]; then
        flags=()
        if [[ "$tool" == record ]]; then flags=(-parse-as-library); fi
        swiftc ${flags[@]+"${flags[@]}"} "$here/$tool-mac.swift" -o "$build/$tool"
    fi
done
if [[ "$case_id" == language ]]; then
    case "$(cat "$run/locale")" in
        zh-CN) exit 0;; # Fresh profile defaults to Simplified Chinese.
        en) set -- click,1150,65 click,1100,136 wait,0.8;;
        *) exit 2;;
    esac
fi
window="$("$build/input" "$pid" info | cut -d' ' -f1)"
output="$run/videos/$case_id.mp4"
test ! -e "$output"
control="$(mktemp -d)"
record_flags=()
if [[ "$case_id" == movie-audio ]]; then record_flags=(--audio); fi
"$build/record" "$window" "$output" "$control/stop" ${record_flags[@]+"${record_flags[@]}"} &
recorder=$!
cleanup() {
    touch "$control/stop"
    wait "$recorder" || true
    rm -f "$control/stop" "$control/stop.ready"
    rmdir "$control"
}
trap cleanup EXIT
for ((i=0;i<100;i++)); do
    [[ -f "$control/stop.ready" ]] && break
    kill -0 "$recorder"
    sleep 0.1
done
test -f "$control/stop.ready"
sleep 0.5
if [[ $# -gt 0 ]]; then
    "$build/input" "$pid" "$@"
else
    read -r -p 'Press Enter after completing the UI steps to finish recording. ' _
fi
sleep 0.5
touch "$control/stop"
wait "$recorder"
test -s "$output"
printf '%s\n' "$output"
