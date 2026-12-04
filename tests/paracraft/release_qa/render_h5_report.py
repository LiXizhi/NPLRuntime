#!/usr/bin/env python3
"""Generate the dynamic, multi-round, offline-ready H5 QA report for Paracraft.

Reads build/paracraft-qa/qa_ledger.json and renders build/paracraft-qa/report/index.html
with:
- Release readiness verdict & cross-platform / Git SHA banner
- Multi-round SVG trend chart (Pass Rate %, Auto-Fixed Bugs, Hot vs Routine)
- RSI Git-driven feature lifecycle board with interactive status filters
- Exploratory mutation ("Diversity") profile per round
- Case evidence gallery with WebP lightbox zoom, inline HTML5 <video> players,
  and chaptered full-round montage #t=start jump links
- AI Auto-Fix changelog with commit SHAs and Before/After image comparisons
"""
from __future__ import annotations

import argparse
from html import escape
import json
import os
from pathlib import Path
from typing import Any
from urllib.parse import quote

from dated_report import build_bundle


def _rel(target: str | Path, report_dir: Path) -> str:
    if not target:
        return ""
    p = Path(target)
    if not p.is_absolute():
        return str(target).replace("\\", "/")
    try:
        return quote(os.path.relpath(p.resolve(), report_dir.resolve()).replace("\\", "/"), safe="/:#")
    except ValueError:
        return p.as_uri()


def _fmt_ts(sec: float) -> str:
    s = int(max(0, sec))
    m, s = divmod(s, 60)
    return f"{m:02d}:{s:02d}"


def _build_trend_svg(rounds: list[dict[str, Any]]) -> str:
    if not rounds:
        return "<p class='muted'>暂无历史轮次数据</p>"
    w, h = 680, 180
    pad_l, pad_r, pad_t, pad_b = 42, 24, 20, 32
    plot_w = w - pad_l - pad_r
    plot_h = h - pad_t - pad_b
    n = len(rounds)
    pts = []
    bars = []
    labels = []
    for i, r in enumerate(rounds):
        s = r.get("summary", {})
        total = max(1, s.get("total", 1))
        rate = (s.get("pass", 0) / total) * 100.0
        x = pad_l + (plot_w * i / max(1, n - 1)) if n > 1 else pad_l + plot_w / 2
        y = pad_t + plot_h * (1.0 - rate / 100.0)
        pts.append(f"{x:.1f},{y:.1f}")
        fixed = s.get("auto_fixed", 0)
        if fixed > 0:
            bh = min(plot_h * 0.4, fixed * 14)
            bars.append(
                f'<rect x="{x-8:.1f}" y="{pad_t+plot_h-bh:.1f}" width="16" height="{bh:.1f}" '
                f'rx="3" fill="#38bdf8" opacity="0.45"><title>Round {r["round"]}: {fixed} auto-fixed</title></rect>'
            )
        labels.append(
            f'<circle cx="{x:.1f}" cy="{y:.1f}" r="5" fill="#10b981" stroke="#fff" stroke-width="2">'
            f'<title>Round {r["round"]}: {rate:.0f}% ({s.get("pass",0)}/{total})</title></circle>'
            f'<text x="{x:.1f}" y="{y-10:.1f}" text-anchor="middle" font-size="11" fill="#e2e8f0">{rate:.0f}%</text>'
            f'<text x="{x:.1f}" y="{h-10}" text-anchor="middle" font-size="11" fill="#94a3b8">R{r["round"]}</text>'
        )
    poly = f'<polyline fill="none" stroke="#10b981" stroke-width="2.5" points="{" ".join(pts)}"/>' if n > 1 else ""
    grid = "".join(
        f'<line x1="{pad_l}" y1="{pad_t+plot_h*(1-pct/100):.1f}" x2="{w-pad_r}" y2="{pad_t+plot_h*(1-pct/100):.1f}" '
        f'stroke="#334155" stroke-dasharray="3,4"/>'
        f'<text x="{pad_l-8}" y="{pad_t+plot_h*(1-pct/100)+4:.1f}" text-anchor="end" font-size="10" fill="#94a3b8">{pct}%</text>'
        for pct in (0, 50, 100)
    )
    return f'<svg viewBox="0 0 {w} {h}" class="trend-svg" role="img" aria-label="QA Pass Rate Trend">{grid}{"".join(bars)}{poly}{"".join(labels)}</svg>'


