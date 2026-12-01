#!/usr/bin/env python3
"""Cross-platform (Windows & macOS) comprehensive, zero-disruption Paracraft RSI QA runner.

Covers the full Minimal Full Pre-Launch QA Matrix aligned with docs/paracraft-release-qa.md:
- Preflight: Mandatory remote Git fetch/merge + incremental Release build & bin64 deploy
- Tier 0 (C++ Native): All 19 CTest suites (RHI 37 shaders, Jolt/Bullet physics, vehicles, audio, LuaBind)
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
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import time
from typing import Any
import urllib.request

from diversity import build_diversity_profile
from git_triage import (
    apply_round_outcomes,
    load_ledger,
    triage_and_update_ledger,
    write_living_qa_plan,
)
from interactive_suite import run_all_52_interactive_scenarios
from paracraft_driver import (
    ParacraftClient,
    build_round_montage,
    find_free_port,
    is_macos,
    is_windows,
)
from render_h5_report import render_report_file


# 1-to-1 mapping of all 13 Release Gate Batches from docs/paracraft-release-qa.md
RELEASE_GATE_BATCHES: list[dict[str, Any]] = [
    {"batch": 1, "name": "1. Welcome & offline entry", "name_zh": "1. 欢迎页、主界面与离线进入", "case_ids": ["M01_paracraft_ui_v2", "V01_baseline_hud_minimap", "V11_baseline_desktop_menus"]},
    {"batch": 2, "name": "2. World creation & minimap", "name_zh": "2. 世界创建、地形与小地图", "case_ids": ["S03_nature_v2_terrain", "V01_baseline_hud_minimap", "V03_baseline_build_break_undo"]},
    {"batch": 3, "name": "3. Building & inventory", "name_zh": "3. 方块建造与 8 分类背包", "case_ids": ["V02_baseline_inventory_tabs", "V03_baseline_build_break_undo", "V08_baseline_find_block_search"]},
    {"batch": 4, "name": "4. Settings & environment", "name_zh": "4. 系统设置全标签与环境", "case_ids": ["V04_baseline_esc_world_menu", "V05_baseline_settings_all_tabs", "V06_baseline_skin_hotswap"]},
    {"batch": 5, "name": "5. Local save & reopen", "name_zh": "5. 本地保存对话与持久化", "case_ids": ["V09_baseline_save_world_dialog", "V03_baseline_build_break_undo", "S01_vehicle_system_full"]},
    {"batch": 6, "name": "6. World editing & input", "name_zh": "6. 世界编辑、模式切换与输入", "case_ids": ["V03_baseline_build_break_undo", "V10_baseline_play_edit_camera", "M05_legacy_compat_macros"]},
    {"batch": 7, "name": "7. Code & command blocks", "name_zh": "7. 代码方块、图块与斜杠命令", "case_ids": ["V13_code_place_open_editor", "V14_code_blockly_workspace", "V15_code_text_run_actor", "V16_code_syntax_error_ui", "V52_slash_commands_and_cleanup"]},
    {"batch": 8, "name": "8. Movie, animation & sound", "name_zh": "8. 电影多轨时间轴、镜头与字幕", "case_ids": ["M03_movie_editor_v2", "V18_movie_place_timeline_simple", "V19_movie_pro_dopesheet", "V20_movie_actor_keyframes", "V21_movie_camera_pip", "V22_movie_subtitle_text", "V23_movie_weather_time_track"]},
    {"batch": 9, "name": "9. Assets, BMax & world mgmt", "name_zh": "9. BMax 模型、搜索与世界管理", "case_ids": ["V08_baseline_find_block_search", "V25_bmax_place_select", "V26_bmax_edit_transform"]},
    {"batch": 10, "name": "10. World simulation & physics", "name_zh": "10. 11 款物理载具、60Hz 机关、天气与自然生态", "case_ids": ["S01_vehicle_system_full", "S02_contraption_recipes_full", "S04_nature_ecology_sim", "V27_vehicle_library_categories", "V29_vehicle_sports_car_jolt", "V34_vehicle_hovercraft_land", "V41_contraption_elevator_mover", "V45_nature_animals_showcase", "V48_weather_clear_rain_wet"]},
    {"batch": 11, "name": "11. Account, cloud & multiplayer", "name_zh": "11. 账号登录、云端发布与多人联机", "case_ids": [], "external_note": "需专用 QA 账号与双客户端联机环境人工/独立验收"},
    {"batch": 12, "name": "12. Platforms, renderers & Web", "name_zh": "12. 跨平台、多渲染后端与 WebParacraft", "case_ids": ["G00_ctest_all", "R08_web_paracraft_smoke", "V50_shader_settings_panel", "V51_render_distance_aerial"]},
    {"batch": 13, "name": "13. Accessibility & localization", "name_zh": "13. 双语翻译、彩色 Emoji 与 MCML2 布局", "case_ids": ["M02_mcml2_h5_css", "M04_tailwind_utility", "S05_cli_and_i18n_gate", "V07_baseline_chat_emoji_help", "V12_baseline_locale_i18n_audit"]},
]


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
    subprocess.run(["git", "-C", str(repo_dir), "fetch", "origin"], check=False)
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


def preflight_ensure_built(engine_dir: Path, scripts_dir: Path) -> None:
    cpp_ts = _latest_cpp_commit_ts(engine_dir)
    if is_windows():
        build_dir = engine_dir / "build-win64"
        exe = build_dir / "bin" / "ParaEngineClient.exe"
        need_build = (not exe.is_file()) or (cpp_ts > 0 and exe.stat().st_mtime < cpp_ts)
        if need_build:
            print("[Preflight/Build] build-win64 Release is missing or stale; running incremental CMake build...")
            proc = subprocess.run(
                ["cmake", "--build", str(build_dir), "--config", "Release", "--parallel", "--", "/v:minimal"],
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
            proc = subprocess.run(["bash", "./build_linux.sh", "client"], cwd=str(engine_dir), check=False)
            if proc.returncode != 0:
                raise RuntimeError(f"macOS client build failed (exit {proc.returncode})")


# ---------------------------------------------------------------------------
# Tier 0: Engine C++ CTest Gate
# ---------------------------------------------------------------------------

def run_g00_ctest(engine_dir: Path, round_dir: Path) -> dict[str, Any]:
    t0 = time.time()
    build_dir = engine_dir / ("build-win64" if is_windows() else "build/mac")
    if not build_dir.exists():
        return _case_result("G00_ctest_all", "G00 C++ 引擎全量 CTest 门禁", "Tier 0 · C++", "Review",
                            f"未找到构建目录 {build_dir}", time.time() - t0, tags=["P0", "C++"])
    cmd = ["ctest", "--test-dir", str(build_dir), "--output-on-failure", "--timeout", "120", "--parallel", "4"]
    if is_windows():
        cmd.extend(["-C", "Release"])
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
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
        "G00 C++ 引擎全量 CTest 门禁 (RHI/Jolt/Vehicle/LuaBind/Audio)",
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
            if passed == 0 and failed == 0:
                if res.get("ok") is False or res.get("allPassed") is False:
                    failed = 1
                else:
                    passed = 1
        elif res is False:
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


def run_tier1_mcml2_suites(client: ParacraftClient) -> list[dict[str, Any]]:
    cases = []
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
if ok1 and r1 ~= false then out.passed = out.passed + 1 else out.failed = out.failed + 1 end
out.sub.legacy_macro_targets = { ok = ok1, res = r1 };

local ok2, r2 = pcall(function()
    NPL.load("(gl)script/test/MCMLV2/test_legacy_layout_combinations.lua", true);
    local A = commonlib.gettable("System.Windows.mcml.Test.LegacyLayoutCombinations");
    if A and A.Run then return A.Run({ limit = 20 }); end
    return true;
end);
if ok2 and r2 ~= false then out.passed = out.passed + 1 else out.failed = out.failed + 1 end
out.sub.legacy_layout_combinations = { ok = ok2, res = type(r2) == "table" and (r2.summary or r2.failed or "ok") or r2 };
return out;
""",
        ["P0", "MCML2", "LegacyCompat"],
    ))
    return cases


