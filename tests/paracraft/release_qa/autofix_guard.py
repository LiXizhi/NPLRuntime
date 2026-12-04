#!/usr/bin/env python3
"""Blast-radius & branch safety gate for autonomous QA auto-fixes.

Policy (approved by project owner):
- Verified fixes are committed, rebased, and pushed directly to:
    * `origin/unified-crossplatform` (in NPLRuntimeUnified)
    * `origin/dev` (in ParaWorld)
  ONLY when ALL safety gates pass:
    1. Current branch is strictly the allowed development branch (NEVER `master` or detached HEAD).
    2. `files_changed <= max_files` (default 4) AND `lines_changed <= max_lines` (default 150).
    3. Zero touched files match `PROTECTED_PATH_PATTERNS` (build/CMake root, `.pkg` encryption/IO
       archive format, core memory/threading primitives, server/payment/auth, publish skills, CI).
    4. Zero untracked binary/temp build artifacts are staged.
    5. `--verified` flag is explicitly supplied after live retest passes.
- If a fix exceeds those bounds or hits a rebase conflict, `autofix_guard.py` NEVER pushes to
  the main dev branch: instead it commits the patch onto a local review branch
  `qa/hold-YYYYMMDD-<slug>`, restores the clean working branch, and records an escalation entry
  in `qa_ledger.json` (`escalated_issues`) so the morning QA report alerts the human developer.
"""
from __future__ import annotations

import argparse
from datetime import datetime
import json
from pathlib import Path
import re
import subprocess
import sys
from typing import Any


ALLOWED_BRANCHES = {
    "engine": "unified-crossplatform",
    "scripts": "dev",
}

PROTECTED_PATH_PREFIXES = (
    "cmakelists.txt",
    "nplruntime/cmakelists.txt",
    "nplruntime/cmake/",
    "build_win32.bat",
    "build_linux.sh",
    "scripts/dev_web",
    ".github/",
    "nplruntime/paraengine/io/",
    "nplruntime/paraengine/core/pe_types",
    "nplruntime/paraengine/core/paraengineappbase",
    "nplruntime/paraengine/security/",
    "server/",
    "packages/",
    ".github/skills/publish-paracraft/",
    "script/installer/",
    "script/apps/dbserver/",
    "script/apps/payserver/",
)

FORBIDDEN_EXTENSIONS = (
    ".exe", ".dll", ".so", ".dylib", ".a", ".lib", ".o", ".obj",
    ".wasm", ".pkg", ".zip", ".mp4", ".webm", ".webp", ".png", ".jpg", ".jpeg", ".gif",
    ".pyc", ".DS_Store",
)


def _git(repo_dir: Path, *args: str, check: bool = False) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", "-C", str(repo_dir), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        env={"PATH": "/usr/bin:/bin:/usr/local/bin:/opt/homebrew/bin", "GIT_TERMINAL_PROMPT": "0"},
        check=check,
    )