STYLE = """
:root{
  --bg:#0b1120; --panel:#111827; --card:#162033; --line:#24324a;
  --ink:#f1f5f9; --muted:#94a3b8; --accent:#38bdf8;
  --pass:#10b981; --fail:#ef4444; --warn:#f59e0b; --hot:#f43f5e; --cool:#64748b;
}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:15px/1.6 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{max-width:1280px;margin:0 auto;padding:24px 20px 64px}
header.hero{background:linear-gradient(135deg,#0f172a 0%,#172554 60%,#0c4a6e 100%);border:1px solid #1e3a8a;border-radius:18px;padding:28px 30px;margin-bottom:20px}
.hero-top{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:flex-start;gap:16px}
h1{margin:0 0 6px;font-size:clamp(1.6rem,3.5vw,2.4rem);letter-spacing:-.02em}
h2{margin:0 0 12px;font-size:1.25rem;display:flex;align-items:center;gap:8px}
h3{margin:0 0 6px;font-size:1.02rem}
.sub{color:#cbd5e1;margin:0;font-size:.94rem}
.verdict{padding:8px 16px;border-radius:999px;font-weight:700;font-size:.95rem;border:1px solid transparent}
.verdict.go{background:#064e3b;color:#6ee7b7;border-color:#10b981}
.verdict.conditional{background:#78350f;color:#fde68a;border-color:#f59e0b}
.verdict.nogo{background:#7f1d1d;color:#fecaca;border-color:#ef4444}
.kpis{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:12px;margin-top:20px}
.kpi{background:rgba(15,23,42,.65);border:1px solid rgba(148,163,184,.2);border-radius:12px;padding:12px 16px}
.kpi dt{font-size:.78rem;color:#94a3b8;text-transform:uppercase;letter-spacing:.04em}
.kpi dd{margin:4px 0 0;font-size:1.65rem;font-weight:700}
section.panel{background:var(--panel);border:1px solid var(--line);border-radius:16px;padding:22px;margin-bottom:20px}
.grid-2{display:grid;grid-template-columns:repeat(auto-fit,minmax(340px,1fr));gap:18px}
.cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(350px,1fr));gap:16px}
article.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:16px;display:flex;flex-direction:column;gap:10px}
.card-head{display:flex;justify-content:space-between;align-items:flex-start;gap:10px}
.pill{display:inline-flex;align-items:center;padding:2px 9px;border-radius:999px;font-size:.76rem;font-weight:700;white-space:nowrap}
.pill.pass{background:#064e3b;color:#6ee7b7}
.pill.fail,.pill.error{background:#7f1d1d;color:#fecaca}
.pill.review,.pill.warning,.pill.pending{background:#78350f;color:#fde68a}
.pill.new_hot,.pill.regressed{background:#881337;color:#fda4af}
.pill.stabilizing{background:#1e3a8a;color:#93c5fd}
.pill.routine_baseline{background:#064e3b;color:#6ee7b7}
.pill.cooling{background:#1e293b;color:#cbd5e1}
.badges{display:flex;flex-wrap:wrap;gap:8px}
.badge{background:#1e293b;border:1px solid #334155;border-radius:8px;padding:4px 10px;font-size:.82rem;color:#e2e8f0}
.filters{display:flex;flex-wrap:wrap;gap:8px;margin-bottom:14px}
.filters button{background:#1e293b;color:#cbd5e1;border:1px solid #334155;border-radius:8px;padding:5px 12px;cursor:pointer;font-size:.84rem}
.filters button.active,.filters button:hover{background:#0284c7;color:#fff;border-color:#38bdf8}
.media-strip{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:10px}
.media-strip img{width:100%;height:auto;border-radius:8px;border:1px solid #334155;cursor:zoom-in;display:block;background:#020617}
.media-strip video{width:100%;border-radius:8px;border:1px solid #334155;background:#000;display:block}
.baseline-cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,420px),1fr));gap:16px}
.baseline-cards video{width:100%;aspect-ratio:16/9;background:#030712;border-radius:8px}
.checkpoints{display:grid;grid-template-columns:repeat(3,1fr);gap:8px}
.checkpoints figure{margin:0}
.checkpoints img{display:block;width:100%;cursor:zoom-in}
.checkpoints figcaption{color:#cbd5e1;font-size:.8rem}
.trend-svg{width:100%;max-height:190px;background:#0f172a;border-radius:10px;border:1px solid #1e293b}
table{width:100%;border-collapse:collapse;font-size:.88rem}
th,td{text-align:left;padding:8px 10px;border-bottom:1px solid #1e293b;vertical-align:top}
th{color:#94a3b8;font-weight:600}
code{background:#0f172a;padding:1px 6px;border-radius:5px;font-size:.84em;color:#7dd3fc}
a{color:var(--accent);text-decoration:none}a:hover{text-decoration:underline}
.muted{color:var(--muted);font-size:.86rem}
details{background:#0f172a;border:1px solid #1e293b;border-radius:8px;padding:8px 12px}
details summary{cursor:pointer;font-weight:600;font-size:.86rem;color:#cbd5e1}
pre{white-space:pre-wrap;word-break:break-word;font-size:.8rem;color:#cbd5e1;margin:8px 0 0;max-height:260px;overflow:auto}
.round-tabs{display:flex;flex-wrap:wrap;gap:8px;margin-top:14px}
.round-tabs button{background:rgba(15,23,42,.7);color:#cbd5e1;border:1px solid rgba(148,163,184,.3);border-radius:8px;padding:5px 12px;cursor:pointer;font-size:.84rem}
.round-tabs button.active{background:#38bdf8;color:#082f49;border-color:#7dd3fc;font-weight:700}
dialog#lightbox{max-width:94vw;background:#0f172a;color:#fff;border:1px solid #334155;border-radius:14px;padding:12px}
dialog#lightbox::backdrop{background:rgba(2,6,23,.85)}
dialog#lightbox img{max-width:90vw;max-height:82vh;display:block;border-radius:8px}
dialog#lightbox .lb-bar{display:flex;justify-content:space-between;align-items:center;margin-bottom:8px}
dialog#lightbox button{background:#334155;color:#fff;border:0;border-radius:6px;padding:5px 12px;cursor:pointer}
.hidden{display:none!important}
"""


