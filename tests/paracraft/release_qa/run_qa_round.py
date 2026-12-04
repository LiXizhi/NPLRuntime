#!/usr/bin/env python3
"""Cross-platform (Windows & macOS) comprehensive, zero-disruption Paracraft RSI QA runner.

Covers the full Minimal Full Pre-Launch QA Matrix aligned with docs/paracraft-release-qa.md:
- Preflight: Mandatory remote Git fetch/merge + incremental Release build & bin64 deploy
- Tier 0 (C++ Native): All 19 CTest suites (RHI 37 shaders, Jolt/Bullet physics, vehicles, audio, NPL bindings)
- Tier 1 (MCML2 UI Engine): All 6 in-engine MCML2 suites (test_paracraft_ui_v2, test_mcml2_h5_css,
  test_movie_editor_v2, test_tailwind, test_legacy_layout_combinations, test_legacy_macro_targets)
- Tier 2 (Heavyweight Subsystems): VehicleSystemRegression (45 builds + 60Hz live physics + sports car collision),
  ContraptionRecipeRegression (93 builds + 60Hz live contraptions), NatureV2ChunkGenerator, NatureSim ecology,
  CommandCatalog + enUS i18n regression gate
- Tier 3 (13 Release Batches & 21 Editor Cases E2E): Zero-disruption live captures with WebP stills,
  H.264 MP4 clips, and chaptered round montage + per-round exploratory diversity mutations
- Tier 4 (WebParacraft): tests/web unit checks + serve_webparacraft.py /fs/manifest + Headless Chrome smoke
"""
from __future__ import annotations

import argparse
from datetime import datetime
import gzip
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import time
import urllib.parse
from typing import Any
import urllib.request

from daily_planner import build_daily_mission_plan
from diversity import build_diversity_profile
from git_triage import (
    apply_round_outcomes,
    load_ledger,
    triage_and_update_ledger,
    write_living_qa_plan,
)
from human_playbooks import run_selected_human_playbooks
from interactive_suite import run_all_52_interactive_scenarios
from paracraft_driver import (
    ParacraftClient,
    build_round_montage,
    find_free_port,
    is_macos,
    is_windows,
)
from render_h5_report import render_report_file
from publish_round_report import prepare_reader_report


# 1-to-1 mapping of all 13 Release Gate Batches from docs/paracraft-release-qa.md
RELEASE_GATE_BATCHES: list[dict[str, Any]] = [
    {"batch": 1, "name": "1. Welcome & offline entry", "name_zh": "1. 欢迎页与离线进入", "case_ids": ["M01_paracraft_ui_v2", "R03_settings_skins_i18n_emoji", "V01_baseline_hud_minimap", "V11_baseline_desktop_menus"]},
    {"batch": 2, "name": "2. World creation & minimap", "name_zh": "2. 世界创建与小地图", "case_ids": ["S03_nature_v2_terrain", "R02_build_undo_save_reopen", "V01_baseline_hud_minimap", "V03_baseline_build_break_undo"]},
    {"batch": 3, "name": "3. Building & inventory", "name_zh": "3. 方块建造与背包", "case_ids": ["M01_paracraft_ui_v2", "R02_build_undo_save_reopen", "V02_baseline_inventory_tabs", "V03_baseline_build_break_undo", "V08_baseline_find_block_search"]},
    {"batch": 4, "name": "4. Settings & environment", "name_zh": "4. 系统设置与环境", "case_ids": ["R03_settings_skins_i18n_emoji", "R07_weather_shaders_distance", "V04_baseline_esc_world_menu", "V05_baseline_settings_all_tabs", "V06_baseline_skin_hotswap"]},
    {"batch": 5, "name": "5. Local save & reopen", "name_zh": "5. 本地保存与重进持久化", "case_ids": ["R02_build_undo_save_reopen", "S01_vehicle_system_full", "V09_baseline_save_world_dialog", "V03_baseline_build_break_undo"]},
    {"batch": 6, "name": "6. World editing & input", "name_zh": "6. 世界编辑、撤销重做与输入", "case_ids": ["R02_build_undo_save_reopen", "M05_legacy_compat_macros", "V03_baseline_build_break_undo", "V10_baseline_play_edit_camera"]},
    {"batch": 7, "name": "7. Code & command blocks", "name_zh": "7. 代码方块、图块与斜杠命令", "case_ids": ["R04_codeblock_commands_errors", "S05_cli_and_i18n_gate", "V13_code_place_open_editor", "V14_code_blockly_workspace", "V15_code_text_run_actor", "V16_code_syntax_error_ui", "V52_slash_commands_and_cleanup"]},
    {"batch": 8, "name": "8. Movie, animation & sound", "name_zh": "8. 电影多轨时间轴、骨骼与音频", "case_ids": ["M03_movie_editor_v2", "G00_ctest_all", "V18_movie_place_timeline_simple", "V19_movie_pro_dopesheet", "V20_movie_actor_keyframes", "V21_movie_camera_pip", "V22_movie_subtitle_text", "V23_movie_weather_time_track"]},
    {"batch": 9, "name": "9. Assets, BMax & world mgmt", "name_zh": "9. BMax 模型、资源搜索与世界管理", "case_ids": ["R06_bmax_assets_world_mgmt", "S01_vehicle_system_full", "V08_baseline_find_block_search", "V25_bmax_place_select", "V26_bmax_edit_transform"]},
    {"batch": 10, "name": "10. World simulation & physics", "name_zh": "10. 物理载具、机关、天气与自然生态", "case_ids": ["S01_vehicle_system_full", "S02_contraption_recipes_full", "S04_nature_ecology_sim", "R07_weather_shaders_distance", "V27_vehicle_library_categories", "V29_vehicle_sports_car_jolt", "V34_vehicle_hovercraft_land", "V41_contraption_elevator_mover", "V45_nature_animals_showcase", "V48_weather_clear_rain_wet"]},
    {"batch": 11, "name": "11. Account, cloud & multiplayer", "name_zh": "11. 账号登录、云端发布与多人联机", "case_ids": []},
    {"batch": 12, "name": "12. Platforms, renderers & Web", "name_zh": "12. 跨平台、多渲染后端与 WebParacraft", "case_ids": ["G00_ctest_all", "R08_web_paracraft_smoke", "V50_shader_settings_panel", "V51_render_distance_aerial"]},
    {"batch": 13, "name": "13. Accessibility & localization", "name_zh": "13. 多语言翻译、字体 Emoji 与布局适配", "case_ids": ["M02_mcml2_h5_css", "M04_tailwind_utility", "R03_settings_skins_i18n_emoji", "S05_cli_and_i18n_gate", "V07_baseline_chat_emoji_help", "V12_baseline_locale_i18n_audit"]},
]

RELEASE_GATE_OPEN_CHECKS = {
    1: "Fresh-profile welcome and blank sign-in interaction.",
    2: "Terrain picker, blank-name feedback and minimap zoom in the UI.",
    3: "Inventory navigation and hotbar selection by mouse or trackpad.",
    4: "Settings tabs and environment panel through the UI.",
    5: "Save and reopen via the local-world menu.",
    6: "Physical mouse and trackpad, movement, flight and mode switching.",
    7: "Visual block editing, actor motion, and stop/rerun behavior.",
    8: "Recorded actor playback, audible cues and playable in-game video export.",
    9: "BMAX transforms, texture/template import, and world management through the editor.",
    10: "Manual simulation fixtures beyond the automated physics and weather cases.",
    11: "Dedicated QA accounts and private two-client multiplayer fixture.",
    12: "Windows, mobile, installer/update and physical input acceptance.",
    13: "Physical CJK IME, keyboard focus and the complete shipping locale matrix.",
}


