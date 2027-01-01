#!/usr/bin/env python3
"""Zero-dependency packager, validator, and Keepwork publish stager for Paracraft World Apps.

Honors <world>/.paraignore using the exact same rule semantics as Mod/WorldShare Compare.lua.
Supports:
  - Packing a single world into a portable <slug>.zip (<slug>/worldconfig.txt at archive root)
  - Validating required world files and verifying zip integrity (--verify)
  - Staging a clean .paraignore-filtered copy into DesignHouse/ for Keepwork pid upload (--stage-designhouse)
  - Syncing an assigned Keepwork projectId into world.json & tag.xml (--set-pid)
"""
import argparse
import json
import os
import re
import shutil
import zipfile
from dataclasses import dataclass
from typing import List, Tuple

DEFAULT_IGNORE_LINES = [
    ".git/",
    ".codeblock/",
    ".vscode/",
    "backups/",
    "stats/",
    "*.bak",
    "*.writing",
]

REQUIRED_FILES = [
    "world.json",
    "worldconfig.txt",
    "tag.xml",
    "app/main.lua",
]


@dataclass
class IgnoreRule:
    raw: str
    negated: bool
    anchored: bool
    dir_only: bool
    has_glob: bool
    has_slash: bool
    regexes: List[re.Pattern]
    base_regex: re.Pattern = None


def _glob_to_regex(expr: str) -> str:
    expr = re.sub(r"/+", "/", expr)
    out = []
    i = 0
    n = len(expr)
    while i < n:
        if expr[i:i + 3] == "**/":
            out.append("(?:.*/)?")
            i += 3
        elif expr[i:i + 2] == "**":
            out.append(".*")
            i += 2
        elif expr[i] == "*":
            out.append("[^/]*")
            i += 1
        elif expr[i] == "?":
            out.append("[^/]")
            i += 1
        else:
            out.append(re.escape(expr[i]))
            i += 1
    return "".join(out)


def compile_ignore_rule(raw_line: str):
    line = (raw_line or "").strip()
    if not line or line.startswith("#"):
        return None
    line = line.replace("\\", "/")
    negated = False
    if line.startswith("!"):
        negated = True
        line = line[1:].strip()
        if not line:
            return None
    anchored = False
    if line.startswith("/"):
        anchored = True
        line = line.lstrip("/")
    dir_only = False
    if line.endswith("/"):
        dir_only = True
        line = line.rstrip("/")
    if not line:
        return None
    if line.startswith("**/"):
        anchored = False
        line = line[3:]
        if not line:
            return None
    has_glob = ("*" in line) or ("?" in line)
    has_slash = "/" in line
    regexes = []
    base_regex = None
    if has_glob:
        pat = _glob_to_regex(line)
        regexes.append(re.compile(f"^{pat}(?:/.*)?$"))
        if not anchored and (dir_only or not has_slash):
            regexes.append(re.compile(f"(?:^|/){pat}(?:/.*)?$"))
        if not has_slash and not anchored:
            base_regex = re.compile(f"^{_glob_to_regex(line)}$")
    return IgnoreRule(
        raw=line,
        negated=negated,
        anchored=anchored,
        dir_only=dir_only,
        has_glob=has_glob,
        has_slash=has_slash,
        regexes=regexes,
        base_regex=base_regex,
    )


def match_rule(rule: IgnoreRule, rel_path: str) -> bool:
    p = rel_path
    if rule.dir_only:
        if not rule.has_glob:
            if rule.anchored or rule.has_slash:
                return p == rule.raw or p.startswith(rule.raw + "/")
            return p == rule.raw or p.startswith(rule.raw + "/") or f"/{rule.raw}/" in f"/{p}/"
        return any(rx.search(p) is not None for rx in rule.regexes)
    if rule.has_glob:
        if rule.base_regex is not None:
            base = p.rsplit("/", 1)[-1]
            if rule.base_regex.match(base):
                return True
        return any(rx.search(p) is not None for rx in rule.regexes)
    if rule.anchored or rule.has_slash:
        return p == rule.raw or p.startswith(rule.raw + "/")
    base = p.rsplit("/", 1)[-1]
    if base == rule.raw or p == rule.raw:
        return True
    return f"/{rule.raw}/" in f"/{p}/"


