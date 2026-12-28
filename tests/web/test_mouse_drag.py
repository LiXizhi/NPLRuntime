"""Check that a single mouse move is consumed on exactly one Web Paracraft frame.

Run with a local flat grassland world URL. Use --half-rate to simulate a
30 Hz animation loop in a browser running at 60 Hz.
"""
import argparse
import math
import time
from statistics import median
from urllib.parse import parse_qs, urlsplit

from playwright.sync_api import sync_playwright


def check_gui(page, lua):
    # Check delivery to an actual NPL UI callback, excluding the browser's
    # own wait before dispatching the DOM event.
    page.evaluate("""() => {
        let start;
        window.delays = [];
        window.addEventListener("mousemove", () => start = performance.now(), true);
        EmscriptenInstance.OnMsg("dragProbe", () => {
            if (start !== undefined) window.delays.push(performance.now() - start);
            start = undefined;
        });
    }""")
    lua("""local bridge=NPL.load("(gl)script/apps/Aries/Creator/Game/Emscripten/Emscripten.lua")
        local panel=ParaUI.CreateUIObject("container","drag_probe","_fi",0,0,0,0)
        panel.zorder=10000
        panel:SetScript("onmousemove",function() bridge:SendMsg("dragProbe",{}) end)
        panel:AttachToRoot()
        return true""")
    for x in range(400, 640, 20):
        page.mouse.move(x, 320)
        page.wait_for_timeout(100)
    lua('ParaUI.Destroy("drag_probe"); return true')
    return page.evaluate("window.delays")


def check_drag_start(page, lua):
    # Dispatch both events in one browser task so SDL sees one batch.
    yaw = 'return ParaCamera.GetAttributeObject():GetField("CameraRotY",0)'
    start = lua(yaw)
    page.evaluate("""() => {
        const canvas = document.querySelector('#canvas');
        for (const [type, x] of [['mousedown', 480], ['mousemove', 520]]) {
            canvas.dispatchEvent(new MouseEvent(type, {
                clientX: x, clientY: 320, button: 2, buttons: 2, bubbles: true, cancelable: true
            }));
        }
    }""")
    page.wait_for_timeout(200)
    end = lua(yaw)
    page.evaluate("""() => document.querySelector('#canvas').dispatchEvent(new MouseEvent('mouseup',
        {clientX: 520, clientY: 320, button: 2, bubbles: true}))""")
    return math.remainder(end - start, math.tau)


# A desynchronized canvas can display a clear before the scene has drawn.
# Track draw bindings independently of the read binding used for blits.
PRESENT_PROBE = """(() => {
    const gl = WebGL2RenderingContext.prototype;
    const counters = window.frameCheck = {clears:0, exposed:0, blits:0};
    let drawingToCanvas = true;
    for (const name of ['bindFramebuffer', 'clear', 'blitFramebuffer']) {
        const method = gl[name];
        gl[name] = function(...args) {
            if (this.canvas.id === "canvas") {
                if (name === 'bindFramebuffer' && args[0] !== this.READ_FRAMEBUFFER)
                    drawingToCanvas = !args[1];
                if (name === 'clear' && (args[0] & this.COLOR_BUFFER_BIT)) {
                    counters.clears++;
                    if (drawingToCanvas) counters.exposed++;
                }
                if (name === 'blitFramebuffer' && drawingToCanvas) counters.blits++;
            }
            return method.apply(this, args);
        };
    }
})();"""


