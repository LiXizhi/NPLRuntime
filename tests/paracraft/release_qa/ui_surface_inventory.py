#!/usr/bin/env python3
"""Scan all Paracraft Creator & WorldShare MCML v2 UI pages (`*.v2.html`),
map every dialog/panel to its target `docs/user-guide/{zh,en}/0X-.../` branch
directory and paired `.lua` controller, persist `_ui_surface_inventory.json`,
and select 2–3 unexplored UI panels per QA round so 50–100 rounds click through
and document 100% of the product UI surface.
"""
from __future__ import annotations

import argparse
from datetime import datetime
import json
from pathlib import Path
import re
from typing import Any

from feature_catalog import is_excluded_product_path


ENGINE_ROOT = Path(__file__).resolve().parents[3]
DEFAULT_PARAWORLD_ROOT = ENGINE_ROOT.parent / "ParaEngine" / "paraworld"
DEFAULT_INVENTORY_FILE = DEFAULT_PARAWORLD_ROOT / "docs" / "user-guide" / "_ui_surface_inventory.json"

SEEDED_DOCUMENTED_PAGES: dict[str, str] = {
    "script/apps/aries/creator/game/tasks/community/login/mainloginlogincommunity.v2.html": "01-interface-and-settings/welcome-and-offline-world.md",
    "script/apps/aries/creator/game/tasks/community/offline/communityofflinepage.v2.html": "01-interface-and-settings/welcome-and-offline-world.md",
    "script/apps/aries/creator/game/areas/systemsettingspage.v2.html": "01-interface-and-settings/system-settings-and-skins.md",
    "script/apps/aries/creator/game/areas/builderframepage.v2.html": "02-world-building-and-bmax/builder-inventory-and-search.md",
    "script/apps/aries/creator/game/areas/quickselectbar.v2.html": "02-world-building-and-bmax/builder-inventory-and-search.md",
    "script/apps/aries/creator/game/tasks/editmodel/editmodeltask.v2.html": "02-world-building-and-bmax/bmax-and-scene-manipulators.md",
    "script/apps/aries/creator/game/code/codeblockwindow.v2.html": "03-codeblock-and-commands/codeblock-editor-and-blockly.md",
    "script/apps/aries/creator/game/tasks/vehicle/vehiclelibrarypage.v2.html": "05-vehicles-and-contraptions/vehicle-workshop-and-chassis.md",
    "script/apps/aries/creator/game/tasks/physicscontraption/physicscontraptionlibrarypage.v2.html": "05-vehicles-and-contraptions/contraption-workshop-parkour.md",
    "script/apps/aries/creator/game/tasks/digitalhumanworld/ui/portraitstagewindow.v2.html": "07-ai-companions-and-digital-human/index.md",
}


def classify_ui_branch(rel_path: str) -> str:
    low = rel_path.lower()
    if any(k in low for k in ("/code/", "editcode", "blockly", "commandhelp", "paralifeapiselector")):
        return "03-codeblock-and-commands"
    if any(k in low for k in ("/movie/", "actoranimations", "videosharing", "timeseries")):
        return "04-movie-and-animation"
    if any(k in low for k in ("/vehicle/", "physicscontraption", "physics")):
        return "05-vehicles-and-contraptions"
    if any(k in low for k in ("/nature/", "envframepage")):
        return "06-environment-and-nature"
    if any(k in low for k in ("copilot", "digitalhuman", "aichat")):
        return "07-ai-companions-and-digital-human"
    if any(k in low for k in ("keepworkmall", "mall", "shareworld", "saveworld", "serversetting", "serverlogin", "worldexit", "project/", "userinfo")):
        return "08-community-mall-and-multiplayer"
    if any(k in low for k in (
        "builderframe", "quickselectbar", "blocktemplate", "changetexture",
        "easybuilder", "editmodel", "selectblocks", "selectcolor", "terrainbrush",
        "transformwnd", "voxelmodel", "mirrorwnd", "findblock", "exporttask",
        "chestpage", "createnewitem", "editentity", "edititem", "objectselect", "openasset",
    )):
        return "02-world-building-and-bmax"
    return "01-interface-and-settings"


