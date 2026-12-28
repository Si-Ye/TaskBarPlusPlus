"""Run short, reversible Windows taskbar tests on the actual session.
Only for an authorized interactive test slot. No input injection, Explorer
termination, desktop screenshots, clipboard access or configuration edits.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
from contextlib import contextmanager
from pathlib import Path
import time
import psutil
from live_power import H,k,u,shell,Appbar,appbar,display_info,known_apps,desktop_settings
from live_soak import owner, geometry

u.GetWindowLongW.argtypes=[H,c.c_int]
u.IsWindow.argtypes=[H]
u.MonitorFromWindow.argtypes=[H,w.DWORD]
u.MonitorFromWindow.restype=H
u.GetMonitorInfoW.argtypes=[H,c.c_void_p]
u.GetWindowRect.argtypes=[H,c.POINTER(w.RECT)]
u.IsWindowVisible.argtypes=[H]


class Monitor(c.Structure):
    _fields_=[("size",w.DWORD),("rect",w.RECT),("work",w.RECT),("flags",w.DWORD)]


def tray():
    return u.FindWindowExW(None,None,"Shell_TrayWnd",None)


def monitor():
    m=Monitor()
    m.size=c.sizeof(m)
    if not u.GetMonitorInfoW(u.MonitorFromWindow(tray(),1),c.byref(m)):
        raise c.WinError(c.get_last_error())
    return m.rect


def measure(pid):
    root=tray()
    screen=monitor()
    bounds=w.RECT()
    if not u.GetWindowRect(root,c.byref(bounds)):
        raise RuntimeError("taskbar temporarily unavailable")
    exposed=max(0,min(screen.bottom,bounds.bottom)-max(screen.top,bounds.top))
    count,shown,hits,tray_hits,left,right,height=geometry(pid)
    state=c.c_int()
    shell.SHQueryUserNotificationState(c.byref(state))
    return dict(auto=appbar()&1,exposed=exposed,children=count,shown=shown,hits=hits,system_hits=tray_hits,
                left=left,right=right,height=height,shell=state.value)


def controller(runtime):
    h=u.FindWindowExW(None,None,"TrafficMonitor_TaskBarPlusPlus",None)
    if not h:raise RuntimeError("no controller")
    current=psutil.Process(owner(h))
    if Path(current.exe())!=runtime.resolve(strict=True)/"TrafficMonitor.exe":
        raise RuntimeError("unexpected test instance")
    return current


def set_state(flags):
    data=Appbar()
    data.cb=c.sizeof(data)
    data.param=flags
    shell.SHAppBarMessage(10,c.byref(data))


def sample_for(pid,seconds):
    result=[]
    start=time.monotonic()
    while time.monotonic()-start<seconds:
        current=measure(pid)
        result.append(current)
        time.sleep(0.1)
    return result


class LastInput(c.Structure):
    _fields_=[("size",w.UINT),("stamp",w.DWORD)]


def last_input():
    info=LastInput()
    info.size=c.sizeof(info)
    if not u.GetLastInputInfo(c.byref(info)): raise c.WinError(c.get_last_error())
    return info.stamp


@contextmanager
def leave_tray_if_parked():
    """Auto-hide cannot collapse under a resting pointer. Do not compete with live input."""
    p=w.POINT()
    r=w.RECT()
    if not u.GetCursorPos(c.byref(p)) or not u.GetWindowRect(tray(),c.byref(r)):
        raise RuntimeError("Cannot establish current pointer and taskbar bounds")
    if not (r.left<=p.x<r.right and r.top-1<=p.y<r.bottom+1):
        yield
        return
    idle=(k.GetTickCount()-last_input())&0xffffffff
    if idle<3000 or any(u.GetAsyncKeyState(i)&0x8000 for i in (1,2,4,5,6,16,17,18)):
        raise RuntimeError("The user is interacting with the taskbar; no changes made")
    dest=(p.x,r.top-80)
    if not u.SetCursorPos(*dest):raise c.WinError(c.get_last_error())
    moved=last_input()
    try:
        time.sleep(.45)
        yield
    finally:
        now=w.POINT()
        if u.GetCursorPos(c.byref(now)) and (now.x,now.y)==dest and moved==last_input():
            u.SetCursorPos(p.x,p.y)
            print("Idle pointer restored",flush=True)
        else:print("New user input, no pointer restore",flush=True)


def hidden_test(host):
    before=appbar()
    baseline=measure(host.pid)
    print("BEFORE",before,baseline,flush=True)
    if before&1:
        raise RuntimeError("automatic hiding is already on; leave it unchanged")
    if baseline["children"]!=1 or not baseline["shown"]:
        raise RuntimeError("expected a visible host")
    readings=[]
    try:
        set_state(before|1)
        entered=time.monotonic()
        while time.monotonic()-entered<8:
            r=measure(host.pid)
            readings.append(r)
            if len(readings)>=6 and all(row["auto"] and row["exposed"]<=3 and not row["shown"] for row in readings[-6:]):
                break
            time.sleep(.12)
    finally:
        set_state(before)
        recovered=sample_for(host.pid,2.3)
        if appbar()!=before:
            set_state(before)
            recovered=sample_for(host.pid,1.5)
    print("HIDDEN",readings[-1],"samples",len(readings),flush=True)
    print("RESTORED",appbar(),recovered[-1],flush=True)
    if appbar()!=before:raise RuntimeError("Windows auto-hide setting has not reverted")
    if not host.is_running() or not all(row["children"]==1 and row["shown"] and row["hits"]==27 for row in recovered[-3:]):
        raise RuntimeError("no stable hit response after auto-hide")
    if not all(row["auto"] and row["exposed"]<=3 and not row["shown"] for row in readings[-5:]):
        raise RuntimeError("real taskbar did not collapse or app remained visible")
    print("PASS real auto-hide, hidden child, restored system flag and 27/27 hits",flush=True)


def fullscreen_test(host):
    """Normal unowned fullscreen Win32 test, no TOPMOST or global input."""
    from native_taskbar_events import WndClass, PROC, u, k
    from native_windows import g
    k.GetModuleHandleW.restype=H
    u.GetForegroundWindow.restype=H
    u.UnregisterClassW.argtypes=[w.LPCWSTR,H]
    g.CreateSolidBrush.argtypes=[w.DWORD]
    g.CreateSolidBrush.restype=H
    g.CreateFontW.restype=H
    u.FillRect.argtypes=[H,c.POINTER(w.RECT),H]
    u.DrawTextW.argtypes=[H,w.LPCWSTR,c.c_int,c.POINTER(w.RECT),w.UINT]
    u.GetDC.restype=H
    u.GetDC.argtypes=[H]
    g.SetBkMode.argtypes=[H,c.c_int]
    g.SetTextColor.argtypes=[H,w.DWORD]
    primary=monitor()
    module=k.GetModuleHandleW(None)
    running=True
    fill=g.CreateSolidBrush(0x342B23)
    font=g.CreateFontW(-34,0,0,0,500,0,0,0,1,0,0,5,0,"Microsoft YaHei UI")
    def paint(hwnd,secs):
        dc=u.GetDC(H(hwnd))
        r=w.RECT()
        u.GetClientRect(H(hwnd),c.byref(r))
        u.FillRect(dc,c.byref(r),fill)
        old=g.SelectObject(dc,font)
        g.SetBkMode(dc,1)
        g.SetTextColor(dc,0xfbf5ef)
        u.DrawTextW(dc,f"TaskBarPlusPlus  ·  全屏测试     {secs} 秒后自动返回     Esc 退出",-1,c.byref(r),1|4|32)
        g.SelectObject(dc,old)
        u.ReleaseDC(H(hwnd),H(dc))
    @PROC
    def procedure(h,msg,wp,lp):
        nonlocal running
        if msg==0x10 or (msg==0x100 and wp==27):
            running=False
            return 0
        if msg==0x14:return 1
        return u.DefWindowProcW(h,msg,wp,lp)
    wc=WndClass(0,procedure,0,0,module,None,None,fill,None,"TBPP.TransientFullscreenTest")
    if not u.RegisterClassW(c.byref(wc)):raise c.WinError(c.get_last_error())
    before=measure(host.pid)
    print("BEFORE",before,flush=True)
    assert before["shown"] and before["hits"]==27
    wnd=u.CreateWindowExW(0, wc.name, "TaskBarPlusPlus 全屏测试", 0x80000000,primary.left,primary.top,
                          primary.right-primary.left,primary.bottom-primary.top,None,None,module,None)
    if not wnd:raise c.WinError(c.get_last_error())
    observations=[]
    try:
        u.ShowWindow(H(wnd),1)
        u.UpdateWindow(H(wnd))
        u.SetForegroundWindow(H(wnd))
        start=time.monotonic()
        last=0
        msg=w.MSG()
        while running and time.monotonic()-start < 4:
            while u.PeekMessageW(c.byref(msg),None,0,0,1):
                u.TranslateMessage(c.byref(msg))
                u.DispatchMessageW(c.byref(msg))
            seconds=4-int(time.monotonic()-start)
            if last!=seconds:
                last=seconds
                paint(wnd,seconds)
            observation=measure(host.pid)
            observation["ours"]=int(u.GetForegroundWindow()==wnd)
            observations.append(observation)
            if len(observations)>5 and observations[-2]["ours"] and not observation["ours"]:break
            time.sleep(0.1)
    finally:
        u.DestroyWindow(H(wnd))
        u.UnregisterClassW(wc.name,H(module))
        g.DeleteObject(H(fill))
        g.DeleteObject(H(font))
    restored=sample_for(host.pid,2.2)[-1]
    valid=[o for o in observations if o["ours"]]
    print("FULLSCREEN",len(valid),"foreground samples out of",len(observations),
          "last",valid[-1] if valid else "not activated",flush=True)
    print("RESTORED",restored,flush=True)
    if not host.is_running() or restored["children"]!=1 or not restored["shown"] or restored["hits"]!=27:
        raise RuntimeError("no recovery after fullscreen")
    if len(valid)<6:
        raise RuntimeError("NOT VERIFIED: Windows did not keep the test application in front")
    if any(o["hits"] for o in valid[-4:]):
        raise RuntimeError("Taskbar content still in front of fullscreen target")
    print("PASS foreground fullscreen covers the whole monitor; host restores 27/27",flush=True)


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("runtime",type=Path)
    parser.add_argument("mode",choices=["inspect","auto","fullscreen"])
    args=parser.parse_args()
    host=controller(args.runtime)
    print("SHA256",hashlib.sha256(Path(host.exe()).read_bytes()).hexdigest(),flush=True)
    print("environment",display_info(),known_apps(),desktop_settings(),flush=True)
    if args.mode=="inspect":print(measure(host.pid))
    elif args.mode=="auto":
        with leave_tray_if_parked():hidden_test(host)
    else:fullscreen_test(host)


if __name__=="__main__":
    main()