def load_ignore_rules(world_dir: str, include_defaults: bool = True) -> List[IgnoreRule]:
    rules: List[IgnoreRule] = []
    if include_defaults:
        for line in DEFAULT_IGNORE_LINES:
            r = compile_ignore_rule(line)
            if r:
                rules.append(r)
    ignore_path = os.path.join(world_dir, ".paraignore")
    if os.path.isfile(ignore_path):
        with open(ignore_path, "r", encoding="utf-8", errors="replace") as fh:
            for line in fh:
                r = compile_ignore_rule(line)
                if r:
                    rules.append(r)
    return rules


def is_path_ignored(rules: List[IgnoreRule], rel_path: str) -> bool:
    p = rel_path.replace("\\", "/").strip("/")
    if not p:
        return False
    ignored = False
    for rule in rules:
        if match_rule(rule, p):
            ignored = not rule.negated
    return ignored


def collect_publishable_files(world_dir: str) -> Tuple[List[str], List[str]]:
    rules = load_ignore_rules(world_dir, include_defaults=True)
    kept: List[str] = []
    skipped: List[str] = []
    for root, dirs, files in os.walk(world_dir):
        rel_dir = os.path.relpath(root, world_dir).replace("\\", "/")
        if rel_dir == ".":
            rel_dir = ""
        # Prune .git early for speed
        dirs[:] = sorted(d for d in dirs if d != ".git")
        for fname in sorted(files):
            rel = f"{rel_dir}/{fname}" if rel_dir else fname
            if is_path_ignored(rules, rel):
                skipped.append(rel)
            else:
                kept.append(rel)
    return kept, skipped


def validate_world(world_dir: str) -> dict:
    errors = []
    for req in REQUIRED_FILES:
        if not os.path.isfile(os.path.join(world_dir, *req.split("/"))):
            errors.append(f"Missing required file: {req}")
    manifest = {}
    manifest_path = os.path.join(world_dir, "world.json")
    if os.path.isfile(manifest_path):
        try:
            with open(manifest_path, "r", encoding="utf-8") as fh:
                manifest = json.load(fh)
        except Exception as exc:
            errors.append(f"Invalid world.json: {exc}")
    if errors:
        raise ValueError("; ".join(errors))
    return manifest


def pack_world(world_dir: str, out_zip: str, verify: bool = False) -> dict:
    manifest = validate_world(world_dir)
    slug = manifest.get("slug") or os.path.basename(os.path.abspath(world_dir))
    kept, skipped = collect_publishable_files(world_dir)
    os.makedirs(os.path.dirname(os.path.abspath(out_zip)), exist_ok=True)
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for rel in kept:
            zf.write(os.path.join(world_dir, *rel.split("/")), arcname=f"{slug}/{rel}")
    if verify:
        with zipfile.ZipFile(out_zip, "r") as zf:
            names = set(zf.namelist())
            for req in ("worldconfig.txt", "tag.xml", "app/main.lua"):
                expected = f"{slug}/{req}"
                if expected not in names:
                    raise ValueError(f"Packed archive missing {expected}")
            bad = zf.testzip()
            if bad is not None:
                raise ValueError(f"Corrupt zip entry: {bad}")
    return {
        "slug": slug,
        "zipPath": os.path.abspath(out_zip),
        "fileCount": len(kept),
        "ignoredCount": len(skipped),
        "sizeBytes": os.path.getsize(out_zip),
    }