def suggest_child_doc_slug(html_rel: str) -> str:
    stem = Path(html_rel).name
    if stem.lower().endswith(".v2.html"):
        stem = stem[:-8]
    elif stem.lower().endswith(".html"):
        stem = stem[:-5]
    kebab = re.sub(r"([a-z0-9])([A-Z])", r"\1-\2", stem)
    kebab = re.sub(r"[^a-zA-Z0-9]+", "-", kebab).strip("-").lower()
    return f"{kebab}.md"


def scan_paraworld_ui_pages(paraworld_dir: Path) -> list[dict[str, Any]]:
    roots = [
        paraworld_dir / "script" / "apps" / "Aries" / "Creator",
        paraworld_dir / "Mod" / "WorldShare",
    ]
    pages: list[dict[str, Any]] = []
    for root in roots:
        if not root.is_dir():
            continue
        for html_path in sorted(root.rglob("*.v2.html")):
            rel = html_path.relative_to(paraworld_dir).as_posix()
            if is_excluded_product_path(rel):
                continue
            base_no_v2 = html_path.name[:-8]
            cand_luas = [
                html_path.with_name(f"{base_no_v2}.lua"),
                html_path.with_name(f"{base_no_v2}Page.lua"),
            ]
            controller_rel = None
            for cand in cand_luas:
                if cand.is_file():
                    controller_rel = cand.relative_to(paraworld_dir).as_posix()
                    break
            branch_dir = classify_ui_branch(rel)
            low_rel = rel.lower()
            seeded_doc = SEEDED_DOCUMENTED_PAGES.get(low_rel)
            pages.append({
                "id": low_rel.replace("/", "__").replace(".v2.html", ""),
                "ui_path": rel,
                "controller_lua": controller_rel,
                "branch_dir": branch_dir,
                "suggested_child_doc": seeded_doc or f"{branch_dir}/{suggest_child_doc_slug(rel)}",
                "status": "DOCUMENTED_SEED" if seeded_doc else "UNEXPLORED",
                "last_clicked_round": 18 if seeded_doc else 0,
            })
    return pages


def sync_ui_inventory(
    paraworld_dir: Path = DEFAULT_PARAWORLD_ROOT,
    inventory_path: Path = DEFAULT_INVENTORY_FILE,
) -> dict[str, Any]:
    scanned = scan_paraworld_ui_pages(paraworld_dir)
    existing_by_path: dict[str, dict[str, Any]] = {}
    if inventory_path.is_file():
        prev = json.loads(inventory_path.read_text(encoding="utf-8"))
        for item in prev.get("pages", []):
            existing_by_path[item["ui_path"]] = item

    merged: list[dict[str, Any]] = []
    for item in scanned:
        old = existing_by_path.get(item["ui_path"])
        if old:
            if old.get("status") not in (None, "UNEXPLORED"):
                item["status"] = old["status"]
            if int(old.get("last_clicked_round", 0)) > int(item["last_clicked_round"]):
                item["last_clicked_round"] = int(old["last_clicked_round"])
            if old.get("documented_in"):
                item["suggested_child_doc"] = old["documented_in"]
        merged.append(item)

    explored_cnt = sum(1 for p in merged if p["status"] != "UNEXPLORED")
    summary_by_branch: dict[str, dict[str, int]] = {}
    for p in merged:
        b = summary_by_branch.setdefault(p["branch_dir"], {"total": 0, "explored": 0})
        b["total"] += 1
        if p["status"] != "UNEXPLORED":
            b["explored"] += 1

    payload = {
        "schema_version": 1,
        "updated_at": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "total_v2_pages": len(merged),
        "explored_pages": explored_cnt,
        "unexplored_pages": len(merged) - explored_cnt,
        "coverage_ratio": round(explored_cnt / max(1, len(merged)), 4),
        "branches": summary_by_branch,
        "pages": merged,
    }
    inventory_path.parent.mkdir(parents=True, exist_ok=True)
    inventory_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return payload


