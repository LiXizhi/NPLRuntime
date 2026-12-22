"""Focus policy for the single-application X server in the V10 test VM."""
import ctypes as c
import os
import signal
import sys

# The minimal guest has no window manager. Watch the actual SDL window
# throughout its lifetime, including window recreation by the GL backend.
os.setgroups([])
os.setgid(1000)
os.setuid(1000)
x = c.CDLL('libX11.so.6')
x.XOpenDisplay.restype = c.c_void_p
display = c.c_void_p(x.XOpenDisplay(None))
if not display:
    raise SystemExit('No X11 display')
Window = c.c_ulong
x.XDefaultRootWindow.restype = Window
root = x.XDefaultRootWindow(display)
FOCUS_CHANGE = 1 << 21
SUBSTRUCTURE_NOTIFY = 1 << 19
PROPERTY_CHANGE = 1 << 22
POINTER_ROOT = 1
REVERT_TO_PARENT = 2


@c.CFUNCTYPE(c.c_int, c.c_void_p, c.c_void_p)
def on_error(_display, _event):
    # A mapped window can disappear between enumeration and selection.
    return 0


def game_window():
    parent, origin, count = Window(), Window(), c.c_uint()
    children = c.POINTER(Window)()
    if not x.XQueryTree(display, root, c.byref(origin), c.byref(parent),
                        c.byref(children), c.byref(count)):
        return None
    try:
        for i in reversed(range(count.value)):
            window = Window(children[i])
            name = c.c_char_p()
            if not x.XFetchName(display, window, c.byref(name)):
                # SDL can map the new window just before setting WM_NAME.
                x.XSelectInput(display, window, PROPERTY_CHANGE)
                continue
            title = name.value or b''
            x.XFree(name)
            if b'paracraft' not in title.lower():
                continue
            # XGetWindowAttributes writes the full native struct. Only
            # consider windows currently visible on this guest display.
            attrs = WindowAttributes()
            if (x.XGetWindowAttributes(display, window, c.byref(attrs))
                    and attrs.map_state == 2 and attrs.width >= 320 and attrs.height >= 200):
                return window
    finally:
        if children:
            x.XFree(children)


class WindowAttributes(c.Structure):
    _fields_ = [(k, c.c_int) for k in ('x', 'y', 'width', 'height', 'border', 'depth')] + [
        ('visual', c.c_void_p), ('root', Window), ('class_', c.c_int),
        ('bit_gravity', c.c_int), ('win_gravity', c.c_int), ('backing_store', c.c_int),
        ('planes', Window), ('pixel', Window), ('save_under', c.c_int),
        ('colormap', Window), ('map_installed', c.c_int), ('map_state', c.c_int),
        ('all_events', c.c_long), ('your_events', c.c_long), ('propagate', c.c_long),
        ('override_redirect', c.c_int), ('screen', c.c_void_p)]


x.XSetErrorHandler(on_error)
x.XSelectInput(display, root, FOCUS_CHANGE | SUBSTRUCTURE_NOTIFY)
# The VM host asks the user to save before requesting a normal client
# termination. The guest then runs its regular sync and power-off path.
client = int(sys.argv[1])
if client < 2:
    raise SystemExit('Missing client PID')
# Reserve only the emulated power key. In particular, leave Ctrl+F12
# and Ctrl+Shift+F12 for the game's BaseContext.
shutdown_key = x.XKeysymToKeycode(display, 0x1008ff2a)  # XF86PowerOff
if shutdown_key:
    x.XGrabKey(display, shutdown_key, 1 << 15, root, 0, 1, 1)  # AnyModifier
    print('VM_POWER_KEY', shutdown_key, flush=True)
event = (c.c_long * 24)()
while True:
    game = game_window()
    if game:
        x.XSelectInput(display, game, FOCUS_CHANGE)
        focus, revert = Window(), c.c_int()
        x.XGetInputFocus(display, c.byref(focus), c.byref(revert))
        # Leave WebViews, text fields and other real windows alone. Do
        # not grab the pointer, raise windows or move the cursor.
        if focus.value in (0, POINTER_ROOT, root):
            x.XSetInputFocus(display, game, REVERT_TO_PARENT, 0)
            x.XSync(display, 0)
            print('KEYBOARD_FOCUS_RESTORED', focus.value, game.value, flush=True)
    x.XNextEvent(display, event)
    if event[0] & 0xffffffff == 2:  # KeyPress for the single grab above
        print('VM_CLOSE_REQUEST', flush=True)
        os.kill(client, signal.SIGTERM)
        break
