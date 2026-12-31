"""Check WebGPU queue backpressure independently of the test machine's GPU speed.

Run with a WebGPU-capable browser and a simple interactive world. The test holds
completion notifications, never GPU work, and checks actual queue submissions.
"""
import argparse
from urllib.parse import parse_qs, urlsplit

from playwright.sync_api import sync_playwright


PROBE = """(() => {
    const probe = window.frameProbe = { submitted: 0, held: [], hold: false };
    const original = GPUQueue.prototype.submit;
    const done = GPUQueue.prototype.onSubmittedWorkDone;
    GPUQueue.prototype.submit = function(...args) {
        const result = original.apply(this, args);
        probe.submitted++;
        return result;
    };
    GPUQueue.prototype.onSubmittedWorkDone = function() {
        const result = done.call(this);
        if (!probe.hold) return result;
        return new Promise((resolve, reject) => {
            probe.held.push(() => resolve(result));
            result.catch(reject);
        });
    };
    probe.resume = () => {
        probe.hold = false;
        for (const release of probe.held.splice(0)) release();
    };
})();"""


def verify(url, executable=None):
    assert parse_qs(urlsplit(url).query).get("renderer") == ["webgpu"]
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=executable)
        try:
            page = browser.new_page(viewport={"width": 1218, "height": 654})
            page.add_init_script(PROBE)
            page.goto(url, wait_until="domcontentloaded", timeout=120000)
            page.wait_for_function("window.EmscriptenInstance?.IsLoaded()", timeout=120000)
            page.wait_for_function("""() => new Promise(resolve => {
                EmscriptenInstance.ExecuteLuaCode(
                    'return GameLogic and GameLogic.is_started == true ' +
                    'and not ParaCamera.GetAttributeObject():GetField("BlockInput",true) ' +
                    'and not ParaScene.GetAttributeObject():GetField("BlockInput",true)',
                    {}, r => resolve(r.result === true));
            })""", timeout=90000)
            page.wait_for_timeout(1500)
            assert page.evaluate("window.frameProbe?.submitted > 0"), "WebGPU unavailable or fallback active"
            page.mouse.move(420, 330)
            page.mouse.down(button="right")
            page.wait_for_timeout(160)

            def yaw():
                return page.evaluate("""() => new Promise(resolve => {
                    EmscriptenInstance.ExecuteLuaCode(
                        'return ParaCamera.GetAttributeObject():GetField("CameraRotY", 0)',
                        {}, r => resolve(r.result));
                })""")

            # The splash screen can still intercept input for a few seconds
            # after the scene stops blocking it. Prove the camera is live.
            initial = yaw()
            for i in range(20):
                page.mouse.up(button="right")
                page.mouse.move(420, 330)
                page.mouse.down(button="right")
                page.wait_for_timeout(100)
                page.mouse.move(440, 330)
                page.wait_for_timeout(200)
                before = yaw()
                if abs(before - initial) > 0.01:
                    break
            else:
                raise AssertionError("Camera did not respond before queue test")
            page.evaluate("frameProbe.hold = true")
            page.wait_for_function("frameProbe.held.length >= 2", timeout=3000)
            count = page.evaluate("frameProbe.submitted")
            page.mouse.move(470, 330)
            page.wait_for_timeout(150)
            assert abs(yaw() - before) > 0.01, "Input stalled behind presentation"
            assert page.evaluate("frameProbe.submitted") == count, "Queue grew beyond two frames"
            page.mouse.up(button="right")
            page.evaluate("frameProbe.resume()")
            page.wait_for_function("n => frameProbe.submitted >= n + 5", arg=count, timeout=2000)

            # Notifications lost on a device reset must not freeze the canvas.
            page.evaluate("frameProbe.hold = true")
            page.wait_for_function("frameProbe.held.length >= 2", timeout=3000)
            page.wait_for_function("frameProbe.held.length > 2", timeout=2000)
            page.evaluate("frameProbe.resume()")
            print("PASS: bounded WebGPU submissions, responsive camera and stalled queue recovery")
        finally:
            browser.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url")
    parser.add_argument("--executable")
    verify(**vars(parser.parse_args()))
