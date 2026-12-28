"""Route native control messages to the verified installed application only.
This is not physical keyboard/mouse input. Do not capture or read user content.
No global input, clipboard access, menu selection or editing. Stop on user activity.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import time
import os

import psutil
from native_windows import H, window_for
from live_taskbar_modes import u, tray, owner, controller, measure, last_input, k
from live_soak import geometry

u.GetPropW.argtypes=[H,w.LPCWSTR]
u.GetPropW.restype=H
u.GetDlgItem.argtypes=[H,c.c_int]
u.GetDlgItem.restype=H
u.PostMessageW.argtypes=[H,w.UINT,c.c_size_t,c.c_ssize_t]
u.GetForegroundWindow.restype=H
u.IsWindowEnabled.argtypes=[H]


def await_once(query, seconds, label):
    end=time.monotonic()+seconds
    while time.monotonic()<end:
        result=query()
        if result:return result
        time.sleep(.05)
    raise RuntimeError(label)


def user_idle():
    if any(u.GetAsyncKeyState(key)&0x8000 for key in (1,2,4,5,6,16,17,18,27)):
        return False
    return ((k.GetTickCount()-last_input())&0xffffffff)>2600


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("runtime",type=Path)
    parser.add_argument("--cycles",type=int,default=2,choices=[1,2,3])
    parser.add_argument("--include-picker",action="store_true")
    args=parser.parse_args()
    runtime=args.runtime.resolve(strict=True)
    proc=controller(runtime)
    hwnd=u.FindWindowExW(None,None,"TrafficMonitor_TaskBarPlusPlus",None)
    assert hwnd and owner(hwnd)==proc.pid and u.IsWindowEnabled(hwnd)
    assert not window_for(proc.pid,"#32770",5200,wait=.15)
    assert not window_for(proc.pid,"#32768",wait=.15)
    if args.include_picker:
        private=Path(os.environ["APPDATA"])/"TaskBarPlusPlus"/"prompts.sqlite3"
        if not private.is_file() or private.with_name(private.name+".draft.json").exists():
            raise RuntimeError("Existing recovery or missing library. No menu test.")
        if u.FindWindowExW(None,None,"TBPPPromptLibraryWnd",None):
            raise RuntimeError("User panel is open. No test.")
    await_once(user_idle,12,"User is active; test not started")
    stamp=last_input()

    def guard():
        if not proc.is_running() or owner(hwnd)!=proc.pid or last_input()!=stamp:
            raise RuntimeError("User activity or host changed; stopped without further actions")

    def active_bar():
        guard()
        h=u.FindWindowExW(tray(),None,"#32770","TrafficMonitorTaskbarWindow")
        if not h or owner(h)!=proc.pid:return None
        return h if geometry(proc.pid)[:3]==(1,1,27) else None

    def owned_post(target, pid, msg, a=0, b=0):
        guard()
        if owner(target)!=pid:raise RuntimeError("different process")
        assert u.PostMessageW(target,msg,a,b)

    def picker(from_click):
        if u.FindWindowExW(None,None,"TBPPPromptLibraryWnd",None):
            raise RuntimeError("Another editor active")
        bar=await_once(active_bar,3,"no bar")
        if from_click:
            # A native message sequence at a tested client point, not SendInput.
            point=12|(10<<16)
            owned_post(bar,proc.pid,0x201,1,point)
            owned_post(bar,proc.pid,0x202,0,point)
        else:
            owned_post(hwnd,proc.pid,0x312,0x7101,3|(0x20<<16))
        def opened():
            h=u.FindWindowExW(None,None,"TBPPPromptLibraryWnd",None)
            if not h or not u.IsWindowVisible(h):return None
            if u.GetPropW(h,"TBPP.Controller")!=hwnd:return None
            app=psutil.Process(owner(h))
            if Path(app.exe())!=runtime/"PromptLibrary.exe" or app.ppid()!=proc.pid:return None
            if not u.IsWindowVisible(u.GetDlgItem(h,101)):return None
            return (h, app)
        h,p=await_once(opened,4,"no owned picker")
        foreground=u.GetForegroundWindow()==h
        time.sleep(.22)
        guard()
        if not u.IsWindowVisible(u.GetDlgItem(h,101)) or u.IsWindowVisible(u.GetDlgItem(h,111)):
            raise RuntimeError("Editing in progress; panel left alone")
        owned_post(h,p.pid,0x10)
        await_once(lambda:not p.is_running(),3,"panel did not exit")
        assert await_once(active_bar,3,"lost taskbar after picker")
        print("PASS", "native left click" if from_click else "hotkey notification",
              "owned search view, foreground",foreground,"closed, 27 hits",flush=True)

    print("BEFORE",measure(proc.pid),flush=True)
    for i in range(args.cycles):
        if args.include_picker:picker(True)
        bar=await_once(active_bar,2,"missing embedded host")
        point=12|(10<<16)
        owned_post(bar,proc.pid,0x204,2,point)
        owned_post(bar,proc.pid,0x205,0,point)
        popup=window_for(proc.pid,"#32768",wait=3)
        if not popup:raise RuntimeError("Missing real menu")
        time.sleep(.18)
        owned_post(bar,proc.pid,0x1F)
        await_once(lambda:not u.IsWindowVisible(popup),2,"popup did not close")
        bar=await_once(active_bar,3,"no bar after menu")
        owned_post(bar,proc.pid,0x111,32831)
        dialog=window_for(proc.pid,"#32770",5200)
        if not dialog:raise RuntimeError("Settings did not open")
        time.sleep(.18)
        front=u.GetForegroundWindow()==dialog
        owned_post(dialog,proc.pid,0x10)
        await_once(lambda:not u.IsWindow(dialog),3,"settings did not close")
        await_once(active_bar,3,"no bar after close")
        print("PASS right click, dismiss, settings foreground",front,"close, 27 hits, cycle",i+1,flush=True)
    if args.include_picker:picker(False)
    print("AFTER",measure(proc.pid),flush=True)


if __name__=="__main__":
    main()