def select_next_ui_exploration_targets(
    inventory: dict[str, Any],
    doc_lang: str = "zh",
    round_num: int = 1,
    limit: int = 3,
) -> list[dict[str, Any]]:
    """Select `limit` unexplored UI pages spread across distinct branch directories."""
    lang = "en" if str(doc_lang).lower().startswith("en") else "zh"
    unexplored = [p for p in inventory.get("pages", []) if p.get("status") == "UNEXPLORED"]
    if not unexplored:
        unexplored = sorted(inventory.get("pages", []), key=lambda p: int(p.get("last_clicked_round", 0)))

    by_branch: dict[str, list[dict[str, Any]]] = {}
    for p in unexplored:
        by_branch.setdefault(p["branch_dir"], []).append(p)

    branches = sorted(by_branch.keys())
    if not branches:
        return []

    picked: list[dict[str, Any]] = []
    start_idx = (round_num - 1) % len(branches)
    rotated = branches[start_idx:] + branches[:start_idx]
    for br in rotated:
        bucket = by_branch[br]
        if bucket:
            cand = bucket[0]
            picked.append({
                "ui_path": cand["ui_path"],
                "controller_lua": cand.get("controller_lua"),
                "branch_dir": cand["branch_dir"],
                "target_doc_file": f"docs/user-guide/{lang}/{cand['suggested_child_doc']}",
                "instructions": (
                    f"Read `{cand['ui_path']}` and `{cand.get('controller_lua') or 'its opener'}` to find how a user opens this panel; "
                    f"open it in the isolated client, click every tab/button/toggle via `ui_inspect` + `human_input`, "
                    f"and write a new child User Guide + QA Spec at `docs/user-guide/{lang}/{cand['suggested_child_doc']}` "
                    f"(only upload a CDN WebP screenshot if the panel is visually meaningful and clean)."
                ),
            })
            if len(picked) >= limit:
                break
    return picked


def mark_ui_page_explored(
    inventory_path: Path,
    ui_path: str,
    status: str = "DOCUMENTED_DEEP",
    documented_in: str | None = None,
    round_num: int = 0,
) -> dict[str, Any]:
    if not inventory_path.is_file():
        sync_ui_inventory(inventory_path=inventory_path)
    data = json.loads(inventory_path.read_text(encoding="utf-8"))
    norm = ui_path.strip().lstrip("/").lower()
    hit = None
    for page in data.get("pages", []):
        if page["ui_path"].lower() == norm or page["ui_path"].lower().endswith(norm):
            page["status"] = status
            if round_num:
                page["last_clicked_round"] = round_num
            if documented_in:
                page["documented_in"] = documented_in
                page["suggested_child_doc"] = documented_in
            hit = page
            break
    if not hit:
        raise KeyError(f"UI page not found in inventory: {ui_path!r}")
    explored_cnt = sum(1 for p in data["pages"] if p["status"] != "UNEXPLORED")
    data["explored_pages"] = explored_cnt
    data["unexplored_pages"] = len(data["pages"]) - explored_cnt
    data["coverage_ratio"] = round(explored_cnt / max(1, len(data["pages"])), 4)
    data["updated_at"] = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    inventory_path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return hit


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--paraworld-dir", type=Path, default=DEFAULT_PARAWORLD_ROOT)
    parser.add_argument("--out", type=Path, default=DEFAULT_INVENTORY_FILE)
    parser.add_argument("--lang", default="zh", choices=("zh", "en"))
    parser.add_argument("--next-batch", type=int, default=0,
                        help="Print next N unexplored UI panels (e.g. --next-batch 12 for a compute-rich bootstrap sweep day)")
    parser.add_argument("--mark-explored", type=str, default=None, metavar="UI_PATH",
                        help="Mark a .v2.html page as explored/documented after completing its child spec")
    parser.add_argument("--doc", type=str, default=None, help="Relative branch child doc path when using --mark-explored")
    parser.add_argument("--round", type=int, default=0, help="Round number when using --mark-explored")
    args = parser.parse_args()
    inv = sync_ui_inventory(args.paraworld_dir.resolve(), args.out.resolve())
    if args.mark_explored:
        updated = mark_ui_page_explored(
            args.out.resolve(),
            args.mark_explored,
            documented_in=args.doc,
            round_num=args.round,
        )
        print(f"[ui-inventory] Marked explored: {updated['ui_path']} -> {updated['suggested_child_doc']}")
        return
    if args.next_batch > 0:
        batch = select_next_ui_exploration_targets(inv, doc_lang=args.lang, round_num=1, limit=args.next_batch)
        print(json.dumps(batch, ensure_ascii=False, indent=2))
        return
    print(
        f"[ui-inventory] Indexed {inv['total_v2_pages']} MCML v2 pages "
        f"({inv['explored_pages']} explored, {inv['unexplored_pages']} queued across {len(inv['branches'])} branches) -> {args.out}"
    )


if __name__ == "__main__":
    main()
