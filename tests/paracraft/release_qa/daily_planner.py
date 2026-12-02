#!/usr/bin/env python3
"""Daily 50/50 Smoke & New-Commit Thorough QA Planner.

Allocates each daily QA run across two complementary pools:
1. Pool A (~50% budget): Thorough playtesting of ALL newly submitted commits
   in NPLRuntimeUnified and ParaWorld since `last_qa_sha` (both catalog-mapped
   features and dynamic unmapped diff missions so brand-new code is never missed).
2. Pool B (~50% budget): Time-decayed, defect-weighted random revisit across
   the 48-feature Paracraft + NPLRuntime + WebParacraft catalog, guaranteeing
   ~50% fresh daily exploration without starving any subsystem.
"""
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import random
import re
import subprocess
from typing import Any

from diversity import PLATFORM_TARGETS, build_diversity_profile
from feature_catalog import (
    is_excluded_product_path,
    load_feature_catalog,
    match_file_to_features,
    resolve_user_guide_doc,
)
from ui_surface_inventory import (
    DEFAULT_INVENTORY_FILE,
    DEFAULT_PARAWORLD_ROOT,
    select_next_ui_exploration_targets,
    sync_ui_inventory,
)


QA_INFRA_PREFIXES = (
    "tests/paracraft/",
    "docs/paracraft-release-qa.md",
    "docs/user-guide/",
    ".agents/skills/paracraft-release-qa/",
    "build/",
)

EN_BRANCH_RE = re.compile(r"(?:^|[-_/])(en|enus|en-us|english|intl|global|overseas|i18n)(?:$|[-_/])", re.IGNORECASE)
ZH_BRANCH_RE = re.compile(r"(?:^|[-_/])(zh|zhcn|zh-cn|cn|domestic)(?:$|[-_/])", re.IGNORECASE)


def infer_branch_locale(engine_branch: str, scripts_branch: str) -> str | None:
    """Infer target QA & User Guide locale (`en` vs `zh-CN`) from active Git branch names."""
    for br in (scripts_branch or "", engine_branch or ""):
        if EN_BRANCH_RE.search(br):
            return "en"
    for br in (scripts_branch or "", engine_branch or ""):
        if ZH_BRANCH_RE.search(br):
            return "zh-CN"
    return None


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
    return {
        "sha": sha,
        "short_sha": sha[:10],
        "branch": branch,
        "subject": subject,
        "date": date,
    }


def _sha_exists(repo_dir: Path, sha: str | None) -> bool:
    if not sha:
        return False
    out = _run_git(repo_dir, "cat-file", "-t", sha)
    return out == "commit"


def collect_commits_since_watermark(
    repo_dir: Path,
    repo_kind: str,
    since_sha: str | None,
    bootstrap_days: int = 3,
    limit: int = 50,
) -> list[dict[str, Any]]:
    fmt = "%H%x1f%ad%x1f%an%x1f%s"
    if since_sha and _sha_exists(repo_dir, since_sha):
        if since_sha == _run_git(repo_dir, "rev-parse", "HEAD"):
            return []
        out = _run_git(
            repo_dir,
            "log",
            f"{since_sha}..HEAD",
            "--no-merges",
            f"-n{limit}",
            "--date=short",
            "--name-only",
            f"--pretty=format:__COMMIT__%n{fmt}",
        )
    else:
        out = _run_git(
            repo_dir,
            "log",
            f"--since={bootstrap_days}.days",
            "--no-merges",
            "-n15",
            "--date=short",
            "--name-only",
            f"--pretty=format:__COMMIT__%n{fmt}",
        )
    if not out:
        return []

    commits: list[dict[str, Any]] = []
    for block in out.split("__COMMIT__\n"):
        block = block.strip()
        if not block:
            continue
        lines = [ln.strip() for ln in block.splitlines() if ln.strip()]
        if not lines:
            continue
        parts = lines[0].split("\x1f")
        if len(parts) < 4:
            continue
        sha, date_str, author, subject = parts[:4]
        raw_files = [f.replace("\\", "/").lstrip("/") for f in lines[1:]]
        prod_files = [
            f for f in raw_files
            if not is_excluded_product_path(f)
            and not any(f.lower().startswith(p) for p in QA_INFRA_PREFIXES)
        ]
        if not prod_files:
            continue
        commits.append({
            "repo": repo_kind,
            "sha": sha,
            "short_sha": sha[:9],
            "date": date_str,
            "author": author,
            "subject": subject,
            "files": prod_files,
        })
    return commits