SCRIPT = """
const lb = document.getElementById('lightbox');
const lbImg = document.getElementById('lb-img');
const lbCap = document.getElementById('lb-cap');
document.getElementById('lb-close').onclick = () => lb.close();
lb.addEventListener('click', (e) => { if (e.target === lb) lb.close(); });
document.querySelectorAll('.zoomable').forEach(img => {
  img.addEventListener('click', () => {
    lbImg.src = img.src; lbCap.textContent = img.alt || ''; lb.showModal();
  });
});
document.querySelectorAll('.filters button').forEach(btn => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.filters button').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    const f = btn.dataset.filter;
    document.querySelectorAll('.feat-row').forEach(row => {
      row.classList.toggle('hidden', f !== 'ALL' && row.dataset.state !== f);
    });
  });
});
document.querySelectorAll('.round-btn').forEach(btn => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.round-btn').forEach(b => b.classList.remove('active'));
    btn.classList.add('active');
    const r = btn.dataset.round;
    document.querySelectorAll('.round-pane').forEach(p => {
      p.classList.toggle('hidden', p.dataset.round !== r);
    });
  });
});
document.querySelectorAll('.jump-chap').forEach(a => {
  a.addEventListener('click', (e) => {
    const vid = document.getElementById(a.dataset.target);
    if (vid) {
      e.preventDefault();
      vid.currentTime = parseFloat(a.dataset.time || '0');
      vid.scrollIntoView({behavior:'smooth', block:'center'});
      vid.play().catch(()=>{});
    }
  });
});
"""


