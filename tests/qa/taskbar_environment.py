"""Read-only desktop preconditions. Never enumerate window titles, content or display pixels."""
import ctypes as c
from ctypes import wintypes as w
from native_windows import u, H
from collections import Counter

u.WindowFromPoint.argtypes = [w.POINT]
u.WindowFromPoint.restype = H
u.GetAncestor.argtypes = [H,w.UINT]
u.GetAncestor.restype = H
u.GetDesktopWindow.restype = H
u.GetForegroundWindow.restype = H
u.GetClassNameW.argtypes = [H,w.LPWSTR,c.c_int]
u.GetWindowLongW.argtypes = [H,c.c_int]
u.GetWindowLongW.restype = w.DWORD
wts = c.WinDLL("wtsapi32")
result = c.c_void_p()
n = w.DWORD()
if wts.WTSQuerySessionInformationW(None, w.DWORD(0xFFFFFFFF), 25, c.byref(result), c.byref(n)):
    try:
        if n.value >= 20:
            info = c.cast(result,c.POINTER(w.DWORD))
            if info[0] == 1:
                print("Session connection",info[3],"lock flag",info[4],"(0 locked, 1 unlocked)")
    finally:
        wts.WTSFreeMemory(result)
tray = u.FindWindowExW(None, None, "Shell_TrayWnd", None)
if not tray:
    raise RuntimeError("No shell on current desktop")
r=w.RECT()
assert u.GetWindowRect(tray,c.byref(r))
print("Taskbar visible",bool(u.IsWindowVisible(H(tray))), "size",r.right-r.left,r.bottom-r.top)
cls = c.create_unicode_buffer(128)
known = {"Shell_TrayWnd", "Shell_SecondaryTrayWnd", "WorkerW", "Progman", "LockScreenBackstopFrame",
         "Windows.UI.Core.CoreWindow", "Windows.UI.Composition.DesktopWindowContentBridge",
         "ApplicationFrameWindow", "Windows.UI.Input.InputSite.WindowClass", "#32769", "#32770"}
groups=Counter()
for x in range(1,50):
    hwnd = u.WindowFromPoint(w.POINT(r.left+(r.right-r.left)*x//50, (r.top+r.bottom)//2))
    root = u.GetAncestor(hwnd,2)
    if not root:
        groups["no root"]+=1
        continue
    u.GetClassNameW(root,cls,128)
    bounds=w.RECT()
    u.GetWindowRect(root,c.byref(bounds))
    label = cls.value if cls.value in known else "other root"
    groups[(label, "shell" if root==tray else "foreground" if root==u.GetForegroundWindow()
            else "desktop" if root==u.GetDesktopWindow() else "background",
            "topmost" if u.GetWindowLongW(root,-20)&8 else "normal",
            bounds.right-bounds.left,bounds.bottom-bounds.top)] += 1
print("Point coverage",groups)
