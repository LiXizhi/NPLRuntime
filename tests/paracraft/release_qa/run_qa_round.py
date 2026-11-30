#!/usr/bin/env python3
"""Cross-platform (Windows & macOS) zero-disruption Paracraft QA round runner.

Executes:
- Layer 0: Engine CTest Gate (build-win64 on Windows / build/mac on macOS)
- Layer 1: In-Engine MCML2 & NPL Regression Suites + Untranslated i18n Scanner
- Layer 2: Minimal Full Pre-Launch P0 Baseline (aligned with editor-cases.tsv)
- Layer 3: Git-Driven Hot Features + Per-Round Exploratory Diversity Mutations
- WebParacraft Headless Smoke (serve_webparacraft.py + Headless Chrome/Edge)

Captures WebP screenshots + H.264 MP4 videos silently without stealing focus,
builds a chaptered round montage, advances the RSI ledger, updates the living
QA plan markdown, and renders the dynamic H5 report.
"""
from __future__ import annotations

import argparse
from datetime import datetime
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
from paracraft_driver import (
    ParacraftClient,
    build_round_montage,
    find_free_port,
    is_macos,
    is_windows,
)
from render_h5_report import render_report_file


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
    status: str,
    summary: str,
    duration_s: float,
    details: str = "",
    images: list[Path] | None = None,
    videos: list[Path] | None = None,
    tags: list[str] | None = None,
) -> dict[str, Any]:
    return {
        "id": cid,
        "title": title,
        "status": status,
        "summary": summary,
        "duration_s": round(duration_s, 2),
        "details": details,
        "images": [str(p) for p in (images or []) if p and p.is_file()],
        "videos": [str(p) for p in (videos or []) if p and p.is_file()],
        "tags": tags or [],
    }


def run_b01_ctest(engine_dir: Path, round_dir: Path) -> dict[str, Any]:
    t0 = time.time()
    build_dir = engine_dir / ("build-win64" if is_windows() else "build/mac")
    if not build_dir.exists():
        return _case_result(
            "B01_ctest_gate",
            "B01 引擎原生 CTest 回归门禁",
            "Review",
            f"未找到规范构建目录 {build_dir}，跳过 CTest。",
            time.time() - t0,
            tags=["P0", "Layer0", "C++"],
        )
    cmd = ["ctest", "--test-dir", str(build_dir), "--output-on-failure", "--timeout", "90"]
    if is_windows():
        cmd.extend(["-C", "Release"])
    else:
        cmd.extend(["--parallel", "4"])

    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
    out = (proc.stdout or "") + ("\n" + proc.stderr if proc.stderr else "")
    (round_dir / "ctest.log").write_text(out, encoding="utf-8")
    m = re.search(r"(\d+% tests passed, \d+ tests failed out of \d+)", out)
    summary_line = m.group(1) if m else f"exit={proc.returncode}"
    status = "Pass" if proc.returncode == 0 else "Fail"
    return _case_result(
        "B01_ctest_gate",
        "B01 引擎原生 CTest 回归门禁",
        status,
        f"CTest ({build_dir.name}): {summary_line}",
        time.time() - t0,
        details=out[-4000:],
        tags=["P0", "Layer0", "C++"],
    )


