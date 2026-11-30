#!/usr/bin/env python3
"""Git-driven dynamic feature triage and RSI lifecycle ledger for Paracraft QA.

Cross-platform (Windows & macOS). Scans both NPLRuntimeUnified (engine) and
ParaWorld (scripts) Git histories to discover recently developed features,
updates qa_ledger.json with RSI lifecycle transitions:

    NEW_HOT -> STABILIZING (2 consecutive passes, no new commits)
            -> ROUTINE_BASELINE (4 consecutive passes, core=True)
            -> COOLING (4 consecutive passes, core=False; spot-checked every 5 rounds)
    Any Fail -> REGRESSED (streak reset to 0, escalated back to NEW_HOT)
    Any new Git commit touching mapped paths -> re-awakens to NEW_HOT
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass, field
from datetime import datetime, timezone
import json
from pathlib import Path
import subprocess
from typing import Any


@dataclass(frozen=True)
class FeatureRule:
    id: str
    title_zh: str
    title_en: str
    repo: str  # "engine" | "scripts" | "both"
    core: bool
    case_ids: tuple[str, ...]
    path_prefixes: tuple[str, ...]
    keywords: tuple[str, ...] = field(default_factory=tuple)


FEATURE_RULES: tuple[FeatureRule, ...] = (
    FeatureRule(
        id="mcml2-ui-rollout",
        title_zh="MCML2 全量 UI 迁移、皮肤热切换与旧宏兼容",
        title_en="MCML2 UI rollout, skin hot-swap, and legacy macro replay",
        repo="scripts",
        core=True,
        case_ids=("M01_paracraft_ui_v2", "M02_mcml2_h5_css", "M04_tailwind_utility", "M05_legacy_compat_macros", "R03_settings_skins_i18n_emoji"),
        path_prefixes=(
            "script/apps/Aries/Creator/Game/mcml2/",
            "script/ide/System/Windows/mcml/",
            "script/test/MCMLV2/",
            "script/apps/Aries/Creator/Game/Areas/",
            "Mod/WorldShare/",
        ),
        keywords=("mcml2", "skin", "v2.html", "macro"),
    ),
    FeatureRule(
        id="jolt-physics-default",
        title_zh="Jolt 默认物理引擎与 PhysicsMinY 坠落卸载",
        title_en="Jolt default physics backend and PhysicsMinY unloading",
        repo="engine",
        core=True,
        case_ids=("G00_ctest_all", "S01_vehicle_system_full", "S02_contraption_recipes_full"),
        path_prefixes=(
            "NPLRuntime/ParaEngine/3dengine/PhysicsWorld",
            "NPLRuntime/Plugins/PhysicsBT/",
            "NPLRuntime/Plugins/PhysicsJolt/",
            "NPLRuntime/tests/Physics",
        ),
        keywords=("jolt", "physicsminy", "physics"),
    ),
    FeatureRule(
        id="vehicle-physics-hud",
        title_zh="载具物理、机关工具与载具 HUD 控制",
        title_en="Vehicle physics, contraption tools, and vehicle HUD",
        repo="both",
        core=True,
        case_ids=("G00_ctest_all", "S01_vehicle_system_full", "S02_contraption_recipes_full"),
        path_prefixes=(
            "script/apps/Aries/Creator/Game/Tasks/Vehicle/",
            "script/apps/Aries/Creator/Game/Physics/Vehicle",
            "script/apps/Aries/Creator/Game/Tasks/PhysicsContraption/",
            "NPLRuntime/tests/VehiclePhysicsTest",
        ),
        keywords=("vehicle", "contraption", "parkour"),
    ),
    FeatureRule(
        id="bmax-surface-lighting",
        title_zh="BMax 表面渲染模式与方块光照优化",
        title_en="BMax surface render modes and block lighting",
        repo="engine",
        core=True,
        case_ids=("G00_ctest_all", "R06_bmax_assets_world_mgmt", "S01_vehicle_system_full"),
        path_prefixes=(
            "NPLRuntime/ParaEngine/BMaxModel/",
            "NPLRuntime/ParaEngine/BlockEngine/BlockLightGrid",
            "NPLRuntime/ParaEngine/VoxelMesh/",
            "NPLRuntime/ParaEngine/shaders/fx/BMaxModel",
        ),
        keywords=("bmax", "block lighting", "marchingcubes"),
    ),
    FeatureRule(
        id="weather-wet-ssr-shaders",
        title_zh="天气雨雪、湿润表面、SSR 反射与实时 Shader 调色",
        title_en="Weather impacts, wet surfaces, SSR, and live shader grading",
        repo="both",
        core=True,
        case_ids=("G00_ctest_all", "R07_weather_shaders_distance"),
        path_prefixes=(
            "NPLRuntime/ParaEngine/shaders/",
            "NPLRuntime/RenderSystem/",
            "script/apps/Aries/Creator/Game/Shaders/",
        ),
        keywords=("weather", "wet", "puddle", "ripple", "ssr", "shader", "grading"),
    ),
    FeatureRule(
        id="distant-terrain-2048",
        title_zh="远景方块地形与 2048 格全细节视距流式加载",
        title_en="Distant block terrain and 2048-block full-detail streaming",
        repo="both",
        core=False,
        case_ids=("S03_nature_v2_terrain", "R07_weather_shaders_distance"),
        path_prefixes=(
            "NPLRuntime/ParaEngine/BlockEngine/",
            "script/apps/Aries/Creator/Game/World/",
        ),
        keywords=("distant", "2048", "render distance", "chunk"),
    ),
    FeatureRule(
        id="freetype-color-emoji-gui",
        title_zh="FreeType 2.14.1 彩色 Emoji 渲染与高分屏 GUI 缓存缩放",
        title_en="FreeType 2.14.1 color emoji and scaled GUI surface caching",
        repo="both",
        core=True,
        case_ids=("M02_mcml2_h5_css", "R03_settings_skins_i18n_emoji"),
        path_prefixes=(
            "NPLRuntime/ParaEngine/2dengine/",
            "NPLRuntime/ParaEngine/OpenGLWrapper/GLFont",
            "script/apps/Aries/Creator/Game/Areas/ChatSystem/",
        ),
        keywords=("emoji", "freetype", "caret", "font", "gui"),
    ),
    FeatureRule(
        id="ambient-nature-creatures",
        title_zh="Nature V2 自然生态、可放置生物与主题手部模型",
        title_en="Ambient nature simulation, placeable creatures, and themed hands",
        repo="scripts",
        core=False,
        case_ids=("S03_nature_v2_terrain", "S04_nature_ecology_sim"),
        path_prefixes=(
            "script/apps/Aries/Creator/Game/Tasks/Nature/",
            "script/apps/Aries/Creator/Game/Entity/BlockInEntityHand",
        ),
        keywords=("nature", "creature", "ambient", "hand mesh"),
    ),
    FeatureRule(
        id="cli-command-catalog",
        title_zh="ParacraftCLI 实时命令目录与资源索引",
        title_en="ParacraftCLI live command catalog and source inventory",
        repo="scripts",
        core=True,
        case_ids=("S05_cli_and_i18n_gate", "R04_codeblock_commands_errors"),
        path_prefixes=(
            "script/apps/Aries/Creator/Game/ParacraftCLI/",
        ),
        keywords=("command catalog", "paracraftcli", "paracraft-cli"),
    ),
    FeatureRule(
        id="web-boot-cache-fallback",
        title_zh="WebParacraft 启动缓存重验证与 WebGL 回退",
        title_en="WebParacraft boot cache revalidation and WebGL fallback",
        repo="engine",
        core=True,
        case_ids=("R08_web_paracraft_smoke",),
        path_prefixes=(
            "web/",
            "scripts/serve_webparacraft.py",
            "NPLRuntime/Platform/SDL/emscripten/",
            "tests/web/",
        ),
        keywords=("webparacraft", "webgl", "webgpu", "emscripten", "boot cache", "wasm"),
    ),
    FeatureRule(
        id="movie-code-editor-core",
        title_zh="电影多轨时间轴与代码方块编辑器",
        title_en="Movie multitrack timeline and CodeBlock editor",
        repo="scripts",
        core=True,
        case_ids=("M03_movie_editor_v2", "R04_codeblock_commands_errors"),
        path_prefixes=(
            "script/apps/Aries/Creator/Game/Movie/",
            "script/apps/Aries/Creator/Game/Code/",
        ),
        keywords=("movie", "timeline", "codeblock", "code block"),
    ),
)


def _run_git(repo_dir: Path, *args: str) -> str:
    proc = subprocess.run(
        ["git", "-C", str(repo_dir), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if proc.returncode != 0:
        return ""
    return proc.stdout.strip()


def get_repo_head(repo_dir: Path) -> dict[str, str]:
    sha = _run_git(repo_dir, "rev-parse", "HEAD")
    branch = _run_git(repo_dir, "rev-parse", "--abbrev-ref", "HEAD")
    subject = _run_git(repo_dir, "log", "-1", "--pretty=format:%s")
    date = _run_git(repo_dir, "log", "-1", "--date=iso-strict", "--pretty=format:%ad")
    return {"sha": sha, "short_sha": sha[:10], "branch": branch, "subject": subject, "date": date}


def scan_commits(repo_dir: Path, since_sha: str | None = None, days: int = 10, limit: int = 60) -> list[dict[str, Any]]:
    fmt = "%H%x1f%ad%x1f%an%x1f%s"
    if since_sha:
        rev_range = f"{since_sha}..HEAD"
        out = _run_git(repo_dir, "log", rev_range, f"-n{limit}", "--date=short", "--name-only", f"--pretty=format:__COMMIT__%n{fmt}")
    else:
        out = _run_git(repo_dir, "log", f"--since={days}.days", f"-n{limit}", "--date=short", "--name-only", f"--pretty=format:__COMMIT__%n{fmt}")
    if not out:
        return []
    commits: list[dict[str, Any]] = []
    for block in out.split("__COMMIT__\n"):
        block = block.strip()
        if not block:
            continue
        lines = [line.strip() for line in block.splitlines() if line.strip()]
        if not lines:
            continue
        parts = lines[0].split("\x1f")
        if len(parts) < 4:
            continue
        sha, date, author, subject = parts[:4]
        files = [f.replace("\\", "/") for f in lines[1:]]
        commits.append({
            "sha": sha,
            "short_sha": sha[:9],
            "date": date,
            "author": author,
            "subject": subject,
            "files": files,
        })
    return commits


def _commit_matches_rule(commit: dict[str, Any], repo_kind: str, rule: FeatureRule) -> bool:
    if rule.repo != "both" and rule.repo != repo_kind:
        return False
    subj_lower = commit["subject"].lower()
    for prefix in rule.path_prefixes:
        p_low = prefix.lower()
        if any(f.lower().startswith(p_low) for f in commit["files"]):
            return True
    if rule.keywords and any(kw in subj_lower for kw in rule.keywords):
        return True
    return False


def load_ledger(ledger_path: Path) -> dict[str, Any]:
    if ledger_path.exists():
        return json.loads(ledger_path.read_text(encoding="utf-8"))
    return {
        "schema_version": 2,
        "created_at": datetime.now(timezone.utc).isoformat(),
        "rounds": [],
        "features": {},
        "auto_fixes": [],
        "permanent_regressions": [],
        "last_triaged_commits": {},
    }


def triage_and_update_ledger(
    engine_dir: Path,
    scripts_dir: Path,
    ledger_path: Path,
    lookback_days: int = 10,
) -> dict[str, Any]:
    ledger = load_ledger(ledger_path)
    engine_head = get_repo_head(engine_dir)
    scripts_head = get_repo_head(scripts_dir)

    prev_engine = ledger.get("last_triaged_commits", {}).get("engine")
    prev_scripts = ledger.get("last_triaged_commits", {}).get("scripts")

    engine_commits = scan_commits(engine_dir, since_sha=prev_engine, days=lookback_days)
    scripts_commits = scan_commits(scripts_dir, since_sha=prev_scripts, days=lookback_days)

    features: dict[str, dict[str, Any]] = ledger.setdefault("features", {})
    next_round_num = len(ledger.get("rounds", [])) + 1

    for rule in FEATURE_RULES:
        matched: list[dict[str, Any]] = []
        for c in engine_commits:
            if _commit_matches_rule(c, "engine", rule):
                matched.append({"repo": "engine", "sha": c["short_sha"], "date": c["date"], "subject": c["subject"]})
        for c in scripts_commits:
            if _commit_matches_rule(c, "scripts", rule):
                matched.append({"repo": "scripts", "sha": c["short_sha"], "date": c["date"], "subject": c["subject"]})

        existing = features.get(rule.id)
        if existing is None:
            state = "NEW_HOT" if matched else ("ROUTINE_BASELINE" if rule.core else "COOLING")
            features[rule.id] = {
                "id": rule.id,
                "title_zh": rule.title_zh,
                "title_en": rule.title_en,
                "repo": rule.repo,
                "core": rule.core,
                "case_ids": list(rule.case_ids),
                "state": state,
                "pass_streak": 0,
                "fail_count": 0,
                "last_tested_round": 0,
                "recent_commits": matched[:8],
                "reason_zh": f"近期 Git 命中 {len(matched)} 个提交，列为高优重点测试" if matched else "核心基线默认纳管",
                "reason_en": f"Matched {len(matched)} recent Git commits; prioritized as hot feature" if matched else "Tracked in baseline pool",
            }
        else:
            existing["title_zh"] = rule.title_zh
            existing["title_en"] = rule.title_en
            existing["core"] = rule.core
            existing["case_ids"] = list(rule.case_ids)
            if matched:
                # Re-awaken any cooled/stabilized feature touched by new commits
                seen_shas = {c["sha"] for c in existing.get("recent_commits", [])}
                new_only = [c for c in matched if c["sha"] not in seen_shas]
                if new_only:
                    existing["recent_commits"] = (new_only + existing.get("recent_commits", []))[:10]
                    if existing["state"] != "REGRESSED":
                        existing["state"] = "NEW_HOT"
                    existing["pass_streak"] = 0
                    existing["reason_zh"] = f"新提交 ({new_only[0]['sha']}) 触及本模块，自动重唤醒为重点测试"
                    existing["reason_en"] = f"Re-awakened by new commit ({new_only[0]['sha']})"

        # Decide whether this feature should run in next_round_num
        f = features[rule.id]
        st = f["state"]
        if st in ("NEW_HOT", "REGRESSED"):
            f["planned_depth"] = "DEEP_VIDEO"
            f["planned_run"] = True
        elif st == "STABILIZING":
            f["planned_depth"] = "STANDARD_STILLS"
            f["planned_run"] = True
        elif st == "ROUTINE_BASELINE":
            f["planned_depth"] = "BASELINE_SMOKE"
            f["planned_run"] = True
        else:  # COOLING
            spot_due = (next_round_num - int(f.get("last_tested_round", 0))) >= 5
            f["planned_depth"] = "SPOT_CHECK" if spot_due else "SKIP_COOLED"
            f["planned_run"] = spot_due

    ledger["current_heads"] = {"engine": engine_head, "scripts": scripts_head}
    ledger["last_triaged_commits"] = {"engine": engine_head["sha"], "scripts": scripts_head["sha"]}
    ledger["updated_at"] = datetime.now(timezone.utc).isoformat()

    ledger_path.parent.mkdir(parents=True, exist_ok=True)
    ledger_path.write_text(json.dumps(ledger, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return ledger


def apply_round_outcomes(ledger: dict[str, Any], round_record: dict[str, Any]) -> None:
    """Advance RSI lifecycle state machine based on round case results."""
    round_num = round_record["round"]
    case_status = {c["id"]: c["status"] for c in round_record.get("cases", [])}

    for fid, feat in ledger.get("features", {}).items():
        linked = [case_status[cid] for cid in feat.get("case_ids", []) if cid in case_status]
        if not linked:
            continue
        feat["last_tested_round"] = round_num
        if any(s in ("Fail", "Error") for s in linked):
            feat["pass_streak"] = 0
            feat["fail_count"] = int(feat.get("fail_count", 0)) + 1
            feat["state"] = "REGRESSED"
            feat["reason_zh"] = f"第 {round_num} 轮检测到失败，升级为 REGRESSED 重点回归"
            feat["reason_en"] = f"Failed in Round {round_num}; escalated to REGRESSED"
        elif all(s == "Pass" for s in linked):
            streak = int(feat.get("pass_streak", 0)) + 1
            feat["pass_streak"] = streak
            if streak >= 4:
                if feat.get("core"):
                    feat["state"] = "ROUTINE_BASELINE"
                    feat["reason_zh"] = f"连续 {streak} 轮零缺陷，自动沉降为常规最小全量基线"
                    feat["reason_en"] = f"Passed {streak} consecutive rounds; graduated to ROUTINE_BASELINE"
                else:
                    feat["state"] = "COOLING"
                    feat["reason_zh"] = f"连续 {streak} 轮零缺陷，自动降频为低频抽检（新提交自动唤醒）"
                    feat["reason_en"] = f"Passed {streak} consecutive rounds; cooled to periodic spot-check"
            elif streak >= 2:
                feat["state"] = "STABILIZING"
                feat["reason_zh"] = f"连续 {streak} 轮通过，进入收敛观察期（减负为关键截图）"
                feat["reason_en"] = f"Passed {streak} consecutive rounds; stabilizing with lighter checks"
            else:
                if feat["state"] == "REGRESSED":
                    feat["state"] = "NEW_HOT"
                    feat["reason_zh"] = f"第 {round_num} 轮修复后通过，保持高优观察 1 轮"
                    feat["reason_en"] = f"Passed after fix in Round {round_num}; keeping hot watch"


def write_living_qa_plan(ledger: dict[str, Any], output_md: Path) -> None:
    """Generate the RSI self-iterating QA plan markdown for next round."""
    rounds = ledger.get("rounds", [])
    last_round = rounds[-1] if rounds else None
    next_round = len(rounds) + 1
    heads = ledger.get("current_heads", {})
    eng = heads.get("engine", {}).get("short_sha", "?")
    scr = heads.get("scripts", {}).get("short_sha", "?")

    lines = [
        f"# Paracraft RSI 自我迭代测试计划（面向第 {next_round} 轮）",
        "",
        f"> 自动生成时间：`{datetime.now().strftime('%Y-%m-%d %H:%M:%S')}` · Engine `{eng}` · ParaWorld `{scr}` · 已完成轮次：`{len(rounds)}`",
        "",
        "## 本轮测试重点与收敛状态（Git 历史 + RSI 状态机）",
        "",
        "| 特性 ID | 模块 | 当前状态 | 连续通过 | 下轮测试深度 | 关联近期提交 | 说明 |",
        "| --- | --- | --- | ---: | --- | --- | --- |",
    ]
    order = {"REGRESSED": 0, "NEW_HOT": 1, "STABILIZING": 2, "ROUTINE_BASELINE": 3, "COOLING": 4}
    feats = sorted(ledger.get("features", {}).values(), key=lambda x: (order.get(x["state"], 9), x["id"]))
    for f in feats:
        commits = ", ".join(f"`{c['sha']}`" for c in f.get("recent_commits", [])[:3]) or "—"
        lines.append(
            f"| `{f['id']}` | {f['title_zh']} | **{f['state']}** | {f.get('pass_streak', 0)} | `{f.get('planned_depth', '')}` | {commits} | {f.get('reason_zh', '')} |"
        )

    lines.extend([
        "",
        "## 永久回归断言池（由历史真实缺陷沉淀）",
        "",
    ])
    perms = ledger.get("permanent_regressions", [])
    if perms:
        for p in perms:
            lines.append(f"- **{p.get('id')}**（Round {p.get('added_round')}）：{p.get('description')}（修复提交：`{p.get('fix_commit', 'local')}`）")
    else:
        lines.append("- 暂无新增永久缺陷回归项（发现并修复真实 Bug 后自动沉淀于此）。")

    if last_round:
        lines.extend([
            "",
            f"## 上轮（Round {last_round['round']}）复盘与下轮优化建议",
            "",
            f"- 结论：**{last_round.get('verdict')}**（Pass `{last_round['summary']['pass']}` / Fail `{last_round['summary']['fail']}` / Warning `{last_round['summary']['review']}`）",
            f"- 上轮语言：`{last_round.get('diversity', {}).get('locale')}` → 下轮自动切换为交替语言以覆盖双语未翻译文案。",
            f"- 上轮载具/天气/皮肤：`{last_round.get('diversity', {}).get('vehicle_recipe')}` / `{last_round.get('diversity', {}).get('weather_cycle')}` / `{last_round.get('diversity', {}).get('primary_skin')}` → 下轮自动轮换其他组合。",
        ])

    output_md.parent.mkdir(parents=True, exist_ok=True)
    output_md.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine-dir", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--scripts-dir", type=Path, default=Path(__file__).resolve().parents[4] / "ParaEngine" / "ParaWorld")
    parser.add_argument("--ledger", type=Path, default=Path("build/paracraft-qa/qa_ledger.json"))
    parser.add_argument("--plan-md", type=Path, default=Path("build/paracraft-qa/QA_PLAN_LIVING.md"))
    parser.add_argument("--days", type=int, default=10)
    args = parser.parse_args()
    ledger = triage_and_update_ledger(args.engine_dir.resolve(), args.scripts_dir.resolve(), args.ledger.resolve(), args.days)
    write_living_qa_plan(ledger, args.plan_md.resolve())
    hot = [f["id"] for f in ledger["features"].values() if f["state"] in ("NEW_HOT", "REGRESSED")]
    print(f"Triaged {len(ledger['features'])} features ({len(hot)} hot/regressed): {', '.join(hot)}")


if __name__ == "__main__":
    main()
