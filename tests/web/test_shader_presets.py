"""Exercise Paracraft's NPL (Neural Parallel Language) presets on Project 530.

Run with Python Playwright and Chromium against scripts/serve_webparacraft.py.
Pass the local Project 530 URL and --renderer webgpu or --renderer webgl2.
Use --captures DIR to keep the images and the runtime state at each transition.
"""
import argparse
import json
import time
from pathlib import Path
from urllib.parse import parse_qsl, urlencode, urlsplit

from playwright.sync_api import sync_playwright


def check_presets(url, renderer, captures=None, without_float_blend=False):
    parts = urlsplit(url)
    params = dict(parse_qsl(parts.query, keep_blank_values=True))
    if params.get("pid") != "530":
        raise ValueError("Use a Project 530 URL with pid=530")
    params["renderer"] = "webgpu" if renderer == "webgpu" else "opengl"
    url = parts._replace(query=urlencode(params, safe="/:,")).geturl()
    expected_backend = "WebGPU" if renderer == "webgpu" else "OpenGL"
    if captures:
        captures.mkdir(parents=True, exist_ok=True)

    failures = []
    states = []
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(args=[
            "--enable-webgl", "--enable-unsafe-webgpu", "--ignore-gpu-blocklist",
            "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
        ])
        page = browser.new_page(viewport={"width": 1280, "height": 720})

        def console(message):
            text = message.text
            if any(mark in text for mark in (
                "Uncaptured error", "GPUValidationError", "GL_INVALID_", "INVALID_FRAMEBUFFER_OPERATION",
                "Shader compilation failed", "Failed to compile shader", "Invalid CommandBuffer",
            )) and text not in failures:
                failures.append(text[:1200])

        def npl(code):
            response = page.evaluate("""code => new Promise((resolve, reject) => {
                const timer = setTimeout(() => reject(new Error("NPL timed out")), 12000);
                EmscriptenInstance.ExecuteLuaCode(code, {}, result => {
                    clearTimeout(timer);
                    resolve(result);
                });
            })""", code)
            assert response.get("success"), response
            return response.get("result")

        def shader_state():
            return npl("""local m=GameLogic.GetShaderManager()
                    local f=m:GetFancyShader()
                    return {m:GetQualityPreset(),f.VolumeActive,f.TemporalActive,f.ExposureActive}""")

        if without_float_blend:
            if renderer != "webgl2":
                raise ValueError("--without-float-blend requires --renderer webgl2")
            # Reproduce the capability set reported by Android WebView on
            # GLES devices that support float attachments but cannot blend them.
            page.add_init_script("""(() => {
                const proto = WebGL2RenderingContext.prototype;
                const get = proto.getExtension;
                const list = proto.getSupportedExtensions;
                const allocate = proto.texImage2D;
                window.halfDepthTargets = 0;
                proto.getExtension = function(name) {
                    return name === "EXT_float_blend" ? null : get.call(this, name);
                };
                proto.getSupportedExtensions = function() {
                    return list.call(this).filter(name => name !== "EXT_float_blend");
                };
                proto.texImage2D = function(...args) {
                    if (args[2] === this.R16F && args[3] >= 640 && args[8] === null)
                        window.halfDepthTargets++;
                    return allocate.apply(this, args);
                };
            })()""")
        page.on("console", console)
        page.on("pageerror", lambda error: failures.append(str(error)))
        try:
            page.goto(url, wait_until="domcontentloaded", timeout=120000)
            page.wait_for_function(
                "typeof EmscriptenInstance !== 'undefined' && EmscriptenInstance.IsLoaded()",
                timeout=150000,
            )
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline:
                world, backend = npl("return {ParaWorld.GetWorldDirectory(),ParaEngine.GetStats(0)}")
                if "CodeBlockTest" in world or "530" in world:
                    break
                page.wait_for_timeout(1000)
            else:
                raise AssertionError("Project 530 did not load")
            assert backend == expected_backend, (backend, expected_backend)
            page.wait_for_timeout(3200)
            if renderer == "webgl2":
                assert page.evaluate("""Array.from(document.querySelectorAll("canvas"))
                    .some(c => c.width >= 640 && c.getContext("webgl2"))""")
            assert npl("return GameLogic.GetShaderManager():MaxQualityPreset()") == 9
            for index, setting in enumerate([
                "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11",
                "9 exposure=on", "9 temporal=off exposure=off", "7 volumetric=off", "5", "0", "1",
            ]):
                ok = npl('ParaUI.GetUIObject("root").visible=false;'
                         f'return GameLogic.RunCommand("/shader {setting}")')
                level = int(setting.split()[0])
                page.wait_for_timeout(2100)
                state = shader_state()
                print(backend, setting, ok, state, flush=True)
                states.append({"setting": setting, "ok": ok, "state": state, "backend": backend})
                if captures:
                    page.screenshot(path=captures / f"{index:02d}.jpg")
                    (captures / "report.json").write_text(json.dumps(states, indent=2))
                assert ok == (level <= 9), (setting, ok)
                # Unsupported explicit presets keep the previous level (9).
                assert state == [min(level, 9), level >= 7 and "volumetric=off" not in setting,
                                 level >= 9 and "temporal=off" not in setting,
                                 "exposure=on" in setting], (setting, state)
                assert not failures, failures[:3]
                if setting == "9 exposure=on":
                    # Change both dimensions with history, scattering and metering active.
                    dimensions = "Array.from(document.querySelectorAll('canvas'), c => [c.width, c.height])"
                    original = page.evaluate(dimensions)
                    for width, height in [(967, 547), (1280, 720)]:
                        page.set_viewport_size({"width": width, "height": height})
                        page.wait_for_timeout(1500)
                        resized = page.evaluate(dimensions)
                        assert (resized == original) == (width == 1280), (original, resized)
                        assert shader_state() == state
                        print(backend, "resize", width, height, resized, flush=True)
                        assert not failures, failures[:3]
            if without_float_blend:
                assert page.evaluate("window.halfDepthTargets > 0"), "No half-float depth target"
        finally:
            browser.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url")
    parser.add_argument("--renderer", choices=("webgl2", "webgpu"), required=True)
    parser.add_argument("--captures", type=Path)
    parser.add_argument("--without-float-blend", action="store_true")
    check_presets(**vars(parser.parse_args()))
