"""Exercise browser renderer startup on a local WebAssembly or integration page.

    python tests/web/test_webgpu_startup.py URL --headed
    python tests/web/test_webgpu_startup.py URL --scenario texture

Use Python Playwright and installed Chrome with hardware WebGPU. The page must
honor ?renderer=webgpu/webgl and draw visible content on #canvas.
"""
import argparse
import json
from urllib.parse import unquote_plus, urlsplit

from playwright.sync_api import TimeoutError as PlaywrightTimeoutError, sync_playwright


SCENARIOS = ("webgpu", "adapter-null", "adapter-late", "device-reject", "context-null",
             "configure", "texture", "submit", "validation", "device-lost", "webgl", "webgl2",
             "webgl1", "unavailable")

# Only the navigation count and injected failure survive a fallback reload.
# A successful frame must come from the final document.
PROBE = r"""scenario => {
    if (window !== top) return;
    const loads = Number(sessionStorage.paraTestLoads || 0) + 1;
    sessionStorage.paraTestLoads = loads;
    const p = window.paraStartupProbe = {
        loads, injected: !!sessionStorage.paraTestInjected,
        adapters: 0, submissions: 0, draws: 0
    };
    if (loads > 2) { window.stop(); return; }
    function inject() {
        p.injected = true;
        sessionStorage.paraTestInjected = '1';
    }
    function wrap(proto, name, hook) {
        const original = proto[name];
        proto[name] = function (...args) {
            return hook.call(this, original, ...args);
        };
    }
    const main = canvas => canvas === document.getElementById('canvas');
    // Read before presentation discards the WebGL back buffer or expires
    // the WebGPU texture. Ignore transparent or black startup clears.
    const sample = document.createElement('canvas');
    sample.width = sample.height = 32;
    const ctx = sample.getContext('2d', {willReadFrequently: true});
    function inspect(canvas, backend) {
        if (p.frame || !canvas.width || !canvas.height) return;
        ctx.clearRect(0, 0, 32, 32);
        ctx.drawImage(canvas, 0, 0, 32, 32);
        const data = ctx.getImageData(0, 0, 32, 32).data;
        for (let i = 0; i < data.length; i += 4) {
            if (data[i + 3] && (data[i] || data[i + 1] || data[i + 2])) {
                p.frame = backend;
                break;
            }
        }
    }
    if (scenario === 'unavailable' || scenario === 'webgl1') {
        Object.defineProperty(navigator, 'gpu', {value: undefined});
        wrap(HTMLCanvasElement.prototype, 'getContext', function (get, type, ...args) {
            if (type === 'webgl2' || (scenario === 'unavailable' && /^(experimental-)?webgl$/.test(type))) {
                if (main(this)) inject();
                return null;
            }
            if (type === 'webgpu') return null;
            return get.call(this, type, ...args);
        });
        if (scenario === 'unavailable') return;
    }
    if (navigator.gpu) {
        if (scenario === 'context-null') {
            wrap(HTMLCanvasElement.prototype, 'getContext', function (get, type, ...args) {
                if (main(this) && type === 'webgpu') { inject(); return null; }
                return get.call(this, type, ...args);
            });
        }
        wrap(navigator.gpu, 'requestAdapter', async function (request, ...args) {
            p.adapters++;
            if (scenario === 'adapter-null') { inject(); return null; }
            const adapter = await request.apply(this, args);
            if (scenario === 'adapter-late') {
                await new Promise(resolve => setTimeout(resolve, 6500));
                inject();
            }
            if (adapter) {
                const info = adapter.info || {};
                p.device = [info.vendor, info.architecture, info.device, info.description].filter(Boolean).join(' ');
                p.software = info.isFallbackAdapter || adapter.isFallbackAdapter ||
                    /swiftshader|llvmpipe|software|warp/i.test(p.device);
            }
            return adapter;
        });
        if (scenario === 'device-reject') {
            GPUAdapter.prototype.requestDevice = async function () {
                inject();
                throw new Error('Injected requestDevice rejection');
            };
        }
        let queue, pending;
        wrap(GPUCanvasContext.prototype, 'configure', function (configure, desc) {
            if (main(this.canvas)) {
                if (scenario === 'configure') { inject(); throw new Error('Injected configure failure'); }
                if (scenario === 'validation') {
                    // Trigger an asynchronous error on the real device inside the startup scope.
                    inject();
                    desc.device.createBuffer({size: 4, usage: 0});
                }
                queue = desc.device.queue;
            }
            const result = configure.call(this, desc);
            if (main(this.canvas) && scenario === 'device-lost') {
                inject();
                desc.device.destroy();
            }
            return result;
        });
        wrap(GPUCanvasContext.prototype, 'getCurrentTexture', function (get) {
            if (main(this.canvas) && scenario === 'texture' && !p.injected) {
                inject();
                throw new Error('Injected first getCurrentTexture failure');
            }
            const texture = get.call(this);
            if (texture && main(this.canvas)) pending = this.canvas;
            return texture;
        });
        wrap(GPUQueue.prototype, 'submit', function (submit, buffers) {
            if (this === queue && pending && scenario === 'submit') {
                inject();
                throw new Error('Injected submit failure');
            }
            submit.call(this, buffers);
            if (this === queue && pending && main(pending)) {
                p.submissions++;
                inspect(pending, 'webgpu');
                pending = null;
            }
        });
    }
    const legacy = scenario === 'webgl1';
    const proto = legacy ? WebGLRenderingContext.prototype : WebGL2RenderingContext.prototype;
    for (const name of ['drawArrays', 'drawElements', 'drawArraysInstanced', 'drawElementsInstanced']) {
        if (!proto[name]) continue;
        wrap(proto, name, function (draw, ...args) {
            draw.apply(this, args);
            const count = name.startsWith('drawArrays') ? args[2] : args[1];
            const binding = legacy ? this.FRAMEBUFFER_BINDING : this.DRAW_FRAMEBUFFER_BINDING;
            if (!p.frame && count > 0 && main(this.canvas) && !this.getParameter(binding)) {
                p.draws++;
                inspect(this.canvas, legacy ? 'webgl1' : 'webgl2');
            }
        });
    }
}"""