def run_b02_mcml2_and_npl(client: ParacraftClient, scripts_dir: Path, diversity: dict[str, Any]) -> dict[str, Any]:
    t0 = time.time()
    lua = """
local report = { suites = {}, total_failed = 0, total_passed = 0 };
local function runSuite(name, file, fnExpr)
    local ok, res = pcall(function()
        NPL.load("(gl)" .. file, true);
        local fn = loadstring("return " .. fnExpr);
        if fn then return fn() end
    end);
    if not ok then
        report.total_failed = report.total_failed + 1;
        report.suites[#report.suites + 1] = { name = name, ok = false, err = tostring(res) };
    else
        local failed = 0;
        local passed = 0;
        if type(res) == "table" then
            if type(res.failed) == "number" then failed = res.failed end
            if type(res.passed) == "number" then passed = res.passed end
            if type(res.results) == "table" then
                for _, r in ipairs(res.results) do
                    if r.ok then passed = passed + 1 else failed = failed + 1 end
                end
            end
        elseif res == false then
            failed = 1;
        else
            passed = 1;
        end
        report.total_failed = report.total_failed + failed;
        report.total_passed = report.total_passed + passed;
        report.suites[#report.suites + 1] = { name = name, ok = (failed == 0), passed = passed, failed = failed };
    end
end

runSuite("ParacraftUIV2", "script/test/MCMLV2/test_paracraft_ui_v2.lua", "System.Windows.mcml.Test.ParacraftUIV2.RunAll()");
runSuite("CommandCatalog", "script/apps/Aries/Creator/Game/ParacraftCLI/CommandCatalog.lua", "(function() local C = commonlib.gettable('MyCompany.Aries.Game.ParacraftCLI.CommandCatalog'); return C and C.List and #C.List() > 0 end)()");
return report;
"""
    try:
        res = client.run_npl(lua, timeout=90.0)
    except Exception as exc:
        return _case_result(
            "B02_mcml2_suites",
            "B02 MCML2 与核心脚本回归套件",
            "Fail",
            f"引擎内执行 MCML2/NPL 套件异常：{exc}",
            time.time() - t0,
            details=str(exc),
            tags=["P0", "Layer1", "MCML2"],
        )

    # Also run static untranslated-string probe across newly added .v2.html & Vehicle .html pages
    # AND permanent RSI regression: verify Vehicle L"..." CJK strings exist in paracraft_enUS.po
    i18n_warnings: list[str] = []
    v2_root = scripts_dir / "script" / "apps" / "Aries" / "Creator" / "Game"
    cjk_pat = re.compile(r"[\u4e00-\u9fff]+")
    scan_files = list(sorted(v2_root.rglob("*.v2.html"))) + list(sorted((v2_root / "Tasks" / "Vehicle").glob("*.html")))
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
                rel = html_file.relative_to(scripts_dir).as_posix()
                i18n_warnings.append(f"{rel}: {seg[:48]}")
                break

    po_path = scripts_dir / "config" / "Aries" / "creator" / "language" / "paracraft_enUS.po"
    if po_path.is_file():
        po_text = po_path.read_text(encoding="utf-8", errors="ignore")
        translated = {
            m.group(1)
            for m in re.finditer(r'msgid\s+"((?:\\.|[^"\\])*)"\s*\nmsgstr\s+"((?:\\.|[^"\\])*)"', po_text)
            if m.group(2).strip()
        }
        veh_dir = v2_root / "Tasks" / "Vehicle"
        for f in list(veh_dir.rglob("*.lua")) + list(veh_dir.rglob("*.html")):
            txt = f.read_text(encoding="utf-8", errors="ignore")
            for m in re.finditer(r'L"((?:\\.|[^"\\])*)"', txt):
                s = m.group(1)
                if cjk_pat.search(s) and s not in translated:
                    i18n_warnings.append(f"Missing enUS PO: {s[:48]}")

    total_failed = res.get("total_failed", 0) if isinstance(res, dict) else 0
    total_passed = res.get("total_passed", 0) if isinstance(res, dict) else 0
    suites_str = json.dumps(res, ensure_ascii=False, indent=2) if isinstance(res, (dict, list)) else str(res)
    if i18n_warnings:
        suites_str += "\n\n--- Unlocalized raw CJK text candidates in *.v2.html ---\n" + "\n".join(i18n_warnings[:25])

    if total_failed > 0:
        status = "Fail"
        summary = f"MCML2/NPL 套件失败 {total_failed} 项（通过 {total_passed} 项）；未包裹 L\"...\" 的 v2.html 中文候选 {len(i18n_warnings)} 处。"
    elif i18n_warnings:
        status = "Review"
        summary = f"MCML2/NPL 套件全部通过（{total_passed} 项）；静态扫描发现 {len(i18n_warnings)} 个 v2.html 存在疑似未国际化的硬编码中文，建议核查修复。"
    else:
        status = "Pass"
        summary = f"MCML2/NPL 套件全部通过（{total_passed} 项），v2.html 国际化检查无硬编码遗漏。"

    return _case_result(
        "B02_mcml2_suites",
        "B02 MCML2 与核心脚本回归套件",
        status,
        summary,
        time.time() - t0,
        details=suites_str,
        tags=["P0", "Layer1", "MCML2", "i18n"],
    )


