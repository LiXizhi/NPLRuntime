#!/usr/bin/env python3
"""Stage QA WebP screenshots and MP4/WebM gameplay videos locally (gitignored),
publish content-hashed media files to Keepwork CDN separated by language track
(`zh/` and `en/` under `https://cdn.keepwork.com/paracraft/docs/user-guide/`),
verify public SHA-1 bytes, and auto-update CDN URLs inside `docs/user-guide/{zh,en}/*.md`.

Design Rule:
- Binary screenshots (`.webp`) and videos (`.mp4`, `.webm`) NEVER enter Git
  (`docs/user-guide/_local_media/` and media extensions are gitignored in both
  `paraworld` and `NPLRuntimeUnified`, and blocked by `autofix_guard.py`).
- Local copies stay at `docs/user-guide/_local_media/<lang>/<slug>.{webp,mp4}` so
  future QA rounds can read and visually compare against previous baselines offline.
- Markdown docs in `docs/user-guide/zh/*.md` and `docs/user-guide/en/*.md` embed
  immutable `https://cdn.keepwork.com/paracraft/docs/user-guide/<lang>/<slug>.<sha1[:10]>.{webp,mp4}`
  URLs; `--sync-markdown` rewrites `cdn://<lang>/<slug>` (or `cdn://<slug>` within a
  `<lang>/` folder) and stale `<lang>/<slug>.<oldhash>.{webp,mp4}` links automatically.
"""
from __future__ import annotations

import argparse
from datetime import datetime
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import urllib.request
from PIL import Image


ENGINE_ROOT = Path(__file__).resolve().parents[3]
DEFAULT_PARAWORLD_GUIDE = ENGINE_ROOT.parent / "ParaEngine" / "paraworld" / "docs" / "user-guide"
DEFAULT_ENGINE_GUIDE = ENGINE_ROOT / "docs" / "user-guide"
DEFAULT_CDN_MIRROR_REPO = ENGINE_ROOT.parent / "digitalhuman-resource"
DEFAULT_PREFIX = "paracraft/docs/user-guide/"
DEFAULT_CDN_BASE = "https://cdn.keepwork.com/paracraft/docs/user-guide/"
VIDEO_EXTS = {".mp4", ".webm"}
VALID_LANGS = {"zh", "en", "common"}


def sync_to_cdn_mirror_repo(
    cdn_repo: Path | None,
    base_prefix: str,
    local_media_root: Path,
    tracks: dict[str, dict[str, dict]],
) -> int:
    """Mirror active CDN-hashed files 1:1 into `digitalhuman-resource/<base_prefix><lang>/`
    and prune superseded hash variants so the 1:1 CDN repo stays clean and exact.
    """
    if not cdn_repo or not cdn_repo.is_dir():
        return 0
    mirrored = 0
    prefix_rel = base_prefix.strip("/")
    for lang, lang_items in sorted(tracks.items()):
        if not lang_items:
            continue
        target_dir = cdn_repo / prefix_rel / lang
        target_dir.mkdir(parents=True, exist_ok=True)
        active_files: set[str] = set()
        for slug, entry in sorted(lang_items.items()):
            fname = entry.get("file")
            if not fname:
                continue
            active_files.add(fname)
            src_hashed = local_media_root / lang / "hashed" / fname
            src_stable = local_media_root / lang / f"{slug}{entry.get('ext', '.webp')}"
            src = src_hashed if src_hashed.is_file() else src_stable
            dst = target_dir / fname
            if src.is_file():
                if not dst.is_file() or dst.read_bytes() != src.read_bytes():
                    shutil.copy2(src, dst)
                    mirrored += 1
                entry["cdn_mirror_rel"] = f"{prefix_rel}/{lang}/{fname}"
        # Remove superseded older hashes under this language directory
        for existing in sorted(target_dir.iterdir()):
            if existing.is_file() and existing.name not in active_files:
                existing.unlink()
    return mirrored