def visual_baseline_html(baseline: dict[str, Any], report_dir: Path) -> str:
    workflows = baseline.get("workflows", [])
    if not workflows:
        return ""
    cards = []
    count = 0
    for workflow in workflows:
        title = escape(workflow["title"])
        figures = []
        for shot in workflow["images"]:
            label = escape(shot["label"])
            url = escape(_rel(shot["file"], report_dir))
            figures.append(
                f'<figure><img class="zoomable" loading="lazy" src="{url}" alt="{title} · {label}">'
                f'<figcaption>{label}</figcaption></figure>'
            )
        count += len(figures)
        clip = escape(_rel(workflow["video"], report_dir))
        cards.append(
            f'<article class="card"><h3>{title}</h3>'
            f'<video controls playsinline preload="metadata" aria-label="{title}" src="{clip}"></video>'
            f'<div class="checkpoints">{"".join(figures)}</div></article>'
        )
    return (
        f'<section id="visual-baseline" class="panel"><h2>Visual baseline · 实机画面</h2>'
        f'<p>{escape(baseline["environment"])} · {len(cards)} workflow videos · {count} checkpoints</p>'
        f'<p>{escape(baseline["scope"])}</p><p>{escape(baseline["findings"])}</p>'
        f'<details><summary>Capture details and evidence correction</summary>'
        f'<p>{escape(baseline["method"])}</p></details><br>'
        f'<div class="baseline-cards">{"".join(cards)}</div></section>'
    )


