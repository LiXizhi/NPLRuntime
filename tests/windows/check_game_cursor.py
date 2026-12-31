#!/usr/bin/env python3
"""Check the live Win32 cursor on a freshly launched Paracraft CLI 530 client.

    py -3 -B tests/windows/check_game_cursor.py --pid 1234 --port 8099 --output arrow.png

Requires Pillow and a visible desktop. Brings the specified client to the front,
moves the pointer over the scene without clicking, then restores its position.
"""

import argparse
import base64
import ctypes as ct
from ctypes import wintypes as wt
import io
from pathlib import Path
import struct
import sys
import time

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "paracraft" / "release_qa"))
from paracraft_driver import ParacraftClient


ARROW = "Texture/blocks/Cursor/default.tga"
PACKAGED_ARROW = "script/apps/Aries/Desktop/Cursors/arrow.tga"
HAND = "Texture/kidui/main/cursor.tga"
PNG = "script/apps/Aries/Desktop/Cursors/hand.png"


class CursorInfo(ct.Structure):
    _fields_ = [("size", wt.DWORD), ("flags", wt.DWORD), ("cursor", wt.HANDLE),
                ("point", wt.POINT)]


class IconInfo(ct.Structure):
    _fields_ = [("icon", wt.BOOL), ("x", wt.DWORD), ("y", wt.DWORD),
                ("mask", wt.HBITMAP), ("color", wt.HBITMAP)]


user = ct.WinDLL("user32", use_last_error=True)
gdi = ct.WinDLL("gdi32", use_last_error=True)
user.GetForegroundWindow.restype = user.WindowFromPoint.restype = wt.HWND
user.GetDC.restype = wt.HDC
user.LoadCursorW.restype = wt.HANDLE
system_arrow = user.LoadCursorW(None, 32512)  # IDC_ARROW


def checked(result):
    if not result:
        raise ct.WinError(ct.get_last_error())
    return result


def read_cursor(hwnd):
    """Read Win32's active cursor. Engine screenshots omit hardware cursors."""
    info = CursorInfo(ct.sizeof(CursorInfo))
    checked(user.GetCursorInfo(ct.byref(info)))
    if user.GetForegroundWindow() != hwnd or user.WindowFromPoint(info.point) != hwnd:
        raise RuntimeError("The test window must remain in front and under the pointer")
    if info.flags != 1 or info.cursor == system_arrow:
        return None, "hidden or Windows IDC_ARROW"
    icon = IconInfo()
    checked(user.GetIconInfo(wt.HANDLE(info.cursor), ct.byref(icon)))
    try:
        if not icon.color:
            return None, "monochrome cursor"
        bitmap = wt.HBITMAP(icon.color)
        header = ct.create_string_buffer(40)  # BITMAPINFOHEADER
        struct.pack_into("<I", header, 0, 40)
        dc = wt.HDC(checked(user.GetDC(None)))
        try:
            checked(gdi.GetDIBits(dc, bitmap, 0, 0, None, header, 0))
            w, h = struct.unpack_from("<ii", header, 4)
            if (w, h) != (32, 32):
                return None, f"unexpected dimensions {w}x{h}"
            # Ask for top-down 32-bit BGRA, independently of TGA storage order.
            struct.pack_into("<IiiHH24x", header, 0, 40, w, -h, 1, 32)
            pixels = ct.create_string_buffer(w * h * 4)
            if gdi.GetDIBits(dc, bitmap, 0, h, pixels, header, 0) != h:
                raise ct.WinError(ct.get_last_error())
            return Image.frombytes("RGBA", (w, h), pixels.raw, "raw", "BGRA"), (icon.x, icon.y)
        finally:
            user.ReleaseDC(None, dc)
    finally:
        for handle in (icon.mask, icon.color):
            if handle:
                gdi.DeleteObject(wt.HBITMAP(handle))


