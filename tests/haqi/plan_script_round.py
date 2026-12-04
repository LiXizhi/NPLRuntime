"""Plan Haqi NPL change coverage and risk-weighted revisits from recorded outcomes."""

import argparse
from collections import Counter
from datetime import date
import json
from pathlib import Path
import random
import subprocess


ARIES = "script/apps/Aries/"
EXCLUDED = (ARIES + "Creator/", ARIES + "ParacraftCI/")


def git(root, *args):
    return subprocess.check_output(["git", "-C", str(root), *args]).decode("utf-8")


def paths(root, *args):
    return {name for name in git(root, *args).split("\0")
            if name.startswith(ARIES) and name.endswith(".lua") and not name.startswith(EXCLUDED)}


def rotate(candidates, recent, rng):
    """Prefer unseen choices, then the least recently used choice."""
    candidates = sorted(set(candidates))
    for offset in range(len(recent) + 1):
        available = [item for item in candidates if item not in recent[offset:]]
        if available:
            return rng.choice(available)


def exploration_plan(history, pairs, seed):
    recent = history.get("recent_explorations", [])[-3:]  # oldest first
    rng = random.Random(seed)
    hosts = [row.get("platform_target") for row in recent]
    locales = [row.get("locale") for row in recent]
    result = {}
    if pairs:
        platforms = [pair[0] for pair in pairs]
        platform = rotate(platforms, hosts, rng)
        result["platform_target"] = platform
        result["locale"] = rotate([lang for host, lang in pairs if host == platform], locales, rng)
    for field, choices in {
        "persona": ["初次到岛的新手", "回归老角色", "卡组玩家", "剧情与地图探索者"],
        "framing": ["地图全景与路线", "人物跟拍与交互", "界面细节与结果", "同机位状态对比"],
    }.items():
        result[field] = rotate(choices, [row.get(field) for row in recent], rng)
    result["recent_visuals"] = [row["visual"] for row in recent if row.get("visual")]
    return result


def surface_locale(value):
    parts = value.split(":")
    if len(parts) != 2 or not all(parts):
        raise argparse.ArgumentTypeError("expected PLATFORM:LOCALE")
    return tuple(parts)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--paraworld-root", type=Path,
                        default=Path(__file__).resolve().parents[3] / "ParaEngine/paraworld")
    parser.add_argument("--ledger", type=Path, help="Previous round's reviewed coverage JSON")
    parser.add_argument("--base", help="Override the last reviewed ParaWorld revision")
    parser.add_argument("--seed", default=date.today().isoformat(), help="Replayable revisit seed")
    parser.add_argument("--available", action="append", type=surface_locale, default=[],
                        metavar="PLATFORM:LOCALE", help="Verified runnable game surface and UI language; repeat")
    args = parser.parse_args()
    root = args.paraworld_root
    history = json.loads(args.ledger.read_text()) if args.ledger else {}
    head = git(root, "rev-parse", "HEAD").strip()
    base = args.base or history.get("last_reviewed_commit") or head
    changed = paths(root, "diff", "--name-only", "--no-renames", "-z", base, "HEAD", "--", ARIES)
    changed.update(paths(root, "diff", "--name-only", "--no-renames", "-z", "HEAD", "--", ARIES))
    loose = paths(root, "ls-files", "-z", "--others", "--exclude-standard", "--", ARIES)
    changed.update(loose)
    active = paths(root, "ls-files", "-z", "--", ARIES) | loose
    modules = sorted({name[len(ARIES):].split("/")[0] if "/" in name[len(ARIES):] else "(entry)"
                      for name in active if (root / name).is_file()})
    weights = []
    for module in modules:
        record = history.get("modules", {}).get(module, {})
        last_seen = record.get("last_tested")
        age = max(0, (date.today() - date.fromisoformat(last_seen)).days) if last_seen else 90
        defects = record.get("open_defects", 0)
        streak = max(0, record.get("pass_streak", 0))
        cooldown = 1 if defects else 1 + min(streak, 5)
        weights.append((1 + age) * (1 + defects) / cooldown)
    revisit = random.Random(args.seed).choices(modules, weights=weights, k=1)[0] if modules else None
    commits = git(root, "log", "--format=%H", f"{base}..HEAD", "--",
                  ":(glob)script/apps/Aries/**/*.lua", ":!script/apps/Aries/Creator",
                  ":!script/apps/Aries/ParacraftCI").splitlines()
    names = git(root, "log", "--format=", "--name-only", "--no-renames", "-z",
                f"{base}..HEAD", "--", ARIES).split("\0")
    heat = Counter(name for name in names if name.startswith(ARIES) and name.endswith(".lua")
                   and not name.startswith(EXCLUDED))
    ranked = sorted(heat.keys() | changed, key=lambda name: (-heat[name], name))
    print(json.dumps({"base": base, "head": head, "commits": commits, "changed": sorted(changed),
                      "carried_gaps": history.get("gaps", []), "inventory_modules": modules,
                      "revisit": revisit, "seed": args.seed, "commit_frequency": dict(heat),
                      "deep_dive_files": ranked[:2],
                      "exploration": exploration_plan(history, args.available, args.seed)}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
