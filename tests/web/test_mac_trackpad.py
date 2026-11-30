"""Test macOS trackpad input against a locally served Web Paracraft world.

    python3 tests/web/test_mac_trackpad.py '<local world URL>'
"""
import argparse
import math
import time

from playwright.sync_api import sync_playwright


def lua(page, code):
    reply = page.evaluate(
        """code => new Promise(resolve => EmscriptenInstance.ExecuteLuaCode(code, {}, resolve))""",
        code,
    )
    assert reply.get("success"), reply
    return reply.get("result")


def camera(page):
    return lua(page, """
        local cam = ParaCamera.GetAttributeObject()
        return {
            yaw = cam:GetField("CameraRotY", 0),
            pitch = cam:GetField("CameraLiftupAngle", 0),
            distance = cam:GetField("CameraObjectDistance", 0)
        }
    """)


def wheel(page, x, y, dx, dy, *, pinch=False, momentum=False):
    return page.evaluate("""({x, y, dx, dy, pinch, momentum}) => {
        const event = new WheelEvent("wheel", {
            bubbles: true, cancelable: true, clientX: x, clientY: y,
            deltaX: dx, deltaY: dy, ctrlKey: pinch,
        });
        if (momentum) Object.defineProperty(event, "momentum", {value: true});
        return !Module.canvas.dispatchEvent(event);
    }""", dict(x=x, y=y, dx=dx, dy=dy, pinch=pinch, momentum=momentum))


def verify(url):
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(channel="chrome")
        try:
            page = browser.new_page(viewport={"width": 1200, "height": 800}, device_scale_factor=2)
            page.add_init_script(r"""
                if (!navigator.userAgent.includes("Macintosh")) {
                    const value = navigator.userAgent.replace(/\([^)]+\)/, "(Macintosh; Intel Mac OS X 10_15_7)");
                    Object.defineProperty(navigator, "userAgent", {value});
                }
            """)
            errors = []
            page.on("pageerror", lambda error: errors.append(str(error)))
            page.goto(url, wait_until="domcontentloaded")
            page.wait_for_function(
                """() => window.EmscriptenInstance?.IsLoaded() &&
                    typeof Module._WebTrackpadInput === 'function'""",
                timeout=120000,
            )
            x, y = 600, 400
            page.mouse.move(x, y)
            deadline = time.monotonic() + 120
            while lua(page, """
                local root = ParaUI.GetUIObject("root"):GetAttributeObject()
                local x, y = ParaUI.GetMousePosition()
                return GameLogic and GameLogic.is_started == true
                    and x > 0 and y > 0
                    and not ParaCamera.GetAttributeObject():GetField("BlockInput", true)
                    and not ParaScene.GetAttributeObject():GetField("BlockInput", true)
                    and not root:GetField("IsMouseOverScrollableUI", true)
            """) is not True:
                assert time.monotonic() < deadline, "World did not become interactive"
                page.wait_for_timeout(100)
            lua(page, """
                local cam = ParaCamera.GetAttributeObject()
                cam:SetField("CameraMode", 3)
                cam:SetField("EnableMouseRightDrag", true)
                cam:SetField("EnableMouseRightButton", true)
                cam:SetField("CameraObjectDistance", 8)
            """)
            page.wait_for_timeout(250)
            before = camera(page)
            assert wheel(page, x, y, 32, 20)
            page.wait_for_timeout(500)
            rotated = camera(page)
            assert abs(rotated["yaw"] - before["yaw"]) > 0.01, (before, rotated)
            assert abs(rotated["pitch"] - before["pitch"]) > 0.01, (before, rotated)
            assert math.isclose(rotated["distance"], before["distance"]), (before, rotated)

            page.mouse.move(x + 70, y + 55)
            page.wait_for_timeout(250)
            after_move = camera(page)
            assert math.isclose(after_move["yaw"], rotated["yaw"], abs_tol=0.005), (rotated, after_move)
            assert math.isclose(after_move["pitch"], rotated["pitch"], abs_tol=0.005), (rotated, after_move)
            assert lua(page, "return ParaUI.IsMousePressed(1)") is False

            assert wheel(page, x, y, 32, 20, momentum=True)
            page.wait_for_timeout(250)
            assert camera(page) == after_move

            assert wheel(page, x, y, 0, -25, pinch=True)
            zoomed = camera(page)
            assert math.isclose(zoomed["distance"], rotated["distance"] * math.exp(-0.25), rel_tol=0.001), zoomed
            assert wheel(page, x, y, 0, 25, pinch=True)
            page.wait_for_timeout(250)
            assert math.isclose(camera(page)["distance"], rotated["distance"], rel_tol=0.001)

            page.evaluate("""({x,y}) => {
                for (const [type, scale] of [["gesturestart", 1], ["gesturechange", 1.2], ["gestureend", 1.2]]) {
                    const event = new MouseEvent(type, {clientX:x, clientY:y, bubbles:true, cancelable:true});
                    Object.defineProperty(event, "scale", {value:scale});
                    if (Module.canvas.dispatchEvent(event)) throw new Error(type + " reached the browser");
                }
            }""", dict(x=x, y=y))
            assert math.isclose(camera(page)["distance"], rotated["distance"] / 1.2, rel_tol=0.001)

            lua(page, """
                _G.TrackpadProbe = { count = 0 }
                local panel = ParaUI.CreateUIObject("container", "trackpad_probe", "_ct", -100, -100, 200, 200)
                panel.zorder = 10000
                panel:SetScript("onmousewheel", function()
                    TrackpadProbe.count = TrackpadProbe.count + 1
                    TrackpadProbe.precise = mouse_wheel_precise == true
                    TrackpadProbe.pinch = mouse_wheel_pinch == true
                    TrackpadProbe.delta = mouse_wheel_y
                end)
                panel:SetScript("onmousehwheel", function()
                    TrackpadProbe.deltaX = mouse_wheel_x
                end)
                panel:AttachToRoot()
            """)
            page.mouse.move(x, y)
            before = camera(page)
            assert wheel(page, x, y, 8, 15)
            page.wait_for_timeout(250)
            probe = lua(page, """
                local root = ParaUI.GetUIObject("root"):GetAttributeObject()
                TrackpadProbe.active = root:GetDynamicField("TrackpadScrollActive", true)
                return TrackpadProbe
            """)
            assert probe == {
                "count": 1, "precise": True, "pinch": False, "delta": -45, "deltaX": -24, "active": False
            }, probe
            assert camera(page) == before
            assert wheel(page, x, y, 0, -25, pinch=True)
            page.wait_for_timeout(250)
            assert lua(page, "return TrackpadProbe.count") == 1
            lua(page, 'ParaUI.GetUIObject("root"):GetAttributeObject():SetDynamicField("EnableUIPinchZoom", true)')
            assert wheel(page, x, y, 0, -25, pinch=True)
            page.wait_for_timeout(250)
            probe = lua(page, "return TrackpadProbe")
            assert probe["count"] == 2 and probe["pinch"], probe
            assert camera(page) == before

            # A discrete pixel wheel event should still go through SDL.
            page.mouse.wheel(0, -100)
            page.wait_for_timeout(250)
            probe = lua(page, "return TrackpadProbe")
            assert probe["count"] == 3 and not probe["precise"] and not probe["pinch"], probe
            assert not errors, "\n".join(errors)
            print("Camera drag and release, momentum, both pinch formats, UI scrolling, and mouse wheel passed.")
        finally:
            browser.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("url")
    verify(parser.parse_args().url)