def stage_for_keepwork(world_dir: str, designhouse_dir: str, folder_name: str = "") -> dict:
    manifest = validate_world(world_dir)
    slug = folder_name or manifest.get("slug") or os.path.basename(os.path.abspath(world_dir))
    dest = os.path.join(os.path.abspath(designhouse_dir), slug)

    # Preserve existing Keepwork project binding (kpProjectId & revision.xml) if updating
    preserved_pid = None
    preserved_rev = None
    existing_tag = os.path.join(dest, "tag.xml")
    if os.path.isfile(existing_tag):
        with open(existing_tag, "r", encoding="utf-8", errors="replace") as fh:
            m = re.search(r'kpProjectId="(\d+)"', fh.read())
            if m and int(m.group(1)) > 0:
                preserved_pid = m.group(1)
    existing_rev = os.path.join(dest, "revision.xml")
    if os.path.isfile(existing_rev):
        with open(existing_rev, "r", encoding="utf-8", errors="replace") as fh:
            preserved_rev = fh.read()

    if os.path.exists(dest):
        shutil.rmtree(dest)
    os.makedirs(dest, exist_ok=True)

    kept, skipped = collect_publishable_files(world_dir)
    for rel in kept:
        src_file = os.path.join(world_dir, *rel.split("/"))
        dst_file = os.path.join(dest, *rel.split("/"))
        os.makedirs(os.path.dirname(dst_file), exist_ok=True)
        shutil.copy2(src_file, dst_file)

    # Also copy .paraignore so Mod/WorldShare honors it during /upload
    src_ignore = os.path.join(world_dir, ".paraignore")
    if os.path.isfile(src_ignore):
        shutil.copy2(src_ignore, os.path.join(dest, ".paraignore"))

    pid_to_apply = preserved_pid or (str(manifest["projectId"]) if manifest.get("projectId") else None)
    if pid_to_apply:
        apply_pid_to_tag(os.path.join(dest, "tag.xml"), int(pid_to_apply))
    if preserved_rev is not None:
        with open(os.path.join(dest, "revision.xml"), "w", encoding="utf-8", newline="\n") as fh:
            fh.write(preserved_rev)

    return {
        "slug": slug,
        "stagedPath": dest,
        "fileCount": len(kept),
        "ignoredCount": len(skipped),
        "projectId": int(pid_to_apply) if pid_to_apply else None,
    }


def apply_pid_to_tag(tag_path: str, pid: int):
    if not os.path.isfile(tag_path):
        return
    with open(tag_path, "r", encoding="utf-8", errors="replace") as fh:
        xml = fh.read()
    if re.search(r'kpProjectId="[^"]*"', xml):
        xml = re.sub(r'kpProjectId="[^"]*"', f'kpProjectId="{pid}"', xml, count=1)
    else:
        xml = re.sub(r"(<pe:world\b)", f'\\1 kpProjectId="{pid}"', xml, count=1)
    with open(tag_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(xml)


def set_project_id(world_dir: str, pid: int):
    manifest = validate_world(world_dir)
    manifest["projectId"] = pid
    with open(os.path.join(world_dir, "world.json"), "w", encoding="utf-8", newline="\n") as fh:
        json.dump(manifest, fh, indent=2, ensure_ascii=False)
        fh.write("\n")
    apply_pid_to_tag(os.path.join(world_dir, "tag.xml"), pid)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--world", required=True, help="Path to a World App folder")
    parser.add_argument("--out", default="", help="Output .zip path")
    parser.add_argument("--verify", action="store_true", help="Validate zip contents after packing")
    parser.add_argument("--stage-designhouse", default="", help="Stage clean publish copy into DesignHouse directory")
    parser.add_argument("--set-pid", type=int, default=0, help="Sync assigned Keepwork projectId into world.json & tag.xml")
    args = parser.parse_args()

    world_dir = os.path.abspath(args.world)
    if args.set_pid > 0:
        set_project_id(world_dir, args.set_pid)
        print(f"Updated projectId={args.set_pid} in {world_dir}")
    if args.stage_designhouse:
        info = stage_for_keepwork(world_dir, args.stage_designhouse)
        print(json.dumps(info, indent=2))
    if args.out or (not args.stage_designhouse and args.set_pid <= 0):
        out_zip = args.out or os.path.join(os.path.dirname(world_dir), os.path.basename(world_dir) + ".zip")
        info = pack_world(world_dir, out_zip, verify=args.verify)
        print(json.dumps(info, indent=2))


if __name__ == "__main__":
    main()
