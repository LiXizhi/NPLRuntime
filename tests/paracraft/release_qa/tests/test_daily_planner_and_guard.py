#!/usr/bin/env python3
"""Unit tests for the 48-feature catalog, daily 50/50 planner, and autofix safety guard."""
from __future__ import annotations

from datetime import datetime, timedelta, timezone
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

RELEASE_QA_DIR = Path(__file__).resolve().parents[1]
if str(RELEASE_QA_DIR) not in sys.path:
    sys.path.insert(0, str(RELEASE_QA_DIR))

from autofix_guard import evaluate_worktree_changes, hold_on_review_branch  # noqa: E402
from daily_planner import (  # noqa: E402
    build_daily_mission_plan,
    compute_revisit_weight,
    infer_branch_locale,
    weighted_sample_without_replacement,
)
from diversity import PLATFORM_TARGETS, SKINS, build_diversity_profile  # noqa: E402
from feature_catalog import (  # noqa: E402
    is_excluded_product_path,
    load_feature_catalog,
    match_file_to_features,
    resolve_user_guide_doc,
)
import random  # noqa: E402


def _init_git_repo(root: Path, branch: str) -> None:
    subprocess.run(["git", "init", "-b", branch], cwd=root, check=True, capture_output=True)
    subprocess.run(["git", "config", "user.email", "qa@example.com"], cwd=root, check=True, capture_output=True)
    subprocess.run(["git", "config", "user.name", "QA Bot"], cwd=root, check=True, capture_output=True)