def reference(client, path):
    # Read through the same virtual filesystem as the game, including packages.
    data = client.run_npl(f"""
        local f = ParaIO.open("{path}", "r")
        assert(f:IsValid(), "missing cursor {path}")
        local data = f:GetText(0, f:GetFileSize())
        f:close()
        return ParaMisc.base64(data)
    """)
    with Image.open(io.BytesIO(base64.b64decode(data))) as image:
        return image.convert("RGBA")


def check(hwnd, point, label, expected, hotspot):
    # A real motion requests WM_SETCURSOR on the window thread.
    deadline = time.monotonic() + 2
    offset = 0
    while time.monotonic() < deadline:
        checked(user.SetCursorPos(point.x + offset, point.y))
        offset ^= 1
        time.sleep(0.08)
        image, actual = read_cursor(hwnd)
        if image is not None and actual == hotspot:
            # Win32 may premultiply partially transparent pixels. Check the
            # entire alpha plane and all RGB channels where coverage is full.
            alpha = expected.getchannel("A")
            mask = alpha.point(lambda a: 255 if a == 255 else 0)
            if (image.getchannel("A").tobytes() == alpha.tobytes()
                    and Image.composite(image, expected, mask).tobytes() == expected.tobytes()):
                print(f"PASS {label}: 32x32 pixels, hotspot {actual}")
                return image
            actual = "pixel mismatch"
    raise RuntimeError(f"{label}: {actual}, expected 32x32 and hotspot {hotspot}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", type=int, required=True, help="PID of the test client")
    parser.add_argument("--port", type=int, default=8099)
    parser.add_argument("--output", type=Path, help="save the observed initial cursor as PNG")
    args = parser.parse_args()
    client = ParacraftClient(port=args.port)
    health = client.health() or {}
    if (args.pid <= 0 or health.get("pid") != args.pid or health.get("nplPort") != args.port
            or str(health.get("kpProjectId")) != "530" or not health.get("worldEntered")):
        parser.error("Expected the specified PID and port with project 530 loaded")
    state = client.run_npl('return {root=ParaUI.GetUIObject("root").cursor, '
                           'system=ParaUI.GetUseSystemCursor(), current=ParaUI.GetCursorFile()}')
    if (state["root"] not in (ARROW, PACKAGED_ARROW) or state["system"]
            or state.get("current") not in ("", state["root"])):
        raise RuntimeError(f"Expected a fresh 530 session with the default arrow: {state}")
    print(f"PID {args.pid}, port {args.port}, project 530, root {state['root']}")
    arrow, hand, png = (reference(client, path) for path in (state["root"], HAND, PNG))
    original = wt.POINT()
    checked(user.GetCursorPos(ct.byref(original)))
    client.invoke("bring_to_front")
    for _ in range(30):
        hwnd = user.GetForegroundWindow()
        pid = wt.DWORD()
        if hwnd and user.GetWindowThreadProcessId(wt.HWND(hwnd), ct.byref(pid)) and pid.value == args.pid:
            break
        time.sleep(0.05)
    else:
        raise RuntimeError("Could not focus the test process")
    rect = wt.RECT()
    checked(user.GetClientRect(wt.HWND(hwnd), ct.byref(rect)))
    center = wt.POINT(rect.right // 2, rect.bottom // 2)
    checked(user.ClientToScreen(wt.HWND(hwnd), ct.byref(center)))
    try:
        initial = check(hwnd, center, "initial arrow", arrow, (3, 4))
        if args.output:
            initial.save(args.output, "PNG")
        try:
            for path, expected, hotspot in ((HAND, hand, (3, 4)), (PACKAGED_ARROW, arrow, (3, 4)),
                                            (PNG, png, (1, 1))):
                client.run_npl(f'ParaUI.SetCursorFromFile("{path}", {hotspot[0]}, {hotspot[1]})')
                check(hwnd, center, path, expected, hotspot)
        finally:
            client.run_npl('ParaUI.SetCursorFromFile("", -1, -1)')
        check(hwnd, center, "restored arrow", arrow, (3, 4))
    finally:
        user.SetCursorPos(original.x, original.y)


if __name__ == "__main__":
    main()