def extract_commit_signature_summary(repo_dir: Path, sha: str, max_lines: int = 28) -> dict[str, Any]:
    """Extract concise stat + newly added/modified symbol signatures for AI QA playtest design."""
    stat_out = _run_git(repo_dir, "show", "--stat", "--oneline", "--no-color", sha)
    diff_out = _run_git(repo_dir, "show", "--unified=0", "--no-color", sha)
    symbols: list[str] = []
    sym_re = re.compile(
        r"^\+\s*(?:local\s+)?(?:function\s+([A-Za-z0-9_.:]+)|void\s+([A-Za-z0-9_:]+)|bool\s+([A-Za-z0-9_:]+)|class\s+([A-Za-z0-9_]+)|id\s*=\s*[\"']([^\"']+)[\"'])"
    )
    for line in diff_out.splitlines():
        if line.startswith("+++") or not line.startswith("+"):
            continue
        m = sym_re.search(line)
        if m:
            sym = next((g for g in m.groups() if g), "")
            if sym and sym not in symbols:
                symbols.append(sym)
                if len(symbols) >= 16:
                    break
    stat_lines = stat_out.splitlines()[:max_lines]
    return {
        "stat_preview": "\n".join(stat_lines),
        "touched_symbols": symbols,
    }


def compute_revisit_weight(
    feat: dict[str, Any],
    ledger_feat: dict[str, Any] | None,
    current_round: int,
    today_date: datetime,
) -> float:
    last_round = int((ledger_feat or {}).get("last_tested_round", 0))
    last_date_str = (ledger_feat or {}).get("last_tested_date")
    if last_date_str:
        try:
            dt = datetime.fromisoformat(last_date_str)
            if dt.tzinfo is None:
                dt = dt.replace(tzinfo=timezone.utc)
            delta_days = max(0.0, (today_date - dt).total_seconds() / 86400.0)
        except ValueError:
            delta_days = float(max(1, current_round - last_round))
    else:
        delta_days = float(max(2, current_round - last_round)) if last_round > 0 else 5.0

    fail_cnt = int((ledger_feat or {}).get("fail_count", 0))
    is_regressed = (ledger_feat or {}).get("state") == "REGRESSED"
    core_mult = 1.3 if feat.get("core") else 1.0
    regressed_mult = 3.0 if is_regressed else 1.0

    return ((1.0 + delta_days) ** 1.5) * (1.0 + 0.5 * fail_cnt) * core_mult * regressed_mult


def weighted_sample_without_replacement(
    candidates: list[tuple[dict[str, Any], float]],
    budget_minutes: float,
    min_items: int,
    max_items: int,
    rng: random.Random,
) -> list[tuple[dict[str, Any], float]]:
    pool = list(candidates)
    chosen: list[tuple[dict[str, Any], float]] = []
    spent = 0.0

    while pool and len(chosen) < max_items:
        total_w = sum(max(1e-6, w) for _, w in pool)
        pick_val = rng.uniform(0.0, total_w)
        acc = 0.0
        picked_idx = 0
        for idx, (_, w) in enumerate(pool):
            acc += max(1e-6, w)
            if acc >= pick_val:
                picked_idx = idx
                break
        feat, weight = pool.pop(picked_idx)
        est = float(feat.get("estimated_minutes", 1.5))
        if len(chosen) >= min_items and (spent + est) > (budget_minutes + 0.9):
            continue
        chosen.append((feat, round(weight, 3)))
        spent += est
        if spent >= budget_minutes and len(chosen) >= min_items:
            break

    return chosen


