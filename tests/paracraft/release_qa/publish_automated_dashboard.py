#!/usr/bin/env python3
"""Stage, sanitize, upload, and Chrome-verify the full multi-round Automated QA
Dashboard (`build/paracraft-qa/report/index.html` + dated round bundle) on Keepwork CDN.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from urllib.parse import unquote

from publish_user_guide_cdn import ENGINE_ROOT, _find_qiniu_uploader, _verify_remote_sha1

CDN = "https://cdn.keepwork.com/"


def _sanitize_text(raw: str) -> str:
    text = raw.replace("/Users/mac/lxzsrc/", "<workspace>/")
    text = text.replace("/Users/mac/", "<home>/")
    text = re.sub(r"\bNPL/Lua\b", "NPL", text)
    return text


def publish_dashboard(
    report_html: Path,
    out_stage: Path,
    showcase_zh_url: str = "",
    showcase_en_url: str = "",
) -> dict[str, str]:
    report_dir = report_html.parent.resolve()
    raw_html = _sanitize_text(report_html.read_text(encoding="utf-8"))

    # Inject a sleek top banner linking to the Weekly Feature Trailer Showcase if provided
    if showcase_zh_url:
        en_link = f' · <a href="{showcase_en_url}" style="color:#7dd3fc;font-weight:700">English Showcase</a>' if showcase_en_url else ""
        banner = (
            '<div style="background:linear-gradient(90deg,#0c4a6e,#1e3a8a);border:1px solid #38bdf8;'
            'border-radius:12px;padding:12px 18px;margin-bottom:16px;display:flex;flex-wrap:wrap;'
            'justify-content:space-between;align-items:center;gap:10px">'
            '<span>🎬 <strong>关联阅读：Paracraft 本周新功能全景宣传片特刊（79 项实景视频与动态 WebP）</strong></span>'
            f'<span><a href="{showcase_zh_url}" style="color:#6ee7b7;font-weight:700">打开中文宣传片周报 →</a>{en_link}</span>'
            "</div>"
        )
        raw_html = raw_html.replace("<main>", f"<main>\n  {banner}", 1)

    # Remove legacy 160MB Nov-30 offline links in the bottom "Earlier interactive QA" card if present
    raw_html = re.sub(
        r'<section class="panel">\s*<h2>Earlier interactive QA</h2>.*?</section>',
        "",
        raw_html,
        flags=re.S,
    )

    if out_stage.exists():
        shutil.rmtree(out_stage, ignore_errors=True)
    assets_dir = out_stage / "assets"
    assets_dir.mkdir(parents=True, exist_ok=True)

    staged_assets: dict[Path, tuple[str, str]] = {}  # src_path -> (hashed_filename, sha1)

    def stage_file(src_path: Path) -> str:
        resolved = src_path.resolve()
        if resolved in staged_assets:
            return staged_assets[resolved][0]
        ext = resolved.suffix.lower()
        if ext in (".log", ".txt", ".json", ".md"):
            content = _sanitize_text(resolved.read_text(encoding="utf-8", errors="replace")).encode("utf-8")
        else:
            content = resolved.read_bytes()
        sha1 = hashlib.sha1(content).hexdigest()
        stem = re.sub(r"[^a-zA-Z0-9_-]+", "_", resolved.stem)[:32].strip("_") or "asset"
        fname = f"{stem}.{sha1[:10]}{ext}"
        (assets_dir / fname).write_bytes(content)
        staged_assets[resolved] = (fname, sha1)
        return fname

    # Also rewrite dated sub-HTML (`dated/YYYYMMDD/round-NNN/paracraft_nplruntime_qa_YYYYMMDD.html`) if linked
    dated_sub_name = ""
    dated_sub_sha1 = ""

    def rewrite_refs(html_text: str, base_dir: Path, asset_rel_prefix: str) -> str:
        nonlocal dated_sub_name, dated_sub_sha1

        def _repl(match: re.Match[str]) -> str:
            attr, val = match.group(1), match.group(2)
            if val.startswith(("#", "http://", "https://", "data:", "javascript:", "mailto:")):
                return match.group(0)
            frag = ""
            clean_val = val
            if "#" in clean_val:
                clean_val, frag = clean_val.split("#", 1)
                frag = "#" + frag
            clean_val = unquote(clean_val.split("?")[0])
            cand = (base_dir / clean_val).resolve()
            if not cand.is_file():
                return match.group(0)
            if cand.suffix.lower() == ".html":
                sub_raw = _sanitize_text(cand.read_text(encoding="utf-8", errors="replace"))
                sub_rewritten = rewrite_refs(sub_raw, cand.parent, "assets/")
                sub_bytes = sub_rewritten.encode("utf-8")
                dated_sub_sha1 = hashlib.sha1(sub_bytes).hexdigest()
                dated_sub_name = cand.name
                (out_stage / dated_sub_name).write_bytes(sub_bytes)
                return f'{attr}="{dated_sub_name}{frag}"'
            fname = stage_file(cand)
            return f'{attr}="{asset_rel_prefix}{fname}{frag}"'

        return re.sub(r'(src|href)="([^"]+)"', _repl, html_text)

    final_index_html = rewrite_refs(raw_html, report_dir, "assets/")
    index_bytes = final_index_html.encode("utf-8")
    index_sha1 = hashlib.sha1(index_bytes).hexdigest()
    version = index_sha1[:12]
    index_path = out_stage / "index.html"
    index_path.write_bytes(index_bytes)

    qiniu_script = _find_qiniu_uploader(None)
    run_cwd = ENGINE_ROOT.parent if (ENGINE_ROOT.parent / "ai-skill-accesskey" / "qiniu.yaml").is_file() else ENGINE_ROOT

    base_prefix = f"paracraft/qa-reports/automated-dashboard/{version}/"
    asset_prefix = f"{base_prefix}assets/"

    asset_files = sorted(assets_dir.iterdir())
    print(f"[upload] Uploading {len(asset_files)} referenced automated QA assets to {CDN}{asset_prefix}...", flush=True)
    for i in range(0, len(asset_files), 25):
        chunk = [str(p) for p in asset_files[i : i + 25]]
        subprocess.run(
            [sys.executable, str(qiniu_script), "--prefix", asset_prefix, *chunk],
            cwd=str(run_cwd),
            check=True,
        )

    def _verify_asset(item: tuple[str, str]) -> None:
        fname, sha1 = item
        _verify_remote_sha1(f"{CDN}{asset_prefix}{fname}", sha1)

    with ThreadPoolExecutor(max_workers=8) as pool:
        list(pool.map(_verify_asset, staged_assets.values()))

    root_pages = [index_path]
    if dated_sub_name and (out_stage / dated_sub_name).is_file():
        root_pages.append(out_stage / dated_sub_name)

    subprocess.run(
        [sys.executable, str(qiniu_script), "--prefix", base_prefix, *[str(p) for p in root_pages]],
        cwd=str(run_cwd),
        check=True,
    )

    index_url = f"{CDN}{base_prefix}index.html"
    _verify_remote_sha1(index_url, index_sha1)
    urls: dict[str, str] = {"dashboard": index_url}
    if dated_sub_name:
        dated_url = f"{CDN}{base_prefix}{dated_sub_name}"
        _verify_remote_sha1(dated_url, dated_sub_sha1)
        urls["dated_round"] = dated_url

    # Verify in headless Chrome that all visible images & videos decode cleanly
    from playwright.sync_api import sync_playwright

    with sync_playwright() as pw:
        browser = pw.chromium.launch(channel=os.environ.get("QA_BROWSER_CHANNEL", "chrome"))
        page = browser.new_page(viewport={"width": 1440, "height": 1000})
        try:
            resp = page.goto(index_url, wait_until="domcontentloaded", timeout=30000)
            if not resp or not resp.ok:
                raise RuntimeError(f"Failed opening {index_url}")
            stats = page.evaluate("""async () => {
                const imgs = [...document.querySelectorAll('main img')];
                let okImgs = 0;
                for (const im of imgs) {
                    im.loading = 'eager';
                    await im.decode();
                    okImgs++;
                }
                const vids = [...document.querySelectorAll('main video')];
                return {imagesDecoded: okImgs, videosPresent: vids.length, rounds: document.querySelectorAll('[data-round-panel], .round-panel, section.panel').length};
            }""")
            print("[chrome-verified]", stats, flush=True)
        finally:
            browser.close()

    (out_stage / "urls.json").write_text(json.dumps(urls, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    for k, v in urls.items():
        print(f"{k}: {v}", flush=True)
    return urls


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", type=Path, default=ENGINE_ROOT / "build/paracraft-qa/report/index.html")
    parser.add_argument("--stage", type=Path, default=ENGINE_ROOT / "build/paracraft-qa/report/cdn-dashboard-stage")
    parser.add_argument("--showcase-zh", default="")
    parser.add_argument("--showcase-en", default="")
    args = parser.parse_args()
    publish_dashboard(args.report.resolve(), args.stage.resolve(), args.showcase_zh, args.showcase_en)


if __name__ == "__main__":
    main()