def _find_headless_browser() -> Path | None:
    candidates = []
    if is_windows():
        candidates = [
            Path(r"C:\Program Files\Google\Chrome\Application\chrome.exe"),
            Path(r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe"),
            Path(r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"),
            Path(r"C:\Program Files\Microsoft\Edge\Application\msedge.exe"),
        ]
    elif is_macos():
        candidates = [
            Path("/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"),
            Path("/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge"),
            Path("/Applications/Chromium.app/Contents/MacOS/Chromium"),
        ]
    for p in candidates:
        if p.is_file():
            return p
    for name in ("google-chrome", "chromium", "chromium-browser", "msedge"):
        w = shutil.which(name)
        if w:
            return Path(w)
    return None


def _case_result(
    cid: str,
    title: str,
    tier: str,
    status: str,
    summary: str,
    duration_s: float,
    assertions_passed: int = 0,
    assertions_failed: int = 0,
    details: str = "",
    images: list[Path] | None = None,
    videos: list[Path] | None = None,
    tags: list[str] | None = None,
) -> dict[str, Any]:
    return {
        "id": cid,
        "title": title,
        "tier": tier,
        "status": status,
        "summary": summary,
        "duration_s": round(duration_s, 2),
        "assertions_passed": assertions_passed,
        "assertions_failed": assertions_failed,
        "details": details,
        "images": [str(p) for p in (images or []) if p and p.is_file()],
        "videos": [str(p) for p in (videos or []) if p and p.is_file()],
        "tags": tags or [],
    }


def _poll_async_npl(client: ParacraftClient, poll_expr: str, timeout_s: float = 120.0, interval_s: float = 1.5) -> Any:
    """Poll an async live-engine regression (e.g. VehicleSystemRegression.lastResult) until completion."""
    deadline = time.time() + timeout_s
    last = None
    while time.time() < deadline:
        last = client.run_npl(poll_expr, timeout=30.0)
        if isinstance(last, dict):
            st = str(last.get("status", "")).lower()
            if st in ("passed", "failed", "done", "error") or last.get("done") is True:
                return last
        time.sleep(interval_s)
    return {"status": "timeout", "last": last}


# ---------------------------------------------------------------------------
# Preflight: Mandatory remote git merge + incremental Release build & deploy
# ---------------------------------------------------------------------------

def preflight_git_sync(repo_dir: Path, label: str) -> None:
    print(f"[Preflight/Git] Fetching and merging latest remote for {label} ({repo_dir.name})...")
    subprocess.run(["git", "-C", str(repo_dir), "fetch", "origin"], check=True,
                   env={**os.environ, "GIT_TERMINAL_PROMPT": "0"})
    proc = subprocess.run(
        ["git", "-C", str(repo_dir), "merge", "--no-edit", "@{u}"],
        capture_output=True, text=True, encoding="utf-8", errors="replace", check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"Git merge failed in {label} ({repo_dir}):\n{proc.stdout}\n{proc.stderr}\n"
            "Resolve conflicts or commit/stash local changes before running QA."
        )
    out_line = (proc.stdout or "").strip().splitlines()[-1:] or ["up to date"]
    print(f"[Preflight/Git] {label}: {out_line[0]}")


def _latest_cpp_commit_ts(engine_dir: Path) -> float:
    proc = subprocess.run(
        ["git", "-C", str(engine_dir), "log", "-1", "--format=%ct", "--", "NPLRuntime/"],
        capture_output=True, text=True, check=False,
    )
    try:
        return float(proc.stdout.strip())
    except ValueError:
        return 0.0


def _deploy_win64_release_to_paraworld(build_bin: Path, target_bin64: Path) -> int:
    skip_prefixes = (
        "test_", "rhi_", "luabind_", "frame_pacing", "adaptive_", "cape_",
        "texture_", "world_perf", "particle_", "physics_", "vehicle_", "block_sky",
        "midi_", "websocket_",
    )
    copied = 0
    target_bin64.mkdir(parents=True, exist_ok=True)
    for item in build_bin.iterdir():
        if not item.is_file():
            continue
        low = item.name.lower()
        if item.suffix.lower() not in (".exe", ".dll"):
            continue
        if low.endswith("_d.exe") or low.endswith("_d.dll") or low.startswith(skip_prefixes):
            continue
        dst = target_bin64 / item.name
        if not dst.exists() or item.stat().st_mtime > dst.stat().st_mtime or item.stat().st_size != dst.stat().st_size:
            shutil.copy2(item, dst)
            copied += 1
    return copied


def _find_cmake_tool(tool_name: str, engine_dir: Path) -> str:
    found = shutil.which(tool_name)
    if found:
        return found
    home = Path.home()
    search_dirs: list[Path] = [
        Path("/opt/homebrew/bin"),
        Path("/usr/local/bin"),
        Path("/Applications/CMake.app/Contents/bin"),
        engine_dir.parent / "deps" / "cmake" / "CMake.app" / "Contents" / "bin",
        home / "lxzsrc" / "deps" / "cmake" / "CMake.app" / "Contents" / "bin",
    ]
    for root_cand in (engine_dir.parent / "deps", home / "lxzsrc" / "deps"):
        if root_cand.is_dir():
            for d in sorted(root_cand.glob("cmake-*"), reverse=True):
                search_dirs.append(d / "CMake.app" / "Contents" / "bin")
    android_cmake = home / "Library" / "Android" / "sdk" / "cmake"
    if android_cmake.is_dir():
        for d in sorted(android_cmake.iterdir(), reverse=True):
            search_dirs.append(d / "bin")
    for d in search_dirs:
        cand = d / tool_name
        if cand.is_file() and os.access(cand, os.X_OK):
            return str(cand)
    return tool_name


def preflight_ensure_built(engine_dir: Path, scripts_dir: Path) -> None:
    cpp_ts = _latest_cpp_commit_ts(engine_dir)
    cmake_bin = _find_cmake_tool("cmake", engine_dir)
    if is_windows():
        build_dir = engine_dir / "build-win64"
        exe = build_dir / "bin" / "ParaEngineClient.exe"
        need_build = (not exe.is_file()) or (cpp_ts > 0 and exe.stat().st_mtime < cpp_ts)
        if need_build:
            print("[Preflight/Build] build-win64 Release is missing or stale; running incremental CMake build...")
            proc = subprocess.run(
                [cmake_bin, "--build", str(build_dir), "--config", "Release", "--parallel", "--", "/v:minimal"],
                cwd=str(engine_dir), check=False,
            )
            if proc.returncode != 0:
                raise RuntimeError(f"Windows Release build failed (exit {proc.returncode})")
        copied = _deploy_win64_release_to_paraworld(build_dir / "bin", scripts_dir / "bin64")
        print(f"[Preflight/Build] Windows Release ready (deployed {copied} updated binaries to ParaWorld/bin64).")
    elif is_macos():
        app_bin = engine_dir / "build" / "mac" / "bin" / "Paracraft.app" / "Contents" / "MacOS" / "Paracraft"
        need_build = (not app_bin.is_file()) or (cpp_ts > 0 and app_bin.stat().st_mtime < cpp_ts)
        if need_build:
            print("[Preflight/Build] build/mac Release is missing or stale; running ./build_linux.sh client...")
            proc = subprocess.run(["bash", "./build_linux.sh", "client"], cwd=str(engine_dir), check=False,
                                  env={**os.environ, "JOBS": "2"})
            if proc.returncode != 0:
                raise RuntimeError(f"macOS client build failed (exit {proc.returncode})")
        subprocess.run([cmake_bin, "--build", str(engine_dir / "build/mac"), "--config", "Release", "--parallel", "2"],
                       check=True)


# ---------------------------------------------------------------------------
# Tier 0: Engine C++ CTest Gate
# ---------------------------------------------------------------------------

def run_g00_ctest(engine_dir: Path, round_dir: Path) -> dict[str, Any]:
    t0 = time.time()
    build_dir = engine_dir / ("build-win64" if is_windows() else "build/mac")
    if not build_dir.exists():
        return _case_result("G00_ctest_all", "G00 C++ 引擎全量 CTest 门禁", "Tier 0 · C++", "Review",
                            f"未找到构建目录 {build_dir}", time.time() - t0, tags=["P0", "C++"])
    ctest_bin = _find_cmake_tool("ctest", engine_dir)
    cmd = [ctest_bin, "--test-dir", str(build_dir), "--output-on-failure", "--no-tests=error", "--timeout", "120", "--parallel", "2"]
    if is_windows():
        cmd.extend(["-C", "Release"])
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace",
                              env={**os.environ, "ALSOFT_DRIVERS": "null"}, check=False)
    except FileNotFoundError as exc:
        return _case_result("G00_ctest_all", "G00 C++ 引擎全量 CTest 门禁", "Tier 0 · C++", "Review",
                            f"未找到 ctest 可执行文件：{exc}", time.time() - t0, tags=["P0", "C++"])
    out = (proc.stdout or "") + ("\n" + proc.stderr if proc.stderr else "")
    (round_dir / "ctest.log").write_text(out, encoding="utf-8")
    m = re.search(r"(\d+)% tests passed, (\d+) tests failed out of (\d+)", out)
    if m:
        failed = int(m.group(2))
        total = int(m.group(3))
        passed = total - failed
        summary_line = m.group(0)
    else:
        passed, failed, summary_line = (1, 0, "passed") if proc.returncode == 0 else (0, 1, f"exit={proc.returncode}")
    return _case_result(
        "G00_ctest_all",
        "G00 C++ 引擎全量 CTest 门禁 (RHI/Jolt/Vehicle/NPL bindings/Audio)",
        "Tier 0 · C++",
        "Pass" if proc.returncode == 0 else "Fail",
        f"CTest ({build_dir.name}): {summary_line}",
        time.time() - t0,
        assertions_passed=passed,
        assertions_failed=failed,
        details=out[-5000:],
        tags=["P0", "C++", "RHI", "Jolt"],
    )


# ---------------------------------------------------------------------------
# Tier 1: All 6 In-Engine MCML2 UI & Layout Suites
# ---------------------------------------------------------------------------

def _run_npl_suite(client: ParacraftClient, cid: str, title: str, tier: str, lua_code: str, tags: list[str], timeout: float = 120.0) -> dict[str, Any]:
    t0 = time.time()
    try:
        res = client.run_npl(lua_code, timeout=timeout)
        passed, failed = 0, 0
        if isinstance(res, dict):
            if "passed" in res and isinstance(res["passed"], int):
                passed = res["passed"]
            if "failed" in res and isinstance(res["failed"], int):
                failed = res["failed"]
            if passed == 0 and failed == 0 and isinstance(res.get("results"), list):
                for item in res["results"]:
                    if isinstance(item, dict):
                        if item.get("ok") or item.get("passed"):
                            passed += 1
                        else:
                            failed += 1
            if failed == 0 and (res.get("ok") is False or res.get("allPassed") is False):
                failed = 1
            elif passed == 0 and failed == 0:
                passed, failed = (1, 0) if res.get("ok") is True else (0, 1)
        elif res is not True:
            failed = 1
        else:
            passed = 1
        status = "Pass" if failed == 0 else "Fail"
        summary = f"通过 {passed} 项断言，失败 {failed} 项。"
        # Prioritize failed items at the top of details so they are never truncated
        detail_obj = res
        if isinstance(res, dict) and isinstance(res.get("results"), list) and failed > 0:
            failed_items = [x for x in res["results"] if isinstance(x, dict) and not (x.get("ok") or x.get("passed"))]
            detail_obj = {"failed_items": failed_items, "passed": passed, "failed": failed}
        return _case_result(
            cid, title, tier, status, summary, time.time() - t0,
            assertions_passed=passed, assertions_failed=failed,
            details=json.dumps(detail_obj, ensure_ascii=False, indent=2)[:8000] if isinstance(detail_obj, (dict, list)) else str(detail_obj)[:8000],
            tags=tags,
        )
    except Exception as exc:
        return _case_result(
            cid, title, tier, "Fail", f"执行异常：{exc}", time.time() - t0,
            assertions_passed=0, assertions_failed=1, details=str(exc), tags=tags,
        )


def run_tier1_mcml2_suites(client: ParacraftClient, selected_cases: set[str] | None = None) -> list[dict[str, Any]]:
    def want(cid: str) -> bool:
        return selected_cases is None or cid in selected_cases

    cases = []
    if want("M01_paracraft_ui_v2"):
        print("[Tier 1] M01 test_paracraft_ui_v2.lua (370+ checks)...")
        cases.append(_run_npl_suite(
            client, "M01_paracraft_ui_v2", "M01 MCML2 Paracraft 全量 UI 现代化回归 (370+ 断言)",
            "Tier 1 · MCML2",
            """
NPL.load("(gl)script/test/MCMLV2/test_paracraft_ui_v2.lua", true);
return System.Windows.mcml.Test.ParacraftUIV2.RunAll();
""",
            ["P0", "MCML2", "Skins", "SVG"],
        ))
        if client.world_path:
            # The welcome-page showcase tests load a temporary stage world.
            client.open_world(path=client.world_path)
            client.wait_for_world(Path(client.world_path))

    if want("M02_mcml2_h5_css"):
        print("[Tier 1] M02 test_mcml2_h5_css.lua (H5/CSS/Flex/Grid/SVG engine)...")
        cases.append(_run_npl_suite(
            client, "M02_mcml2_h5_css", "M02 MCML2 H5/CSS/Flexbox/Grid/SVG 核心引擎回归",
            "Tier 1 · MCML2",
            """
NPL.load("(gl)script/test/MCMLV2/test_mcml2_h5_css.lua", true);
local T = commonlib.gettable("System.Windows.mcml.Test.test_mcml2_h5_css");
return T and T.RunAll and T.RunAll() or { ok = false, err = "missing RunAll" };
""",
            ["P0", "MCML2", "CSS", "Layout"],
        ))

    if want("M03_movie_editor_v2"):
        print("[Tier 1] M03 test_movie_editor_v2.lua (74 checks)...")
        cases.append(_run_npl_suite(
            client, "M03_movie_editor_v2", "M03 电影多轨时间轴、骨骼轨与 PiP 回归 (74 断言)",
            "Tier 1 · MCML2",
            """
NPL.load("(gl)script/test/MCMLV2/test_movie_editor_v2.lua", true);
return System.Windows.mcml.Test.MovieEditorV2.RunAll();
""",
            ["P0", "Movie", "Timeline"],
        ))

    if want("M04_tailwind_utility"):
        print("[Tier 1] M04 test_tailwind.lua...")
        cases.append(_run_npl_suite(
            client, "M04_tailwind_utility", "M04 MCML2 Tailwind 工具类样式表回归",
            "Tier 1 · MCML2",
            """
NPL.load("(gl)script/test/MCMLV2/test_tailwind.lua", true);
local T = commonlib.gettable("System.Windows.mcml.Test.Tailwind");
return T and T.RunAll and T.RunAll() or { ok = false, err = "missing Tailwind.RunAll" };
""",
            ["P0", "MCML2", "CSS"],
        ))

    if want("M05_legacy_compat_macros"):
        print("[Tier 1] M05 legacy layout combinations & macro targets...")
        cases.append(_run_npl_suite(
            client, "M05_legacy_compat_macros", "M05 旧版 MCML 布局组合与教学宏目标回放兼容",
            "Tier 1 · MCML2",
            """
local out = { passed = 0, failed = 0, sub = {} };
local ok1, r1 = pcall(function()
    NPL.load("(gl)script/test/MCMLV2/test_legacy_macro_targets.lua", true);
    local T = commonlib.gettable("System.Windows.mcml.Test.LegacyMacroTargets");
    return T and T.Run and T.Run();
end);
if ok1 and r1 == true then out.passed = out.passed + 1 else out.failed = out.failed + 1 end
out.sub.legacy_macro_targets = { ok = ok1, res = r1 };

local ok2, r2 = pcall(function()
    NPL.load("(gl)script/test/MCMLV2/test_legacy_layout_combinations.lua", true);
    local A = commonlib.gettable("System.Windows.mcml.Test.LegacyLayoutCombinations");
    return A.Run({scenario = "spacing", float = "left", position = "relative"}).summary;
end);
local layoutPass = ok2 and r2.fixtures > 0 and r2.errors == 0 and
    r2.hitFailures == 0 and r2.clickFailures == 0 and r2.restoreFailures == 0;
if layoutPass then out.passed = out.passed + 1 else out.failed = out.failed + 1 end
out.sub.legacy_layout_combinations = { ok = layoutPass, res = r2 };
return out;
""",
            ["P0", "MCML2", "LegacyCompat"],
        ))
    return cases


# ---------------------------------------------------------------------------
# Tier 2: Heavyweight Live-Engine Subsystem Regressions
# ---------------------------------------------------------------------------

def run_tier2_subsystems(
    client: ParacraftClient,
    scripts_dir: Path,
    media_dir: Path,
    selected_cases: set[str] | None = None,
) -> list[dict[str, Any]]:
    def want(cid: str) -> bool:
        return selected_cases is None or cid in selected_cases

    cases = []

    # S01: Full VehicleSystemRegression (15 recipes x 3 = 45 builds + 60Hz live physics + sports car collision!)
    if want("S01_vehicle_system_full"):
        print("[Tier 2] S01 VehicleSystemRegression (45 builds + 60Hz multi-domain physics + collision)...")
        t0 = time.time()
        try:
            client.run_npl("""
NPL.load("(gl)script/apps/Aries/Creator/Game/ParacraftCLI/test/VehicleSystemRegression.lua", true);
local VReg = commonlib.gettable("MyCompany.Aries.Game.ParacraftCLI.VehicleSystemRegression");
VReg.lastResult = nil;
return VReg.Run({origin = {19200, 36, 19380}});
""", timeout=60.0)
            res = _poll_async_npl(
                client,
                'local VReg = commonlib.gettable("MyCompany.Aries.Game.ParacraftCLI.VehicleSystemRegression"); return VReg.lastResult or { status = "running" };',
                timeout_s=150.0,
            )
            col_res = None
            try:
                client.run_npl("""
local VReg = commonlib.gettable("MyCompany.Aries.Game.ParacraftCLI.VehicleSystemRegression");
return VReg.RunSportsCarCollision({19200, 36, 19380});
""", timeout=60.0)
                col_res = _poll_async_npl(client, 'return MyCompany.Aries.Game.ParacraftCLI.VehicleSystemRegression.lastResult;', timeout_s=45)
            except Exception as ce:
                col_res = {"collision_note": str(ce)}

            shot = media_dir / "S01_vehicle_regression.webp"
            try:
                client.save_screenshot_webp(shot)
            except Exception:
                shot = None
            st_str = str(res.get("status", "")).lower() if isinstance(res, dict) else ""
            passed = int(res.get("passed", 0)) if isinstance(res, dict) and isinstance(res.get("passed"), int) else (1 if st_str == "passed" else 0)
            failed = int(res.get("failed", 0)) if isinstance(res, dict) and isinstance(res.get("failed"), int) else (0 if st_str == "passed" else 1)
            collision_ok = isinstance(col_res, dict) and col_res.get("status") == "passed"
            passed += int(collision_ok)
            failed += int(not collision_ok)
            ok = (st_str == "passed" and failed == 0)
            cases.append(_case_result(
                "S01_vehicle_system_full",
                "S01 载具全量真引擎回归 (15配方×3=45构建 + 60Hz六类物理 + 车壳烘焙)",
                "Tier 2 · Subsystems",
                "Pass" if ok else "Fail",
                f"Vehicle system: {st_str or 'unknown'}. Sports-car collision: {col_res.get('status', 'error')}.",
                time.time() - t0,
                assertions_passed=passed, assertions_failed=failed,
                details=json.dumps({
                    "main_error": res.get("error"),
                    "collision": col_res,
                    "metrics": res.get("metrics"),
                    "main": {k: v for k, v in res.items() if k != "metrics"},
                }, ensure_ascii=False, indent=2)[:8000],
                images=[shot] if shot else [],
                tags=["P0", "HotFeature", "Vehicle", "Jolt"],
            ))
        except Exception as exc:
            cases.append(_case_result(
                "S01_vehicle_system_full",
                "S01 载具全量真引擎回归 (15配方×3=45构建 + 60Hz六类物理 + 车壳烘焙)",
                "Tier 2 · Subsystems", "Fail", f"载具全量回归异常：{exc}", time.time() - t0,
                assertions_failed=1, details=str(exc), tags=["P0", "Vehicle"],
            ))

    # S02: Full ContraptionRecipeRegression (31 recipes x 3 = 93 builds + 60Hz live physics)
    if want("S02_contraption_recipes_full"):
        print("[Tier 2] S02 ContraptionRecipeRegression (31 recipes x 3 = 93 builds + 60Hz physics)...")
        t0 = time.time()
        try:
            client.run_npl("""
NPL.load("(gl)script/apps/Aries/Creator/Game/ParacraftCLI/test/ContraptionRecipeRegression.lua", true);
local Reg = commonlib.gettable("MyCompany.Aries.Game.ParacraftCLI.ContraptionRecipeRegression");
Reg.lastResult = nil;
return Reg.Run({origin = {19200, 5, 19320}});
""", timeout=60.0)
            res = _poll_async_npl(
                client,
                'local Reg = commonlib.gettable("MyCompany.Aries.Game.ParacraftCLI.ContraptionRecipeRegression"); return Reg.lastResult or { status = "running" };',
                timeout_s=150.0,
            )
            st_str = str(res.get("status", "")).lower() if isinstance(res, dict) else ""
            passed = int(res.get("passed", 0)) if isinstance(res, dict) and isinstance(res.get("passed"), int) else (1 if st_str == "passed" else 0)
            failed = int(res.get("failed", 0)) if isinstance(res, dict) and isinstance(res.get("failed"), int) else (0 if st_str == "passed" else 1)
            ok = (st_str == "passed" and failed == 0)
            cases.append(_case_result(
                "S02_contraption_recipes_full",
                "S02 物理机关 2.0 全量回归 (31配方×3=93构建 + 60Hz 实景机关仿真)",
                "Tier 2 · Subsystems",
                "Pass" if ok else "Fail",
                f"ContraptionRecipeRegression 状态: {st_str or 'unknown'}（通过 {passed}，失败 {failed}）。",
                time.time() - t0,
                assertions_passed=passed, assertions_failed=failed,
                details=json.dumps(res, ensure_ascii=False, indent=2)[:8000],
                tags=["P0", "Physics", "Contraption"],
            ))
        except Exception as exc:
            cases.append(_case_result(
                "S02_contraption_recipes_full",
                "S02 物理机关 2.0 全量回归 (31配方×3=93构建 + 60Hz 实景机关仿真)",
                "Tier 2 · Subsystems", "Fail", f"物理机关全量回归异常：{exc}", time.time() - t0,
                assertions_failed=1, details=str(exc), tags=["P0", "Physics"],
            ))

    # S03: Nature V2 Terrain Generator
    if want("S03_nature_v2_terrain"):
        print("[Tier 2] S03 test_nature_v2_generator.lua...")
        cases.append(_run_npl_suite(
            client, "S03_nature_v2_terrain", "S03 Nature V2 地形生成器回归 (C++/NPL 双路径 + 4预设 + ChunkV2)",
            "Tier 2 · Subsystems",
            """
NPL.load("(gl)script/apps/Aries/Creator/Game/World/test/test_nature_v2_generator.lua", true);
local T = commonlib.gettable("MyCompany.Aries.Game.World.Test.TestNatureV2");
local passed, hasCpp = T.RunAll();
return { ok = passed > 0, passed = passed, failed = 0, cppGenerator = hasCpp };
""",
            ["P0", "Terrain", "NatureV2"],
        ))

    # S04: Nature Ecology & Wildlife Simulation
    if want("S04_nature_ecology_sim"):
        print("[Tier 2] S04 test_nature_sim.lua (19+ species, models, habitats, plants)...")
        t0 = time.time()
        try:
            client.run_npl("""
NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/Nature/test/test_nature_sim.lua", true);
local Test = commonlib.gettable("MyCompany.Aries.Game.Tasks.Nature.Test");
Test._qaResult = { status = "running" };
Test.RunAll(function(ok, msg)
    Test._qaResult = { status = ok and "passed" or "failed", ok = ok, msg = tostring(msg) };
end);
return true;
""", timeout=60.0)
            res = _poll_async_npl(
                client,
                'local Test = commonlib.gettable("MyCompany.Aries.Game.Tasks.Nature.Test"); return Test._qaResult or { status = "running" };',
                timeout_s=90.0,
            )
            ok = isinstance(res, dict) and res.get("status") == "passed"
            cases.append(_case_result(
                "S04_nature_ecology_sim",
                "S04 自然生态与 19+ 野生生物/植物模拟回归",
                "Tier 2 · Subsystems",
                "Pass" if ok else "Fail",
                f"NatureSim 生态回归{'通过' if ok else '失败'}：{res.get('msg', res) if isinstance(res, dict) else res}",
                time.time() - t0,
                assertions_passed=1 if ok else 0, assertions_failed=0 if ok else 1,
                details=json.dumps(res, ensure_ascii=False, indent=2)[:4000],
                tags=["P0", "HotFeature", "Nature", "Creatures"],
            ))
        except Exception as exc:
            cases.append(_case_result(
                "S04_nature_ecology_sim", "S04 自然生态与 19+ 野生生物/植物模拟回归",
                "Tier 2 · Subsystems", "Fail", f"生态模拟回归异常：{exc}", time.time() - t0,
                assertions_failed=1, details=str(exc), tags=["P0", "Nature"],
            ))

    # S05: CommandCatalog + Full i18n Gate (v2.html + Vehicle + Nature + paracraft_enUS.po)
    if want("S05_cli_and_i18n_gate"):
        print("[Tier 2] S05 CommandCatalog + Full enUS i18n Audit Gate...")
        t0 = time.time()
        try:
            cat_res = client.run_npl("""
NPL.load("(gl)script/apps/Aries/Creator/Game/ParacraftCLI/CommandCatalog.lua", true);
local C = commonlib.gettable("MyCompany.Aries.Game.ParacraftCLI.CommandCatalog");
local r = C and C.Read and C.Read({}) or {};
return { count = tonumber(r.total) or 0, ok = r.ok == true };
""")
            cat_cnt = int(cat_res.get("count", 0)) if isinstance(cat_res, dict) else 0

            i18n_warnings: list[str] = []
            v2_root = scripts_dir / "script" / "apps" / "Aries" / "Creator" / "Game"
            cjk_pat = re.compile(r"[\u4e00-\u9fff]+")
            scan_files = (
                list(sorted(v2_root.rglob("*.v2.html")))
                + list(sorted((v2_root / "Tasks" / "Vehicle").glob("*.html")))
                + list(sorted((v2_root / "Tasks" / "Nature").glob("*.html")))
            )
            for html_file in scan_files:
                txt = html_file.read_text(encoding="utf-8", errors="ignore")
                cleaned = re.sub(r"<!--.*?-->", "", txt, flags=re.S)
                cleaned = re.sub(r"<script.*?</script>", "", cleaned, flags=re.S | re.I)
                cleaned = re.sub(r"<style.*?</style>", "", cleaned, flags=re.S | re.I)
                cleaned = re.sub(r'L"[^"]*"', "", cleaned)
                cleaned = re.sub(r"L'[^']*'", "", cleaned)
                for m in re.finditer(r">([^<]+)<", cleaned):
                    seg = m.group(1).strip()
                    if seg and "<%" not in seg and cjk_pat.search(seg):
                        i18n_warnings.append(f"Raw CJK in {html_file.relative_to(scripts_dir).as_posix()}: {seg[:48]}")
                        break

            po_path = scripts_dir / "config" / "Aries" / "creator" / "language" / "paracraft_enUS.po"
            missing_po: list[str] = []
            if po_path.is_file():
                po_text = po_path.read_text(encoding="utf-8", errors="ignore")
                translated = {
                    m.group(1)
                    for m in re.finditer(r'msgid\s+"((?:\\.|[^"\\])*)"\s*\nmsgstr\s+"((?:\\.|[^"\\])*)"', po_text)
                    if m.group(2).strip()
                }
                for sub_dir in (v2_root / "Tasks" / "Vehicle", v2_root / "Tasks" / "Nature"):
                    if not sub_dir.exists():
                        continue
                    for f in list(sub_dir.rglob("*.lua")) + list(sub_dir.rglob("*.html")):
                        txt = f.read_text(encoding="utf-8", errors="ignore")
                        for m in re.finditer(r'L"((?:\\.|[^"\\])*)"', txt):
                            s = m.group(1)
                            if cjk_pat.search(s) and s not in translated:
                                missing_po.append(f"{sub_dir.name}: {s[:48]}")
                missing_po = sorted(set(missing_po))

            all_issues = i18n_warnings + missing_po
            ok = (cat_cnt > 0 and len(all_issues) == 0)
            status = "Pass" if ok else ("Fail" if cat_cnt == 0 else "Review")
            cases.append(_case_result(
                "S05_cli_and_i18n_gate",
                "S05 CommandCatalog 实时目录与全量 enUS 本地化门禁",
                "Tier 2 · Subsystems",
                status,
                f"CommandCatalog 注册 {cat_cnt} 条命令；扫描 {len(scan_files)} 个 UI 页面与 Vehicle/Nature 词条，发现 {len(all_issues)} 处本地化待补项。",
                time.time() - t0,
                assertions_passed=len(scan_files) + (1 if cat_cnt > 0 else 0),
                assertions_failed=len(all_issues),
                details="\n".join(all_issues[:40]) if all_issues else f"All {len(scan_files)} HTML pages & Vehicle/Nature enUS translations verified clean.",
                tags=["P0", "CLI", "i18n"],
            ))
        except Exception as exc:
            cases.append(_case_result(
                "S05_cli_and_i18n_gate", "S05 CommandCatalog 实时目录与全量 enUS 本地化门禁",
                "Tier 2 · Subsystems", "Fail", f"门禁检查异常：{exc}", time.time() - t0,
                assertions_failed=1, details=str(exc), tags=["P0", "i18n"],
            ))

    return cases


# ---------------------------------------------------------------------------
# Tier 3: Live E2E Release Baseline Batches + Videos + Exploratory Mutations
# ---------------------------------------------------------------------------

def run_tier3_e2e_and_media(client: ParacraftClient, media_dir: Path, diversity: dict[str, Any]) -> list[dict[str, Any]]:
    cases = []

    # R02: Build, Break, Undo/Redo, Persist (Batches 2, 3, 5, 6)
    print("[Tier 3] R02 Build, Break, Undo/Redo & Persistence (+MP4)...")
    t0 = time.time()
    bp = diversity["block_pattern"]
    bid, aid = bp["block_id"], bp["accent_id"]
    try:
        anchor = client.run_npl("""
NPL.load("(gl)script/apps/Aries/Creator/Game/block_engine.lua");
NPL.load("(gl)script/apps/Aries/Creator/Game/Entity/EntityManager.lua");
local BlockEngine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
local EntityManager = commonlib.gettable("MyCompany.Aries.Game.EntityManager");
local player = EntityManager.GetPlayer();
local bx, by, bz = player:GetBlockPos();
local tx, ty, tz = bx + 4, by + 1, bz + 4;
for dx = -2, 2 do for dy = 0, 4 do for dz = -2, 2 do BlockEngine:SetBlock(tx+dx, ty+dy, tz+dz, 0); end end end
return { tx = tx, ty = ty, tz = tz };
""")
        tx, ty, tz = int(anchor["tx"]), int(anchor["ty"]), int(anchor["tz"])
        mp4 = media_dir / "R02_build_undo.mp4"
        cov = media_dir / "R02_build_undo_cover.webp"

        def read_target() -> int:
            return client.run_npl(f"return MyCompany.Aries.Game.BlockEngine:GetBlockId({tx}, {ty}+1, {tz});")

        states = {}
        def step_build(idx: int) -> None:
            if idx == 1:
                client.run_npl(f"""
local BlockEngine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
for dy = 0, 2 do BlockEngine:SetBlock({tx}, {ty}+dy, {tz}, {bid}); end
BlockEngine:SetBlock({tx}+1, {ty}, {tz}, {aid});
BlockEngine:SetBlock({tx}-1, {ty}, {tz}, {aid});
return true;
""")
                states["placed"] = read_target()
            elif idx == 3:
                client.run_npl(f"""
NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/DestroyBlockTask.lua");
local task = MyCompany.Aries.Game.Tasks.DestroyBlock:new({{
    blockX = {tx}, blockY = {ty}+1, blockZ = {tz}, add_to_history = true, donot_drop_item = true
}});
task:Run();
""")
                states["broken"] = read_target()
            elif idx == 5:
                client.run_npl("return MyCompany.Aries.Game.UndoManager.Undo();")
                states["undone"] = read_target()
            elif idx == 7:
                client.run_npl("return MyCompany.Aries.Game.UndoManager.Redo();")
                states["redone"] = read_target()
            elif idx == 9:
                client.run_npl(f'local B = commonlib.gettable("MyCompany.Aries.Game.BlockEngine"); B:SetBlock({tx}, {ty}+1, {tz}, {bid}); B:SetBlock({tx}, {ty}+3, {tz}, {aid}); return true;')
                states["rebuilt"] = read_target()

        client.record_sequence_mp4(mp4, frames=12, fps=4, step_interval=0.16, step_fn=step_build, cover_webp=cov)
        expected = {"placed": bid, "broken": 0, "undone": bid, "redone": 0, "rebuilt": bid}
        if client.world_path:
            world = client.get_world_info()["worldPath"]
            session = client.run_npl("return MyCompany.Aries.Game.BlockEngine:GetSessionId();")
            client.invoke("run_command", {"world": {"operation": "save", "expectedWorldPath": world}})
            client.open_world(path=world)
            client.wait_for_world(Path(client.world_path))
            states["reopened"] = read_target()
            states["fresh_session"] = client.run_npl("return MyCompany.Aries.Game.BlockEngine:GetSessionId();") != session
            expected.update(reopened=bid, fresh_session=True)
        passed = sum(states.get(key) == value for key, value in expected.items())
        ok = passed == len(expected)
        cases.append(_case_result(
            "R02_build_undo_save_reopen", "R02 Block placement, break, undo and redo",
            "Tier 3 · E2E", "Pass" if ok else "Fail",
            f"Verified {passed}/{len(expected)} checkpoints" + (" including save and reopen." if client.world_path else "."),
            time.time() - t0, assertions_passed=passed, assertions_failed=len(expected) - passed,
            details=f"Expected: {expected}\nObserved: {states}", images=[cov], videos=[mp4], tags=["P0", "Batch3"],
        ))
    except Exception as exc:
        cases.append(_case_result("R02_build_undo_save_reopen", "R02 方块建造、拆除重放与场景状态校验", "Tier 3 · E2E", "Fail", str(exc), time.time() - t0, assertions_failed=1))

    # R03: Settings, Skins, Locale & Color Emoji (Batches 4, 13)
    print("[Tier 3] R03 MCML2 Skins, Locale & Color Emoji (+MP4)...")
    t0 = time.time()
    skins = diversity["skin_sequence"]
    emoji_text = diversity["emoji_probe"]
    try:
        mp4 = media_dir / "R03_skins_emoji.mp4"
        cov = media_dir / "R03_skins_emoji_cover.webp"

        observed = []
        def step_skin(idx: int) -> None:
            if idx in (0, 4, 8):
                skin = skins[(idx // 4) % len(skins)]
                observed.append(client.run_npl(f"""
NPL.load("(gl)script/apps/Aries/Creator/Game/mcml2/UISkinManager.lua");
local U = commonlib.gettable("MyCompany.Aries.Game.mcml2.UISkinManager");
U.SetSkin("{skin}", false);
GameLogic.AddBBS("qa_emoji", {json.dumps(emoji_text, ensure_ascii=False)}, 5000, "0 255 180");
return U.GetCurrentSkin();
"""))

        client.record_sequence_mp4(mp4, frames=12, fps=4, step_interval=0.18, step_fn=step_skin, cover_webp=cov)
        checked = sum(actual == expected for actual, expected in zip(observed, skins))
        ok = checked == len(skins)
        cases.append(_case_result(
            "R03_settings_skins_i18n_emoji", "R03 MCML2 皮肤热切换、双语与 FreeType 彩色 Emoji (Batch 4/13)",
            "Tier 3 · E2E", "Pass" if ok else "Fail",
            f"{checked}/{len(skins)} skin selections verified. Color emoji rendering requires separate visual review.",
            time.time() - t0, assertions_passed=checked, assertions_failed=len(skins) - checked,
            details=f"Expected: {skins}. Observed: {observed}. Emoji: {emoji_text}", images=[cov], videos=[mp4], tags=["P0", "Batch4", "Emoji"],
        ))
    except Exception as exc:
        cases.append(_case_result("R03_settings_skins_i18n_emoji", "R03 MCML2 皮肤热切换、双语与 FreeType 彩色 Emoji", "Tier 3 · E2E", "Fail", str(exc), time.time() - t0, assertions_failed=1))

    # R04: CodeBlock & Slash Commands & Error Handling (Batch 7)
    print("[Tier 3] R04 CodeBlock, Slash Commands & Syntax Error Handling (+MP4)...")
    t0 = time.time()
    try:
        syn = client.run_npl("""
local fn, err = loadstring("moveForward(1, 0.5");
local vfn = loadstring("return 6 * 7");
return { invalid_caught = (fn == nil and type(err) == "string"), valid_ok = (vfn ~= nil and vfn() == 42), err = tostring(err) };
""")
        mp4 = media_dir / "R04_code_commands.mp4"
        cov = media_dir / "R04_code_commands_cover.webp"
        time_errors = []

        def step_cmd(idx: int) -> None:
            target = round(0.2 + (idx / 9.0) * 0.6, 2)
            client.run_command(f"/time {target:.2f}")
            current = client.run_npl("return ParaScene.GetTimeOfDaySTD();")
            time_errors.append(abs(current - target))
            if idx == 3:
                client.run_command('/tip "QA CodeBlock & Command OK"')

        client.record_sequence_mp4(mp4, frames=10, fps=4, step_interval=0.18, step_fn=step_cmd, cover_webp=cov)
        passed = sum((bool(syn.get("invalid_caught")), bool(syn.get("valid_ok")), max(time_errors) < 0.03))
        ok = passed == 3
        cases.append(_case_result(
            "R04_codeblock_commands_errors", "R04 代码方块语法拦截与斜杠命令执行 (Batch 7)",
            "Tier 3 · E2E", "Pass" if ok else "Fail",
            f"Verified {passed}/3 checks for NPL compilation, syntax rejection and /time readback.",
            time.time() - t0, assertions_passed=passed, assertions_failed=3 - passed,
            details=f"{syn}\nMaximum /time deviation: {max(time_errors):.5f}", images=[cov], videos=[mp4], tags=["P0", "Batch7"],
        ))
    except Exception as exc:
        cases.append(_case_result("R04_codeblock_commands_errors", "R04 代码方块语法拦截与斜杠命令执行", "Tier 3 · E2E", "Fail", str(exc), time.time() - t0, assertions_failed=1))

    # R06: Assets, BMax Models & Block Search (Batch 9)
    print("[Tier 3] R06 Assets, BMax & Block Search (Batch 9)...")
    t0 = time.time()
    try:
        bres = client.run_npl("""
NPL.load("(gl)script/apps/Aries/Creator/Game/blocks/block_types.lua");
NPL.load("(gl)script/apps/Aries/Creator/Game/Items/ItemClient.lua");
local block_types = commonlib.gettable("MyCompany.Aries.Game.block_types");
local ItemClient = commonlib.gettable("MyCompany.Aries.Game.Items.ItemClient");
local bCode = block_types.get(219);
local bMovie = block_types.get(228);
local bLive = ItemClient.GetItem(10074);
local bVeh = ItemClient.GetItem(10081);
return { code219 = bCode ~= nil, movie228 = bMovie ~= nil, bmax10074 = bLive ~= nil, veh10081 = bVeh ~= nil };
""")
        shot = media_dir / "R06_bmax_assets.webp"
        client.save_screenshot_webp(shot)
        ok = all(bool(bres.get(k)) for k in ("code219", "movie228", "bmax10074", "veh10081"))
        cases.append(_case_result(
            "R06_bmax_assets_world_mgmt", "R06 核心方块索引、BMax (10074) 与载具 (10081) 注册校验 (Batch 9)",
            "Tier 3 · E2E", "Pass" if ok else "Fail",
            f"核心创作方块 219/228/10074/10081 注册与解析校验{'通过' if ok else '失败'}。",
            time.time() - t0, assertions_passed=4 if ok else 0, assertions_failed=0 if ok else 1,
            details=str(bres), images=[shot], tags=["P0", "Batch9", "BMax"],
        ))
    except Exception as exc:
        cases.append(_case_result("R06_bmax_assets_world_mgmt", "R06 核心方块索引与 BMax 注册校验", "Tier 3 · E2E", "Fail", str(exc), time.time() - t0, assertions_failed=1))

    # R07: Weather, Shaders, Lighting & Render Distance (Batch 10)
    print("[Tier 3] R07 Weather, Shaders & Lighting Transition (+MP4)...")
    t0 = time.time()
    weather = diversity["weather_detail"]
    try:
        mp4 = media_dir / "R07_weather_shaders.mp4"
        cov = media_dir / "R07_weather_shaders_cover.webp"
        times, rains = weather["times"], weather["rain"]
        states = []

        def step_env(idx: int) -> None:
            phase = min(len(times) - 1, idx // 4)
            if idx % 4 == 0:
                client.run_command(f"/time {times[phase]:.2f}")
                rain = round(rains[phase] * 10)
                client.run_command(f"/rain {rain}")
                states.append(client.run_npl("""
return {rain = GameLogic.GetSkyEntity():GetRainStrength(), time = ParaScene.GetTimeOfDaySTD()};
"""))

        client.record_sequence_mp4(mp4, frames=12, fps=4, step_interval=0.18, step_fn=step_env, cover_webp=cov)
        client.run_command("/rain 0")
        client.run_command("/time 0.35")
        passed = sum(s["rain"] == round(rain * 10) and abs(s["time"] - target) < 0.03
                     for s, rain, target in zip(states, rains, times))
        cases.append(_case_result(
            "R07_weather_shaders_distance", "R07 天气雨雪、昼夜光影与环境渲染动态校验 (Batch 10)",
            "Tier 3 · E2E", "Pass" if passed == len(times) else "Fail",
            f"Verified rain and time readback for {passed}/{len(times)} phases.",
            time.time() - t0, assertions_passed=passed, assertions_failed=len(times) - passed,
            details=f"Expected: {weather}\nObserved: {states}", images=[cov], videos=[mp4], tags=["P0", "Batch10", "Weather"],
        ))
    except Exception as exc:
        cases.append(_case_result("R07_weather_shaders_distance", "R07 天气雨雪与光影校验", "Tier 3 · E2E", "Fail", str(exc), time.time() - t0, assertions_failed=1))

    return cases


def run_r08_web_smoke(engine_dir: Path, scripts_dir: Path, media_dir: Path) -> dict[str, Any]:
    t0 = time.time()
    serve_py = engine_dir / "scripts" / "serve_webparacraft.py"
    wasm_file = engine_dir / "web" / "auto_generate_files" / "ParaCraftSingleThread.wasm"
    port = find_free_port(18088, 18140)
    proc = subprocess.Popen(
        [sys.executable, "-u", str(serve_py), "--port", str(port), "--host", "127.0.0.1", "--searchroot", str(scripts_dir)],
        cwd=str(engine_dir), stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT,
    )
    images: list[Path] = []
    details: list[str] = []
    try:
        base = f"http://127.0.0.1:{port}"
        ready = False
        for _ in range(20):
            try:
                with urllib.request.urlopen(f"{base}/npl/webparacraft/index.html", timeout=2.0) as r:
                    if r.status == 200:
                        ready = True
                        break
            except Exception:
                time.sleep(0.35)
        if not ready:
            return _case_result("R08_web_paracraft_smoke", "R08 WebParacraft (WASM) 本地服务与无头冒烟 (Batch 12)", "Tier 4 · Web", "Fail", "本地服务未能启动", time.time() - t0, assertions_failed=1)

        manifest_url = f"{base}/fs/manifest?root={scripts_dir.as_posix()}&searchpath=script/"
        with urllib.request.urlopen(manifest_url, timeout=15.0) as r:
            raw_bytes = r.read()
            if r.headers.get("Content-Encoding") == "gzip" or raw_bytes[:2] == b"\x1f\x8b":
                raw_bytes = gzip.decompress(raw_bytes)
            mdata = json.loads(raw_bytes.decode("utf-8", errors="replace"))
        file_count = int(mdata.get("count", 0)) if isinstance(mdata, dict) else 0
        details.append(f"/fs/manifest ok: {file_count} files indexed; WASM present={wasm_file.is_file()}")

        if not file_count or not wasm_file.is_file():
            raise RuntimeError("Empty local-disk manifest or missing WASM file")
        browser = _find_headless_browser()
        try:
            from playwright.sync_api import sync_playwright
        except ImportError:
            sync_playwright = None
        if not browser or sync_playwright is None:
            return _case_result(
                "R08_web_paracraft_smoke", "R08 WebParacraft (WASM) headless smoke",
                "Tier 4 · Web", "Review", "Chromium and Playwright are required for live WASM evidence.",
                time.time() - t0, details="\n".join(details),
            )
        query = urllib.parse.urlencode({
            "searchroot": scripts_dir.as_posix() + "/",
            "searchpath": "script/",
            "world": "worlds/DesignHouse/_emptyworld",
        })
        page_url = f"{base}/npl/webparacraft/keepwork/local.html?{query}"
        with sync_playwright() as playwright:
            chromium = playwright.chromium.launch(executable_path=str(browser), headless=True, args=["--mute-audio"])
            try:
                page = chromium.new_page(viewport={"width": 1280, "height": 720})
                page.on("pageerror", lambda error: details.append(f"Browser error: {error}"))
                page.on("console", lambda msg: details.append(msg.text) if "ParaRHI initialized backend:" in msg.text else None)
                page.goto(page_url, wait_until="domcontentloaded")
                page.wait_for_function("window.EmscriptenInstance?.IsLoaded()", timeout=120000)
                reply = page.evaluate("""() => Promise.race([
                    new Promise(resolve => EmscriptenInstance.ExecuteLuaCode(
                        `local GameLogic = commonlib.getfield("MyCompany.Aries.Game.GameLogic");
                         if GameLogic and GameLogic.RunCommand then pcall(GameLogic.RunCommand, "/clicktocontinue off"); end
                         System.options.disable_click_to_continue = true;
                         ParaEngine.GetAttributeObject():SetField("Enable3DRendering", true);
                         NPL.load("(gl)script/apps/Aries/Desktop/GUIHelper/ClickToContinue.lua");
                         local ctc = commonlib.getfield("MyCompany.Aries.Desktop.GUIHelper.ClickToContinue");
                         if ctc and ctc.Stop then ctc.Stop(); end
                         return ParaEngine.GetStats(0)`, {}, resolve)),
                    new Promise((_, reject) => setTimeout(() => reject(new Error('NPL round-trip timed out')), 15000))
                ])""")
                if not reply.get("success") or not reply.get("result"):
                    raise RuntimeError(f"Browser NPL round-trip failed: {reply!r}")
                details.append(f"NPL round-trip succeeded: {reply['result']}")
                for _ in range(20):
                    wready = page.evaluate("""() => new Promise(resolve => EmscriptenInstance.ExecuteLuaCode(
                        `local GL = commonlib.getfield("MyCompany.Aries.Game.GameLogic");
                         local UI = commonlib.getfield("MyCompany.Aries.Game.mcml2.UIWindowManager");
                         local n = 0;
                         for _ in pairs((UI and UI.windows) or {}) do n = n + 1; end
                         return (GL and GL.is_started == true) or n > 0`, {}, r => resolve(Boolean(r && r.result))))""")
                    if wready:
                        break
                    page.wait_for_timeout(600)
                page.wait_for_timeout(1200)
                webp_out = media_dir / "R08_web_smoke.webp"
                from io import BytesIO
                from PIL import Image
                with Image.open(BytesIO(page.screenshot())) as img:
                    img.convert("RGB").save(webp_out, "WEBP", quality=85)
                images.append(webp_out)
            finally:
                chromium.close()
        return _case_result(
            "R08_web_paracraft_smoke", "R08 WebParacraft (WASM) headless smoke",
            "Tier 4 · Web", "Pass", f"WASM booted in headless Chromium and executed an NPL script. Manifest indexed {file_count} files.",
            time.time() - t0, assertions_passed=3,
            details="\n".join(details), images=images, tags=["P0", "Batch12", "Web"],
        )
    except Exception as exc:
        details.append(str(exc))
        return _case_result(
            "R08_web_paracraft_smoke", "R08 WebParacraft (WASM) headless smoke",
            "Tier 4 · Web", "Fail", str(exc), time.time() - t0,
            assertions_failed=1, details="\n".join(details), tags=["P0", "Batch12", "Web"],
        )
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


def compute_release_gates(cases: list[dict[str, Any]]) -> list[dict[str, Any]]:
    by_id = {c["id"]: c["status"] for c in cases}
    gates = []
    for g in RELEASE_GATE_BATCHES:
        cids = g["case_ids"]
        if not cids:
            status = "Pending"
            note = RELEASE_GATE_OPEN_CHECKS[g["batch"]]
        else:
            statuses = [by_id.get(cid, "Pending") for cid in cids]
            if any(s in ("Fail", "Error") for s in statuses):
                status = "Fail"
            elif any(s in ("Pass", "Review") for s in statuses):
                status = "Review"
            else:
                status = "Pending"
            mapped = ", ".join(f"{cid}={by_id.get(cid, 'Pending')}" for cid in cids)
            note = f"{mapped}. Open checks: {RELEASE_GATE_OPEN_CHECKS[g['batch']]}"
        gates.append({
            "batch": g["batch"],
            "name": g["name"],
            "name_zh": g["name_zh"],
            "status": status,
            "note": note,
        })
    return gates


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine-dir", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--scripts-dir", type=Path, default=Path(__file__).resolve().parents[4] / "ParaEngine" / "ParaWorld")
    parser.add_argument("--out-root", type=Path, default=Path("build/paracraft-qa"))
    parser.add_argument("--port", type=int, help="Native CLI port. macOS uses a free QA port by default.")
    parser.add_argument("--renderer", choices=("auto", "metal", "opengl"), default="auto", help="macOS renderer")
    parser.add_argument("--locale", choices=("zh-CN", "en"), default=None)
    parser.add_argument("--plan-mode", choices=("50-50", "full-release"), default="50-50",
                        help="50-50 daily smoke (50%% new commits + 50%% random revisit) or full-release matrix")
    parser.add_argument("--budget-minutes", type=float, default=30.0, help="Target daily smoke budget in minutes")
    parser.add_argument("--revisit-ratio", type=float, default=0.50, help="Random revisit share (default 0.50)")
    parser.add_argument("--cua-mode", choices=("background", "foreground-cua", "hybrid-unattended"), default="background")
    parser.add_argument("--skip-ctest", action="store_true")
    parser.add_argument("--skip-web", action="store_true")
    parser.add_argument("--no-sync", action="store_true")
    parser.add_argument("--no-build", action="store_true")
    args = parser.parse_args()

    engine_dir = args.engine_dir.resolve()
    scripts_dir = args.scripts_dir.resolve()
    out_root = args.out_root.resolve()
    ledger_path = out_root / "qa_ledger.json"
    plan_md = out_root / "QA_PLAN_LIVING.md"
    report_html = out_root / "report" / "index.html"

    if not args.no_sync:
        preflight_git_sync(engine_dir, "NPLRuntimeUnified")
        preflight_git_sync(scripts_dir, "ParaWorld")
    if not args.no_build:
        preflight_ensure_built(engine_dir, scripts_dir)

    ledger = triage_and_update_ledger(engine_dir, scripts_dir, ledger_path)
    round_num = len(ledger.get("rounds", [])) + 1
    mission_plan = build_daily_mission_plan(
        engine_dir,
        scripts_dir,
        ledger,
        budget_minutes=args.budget_minutes,
        revisit_ratio=args.revisit_ratio,
        force_locale=args.locale,
    )
    diversity = mission_plan["diversity"]
    selected_cases: set[str] | None = (
        set(mission_plan["selected_case_ids"]) if args.plan_mode == "50-50" else None
    )
    selected_playbooks: list[str] | None = (
        mission_plan["selected_playbooks"] if args.plan_mode == "50-50" else None
    )
    if args.renderer != "auto":
        effective_renderer = args.renderer
    elif args.cua_mode == "foreground-cua":
        effective_renderer = mission_plan.get("recommended_renderer", "auto")
    else:
        # macOS hidden LSUIElement windows require Metal (NSOpenGLContext needs a visible drawable)
        effective_renderer = "auto"

    round_dir = out_root / "runs" / f"round-{round_num:03d}"
    media_dir = out_root / "report" / "media" / f"round-{round_num:03d}"
    round_dir.mkdir(parents=True, exist_ok=True)
    media_dir.mkdir(parents=True, exist_ok=True)
    (round_dir / "mission_plan.json").write_text(
        json.dumps(mission_plan, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    print(
        f"[Planner/{args.plan_mode}] Round {round_num}: {mission_plan['new_commits_total']} new commits "
        f"({len(mission_plan['pool_a_new_feature_missions'])} mapped + {len(mission_plan['pool_a_dynamic_diff_missions'])} dynamic diffs) "
        f"+ {len(mission_plan['pool_b_random_revisit_missions'])} weighted-random revisits"
    )

    t_start = time.time()
    cases: list[dict[str, Any]] = []
    vision_queue: list[dict[str, Any]] = []

    if not args.skip_ctest:
        print("[Tier 0] Running all C++ CTest suites...")
        cases.append(run_g00_ctest(engine_dir, round_dir))

    port = args.port if args.port is not None else (find_free_port() if is_macos() else 8099)
    fg_window = args.cua_mode == "foreground-cua"
    print(f"[Client] Starting {'foreground' if fg_window else 'background'} Paracraft on 127.0.0.1:{port} (renderer={effective_renderer})...")
    client = None
    renderer = "Unavailable"
    try:
        if is_macos():
            client = ParacraftClient.launch_macos_qa(
                scripts_dir, engine_dir, round_dir, port, diversity["locale"],
                effective_renderer, foreground=fg_window,
            )
        else:
            client = ParacraftClient.ensure_running(scripts_dir, engine_dir, port=port)
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        cases.append(_case_result("native_startup", "Native QA startup", "Native", "Error", str(exc), 0))
    if client is not None:
        try:
            health = client.health() or {}
            renderer = str(health.get("renderer") or client.run_npl("return ParaEngine.GetStats(0)"))
            if client.world_path:
                cur_w0 = (client.get_world_info() or {}).get("worldPath") or ""
                if not cur_w0 or Path(cur_w0).resolve() != Path(client.world_path).resolve():
                    client.open_world(path=client.world_path)
                    client.wait_for_world(Path(client.world_path))
            client.disable_click_to_continue()
            cases.extend(run_tier1_mcml2_suites(client, selected_cases=selected_cases))
            if client.world_path:
                client.open_world(path=client.world_path)
                client.wait_for_world(Path(client.world_path))
            client.disable_click_to_continue()
            cases.extend(run_tier2_subsystems(client, scripts_dir, media_dir, selected_cases=selected_cases))
            if client.world_path:
                cur_w = (client.get_world_info() or {}).get("worldPath") or ""
                if not cur_w or Path(cur_w).resolve() != Path(client.world_path).resolve():
                    client.open_world(path=client.world_path)
                    client.wait_for_world(Path(client.world_path))
                else:
                    client.dismiss_startup_overlays()
            else:
                client.disable_click_to_continue()
            # Human-Like Computer-Use Playbooks (UI hit-test, click, drag, IME, WASD, 3D build)
            print("[Tier 3 · Human Play] Executing Computer-Use playbooks...")
            human_cases, h_vision = run_selected_human_playbooks(
                client, media_dir, diversity, selected_playbooks=selected_playbooks
            )
            cases.extend(human_cases)
            vision_queue.extend(h_vision)
            client.disable_click_to_continue()
            e2e_cases = run_tier3_e2e_and_media(client, media_dir, diversity)
            if selected_cases is not None:
                e2e_cases = [c for c in e2e_cases if c["id"] in selected_cases]
            cases.extend(e2e_cases)
            if args.plan_mode == "full-release":
                print("[Tier 3] Running 52 interactive UI and 3D video scenarios...")
                cases.extend(run_all_52_interactive_scenarios(client, media_dir, diversity))
        except (OSError, RuntimeError) as exc:
            cases.append(_case_result("native_interrupted", "Native QA interrupted", "Native", "Error", str(exc), 0))
        finally:
            client.close()

    run_web = (not args.skip_web) and (
        selected_cases is None
        or "R08_web_paracraft_smoke" in selected_cases
        or args.cua_mode == "hybrid-unattended"
    )
    if run_web:
        print("[Tier 4] R08 WebParacraft headless boot and NPL round trip...")
        web_case = run_r08_web_smoke(engine_dir, scripts_dir, media_dir)
        cases.append(web_case)
        for img_p in web_case.get("images", []):
            vision_queue.append({
                "file": img_p,
                "playbook": "pb_web_paracraft_interactive",
                "expect": "WebParacraft WASM canvas renders cleanly in browser without WebGL black screen or error overlay.",
            })

    (round_dir / "vision_review_queue.json").write_text(
        json.dumps({"round": round_num, "items": vision_queue}, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )

    clip_inputs = [(c["id"], Path(c["videos"][0]), Path(c["images"][0]) if c["images"] else None) for c in cases if c["videos"]]
    montage_mp4 = media_dir / f"paracraft-qa-r{round_num:03d}.mp4"
    montage_meta = build_round_montage(clip_inputs, montage_mp4, media_dir / "video-index.json")
    if montage_meta:
        montage_meta["video_path"] = str(montage_mp4)

    pass_cnt = sum(1 for c in cases if c["status"] == "Pass")
    fail_cnt = sum(1 for c in cases if c["status"] in ("Fail", "Error"))
    rev_cnt = sum(1 for c in cases if c["status"] not in ("Pass", "Fail", "Error"))
    total_assert_pass = sum(int(c.get("assertions_passed", 0)) for c in cases)
    total_assert_fail = sum(int(c.get("assertions_failed", 0)) for c in cases)
    total_videos = sum(len(c.get("videos", [])) for c in cases)
    total_images = sum(len(c.get("images", [])) for c in cases)
    total_video_sec = round(float(montage_meta.get("duration", 0.0)), 1) if montage_meta else 0.0
    release_gates = compute_release_gates(cases)
    gates_open = any(gate["status"] != "Pass" for gate in release_gates)
    if args.plan_mode == "50-50":
        verdict = "No-Go" if fail_cnt else ("Review Required" if rev_cnt else "Go")
    else:
        verdict = "No-Go" if fail_cnt else ("Review Required" if rev_cnt or gates_open else "Go")

    round_record = {
        "round": round_num,
        "plan_mode": args.plan_mode,
        "cua_mode": args.cua_mode,
        "timestamp": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "os": f"{platform.system()} {platform.release()}",
        "renderer": renderer,
        "evidence": {
            name: str(path) for name, path in {
                "Mission plan (50/50)": round_dir / "mission_plan.json",
                "AI vision review queue": round_dir / "vision_review_queue.json",
                "CTest log": round_dir / "ctest.log",
                "Native startup and engine log": round_dir / "native-console.log",
                "Raw QA results": round_dir / "round.json",
            }.items()
        },
        "revisions": {
            name: subprocess.check_output(["git", "-C", str(repo), "rev-parse", "HEAD"], text=True).strip()
            for name, repo in (("engine", engine_dir), ("paraworld", scripts_dir))
        },
        "verdict": verdict,
        "diversity": diversity,
        "mission_summary": {
            "new_commits_total": mission_plan["new_commits_total"],
            "pool_a_mapped": [m["id"] for m in mission_plan["pool_a_new_feature_missions"]],
            "pool_a_dynamic": [m["id"] for m in mission_plan["pool_a_dynamic_diff_missions"]],
            "pool_b_revisits": [m["id"] for m in mission_plan["pool_b_random_revisit_missions"]],
            "budget": mission_plan["budget"],
            "catalog_coverage": mission_plan["catalog_coverage"],
        },
        "montage": montage_meta,
        "release_gates": release_gates,
        "summary": {
            "total": len(cases),
            "pass": pass_cnt,
            "fail": fail_cnt,
            "review": rev_cnt,
            "assertions_passed": total_assert_pass,
            "assertions_failed": total_assert_fail,
            "videos": total_videos,
            "images": total_images,
            "video_duration_s": total_video_sec,
            "auto_fixed": 0,
            "duration_s": round(time.time() - t_start, 2),
        },
        "cases": cases,
    }
    (round_dir / "round.json").write_text(json.dumps(round_record, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    ledger = load_ledger(ledger_path)
    ledger.setdefault("rounds", []).append(round_record)
    apply_round_outcomes(ledger, round_record, mission_plan=mission_plan)
    ledger_path.write_text(json.dumps(ledger, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    write_living_qa_plan(ledger, plan_md, mission_plan=mission_plan)
    render_report_file(ledger_path, report_html)

    print(f"\n=== Round {round_num} ({args.plan_mode}) Finished: {verdict} (Suites: {pass_cnt}/{len(cases)} Pass, {fail_cnt} Fail, {rev_cnt} Review | Assertions: {total_assert_pass} Pass / {total_assert_fail} Fail) ===")
    print(f"Vision Queue: {round_dir / 'vision_review_queue.json'} ({len(vision_queue)} screenshots queued)")
    print(f"H5 Report   : {report_html}")
    print(f"Living Plan : {plan_md}")
    reader_spec = prepare_reader_report(round_record, round_dir)
    print(f"After visual review, publish both reports and notify DingTalk: publish_round_report.py {reader_spec}")
    if fail_cnt > 0:
        sys.exit(2)


if __name__ == "__main__":
    main()
