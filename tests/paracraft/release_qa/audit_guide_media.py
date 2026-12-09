"""Check guide screenshots against the active UI inventory and local CDN receipts."""
import argparse
import hashlib
import json
import re
from pathlib import Path
from urllib.parse import unquote

from ui_surface_inventory import DEFAULT_PARAWORLD_ROOT, scan_paraworld_ui_pages


def audit(root, locale, extra_sources, video_topics=()):
    guide = root / "docs/user-guide"
    tracks = json.loads((guide / "_cdn_manifest.json").read_text())["tracks"]
    media = {item["url"]: item for track in ("common", locale) for item in tracks.get(track, {}).values()}
    sources = set(extra_sources)
    for page in scan_paraworld_ui_pages(root):
        sources.add(page["ui_path"])
        if page["controller_lua"]:
            sources.add(page["controller_lua"])

    required_paths = {(root / source).resolve(): source for source in sources}
    covered, errors, validated = set(), [], set()
    missing_videos = set(video_topics)
    for doc in sorted((guide / locale).rglob("*.md")):
        content = doc.read_text()
        topic = doc.relative_to(guide / locale).as_posix()
        if doc.stem not in ("README", "index") and not re.search(r"!\[[^\]]*\]\([^)]+\)", content):
            errors.append(f"{topic}: topic has no embedded screenshot")
        if re.search(r'<video\b[^>]*\bsrc="[^"]+"', content):
            missing_videos.discard(topic)
        # Keep each screenshot scoped to the source links in its own section.
        for section in re.split(r"(?m)^#{1,6}\s+", content):
            images = re.findall(r"!\[[^\]]*\]\(([^)]+)\)", section)
            videos = re.findall(r'<video\b[^>]*\bsrc="([^"]+)"', section)
            for url in set(images + videos) - validated:
                item = media.get(url, {})
                asset = guide / item.get("local_cache", "")
                if (not item.get("verified") or not asset.is_file()
                        or hashlib.sha1(asset.read_bytes()).hexdigest() != item.get("sha1")):
                    errors.append(f"{doc.relative_to(guide)}: missing verified {locale} media: {url}")
                else:
                    validated.add(url)
            if not any(url in validated and media[url].get("kind") == "image" for url in images):
                continue
            for link in re.findall(r"(?<!!)\[[^\]]+\]\(([^)#]+)(?:#[^)]*)?\)", section):
                if "://" in link:
                    continue
                target = (doc.parent / unquote(link)).resolve()
                if target in required_paths and target.is_file():
                    covered.add(required_paths[target])

    missing = sorted(sources - covered)
    return {"locale": locale, "required_sources": len(sources), "covered": len(sources) - len(missing),
            "verified_media": len(validated), "missing_sources": missing, "missing_videos": sorted(missing_videos), "media_errors": errors}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--paraworld", type=Path, default=DEFAULT_PARAWORLD_ROOT)
    parser.add_argument("--locale", choices=("zh", "en"), default="zh")
    parser.add_argument("--source", action="append", default=[], help="Additional in-use source path relative to ParaWorld")
    parser.add_argument("--require-video", action="append", default=[], help="Workflow topic relative to the locale directory")
    args = parser.parse_args()
    result = audit(args.paraworld.resolve(), args.locale, args.source, args.require_video)
    print(json.dumps(result, ensure_ascii=False, indent=2))
    raise SystemExit(bool(result["missing_sources"] or result["missing_videos"] or result["media_errors"]))