def _find_qiniu_uploader(explicit: Path | None = None) -> Path:
    if explicit:
        if not explicit.is_file():
            raise FileNotFoundError(f"Uploader script not found: {explicit}")
        return explicit.resolve()
    candidates = [
        ENGINE_ROOT.parent / "digitalhuman-resource" / ".github" / "skills" / "upload-deploy-cdn-files" / "qiniu_upload_local_files.py",
        Path.home() / "lxzsrc" / "digitalhuman-resource" / ".github" / "skills" / "upload-deploy-cdn-files" / "qiniu_upload_local_files.py",
        Path.cwd() / "qiniu_upload_local_files.py",
    ]
    for cand in candidates:
        if cand.is_file():
            return cand.resolve()
    raise FileNotFoundError(
        "Could not locate qiniu_upload_local_files.py; pass --uploader /path/to/qiniu_upload_local_files.py"
    )


def _verify_remote_sha1(url: str, expected_sha1: str, retries: int = 5) -> None:
    for attempt in range(retries):
        try:
            probe_url = f"{url}?v={time.time_ns()}"
            with urllib.request.urlopen(probe_url, timeout=30) as resp:
                body = resp.read()
            got = hashlib.sha1(body).hexdigest()
            if got == expected_sha1:
                print(f"  [verified] {url} ({len(body)} B, sha1={got[:10]})")
                return
        except Exception:
            pass
        time.sleep(1 + attempt)
    raise RuntimeError(f"Remote SHA-1 verification failed for {url} (expected {expected_sha1[:10]})")


def normalize_lang(raw: str | None) -> str:
    if not raw:
        return "zh"
    low = raw.strip().lower()
    if low in ("zh", "zh-cn", "zh_cn", "cn"):
        return "zh"
    if low in ("en", "en-us", "en_us", "enus"):
        return "en"
    if low == "common":
        return "common"
    raise ValueError(f"Unsupported language track {raw!r}; expected zh, en, or common")


def stage_media(lang: str, slug: str, src_path: Path, local_media_root: Path, quality: int = 86) -> dict:
    if lang not in VALID_LANGS:
        raise ValueError(f"Invalid lang {lang!r}")
    if not re.fullmatch(r"[a-z0-9][a-z0-9_-]*", slug):
        raise ValueError(f"Invalid media slug {slug!r}; use lowercase letters, digits, '-' or '_'")
    if not src_path.is_file():
        raise FileNotFoundError(f"Source media not found: {src_path}")

    lang_dir = local_media_root / lang
    hashed_dir = lang_dir / "hashed"
    hashed_dir.mkdir(parents=True, exist_ok=True)

    ext = src_path.suffix.lower()
    if ext in VIDEO_EXTS:
        media_kind = "video"
        out_ext = ext
        stable_local = lang_dir / f"{slug}{out_ext}"
        if src_path.resolve() != stable_local.resolve():
            shutil.copy2(src_path, stable_local)
        width, height = 0, 0
    else:
        out_ext = ".webp"
        stable_local = lang_dir / f"{slug}{out_ext}"
        with Image.open(src_path) as img:
            width, height = img.size
            is_anim = bool(getattr(img, "is_animated", False) and getattr(img, "n_frames", 1) > 1)
            media_kind = "anim_webp" if is_anim else "image"
            if is_anim and ext == ".webp":
                if src_path.resolve() != stable_local.resolve():
                    shutil.copy2(src_path, stable_local)
            else:
                rgb = img.convert("RGB")
                rgb.save(stable_local, "WEBP", quality=quality, method=4)

    raw_bytes = stable_local.read_bytes()
    sha1 = hashlib.sha1(raw_bytes).hexdigest()
    short_hash = sha1[:10]
    hashed_name = f"{slug}.{short_hash}{out_ext}"
    hashed_path = hashed_dir / hashed_name
    hashed_path.write_bytes(raw_bytes)

    meta = {
        "key": f"{lang}/{slug}",
        "lang": lang,
        "slug": slug,
        "kind": media_kind,
        "ext": out_ext,
        "file": hashed_name,
        "remote_rel": f"{lang}/{hashed_name}",
        "sha1": sha1,
        "bytes": len(raw_bytes),
        "local_cache": f"_local_media/{lang}/{slug}{out_ext}",
        "hashed_local": str(hashed_path),
    }
    if width and height:
        meta["width"] = width
        meta["height"] = height
    return meta


def _infer_md_lang(md_path: Path) -> str | None:
    parts = [p.lower() for p in md_path.parts]
    if "zh" in parts:
        return "zh"
    if "en" in parts:
        return "en"
    return None