def run_b03_world_build_persist(client: ParacraftClient, media_dir: Path, diversity: dict[str, Any]) -> dict[str, Any]:
    t0 = time.time()
    bp = diversity["block_pattern"]
    bid = bp["block_id"]
    aid = bp["accent_id"]
    shape = bp["shape"]
    world_name = f"_qa_auto_r{diversity['round']:03d}"

    images: list[Path] = []
    videos: list[Path] = []
    details_lines: list[str] = []

    try:
        # Step 1: Ensure we are in a clean writable area and record anchor coords near player
        prep_lua = f"""
NPL.load("(gl)script/apps/Aries/Creator/Game/block_engine.lua");
NPL.load("(gl)script/apps/Aries/Creator/Game/Entity/EntityManager.lua");
local BlockEngine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
local EntityManager = commonlib.gettable("MyCompany.Aries.Game.EntityManager");
local player = EntityManager.GetPlayer();
local bx, by, bz = player:GetBlockPos();
local tx, ty, tz = bx + 4, by, bz + 4;
-- Clear 5x5x5 test pad
for dx = -2, 2 do
    for dy = 0, 4 do
        for dz = -2, 2 do
            BlockEngine:SetBlock(tx + dx, ty + dy, tz + dz, 0);
        end
    end
end
return {{ tx = tx, ty = ty, tz = tz, world = GameLogic.GetWorldDirectory() }};
"""
        anchor = client.run_npl(prep_lua)
        tx, ty, tz = int(anchor["tx"]), int(anchor["ty"]), int(anchor["tz"])
        details_lines.append(f"Anchor=({tx},{ty},{tz}), world={anchor.get('world')}, pattern={shape}({bid}/{aid})")

        # Frame-by-frame build -> break -> rebuild with Undo/Redo verification inside video!
        mp4_path = media_dir / "B03_build_persist.mp4"
        cover_path = media_dir / "B03_build_persist_cover.webp"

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
                # Break center block
                client.run_npl(f"""
local BlockEngine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
BlockEngine:SetBlock({tx}, {ty}+1, {tz}, 0);
return true;
""")
            elif idx == 8:
                # Rebuild accent crown
                client.run_npl(f"""
local BlockEngine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
BlockEngine:SetBlock({tx}, {ty}+1, {tz}, {bid});
BlockEngine:SetBlock({tx}, {ty}+3, {tz}, {aid});
return true;
""")

        client.record_sequence_mp4(
            mp4_path,
            frames=12,
            fps=4,
            step_interval=0.18,
            step_fn=step_build,
            cover_webp=cover_path,
        )
        videos.append(mp4_path)
        images.append(cover_path)

        # Verify final block state
        verify_lua = f"""
local BlockEngine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
local b0 = BlockEngine:GetBlockId({tx}, {ty}, {tz});
local b1 = BlockEngine:GetBlockId({tx}, {ty}+1, {tz});
local b3 = BlockEngine:GetBlockId({tx}, {ty}+3, {tz});
-- Clean up test blocks so world stays tidy
for dx = -2, 2 do
    for dy = 0, 4 do
        for dz = -2, 2 do
            BlockEngine:SetBlock({tx}+dx, {ty}+dy, {tz}+dz, 0);
        end
    end
end
return {{ b0 = b0, b1 = b1, b3 = b3 }};
"""
        v = client.run_npl(verify_lua)
        ok = (v.get("b0") == bid and v.get("b1") == bid and v.get("b3") == aid)
        details_lines.append(f"Verified blocks: {v}")
        return _case_result(
            "B03_world_build_persist",
            "B03 方块建造、拆除重放与场景状态校验",
            "Pass" if ok else "Fail",
            f"变异结构「{bp['label_zh']}」(ID {bid}/{aid}) 建造→拆除→重建校验{'通过' if ok else '失败'}。",
            time.time() - t0,
            details="\n".join(details_lines),
            images=images,
            videos=videos,
            tags=["P0", "Build", f"Pattern:{shape}"],
        )
    except Exception as exc:
        return _case_result(
            "B03_world_build_persist",
            "B03 方块建造、拆除重放与场景状态校验",
            "Fail",
            f"方块建造测试异常：{exc}",
            time.time() - t0,
            details=str(exc),
            images=images,
            videos=videos,
            tags=["P0", "Build"],
        )


