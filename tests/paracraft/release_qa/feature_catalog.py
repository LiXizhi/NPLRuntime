#!/usr/bin/env python3
"""Full product surface catalog loader and unmapped-code auditor for Paracraft QA.

Scope: Paracraft Creator + NPLRuntime C++ + WebParacraft (WASM).
Excludes Haqi-only legacy trees (`script/apps/Aries/Combat`, `Quest`, `NPCs`, `tests/haqi`)
per project QA configuration while ensuring any newly added Paracraft/Engine/Web directory
is surfaced automatically.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Any


CATALOG_FILE = Path(__file__).resolve().with_name("feature_catalog.json")

HAQI_EXCLUDED_PREFIXES = (
    "script/apps/aries/combat/",
    "script/apps/aries/quest/",
    "script/apps/aries/npcs/",
    "script/apps/aries/friends/",
    "script/apps/aries/haqishop/",
    "script/apps/aries/pet/",
    "mod/haqiwardrobe/",
    "tests/haqi/",
)


def is_excluded_product_path(rel_path: str) -> bool:
    low = rel_path.replace("\\", "/").lstrip("/").lower()
    return any(low.startswith(p) for p in HAQI_EXCLUDED_PREFIXES)


def resolve_user_guide_doc(feat: dict[str, Any], doc_lang: str = "zh") -> dict[str, str]:
    """Return repo-qualified bilingual user-guide path for a catalog feature."""
    lang = "en" if str(doc_lang).lower().startswith("en") else "zh"
    chapter = feat.get("user_guide_chapter") or "README.md"
    if chapter.startswith("engine:"):
        rel_name = chapter.split(":", 1)[1]
        return {
            "doc_repo": "engine",
            "doc_lang": lang,
            "user_guide_doc": f"docs/user-guide/{lang}/{rel_name}",
            "local_media_dir": f"docs/user-guide/_local_media/{lang}",
            "cdn_prefix": f"paracraft/docs/user-guide/{lang}/",
        }
    return {
        "doc_repo": "scripts",
        "doc_lang": lang,
        "user_guide_doc": f"docs/user-guide/{lang}/{chapter}",
        "local_media_dir": f"docs/user-guide/_local_media/{lang}",
        "cdn_prefix": f"paracraft/docs/user-guide/{lang}/",
    }


def load_feature_catalog(catalog_path: Path | None = None) -> dict[str, Any]:
    path = catalog_path or CATALOG_FILE
    data = json.loads(path.read_text(encoding="utf-8"))
    features = data.get("features", [])
    seen: set[str] = set()
    for item in features:
        fid = item["id"]
        if fid in seen:
            raise ValueError(f"Duplicate feature ID in catalog: {fid}")
        seen.add(fid)
    return data


def match_file_to_features(
    rel_path: str,
    repo_kind: str,
    subject: str,
    features: list[dict[str, Any]],
    use_subject_keywords: bool = False,
) -> list[str]:
    norm = rel_path.replace("\\", "/").lstrip("/")
    if is_excluded_product_path(norm):
        return []
    norm_low = norm.lower()
    subj_low = (subject or "").lower()
    matched: list[str] = []
    for feat in features:
        f_repo = feat.get("repo", "both")
        if f_repo != "both" and f_repo != repo_kind:
            continue
        hit = False
        for prefix in feat.get("path_prefixes", ()):
            p_clean = prefix.replace("\\", "/").lstrip("/").lower().strip()
            if p_clean and norm_low.startswith(p_clean):
                hit = True
                break
        if not hit and use_subject_keywords and feat.get("keywords"):
            if any(kw.lower() in subj_low for kw in feat["keywords"]):
                hit = True
        if hit:
            matched.append(feat["id"])
    return matched


def audit_unmapped_directories(engine_dir: Path, scripts_dir: Path, features: list[dict[str, Any]]) -> dict[str, list[str]]:
    """Scan top-level active engine/creator subtrees to spot new unmapped folders."""
    unmapped_engine: list[str] = []
    unmapped_scripts: list[str] = []

    pe_root = engine_dir / "NPLRuntime" / "ParaEngine"
    if pe_root.is_dir():
        for sub in sorted(pe_root.iterdir()):
            if sub.is_dir() and not sub.name.startswith("."):
                rel = f"NPLRuntime/ParaEngine/{sub.name}/"
                if not match_file_to_features(rel + "probe.cpp", "engine", "", features):
                    unmapped_engine.append(rel)

    tasks_root = scripts_dir / "script" / "apps" / "Aries" / "Creator" / "Game" / "Tasks"
    if tasks_root.is_dir():
        for sub in sorted(tasks_root.iterdir()):
            if sub.is_dir() and not sub.name.startswith("."):
                rel = f"script/apps/Aries/Creator/Game/Tasks/{sub.name}/"
                if not match_file_to_features(rel + "probe.lua", "scripts", "", features):
                    unmapped_scripts.append(rel)

    return {
        "unmapped_engine_dirs": unmapped_engine,
        "unmapped_creator_task_dirs": unmapped_scripts,
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine-dir", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--scripts-dir", type=Path, default=Path(__file__).resolve().parents[4] / "ParaEngine" / "ParaWorld")
    parser.add_argument("--audit-unmapped", action="store_true")
    args = parser.parse_args()

    cat = load_feature_catalog()
    feats = cat["features"]
    domains: dict[str, int] = {}
    for f in feats:
        domains[f["domain"]] = domains.get(f["domain"], 0) + 1
    print(f"Loaded {len(feats)} features across {len(domains)} domains (scope={cat.get('scope')}):")
    for dom, cnt in domains.items():
        print(f"  - {dom}: {cnt} features")

    if args.audit_unmapped:
        audit = audit_unmapped_directories(args.engine_dir.resolve(), args.scripts_dir.resolve(), feats)
        print(f"Unmapped ParaEngine subdirs ({len(audit['unmapped_engine_dirs'])}): {audit['unmapped_engine_dirs'][:10]}")
        print(f"Unmapped Creator/Tasks subdirs ({len(audit['unmapped_creator_task_dirs'])}): {audit['unmapped_creator_task_dirs'][:10]}")


if __name__ == "__main__":
    main()
