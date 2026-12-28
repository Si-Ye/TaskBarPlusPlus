"""Observe show/hide events of a single verified embedded taskbar child.

No desktop capture, keyboard or mouse input, titles, window contents or
other program identities. The hook is restricted to the installed host.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import datetime
from pathlib import Path
import time

import psutil
from live_soak import u, H, owner
from live_power import shell, power

callback_type = c.WINFUNCTYPE(None, H, w.DWORD, H, w.LONG, w.LONG, w.DWORD, w.DWORD)
u.SetWinEventHook.argtypes = [w.DWORD, w.DWORD, H, callback_type, w.DWORD, w.DWORD, w.DWORD]
u.SetWinEventHook.restype = H
u.UnhookWinEvent.argtypes = [H]
u.GetClientRect.argtypes = [H, c.POINTER(w.RECT)]
u.ClientToScreen.argtypes = [H, c.POINTER(w.POINT)]
u.IsIconic.argtypes = [H]
u.GetShellWindow.restype = H
u.GetDesktopWindow.restype = H
u.MonitorFromWindow.argtypes = [H, w.DWORD]
u.MonitorFromWindow.restype = H
u.GetMonitorInfoW.argtypes = [H, c.c_void_p]
u.PeekMessageW.argtypes = [c.POINTER(w.MSG), H, w.UINT, w.UINT, w.UINT]


class Monitor(c.Structure):
    _fields_ = [("size", w.DWORD), ("rect", w.RECT), ("work", w.RECT), ("flags", w.DWORD)]


def covers(tray, pid):
    window = u.GetForegroundWindow()
    if (not window or window in (tray, u.GetShellWindow(), u.GetDesktopWindow()) or owner(window) == pid
            or not u.IsWindowVisible(window) or u.IsIconic(window)):
        return False
    m = Monitor()
    m.size = c.sizeof(m)
    client = w.RECT()
    if not u.GetMonitorInfoW(u.MonitorFromWindow(tray, 2), c.byref(m)) or not u.GetClientRect(window, c.byref(client)):
        return None
    a, b = w.POINT(client.left, client.top), w.POINT(client.right, client.bottom)
    if not u.ClientToScreen(window, c.byref(a)) or not u.ClientToScreen(window, c.byref(b)):
        return None
    return (a.x <= m.rect.left and a.y <= m.rect.top and b.x >= m.rect.right and b.y >= m.rect.bottom)


def run(folder, seconds):
    host = u.FindWindowExW(None, None, "TrafficMonitor_TaskBarPlusPlus", None)
    process = psutil.Process(owner(host))
    if not host or Path(process.exe()) != folder / "TrafficMonitor.exe":
        raise RuntimeError("incorrect process")
    begin = time.monotonic()
    events = []
    def current():
        tray = u.FindWindowExW(None, None, "Shell_TrayWnd", None)
        if not tray:
            return None, None
        child = None
        while True:
            child = u.FindWindowExW(tray, child, "#32770", "TrafficMonitorTaskbarWindow")
            if not child or owner(child) == process.pid:
                return tray, child
    def record(tag):
        tray, bar = current()
        area = w.RECT()
        u.GetWindowRect(tray, c.byref(area))
        cover = covers(tray, process.pid)
        state = w.DWORD()
        result = shell.SHQueryUserNotificationState(c.byref(state))
        print(datetime.datetime.now().isoformat(timespec="milliseconds"), round(time.monotonic()-begin, 3),
              tag, "child", bool(bar), "visible", bool(bar and u.IsWindowVisible(bar)),
              "taskbar", bool(tray and u.IsWindowVisible(tray)), "height", area.bottom-area.top,
              "foreground_covers", cover, "shell", state.value if not result else "unknown",
              "power", power(), flush=True)
    @callback_type
    def on_change(hook, message, window, obj, child_id, tid, timestamp):
        if obj or child_id or not window:
            return
        tray, bar = current()
        if window == bar:
            events.append(message)
            record("show" if message==0x8002 else "hide")
    hook = u.SetWinEventHook(0x8002, 0x8003, None, on_change, process.pid, 0, 0)
    if not hook:
        raise c.WinError(c.get_last_error())
    try:
        record("initial")
        data = w.MSG()
        while time.monotonic()-begin < seconds:
            if not process.is_running():
                raise RuntimeError("host exited")
            remaining = seconds-(time.monotonic()-begin)
            u.MsgWaitForMultipleObjects(0, None, False, max(1, int(1000*min(remaining,10))), 0x4ff)
            while u.PeekMessageW(c.byref(data), None, 0, 0, 1):
                u.TranslateMessage(c.byref(data))
                u.DispatchMessageW(c.byref(data))
        record("final")
    finally:
        u.UnhookWinEvent(hook)
    print("observed", events.count(0x8003), "hide events and", events.count(0x8002), "show events")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("runtime", type=Path)
    parser.add_argument("--seconds", type=int, default=1200)
    args = parser.parse_args()
    if not 1 <= args.seconds <= 7200:
        raise ValueError("duration")
    run(args.runtime.resolve(strict=True), args.seconds)
