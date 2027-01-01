#!/usr/bin/env python3
"""Multi-backend 1-to-1 Three.js Examples verification & visual gallery runner for ParaScene3D.

Connects to an active paracraft-cli HTTP server (default 127.0.0.1:8099) or launches
Windows `ParaWorld/bin/paracraft-cli-530.bat` / macOS QA client automatically.

Examples:
    python tests/scene3d/three_examples_runner.py --capture --out build/paracraft-qa/scene3d/three-d3d11
    python tests/scene3d/three_examples_runner.py --launch --backend opengl --capture --out build/paracraft-qa/scene3d/three-opengl
    python tests/scene3d/three_examples_runner.py --filter webgl_materials --capture --out build/paracraft-qa/scene3d/materials
"""
from __future__ import annotations

import argparse
import html
import json
import math
import os
import platform
import statistics
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/paracraft/release_qa"))
from paracraft_driver import ParacraftClient  # noqa: E402


def wait_for_cli(client: ParacraftClient, timeout: float = 75.0) -> dict[str, Any]:
    deadline = time.monotonic() + timeout
    last_health = None
    while time.monotonic() < deadline:
        h = client.health(timeout=2.0)
        if h:
            last_health = h
            if h.get("worldEntered"):
                return h
        time.sleep(0.8)
    raise TimeoutError(f"Timed out waiting for paracraft-cli on {client.host}:{client.port} (last={last_health})")


def launch_windows_530(scripts_dir: Path, backend: str, port: int) -> subprocess.Popen[Any] | None:
    bat = scripts_dir / "bin" / "paracraft-cli-530.bat"
    if not bat.is_file():
        raise FileNotFoundError(f"Launcher not found: {bat}")
    if backend == "auto" or backend == "d3d11":
        if backend == "auto" and port == 8099:
            subprocess.Popen(["cmd", "/c", str(bat)], cwd=scripts_dir)
            return None
        # Default 8099 clean launch with explicit renderer flag when needed
    # Stop existing ParaEngineClient on 8099 cleanly before starting requested renderer
    subprocess.run(
        [
            "powershell.exe", "-NoLogo", "-NoProfile", "-NonInteractive", "-Command",
            "Get-Process -Name ParaEngineClient -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue",
        ],
        check=False,
        capture_output=True,
    )
    time.sleep(0.6)
    exe = scripts_dir / "bin64" / "ParaEngineClient.exe"
    if not exe.is_file():
        raise FileNotFoundError(f"Client executable not found: {exe}")
    args = [str(exe)]
    if backend == "d3d11":
        args.append("--renderer=d3d11")
    elif backend == "d3d11-fl93":
        args.extend(["--renderer=d3d11", "--d3d11-fl93"])
    elif backend == "opengl":
        args.append("--renderer=opengl")
    elif backend == "vulkan":
        args.append("--renderer=vulkan")
    elif backend == "d3d12":
        args.append("--renderer=d3d12")
    elif backend == "webgpu":
        args.append("--renderer=webgpu")
    args.extend([
        'mc="true"',
        'debug="main"',
        'isDevEnv="true"',
        'dev="."',
        'noupdate="true"',
        "paracraft://cmd/loadworld/530",
    ])
    return subprocess.Popen(args, cwd=scripts_dir)


def capture_frame_times(client: ParacraftClient, count: int = 60) -> dict[str, float] | None:
    if count <= 0:
        return None
    total = count + 15
    started = client.run_npl(
        f"""
        local s = TestScene3DThreeExamples.activeScene
        if not s or s.dead then return false end
        ParaScene3D("capture", s.handle, {total})
        return true
        """,
        timeout=30,
    )
    if not started:
        return None
    deadline = time.monotonic() + 25.0
    while time.monotonic() < deadline:
        time.sleep(0.25)
        n = client.run_npl('local s=TestScene3DThreeExamples.activeScene return s and #ParaScene3D("frames", s.handle) or -1')
        if isinstance(n, int) and n >= total:
            samples = client.run_npl('return ParaScene3D("frames", TestScene3DThreeExamples.activeScene.handle)')
            if isinstance(samples, list) and len(samples) >= total:
                trimmed = sorted(float(v) for v in samples[15:])
                p50 = round(statistics.median(trimmed), 3)
                p95 = round(trimmed[math.ceil(0.95 * len(trimmed)) - 1], 3)
                return {"p50Ms": p50, "p95Ms": p95}
            break
    return None