def render_html(ledger: dict[str, Any], report_path: Path) -> str:
    report_dir = report_path.parent
    rounds = ledger.get("rounds", [])
    latest = rounds[-1] if rounds else None
    dated_link = ""
    if ledger.get("dated_report"):
        url = escape(ledger["dated_report"])
        dated_link = f'<p><a href="{url}">Dated report</a> · <a href="{url[:-5]}.md">Markdown</a></p>'
    heads = ledger.get("current_heads", {})
    eng_sha = heads.get("engine", {}).get("short_sha", "unknown")
    scr_sha = heads.get("scripts", {}).get("short_sha", "unknown")

    if latest:
        revisions = latest.get("revisions", {})
        eng_sha = revisions.get("engine", eng_sha)[:12]
        scr_sha = revisions.get("paraworld", scr_sha)[:12]
        verdict_raw = latest.get("verdict", "Conditional Go")
        verdict_cls = "go" if verdict_raw == "Go" else ("nogo" if "No" in verdict_raw else "conditional")
        s = latest.get("summary", {})
        pass_cnt, fail_cnt, rev_cnt, total_cnt = s.get("pass", 0), s.get("fail", 0), s.get("review", 0), s.get("total", 0)
        assert_pass = s.get("assertions_passed", 0)
        assert_fail = s.get("assertions_failed", 0)
        video_cnt = s.get("videos", sum(len(c.get("videos", [])) for c in latest.get("cases", [])))
        image_cnt = s.get("images", sum(len(c.get("images", [])) for c in latest.get("cases", [])))
        video_dur_s = s.get("video_duration_s", (latest.get("montage") or {}).get("duration", 0.0))
        duration_s = s.get("duration_s", 0.0)
        host_info = f'{latest.get("os", "")} · {latest.get("renderer", "auto")} · {latest.get("timestamp", "")}'
    else:
        verdict_raw, verdict_cls = "Pending", "conditional"
        pass_cnt = fail_cnt = rev_cnt = total_cnt = assert_pass = assert_fail = video_cnt = image_cnt = 0
        video_dur_s = duration_s = 0.0
        host_info = "No rounds executed yet"

    auto_fixes = ledger.get("auto_fixes", [])
    features = list(ledger.get("features", {}).values())
    hot_cnt = sum(1 for f in features if f.get("state") in ("NEW_HOT", "REGRESSED"))
    routine_cnt = sum(1 for f in features if f.get("state") == "ROUTINE_BASELINE")
    cool_cnt = sum(1 for f in features if f.get("state") == "COOLING")

    # Round selector buttons
    round_tabs = "".join(
        f'<button type="button" class="round-btn {"active" if i == len(rounds)-1 else ""}" data-round="{r["round"]}">'
        f'Round {r["round"]} ({escape(r.get("diversity", {}).get("locale", "zh-CN"))})</button>'
        for i, r in enumerate(rounds)
    )

    # RSI feature lifecycle rows
    order = {"REGRESSED": 0, "NEW_HOT": 1, "STABILIZING": 2, "ROUTINE_BASELINE": 3, "COOLING": 4}
    feat_rows = []
    for f in sorted(features, key=lambda x: (order.get(x.get("state", ""), 9), x["id"])):
        st = f.get("state", "NEW_HOT")
        commits = " ".join(f'<code>{escape(c["sha"])}</code>' for c in f.get("recent_commits", [])[:3]) or "—"
        feat_rows.append(
            f'<tr class="feat-row" data-state="{escape(st)}">'
            f'<td><code>{escape(f["id"])}</code><div class="muted">{escape(f.get("title_zh", ""))}</div></td>'
            f'<td><span class="pill {escape(st.lower())}">{escape(st)}</span></td>'
            f'<td>{f.get("pass_streak", 0)} 轮</td>'
            f'<td><code>{escape(f.get("planned_depth", ""))}</code></td>'
            f'<td>{commits}</td>'
            f'<td class="muted">{escape(f.get("reason_zh", ""))}</td>'
            f'</tr>'
        )

    # Per-round sections (latest shown by default, older switchable via tabs)
    round_sections = []
    for idx, r in enumerate(rounds):
        hidden_cls = "" if idx == len(rounds) - 1 else "hidden"
        div = r.get("diversity", {})
        montage = (r.get("montage") or {}) if r.get("montage_reviewed") else {}
        montage_rel = _rel(montage.get("video_path", ""), report_dir) if montage.get("video_path") else ""
        montage_chapters = montage.get("chapters", {})
        evidence_links = " · ".join(
            f'<a href="{escape(_rel(path, report_dir), quote=True)}">{escape(label)}</a>'
            for label, path in r.get("evidence", {}).items() if Path(path).is_file()
        )
        revisions = r.get("revisions", {})
        revision_line = " · ".join(
            f'{escape(repo)} <code>{escape(sha[:12])}</code>' for repo, sha in revisions.items()
        )
        findings = "".join(f'<li>{escape(item)}</li>' for item in r.get("findings", []))
        findings_html = f'<ul>{findings}</ul>' if findings else ""

        montage_html = ""
        if montage_rel:
            montage_html = (
                f'<div style="margin:12px 0 18px;padding:14px;background:#0f172a;border:1px solid #1e293b;border-radius:12px">'
                f'<h3 style="margin-bottom:8px">🎬 第 {r["round"]} 轮完整合集录像 ({_fmt_ts(montage.get("duration", 0))})</h3>'
                f'<video id="montage-r{r["round"]}" controls preload="metadata" style="width:100%;max-height:420px;border-radius:8px;background:#000" src="{montage_rel}"></video>'
                f'</div>'
            )

        div_badges = "".join([
            f'<span class="badge">🌐 语言: <b>{escape(str(div.get("locale", "")))}</b></span>',
            f'<span class="badge">🎨 主皮肤: <b>{escape(str(div.get("primary_skin", "")))}</b> ({escape("→".join(div.get("skin_sequence", [])))})</span>',
            f'<span class="badge">🧱 建造变异: <b>{escape(str(div.get("block_pattern", {}).get("label_zh", "")))}</b></span>',
            f'<span class="badge">🚗 载具抽样: <b>{escape(str(div.get("vehicle_detail", {}).get("label_zh", div.get("vehicle_recipe", ""))))}</b></span>',
            f'<span class="badge">🌦️ 天气光影: <b>{escape(str(div.get("weather_detail", {}).get("label_zh", div.get("weather_cycle", ""))))}</b></span>',
            f'<span class="badge">😀 Emoji 探针: <b>{escape(str(div.get("emoji_probe", "")))}</b></span>',
        ])

        main_cases = r.get("cases", [])
        supplemental_cases = r.get("supplemental_cases", [])
        case_cards = []
        for c in main_cases + supplemental_cases:
            st = c.get("status", "Pending")
            st_cls = st.lower()
            sec = c.get("duration_s", 0.0)
            media_items = []
            media = c if c.get("media_reviewed") or "Web" in c.get("tags", []) or "HumanPlay" in c.get("tags", []) else {}
            for img_p in media.get("images", []):
                url = _rel(img_p, report_dir)
                if url:
                    media_items.append(f'<img loading="lazy" class="zoomable" src="{url}" alt="{escape(c["title"])}">')
            for vid_p in media.get("videos", []):
                url = _rel(vid_p, report_dir)
                if url:
                    media_items.append(f'<video controls loop muted playsinline preload="metadata" src="{url}"></video>')
            chapter = montage_chapters.get(c["id"])
            chap_link = ""
            if chapter and montage_rel:
                start_s = chapter.get("start", 0)
                end_s = chapter.get("end", 0)
                chap_link = (
                    f'<a href="#montage-r{r["round"]}" class="jump-chap" data-target="montage-r{r["round"]}" '
                    f'data-time="{start_s}">▶ 跳转合集 {_fmt_ts(start_s)}–{_fmt_ts(end_s)}</a>'
                )
            details_html = ""
            if c.get("details"):
                details_html = f'<details><summary>查看断言与日志细节</summary><pre>{escape(c["details"])}</pre></details>'
            tags = " ".join(f'<code>{escape(t)}</code>' for t in c.get("tags", []))
            ap = c.get("assertions_passed", 0)
            af = c.get("assertions_failed", 0)
            assert_meta = f" · <b>{ap} 断言通过</b>" + (f" / <b style='color:var(--fail)'>{af} 失败</b>" if af else "") if (ap or af) else ""
            tier_badge = f'<code>{escape(c["tier"])}</code> ' if c.get("tier") else ""
            case_cards.append(
                f'<article class="card">'
                f'<div class="card-head"><div><h3>{escape(c["title"])}</h3><div class="muted">{tier_badge}{escape(c["id"])} · {sec:.1f}s{assert_meta} {tags}</div></div>'
                f'<span class="pill {st_cls}">{escape(st)}</span></div>'
                f'<p style="margin:0;font-size:.9rem">{escape(c.get("summary", ""))}</p>'
                f'{chap_link}'
                f'<div class="media-strip">{"".join(media_items)}</div>'
                f'{details_html}'
                f'</article>'
            )

        gate_html = ""
        gates = r.get("release_gates") or []
        if gates:
            g_rows = "".join(
                f'<tr><td><b>{escape(g.get("name_zh", g.get("name", "")))}</b><div class="muted">{escape(g.get("name", ""))}</div></td>'
                f'<td><span class="pill {escape(g.get("status", "Pending").lower())}">{escape(g.get("status", "Pending"))}</span></td>'
                f'<td class="muted">{escape(g.get("note", ""))}</td></tr>'
                for g in gates
            )
            gate_html = (
                f'<section class="panel"><h2>📋 第 {r["round"]} 轮 13 大上线发版基线门禁矩阵（对齐 docs/paracraft-release-qa.md）</h2>'
                f'<div style="overflow-x:auto"><table><thead><tr><th>发版基线批次 (1–13)</th><th>状态</th><th>映射验证套件与说明</th></tr></thead>'
                f'<tbody>{g_rows}</tbody></table></div></section>'
            )

        mission = r.get("mission_summary") or {}
        mission_html = ""
        if mission:
            cov = mission.get("catalog_coverage", {})
            bud = mission.get("budget", {})
            revisits_str = ", ".join(mission.get("pool_b_revisits", [])) or "—"
            mapped_str = ", ".join(mission.get("pool_a_mapped", []) + mission.get("pool_a_dynamic", [])) or "无新增生产代码提交（预算自动滚入随机重访池）"
            mission_html = (
                f'<section class="panel"><h2>🎯 第 {r["round"]} 轮每日 50/50 抽样与新提交覆盖看板</h2>'
                f'<p><b>新提交深度测试 (Pool A · {bud.get("pool_a_new_commits_minutes", 0)}m)：</b>'
                f'命中 {mission.get("new_commits_total", 0)} 个提交 → <code>{escape(mapped_str)}</code></p>'
                f'<p><b>50% 时间衰减随机重访 (Pool B · {bud.get("pool_b_random_revisit_minutes", 0)}m)：</b>'
                f'抽样 {len(mission.get("pool_b_revisits", []))} 项（目录累计触达 {cov.get("cumulative_touched_or_planned", 0)}/{cov.get("catalog_total", 48)}）→ '
                f'<code>{escape(revisits_str)}</code></p></section>'
            )

        round_sections.append(
            f'<div class="round-pane {hidden_cls}" data-round="{r["round"]}">'
            f'<section class="panel"><h2>Round {r["round"]} evidence</h2>'
            f'<p>{escape(r.get("timestamp", ""))} · {escape(r.get("os", ""))} · {escape(r.get("renderer", ""))} · {escape(r.get("verdict", ""))}</p>'
            f'<p>{revision_line}</p>{findings_html}<p>{evidence_links}</p></section>'
            f'{mission_html}'
            f'{gate_html}'
            f'<section class="panel"><h2>🎲 第 {r["round"]} 轮变异探索档案（模拟测试人员多样化组合）</h2>'
            f'<div class="badges">{div_badges}</div>{montage_html}</section>'
            f'<section class="panel"><h2>第 {r["round"]} 轮测试明细 ({len(main_cases)} suites · {len(supplemental_cases)} supplemental)</h2>'
            f'<div class="cards">{"".join(case_cards)}</div></section>'
            f'</div>'
        )

    # AI Auto-Fix section
    fix_cards = []
    for fx in reversed(auto_fixes):
        before_u = _rel(fx.get("before_image", ""), report_dir)
        after_u = _rel(fx.get("after_image", ""), report_dir)
        imgs = ""
        if fx.get("media_reviewed") and (before_u or after_u):
            imgs = '<div class="media-strip">'
            if before_u:
                imgs += f'<div><div class="muted">修复前 Before</div><img class="zoomable" src="{before_u}" alt="Before"></div>'
            if after_u:
                imgs += f'<div><div class="muted">修复后 After</div><img class="zoomable" src="{after_u}" alt="After"></div>'
            imgs += '</div>'
        fix_cards.append(
            f'<article class="card">'
            f'<div class="card-head"><div><h3>🔧 {escape(fx.get("title", ""))}</h3>'
            f'<div class="muted">Round {fx.get("round", "?")} · {escape(fx.get("repo", ""))} · Commit <code>{escape(fx.get("commit", "pending"))}</code></div></div>'
            f'<span class="pill pass">{escape(fx.get("status", "Fixed & Verified"))}</span></div>'
            f'<p style="margin:0"><b>根因：</b>{escape(fx.get("root_cause", ""))}</p>'
            f'<p style="margin:0"><b>修复：</b>{escape(fx.get("fix_summary", ""))}</p>'
            f'{imgs}'
            f'</article>'
        )
    if not fix_cards:
        fix_cards.append('<p class="muted">本周期尚无自动修复记录（若测试发现真实缺陷，AI 修复并提交后将自动展示修复前后对比与 Commit SHA）。</p>')

    escalated_issues = ledger.get("escalated_issues", [])
    escalated_banner = ""
    if escalated_issues:
        esc_items = "".join(
            f'<li><b>[Round {e.get("round", "?")}] {escape(e.get("title", ""))}</b> — '
            f'已暂存至本地分支 <code>{escape(e.get("hold_branch", ""))}</code> ({escape(e.get("repo", ""))}) · '
            f'原因：{escape("; ".join(e.get("reasons", [])))}</li>'
            for e in reversed(escalated_issues[-6:])
        )
        escalated_banner = (
            '<section class="panel" style="border-color:var(--warn);background:#291d09">'
            '<h2>⚠️ 需人工审核的高风险/大改动修复 (Held for Human Review)</h2>'
            f'<ul>{esc_items}</ul></section>'
        )

    trend_svg = _build_trend_svg(rounds)
    historical_links = " · ".join(
        f'<a href="../{name}">{label}</a>'
        for name, label in (
            ("report-smoke.html", "Offline smoke"),
            ("report-zh-CN.html", "Simplified Chinese editor replay"),
            ("report-en.html", "English editor replay"),
        )
        if (report_dir.parent / name).is_file()
    )

    return f"""<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Paracraft 上线前 AI 迭代式 QA 报告</title>
<style>{STYLE}</style>
</head>
<body>
<main>
  <header class="hero">
    <div class="hero-top">
      <div>
        <h1>Paracraft 上线前 AI 迭代式 QA 报告</h1>
        <p class="sub">本轮实测环境 · {escape(host_info)}</p>
        <p class="sub" style="margin-top:4px">Engine <code>{escape(eng_sha)}</code> · ParaWorld <code>{escape(scr_sha)}</code> · 已迭代 <b>{len(rounds)}</b> 轮</p>
      </div>
      <div class="verdict {verdict_cls}">发版评估：{escape(verdict_raw)}</div>
    </div>
    <dl class="kpis">
      <div class="kpi"><dt>套件通过 Suites</dt><dd style="color:var(--pass)">{pass_cnt} / {total_cnt}</dd></div>
      <div class="kpi"><dt>总断言 Assertions</dt><dd style="color:var(--pass)">{assert_pass}</dd></div>
      <div class="kpi"><dt>实景视频 Videos</dt><dd style="color:var(--accent)">{video_cnt} ({_fmt_ts(video_dur_s)})</dd></div>
      <div class="kpi"><dt>实景截图 Stills</dt><dd style="color:var(--accent)">{image_cnt}</dd></div>
      <div class="kpi"><dt>失败 / 自动修复</dt><dd><span style="color:var(--fail)">{fail_cnt}</span> / <span style="color:var(--accent)">{len(auto_fixes)}</span></dd></div>
      <div class="kpi"><dt>本轮耗时</dt><dd>{duration_s:.1f}s</dd></div>
    </dl>
    {dated_link}
    <div class="round-tabs">{round_tabs}</div>
  </header>
  {escalated_banner}
  {visual_baseline_html(ledger.get("visual_baseline", {}), report_dir)}

  <section class="panel">
    <div class="grid-2">
      <div>
        <h2>📈 多轮质量演进趋势（RSI）</h2>
        {trend_svg}
      </div>
      <div>
        <h2>🤖 AI 自动发现与修复记录</h2>
        <div class="cards" style="grid-template-columns:1fr">{"".join(fix_cards)}</div>
      </div>
    </div>
  </section>

  <section class="panel">
    <h2>🔥 Git 历史驱动特性池 &amp; RSI 生命周期衰减看板</h2>
    <div class="filters">
      <button type="button" class="active" data-filter="ALL">全部 ({len(features)})</button>
      <button type="button" data-filter="NEW_HOT">NEW_HOT</button>
      <button type="button" data-filter="REGRESSED">REGRESSED</button>
      <button type="button" data-filter="STABILIZING">STABILIZING</button>
      <button type="button" data-filter="ROUTINE_BASELINE">ROUTINE_BASELINE</button>
      <button type="button" data-filter="COOLING">COOLING</button>
    </div>
    <div style="overflow-x:auto">
      <table>
        <thead><tr><th>特性模块</th><th>RSI 状态</th><th>连胜</th><th>下轮深度</th><th>近期提交</th><th>演化说明</th></tr></thead>
        <tbody>{"".join(feat_rows)}</tbody>
      </table>
    </div>
  </section>

  {"".join(round_sections)}

  <section class="panel">
    <h2>Earlier interactive QA</h2>
    <p>Historical evidence from separate candidates and profiles.</p>
    <p>{historical_links}</p>
  </section>
</main>

<dialog id="lightbox">
  <div class="lb-bar"><span id="lb-cap"></span><button type="button" id="lb-close">关闭</button></div>
  <img id="lb-img" alt="">
</dialog>

<script>{SCRIPT}</script>
</body>
</html>
"""