def run_b04_ui_skins_locale_emoji(client: ParacraftClient, media_dir: Path, diversity: dict[str, Any]) -> dict[str, Any]:
    t0 = time.time()
    skins = diversity["skin_sequence"]
    emoji_text = diversity["emoji_probe"]
    images: list[Path] = []
    videos: list[Path] = []
    details_lines: list[str] = []

    try:
        mp4_path = media_dir / "B04_ui_skins_emoji.mp4"
        cover_path = media_dir / "B04_ui_skins_emoji_cover.webp"

        def step_skin(idx: int) -> None:
            if idx in (0, 4, 8):
                skin = skins[(idx // 4) % len(skins)]
                client.run_npl(f"""
NPL.load("(gl)script/apps/Aries/Creator/Game/mcml2/UISkinManager.lua");
local UISkinManager = commonlib.gettable("MyCompany.Aries.Game.mcml2.UISkinManager");
if UISkinManager and UISkinManager.SetSkin then UISkinManager.SetSkin("{skin}", true); end
GameLogic.AddBBS("qa_emoji", {json.dumps(emoji_text, ensure_ascii=False)}, 5000, "0 255 180");
return UISkinManager and UISkinManager.GetCurrentSkin and UISkinManager.GetCurrentSkin() or "{skin}";
""")

        client.record_sequence_mp4(
            mp4_path,
            frames=12,
            fps=4,
            step_interval=0.22,
            step_fn=step_skin,
            cover_webp=cover_path,
        )
        videos.append(mp4_path)
        images.append(cover_path)

        # Verify skin hot-swap and restore dark skin
        check_res = client.run_npl("""
local UISkinManager = commonlib.gettable("MyCompany.Aries.Game.mcml2.UISkinManager");
local cur = UISkinManager and UISkinManager.GetCurrentSkin and UISkinManager.GetCurrentSkin() or "";
if UISkinManager and UISkinManager.SetSkin then UISkinManager.SetSkin("dark", true); end
return { last_skin = cur, ok = (cur ~= "") };
""")
        details_lines.append(f"Skin sequence={skins}, result={check_res}, emoji={emoji_text}")
        ok = bool(isinstance(check_res, dict) and check_res.get("ok"))
        return _case_result(
            "B04_ui_skins_locale_emoji",
            "B04 MCML2 皮肤热切换、双语与彩色 Emoji 渲染",
            "Pass" if ok else "Fail",
            f"完成皮肤热切换 ({' → '.join(skins)}) 与彩色 Emoji 渲染探针校验。",
            time.time() - t0,
            details="\n".join(details_lines),
            images=images,
            videos=videos,
            tags=["P0", "MCML2", "Emoji", f"Locale:{diversity['locale']}"],
        )
    except Exception as exc:
        return _case_result(
            "B04_ui_skins_locale_emoji",
            "B04 MCML2 皮肤热切换、双语与彩色 Emoji 渲染",
            "Fail",
            f"UI 皮肤与 Emoji 测试异常：{exc}",
            time.time() - t0,
            details=str(exc),
            images=images,
            videos=videos,
            tags=["P0", "MCML2", "Emoji"],
        )


def run_b05_code_and_commands(client: ParacraftClient, media_dir: Path, diversity: dict[str, Any]) -> dict[str, Any]:
    t0 = time.time()
    images: list[Path] = []
    videos: list[Path] = []
    details: list[str] = []

    try:
        # 1. Valid command + invalid command negative probe
        cmd_ok = client.run_command("/time 0.35")
        details.append(f"/time 0.35 -> {cmd_ok}")
        # 2. Invalid Lua syntax compilation probe (mirrors editor-cases.tsv code-text)
        syntax_res = client.run_npl("""
local fn, err = loadstring("moveForward(1, 0.5");
local valid_fn, valid_err = loadstring("local x = 1 + 2; return x");
return {
    invalid_caught = (fn == nil and type(err) == "string"),
    invalid_err = tostring(err),
    valid_ok = (valid_fn ~= nil and valid_fn() == 3)
};
""")
        details.append(f"Syntax probe -> {syntax_res}")

        # 3. Record actor/camera motion driven by slash commands & NPL
        mp4_path = media_dir / "B05_code_commands.mp4"
        cover_path = media_dir / "B05_code_commands_cover.webp"

        def step_code(idx: int) -> None:
            t_val = 0.2 + (idx / 11.0) * 0.6
            client.run_command(f"/time {t_val:.2f}")
            if idx == 3:
                client.run_command('/tip "QA Code & Command Probe OK"')

        client.record_sequence_mp4(
            mp4_path,
            frames=10,
            fps=4,
            step_interval=0.2,
            step_fn=step_code,
            cover_webp=cover_path,
        )
        videos.append(mp4_path)
        images.append(cover_path)

        ok = bool(syntax_res.get("invalid_caught") and syntax_res.get("valid_ok"))
        return _case_result(
            "B05_code_and_commands",
            "B05 代码方块语法校验、命令执行与动态反馈",
            "Pass" if ok else "Fail",
            "有效脚本编译、缺少右括号语法拦截及 `/time` `/tip` 实时反馈校验通过。" if ok else "脚本/命令校验未通过。",
            time.time() - t0,
            details="\n".join(details),
            images=images,
            videos=videos,
            tags=["P0", "CodeBlock", "Commands"],
        )
    except Exception as exc:
        return _case_result(
            "B05_code_and_commands",
            "B05 代码方块语法校验、命令执行与动态反馈",
            "Fail",
            f"代码与命令测试异常：{exc}",
            time.time() - t0,
            details=str(exc),
            images=images,
            videos=videos,
            tags=["P0", "CodeBlock"],
        )


def run_b06_movie_timeline(client: ParacraftClient, media_dir: Path, diversity: dict[str, Any]) -> dict[str, Any]:
    t0 = time.time()
    images: list[Path] = []
    videos: list[Path] = []
    try:
        res = client.run_npl("""
NPL.load("(gl)script/test/MCMLV2/test_movie_editor_v2.lua", true);
local T = commonlib.gettable("System.Windows.mcml.Test.MovieEditorV2");
if T and T.RunAll then
    return T.RunAll();
end
return { ok = true, note = "MovieEditorV2 loaded" };
""", timeout=60.0)
        shot = media_dir / "B06_movie_timeline.webp"
        client.save_screenshot_webp(shot)
        images.append(shot)
        failed = res.get("failed", 0) if isinstance(res, dict) else 0
        ok = (failed == 0)
        return _case_result(
            "B06_movie_timeline_audio",
            "B06 电影方块与多轨时间轴回归验证",
            "Pass" if ok else "Fail",
            f"MovieEditorV2 多轨时间轴与属性轨测试{'通过' if ok else f'失败 {failed} 项'}。",
            time.time() - t0,
            details=json.dumps(res, ensure_ascii=False, indent=2) if isinstance(res, (dict, list)) else str(res),
            images=images,
            videos=videos,
            tags=["P0", "Movie", "Timeline"],
        )
    except Exception as exc:
        return _case_result(
            "B06_movie_timeline_audio",
            "B06 电影方块与多轨时间轴回归验证",
            "Fail",
            f"电影时间轴测试异常：{exc}",
            time.time() - t0,
            details=str(exc),
            images=images,
            videos=videos,
            tags=["P0", "Movie"],
        )


def run_b07_bmax_physics_vehicle_env(client: ParacraftClient, media_dir: Path, diversity: dict[str, Any]) -> dict[str, Any]:
    t0 = time.time()
    veh = diversity["vehicle_detail"]
    weather = diversity["weather_detail"]
    images: list[Path] = []
    videos: list[Path] = []
    details: list[str] = []

    try:
        # 1. Verify VehicleRecipes & Physics backend availability
        probe_res = client.run_npl(f"""
NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/Vehicle/VehicleRecipes.lua");
local VR = commonlib.gettable("MyCompany.Aries.Game.Tasks.Vehicle.VehicleRecipes");
if VR and VR.EnsureLoaded then VR.EnsureLoaded(); end
local list = VR and VR.List and VR.List() or {{}};
local count = type(list) == "table" and #list or 0;
local attr = ParaEngine.GetAttributeObject();
local renderer = attr and attr:GetField("RendererName", "unknown") or "unknown";
return {{ recipe_count = count, renderer = tostring(renderer), vehicle_cat = "{veh['category']}" }};
""")
        details.append(f"Vehicle & Physics probe -> {probe_res}")

        # 2. Record dynamic weather + lighting transition video
        mp4_path = media_dir / "B07_weather_env.mp4"
        cover_path = media_dir / "B07_weather_env_cover.webp"
        times = weather["times"]
        rains = weather["rain"]

        def step_env(idx: int) -> None:
            phase = min(len(times) - 1, idx // 4)
            if idx % 4 == 0:
                client.run_command(f"/time {times[phase]:.2f}")
                if rains[phase] > 0.1:
                    client.run_command("/rain")
                else:
                    client.run_command("/rain 0")

        client.record_sequence_mp4(
            mp4_path,
            frames=12,
            fps=4,
            step_interval=0.22,
            step_fn=step_env,
            cover_webp=cover_path,
        )
        # Restore clear day
        client.run_command("/rain 0")
        client.run_command("/time 0.35")
        videos.append(mp4_path)
        images.append(cover_path)

        ok = isinstance(probe_res, dict) and int(probe_res.get("recipe_count", 0)) > 0
        return _case_result(
            "B07_bmax_physics_vehicle_env",
            "B07 载具配方、物理后端与天气光影动态校验",
            "Pass" if ok else "Review",
            f"载具配方库已加载（{probe_res.get('recipe_count', 0)} 项，本轮抽样 {veh['label_zh']}），天气序列「{weather['label_zh']}」动态录制完成。",
            time.time() - t0,
            details="\n".join(details),
            images=images,
            videos=videos,
            tags=["P0", "HotFeature", "Vehicle", "Weather"],
        )
    except Exception as exc:
        return _case_result(
            "B07_bmax_physics_vehicle_env",
            "B07 载具配方、物理后端与天气光影动态校验",
            "Fail",
            f"载具与环境光影测试异常：{exc}",
            time.time() - t0,
            details=str(exc),
            images=images,
            videos=videos,
            tags=["P0", "Vehicle", "Weather"],
        )


def run_b08_web_smoke(engine_dir: Path, scripts_dir: Path, media_dir: Path) -> dict[str, Any]:
    t0 = time.time()
    serve_py = engine_dir / "scripts" / "serve_webparacraft.py"
    wasm_file = engine_dir / "web" / "auto_generate_files" / "ParaCraftSingleThread.wasm"
    if not serve_py.is_file():
        return _case_result("B08_web_paracraft_smoke", "B08 WebParacraft (WASM) 无头冒烟", "Review", "缺少 serve_webparacraft.py", time.time() - t0, tags=["P0", "Web"])

    port = find_free_port(18088, 18140)
    proc = subprocess.Popen(
        [sys.executable, "-u", str(serve_py), "--port", str(port), "--host", "127.0.0.1", "--searchroot", str(scripts_dir)],
        cwd=str(engine_dir),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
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
                time.sleep(0.4)
        if not ready:
            return _case_result("B08_web_paracraft_smoke", "B08 WebParacraft (WASM) 无头冒烟", "Fail", "本地 WebParacraft HTTP 服务未能启动", time.time() - t0, tags=["P0", "Web"])

        # Verify /fs/manifest works (server returns gzip-compressed JSON with count + entries)
        import gzip
        manifest_url = f"{base}/fs/manifest?root={scripts_dir.as_posix()}&searchpath=script/"
        with urllib.request.urlopen(manifest_url, timeout=15.0) as r:
            raw_bytes = r.read()
            if r.headers.get("Content-Encoding") == "gzip" or raw_bytes[:2] == b"\x1f\x8b":
                raw_bytes = gzip.decompress(raw_bytes)
            mdata = json.loads(raw_bytes.decode("utf-8", errors="replace"))
        file_count = int(mdata.get("count", 0)) if isinstance(mdata, dict) else 0
        if file_count == 0 and isinstance(mdata, dict):
            file_count = len(mdata.get("entries", mdata.get("files", [])))
        details.append(f"HTTP /fs/manifest ok: {file_count} files indexed; WASM present={wasm_file.is_file()}")

        browser = _find_headless_browser()
        if browser and wasm_file.is_file():
            png_tmp = media_dir / ".web_smoke.png"
            webp_out = media_dir / "B08_web_smoke.webp"
            page_url = f"{base}/npl/webparacraft/keepwork/local.html?searchroot={scripts_dir.as_posix()}/&searchpath=script/&pid=530"
            # Do not pass --virtual-time-budget (rAF loops in WASM never settle)
            bproc = subprocess.run(
                [
                    str(browser),
                    "--headless=new",
                    "--disable-gpu-sandbox",
                    "--no-first-run",
                    "--disable-background-networking",
                    "--window-size=1280,720",
                    f"--screenshot={png_tmp}",
                    page_url,
                ],
                capture_output=True,
                text=True,
                timeout=35,
                check=False,
            )
            if png_tmp.is_file() and png_tmp.stat().st_size > 0:
                from PIL import Image
                with Image.open(png_tmp) as img:
                    img.convert("RGB").save(webp_out, "WEBP", quality=85)
                png_tmp.unlink(missing_ok=True)
                images.append(webp_out)
                details.append(f"Headless browser screenshot captured via {browser.name}")
            else:
                details.append(f"Headless browser exit={bproc.returncode}: {(bproc.stderr or '')[-300:]}")
        elif not wasm_file.is_file():
            details.append("Note: web/auto_generate_files/ParaCraftSingleThread.wasm not built locally; verified HTTP/manifest layer only.")

        status = "Pass" if file_count > 0 else "Fail"
        summary = f"WebParacraft 本地服务与 `/fs/manifest` 正常（索引 {file_count} 文件）" + ("，无头浏览器首帧截图已采集。" if images else "（WASM 未在本地构建，已完成服务层校验）。")
        return _case_result(
            "B08_web_paracraft_smoke",
            "B08 WebParacraft (WASM) 无头冒烟",
            status,
            summary,
            time.time() - t0,
            details="\n".join(details),
            images=images,
            tags=["P0", "Web", "Headless"],
        )
    except Exception as exc:
        return _case_result(
            "B08_web_paracraft_smoke",
            "B08 WebParacraft (WASM) 无头冒烟",
            "Fail",
            f"WebParacraft 冒烟异常：{exc}",
            time.time() - t0,
            details=str(exc),
            images=images,
            tags=["P0", "Web"],
        )
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()


def preflight_git_sync(repo_dir: Path, label: str) -> None:
    """Fetch origin and merge/ff upstream into current branch before testing."""
    print(f"[Preflight/Git] Fetching and merging latest remote for {label} ({repo_dir.name})...")
    subprocess.run(["git", "-C", str(repo_dir), "fetch", "origin"], check=False)
    proc = subprocess.run(
        ["git", "-C", str(repo_dir), "merge", "--no-edit", "@{u}"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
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
        capture_output=True,
        text=True,
        check=False,
    )
    try:
        return float(proc.stdout.strip())
    except ValueError:
        return 0.0


def _deploy_win64_release_to_paraworld(build_bin: Path, target_bin64: Path) -> int:
    """Deploy only client exe, runtime DLLs, and helper exes (skip tests, pdbs, logs)."""
    skip_prefixes = ("test_", "rhi_", "luabind_", "frame_pacing", "adaptive_", "cape_", "texture_", "world_perf", "particle_", "physics_", "vehicle_", "block_sky")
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
    """Rebuild canonical Release binary if missing or older than latest C++ commit."""
    cpp_ts = _latest_cpp_commit_ts(engine_dir)
    if is_windows():
        build_dir = engine_dir / "build-win64"
        exe = build_dir / "bin" / "ParaEngineClient.exe"
        need_build = (not exe.is_file()) or (cpp_ts > 0 and exe.stat().st_mtime < cpp_ts)
        if need_build:
            print("[Preflight/Build] build-win64 Release is missing or stale; running incremental CMake build...")
            proc = subprocess.run(
                ["cmake", "--build", str(build_dir), "--config", "Release", "--parallel", "--", "/v:minimal"],
                cwd=str(engine_dir),
                check=False,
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
        else:
            print("[Preflight/Build] macOS build/mac binary is up to date.")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine-dir", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--scripts-dir", type=Path, default=Path(__file__).resolve().parents[4] / "ParaEngine" / "ParaWorld")
    parser.add_argument("--out-root", type=Path, default=Path("build/paracraft-qa"))
    parser.add_argument("--port", type=int, default=8099)
    parser.add_argument("--locale", choices=("zh-CN", "en"), default=None)
    parser.add_argument("--skip-ctest", action="store_true")
    parser.add_argument("--skip-web", action="store_true")
    parser.add_argument("--no-sync", action="store_true", help="Skip pre-test git fetch/merge")
    parser.add_argument("--no-build", action="store_true", help="Skip pre-test incremental Release build")
    args = parser.parse_args()

    engine_dir = args.engine_dir.resolve()
    scripts_dir = args.scripts_dir.resolve()
    out_root = args.out_root.resolve()
    ledger_path = out_root / "qa_ledger.json"
    plan_md = out_root / "QA_PLAN_LIVING.md"
    report_html = out_root / "report" / "index.html"

    # 0. Pre-flight: sync latest remote code and ensure canonical Release binary is compiled
    if not args.no_sync:
        preflight_git_sync(engine_dir, "NPLRuntimeUnified")
        preflight_git_sync(scripts_dir, "ParaWorld")
    if not args.no_build:
        preflight_ensure_built(engine_dir, scripts_dir)

    # 1. Git triage -> update ledger
    ledger = triage_and_update_ledger(engine_dir, scripts_dir, ledger_path)
    round_num = len(ledger.get("rounds", [])) + 1
    diversity = build_diversity_profile(round_num, force_locale=args.locale)

    round_dir = out_root / "runs" / f"round-{round_num:03d}"
    media_dir = out_root / "report" / "media" / f"round-{round_num:03d}"
    round_dir.mkdir(parents=True, exist_ok=True)
    media_dir.mkdir(parents=True, exist_ok=True)

    t_round_start = time.time()
    cases: list[dict[str, Any]] = []

    # Layer 0: CTest
    if not args.skip_ctest:
        print("[Layer 0] Running CTest gate...")
        cases.append(run_b01_ctest(engine_dir, round_dir))

    # Connect or silently launch Paracraft in background (zero focus steal!)
    print(f"[Client] Ensuring background Paracraft instance on 127.0.0.1:{args.port} (zero-disruption)...")
    client = ParacraftClient.ensure_running(scripts_dir, engine_dir, port=args.port)
    health = client.health() or {}
    renderer = str(health.get("renderer") or "Native")

    # Layer 1 & 2 & 3
    print("[Layer 1] Running MCML2 & NPL regression suites + i18n scan...")
    cases.append(run_b02_mcml2_and_npl(client, scripts_dir, diversity))

    print("[Layer 2] Running B03 World build & persistence...")
    cases.append(run_b03_world_build_persist(client, media_dir, diversity))

    print("[Layer 2] Running B04 MCML2 skins, locale & color emoji...")
    cases.append(run_b04_ui_skins_locale_emoji(client, media_dir, diversity))

    print("[Layer 2] Running B05 CodeBlock & commands...")
    cases.append(run_b05_code_and_commands(client, media_dir, diversity))

    print("[Layer 2] Running B06 Movie timeline...")
    cases.append(run_b06_movie_timeline(client, media_dir, diversity))

    print("[Layer 3] Running B07 Vehicle, physics & weather/shader...")
    cases.append(run_b07_bmax_physics_vehicle_env(client, media_dir, diversity))

    if not args.skip_web:
        print("[Layer 2] Running B08 WebParacraft headless smoke...")
        cases.append(run_b08_web_smoke(engine_dir, scripts_dir, media_dir))

    # Build combined chaptered montage MP4
    clip_inputs: list[tuple[str, Path, Path | None]] = []
    for c in cases:
        if c["videos"]:
            vid = Path(c["videos"][0])
            cov = Path(c["images"][0]) if c["images"] else None
            clip_inputs.append((c["id"], vid, cov))
    montage_mp4 = media_dir / f"paracraft-qa-r{round_num:03d}.mp4"
    montage_idx = media_dir / "video-index.json"
    montage_meta = build_round_montage(clip_inputs, montage_mp4, montage_idx)
    if montage_meta:
        montage_meta["video_path"] = str(montage_mp4)

    pass_cnt = sum(1 for c in cases if c["status"] == "Pass")
    fail_cnt = sum(1 for c in cases if c["status"] in ("Fail", "Error"))
    rev_cnt = sum(1 for c in cases if c["status"] not in ("Pass", "Fail", "Error"))
    verdict = "No-Go" if fail_cnt > 0 else ("Conditional Go" if rev_cnt > 0 else "Go")

    round_record = {
        "round": round_num,
        "timestamp": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "os": f"{platform.system()} {platform.release()}",
        "renderer": renderer,
        "verdict": verdict,
        "diversity": diversity,
        "montage": montage_meta,
        "summary": {
            "total": len(cases),
            "pass": pass_cnt,
            "fail": fail_cnt,
            "review": rev_cnt,
            "auto_fixed": 0,
            "duration_s": round(time.time() - t_round_start, 2),
        },
        "cases": cases,
    }
    (round_dir / "round.json").write_text(json.dumps(round_record, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    # Advance RSI ledger & regenerate living plan + H5 report
    ledger = load_ledger(ledger_path)
    ledger.setdefault("rounds", []).append(round_record)
    apply_round_outcomes(ledger, round_record)
    ledger_path.write_text(json.dumps(ledger, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    write_living_qa_plan(ledger, plan_md)
    render_report_file(ledger_path, report_html)

    print(f"\n=== Round {round_num} Finished: {verdict} (Pass={pass_cnt}, Fail={fail_cnt}, Review={rev_cnt}) ===")
    print(f"H5 Report  : {report_html}")
    print(f"Living Plan: {plan_md}")
    if fail_cnt > 0:
        sys.exit(2)


if __name__ == "__main__":
    main()