def evaluate_worktree_changes(
    repo_dir: Path,
    repo_kind: str,
    max_files: int = 4,
    max_lines: int = 150,
    explicit_files: list[str] | None = None,
) -> dict[str, Any]:
    expected_branch = ALLOWED_BRANCHES[repo_kind]
    branch_proc = _git(repo_dir, "rev-parse", "--abbrev-ref", "HEAD")
    branch = branch_proc.stdout.strip()

    reasons: list[str] = []
    if branch != expected_branch:
        reasons.append(f"Current branch is '{branch}', expected '{expected_branch}' (master/detached forbidden)")

    # Diff numstat across working tree + index relative to HEAD
    diff_args = ["diff", "HEAD", "--numstat", "--"]
    if explicit_files:
        diff_args.extend(explicit_files)
    numstat = _git(repo_dir, *diff_args).stdout.strip()

    status_args = ["status", "--porcelain", "--"]
    if explicit_files:
        status_args.extend(explicit_files)
    porcelain = _git(repo_dir, *status_args).stdout.splitlines()

    changed_files: list[str] = []
    insertions = 0
    deletions = 0

    for line in numstat.splitlines():
        parts = line.split("\t")
        if len(parts) < 3:
            continue
        ins_s, del_s, fpath = parts[0], parts[1], parts[2].replace("\\", "/").lstrip("/")
        changed_files.append(fpath)
        if ins_s == "-" or del_s == "-":
            reasons.append(f"Binary diff detected in '{fpath}'")
        else:
            insertions += int(ins_s)
            deletions += int(del_s)

    for raw in porcelain:
        if len(raw) < 4:
            continue
        code = raw[:2]
        fpath = raw[3:].strip().strip('"').replace("\\", "/").lstrip("/")
        if code == "??":
            if explicit_files and fpath in [f.replace("\\", "/").lstrip("/") for f in explicit_files]:
                if fpath not in changed_files:
                    changed_files.append(fpath)
                    full = repo_dir / fpath
                    if full.is_file():
                        insertions += len(full.read_text(encoding="utf-8", errors="replace").splitlines())
            # Unstaged untracked files not in explicit_files are ignored unless staged
        elif fpath not in changed_files:
            changed_files.append(fpath)

    # Guard against accidentally sweeping pre-staged unrelated user files into an auto-commit
    if explicit_files:
        norm_explicit = {f.replace("\\", "/").lstrip("/") for f in explicit_files}
        staged_all = [
            ln.strip().replace("\\", "/").lstrip("/")
            for ln in _git(repo_dir, "diff", "--cached", "--name-only").stdout.splitlines()
            if ln.strip()
        ]
        unrelated_staged = [f for f in staged_all if f not in norm_explicit]
        if unrelated_staged:
            reasons.append(f"Index already has unrelated staged files (refusing to sweep user work): {unrelated_staged}")

    if not changed_files:
        reasons.append("No modified files to commit")

    total_lines = insertions + deletions
    if len(changed_files) > max_files:
        reasons.append(f"Touched {len(changed_files)} files (exceeds safe auto-push limit of {max_files})")
    if total_lines > max_lines:
        reasons.append(f"Changed {total_lines} lines (+{insertions}/-{deletions}, exceeds safe auto-push limit of {max_lines})")

    protected_hits: list[str] = []
    forbidden_ext_hits: list[str] = []
    for fpath in changed_files:
        low = fpath.lower()
        if any(low == p or low.startswith(p) for p in PROTECTED_PATH_PREFIXES):
            protected_hits.append(fpath)
        if any(low.endswith(ext.lower()) for ext in FORBIDDEN_EXTENSIONS):
            forbidden_ext_hits.append(fpath)

    if protected_hits:
        reasons.append(f"Touches protected high-risk path(s): {protected_hits}")
    if forbidden_ext_hits:
        reasons.append(f"Touches forbidden binary/artifact extension(s): {forbidden_ext_hits}")

    hard_block = branch in ("master", "main", "HEAD", "") or bool(forbidden_ext_hits) or not changed_files
    safe_to_push = (len(reasons) == 0)

    return {
        "repo": repo_kind,
        "branch": branch,
        "expected_branch": expected_branch,
        "files_changed": len(changed_files),
        "files": changed_files,
        "insertions": insertions,
        "deletions": deletions,
        "total_lines_changed": total_lines,
        "protected_hits": protected_hits,
        "hard_block": hard_block,
        "safe_to_push": safe_to_push,
        "reasons": reasons,
    }


def _slugify(text: str) -> str:
    slug = re.sub(r"[^a-zA-Z0-9]+", "-", text.lower()).strip("-")
    return (slug[:32] or "autofix").strip("-")