def render_report_file(ledger_path: Path, report_path: Path, cdn_root: str | None = None) -> Path:
    ledger = json.loads(ledger_path.read_text(encoding="utf-8"))
    manifest = report_path.with_name("visual-baseline.json")
    rounds = ledger.get("rounds", [])
    baseline = json.loads(manifest.read_text(encoding="utf-8")) if manifest.is_file() else {}
    if rounds:
        latest = rounds[-1]
        if baseline.get("round") != latest["round"]:
            baseline = {}
        ledger["visual_baseline"] = baseline
        root = report_path.parent
        dated = build_bundle(
            latest,
            baseline,
            root,
            root / "dated",
            auto_fixes=ledger.get("auto_fixes"),
            escalated_issues=ledger.get("escalated_issues"),
        )
        ledger["dated_report"] = dated.relative_to(root).as_posix()
        print(f"Dated QA report: {dated}")
        if cdn_root:
            staged = build_bundle(
                latest,
                baseline,
                root,
                root / "cdn-export",
                cdn_root,
                auto_fixes=ledger.get("auto_fixes"),
                escalated_issues=ledger.get("escalated_issues"),
            )
            print(f"CDN staging bundle: {staged}")
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text(render_html(ledger, report_path), encoding="utf-8")
    return report_path


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ledger", type=Path, default=Path("build/paracraft-qa/qa_ledger.json"))
    parser.add_argument("--output", type=Path, default=Path("build/paracraft-qa/report/index.html"))
    parser.add_argument("--cdn-root", help="Stage a separate bundle using this public HTTPS prefix")
    args = parser.parse_args()
    out = render_report_file(args.ledger.resolve(), args.output.resolve(), args.cdn_root)
    print(f"Rendered H5 QA report: {out}")


if __name__ == "__main__":
    main()
