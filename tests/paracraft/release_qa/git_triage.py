#!/usr/bin/env python3
"""Git-driven dynamic feature triage and RSI lifecycle ledger for Paracraft QA.

Cross-platform (Windows & macOS). Connects all 48+ features from `feature_catalog.json`
with `qa_ledger.json`, tracks `last_qa_sha` watermarks, and manages RSI lifecycle transitions:

    NEW_HOT -> STABILIZING (2 consecutive passes, no new commits)
            -> ROUTINE_BASELINE (4 consecutive passes, core=True)
            -> COOLING (4 consecutive passes, core=False; Revisited via 50% weighted-random pool)
    Any Fail -> REGRESSED (streak reset to 0, escalated back to NEW_HOT & 3x revisit weight)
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

from feature_catalog import is_excluded_product_path, load_feature_catalog


@dataclass(frozen=True)
class FeatureRule:
    id: str
    domain: str
    title_zh: str
    title_en: str
    repo: str  # "engine" | "scripts" | "both"
    core: bool
    playbook_id: str
    case_ids: tuple[str, ...]
    path_prefixes: tuple[str, ...]
    keywords: tuple[str, ...] = field(default_factory=tuple)


def load_feature_rules() -> tuple[FeatureRule, ...]:
    catalog = load_feature_catalog()
    rules: list[FeatureRule] = []
    for item in catalog.get("features", []):
        rules.append(
            FeatureRule(
                id=item["id"],
                domain=item.get("domain", "General"),
                title_zh=item["title_zh"],
                title_en=item["title_en"],
                repo=item.get("repo", "both"),
                core=bool(item.get("core", False)),
                playbook_id=item.get("playbook_id", ""),
                case_ids=tuple(item.get("case_ids", ())),
                path_prefixes=tuple(item.get("path_prefixes", ())),
                keywords=tuple(item.get("keywords", ())),
            )
        )
    return tuple(rules)


FEATURE_RULES: tuple[FeatureRule, ...] = load_feature_rules()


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


def _sha_exists(repo_dir: Path, sha: str | None) -> bool:
    return bool(sha) and _run_git(repo_dir, "cat-file", "-t", str(sha)) == "commit"


def scan_commits(repo_dir: Path, since_sha: str | None = None, days: int = 10, limit: int = 60) -> list[dict[str, Any]]:
    fmt = "%H%x1f%ad%x1f%an%x1f%s"
    if since_sha and _sha_exists(repo_dir, since_sha):
        if since_sha == _run_git(repo_dir, "rev-parse", "HEAD"):
            return []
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
        files = [f.replace("\\", "/").lstrip("/") for f in lines[1:] if not is_excluded_product_path(f)]
        if not files:
            continue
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
        p_low = prefix.replace("\\", "/").lstrip("/").lower().strip()
        if p_low and any(f.lower().startswith(p_low) for f in commit["files"]):
            return True
    if rule.keywords and any(kw.lower() in subj_lower for kw in rule.keywords):
        return True
    return False


def load_ledger(ledger_path: Path) -> dict[str, Any]:
    if ledger_path.exists():
        return json.loads(ledger_path.read_text(encoding="utf-8"))
    return {
        "schema_version": 3,
        "created_at": datetime.now(timezone.utc).isoformat(),
        "rounds": [],
        "features": {},
        "auto_fixes": [],
        "escalated_issues": [],
        "permanent_regressions": [],
        "last_triaged_commits": {},
        "last_qa_sha": {},
    }


def triage_and_update_ledger(
    engine_dir: Path,
    scripts_dir: Path,
    ledger_path: Path,
    lookback_days: int = 10,
) -> dict[str, Any]:
    ledger = load_ledger(ledger_path)
    ledger.setdefault("schema_version", 3)
    ledger.setdefault("escalated_issues", [])
    engine_head = get_repo_head(engine_dir)
    scripts_head = get_repo_head(scripts_dir)

    prev_engine = ledger.get("last_triaged_commits", {}).get("engine")
    prev_scripts = ledger.get("last_triaged_commits", {}).get("scripts")

    # Preserve last_qa_sha watermark until round completion advances it
    if not ledger.get("last_qa_sha"):
        ledger["last_qa_sha"] = {
            "engine": prev_engine,
            "scripts": prev_scripts,
        }

    engine_commits = scan_commits(engine_dir, since_sha=prev_engine, days=lookback_days)
    scripts_commits = scan_commits(scripts_dir, since_sha=prev_scripts, days=lookback_days)

    features: dict[str, dict[str, Any]] = ledger.setdefault("features", {})
    next_round_num = len(ledger.get("rounds", [])) + 1
    rules = load_feature_rules()

    for rule in rules:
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
                "domain": rule.domain,
                "title_zh": rule.title_zh,
                "title_en": rule.title_en,
                "repo": rule.repo,
                "core": rule.core,
                "playbook_id": rule.playbook_id,
                "case_ids": list(rule.case_ids),
                "state": state,
                "pass_streak": 0,
                "fail_count": 0,
                "last_tested_round": 0,
                "last_tested_date": None,
                "recent_commits": matched[:8],
                "reason_zh": f"近期 Git 命中 {len(matched)} 个提交，列为高优重点测试" if matched else "纳入 48 项全量特性目录（每日 50% 加权随机重访）",
                "reason_en": f"Matched {len(matched)} recent Git commits; prioritized as hot feature" if matched else "Tracked in 48-feature catalog (daily 50% weighted-random revisit)",
            }
        else:
            existing["domain"] = rule.domain
            existing["title_zh"] = rule.title_zh
            existing["title_en"] = rule.title_en
            existing["core"] = rule.core
            existing["playbook_id"] = rule.playbook_id
            existing["case_ids"] = list(rule.case_ids)
            if matched:
                seen_shas = {c["sha"] for c in existing.get("recent_commits", [])}
                new_only = [c for c in matched if c["sha"] not in seen_shas]
                if new_only:
                    existing["recent_commits"] = (new_only + existing.get("recent_commits", []))[:10]
                    if existing["state"] != "REGRESSED":
                        existing["state"] = "NEW_HOT"
                    existing["pass_streak"] = 0
                    existing["reason_zh"] = f"新提交 ({new_only[0]['sha']}) 触及本模块，自动重唤醒为重点测试"
                    existing["reason_en"] = f"Re-awakened by new commit ({new_only[0]['sha']})"

        f = features[rule.id]
        st = f["state"]
        if st in ("NEW_HOT", "REGRESSED"):
            f["planned_depth"] = "THOROUGH_HUMAN_PLAY"
            f["planned_run"] = True
        elif st == "STABILIZING":
            f["planned_depth"] = "HUMAN_SMOKE_STILLS"
            f["planned_run"] = True
        elif st == "ROUTINE_BASELINE":
            f["planned_depth"] = "50PCT_WEIGHTED_REVISIT"
            f["planned_run"] = (next_round_num - int(f.get("last_tested_round", 0))) >= 2
        else:
            spot_due = (next_round_num - int(f.get("last_tested_round", 0))) >= 4
            f["planned_depth"] = "50PCT_WEIGHTED_REVISIT"
            f["planned_run"] = spot_due

    ledger["current_heads"] = {"engine": engine_head, "scripts": scripts_head}
    ledger["last_triaged_commits"] = {"engine": engine_head["sha"], "scripts": scripts_head["sha"]}
    ledger["updated_at"] = datetime.now(timezone.utc).isoformat()

    ledger_path.parent.mkdir(parents=True, exist_ok=True)
    ledger_path.write_text(json.dumps(ledger, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return ledger


def apply_round_outcomes(
    ledger: dict[str, Any],
    round_record: dict[str, Any],
    mission_plan: dict[str, Any] | None = None,
) -> None:
    """Advance RSI lifecycle state machine and update `last_qa_sha` watermarks."""
    round_num = round_record["round"]
    now_iso = datetime.now(timezone.utc).isoformat()
    case_status = {c["id"]: c["status"] for c in round_record.get("cases", [])}
    playbook_status = {
        c.get("playbook_id"): c["status"]
        for c in round_record.get("cases", [])
        if c.get("playbook_id")
    }
    planned_fids: set[str] = set()
    deep_dive_fids: set[str] = set()
    if mission_plan:
        for item in mission_plan.get("pool_a_new_feature_missions", []):
            planned_fids.add(item["id"])
        for item in mission_plan.get("pool_b_random_revisit_missions", []):
            planned_fids.add(item["id"])
        for item in mission_plan.get("rsi_deep_dive_targets", []):
            deep_dive_fids.add(item["id"])

    for fid, feat in ledger.get("features", {}).items():
        linked = [case_status[cid] for cid in feat.get("case_ids", []) if cid in case_status]
        pb_id = feat.get("playbook_id")
        if pb_id and pb_id in playbook_status:
            linked.append(playbook_status[pb_id])
        if not linked and fid not in planned_fids:
            continue
        if not linked:
            continue

        feat["last_tested_round"] = round_num
        feat["last_tested_date"] = now_iso
        if fid in deep_dive_fids and all(s == "Pass" for s in linked):
            feat["deep_dive_level"] = int(feat.get("deep_dive_level", 0)) + 1
            feat["last_deep_dive_round"] = round_num
        if any(s in ("Fail", "Error") for s in linked):
            feat["pass_streak"] = 0
            feat["fail_count"] = int(feat.get("fail_count", 0)) + 1
            feat["state"] = "REGRESSED"
            feat["reason_zh"] = f"第 {round_num} 轮检测到失败，升级为 REGRESSED 重点回归 (3x 重访权重)"
            feat["reason_en"] = f"Failed in Round {round_num}; escalated to REGRESSED (3x revisit weight)"
        elif all(s == "Pass" for s in linked):
            streak = int(feat.get("pass_streak", 0)) + 1
            feat["pass_streak"] = streak
            if streak >= 4:
                if feat.get("core"):
                    feat["state"] = "ROUTINE_BASELINE"
                    feat["reason_zh"] = f"连续 {streak} 轮零缺陷，沉降入常规 50% 随机重访池"
                    feat["reason_en"] = f"Passed {streak} consecutive rounds; in 50% random revisit pool"
                else:
                    feat["state"] = "COOLING"
                    feat["reason_zh"] = f"连续 {streak} 轮零缺陷，按时间衰减权重随机重访（新提交自动唤醒）"
                    feat["reason_en"] = f"Passed {streak} consecutive rounds; time-decayed random revisit"
            elif streak >= 2:
                feat["state"] = "STABILIZING"
                feat["reason_zh"] = f"连续 {streak} 轮通过，进入收敛观察期"
                feat["reason_en"] = f"Passed {streak} consecutive rounds; stabilizing"
            else:
                if feat["state"] == "REGRESSED":
                    feat["state"] = "NEW_HOT"
                    feat["reason_zh"] = f"第 {round_num} 轮修复后通过，保持高优观察 1 轮"
                    feat["reason_en"] = f"Passed after fix in Round {round_num}; keeping hot watch"

    revs = round_record.get("revisions", {})
    if revs.get("engine") and revs.get("paraworld"):
        ledger["last_qa_sha"] = {
            "engine": revs["engine"],
            "scripts": revs["paraworld"],
        }


def write_living_qa_plan(
    ledger: dict[str, Any],
    output_md: Path,
    mission_plan: dict[str, Any] | None = None,
) -> None:
    """Generate the RSI self-iterating QA plan markdown with 50/50 pool breakdown."""
    rounds = ledger.get("rounds", [])
    last_round = rounds[-1] if rounds else None
    next_round = len(rounds) + 1
    heads = ledger.get("current_heads", {})
    eng = heads.get("engine", {}).get("short_sha", "?")
    scr = heads.get("scripts", {}).get("short_sha", "?")

    lines = [
        f"# Paracraft & NPLRuntime 每日 50/50 真人级自主 QA 计划（面向第 {next_round} 轮）",
        "",
        f"> 自动生成时间：`{datetime.now().strftime('%Y-%m-%d %H:%M:%S')}` · Engine `{eng}` · ParaWorld `{scr}` · 已完成轮次：`{len(rounds)}` · 目录特性总数：`{len(ledger.get('features', {}))}`",
        "",
    ]

    if mission_plan:
        b = mission_plan.get("budget", {})
        cov = mission_plan.get("catalog_coverage", {})
        ug = mission_plan.get("user_guide_track", {})
        lines.extend([
            "## 当轮 50% 新提交深度测试 + 50% 全量目录随机重访分配",
            "",
            f"- **总预算**：`{b.get('total_minutes')} min`（快速基线门禁 `{b.get('fast_floor_minutes')} min` · 新提交池 `{b.get('pool_a_new_commits_minutes')} min` · 随机重访池 `{b.get('pool_b_random_revisit_minutes')} min`）",
            f"- **新提交全覆盖（Pool A）**：检测到 `{mission_plan.get('new_commits_total', 0)}` 个新提交 → `{len(mission_plan.get('pool_a_new_feature_missions', []))}` 项目录特性 + `{len(mission_plan.get('pool_a_dynamic_diff_missions', []))}` 项动态新文件 Diff 任务",
            f"- **时间衰减随机重访（Pool B）**：从 `{cov.get('catalog_total', 49)}` 项特性中加权随机抽取 `{len(mission_plan.get('pool_b_random_revisit_missions', []))}` 项（累计已覆盖 `{cov.get('cumulative_touched_or_planned', 0)}/{cov.get('catalog_total', 49)}`）",
            f"- **三位一体用户手册轨道（Code ↔ User Guide ↔ QA）**：当前语言 `{ug.get('locale', 'zh-CN')}` → 同步维护 `{ug.get('paraworld_guide_dir', 'docs/user-guide/zh')}`（CDN 前缀：`{ug.get('cdn_prefix', 'paracraft/docs/user-guide/zh/')}`）",
            "",
        ])
        if mission_plan.get("rsi_deep_dive_targets"):
            lines.extend([
                "### 本轮 RSI 源码深挖与图文用户手册同步目标",
                "",
                "| 特性 ID | 模块 | 深挖等级 | 对应用户手册章节 | 核心源码目录 |",
                "| --- | --- | ---: | --- | --- |",
            ])
            for t in mission_plan["rsi_deep_dive_targets"]:
                cpaths = ", ".join(f"`{p}`" for p in t.get("code_paths", [])[:2])
                lines.append(
                    f"| `{t['id']}` | {t['title_zh']} | `Lv.{t.get('current_deep_dive_level', 0)}` | `{t['user_guide_doc']}` | {cpaths} |"
                )
            lines.append("")
        if mission_plan.get("pool_b_random_revisit_missions"):
            lines.extend([
                "### 今日随机重访抽样明细（Pool B）",
                "",
                "| 特性 ID | 领域 | 标题 | 抽样权重 | 上次测试轮次 |",
                "| --- | --- | --- | ---: | ---: |",
            ])
            for m in mission_plan["pool_b_random_revisit_missions"]:
                lines.append(
                    f"| `{m['id']}` | {m['domain']} | {m['title_zh']} | `{m['sample_weight']}` | {m.get('last_tested_round') or '首次'} |"
                )
            lines.append("")

    lines.extend([
        "## 全目录特性收敛状态（Git 提交唤醒 + 50% 随机重访状态机）",
        "",
        "| 特性 ID | 领域 | 模块 | 当前状态 | 连续通过 | 上次测试 | 关联近期提交 |",
        "| --- | --- | --- | --- | ---: | ---: | --- |",
    ])
    order = {"REGRESSED": 0, "NEW_HOT": 1, "STABILIZING": 2, "ROUTINE_BASELINE": 3, "COOLING": 4}
    feats = sorted(ledger.get("features", {}).values(), key=lambda x: (order.get(x["state"], 9), x.get("domain", ""), x["id"]))
    for f in feats:
        commits = ", ".join(f"`{c['sha']}`" for c in f.get("recent_commits", [])[:2]) or "—"
        last_r = f.get("last_tested_round") or "—"
        lines.append(
            f"| `{f['id']}` | {f.get('domain', '')} | {f['title_zh']} | **{f['state']}** | {f.get('pass_streak', 0)} | {last_r} | {commits} |"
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
            f"- 结论：**{last_round.get('verdict')}**（Pass `{last_round['summary']['pass']}` / Fail `{last_round['summary']['fail']}` / Review `{last_round['summary']['review']}`）",
            f"- 上轮平台 × 语言：`{last_round.get('diversity', {}).get('platform_target', 'desktop-native')}` × `{last_round.get('diversity', {}).get('locale')}` → 下轮自动正交切换目标端与语言以覆盖跨平台/i18n 体验差异。",
            f"- 上轮舞台/机位/皮肤：`{last_round.get('diversity', {}).get('scenic_stage', '—')}` / `{last_round.get('diversity', {}).get('camera_style', '—')}` / `{last_round.get('diversity', {}).get('primary_skin')}`（载具 `{last_round.get('diversity', {}).get('vehicle_recipe')}` · 天气 `{last_round.get('diversity', {}).get('weather_cycle')}`） → 下轮自动错开，保持「QA 朋友圈」每日画面新鲜度。",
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
    print(f"Triaged {len(ledger['features'])} catalog features ({len(hot)} hot/regressed): {', '.join(hot[:12])}")


if __name__ == "__main__":
    main()
