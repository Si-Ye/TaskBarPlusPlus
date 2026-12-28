"""Inspect the shell process in the current session. Never log other window text."""
from ctypes import wintypes as w
import ctypes as c
from collections import Counter
from pathlib import Path
import os
import psutil
from live_taskbar_modes import u, H, tray, owner, appbar

ENUM = c.WINFUNCTYPE(w.BOOL,H,c.c_ssize_t)
u.GetClassNameW.argtypes=[H,w.LPWSTR,c.c_int]
u.IsWindowVisible.argtypes=[H]


def shell_windows():
    hwnd=tray()
    if not hwnd: raise RuntimeError("Required Windows shell not found")
    pid=owner(hwnd)
    proc=psutil.Process(pid)
    if Path(proc.exe())!=Path(os.environ["WINDIR"])/"explorer.exe":
        raise RuntimeError("Shell process is not the expected Windows Explorer")
    counts=Counter()
    @ENUM
    def visit(h,unused):
        if not u.IsWindowVisible(h) or owner(h)!=pid:return True
        cls=c.create_unicode_buffer(160)
        u.GetClassNameW(h,cls,160)
        if cls.value in ("CabinetWClass","ExploreWClass"):counts["folders"]+=1
        if cls.value in ("#32770","OperationStatusWindow","ProgressDialog","FileOperationProgressSinkWindow",
                         "WorkerWDialog","DirectUIHWND","TaskDialog"):counts["potential-file-dialogs"]+=1
        if cls.value=="#32768":counts["active-menu"]+=1
        if cls.value in ("Shell_TrayWnd","Shell_SecondaryTrayWnd"):counts["shell-bars"]+=1
        return True
    if not u.EnumWindows(visit,0):raise c.WinError(c.get_last_error())
    return hwnd,proc,counts


def cursor_in_tray():
    p=w.POINT()
    r=w.RECT()
    if not u.GetCursorPos(c.byref(p)) or not u.GetWindowRect(tray(),c.byref(r)):return None
    return r.left<=p.x<r.right and r.top-1<=p.y<r.bottom+1


if __name__=="__main__":
    hwnd,proc,counts=shell_windows()
    foreground=u.GetForegroundWindow()
    name=c.create_unicode_buffer(80)
    u.GetClassNameW(foreground,name,80)
    print("shell foreground class",name.value if name.value in ("Shell_TrayWnd","Shell_SecondaryTrayWnd",
          "Progman","WorkerW","CabinetWClass","ExploreWClass","#32768","NotifyIconOverflowWindow") else "other")
    print("shell",dict(counts),"auto-hide",appbar()&1,"pointer in bar",cursor_in_tray(),
          "foreground in explorer",owner(u.GetForegroundWindow())==proc.pid)