def verify(url, executable=None, half_rate=False):
    with sync_playwright() as pw:
        browser = pw.chromium.launch(executable_path=executable, args=["--enable-unsafe-swiftshader"])
        page = browser.new_page(viewport={"width": 1200, "height": 720})
        query = parse_qs(urlsplit(url).query)
        check_present = query.get("renderer") == ["opengl"] and query.get("lowLatency") == ["1"]
        if check_present:
            page.add_init_script(PRESENT_PROBE)
        if half_rate:
            page.add_init_script("""(() => {
                const next = requestAnimationFrame.bind(window);
                window.requestAnimationFrame = callback => next(() => next(callback));
            })()""")

        def lua(code):
            reply = page.evaluate("""code => new Promise((resolve, reject) => {
                const timer = setTimeout(() => reject(new Error("NPL timeout")), 10000);
                EmscriptenInstance.ExecuteLuaCode(code, {}, result => {
                    clearTimeout(timer);
                    resolve(result);
                });
            })""", code)
            assert reply.get("success"), reply
            return reply.get("result")

        try:
            page.goto(url, wait_until="domcontentloaded", timeout=120000)
            page.wait_for_function("window.EmscriptenInstance?.IsLoaded()", timeout=120000)
            deadline = time.monotonic() + 90
            while not lua("""return GameLogic and GameLogic.is_started == true
                    and not ParaCamera.GetAttributeObject():GetField("BlockInput", true)
                    and not ParaScene.GetAttributeObject():GetField("BlockInput", true)"""):
                assert time.monotonic() < deadline, "World did not become interactive"
                page.wait_for_timeout(200)
            page.wait_for_timeout(1500)
            if check_present:
                page.evaluate("Object.assign(frameCheck, {clears: 0, exposed: 0, blits: 0})")
            page.mouse.move(480, 320)
            page.wait_for_timeout(250)
            page.mouse.down(button="right")
            page.wait_for_timeout(200)
            smooth = lua("""local c=ParaCamera.GetAttributeObject()
                local p=commonlib.gettable("MouseDragProbe")
                p.samples={}
                p.timer=commonlib.Timer:new({callbackFunc=function()
                    local x,y=ParaUI.GetMousePosition()
                    if #p.samples < 240 then
                        p.samples[#p.samples+1]={ParaGlobal.timeGetTime(),x,y,
                            c:GetField("CameraRotY",0),c:GetField("CameraLiftupAngle",0)}
                    end
                end})
                p.timer:Change(1,1)
                return c:GetField("SmoothFramesNum",0)""")
            page.wait_for_timeout(180)
            for x, y in [(520, 320), (480, 320), (480, 335), (480, 320)]:
                page.mouse.move(x, y)
                page.wait_for_timeout(360)
            samples = lua("""local p=commonlib.gettable("MouseDragProbe")
                p.timer:Change()
                return p.samples""")
            page.mouse.up(button="right")
            page.wait_for_timeout(150)
            first_drag = check_drag_start(page, lua)
            delays = check_gui(page, lua)
            if check_present:
                stats = page.evaluate("""() => {
                    const canvas = document.getElementById('canvas');
                    const gl = canvas.getContext('webgl2');
                    return {...frameCheck, supported: !!canvas.paraBufferedPresent,
                        active: !!gl?.getContextAttributes()?.desynchronized};
                }""")
                print("WebGL presentation", stats)
                assert stats["supported"], "Build does not support buffered presentation"
                if stats["active"]:
                    assert stats["clears"] and stats["blits"] and not stats["exposed"], stats
                else:
                    print("Skipping presentation check because the browser declined desynchronized mode")
        finally:
            browser.close()

    moves = [i for i in range(1, len(samples)) if samples[i][1:3] != samples[i-1][1:3]]
    assert len(moves) == 4, (moves, samples[:4])
    interval = (samples[-1][0] - samples[0][0]) / (len(samples) - 1)
    print("SmoothFramesNum", smooth, "sample rate", round(1000 / interval, 1))
    assert len(delays) >= 10, delays
    print("Median DOM to GUI callback (ms)", round(median(delays), 2))
    tails = []
    for i, end in zip(moves, moves[1:] + [len(samples)]):
        axis = 3 if samples[i][1] != samples[i-1][1] else 4
        # A timer can see the new pointer before the scene animates the
        # camera. Count changes in angle, allowing that one sampling offset.
        changes = [k for k in range(i, end)
                   if abs(math.remainder(samples[k][axis] - samples[k-1][axis], math.tau)) > 0.0001]
        assert changes and changes[0] <= i + 1 and end - i >= 4, (i, changes)
        tails.append(samples[changes[-1]][0] - samples[changes[0]][0])
        delta = math.remainder(samples[end-1][axis] - samples[i-1][axis], math.tau)
        if i == moves[0]:
            print("Same-frame press and drag", round(first_drag, 4))
            assert abs(first_drag - delta) < 0.001, (first_drag, delta)
        print("angle", round(delta, 4), "frames with motion", len(changes))
    assert not any(tails), f"Trailing camera motion (ms): {tails}"
    # At half rate the synthetic throttle can itself defer input by a frame.
    if not half_rate:
        assert median(delays) < 0.75 * interval, delays
    print("PASS: responsive GUI and no repeated drag motion")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url")
    parser.add_argument("--executable")
    parser.add_argument("--half-rate", action="store_true")
    verify(**vars(parser.parse_args()))