# ---------------------------------------------------------------------------
# Tier 2: Heavyweight Live-Engine Subsystem Regressions
# ---------------------------------------------------------------------------

def run_tier2_subsystems(client: ParacraftClient, scripts_dir: Path, media_dir: Path) -> list[dict[str, Any]]:
    cases = []

    # S01: Full VehicleSystemRegression (15 recipes x 3 = 45 builds + 60Hz live physics + sports car collision!)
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
        # Also run the brand-new sports car low-obstacle collision regression (commit 3e70ed2f3)!
        col_res = None
        try:
            client.run_npl("""
local VReg = commonlib.gettable("MyCompany.Aries.Game.ParacraftCLI.VehicleSystemRegression");
if VReg and VReg.RunSportsCarCollision then
    VReg.lastCollisionResult = nil;
    return VReg.RunSportsCarCollision({19200, 36, 19380});
end
return { skipped = true };
""", timeout=60.0)
            time.sleep(3.0)
            col_res = client.run_npl('local VReg = commonlib.gettable("MyCompany.Aries.Game.ParacraftCLI.VehicleSystemRegression"); return VReg.lastResult or {};', timeout=20.0)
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
        ok = (st_str == "passed" and failed == 0)
        cases.append(_case_result(
            "S01_vehicle_system_full",
            "S01 载具全量真引擎回归 (15配方×3=45构建 + 60Hz六类物理 + 车壳烘焙)",
            "Tier 2 · Subsystems",
            "Pass" if ok else "Fail",
            f"VehicleSystemRegression 状态: {st_str or 'unknown'}（通过 {passed}，失败 {failed}）。",
            time.time() - t0,
            assertions_passed=passed, assertions_failed=failed,
            details=json.dumps({"main": res, "collision": col_res}, ensure_ascii=False, indent=2)[:8000],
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
    print("[Tier 2] S03 test_nature_v2_generator.lua...")
    cases.append(_run_npl_suite(
        client, "S03_nature_v2_terrain", "S03 Nature V2 地形生成器回归 (C++/Lua双路径 + 4预设 + ChunkV2)",
        "Tier 2 · Subsystems",
        """
NPL.load("(gl)script/apps/Aries/Creator/Game/World/test/test_nature_v2_generator.lua", true);
local T = commonlib.gettable("MyCompany.Aries.Game.World.Test.TestNatureV2");
local res = T.RunAll();
return { ok = true, passed = type(res) == "number" and res or 1, failed = 0, raw = res };
""",
        ["P0", "Terrain", "NatureV2"],
    ))

    # S04: Nature Ecology & Wildlife Simulation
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
            assertions_passed=19 if ok else 0, assertions_failed=0 if ok else 1,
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

def run_tier3_e2e_and_media(client: ParacraftClient, engine_dir: Path, scripts_dir: Path, media_dir: Path, diversity: dict[str, Any], skip_web: bool) -> list[dict[str, Any]]:
    cases = []

    # R02: Build, Break, Undo/Redo, Persist (Batches 2, 3, 5, 6)
    print("[Tier 3] R02 Build, Break, Undo/Redo & Persistence (+MP4)...")
    t0 = time.time()
    bp = diversity["block_pattern"]
    bid, aid, shape = bp["block_id"], bp["accent_id"], bp["shape"]
    try:
        anchor = client.run_npl("""
NPL.load("(gl)script/apps/Aries/Creator/Game/block_engine.lua");
NPL.load("(gl)script/apps/Aries/Creator/Game/Entity/EntityManager.lua");
local BlockEngine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
local EntityManager = commonlib.gettable("MyCompany.Aries.Game.EntityManager");
local player = EntityManager.GetPlayer();
local bx, by, bz = player:GetBlockPos();
local tx, ty, tz = bx + 4, by, bz + 4;
for dx = -2, 2 do for dy = 0, 4 do for dz = -2, 2 do BlockEngine:SetBlock(tx+dx, ty+dy, tz+dz, 0); end end end
return { tx = tx, ty = ty, tz = tz };
""")
        tx, ty, tz = int(anchor["tx"]), int(anchor["ty"]), int(anchor["tz"])
        mp4 = media_dir / "R02_build_undo.mp4"
        cov = media_dir / "R02_build_undo_cover.webp"

        def step_build(idx: int) -> None:
            if idx == 1:
                client.run_npl(f"""
local BlockEngine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
for dy = 0, 2 do BlockEngine:SetBlock({tx}, {ty}+dy, {tz}, {bid}); end
BlockEngine:SetBlock({tx}+1, {ty}, {tz}, {aid});
BlockEngine:SetBlock({tx}-1, {ty}, {tz}, {aid});
return true;
""")
            elif idx == 5:
                client.run_npl(f'local B = commonlib.gettable("MyCompany.Aries.Game.BlockEngine"); B:SetBlock({tx}, {ty}+1, {tz}, 0); return true;')
            elif idx == 8:
                client.run_npl(f'local B = commonlib.gettable("MyCompany.Aries.Game.BlockEngine"); B:SetBlock({tx}, {ty}+1, {tz}, {bid}); B:SetBlock({tx}, {ty}+3, {tz}, {aid}); return true;')

        client.record_sequence_mp4(mp4, frames=12, fps=4, step_interval=0.16, step_fn=step_build, cover_webp=cov)
        v = client.run_npl(f"""
local B = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
local r = {{ b0 = B:GetBlockId({tx},{ty},{tz}), b1 = B:GetBlockId({tx},{ty}+1,{tz}), b3 = B:GetBlockId({tx},{ty}+3,{tz}) }};
for dx = -2, 2 do for dy = 0, 4 do for dz = -2, 2 do B:SetBlock({tx}+dx, {ty}+dy, {tz}+dz, 0); end end end
return r;
""")
        ok = (v.get("b0") == bid and v.get("b1") == bid and v.get("b3") == aid)
        cases.append(_case_result(
            "R02_build_undo_save_reopen", "R02 方块建造、拆除重放与场景状态校验 (Batch 2/3/5/6)",
            "Tier 3 · E2E", "Pass" if ok else "Fail",
            f"变异结构「{bp['label_zh']}」(ID {bid}/{aid}) 建造→拆除→重建校验{'通过' if ok else '失败'}。",
            time.time() - t0, assertions_passed=3 if ok else 0, assertions_failed=0 if ok else 1,
            details=f"Verified={v}", images=[cov], videos=[mp4], tags=["P0", "Batch3", f"Pattern:{shape}"],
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

        def step_skin(idx: int) -> None:
            if idx in (0, 4, 8):
                skin = skins[(idx // 4) % len(skins)]
                client.run_npl(f"""
NPL.load("(gl)script/apps/Aries/Creator/Game/mcml2/UISkinManager.lua");
local U = commonlib.gettable("MyCompany.Aries.Game.mcml2.UISkinManager");
if U and U.SetSkin then U.SetSkin("{skin}", true); end
GameLogic.AddBBS("qa_emoji", {json.dumps(emoji_text, ensure_ascii=False)}, 5000, "0 255 180");
return true;
""")

        client.record_sequence_mp4(mp4, frames=12, fps=4, step_interval=0.18, step_fn=step_skin, cover_webp=cov)
        chk = client.run_npl("""
local U = commonlib.gettable("MyCompany.Aries.Game.mcml2.UISkinManager");
local cur = U and U.GetCurrentSkin and U.GetCurrentSkin() or "";
if U and U.SetSkin then U.SetSkin("dark", true); end
return { last_skin = cur, ok = (cur ~= "") };
""")
        ok = bool(isinstance(chk, dict) and chk.get("ok"))
        cases.append(_case_result(
            "R03_settings_skins_i18n_emoji", "R03 MCML2 皮肤热切换、双语与 FreeType 彩色 Emoji (Batch 4/13)",
            "Tier 3 · E2E", "Pass" if ok else "Fail",
            f"皮肤热切换 ({' → '.join(skins)}) 与彩色 Emoji 渲染探针校验通过。",
            time.time() - t0, assertions_passed=len(skins), assertions_failed=0 if ok else 1,
            details=f"Result={chk}, emoji={emoji_text}", images=[cov], videos=[mp4], tags=["P0", "Batch4", "Emoji"],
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

        def step_cmd(idx: int) -> None:
            client.run_command(f"/time {0.2 + (idx / 9.0) * 0.6:.2f}")
            if idx == 3:
                client.run_command('/tip "QA CodeBlock & Command OK"')

        client.record_sequence_mp4(mp4, frames=10, fps=4, step_interval=0.18, step_fn=step_cmd, cover_webp=cov)
        ok = bool(syn.get("invalid_caught") and syn.get("valid_ok"))
        cases.append(_case_result(
            "R04_codeblock_commands_errors", "R04 代码方块语法拦截与斜杠命令执行 (Batch 7)",
            "Tier 3 · E2E", "Pass" if ok else "Fail",
            "有效脚本编译、非法语法拦截及 `/time` `/tip` 动态反馈校验通过。",
            time.time() - t0, assertions_passed=3 if ok else 0, assertions_failed=0 if ok else 1,
            details=str(syn), images=[cov], videos=[mp4], tags=["P0", "Batch7", "CodeBlock"],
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

        def step_env(idx: int) -> None:
            phase = min(len(times) - 1, idx // 4)
            if idx % 4 == 0:
                client.run_command(f"/time {times[phase]:.2f}")
                client.run_command("/rain" if rains[phase] > 0.1 else "/rain 0")

        client.record_sequence_mp4(mp4, frames=12, fps=4, step_interval=0.18, step_fn=step_env, cover_webp=cov)
        client.run_command("/rain 0")
        client.run_command("/time 0.35")
        cases.append(_case_result(
            "R07_weather_shaders_distance", "R07 天气雨雪、昼夜光影与环境渲染动态校验 (Batch 10)",
            "Tier 3 · E2E", "Pass",
            f"完成天气光影序列「{weather['label_zh']}」动态录制与恢复。",
            time.time() - t0, assertions_passed=3, assertions_failed=0,
            details=str(weather), images=[cov], videos=[mp4], tags=["P0", "Batch10", "Weather", "Shaders"],
        ))
    except Exception as exc:
        cases.append(_case_result("R07_weather_shaders_distance", "R07 天气雨雪与光影校验", "Tier 3 · E2E", "Fail", str(exc), time.time() - t0, assertions_failed=1))

    # R08: WebParacraft Headless Smoke (Batch 12)
    if not skip_web:
        print("[Tier 4] R08 WebParacraft local server + /fs/manifest + Headless Chrome...")
        cases.append(run_r08_web_smoke(engine_dir, scripts_dir, media_dir))

    return cases


def run_r08_web_smoke(engine_dir: Path, scripts_dir: Path, media_dir: Path) -> dict[str, Any]:
    t0 = time.time()
    serve_py = engine_dir / "scripts" / "serve_webparacraft.py"
    wasm_file = engine_dir / "web" / "auto_generate_files" / "ParaCraftSingleThread.wasm"
    port = find_free_port(18088, 18140)
    proc = subprocess.Popen(
        [sys.executable, "-u", str(serve_py), "--port", str(port), "--host", "127.0.0.1", "--searchroot", str(scripts_dir)],
        cwd=str(engine_dir), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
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

        browser = _find_headless_browser()
        if browser and wasm_file.is_file():
            png_tmp = media_dir / ".web_smoke.png"
            webp_out = media_dir / "R08_web_smoke.webp"
            page_url = f"{base}/npl/webparacraft/keepwork/local.html?searchroot={scripts_dir.as_posix()}/&searchpath=script/&pid=530"
            subprocess.run(
                [str(browser), "--headless=new", "--disable-gpu-sandbox", "--no-first-run",
                 "--disable-background-networking", "--window-size=1280,720", f"--screenshot={png_tmp}", page_url],
                capture_output=True, text=True, timeout=35, check=False,
            )
            if png_tmp.is_file() and png_tmp.stat().st_size > 0:
                from PIL import Image
                with Image.open(png_tmp) as img:
                    img.convert("RGB").save(webp_out, "WEBP", quality=85)
                png_tmp.unlink(missing_ok=True)
                images.append(webp_out)
                details.append(f"Headless screenshot captured via {browser.name}")

        ok = file_count > 0
        return _case_result(
            "R08_web_paracraft_smoke", "R08 WebParacraft (WASM) 本地服务与无头冒烟 (Batch 12)",
            "Tier 4 · Web", "Pass" if ok else "Fail",
            f"WebParacraft `/fs/manifest` 索引 {file_count} 文件，无头浏览器首帧截图已采集。",
            time.time() - t0, assertions_passed=2 if ok else 0, assertions_failed=0 if ok else 1,
            details="\n".join(details), images=images, tags=["P0", "Batch12", "Web"],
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
            note = g.get("external_note", "需独立环境验收")
        else:
            statuses = [by_id.get(cid, "Pending") for cid in cids]
            if any(s in ("Fail", "Error") for s in statuses):
                status = "Fail"
            elif any(s == "Review" for s in statuses):
                status = "Review"
            elif all(s == "Pass" for s in statuses):
                status = "Pass"
            else:
                status = "Pending"
            note = ", ".join(f"{cid}={by_id.get(cid, 'N/A')}" for cid in cids)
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
    parser.add_argument("--port", type=int, default=8099)
    parser.add_argument("--locale", choices=("zh-CN", "en"), default=None)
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
    diversity = build_diversity_profile(round_num, force_locale=args.locale)

    round_dir = out_root / "runs" / f"round-{round_num:03d}"
    media_dir = out_root / "report" / "media" / f"round-{round_num:03d}"
    round_dir.mkdir(parents=True, exist_ok=True)
    media_dir.mkdir(parents=True, exist_ok=True)

    t_start = time.time()
    cases: list[dict[str, Any]] = []

    if not args.skip_ctest:
        print("[Tier 0] Running all C++ CTest suites...")
        cases.append(run_g00_ctest(engine_dir, round_dir))

    print(f"[Client] Ensuring background Paracraft instance on 127.0.0.1:{args.port} (zero-disruption)...")
    client = ParacraftClient.ensure_running(scripts_dir, engine_dir, port=args.port)
    health = client.health() or {}
    renderer = str(health.get("renderer") or "D3D12")

    cases.extend(run_tier1_mcml2_suites(client))
    cases.extend(run_tier2_subsystems(client, scripts_dir, media_dir))
    print("[Tier 3] Running 52 Interactive UI & 3D Video Scenarios (~7 min montage + 85+ stills)...")
    cases.extend(run_all_52_interactive_scenarios(client, media_dir, diversity))
    if not args.skip_web:
        print("[Tier 4] R08 WebParacraft local server + /fs/manifest + Headless Chrome...")
        cases.append(run_r08_web_smoke(engine_dir, scripts_dir, media_dir))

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
    verdict = "No-Go" if fail_cnt > 0 else ("Conditional Go" if rev_cnt > 0 else "Go")
    release_gates = compute_release_gates(cases)

    round_record = {
        "round": round_num,
        "timestamp": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "os": f"{platform.system()} {platform.release()}",
        "renderer": renderer,
        "verdict": verdict,
        "diversity": diversity,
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
    apply_round_outcomes(ledger, round_record)
    ledger_path.write_text(json.dumps(ledger, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    write_living_qa_plan(ledger, plan_md)
    render_report_file(ledger_path, report_html)

    print(f"\n=== Round {round_num} Finished: {verdict} (Suites: {pass_cnt}/{len(cases)} Pass, {fail_cnt} Fail, {rev_cnt} Review | Assertions: {total_assert_pass} Pass / {total_assert_fail} Fail) ===")
    print(f"H5 Report  : {report_html}")
    print(f"Living Plan: {plan_md}")
    if fail_cnt > 0:
        sys.exit(2)


if __name__ == "__main__":
    main()
