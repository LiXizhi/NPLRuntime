#!/usr/bin/env bash
# Stage the canonical app under a stable QA bundle ID separate from the desktop client.
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd -P)"
world="$(cd "${PARAWORLD_ROOT:-$repo/../ParaEngine/paraworld}" && pwd -P)"
source_app="$repo/build/mac/bin/Paracraft.app"
mkdir -p "$repo/build/paracraft-qa/runs"
run="$(mktemp -d "$repo/build/paracraft-qa/runs/run.XXXXXXXX")"
app="$run/Paracraft QA.app"
mkdir "$run/profile" "$run/screens"
/usr/bin/codesign --verify "$source_app"
/usr/bin/ditto "$source_app" "$app"
plist="$app/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier io.paracraft.qa.interactive" "$plist"
/usr/libexec/PlistBuddy -c 'Set :CFBundleName Paracraft QA' "$plist"
/usr/bin/codesign --force --sign "${PARACRAFT_QA_SIGN_IDENTITY:--}" "$app"
cd "$world"
/usr/bin/open -n -F -a "$app" --stdout "$run/console.log" --stderr "$run/stderr.log" \
    --env "LLVM_PROFILE_FILE=${LLVM_PROFILE_FILE:-$run/coverage-%m-%p.profraw}" \
    --args "--renderer=${QA_RENDERER:-auto}" "dev=$world" mc=true isDevEnv=true \
    noupdate=true noclientupdate=true bootstrapper=script/apps/Aries/main_loop.lua \
    "writablepath=$run/profile/"
for attempt in {1..40}; do
    if /usr/bin/grep -Fq "WritablePath: $run/profile/" "$run/profile/log.txt" 2>/dev/null; then
        break
    fi
    sleep 0.25
done
if ! /usr/bin/grep -Fq "WritablePath: $run/profile/" "$run/profile/log.txt" 2>/dev/null; then
    printf 'Isolated profile did not initialize. Inspect %s\n' "$run" >&2
    exit 1
fi
git -C "$repo" rev-parse HEAD >"$run/engine-revision"
git -C "$world" rev-parse HEAD >"$run/scripts-revision"
date '+%Y-%m-%dT%H:%M:%S%z' >"$run/started"
# Reserve the next locale only after the isolated process initialized.
python3 - "$repo/build/paracraft-qa" "$run" <<'PYTHON'
import fcntl
from pathlib import Path
import sys

root, run = map(Path, sys.argv[1:])
with (root / ".locale-lock").open("a") as lock:
    fcntl.flock(lock, fcntl.LOCK_EX)
    state = root / ".next-locale"
    locale = state.read_text().strip() if state.exists() else "zh-CN"
    (run / "locale").write_text(locale + "\n")
    temp = state.with_suffix(".tmp")
    temp.write_text(("en" if locale == "zh-CN" else "zh-CN") + "\n")
    temp.replace(state)
PYTHON
printf '%s\n' "$run"