def hold_on_review_branch(
    repo_dir: Path,
    base_branch: str,
    files: list[str],
    message: str,
    slug: str,
) -> dict[str, Any]:
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    hold_branch = f"qa/hold-{stamp}-{_slugify(slug)}"
    create = _git(repo_dir, "checkout", "-b", hold_branch)
    if create.returncode != 0:
        return {"decision": "ERROR", "error": f"Failed creating hold branch {hold_branch}: {create.stderr}"}

    _git(repo_dir, "add", "--", *files, check=True)
    commit = _git(repo_dir, "commit", "-m", message)
    if commit.returncode != 0:
        _git(repo_dir, "checkout", base_branch)
        return {"decision": "ERROR", "error": f"Commit on hold branch failed: {commit.stderr or commit.stdout}"}

    hold_sha = _git(repo_dir, "rev-parse", "--short", "HEAD").stdout.strip()
    _git(repo_dir, "checkout", base_branch, check=True)
    return {
        "decision": "HELD_FOR_HUMAN",
        "hold_branch": hold_branch,
        "sha": hold_sha,
        "restored_branch": base_branch,
    }


def record_in_ledger(
    ledger_path: Path,
    round_num: int,
    entry: dict[str, Any],
    escalated: bool = False,
) -> None:
    if not ledger_path.is_file():
        return
    ledger = json.loads(ledger_path.read_text(encoding="utf-8"))
    if escalated:
        ledger.setdefault("escalated_issues", []).append({"round": round_num, **entry})
    else:
        ledger.setdefault("auto_fixes", []).append({"round": round_num, **entry})
        if entry.get("regression_id"):
            ledger.setdefault("permanent_regressions", []).append({
                "id": entry["regression_id"],
                "added_round": round_num,
                "description": entry.get("fix_summary") or entry.get("title"),
                "fix_commit": entry.get("sha", "local"),
            })
    rounds = ledger.get("rounds", [])
    if rounds and rounds[-1].get("round") == round_num and not escalated:
        rounds[-1]["summary"]["auto_fixed"] = int(rounds[-1]["summary"].get("auto_fixed", 0)) + 1
    ledger_path.write_text(json.dumps(ledger, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", choices=("engine", "scripts"), required=True)
    parser.add_argument("--action", choices=("check", "commit-and-push", "hold"), default="check")
    parser.add_argument("--engine-dir", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--scripts-dir", type=Path, default=Path(__file__).resolve().parents[4] / "ParaEngine" / "ParaWorld")
    parser.add_argument("--ledger", type=Path, default=Path("build/paracraft-qa/qa_ledger.json"))
    parser.add_argument("--round", type=int, default=0)
    parser.add_argument("--files", nargs="*", help="Explicit relative paths belonging to this fix")
    parser.add_argument("--message", type=str, default="fix(qa): resolve regression found during autonomous QA")
    parser.add_argument("--title", type=str, default="")
    parser.add_argument("--root-cause", type=str, default="")
    parser.add_argument("--before-image", type=str, default="")
    parser.add_argument("--after-image", type=str, default="")
    parser.add_argument("--regression-id", type=str, default="")
    parser.add_argument("--max-files", type=int, default=4)
    parser.add_argument("--max-lines", type=int, default=150)
    parser.add_argument("--verified", action="store_true", help="Confirm build + human-replay retest passed")
    args = parser.parse_args()

    repo_dir = args.engine_dir.resolve() if args.repo == "engine" else args.scripts_dir.resolve()
    eval_res = evaluate_worktree_changes(
        repo_dir,
        args.repo,
        max_files=args.max_files,
        max_lines=args.max_lines,
        explicit_files=args.files,
    )

    if args.action == "check":
        print(json.dumps(eval_res, ensure_ascii=False, indent=2))
        sys.exit(0 if eval_res["safe_to_push"] else 1)

    if eval_res["hard_block"]:
        print(json.dumps({"decision": "BLOCKED", **eval_res}, ensure_ascii=False, indent=2))
        sys.exit(2)

    msg = args.message.strip()
    if not msg.startswith("fix(qa):"):
        msg = "fix(qa): " + msg

    # If explicitly asked to hold OR fix exceeds blast-radius / lacks verification -> hold locally
    if args.action == "hold" or (not eval_res["safe_to_push"]) or (not args.verified):
        hold_reasons = list(eval_res["reasons"])
        if not args.verified:
            hold_reasons.append("Missing --verified flag confirming post-fix retest")
        res = hold_on_review_branch(
            repo_dir,
            eval_res["expected_branch"],
            eval_res["files"],
            msg,
            args.title or msg.removeprefix("fix(qa):").strip(),
        )
        res["reasons"] = hold_reasons
        res["stats"] = {
            "files_changed": eval_res["files_changed"],
            "total_lines_changed": eval_res["total_lines_changed"],
        }
        if res.get("decision") == "HELD_FOR_HUMAN":
            record_in_ledger(
                args.ledger.resolve(),
                args.round,
                {
                    "title": args.title or msg,
                    "repo": args.repo,
                    "hold_branch": res["hold_branch"],
                    "sha": res["sha"],
                    "reasons": hold_reasons,
                    "root_cause": args.root_cause,
                    "files": eval_res["files"],
                },
                escalated=True,
            )
        print(json.dumps(res, ensure_ascii=False, indent=2))
        return

    # Safe Auto-Commit, Rebase & Push to origin/<expected_branch>
    target_branch = eval_res["expected_branch"]
    _git(repo_dir, "add", "--", *eval_res["files"], check=True)
    c_proc = _git(repo_dir, "commit", "-m", msg)
    if c_proc.returncode != 0:
        print(json.dumps({"decision": "ERROR", "error": c_proc.stderr or c_proc.stdout}, ensure_ascii=False, indent=2))
        sys.exit(3)

    sha = _git(repo_dir, "rev-parse", "--short", "HEAD").stdout.strip()
    fetch_p = _git(repo_dir, "fetch", "origin", target_branch)
    rebase_p = _git(repo_dir, "rebase", f"origin/{target_branch}")
    if fetch_p.returncode != 0 or rebase_p.returncode != 0:
        _git(repo_dir, "rebase", "--abort")
        hold_branch = f"qa/hold-{datetime.now().strftime('%Y%m%d-%H%M%S')}-rebase"
        _git(repo_dir, "branch", hold_branch, "HEAD")
        _git(repo_dir, "reset", "--hard", f"origin/{target_branch}")
        out = {
            "decision": "HELD_FOR_HUMAN",
            "hold_branch": hold_branch,
            "sha": sha,
            "reasons": ["Remote fetch/rebase conflict; saved commit on local hold branch"],
        }
        record_in_ledger(args.ledger.resolve(), args.round, {"title": args.title or msg, **out}, escalated=True)
        print(json.dumps(out, ensure_ascii=False, indent=2))
        return

    sha = _git(repo_dir, "rev-parse", "--short", "HEAD").stdout.strip()
    push_p = _git(repo_dir, "push", "origin", f"HEAD:{target_branch}")
    if push_p.returncode != 0:
        out = {
            "decision": "COMMITTED_LOCAL_PUSH_FAILED",
            "branch": target_branch,
            "sha": sha,
            "error": (push_p.stderr or push_p.stdout)[-600:],
        }
        print(json.dumps(out, ensure_ascii=False, indent=2))
        sys.exit(4)

    record_in_ledger(
        args.ledger.resolve(),
        args.round,
        {
            "title": args.title or msg,
            "repo": args.repo,
            "branch": target_branch,
            "commit": sha,
            "sha": sha,
            "root_cause": args.root_cause,
            "fix_summary": msg,
            "files": eval_res["files"],
            "lines_changed": eval_res["total_lines_changed"],
            "before_image": args.before_image,
            "after_image": args.after_image,
            "regression_id": args.regression_id,
            "status": "Pushed",
        },
        escalated=False,
    )
    print(json.dumps({
        "decision": "PUSHED",
        "repo": args.repo,
        "branch": target_branch,
        "sha": sha,
        "files": eval_res["files"],
        "total_lines_changed": eval_res["total_lines_changed"],
    }, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