def build_daily_mission_plan(
    engine_dir: Path,
    scripts_dir: Path,
    ledger: dict[str, Any],
    budget_minutes: float = 30.0,
    revisit_ratio: float = 0.50,
    seed_override: str | None = None,
    force_locale: str | None = None,
    force_platform: str | None = None,
    bootstrap_days: int = 3,
) -> dict[str, Any]:
    catalog = load_feature_catalog()
    all_features: list[dict[str, Any]] = catalog["features"]
    by_id = {f["id"]: f for f in all_features}

    rounds = ledger.get("rounds", [])
    round_num = len(rounds) + 1
    now_utc = datetime.now(timezone.utc)
    today_str = datetime.now().strftime("%Y-%m-%d")

    watermarks = ledger.get("last_qa_sha") or ledger.get("last_triaged_commits") or {}
    engine_head = get_repo_head(engine_dir)
    scripts_head = get_repo_head(scripts_dir)

    branch_locale = infer_branch_locale(engine_head.get("branch", ""), scripts_head.get("branch", ""))
    effective_force_locale = force_locale or branch_locale
    recent_diversities = [
        r["diversity"]
        for r in rounds[-3:]
        if isinstance(r, dict) and isinstance(r.get("diversity"), dict)
    ]
    diversity = build_diversity_profile(
        round_num,
        force_locale=effective_force_locale,
        force_platform=force_platform,
        recent_history=recent_diversities,
    )
    doc_lang = "en" if diversity.get("locale") == "en" else "zh"
    locale_source = (
        "explicit_flag" if force_locale else ("git_branch" if branch_locale else "round_rotation")
    )

    engine_commits = collect_commits_since_watermark(
        engine_dir, "engine", watermarks.get("engine"), bootstrap_days=bootstrap_days
    )
    scripts_commits = collect_commits_since_watermark(
        scripts_dir, "scripts", watermarks.get("scripts"), bootstrap_days=bootstrap_days
    )
    all_new_commits = engine_commits + scripts_commits

    # Map commits to catalog features AND capture unmapped files into dynamic diff missions
    new_feature_hits: dict[str, list[dict[str, Any]]] = {}
    dynamic_diff_missions: list[dict[str, Any]] = []

    for commit in all_new_commits:
        repo_path = engine_dir if commit["repo"] == "engine" else scripts_dir
        sig = extract_commit_signature_summary(repo_path, commit["sha"])
        commit["touched_symbols"] = sig["touched_symbols"]
        commit["stat_preview"] = sig["stat_preview"]

        unmapped_files: list[str] = []
        matched_any_for_commit: set[str] = set()
        for fpath in commit["files"]:
            fids = match_file_to_features(fpath, commit["repo"], commit["subject"], all_features)
            if fids:
                matched_any_for_commit.update(fids)
            else:
                unmapped_files.append(fpath)

        for fid in matched_any_for_commit:
            new_feature_hits.setdefault(fid, []).append({
                "repo": commit["repo"],
                "sha": commit["short_sha"],
                "subject": commit["subject"],
                "files": commit["files"][:8],
                "touched_symbols": commit["touched_symbols"][:8],
            })

        if unmapped_files:
            dynamic_diff_missions.append({
                "id": f"dyn-commit-{commit['repo']}-{commit['short_sha']}",
                "kind": "NEW_UNMAPPED_COMMIT",
                "repo": commit["repo"],
                "sha": commit["short_sha"],
                "full_sha": commit["sha"],
                "author": commit["author"],
                "date": commit["date"],
                "subject": commit["subject"],
                "unmapped_files": unmapped_files,
                "touched_symbols": commit["touched_symbols"],
                "stat_preview": commit["stat_preview"],
                "estimated_minutes": 2.0,
                "instructions": (
                    "Read the diff of these newly submitted/refactored files, identify how a real human user "
                    "triggers this code path in Paracraft Desktop or WebParacraft, execute an interactive "
                    "human_input / browser playtest, visually inspect screenshots, and check tail_log."
                ),
            })

    # Fast sanity floor (~4 min: CTest + boot)
    fast_floor_minutes = min(4.0, budget_minutes * 0.15)
    active_budget = max(6.0, budget_minutes - fast_floor_minutes)
    target_new_budget = active_budget * (1.0 - revisit_ratio)
    target_revisit_budget = active_budget * revisit_ratio

    pool_a_features: list[dict[str, Any]] = []
    for fid, commits_hit in sorted(new_feature_hits.items(), key=lambda kv: (-len(kv[1]), kv[0])):
        feat = by_id[fid]
        doc_info = resolve_user_guide_doc(feat, doc_lang)
        pool_a_features.append({
            "id": fid,
            "domain": feat["domain"],
            "title_en": feat["title_en"],
            "title_zh": feat["title_zh"],
            "playbook_id": feat["playbook_id"],
            "case_ids": feat.get("case_ids", []),
            "code_paths": feat.get("path_prefixes", []),
            "estimated_minutes": feat.get("estimated_minutes", 1.6),
            "human_play_steps": feat["human_play_steps"],
            "visual_expectations": feat["visual_expectations"],
            "trigger_commits": commits_hit,
            **doc_info,
        })

    pool_a_minutes = (
        sum(float(x["estimated_minutes"]) for x in pool_a_features)
        + sum(float(x["estimated_minutes"]) for x in dynamic_diff_missions)
    )

    # Unused new-commit budget rolls over to random revisit; even on heavy commit days keep >=35% random revisit!
    if pool_a_minutes < target_new_budget:
        effective_revisit_budget = active_budget - pool_a_minutes
    else:
        effective_revisit_budget = max(active_budget * 0.35, target_revisit_budget)

    seed_str = seed_override or f"{today_str}-r{round_num:03d}"
    seed_int = int(hashlib.sha256(seed_str.encode("utf-8")).hexdigest()[:12], 16)
    rng = random.Random(seed_int)

    ledger_features = ledger.get("features", {})
    revisit_candidates: list[tuple[dict[str, Any], float]] = []
    for feat in all_features:
        if feat["id"] in new_feature_hits:
            continue
        w = compute_revisit_weight(feat, ledger_features.get(feat["id"]), round_num, now_utc)
        revisit_candidates.append((feat, w))

    sampled_pairs = weighted_sample_without_replacement(
        revisit_candidates,
        budget_minutes=effective_revisit_budget,
        min_items=min(5, len(revisit_candidates)),
        max_items=min(14, len(revisit_candidates)),
        rng=rng,
    )

    pool_b_revisits: list[dict[str, Any]] = []
    for feat, weight in sampled_pairs:
        lf = ledger_features.get(feat["id"]) or {}
        doc_info = resolve_user_guide_doc(feat, doc_lang)
        pool_b_revisits.append({
            "id": feat["id"],
            "domain": feat["domain"],
            "title_en": feat["title_en"],
            "title_zh": feat["title_zh"],
            "playbook_id": feat["playbook_id"],
            "case_ids": feat.get("case_ids", []),
            "code_paths": feat.get("path_prefixes", []),
            "estimated_minutes": feat.get("estimated_minutes", 1.5),
            "sample_weight": weight,
            "last_tested_round": lf.get("last_tested_round", 0),
            "deep_dive_level": int(lf.get("deep_dive_level", 0)),
            "human_play_steps": feat["human_play_steps"],
            "visual_expectations": feat["visual_expectations"],
            **doc_info,
        })

    pool_b_minutes = sum(float(x["estimated_minutes"]) for x in pool_b_revisits)
    # Periodic renderer rotation on macOS: every 4th round exercises OpenGL fallback, otherwise Metal/auto
    recommended_renderer = "opengl" if (round_num % 4 == 0) else "auto"

    # RSI Trinity Deep-Dive selection (Code <-> Illustrated User Guide <-> QA):
    # Pick up to 2 focus features per round — prioritizing newly changed branch features first,
    # then features with the lowest historical deep_dive_level / oldest last_deep_dive_round.
    deep_dive_candidates: list[tuple[tuple[int, int, int], dict[str, Any]]] = []
    for idx, m in enumerate(pool_a_features):
        lf = ledger_features.get(m["id"]) or {}
        lvl = int(lf.get("deep_dive_level", 0))
        last_dd = int(lf.get("last_deep_dive_round", 0))
        deep_dive_candidates.append(((0, lvl, last_dd - idx), m))
    for idx, m in enumerate(pool_b_revisits):
        lf = ledger_features.get(m["id"]) or {}
        lvl = int(lf.get("deep_dive_level", 0))
        last_dd = int(lf.get("last_deep_dive_round", 0))
        deep_dive_candidates.append(((1, lvl, last_dd + idx), m))

    deep_dive_candidates.sort(key=lambda item: item[0])
    rsi_deep_dive_targets: list[dict[str, Any]] = []
    for _, target_m in deep_dive_candidates[:2]:
        lf = ledger_features.get(target_m["id"]) or {}
        rsi_deep_dive_targets.append({
            "id": target_m["id"],
            "domain": target_m["domain"],
            "title_zh": target_m["title_zh"],
            "title_en": target_m["title_en"],
            "code_paths": target_m.get("code_paths", []),
            "doc_repo": target_m["doc_repo"],
            "doc_lang": doc_lang,
            "user_guide_doc": target_m["user_guide_doc"],
            "local_media_dir": target_m["local_media_dir"],
            "cdn_prefix": target_m["cdn_prefix"],
            "current_deep_dive_level": int(lf.get("deep_dive_level", 0)),
            "last_deep_dive_round": int(lf.get("last_deep_dive_round", 0)),
            "historical_notes": (lf.get("deep_dive_notes") or [])[-3:],
            "cdn_publish_example": (
                f"python3 tests/paracraft/release_qa/publish_user_guide_cdn.py "
                f"--lang {doc_lang} --round {round_num} "
                f"--stage {doc_lang}/<slug>=<verified_webp_or_mp4> --sync-markdown"
            ),
            "rsi_instructions": (
                f"1) Read source files under {target_m.get('code_paths', [])} and current manual `{target_m['user_guide_doc']}`; "
                f"2) Deep-test deeper parameters, sub-dialogs, and edge states in `{diversity.get('locale')}`, splitting out a new child `.md` file under its branch folder when exploring a distinct sub-panel; "
                f"3) Only publish clean, visually attractive UI/scene WebP screenshots or MP4 clips to Keepwork CDN (leave trivial/debug captures in the QA run report) "
                f"and update `{target_m['user_guide_doc']}` + QA playbooks."
            ),
        })

    # 50-100 Round Full UI Surface Exhaustion: pick 3 unexplored .v2.html dialogs per round
    ui_scan_root = scripts_dir if (scripts_dir / "script" / "apps" / "Aries" / "Creator").is_dir() else DEFAULT_PARAWORLD_ROOT
    ui_inv_path = (
        scripts_dir / "docs" / "user-guide" / "_ui_surface_inventory.json"
        if (scripts_dir / "docs" / "user-guide").is_dir()
        else DEFAULT_INVENTORY_FILE
    )
    if ui_inv_path.is_file():
        ui_inv = json.loads(ui_inv_path.read_text(encoding="utf-8"))
    elif ui_scan_root.is_dir():
        ui_inv = sync_ui_inventory(ui_scan_root, ui_inv_path)
    else:
        ui_inv = {"total_v2_pages": 0, "explored_pages": 0, "unexplored_pages": 0, "pages": []}
    ui_exploration_targets = select_next_ui_exploration_targets(ui_inv, doc_lang=doc_lang, round_num=round_num, limit=3)

    selected_playbooks = list(dict.fromkeys(
        [m["playbook_id"] for m in pool_a_features]
        + [m["playbook_id"] for m in pool_b_revisits]
    ))
    selected_case_ids = list(dict.fromkeys(
        ["G00_ctest_all", "H00_human_input_bridge"]
        + [cid for m in pool_a_features for cid in m.get("case_ids", [])]
        + [cid for m in pool_b_revisits for cid in m.get("case_ids", [])]
    ))

    tested_ever = sum(
        1 for f in all_features
        if int((ledger_features.get(f["id"]) or {}).get("last_tested_round", 0)) > 0
        or f["id"] in new_feature_hits
        or any(r["id"] == f["id"] for r in pool_b_revisits)
    )

    return {
        "schema_version": 2,
        "generated_at": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "round": round_num,
        "seed": seed_str,
        "scope": catalog.get("scope", []),
        "user_guide_track": {
            "doc_lang": doc_lang,
            "locale": diversity.get("locale"),
            "selection_source": locale_source,
            "engine_branch": engine_head.get("branch", ""),
            "scripts_branch": scripts_head.get("branch", ""),
            "paraworld_guide_dir": f"docs/user-guide/{doc_lang}",
            "engine_guide_dir": f"docs/user-guide/{doc_lang}",
            "local_media_dir": f"docs/user-guide/_local_media/{doc_lang}",
            "cdn_prefix": f"paracraft/docs/user-guide/{doc_lang}/",
        },
        "budget": {
            "total_minutes": round(budget_minutes, 1),
            "fast_floor_minutes": round(fast_floor_minutes, 1),
            "target_revisit_ratio": revisit_ratio,
            "pool_a_new_commits_minutes": round(pool_a_minutes, 1),
            "pool_b_random_revisit_minutes": round(pool_b_minutes, 1),
        },
        "watermarks": {
            "previous": {
                "engine": watermarks.get("engine"),
                "scripts": watermarks.get("scripts"),
            },
            "target_heads": {
                "engine": engine_head,
                "scripts": scripts_head,
            },
        },
        "diversity": diversity,
        "visual_freshness_guard": {
            "avoid_recent_platforms": [d.get("platform_target") for d in recent_diversities if d.get("platform_target")],
            "avoid_recent_skins": [d.get("primary_skin") for d in recent_diversities if d.get("primary_skin")],
            "avoid_recent_stages": [d.get("scenic_stage") for d in recent_diversities if d.get("scenic_stage")],
            "creative_e2e_note": (
                "Keep white-box CTest assertions deterministic, but vary E2E scenes, camera angles, "
                "and user journeys per today's platform_target × locale & user_persona so consecutive "
                "QA feed reports never repeat yesterday's screenshots."
            ),
        },
        "recommended_renderer": recommended_renderer,
        "new_commits_total": len(all_new_commits),
        "new_commits": [
            {
                "repo": c["repo"],
                "sha": c["short_sha"],
                "date": c["date"],
                "author": c["author"],
                "subject": c["subject"],
                "files": c["files"][:12],
                "touched_symbols": c["touched_symbols"][:10],
            }
            for c in all_new_commits
        ],
        "rsi_deep_dive_targets": rsi_deep_dive_targets,
        "ui_exploration_targets": ui_exploration_targets,
        "ui_surface_coverage": {
            "total_v2_pages": ui_inv.get("total_v2_pages", 0),
            "explored_pages": ui_inv.get("explored_pages", 0),
            "unexplored_pages": ui_inv.get("unexplored_pages", 0),
        },
        "pool_a_new_feature_missions": pool_a_features,
        "pool_a_dynamic_diff_missions": dynamic_diff_missions,
        "pool_b_random_revisit_missions": pool_b_revisits,
        "selected_playbooks": selected_playbooks,
        "selected_case_ids": selected_case_ids,
        "catalog_coverage": {
            "catalog_total": len(all_features),
            "planned_this_round": len(pool_a_features) + len(pool_b_revisits),
            "cumulative_touched_or_planned": tested_ever,
        },
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine-dir", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--scripts-dir", type=Path, default=Path(__file__).resolve().parents[4] / "ParaEngine" / "ParaWorld")
    parser.add_argument("--ledger", type=Path, default=Path("build/paracraft-qa/qa_ledger.json"))
    parser.add_argument("--out", type=Path, default=Path("build/paracraft-qa/mission_plan_preview.json"))
    parser.add_argument("--budget-minutes", type=float, default=30.0)
    parser.add_argument("--revisit-ratio", type=float, default=0.50)
    parser.add_argument("--seed", type=str, default=None)
    parser.add_argument("--locale", choices=("zh-CN", "en"), default=None)
    parser.add_argument(
        "--platform",
        choices=tuple(p["id"] for p in PLATFORM_TARGETS),
        default=None,
        help="Override target QA surface (defaults to cross-platform rotation across rounds).",
    )
    args = parser.parse_args()

    ledger: dict[str, Any] = {}
    if args.ledger.is_file():
        ledger = json.loads(args.ledger.read_text(encoding="utf-8"))

    plan = build_daily_mission_plan(
        args.engine_dir.resolve(),
        args.scripts_dir.resolve(),
        ledger,
        budget_minutes=args.budget_minutes,
        revisit_ratio=args.revisit_ratio,
        seed_override=args.seed,
        force_locale=args.locale,
        force_platform=args.platform,
    )
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(plan, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(
        f"Planned Round {plan['round']} (seed={plan['seed']}): "
        f"{plan['new_commits_total']} new commits -> "
        f"{len(plan['pool_a_new_feature_missions'])} mapped + {len(plan['pool_a_dynamic_diff_missions'])} dynamic diff missions "
        f"({plan['budget']['pool_a_new_commits_minutes']}m), "
        f"plus {len(plan['pool_b_random_revisit_missions'])} random revisit missions "
        f"({plan['budget']['pool_b_random_revisit_minutes']}m) across {plan['catalog_coverage']['catalog_total']} catalog features."
    )


if __name__ == "__main__":
    main()