class TestFeatureCatalogAndPlanner(unittest.TestCase):
    def test_catalog_excludes_haqi_and_loads_48_features(self) -> None:
        cat = load_feature_catalog()
        feats = cat["features"]
        self.assertGreaterEqual(len(feats), 45)
        self.assertIn("haqi", cat.get("excluded_products", []))
        self.assertTrue(is_excluded_product_path("script/apps/Aries/Combat/CombatClient.lua"))
        self.assertTrue(is_excluded_product_path("tests/haqi/launch_offline.py"))
        self.assertFalse(is_excluded_product_path("script/apps/Aries/Creator/Game/Tasks/Vehicle/VehicleHUD.lua"))

        hits = match_file_to_features(
            "script/apps/Aries/Creator/Game/Tasks/Vehicle/VehicleHUD.lua",
            "scripts",
            "feat: update vehicle speedometer",
            feats,
        )
        self.assertIn("physics-vehicle-workshop-drive", hits)

    def test_50_50_planner_captures_mapped_and_unmapped_commits_and_avoids_starvation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            eng = Path(tmp) / "engine"
            scr = Path(tmp) / "scripts"
            eng.mkdir()
            scr.mkdir()
            _init_git_repo(eng, "unified-crossplatform")
            _init_git_repo(scr, "dev")

            # Seed baseline commits (= last_qa_sha watermark)
            (eng / "README.md").write_text("base\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=eng, check=True)
            subprocess.run(["git", "commit", "-m", "chore: baseline"], cwd=eng, check=True, capture_output=True)
            eng_base = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=eng, text=True).strip()

            (scr / "README.md").write_text("base\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=scr, check=True)
            subprocess.run(["git", "commit", "-m", "chore: baseline"], cwd=scr, check=True, capture_output=True)
            scr_base = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=scr, text=True).strip()

            # 1) Mapped commit in WebParacraft
            (eng / "web" / "src").mkdir(parents=True)
            (eng / "web" / "src" / "local_disk_fs.js").write_text("function bootWasm() {}\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=eng, check=True)
            subprocess.run(["git", "commit", "-m", "feat(web): optimize local_disk_fs"], cwd=eng, check=True, capture_output=True)

            # 2) Brand-new UNMAPPED file in scripts -> must produce a dynamic diff mission!
            new_mod = scr / "script" / "apps" / "BrandNewExperimentalFeature" / "SuperTool.lua"
            new_mod.parent.mkdir(parents=True)
            new_mod.write_text("function SuperTool.OpenPanel() return true end\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=scr, check=True)
            subprocess.run(["git", "commit", "-m", "feat: add BrandNewExperimentalFeature"], cwd=scr, check=True, capture_output=True)

            ledger = {
                "rounds": [],
                "features": {},
                "last_qa_sha": {"engine": eng_base, "scripts": scr_base},
            }
            plan = build_daily_mission_plan(eng, scr, ledger, budget_minutes=30.0, revisit_ratio=0.50, seed_override="day-1")
            self.assertEqual(plan["new_commits_total"], 2)
            mapped_ids = [m["id"] for m in plan["pool_a_new_feature_missions"]]
            self.assertIn("web-wasm-boot-local-disk-fs", mapped_ids)
            self.assertEqual(len(plan["pool_a_dynamic_diff_missions"]), 1)
            self.assertIn("SuperTool.OpenPanel", plan["pool_a_dynamic_diff_missions"][0]["touched_symbols"])
            self.assertGreaterEqual(len(plan["pool_b_random_revisit_missions"]), 5)

            # Simulate 14 consecutive days of 50% weighted-random sampling -> verify broad catalog coverage
            cat_feats = load_feature_catalog()["features"]
            sim_ledger_feats: dict[str, dict] = {}
            now = datetime(2026, 12, 1, tzinfo=timezone.utc)
            visited: set[str] = set()
            for day in range(14):
                cur_time = now + timedelta(days=day)
                cands = [
                    (f, compute_revisit_weight(f, sim_ledger_feats.get(f["id"]), day + 1, cur_time))
                    for f in cat_feats
                ]
                rng = random.Random(1000 + day)
                picked = weighted_sample_without_replacement(cands, budget_minutes=14.0, min_items=8, max_items=10, rng=rng)
                for feat, _ in picked:
                    visited.add(feat["id"])
                    sim_ledger_feats[feat["id"]] = {
                        "last_tested_round": day + 1,
                        "last_tested_date": cur_time.isoformat(),
                    }
            # Over 14 days (~115 picks with time-decay), >= 90% of the catalog features must be revisited
            self.assertGreaterEqual(len(visited), int(len(cat_feats) * 0.90))

    def test_bilingual_user_guide_mapping_and_branch_track_selection(self) -> None:
        cat = load_feature_catalog()
        engine_root = RELEASE_QA_DIR.parents[2]
        paraworld_root = engine_root.parent / "ParaEngine" / "paraworld"

        for feat in cat["features"]:
            for lang in ("zh", "en"):
                doc_meta = resolve_user_guide_doc(feat, lang)
                base_repo = engine_root if doc_meta["doc_repo"] == "engine" else paraworld_root
                doc_path = base_repo / doc_meta["user_guide_doc"]
                self.assertTrue(doc_path.is_file(), f"Missing bilingual user guide doc: {doc_path}")

        self.assertEqual(infer_branch_locale("unified-crossplatform", "feature/ui-en"), "en")
        self.assertEqual(infer_branch_locale("i18n-global", "dev"), "en")
        self.assertEqual(infer_branch_locale("unified-crossplatform", "release-zh-cn"), "zh-CN")
        self.assertIsNone(infer_branch_locale("unified-crossplatform", "dev"))

        with tempfile.TemporaryDirectory() as tmp:
            eng = Path(tmp) / "engine"
            scr = Path(tmp) / "scripts"
            eng.mkdir()
            scr.mkdir()
            _init_git_repo(eng, "unified-crossplatform")
            _init_git_repo(scr, "feature/overseas-en")
            (eng / "README.md").write_text("base\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=eng, check=True)
            subprocess.run(["git", "commit", "-m", "base"], cwd=eng, check=True, capture_output=True)
            (scr / "README.md").write_text("base\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=scr, check=True)
            subprocess.run(["git", "commit", "-m", "base"], cwd=scr, check=True, capture_output=True)

            plan_en = build_daily_mission_plan(eng, scr, {"rounds": [], "features": {}}, seed_override="en-branch")
            self.assertEqual(plan_en["user_guide_track"]["doc_lang"], "en")
            self.assertEqual(plan_en["diversity"]["locale"], "en")
            self.assertGreaterEqual(len(plan_en["rsi_deep_dive_targets"]), 1)
            self.assertIn("/en/", plan_en["rsi_deep_dive_targets"][0]["user_guide_doc"])
            self.assertTrue(plan_en["rsi_deep_dive_targets"][0]["cdn_prefix"].endswith("/en/"))
            self.assertGreaterEqual(plan_en["ui_surface_coverage"]["total_v2_pages"], 115)
            self.assertEqual(len(plan_en["ui_exploration_targets"]), 3)
            self.assertTrue(plan_en["ui_exploration_targets"][0]["target_doc_file"].startswith("docs/user-guide/en/"))

    def test_cross_platform_locale_rotation_and_visual_anti_repetition(self) -> None:
        self.assertEqual(len(SKINS), 18)
        self.assertEqual(len(PLATFORM_TARGETS), 5)

        history: list[dict] = []
        platform_locale_pairs: set[tuple[str, str]] = set()
        locale_vehicle_pairs: set[tuple[str, str]] = set()
        for r in range(1, 11):
            prof = build_diversity_profile(r, recent_history=history)
            if history:
                prev = history[-1]
                self.assertNotEqual(prof["platform_target"], prev["platform_target"])
                self.assertNotEqual(prof["locale"], prev["locale"])
                self.assertNotEqual(prof["primary_skin"], prev["primary_skin"])
                self.assertNotEqual(prof["scenic_stage"], prev["scenic_stage"])
                self.assertNotEqual(prof["camera_style"], prev["camera_style"])
                self.assertNotEqual(prof["user_persona"], prev["user_persona"])
            platform_locale_pairs.add((prof["platform_target"], prof["locale"]))
            locale_vehicle_pairs.add((prof["locale"], prof["vehicle_recipe"]))
            history.append(prof)

        # 10 rounds must cover all 5 platforms x 2 locales = 10 combinations (e.g. zh Android -> en Web -> zh Windows)
        self.assertEqual(len(platform_locale_pairs), 10)
        # Parity-decoupled vehicle rotation must cross all 2 locales x 4 vehicles = 8 combinations
        self.assertEqual(len(locale_vehicle_pairs), 8)

        # Even if the previous round manually forced the exact target that round N would naturally pick,
        # recent_history shifts the selection so consecutive "QA Moments" feeds do not repeat it.
        natural_r2 = build_diversity_profile(2)
        shifted_r2 = build_diversity_profile(2, recent_history=[natural_r2])
        self.assertNotEqual(shifted_r2["platform_target"], natural_r2["platform_target"])
        self.assertNotEqual(shifted_r2["primary_skin"], natural_r2["primary_skin"])
        self.assertNotEqual(shifted_r2["scenic_stage"], natural_r2["scenic_stage"])


class TestAutoFixGuard(unittest.TestCase):
    def test_allows_small_safe_fix_and_blocks_large_or_protected_or_master(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp) / "paraworld"
            repo.mkdir()
            _init_git_repo(repo, "dev")

            f_ui = repo / "script" / "apps" / "Aries" / "Creator" / "Game" / "Areas" / "Demo.lua"
            f_ui.parent.mkdir(parents=True)
            f_ui.write_text("local x = 1\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=repo, check=True)
            subprocess.run(["git", "commit", "-m", "init"], cwd=repo, check=True, capture_output=True)

            # Case 1: Small safe fix on `dev` -> safe_to_push = True
            f_ui.write_text("local x = 2\nlocal label = L\"Hello\"\n", encoding="utf-8")
            res1 = evaluate_worktree_changes(repo, "scripts", max_files=4, max_lines=150)
            self.assertTrue(res1["safe_to_push"], res1)
            self.assertFalse(res1["hard_block"])

            # Case 2: Large >150 line refactor -> safe_to_push = False, hold_on_review_branch works cleanly!
            f_ui.write_text("\n".join(f"local line_{i} = {i}" for i in range(180)) + "\n", encoding="utf-8")
            res2 = evaluate_worktree_changes(repo, "scripts", max_files=4, max_lines=150)
            self.assertFalse(res2["safe_to_push"])
            self.assertFalse(res2["hard_block"])
            held = hold_on_review_branch(repo, "dev", res2["files"], "fix(qa): big refactor", "big-refactor")
            self.assertEqual(held["decision"], "HELD_FOR_HUMAN")
            cur_branch = subprocess.check_output(["git", "rev-parse", "--abbrev-ref", "HEAD"], cwd=repo, text=True).strip()
            self.assertEqual(cur_branch, "dev")

            # Case 3: Protected path (`packages/redist.txt`) -> safe_to_push = False
            prot = repo / "packages" / "redist.txt"
            prot.parent.mkdir(parents=True)
            prot.write_text("v1\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=repo, check=True)
            subprocess.run(["git", "commit", "-m", "add pkg"], cwd=repo, check=True, capture_output=True)
            prot.write_text("v2\n", encoding="utf-8")
            res3 = evaluate_worktree_changes(repo, "scripts")
            self.assertFalse(res3["safe_to_push"])
            self.assertTrue(res3["protected_hits"])

            # Case 4: Forbidden media files (.webp / .mp4) in docs/user-guide -> hard_block = True!
            subprocess.run(["git", "checkout", "dev"], cwd=repo, check=True, capture_output=True)
            bad_webp = repo / "docs" / "user-guide" / "zh" / "accidental.webp"
            bad_webp.parent.mkdir(parents=True, exist_ok=True)
            bad_webp.write_bytes(b"RIFF0000WEBPVP8 ")
            res_media = evaluate_worktree_changes(
                repo, "scripts", explicit_files=["docs/user-guide/zh/accidental.webp"]
            )
            self.assertFalse(res_media["safe_to_push"])
            self.assertTrue(res_media["hard_block"])
            bad_webp.unlink()

            # Markdown user guide updates ARE allowed cleanly on `dev`
            good_md = repo / "docs" / "user-guide" / "zh" / "01-interface-and-settings.md"
            good_md.write_text("# Updated Guide\n![img](https://cdn.keepwork.com/paracraft/docs/user-guide/zh/demo.1234567890.webp)\n", encoding="utf-8")
            res_md = evaluate_worktree_changes(
                repo, "scripts", explicit_files=["docs/user-guide/zh/01-interface-and-settings.md"]
            )
            self.assertTrue(res_md["safe_to_push"], res_md)

            # Case 5: `master` branch -> hard_block = True!
            subprocess.run(["git", "checkout", "-b", "master"], cwd=repo, check=True, capture_output=True)
            f_ui.write_text("local on_master = true\n", encoding="utf-8")
            res4 = evaluate_worktree_changes(repo, "scripts")
            self.assertFalse(res4["safe_to_push"])
            self.assertTrue(res4["hard_block"])


if __name__ == "__main__":
    unittest.main()
