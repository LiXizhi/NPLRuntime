import ctypes as c,time
x=c.CDLL("libX11.so.6")
x.XOpenDisplay.restype=c.c_void_p
d=c.c_void_p(x.XOpenDisplay(None))
assert d.value
def focus():
 w=c.c_ulong()
 revert=c.c_int()
 x.XGetInputFocus(d,c.byref(w),c.byref(revert))
 return w.value
def pointer():
 root=c.c_ulong(x.XDefaultRootWindow(d)); out=[c.c_int(0) for i in range(5)]
 r=c.c_ulong(); child=c.c_ulong()
 assert x.XQueryPointer(d,root,c.byref(r),c.byref(child),*[c.byref(n) for n in out])
 return (out[0].value,out[1].value)
w=focus()
assert w>1
first=pointer()
print("FOCUS_BEGIN",w,first,flush=True)
root=x.XDefaultRootWindow(d)
x.XCreateSimpleWindow.restype=c.c_ulong
popup=c.c_ulong(x.XCreateSimpleWindow(d,root,20,20,160,100,0,0,0))
x.XMapWindow(d,popup)
x.XSetInputFocus(d,popup,2,0)
x.XSync(d,0)
time.sleep(.6)
assert focus()==popup.value
x.XDestroyWindow(d,popup)
for i,target in enumerate((root,0,1,0)):
 if i:
  x.XSetInputFocus(d,c.c_ulong(target),2,0)
 x.XSync(d,0)
 for tick in range(40):
  time.sleep(.05)
  if focus()==w:break
 assert focus()==w, (target,focus(),w)
 assert pointer()==first
 print("STEP",i,target,focus(),pointer(),flush=True)
print("KEYBOARD_RECOVERY_OK",flush=True)
print("FOCUS_STABLE_OK",flush=True)
x.XCloseDisplay(d)