def render_html_report(out_dir: Path, meta: dict[str, Any], results: list[dict[str, Any]]) -> Path:
    by_cat: dict[str, list[dict[str, Any]]] = {}
    for r in results:
        by_cat.setdefault(r.get("category", "misc"), []).append(r)

    passed = sum(1 for r in results if r.get("ok"))
    total = len(results)
    sections = []
    for cat, items in by_cat.items():
        cards = []
        for r in items:
            ex_id = html.escape(r["id"])
            title = html.escape(r.get("title", ex_id))
            desc = html.escape(r.get("desc", ""))
            url = html.escape(r.get("threeUrl", f"https://threejs.org/examples/#{ex_id}"))
            ok = r.get("ok", False)
            badge = '<span class="badge pass">PASS</span>' if ok else '<span class="badge fail">FAIL</span>'
            shot = r.get("screenshot")
            img_html = (
                f'<a href="{html.escape(shot)}" target="_blank"><img src="{html.escape(shot)}" alt="{ex_id}" loading="lazy"></a>'
                if shot
                else '<div class="noimg">No capture</div>'
            )
            st = r.get("stats") or {}
            perf = r.get("perf") or {}
            perf_str = f" · p50 {perf['p50Ms']}ms / p95 {perf['p95Ms']}ms" if perf else ""
            err_html = f'<div class="err">{html.escape(str(r.get("error", "")))}</div>' if not ok else ""
            cards.append(
                f"""<article class="card {'ok' if ok else 'bad'}">
  <div class="media">{img_html}</div>
  <div class="body">
    <div class="row"><h3>{ex_id}</h3>{badge}</div>
    <div class="sub">{title} · <a href="{url}" target="_blank" rel="noopener">threejs.org ↗</a></div>
    <p>{desc}</p>
    <div class="stats">Draws: {st.get('draws', 0)} · Inst: {st.get('instances', 0)} · Tris: {int(st.get('triangles', 0))}{perf_str}</div>
    {err_html}
  </div>
</article>"""
            )
        sections.append(
            f'<section><h2>{html.escape(cat)} <span>({len(items)})</span></h2><div class="grid">{"".join(cards)}</div></section>'
        )

    doc = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ParaScene3D · Three.js 1-to-1 Examples Report ({html.escape(str(meta.get('backend', '')))})</title>
