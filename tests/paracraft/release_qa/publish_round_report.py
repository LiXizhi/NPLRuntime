#!/usr/bin/env python3
"""Render and publish the bilingual Unified Paracraft Weekly Showcase & QA Report.

Supports both:
1. Daily QA rounds (`round`, `title`, `overview`, `fixes`, `media` array), and
2. Weekly Feature Showcase × QA Special Editions (`hero_media`, `kpis`,
   `share_summary`, `features` chapters with trailer MP4s / animated WebPs /
   multi-state storyboards, `qa_fixes_list`, `qa_gates`, plus `media` gallery).

Every referenced capture is deduplicated by SHA-1 and verified on Keepwork CDN
(`https://cdn.keepwork.com/`). Zero external overseas fonts/CDNs are used so the
published pages open instantaneously across Mainland China and developer circles.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
from html import escape
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from typing import Any
import uuid

from PIL import Image

from publish_user_guide_cdn import ENGINE_ROOT, _find_qiniu_uploader, _verify_remote_sha1

CDN = "https://cdn.keepwork.com/"
DINGTALK_CONFIG = ENGINE_ROOT / "build/paracraft-qa/dingtalk-groups.json"
GROUPS = {
    "changes": ("最新代码修改与新特性实拍", "Latest code changes & new features"),
    "retested": ("本轮全量复测实机画面", "Retested workflows this round"),
    "reference": ("存量核心模块基准参考", "Baseline captures for reference"),
}


def prepare_reader_report(record: dict[str, Any], round_dir: Path) -> Path:
    """Seed the editorial handoff from actual suite counts after a native run."""
    path = round_dir / "reader.json"
    if path.exists():
        return path
    day = record["timestamp"][:10]
    number = record["round"]
    counts = record["summary"]
    passed, failed, review = counts["pass"], counts["fail"], counts["review"]
    data = {
        "round": f"{day}-round-{number:03}",
        "title": {
            "zh": f"Paracraft 第 {number} 轮实机 QA 与特性报告 · {day}",
            "en": f"Paracraft QA & Feature Report · Round {number} · {day}",
        },
        "overview": {
            "zh": f"本轮共执行 {passed} 组测试通过，{failed} 组失败，{review} 组待复核。",
            "en": f"{passed} suites passed, {failed} failed and {review} require review.",
        },
        "fixes": {"zh": "", "en": ""},
        "features": [],
        "media": [],
    }
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return path


def upload_report_media_batch(
    round_key: str,
    staged_specs: dict[str, Path],
    staging_dir: Path,
    uploader: Path | None = None,
) -> dict[str, dict[str, Any]]:
    """Hash, upload, and SHA-1-verify trailer MP4s, animated WebPs, and stills for a report."""
    if not re.fullmatch(r"[a-zA-Z0-9_-]+", round_key):
        raise ValueError(f"Invalid round key: {round_key!r}")
    staging_dir = staging_dir.resolve()
    staging_dir.mkdir(parents=True, exist_ok=True)
    prefix = f"paracraft/qa-reports/{round_key}/media/"
    upload_paths: list[Path] = []
    manifest: dict[str, dict[str, Any]] = {}

    for slug, src in sorted(staged_specs.items()):
        if not re.fullmatch(r"[a-z0-9][a-z0-9_-]*", slug):
            raise ValueError(f"Invalid slug {slug!r}")
        if not src.is_file():
            raise FileNotFoundError(f"Missing media file for {slug}: {src}")
        ext = src.suffix.lower()
        if ext not in (".webp", ".mp4", ".webm", ".png", ".jpg"):
            raise ValueError(f"Unsupported media extension: {src}")
        kind = "video" if ext in (".mp4", ".webm") else "image"
        if ext == ".webp":
            with Image.open(src) as im:
                if getattr(im, "is_animated", False) and getattr(im, "n_frames", 1) > 1:
                    kind = "anim_webp"
        raw = src.read_bytes()
        sha1 = hashlib.sha1(raw).hexdigest()
        hashed_name = f"{slug}.{sha1[:10]}{ext}"
        dst = staging_dir / hashed_name
        if not dst.is_file() or dst.read_bytes() != raw:
            shutil.copy2(src, dst)
        url = f"{CDN}{prefix}{hashed_name}"
        upload_paths.append(dst)
        manifest[slug] = {
            "slug": slug,
            "url": url,
            "sha1": sha1,
            "bytes": len(raw),
            "kind": kind,
            "ext": ext,
            "local_file": str(dst),
        }

    if upload_paths:
        qiniu_script = _find_qiniu_uploader(uploader)
        run_cwd = ENGINE_ROOT.parent if (ENGINE_ROOT.parent / "ai-skill-accesskey" / "qiniu.yaml").is_file() else ENGINE_ROOT
        # Upload in chunks of 25 so CLI command line stays concise and reliable
        for i in range(0, len(upload_paths), 25):
            chunk = [str(p) for p in upload_paths[i : i + 25]]
            subprocess.run(
                [sys.executable, str(qiniu_script), "--prefix", prefix, *chunk],
                cwd=str(run_cwd),
                check=True,
            )
        with ThreadPoolExecutor(max_workers=6) as pool:
            list(pool.map(lambda m: _verify_remote_sha1(m["url"], m["sha1"]), manifest.values()))
    return manifest


def _loc(entry: dict[str, Any], field: str, lang: str, required: bool = True) -> str:
    raw_obj = entry.get(field)
    if isinstance(raw_obj, dict):
        val = str(raw_obj.get(lang) or raw_obj.get("zh") or raw_obj.get("en") or "").strip()
    elif isinstance(raw_obj, str):
        val = raw_obj.strip()
    else:
        val = ""
    if required and not val:
        raise ValueError(f"Missing {lang} {field}")
    return escape(val)


def _infer_kind(row: dict[str, Any]) -> str:
    explicit = str(row.get("kind") or "").strip().lower()
    if explicit in ("video", "anim_webp", "image"):
        return explicit
    url = str(row.get("url") or "").lower()
    if url.endswith((".mp4", ".webm")):
        return "video"
    return "image"


def _validate_and_collect_all_media(data: dict[str, Any]) -> list[dict[str, Any]]:
    """Collect and deduplicate all unique media exhibits across hero, features, and gallery."""
    all_rows: list[dict[str, Any]] = []

    hero = data.get("hero_media")
    if isinstance(hero, dict) and hero.get("url"):
        h_copy = dict(hero)
        h_copy.setdefault("group", "changes")
        all_rows.append(h_copy)

    for feat in data.get("features", []):
        feat_sources = feat.get("sources") or []
        default_src = ", ".join(feat_sources[:2]) if feat_sources else feat.get("source", "")
        for lead in feat.get("lead_media", []):
            l_copy = dict(lead)
            l_copy.setdefault("group", "changes")
            if default_src and not l_copy.get("source"):
                l_copy["source"] = default_src
            all_rows.append(l_copy)
        for item in feat.get("gallery", []):
            g_copy = dict(item)
            g_copy.setdefault("group", "changes")
            if default_src and not g_copy.get("source"):
                g_copy["source"] = default_src
            all_rows.append(g_copy)

    for row in data.get("media", []):
        all_rows.append(dict(row))

    digests: set[str] = set()
    urls: set[str] = set()
    for row in all_rows:
        url = str(row.get("url") or "")
        grp = str(row.get("group") or "retested")
        sha1 = str(row.get("sha1") or "")
        if (
            grp not in GROUPS
            or not url.startswith(CDN)
            or not url.endswith((".webp", ".jpg", ".png", ".mp4", ".webm"))
            or not re.fullmatch(r"[a-f0-9]{40}", sha1)
        ):
            raise ValueError(f"Invalid evidence entry: {url!r} (group={grp!r}, sha1={sha1!r})")
        if grp == "changes" and not str(row.get("source") or "").strip():
            raise ValueError(f"Identify the changed source file for {url}")
        if sha1 in digests or url in urls:
            raise ValueError(f"Duplicate evidence detected (must be unique SHA-1 & URL): {url}")
        digests.add(sha1)
        urls.add(url)

    if len(digests) < 50:
        raise ValueError(f"Each edition needs at least 50 distinct captures; found {len(digests)}")
    if all(str(r.get("group")) == "reference" for r in all_rows):
        raise ValueError("Include evidence from this round")
    return all_rows


def _render_media_card(
    row: dict[str, Any],
    lang: str,
    *,
    autoplay_video: bool = False,
    featured: bool = False,
) -> str:
    zh = lang == "zh"
    url = escape(row["url"], quote=True)
    caption = _loc(row, "caption", lang)
    kind = _infer_kind(row)
    badge_txt = _loc(row, "badge", lang, required=False)
    source = escape(str(row.get("source") or ""))
    grp = escape(str(row.get("group") or "retested"))
    is_motion = kind in ("video", "anim_webp")
    filter_tags = f"{grp} {'motion' if is_motion else 'still'} {'comparison' if row.get('comparison') else ''}".strip()

    if kind == "video":
        type_pill = f'<span class="m-pill video">{"🎬 实机短片 MP4" if zh else "🎬 Trailer MP4"}</span>'
        auto_attrs = "autoplay muted loop " if autoplay_video else ""
        media_html = (
            f'<div class="m-stage video-stage">'
            f'<video {auto_attrs}controls playsinline preload="metadata" aria-label="{caption}" src="{url}"></video>'
            f"{type_pill}</div>"
        )
    elif kind == "anim_webp":
        type_pill = f'<span class="m-pill anim">{"✨ 动态宣传片 WebP" if zh else "✨ Animated WebP"}</span>'
        media_html = (
            f'<div class="m-stage anim-stage" data-lightbox-src="{url}" data-lightbox-kind="image" data-lightbox-cap="{caption}">'
            f'<img loading="lazy" alt="{caption}" src="{url}">'
            f"{type_pill}</div>"
        )
    else:
        type_pill = (
            f'<span class="m-pill comp">{"⚡ 同屏对比" if zh else "⚡ Split Compare"}</span>'
            if row.get("comparison")
            else (f'<span class="m-pill badge">{badge_txt}</span>' if badge_txt else "")
        )
        media_html = (
            f'<div class="m-stage img-stage" data-lightbox-src="{url}" data-lightbox-kind="image" data-lightbox-cap="{caption}">'
            f'<img loading="lazy" alt="{caption}" src="{url}">'
            f"{type_pill}</div>"
        )

    src_html = f'<code class="src-tag">{source}</code>' if source else ""
    cls = "exhibit-card featured-card" if featured else "exhibit-card"
    return (
        f'<figure class="{cls}" data-tags="{filter_tags}">'
        f"{media_html}"
        f"<figcaption><p>{caption}</p>{src_html}</figcaption>"
        f"</figure>"
    )


STYLE = """
:root{
  --bg:#070b14; --bg-elev:#0f172a; --card:#131d31; --card-hi:#182640;
  --line:#23324d; --line-hi:#38bdf8; --ink:#f8fafc; --sub:#cbd5e1; --muted:#94a3b8;
  --cyan:#38bdf8; --emerald:#10b981; --amber:#f59e0b; --violet:#a855f7; --rose:#f43f5e;
  --sans:"PingFang SC","Hiragino Sans GB","Microsoft YaHei","Noto Sans SC",system-ui,-apple-system,sans-serif;
  --mono:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;
}
*{box-sizing:border-box}
html{scroll-behavior:smooth}
section[id],.feature-block[id]{scroll-margin-top:116px}
body{margin:0;background:radial-gradient(1200px 600px at 50% -120px,#172554 0%,#070b14 62%);color:var(--ink);font:16px/1.65 var(--sans);-webkit-font-smoothing:antialiased}
a{color:var(--cyan);text-decoration:none}a:hover{text-decoration:underline}
.wrap{max-width:1360px;margin:0 auto;padding:20px clamp(14px,3vw,36px) 80px}
.topbar{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:12px;padding:10px 0 18px;border-bottom:1px solid rgba(148,163,184,.15);margin-bottom:22px}
.brand{display:flex;align-items:center;gap:10px;font-weight:700;font-size:.95rem;color:var(--sub)}
.brand-dot{width:10px;height:10px;border-radius:99px;background:linear-gradient(135deg,var(--cyan),var(--emerald));box-shadow:0 0 12px var(--cyan)}
.top-actions{display:flex;flex-wrap:wrap;gap:10px;align-items:center}
.btn{display:inline-flex;align-items:center;gap:6px;padding:7px 14px;border-radius:999px;border:1px solid var(--line);background:rgba(15,23,42,.85);color:var(--ink);font:600 .86rem/1.2 var(--sans);cursor:pointer;transition:.18s}
.btn:hover{border-color:var(--cyan);background:#162544;text-decoration:none}
.btn.primary{background:linear-gradient(135deg,#0284c7,#0ea5e9);border-color:#7dd3fc;color:#fff}
.hero{background:linear-gradient(145deg,rgba(15,23,42,.95) 0%,rgba(23,37,84,.82) 55%,rgba(12,74,110,.72) 100%);border:1px solid rgba(56,189,248,.32);border-radius:22px;padding:clamp(20px,3.2vw,36px);box-shadow:0 24px 60px rgba(0,0,0,.45);margin-bottom:24px}
.eyebrow{display:inline-flex;align-items:center;gap:8px;padding:4px 12px;border-radius:999px;background:rgba(56,189,248,.14);border:1px solid rgba(56,189,248,.4);color:#7dd3fc;font-size:.82rem;font-weight:700;letter-spacing:.03em;margin-bottom:12px}
.hero h1{margin:0 0 10px;font-size:clamp(1.75rem,3.6vw,2.75rem);line-height:1.18;letter-spacing:-.02em}
.hero-lead{margin:0 0 20px;color:var(--sub);font-size:1.04rem;max-width:980px}
.hero-stage{margin:18px 0 22px;border-radius:16px;overflow:hidden;border:1px solid rgba(125,211,252,.35);background:#020617;box-shadow:0 16px 40px rgba(0,0,0,.5)}
.hero-stage video,.hero-stage img{display:block;width:100%;max-height:620px;object-fit:contain;background:#020617}
.hero-cap{padding:12px 18px;background:rgba(9,14,26,.92);display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:10px;font-size:.9rem;color:var(--sub)}
.kpi-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(165px,1fr));gap:12px;margin-top:16px}
.kpi{background:rgba(7,11,20,.62);border:1px solid rgba(148,163,184,.2);border-radius:14px;padding:14px 16px}
.kpi dt{font-size:.78rem;color:var(--muted);text-transform:uppercase;letter-spacing:.04em}
.kpi dd{margin:4px 0 2px;font-size:1.68rem;font-weight:800;color:#fff}
.kpi small{color:#7dd3fc;font-size:.78rem}
.sticky-nav{position:sticky;top:0;z-index:30;background:rgba(7,11,20,.88);backdrop-filter:blur(14px);border-bottom:1px solid var(--line);padding:10px 0;margin:0 0 28px}
.nav-row{display:flex;flex-wrap:wrap;gap:8px;align-items:center;justify-content:space-between}
.jump-links,.filter-bar{display:flex;flex-wrap:wrap;gap:7px;align-items:center}
.chip{padding:5px 12px;border-radius:999px;background:var(--card);border:1px solid var(--line);color:var(--sub);font-size:.83rem;font-weight:600;cursor:pointer;transition:.15s}
.chip:hover,.chip.active{background:#0284c7;border-color:#7dd3fc;color:#fff;text-decoration:none}
.sec-head{margin:36px 0 18px;display:flex;flex-wrap:wrap;justify-content:space-between;align-items:flex-end;gap:12px;border-bottom:1px solid var(--line);padding-bottom:12px}
.sec-head h2{margin:0;font-size:clamp(1.35rem,2.4vw,1.85rem);line-height:1.25}
.sec-head p{margin:4px 0 0;color:var(--muted);font-size:.94rem}
.feature-block{background:linear-gradient(180deg,rgba(19,29,49,.95),rgba(13,20,36,.95));border:1px solid var(--line);border-radius:20px;padding:clamp(18px,2.6vw,30px);margin-bottom:28px;box-shadow:0 14px 36px rgba(0,0,0,.32)}
.feat-top{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:flex-start;gap:14px;margin-bottom:14px}
.feat-num{display:inline-flex;align-items:center;gap:8px;font-size:.8rem;font-weight:800;padding:4px 11px;border-radius:999px;background:rgba(56,189,248,.14);color:#7dd3fc;border:1px solid rgba(56,189,248,.35)}
.feat-verdict{padding:4px 12px;border-radius:999px;font-size:.8rem;font-weight:700;background:rgba(16,185,129,.16);color:#6ee7b7;border:1px solid rgba(16,185,129,.4)}
.feature-block h3{margin:8px 0 8px;font-size:clamp(1.25rem,2.1vw,1.62rem)}
.feat-summary{margin:0 0 14px;color:var(--sub);font-size:.98rem}
.meta-pills{display:flex;flex-wrap:wrap;gap:8px;margin-bottom:16px}
.meta-pill{background:rgba(7,11,20,.65);border:1px solid rgba(148,163,184,.22);border-radius:8px;padding:4px 10px;font:500 .8rem/1.4 var(--mono);color:#bae6fd}
.beats-bar{display:flex;flex-wrap:wrap;gap:8px;margin:0 0 16px}
.beat-step{background:rgba(56,189,248,.09);border:1px solid rgba(56,189,248,.24);border-radius:8px;padding:5px 11px;font-size:.83rem;color:#e0f2fe}
.lead-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,460px),1fr));gap:16px;margin-bottom:16px}
.story-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,300px),1fr));gap:14px}
.gallery-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,320px),1fr));gap:16px}
.exhibit-card{margin:0;background:var(--card);border:1px solid var(--line);border-radius:14px;overflow:hidden;display:flex;flex-direction:column;transition:transform .18s,border-color .18s}
.exhibit-card:hover{transform:translateY(-2px);border-color:rgba(56,189,248,.55)}
.featured-card{border-color:rgba(56,189,248,.38);background:var(--card-hi)}
.m-stage{position:relative;background:#020617;aspect-ratio:16/9;overflow:hidden}
.m-stage img,.m-stage video{display:block;width:100%;height:100%;object-fit:contain;background:#020617}
.img-stage,.anim-stage{cursor:zoom-in}
.m-pill{position:absolute;top:10px;right:10px;padding:3px 10px;border-radius:999px;font-size:.74rem;font-weight:700;backdrop-filter:blur(8px);pointer-events:none}
.m-pill.video{background:rgba(2,132,199,.88);color:#fff;border:1px solid rgba(186,230,253,.5)}
.m-pill.anim{background:rgba(16,185,129,.88);color:#022c22;border:1px solid rgba(167,243,208,.6)}
.m-pill.comp{background:rgba(245,158,11,.9);color:#1e1b4b}
.m-pill.badge{background:rgba(15,23,42,.85);color:#7dd3fc;border:1px solid rgba(56,189,248,.45)}
figcaption{padding:12px 14px 14px;display:flex;flex-direction:column;gap:6px;flex:1}
figcaption p{margin:0;font-size:.92rem;color:var(--ink);line-height:1.5}
.src-tag{display:inline-block;font:500 .75rem/1.4 var(--mono);color:var(--muted);background:rgba(7,11,20,.55);padding:2px 7px;border-radius:5px;overflow-wrap:anywhere}
.panel-box{background:var(--bg-elev);border:1px solid var(--line);border-radius:18px;padding:22px;margin-bottom:24px}
.fix-table{width:100%;border-collapse:collapse;font-size:.9rem}
.fix-table th,.fix-table td{text-align:left;padding:10px 12px;border-bottom:1px solid var(--line);vertical-align:top}
.fix-table th{color:var(--muted);font-weight:600;font-size:.82rem;text-transform:uppercase}
.status-ok{display:inline-block;padding:2px 9px;border-radius:999px;background:rgba(16,185,129,.16);color:#6ee7b7;font-size:.78rem;font-weight:700}
.status-open{display:inline-block;padding:2px 9px;border-radius:999px;background:rgba(245,158,11,.16);color:#fde68a;font-size:.78rem;font-weight:700}
.share-drawer{background:rgba(15,23,42,.9);border:1px dashed rgba(56,189,248,.45);border-radius:14px;padding:14px 18px;margin-top:16px}
.share-drawer pre{margin:8px 0 0;white-space:pre-wrap;word-break:break-word;font:400 .88rem/1.6 var(--sans);color:#e2e8f0}
dialog#lightbox{max-width:95vw;width:min(1320px,95vw);background:#090f1d;color:#fff;border:1px solid #334155;border-radius:16px;padding:14px;box-shadow:0 30px 90px rgba(0,0,0,.85)}
dialog#lightbox::backdrop{background:rgba(2,6,23,.88);backdrop-filter:blur(6px)}
.lb-head{display:flex;justify-content:space-between;align-items:center;gap:12px;margin-bottom:10px;font-size:.92rem;color:var(--sub)}
.lb-body img{display:block;width:100%;max-height:82vh;object-fit:contain;background:#020617;border-radius:10px}
.toast{position:fixed;bottom:24px;right:24px;background:#10b981;color:#022c22;font-weight:700;padding:10px 18px;border-radius:999px;box-shadow:0 10px 30px rgba(0,0,0,.45);opacity:0;pointer-events:none;transition:opacity .22s;z-index:90}
.toast.show{opacity:1}
.hidden{display:none!important}
"""

SCRIPT = """
(function(){
  const cards = Array.from(document.querySelectorAll('.exhibit-card'));
  const filterBtns = Array.from(document.querySelectorAll('[data-filter]'));
  filterBtns.forEach(btn => {
    btn.addEventListener('click', () => {
      const f = btn.getAttribute('data-filter');
      filterBtns.forEach(b => b.classList.toggle('active', b === btn));
      cards.forEach(c => {
        const tags = (c.getAttribute('data-tags') || '').split(/\\s+/);
        c.classList.toggle('hidden', f !== 'all' && !tags.includes(f));
      });
    });
  });

  const lb = document.getElementById('lightbox');
  const lbImg = document.getElementById('lb-img');
  const lbCap = document.getElementById('lb-cap');
  const zoomables = Array.from(document.querySelectorAll('[data-lightbox-src]'));
  let curIdx = -1;
  function openAt(idx){
    if (!lb || idx < 0 || idx >= zoomables.length) return;
    curIdx = idx;
    const el = zoomables[idx];
    lbImg.src = el.getAttribute('data-lightbox-src');
    lbCap.textContent = (idx + 1) + ' / ' + zoomables.length + ' · ' + (el.getAttribute('data-lightbox-cap') || '');
    if (!lb.open) lb.showModal();
  }
  zoomables.forEach((el, idx) => el.addEventListener('click', () => openAt(idx)));
  document.getElementById('lb-close')?.addEventListener('click', () => lb.close());
  document.getElementById('lb-prev')?.addEventListener('click', () => openAt((curIdx - 1 + zoomables.length) % zoomables.length));
  document.getElementById('lb-next')?.addEventListener('click', () => openAt((curIdx + 1) % zoomables.length));
  lb?.addEventListener('click', (e) => { if (e.target === lb) lb.close(); });
  document.addEventListener('keydown', (e) => {
    if (!lb || !lb.open) return;
    if (e.key === 'ArrowLeft') openAt((curIdx - 1 + zoomables.length) % zoomables.length);
    if (e.key === 'ArrowRight') openAt((curIdx + 1) % zoomables.length);
  });

  const copyBtn = document.getElementById('copy-share');
  const shareTextEl = document.getElementById('share-text');
  const toast = document.getElementById('toast');
  copyBtn?.addEventListener('click', async () => {
    const raw = (shareTextEl ? shareTextEl.textContent : document.title) + '\\n' + window.location.href;
    try {
      await navigator.clipboard.writeText(raw.trim());
      if (toast) {
        toast.classList.add('show');
        setTimeout(() => toast.classList.remove('show'), 2200);
      }
    } catch (_) {}
  });
})();
"""


def render(data: dict[str, Any], lang: str) -> str:
    zh = lang == "zh"
    all_rows = _validate_and_collect_all_media(data)
    total_distinct = len(all_rows)
    motion_cnt = sum(1 for r in all_rows if _infer_kind(r) in ("video", "anim_webp"))
    video_cnt = sum(1 for r in all_rows if _infer_kind(r) == "video")
    anim_webp_cnt = sum(1 for r in all_rows if _infer_kind(r) == "anim_webp")

    title = _loc(data, "title", lang)
    overview = _loc(data, "overview", lang)
    fixes_prose = _loc(data, "fixes", lang)
    eyebrow = _loc(data, "eyebrow", lang, required=False) or (
        "Paracraft 研发周报 × 实机 QA 联合特刊" if zh else "Paracraft Weekly Showcase × Release QA"
    )
    other = "en" if zh else "zh"

    # Hero master showreel
    hero_html = ""
    hero = data.get("hero_media")
    if isinstance(hero, dict) and hero.get("url"):
        h_url = escape(hero["url"], quote=True)
        h_cap = _loc(hero, "caption", lang)
        h_src = escape(str(hero.get("source") or ""))
        if _infer_kind(hero) == "video":
            stage_inner = f'<video autoplay muted loop controls playsinline preload="metadata" src="{h_url}" aria-label="{h_cap}"></video>'
        else:
            stage_inner = f'<img src="{h_url}" alt="{h_cap}">'
        hero_html = (
            f'<div class="hero-stage">{stage_inner}'
            f'<div class="hero-cap"><span>🎬 {h_cap}</span><code>{h_src}</code></div></div>'
        )

    # KPI cards
    kpis_spec = data.get("kpis")
    if isinstance(kpis_spec, list) and kpis_spec:
        kpi_cards = "".join(
            f'<div class="kpi"><dt>{_loc(k, "label", lang)}</dt>'
            f'<dd>{escape(str(k.get("value", "")))}</dd>'
            f'<small>{_loc(k, "note", lang, required=False)}</small></div>'
            for k in kpis_spec
        )
    else:
        kpi_cards = (
            f'<div class="kpi"><dt>{"不重复实机展品" if zh else "Distinct Captures"}</dt><dd>{total_distinct}</dd>'
            f'<small>{"SHA-1 严格去重校验" if zh else "SHA-1 deduplicated"}</small></div>'
            f'<div class="kpi"><dt>{"宣传短片 & 动图" if zh else "Videos & Anim WebP"}</dt><dd>{motion_cnt}</dd>'
            f'<small>{video_cnt} MP4 · {anim_webp_cnt} WebP</small></div>'
            f'<div class="kpi"><dt>{"新功能专题" if zh else "Feature Chapters"}</dt><dd>{len(data.get("features", []))}</dd>'
            f'<small>{"实景舞台实拍" if zh else "Scenic live captures"}</small></div>'
        )

    # Shareable circle summary drawer
    share_summary = _loc(data, "share_summary", lang, required=False)
    share_drawer_html = ""
    if share_summary:
        share_drawer_html = (
            f'<details class="share-drawer"><summary style="cursor:pointer;font-weight:700;color:#7dd3fc">'
            f'{"📣 展开可一键转发至开发者圈子 / 钉钉群的精炼导语" if zh else "📣 Expand shareable summary for developer circles & DingTalk"}'
            f'</summary><pre id="share-text">{share_summary}</pre></details>'
        )

    # Feature showcase blocks
    features = data.get("features", [])
    feat_nav_links: list[str] = []
    feat_sections: list[str] = []
    for idx, feat in enumerate(features, 1):
        fid = escape(str(feat.get("id") or f"feature-{idx}"))
        f_title = _loc(feat, "title", lang)
        f_nav = _loc(feat, "nav_label", lang, required=False) or f"0{idx} · {f_title[:14]}"
        feat_nav_links.append(f'<a class="chip" href="#{fid}">{f_nav}</a>')

        f_domain = _loc(feat, "domain", lang, required=False) or ("新功能焦点" if zh else "New Feature")
        f_summary = _loc(feat, "summary", lang)
        f_verdict = _loc(feat, "qa_verdict", lang, required=False) or ("QA 实机验收通过" if zh else "QA Verified")

        commits = [escape(str(c)) for c in feat.get("commits", [])]
        sources = [escape(str(s)) for s in feat.get("sources", [])]
        authors = [escape(str(a)) for a in feat.get("authors", [])]
        meta_items = []
        if authors:
            meta_items.append(f'<span class="meta-pill">👤 {" / ".join(authors)}</span>')
        for c in commits:
            meta_items.append(f'<span class="meta-pill">🔗 {c}</span>')
        for s in sources:
            meta_items.append(f'<span class="meta-pill">📄 {s}</span>')

        beats_html = ""
        beats = feat.get("beats", [])
        if beats:
            beat_pills = "".join(f'<span class="beat-step">{_loc(b, "text", lang) if isinstance(b, dict) else escape(str(b))}</span>' for b in beats)
            beats_html = f'<div class="beats-bar">{beat_pills}</div>'

        lead_cards = "".join(
            _render_media_card(m, lang, autoplay_video=(m_i == 0), featured=True)
            for m_i, m in enumerate(feat.get("lead_media", []))
        )
        lead_html = f'<div class="lead-grid">{lead_cards}</div>' if lead_cards else ""

        story_cards = "".join(_render_media_card(m, lang, featured=False) for m in feat.get("gallery", []))
        story_html = f'<div class="story-grid">{story_cards}</div>' if story_cards else ""

        feat_sections.append(
            f'<article class="feature-block" id="{fid}">'
            f'<div class="feat-top"><span class="feat-num">FEATURE {idx:02d} · {f_domain}</span>'
            f'<span class="feat-verdict">✓ {f_verdict}</span></div>'
            f"<h3>{f_title}</h3>"
            f'<p class="feat-summary">{f_summary}</p>'
            f'<div class="meta-pills">{"".join(meta_items)}</div>'
            f"{beats_html}{lead_html}{story_html}"
            f"</article>"
        )

    features_wrapper = ""
    if feat_sections:
        features_wrapper = (
            f'<section id="sec-features"><div class="sec-head"><div>'
            f'<h2>{"🚀 本周新开发功能 · 宣传片展映与实机深扒" if zh else "🚀 Newly Developed Features · Trailer Showcase & Deep Dive"}</h2>'
            f'<p>{"每个新特性均在真实光影场景中实机录制，配齐连续交互视频、动态宣传片 WebP 与多状态分镜截图。" if zh else "Every new capability is recorded live in rich 3D scenes with trailer MP4s, looping animated WebPs, and multi-state storyboards."}</p>'
            f"</div></div>{''.join(feat_sections)}</section>"
        )

    # QA Bug Fixes & Engineering Closure
    fixes_rows = data.get("qa_fixes_list", [])
    fixes_table_html = ""
    if fixes_rows:
        t_rows = "".join(
            f"<tr><td><strong>{_loc(r, 'title', lang)}</strong></td>"
            f"<td><code>{escape(str(r.get('commit', '')))}</code></td>"
            f"<td>{_loc(r, 'detail', lang)}</td>"
            f'<td><span class="status-ok">{_loc(r, "status", lang, required=False) or ("已实机复测" if zh else "Verified")}</span></td></tr>'
            for r in fixes_rows
        )
        fixes_table_html = (
            f'<table class="fix-table"><thead><tr>'
            f'<th>{"缺陷 / 优化项" if zh else "Issue / Fix"}</th>'
            f'<th>{"仓库与提交" if zh else "Commit"}</th>'
            f'<th>{"根因定位与用户可见改进" if zh else "Root Cause & Visible Improvement"}</th>'
            f'<th>{"状态" if zh else "Status"}</th>'
            f"</tr></thead><tbody>{t_rows}</tbody></table>"
        )

    qa_fixes_section = (
        f'<section id="sec-fixes"><div class="sec-head"><div>'
        f'<h2>{"发现与复测" if zh else "Findings and retests"}</h2>'
        f'</div></div><div class="panel-box"><p style="margin-top:0">{fixes_prose}</p>{fixes_table_html}</div></section>'
    )

    # Release Gates Matrix (optional)
    gates_html = ""
    gates = data.get("qa_gates", [])
    if gates:
        g_rows = "".join(
            f"<tr><td><strong>{_loc(g, 'area', lang)}</strong></td>"
            f'<td><span class="{"status-ok" if g.get("ok", True) else "status-open"}">'
            f'{_loc(g, "badge", lang)}</span></td>'
            f"<td>{_loc(g, 'note', lang)}</td></tr>"
            for g in gates
        )
        gates_html = (
            f'<section id="sec-gates"><div class="sec-head"><div>'
            f'<h2>{"🛡️ 自动化回归矩阵与发版门禁总览" if zh else "🛡️ Automated Regression Matrix & Release Gates"}</h2>'
            f"</div></div><div class=\"panel-box\"><table class=\"fix-table\"><thead><tr>"
            f'<th>{"门禁域" if zh else "Gate Area"}</th><th>{"结论" if zh else "Status"}</th>'
            f'<th>{"实测范围与待跟进项" if zh else "Coverage & Open Notes"}</th>'
            f"</tr></thead><tbody>{g_rows}</tbody></table></div></section>"
        )

    # Supplemental / Retested / Reference flat galleries
    extra_sections: list[str] = []
    flat_rows = data.get("media", [])
    for grp_key, headings in GROUPS.items():
        grp_items = [r for r in flat_rows if r.get("group") == grp_key]
        if not grp_items:
            continue
        cards_html = "".join(_render_media_card(r, lang) for r in grp_items)
        extra_sections.append(
            f'<section id="sec-{grp_key}"><div class="sec-head"><div>'
            f"<h2>{headings[0 if zh else 1]} ({len(grp_items)})</h2>"
            f'</div></div><div class="gallery-grid">{cards_html}</div></section>'
        )

    copy_btn_label = "📋 复制圈子分享文案" if zh else "📋 Copy Share Card"
    toast_msg = "已复制分享摘要与本页公网链接！" if zh else "Copied summary & public link!"

    return f"""<!doctype html>
<html lang="{'zh-CN' if zh else 'en'}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>{title}</title>
<style>{STYLE}</style>
</head>
<body>
<div class="wrap">
  <header class="topbar">
    <div class="brand"><span class="brand-dot"></span><span>Paracraft Creator · NPLRuntime · WebParacraft</span></div>
    <div class="top-actions">
      <button class="btn primary" id="copy-share" type="button">{copy_btn_label}</button>
      <a class="btn" href="{other}.html">{'🌐 English Edition' if zh else '🌐 中文版特刊'}</a>
    </div>
  </header>

  <section class="hero">
    <div class="eyebrow">{eyebrow}</div>
    <h1>{title}</h1>
    <p class="hero-lead">{overview}</p>
    {hero_html}
    <dl class="kpi-grid">{kpi_cards}</dl>
    {share_drawer_html}
  </section>

  <nav class="sticky-nav" aria-label="Section & Media Navigation">
    <div class="nav-row">
      <div class="jump-links">
        {''.join(feat_nav_links)}
        <a class="chip" href="#sec-fixes">{'🛠️ 修复闭环' if zh else '🛠️ Fixes'}</a>
        {'<a class="chip" href="#sec-gates">' + ('🛡️ 回归门禁' if zh else '🛡️ Gates') + '</a>' if gates_html else ''}
        <a class="chip" href="#sec-retested">{'📸 全量复测' if zh else '📸 Retested'}</a>
      </div>
      <div class="filter-bar">
        <button class="chip active" type="button" data-filter="all">{'全部展品' if zh else 'All'} ({total_distinct})</button>
        <button class="chip" type="button" data-filter="motion">{'🎬 视频 & 动图' if zh else '🎬 Motion'} ({motion_cnt})</button>
        <button class="chip" type="button" data-filter="changes">{'✨ 本周新功能' if zh else '✨ New Changes'}</button>
        <button class="chip" type="button" data-filter="retested">{'🔁 本轮复测' if zh else '🔁 Retested'}</button>
      </div>
    </div>
  </nav>

  <main>
    {features_wrapper}
    {qa_fixes_section}
    {gates_html}
    {''.join(extra_sections)}
  </main>
</div>

<dialog id="lightbox">
  <div class="lb-head">
    <span id="lb-cap"></span>
    <div style="display:flex;gap:8px">
      <button class="btn" id="lb-prev" type="button">◀</button>
      <button class="btn" id="lb-next" type="button">▶</button>
      <button class="btn" id="lb-close" type="button">✕</button>
    </div>
  </div>
  <div class="lb-body"><img id="lb-img" alt=""></div>
</dialog>
<div class="toast" id="toast">{toast_msg}</div>
<script>{SCRIPT}</script>
</body>
</html>
"""


def _write_receipt(path: Path, data: dict[str, Any]) -> None:
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=path.parent, delete=False) as stream:
        temporary = Path(stream.name)
        try:
            json.dump(data, stream, ensure_ascii=False, indent=2)
            stream.write("\n")
            stream.close()
            temporary.replace(path)
        finally:
            temporary.unlink(missing_ok=True)


def _verify_browser(urls: dict[str, str], evidence_count: int) -> dict[str, Any]:
    from playwright.sync_api import sync_playwright

    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(channel=os.environ.get("QA_BROWSER_CHANNEL", "chrome"))
        page = browser.new_page()
        try:
            response = page.goto(urls["zh"], wait_until="domcontentloaded")
            results = {}
            for lang, other in (("zh", "en"), ("en", "zh")):
                if (not response or not response.ok or page.url != urls[lang]
                        or page.locator("html").get_attribute("lang") != ("zh-CN" if lang == "zh" else "en")):
                    raise RuntimeError(f"Unexpected browser response for {urls[lang]}")
                results[lang] = page.evaluate("""async () => {
                    const check = (promise, url) => new Promise((resolve, reject) => {
                        const timer = setTimeout(() => reject(Error(url)), 20000);
                        promise.then(resolve, reject).finally(() => clearTimeout(timer));
                    });
                    const images = [...document.querySelectorAll('main img, .hero-stage img')];
                    await Promise.all(images.map(image => {
                        image.loading = 'eager';
                        return check(image.decode(), image.src);
                    }));
                    const videos = [...document.querySelectorAll('video')];
                    for (const video of videos) {
                        video.muted = true;
                        const frame = new Promise(resolve => video.requestVideoFrameCallback(resolve));
                        await check(Promise.all([video.play(), frame]), video.src);
                        video.pause();
                    }
                    return {images: images.length, videos: videos.length};
                }""")
                if sum(results[lang].values()) != evidence_count:
                    raise RuntimeError(f"Unexpected media count for {urls[lang]}")
                with page.expect_navigation(wait_until="domcontentloaded") as navigation:
                    page.locator(f'header a[href="{other}.html"]').click()
                response = navigation.value
                if not response or not response.ok or page.url != urls[other]:
                    raise RuntimeError(f"Language switch failed for {urls[lang]}")
        finally:
            browser.close()
    return results


def _dingtalk(profile: str | None, *args: str) -> dict[str, Any]:
    profile_args = ["--profile", profile] if profile else []
    result = subprocess.run(["dws", "chat", *args, *profile_args, "--format", "json"],
                            check=True, capture_output=True, text=True, timeout=60)
    return json.loads(result.stdout)


def _notify_dingtalk(data: dict[str, Any], urls: dict[str, str], folder: Path, target: dict[str, str]) -> str:
    group = target["group"]
    profile = target.get("profile")
    key = str(uuid.uuid5(uuid.NAMESPACE_URL, f'{urls["zh"]}#{group}'))
    receipt = folder / f"dingtalk-{key}.json"
    delivery = json.loads(receipt.read_text(encoding="utf-8")) if receipt.exists() else {}
    if "messageId" in delivery:
        return delivery["messageId"]
    if not delivery:
        title = data["title"]["zh"].strip()
        summary = data.get("share_summary") or data["overview"]
        summary = summary["zh"].strip() if isinstance(summary, dict) else summary.strip()
        preview_lines: list[str] = []
        for feat in (data.get("features") or [])[:3]:
            for cand in [*(feat.get("lead_media") or []), *(feat.get("gallery") or [])]:
                c_url = str(cand.get("url") or "")
                if c_url.endswith((".webp", ".png", ".jpg")):
                    f_title = _loc(feat, "nav_label", "zh", required=False) or _loc(feat, "title", "zh", required=False)
                    preview_lines.append(f"![{f_title}]({c_url})")
                    break
        previews_md = ("\n\n" + "\n\n".join(preview_lines)) if preview_lines else ""
        message = f'## {title}\n\n{summary}{previews_md}\n\n[中文报告]({urls["zh"]}) · [English report]({urls["en"]})'
        result = _dingtalk(profile, "+messages-send", "--as", "user", "--chat-id", group,
                           "--markdown", message, "--idempotency-key", key, "--yes")
        if result.get("ok") is not True:
            raise RuntimeError("DingTalk did not accept the notification")
        delivery = {"sendReceipt": result["sendReceipt"]}
        _write_receipt(receipt, delivery)
    task = delivery["sendReceipt"].get("openTaskId")
    if task:
        for attempt in range(5):
            status = _dingtalk(profile, "message", "query-send-status", "--open-task-id", task)
            delivery["status"] = status
            result = status.get("result", status)
            if isinstance(result, dict) and result.get("openMessageId") and result.get("openConversationId") == group:
                delivery["messageId"] = result["openMessageId"]
                _write_receipt(receipt, delivery)
                return delivery["messageId"]
            _write_receipt(receipt, delivery)
            if attempt < 4:
                time.sleep(2)
    raise RuntimeError(f"DingTalk delivery is unverified; see {receipt}")


def publish(spec: Path, targets: tuple[dict[str, str], ...] = ()) -> dict[str, str]:
    data = json.loads(spec.read_text(encoding="utf-8"))
    key = data["round"]
    if not re.fullmatch(r"[a-zA-Z0-9_-]+", key):
        raise ValueError("Invalid round key")
    all_rows = _validate_and_collect_all_media(data)
    pages = {lang: render(data, lang).encode("utf-8") for lang in ("zh", "en")}
    version = hashlib.sha256(pages["zh"] + pages["en"]).hexdigest()[:12]
    folder = spec.parent / "published" / key / version
    folder.mkdir(parents=True, exist_ok=True)
    paths = []
    for lang, html in pages.items():
        path = folder / f"{lang}.html"
        path.write_bytes(html)
        paths.append(path)
    with ThreadPoolExecutor(max_workers=6) as workers:
        list(workers.map(lambda row: _verify_remote_sha1(row["url"], row["sha1"]), all_rows))
    prefix = f"paracraft/qa-reports/{key}/{version}/"
    run_cwd = ENGINE_ROOT.parent if (ENGINE_ROOT.parent / "ai-skill-accesskey" / "qiniu.yaml").is_file() else ENGINE_ROOT
    receipt: dict[str, str] = {}
    urls_file = folder / "urls.json"
    if not urls_file.exists():
        subprocess.run(
            [sys.executable, str(_find_qiniu_uploader(None)), "--prefix", prefix, *[str(p) for p in paths]],
            cwd=str(run_cwd),
            check=True,
        )
    for path in paths:
        url = CDN + prefix + path.name
        _verify_remote_sha1(url, hashlib.sha1(path.read_bytes()).hexdigest())
        receipt[path.stem] = url
        print(url)
    _write_receipt(urls_file, receipt)
    _write_receipt(folder / "browser.json", _verify_browser(receipt, len(all_rows)))
    if not targets:
        raise RuntimeError(f"CDN verified. Set the DingTalk group IDs in {DINGTALK_CONFIG} and rerun.")
    failures = []
    for group, target in {target["group"]: target for target in targets}.items():
        name = target.get("name", group)
        try:
            message_id = _notify_dingtalk(data, receipt, folder, target)
            print(f"DingTalk delivery confirmed for {name}: {message_id}")
        except subprocess.CalledProcessError as exc:
            failures.append(f"{name}: dws exited with {exc.returncode}: {(exc.stderr or exc.stdout or '').strip()}")
        except (OSError, RuntimeError, ValueError, KeyError, subprocess.TimeoutExpired) as exc:
            failures.append(f"{name}: {exc}")
    if failures:
        raise RuntimeError("DingTalk delivery incomplete:\n" + "\n".join(failures))
    return receipt


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("spec", type=Path)
    parser.add_argument("--dingtalk-group", action="append", help="DingTalk openConversationId; repeat for multiple groups")
    args = parser.parse_args()
    targets = [{"group": group} for group in args.dingtalk_group or ()]
    if args.dingtalk_group is None and DINGTALK_CONFIG.is_file():
        targets = json.loads(DINGTALK_CONFIG.read_text(encoding="utf-8"))
    try:
        publish(args.spec.resolve(), tuple(targets))
    except subprocess.CalledProcessError as exc:
        parser.exit(1, f"QA publication command failed (exit {exc.returncode}): {(exc.stderr or '').strip()}\n")
    except RuntimeError as exc:
        parser.exit(1, f"{exc}\n")