def sync_markdown_urls(md_dirs: list[Path], tracks: dict[str, dict[str, dict]]) -> int:
    changed_files = 0
    for md_dir in md_dirs:
        if not md_dir.is_dir():
            continue
        for md_path in sorted(md_dir.rglob("*.md")):
            original = md_path.read_text(encoding="utf-8")
            updated = original
            inferred_lang = _infer_md_lang(md_path)

            # 1) Explicit language placeholders: cdn://zh/<slug> or cdn://en/<slug>
            for lang, lang_items in tracks.items():
                for slug, meta in lang_items.items():
                    url = meta.get("url")
                    ext = meta.get("ext", ".webp")
                    if not url:
                        continue
                    updated = updated.replace(f"cdn://{lang}/{slug}{ext}", url)
                    updated = updated.replace(f"cdn://{lang}/{slug}", url)
                    pattern = re.compile(
                        r"https?://cdn\.keepwork\.com/[A-Za-z0-9_./-]*/"
                        + re.escape(lang)
                        + r"/"
                        + re.escape(slug)
                        + r"\.[0-9a-f]{8,40}"
                        + re.escape(ext)
                    )
                    updated = pattern.sub(url, updated)

            # 2) Folder-scoped shorthand (`cdn://<slug>` inside `zh/*.md` or `en/*.md`)
            if inferred_lang and inferred_lang in tracks:
                for slug, meta in tracks[inferred_lang].items():
                    url = meta.get("url")
                    ext = meta.get("ext", ".webp")
                    if not url:
                        continue
                    updated = updated.replace(f"cdn://{slug}{ext}", url)
                    updated = updated.replace(f"cdn://{slug}", url)

            if updated != original:
                md_path.write_text(updated, encoding="utf-8")
                changed_files += 1
    return changed_files


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--guide-dir", type=Path, default=DEFAULT_PARAWORLD_GUIDE)
    parser.add_argument("--extra-md-dir", type=Path, action="append", default=[DEFAULT_ENGINE_GUIDE])
    parser.add_argument("--lang", default="zh", help="Default language track for unprefixed --stage SLUG=PATH (zh or en)")
    parser.add_argument("--stage", action="append", default=[], metavar="[LANG/]SLUG=PATH",
                        help="Stage image (.webp) or video (.mp4/.webm) under zh/ or en/ track (repeatable)")
    parser.add_argument("--prefix", default=DEFAULT_PREFIX)
    parser.add_argument("--cdn-base", default=DEFAULT_CDN_BASE)
    parser.add_argument("--cdn-repo", type=Path, default=DEFAULT_CDN_MIRROR_REPO,
                        help="1:1 Keepwork CDN mirror repo (default: ../digitalhuman-resource if present)")
    parser.add_argument("--no-cdn-repo", action="store_true", help="Skip mirroring into digitalhuman-resource")
    parser.add_argument("--sync-mirror", action="store_true",
                        help="Sync all manifest-tracked media into digitalhuman-resource/<prefix>")
    parser.add_argument("--uploader", type=Path, default=None)
    parser.add_argument("--round", type=int, default=None, help="QA round number recording this update")
    parser.add_argument("--verify-only", action="store_true")
    parser.add_argument("--no-upload", action="store_true", help="Stage locally without uploading to CDN")
    parser.add_argument("--sync-markdown", action="store_true", help="Rewrite cdn:// placeholders and stale hashes in *.md")
    args = parser.parse_args()

    default_lang = normalize_lang(args.lang)
    guide_dir = args.guide_dir.resolve()
    guide_dir.mkdir(parents=True, exist_ok=True)
    local_media_root = guide_dir / "_local_media"
    manifest_path = guide_dir / "_cdn_manifest.json"

    base_url = args.cdn_base.rstrip("/") + "/"
    base_prefix = args.prefix.strip("/") + "/"

    manifest: dict = {"schema_version": 2, "base": base_url, "tracks": {"zh": {}, "en": {}}}
    if manifest_path.is_file():
        loaded = json.loads(manifest_path.read_text(encoding="utf-8"))
        if isinstance(loaded, dict) and isinstance(loaded.get("tracks"), dict):
            manifest.update(loaded)
            manifest["tracks"].setdefault("zh", {})
            manifest["tracks"].setdefault("en", {})

    tracks: dict[str, dict[str, dict]] = manifest["tracks"]
    uploads_by_lang: dict[str, list[tuple[str, Path, dict]]] = {}

    for spec in args.stage:
        if "=" not in spec:
            raise ValueError(f"--stage expects [LANG/]SLUG=PATH, got {spec!r}")
        lhs, raw_p = spec.split("=", 1)
        lhs = lhs.strip()
        if "/" in lhs:
            raw_lang, slug = lhs.split("/", 1)
            lang = normalize_lang(raw_lang)
        else:
            lang, slug = default_lang, lhs
        slug = slug.strip()
        src = Path(raw_p.strip()).expanduser().resolve()

        staged = stage_media(lang, slug, src, local_media_root)
        tracks.setdefault(lang, {})
        prev = tracks[lang].get(slug, {})
        cdn_url = f"{base_url}{staged['remote_rel']}"
        need_upload = (prev.get("sha1") != staged["sha1"]) or (not prev.get("verified")) or (prev.get("url") != cdn_url)
        entry = {
            "url": cdn_url,
            "kind": staged["kind"],
            "file": staged["file"],
            "sha1": staged["sha1"],
            "bytes": staged["bytes"],
            "ext": staged["ext"],
            "local_cache": staged["local_cache"],
            "updated_at": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
            "updated_round": args.round if args.round is not None else prev.get("updated_round"),
            "verified": bool(prev.get("verified") and not need_upload),
        }
        if "width" in staged:
            entry["width"] = staged["width"]
            entry["height"] = staged["height"]
        tracks[lang][slug] = entry
        if need_upload:
            uploads_by_lang.setdefault(lang, []).append((slug, Path(staged["hashed_local"]), entry))

    cdn_repo = None if args.no_cdn_repo else (args.cdn_repo.resolve() if args.cdn_repo and args.cdn_repo.is_dir() else None)
    mirrored_cnt = 0
    if cdn_repo and (uploads_by_lang or args.sync_mirror or args.stage):
        mirrored_cnt = sync_to_cdn_mirror_repo(cdn_repo, base_prefix, local_media_root, tracks)
        if mirrored_cnt:
            print(f"[cdn-mirror] Synced {mirrored_cnt} file(s) into {cdn_repo / base_prefix.strip('/')}")

    total_uploaded = 0
    if not args.verify_only and not args.no_upload and uploads_by_lang:
        uploader = _find_qiniu_uploader(args.uploader)
        run_cwd = ENGINE_ROOT.parent if (ENGINE_ROOT.parent / "ai-skill-accesskey" / "qiniu.yaml").is_file() else ENGINE_ROOT
        for lang, batch in sorted(uploads_by_lang.items()):
            lang_prefix = f"{base_prefix}{lang}/"
            upload_paths: list[str] = []
            for _, staged_path, entry in batch:
                mirror_cand = (cdn_repo / entry["cdn_mirror_rel"]) if (cdn_repo and entry.get("cdn_mirror_rel")) else None
                upload_paths.append(str(mirror_cand if (mirror_cand and mirror_cand.is_file()) else staged_path))
            cmd = [sys.executable, str(uploader), "--prefix", lang_prefix] + upload_paths
            subprocess.run(cmd, cwd=str(run_cwd), check=True)
            for _, _, entry in batch:
                _verify_remote_sha1(entry["url"], entry["sha1"])
                entry["verified"] = True
                total_uploaded += 1

    if args.verify_only:
        for lang, lang_items in sorted(tracks.items()):
            for slug, entry in sorted(lang_items.items()):
                _verify_remote_sha1(entry["url"], entry["sha1"])
                entry["verified"] = True

    manifest["base"] = base_url
    manifest["schema_version"] = 2
    manifest_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    if args.sync_markdown:
        md_dirs = [guide_dir, *[p.resolve() for p in args.extra_md_dir]]
        rewritten = sync_markdown_urls(md_dirs, tracks)
        print(f"[sync-markdown] Updated {rewritten} Markdown file(s).")

    zh_cnt = len(tracks.get("zh", {}))
    en_cnt = len(tracks.get("en", {}))
    print(
        f"[user-guide-cdn] Manifest saved: {manifest_path} "
        f"(zh={zh_cnt}, en={en_cnt}, uploaded={total_uploaded})."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