def verify_startup(browser, url, scenario, timeout):
    parts = urlsplit(url)
    # Keep encoded command lines and repeated arguments intact.
    query = [s for s in parts.query.split("&") if s and unquote_plus(s.split("=")[0]) != "renderer"]
    renderer = scenario if scenario in ("webgl", "webgl2") else "webgpu"
    target = parts._replace(query="&".join(query + ["renderer=" + renderer])).geturl()
    page = browser.new_page()
    failures = []
    page.on("pageerror", lambda error: failures.append(str(error)))
    page.add_init_script(f"({PROBE})({json.dumps(scenario)})")
    try:
        page.goto(target, wait_until="commit", timeout=timeout)
        try:
            page.wait_for_function("""scenario => {
                const p = window.paraStartupProbe;
                if (!p) return false;
                if (p.loads > 2 || document.getElementById('para-render-error')) return true;
                if (scenario === 'adapter-late' && !p.injected) return false;
                if (scenario === 'webgpu') return p.frame && p.submissions >= 2;
                return p.frame === (scenario === 'webgl1' ? 'webgl1' : 'webgl2');
            }""", arg=scenario, timeout=timeout)
        except PlaywrightTimeoutError as exc:
            state = page.evaluate("window.paraStartupProbe")
            raise AssertionError(f"{scenario} timed out, probe={state}, errors={failures}") from exc
        state = page.evaluate("window.paraStartupProbe")
        assert state["loads"] <= 2, (scenario, "reload loop", state)
        final = urlsplit(page.url)
        params = [s for s in final.query.split("&") if s and unquote_plus(s.split("=")[0]) != "renderer"]
        assert params == query, (scenario, "URL argument encoding changed", params)
        assert final.fragment == parts.fragment, "URL fragment changed"
        assert not failures, (scenario, failures)
        if scenario not in ("webgpu", "webgl", "webgl2"):
            assert state["injected"], (scenario, "injection never exercised", state)
        if scenario in ("configure", "texture", "submit", "validation", "device-lost"):
            assert state["loads"] == 2 and state["adapters"] == 0, state
        else:
            assert state["loads"] == 1, state
        error = page.locator("#para-render-error")
        if scenario == "unavailable":
            assert error.is_visible() and error.inner_text().strip(), state
        else:
            assert not error.count(), (scenario, error.inner_text())
            assert page.locator("#canvas").is_visible(), state
            if scenario == "webgpu":
                assert state.get("frame") == "webgpu" and state["submissions"], state
                assert state.get("device") and not state["software"], ("Expected hardware adapter", state)
            else:
                expected = "webgl1" if scenario == "webgl1" else "webgl2"
                assert state.get("frame") == expected and state["draws"], (scenario, state)
            if scenario in ("webgl", "webgl2"):
                assert state["adapters"] == 0 and state["loads"] == 1, state
        print(f"{scenario} passed {state}", flush=True)
    finally:
        page.context.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url")
    parser.add_argument("--scenario", choices=SCENARIOS, help="Default runs all scenarios")
    parser.add_argument("--headed", action="store_true")
    parser.add_argument("--timeout", type=int, default=90000, help="Timeout in milliseconds per scenario")
    args = parser.parse_args()
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(channel="chrome", headless=not args.headed, args=["--enable-gpu"])
        try:
            for scenario in [args.scenario] if args.scenario else SCENARIOS:
                verify_startup(browser, args.url, scenario, args.timeout)
        finally:
            browser.close()