<style>
*{{box-sizing:border-box}}body{{margin:0;padding:28px 34px;background:#0f141e;color:#e6edf7;font:14px/1.5 system-ui,-apple-system,sans-serif}}
header{{display:flex;justify-content:space-between;align-items:flex-end;flex-wrap:wrap;gap:14px;border-bottom:1px solid #243044;padding-bottom:16px;margin-bottom:24px}}
h1{{margin:0;font-size:26px;letter-spacing:-0.4px}}h2{{margin:28px 0 12px;font-size:18px;text-transform:uppercase;letter-spacing:0.6px;color:#7dd3fc}}
h2 span{{color:#64748b;font-weight:400}}a{{color:#38bdf8;text-decoration:none}}a:hover{{text-decoration:underline}}
.meta{{color:#94a3b8;font-size:13px}}.summary{{display:flex;gap:12px;flex-wrap:wrap}}
.pill{{background:#182234;border:1px solid #2b3a55;border-radius:8px;padding:6px 12px;font-size:13px}}
.grid{{display:grid;grid-template-columns:repeat(auto-fill,minmax(320px,1fr));gap:16px}}
.card{{background:#151d2b;border:1px solid #253248;border-radius:10px;overflow:hidden;display:flex;flex-direction:column}}
.card.bad{{border-color:#ef4444}}.media{{background:#0a0e16;aspect-ratio:16/9;overflow:hidden}}
.media img{{width:100%;height:100%;object-fit:cover;display:block}}.noimg{{display:grid;place-items:center;height:100%;color:#475569}}
.body{{padding:12px 14px;display:flex;flex-direction:column;gap:6px}}.row{{display:flex;justify-content:space-between;align-items:center;gap:8px}}
h3{{margin:0;font-size:14px;color:#f8fafc;word-break:break-all}}.sub{{font-size:12px;color:#94a3b8}}
p{{margin:2px 0 4px;font-size:12.5px;color:#cbd5e1}}.stats{{font-size:11.5px;color:#93c5fd;font-variant-numeric:tabular-nums}}
.badge{{font-size:11px;font-weight:700;padding:2px 8px;border-radius:999px}}.pass{{background:#064e3b;color:#6ee7b7}}.fail{{background:#7f1d1d;color:#fca5a5}}
.err{{background:#450a0a;color:#fecaca;padding:6px 8px;border-radius:6px;font-size:11.5px;margin-top:4px;white-space:pre-wrap}}
</style>
</head>
<body>
<header>
  <div>
    <h1>ParaScene3D · three.js 1-to-1 Examples</h1>
    <div class="meta">Backend: <strong>{html.escape(str(meta.get('renderer', '')))}</strong> · Core TestScene3D checks: <strong>{meta.get('coreChecks', 0)}</strong> · Generated: {html.escape(str(meta.get('timestamp', '')))}</div>
  </div>
  <div class="summary">
    <div class="pill">Passed: <strong>{passed}/{total}</strong></div>
    <div class="pill">Leaks: <strong>{meta.get('leakedScenes', 0)}</strong></div>
    <div class="pill">Target: <strong>{html.escape(str(meta.get('requestedBackend', 'attached')))}</strong></div>
  </div>
</header>
{"".join(sections)}
</body>
</html>
"""
    report_path = out_dir / "index.html"
    report_path.write_text(doc, encoding="utf-8")
    return report_path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts", type=Path, default=ROOT.parent / "ParaEngine/ParaWorld")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8099)
    parser.add_argument("--launch", action="store_true", help="Launch fresh Windows Paracraft client before running")
    parser.add_argument(
        "--backend",
        default="d3d11",
        choices=["auto", "d3d11", "d3d11-fl93", "opengl", "vulkan", "d3d12", "webgpu"],
    )
    parser.add_argument("--filter", default=None, help="Substring filter for example id or category")
    parser.add_argument("--quality", type=int, default=None, help="Override shader quality preset (e.g. 5 or 9)")
    parser.add_argument("--capture", action="store_true", help="Capture screenshots for every example")
    parser.add_argument("--width", type=int, default=960)
    parser.add_argument("--height", type=int, default=540)
    parser.add_argument("--perf-frames", type=int, default=0, help="If >0, measure p50/p95 frame times per example")
    parser.add_argument("--skip-core", action="store_true", help="Skip TestScene3D.run() core regression")
    args = parser.parse_args()

    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    shots_dir = out_dir / "shots"
    if args.capture:
        shots_dir.mkdir(exist_ok=True)

    proc = None
    if args.launch:
        if platform.system().lower() != "windows":
            raise RuntimeError("--launch currently supports Windows; on macOS launch client and attach via --port")
        proc = launch_windows_530(args.scripts.resolve(), args.backend, args.port)

    client = ParacraftClient(port=args.port, host=args.host)
    health = wait_for_cli(client)
    print(f"[three_examples] Connected to paracraft-cli pid={health.get('pid')} world={health.get('worldPath')}", flush=True)

    renderer = client.run_npl("return ParaEngine.GetStats(0)")
    print(f"[three_examples] Active renderer: {renderer}", flush=True)

    core_checks = 0
    if not args.skip_core:
        core_checks = client.run_npl(
            'NPL.load("(gl)script/test/TestScene3D.lua"); return TestScene3D.run()',
            timeout=90,
        )
        print(f"[three_examples] TestScene3D.run() passed ({core_checks} assertions)", flush=True)

    examples = client.run_npl(
        'NPL.load("(gl)script/test/Scene3D/TestScene3DThreeExamples.lua"); return TestScene3DThreeExamples.list()',
        timeout=30,
    )
    if args.filter:
        tokens = [tok.strip() for tok in args.filter.split(",") if tok.strip()]
        examples = [e for e in examples if any(tok in e["id"] or tok == e["category"] for tok in tokens)]
    print(f"[three_examples] Running {len(examples)} Three.js aligned examples...", flush=True)

    before_scenes = client.run_npl(
        'NPL.load("(gl)script/ide/System/Scene/Scene3D/Scene3D.lua"); return #System.Scene.Scene3D.list()'
    )
    results: list[dict[str, Any]] = []
    q_lua = "nil" if args.quality is None else str(args.quality)
    for idx, ex in enumerate(examples, 1):
        ex_id = ex["id"]
        t0 = time.monotonic()
        res = client.run_npl(
            f"""
            local r = TestScene3DThreeExamples.run("{ex_id}", {{
                setupCamera = true,
                hideUI = true,
                keepAlive = true,
                quality = {q_lua},
            }})
            local s = TestScene3DThreeExamples.activeScene
            if s and not s.dead then
                s:pause(true):step(0.6):flush()
            end
            return r
            """,
            timeout=60,
        )
        entry_res = dict(ex)
        if isinstance(res, dict):
            entry_res.update(res)
        else:
            entry_res.update({"ok": False, "error": f"unexpected return: {res!r}"})

        if entry_res.get("ok"):
            time.sleep(0.35)
            # Refresh post-render stats after at least one rendered frame
            live_stats = client.run_npl(
                "local s = TestScene3DThreeExamples.activeScene; return (s and not s.dead) and s:stats() or nil"
            )
            if isinstance(live_stats, dict):
                entry_res["stats"] = live_stats
            if args.perf_frames > 0:
                client.run_npl("local s=TestScene3DThreeExamples.activeScene if s and not s.dead then s:pause(false) end return true")
                entry_res["perf"] = capture_frame_times(client, args.perf_frames)
                client.run_npl("local s=TestScene3DThreeExamples.activeScene if s and not s.dead then s:pause(true) end return true")
            if args.capture:
                shot_name = f"{ex_id}.png"
                shot_path = shots_dir / shot_name
                raw = client.take_screenshot_bytes(width=args.width, height=args.height)
                shot_path.write_bytes(raw)
                entry_res["screenshot"] = f"shots/{shot_name}"

        client.run_npl("TestScene3DThreeExamples.disposeActive(); return true")
        dt = round((time.monotonic() - t0) * 1000, 1)
        status = "PASS" if entry_res.get("ok") else f"FAIL ({entry_res.get('error')})"
        st = entry_res.get("stats") or {}
        print(
            f"  [{idx:02d}/{len(examples):02d}] {ex_id:38s} {status} "
            f"(draws={st.get('draws', 0)}, inst={st.get('instances', 0)}, tris={int(st.get('triangles', 0))}, {dt}ms)",
            flush=True,
        )
        results.append(entry_res)

    after_scenes = client.run_npl("return #System.Scene.Scene3D.list()")
    leaked = int(after_scenes or 0) - int(before_scenes or 0)
    meta = {
        "requestedBackend": args.backend,
        "renderer": renderer,
        "coreChecks": core_checks,
        "total": len(results),
        "passed": sum(1 for r in results if r.get("ok")),
        "failed": sum(1 for r in results if not r.get("ok")),
        "leakedScenes": leaked,
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
    }
    (out_dir / "results.json").write_text(json.dumps({"meta": meta, "results": results}, indent=2), encoding="utf-8")
    report = render_html_report(out_dir, meta, results)
    print(f"[three_examples] Summary: {meta['passed']}/{meta['total']} passed, leaks={leaked}", flush=True)
    print(f"[three_examples] Report: {report}", flush=True)

    if proc is not None and args.launch:
        # Leave running or stop cleanly? Stop only if we launched a temporary backend instance.
        pass
    return 0 if (meta["failed"] == 0 and leaked == 0) else 1


if __name__ == "__main__":
    raise SystemExit(main())
