"""Exercise actual taskbar handlers in a private desktop with a minimal shell fixture.
No Explorer process, user settings, desktop input, user clipboard or real prompt DB is touched.
Passing here does not demonstrate real Explorer restart, sleep, auto-hide or hardware input.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
from pathlib import Path
import shutil
import sys
import tempfile
import time

import psutil

from native_windows import H, k, u, native_process, private_desktop, send, window_for

PROC = c.WINFUNCTYPE(c.c_ssize_t, w.HWND, w.UINT, c.c_size_t, c.c_ssize_t)
u.DefWindowProcW.argtypes = [H, w.UINT, c.c_size_t, c.c_ssize_t]
u.DefWindowProcW.restype = c.c_ssize_t
u.CreateWindowExW.restype = H
u.CreateWindowExW.argtypes = [w.DWORD, w.LPCWSTR, w.LPCWSTR, w.DWORD, c.c_int, c.c_int, c.c_int, c.c_int,
                              H, H, H, c.c_void_p]
u.RegisterWindowMessageW.argtypes = [w.LPCWSTR]
u.GetParent.restype = H
k.GetModuleHandleW.restype = H
u.GetUserObjectInformationW.argtypes = [H, c.c_int, c.c_void_p, w.DWORD, c.POINTER(w.DWORD)]


class WndClass(c.Structure):
    _fields_ = [("style", w.UINT), ("callback", PROC), ("extra", c.c_int), ("window_bytes", c.c_int),
                ("module", H), ("icon", H), ("cursor", H), ("brush", H), ("menu", w.LPCWSTR), ("name", w.LPCWSTR)]


def assert_test_desktop():
    name = c.create_unicode_buffer(120)
    used = w.DWORD()
    obj = u.GetThreadDesktop(k.GetCurrentThreadId())
    if not u.GetUserObjectInformationW(obj, 2, name, c.sizeof(name), c.byref(used)) or not name.value.startswith("TBPP.Native."):
        raise RuntimeError("This fixture only runs on a private TBPP test desktop")


def fixture():
    assert_test_desktop()
    module = k.GetModuleHandleW(None)
    widgets = {}
    refuse_notifications = False
    notify_count = 0
    width = max(1200, u.GetSystemMetrics(0))
    height = u.GetSystemMetrics(1)

    @PROC
    def window_proc(hwnd, msg, wp, lp):
        nonlocal refuse_notifications, notify_count
        if msg == 2 and hwnd == widgets.get("Shell_TrayWnd"):
            u.PostQuitMessage(0)
        if hwnd == widgets.get("Shell_TrayWnd") and msg == 0x8004:
            refuse_notifications = bool(wp)
            notify_count = 0
            return 1
        if hwnd == widgets.get("Shell_TrayWnd") and msg == 0x8005:
            return notify_count
        if hwnd == widgets.get("Shell_TrayWnd") and msg == 0x004a:
            # Accept or reject WM_COPYDATA without inspecting its payload.
            notify_count += 1
            return 0 if refuse_notifications else 1
        if msg == 0x8001:
            # Simulate a growing or shrinking group of left-side widgets.
            return u.MoveWindow(H(widgets["Widgets"]), 0, 0, int(wp), 60, True)
        if msg == 0x8002:
            return u.MoveWindow(H(widgets["Shell_TrayWnd"]), 0, height - (2 if wp else 60), width, 60, True)
        if msg == 0x8003 and hwnd == widgets.get("Shell_TrayWnd"):
            # This fixture runs on a private test desktop, never Explorer.
            time.sleep(2.4)
            return 1
        return u.DefWindowProcW(hwnd, msg, wp, lp)

    def create(cls, left, top, size, parent=None):
        wc = WndClass(0, window_proc, 0, 0, module, None, None, None, None, cls)
        if not u.RegisterClassW(c.byref(wc)):
            raise c.WinError(c.get_last_error())
        hwnd = u.CreateWindowExW(0x80, cls, cls, 0x50000000 if parent else 0x90000000,
                                 left, top, size, 60, parent, None, module, None)
        if not hwnd:
            raise c.WinError(c.get_last_error())
        widgets[cls] = hwnd
        return hwnd

    shell = create("Shell_TrayWnd", 0, height - 60, width)
    if "--no-bridge" not in sys.argv:
        create("Windows.UI.Composition.DesktopWindowContentBridge", 0, 0, width, shell)
    create("TrayNotifyWnd", width - 250, 0, 250, shell)
    create("Widgets", 0, 0, 106, shell)
    create("Start", 655, 0, 50, shell)
    create("Search", 705, 0, 120, shell)
    create("MSTaskSwWClass", 825, 0, max(40, width - 1075), shell)
    msg = w.MSG()
    while u.GetMessageW(c.byref(msg), None, 0, 0) > 0:
        u.TranslateMessage(c.byref(msg))
        u.DispatchMessageW(c.byref(msg))


def wait(fn, description, seconds=5):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = fn()
        if value:
            return value
        time.sleep(0.055)
    raise RuntimeError(description)


def suite(folder, desktop, args):
    assert_test_desktop()
    for name in ("TrafficMonitor.exe", "PromptLibrary.exe", "TrafficMonitorSensors.exe"):
        shutil.copyfile(args.runtime / name, folder / name)
    print("host", hashlib.sha256((folder / "TrafficMonitor.exe").read_bytes()).hexdigest(), flush=True)
    if args.demand and args.no_bridge:
        raise ValueError("sensor and plugin-only fixtures need different item masks")
    mask = 4194319 if args.demand else 15
    (folder / "global_cfg.ini").write_text("[config]\nportable_mode = true\n", encoding="utf8")
    (folder / "config.ini").write_text(
        "[general]\nshow_notify_icon = true\nmonitor_time_span = 1000\ncheck_update_when_start = false\n"
        "[config]\nhide_main_window = true\nshow_task_bar_wnd = true\n"
        "[task_bar]\n" + ("tbar_display_item = 0\nplugin_display_item = absent-qa-item\n" if args.no_bridge else
                             f"tbar_display_item = {mask}\n") + "task_bar_wnd_on_left = true\nhorizontal_arrange = false\n"
        "double_click_action = 3\ntaskbar_layout_engine = true\ndisable_d2d = true\n"
        "[modules]\nprompt_library_enabled = false\nclick_opens_prompts = true\nportable_prompts = true\n"
        f"advanced_sensors_enabled = {str(args.demand).lower()}\ngpu_counters_enabled = false\nhwinfo_shared_enabled = false\n",
        encoding="utf8")
    cmd = ["-B", str(Path(__file__).resolve()), "--fixture"]
    if args.no_bridge:
        cmd.append("--no-bridge")
    with native_process(Path(sys.executable), desktop, folder, cmd,
                        "Shell_TrayWnd") as (tray, fixture_proc):
        with native_process(folder / "TrafficMonitor.exe", desktop, folder, [],
                            "TrafficMonitor_TaskBarPlusPlus") as (controller, proc):
            host = psutil.Process(proc.pid)

            def helper_count():
                result=0
                for child in host.children():
                    try:
                        if Path(child.exe()) == folder / "TrafficMonitorSensors.exe":
                            result+=1
                    except psutil.NoSuchProcess:
                        pass
                return result

            def find_bar():
                child = u.FindWindowExW(tray, None, "#32770", "TrafficMonitorTaskbarWindow")
                pid = w.DWORD()
                if child and u.IsWindowVisible(H(child)) and u.GetWindowThreadProcessId(child, c.byref(pid)) and pid.value == proc.pid:
                    return child

            def position():
                child = find_bar()
                r = w.RECT()
                return (r.left, r.right) if child and u.GetWindowRect(child, c.byref(r)) else (-1, -1)

            def panel():
                for child in host.children():
                    try:
                        if Path(child.exe()) == folder / "PromptLibrary.exe":
                            return window_for(child.pid, "TBPPPromptLibraryWnd", 101, wait=1)
                    except psutil.NoSuchProcess:
                        continue
                return None

            bar = wait(find_bar, "no visible child on synthetic taskbar", 9)
            print("PASS embedded fixture", position(), flush=True)
            if args.retry_icon:
                send(controller,0x111,33666)
                wait(lambda: not find_bar(),"monitor pause failed")
                time.sleep(.5)
                assert send(tray,0x8004,1)
                send(controller,u.RegisterWindowMessageW("TaskbarCreated"))
                wait(lambda: send(tray,0x8005)>0,"no notification icon registration attempt")
                print("PASS shell declined first icon registration",flush=True)
                assert send(tray,0x8004,0)
                wait(lambda: send(tray,0x8005)>0,"missing notification icon retry while paused",4)
                time.sleep(.2)
                count=send(tray,0x8005)
                time.sleep(1.3)
                assert count==send(tray,0x8005) and not find_bar()
                print("PASS icon retry succeeded without starting monitor or repeating",flush=True)
                send(controller,0x111,33666)
                bar=wait(find_bar,"taskbar missing after resuming monitor")
            if args.demand:
                wait(lambda: helper_count()==1,"visible disk read metric lacks helper")
                print("PASS visible metric subscribes to one independent helper",flush=True)
            if args.stall:
                # A TaskbarCreated handler must not call the stalled foreign
                # window inline, including indirectly via Shell_NotifyIcon.
                target = w.DWORD()
                u.GetWindowThreadProcessId(tray, c.byref(target))
                if target.value != fixture_proc.pid:raise RuntimeError("not the fixture")
                time.sleep(args.stable_for)
                send(controller, 0)
                assert u.PostMessageW(H(tray), 0x8003, 0, 0)
                time.sleep(args.notify_after)
                started=time.monotonic()
                send(controller, 0)
                initial=time.monotonic()-started
                print(f"Pre-notification WM_NULL reply {initial:.3f}s",flush=True)
                started=time.monotonic()
                if not args.no_notice:
                    send(controller, u.RegisterWindowMessageW("TaskbarCreated"))
                elapsed=time.monotonic()-started
                pauses=[]
                for n in range(23):
                    begin=time.monotonic()
                    send(controller, 0)
                    pauses.append(time.monotonic()-begin)
                    time.sleep(.12)
                print(f"TaskbarCreated reply {elapsed:.3f}s; max WM_NULL {max(pauses):.3f}s",flush=True)
                wait(lambda: find_bar() and (args.no_notice or find_bar()!=bar),"no recovery after delayed parent",8)
                if max(initial,elapsed,max(pauses))>.45:raise RuntimeError("controller blocked on a stalled shell")
                print("PASS responsive controller during delayed shell",flush=True)
            for size in (160, 290, 125):
                assert send(tray, 0x8001, size)
                wait(lambda: size <= position()[0] <= size + 8 and position()[1] <= 655,
                     "widget overlap or lost leftmost slot after resizing")
                print("PASS widget width", size, position(), flush=True)
            for i in range(3):
                assert send(tray, 0x8002, 1)
                wait(lambda: not find_bar(), "visible child on a 2px hidden taskbar")
                if args.demand:wait(lambda: helper_count()==0,"helper still active behind collapsed taskbar")
                assert send(tray, 0x8002, 0)
                wait(find_bar, "child missing after expanding taskbar")
                if args.demand:wait(lambda: helper_count()==1,"no helper after restoring visible metric")
            print("PASS 3 collapsed/expanded geometry cycles", flush=True)
            if args.demand:
                send(controller,0x02B1,7,0)
                wait(lambda: not find_bar() and helper_count()==0,"locked session retained graphics or sensor demand")
                send(controller,0x218,4,0)
                send(controller,0x218,18,0)
                time.sleep(.7)
                assert not find_bar() and not helper_count()
                send(controller,0x02B1,8,0)
                wait(lambda: find_bar() and helper_count()==1,"unlock did not restore display and helper")
                print("PASS simulated WTS lock, power notifications while locked and unlock",flush=True)
            point = 8 | (10 << 16)
            for turn in range(args.cycles):
                bar = wait(find_bar, "lost bar before interaction")
                send(bar, 0x201, 1, point)
                send(bar, 0x202, 0, point)
                flyout = wait(panel, "single click did not open panel")
                assert (folder / "prompts.sqlite3").is_file()
                u.PostMessageW(H(flyout), 0x10, 0, 0)
                wait(lambda: not u.IsWindow(H(flyout)), "panel stuck")
                send(bar, 0x204, 2, point)
                assert u.PostMessageW(H(bar), 0x205, 0, point)
                menu = window_for(proc.pid, "#32768", wait=3)
                if not menu:
                    raise RuntimeError("missing native popup menu")
                u.PostMessageW(H(bar), 0x001F, 0, 0)
                wait(lambda: not u.IsWindowVisible(H(menu)), "menu dismissal failed")
                assert find_bar() == bar
                send(bar, 0x201, 1, point)
                send(bar, 0x202, 0, point)
                u.PostMessageW(H(bar), 0x203, 1, point)
                u.PostMessageW(H(bar), 0x202, 0, point)
                settings = window_for(proc.pid, "#32770", 5200)
                if not settings:
                    raise RuntimeError("double click did not open settings")
                u.PostMessageW(H(settings), 0x10, 0, 0)
                wait(lambda: not u.IsWindow(H(settings)), "settings did not close")
                time.sleep(u.GetDoubleClickTime() / 1000 + 0.07)
                assert not panel() and find_bar()
                print("PASS click, menu, double click, settings", turn + 1, flush=True)
            for turn in range(3):
                before = find_bar()
                send(controller, u.RegisterWindowMessageW("TaskbarCreated"))
                wait(lambda: find_bar() and before != find_bar(), "TaskbarCreated did not refresh child")
                print("PASS TaskbarCreated message", turn + 1, flush=True)
            for event in (4, 18, 7):
                send(controller, 0x218, event)
            wait(find_bar, "synthetic power messages lost taskbar")
            print("PASS suspend/resume messages, synthetic desktop only", flush=True)
            assert host.is_running() and k.WaitForSingleObject(fixture_proc.process, 0) != 0
        if args.no_bridge:
            saved = (folder / "config.ini").read_text(encoding="utf-8-sig")
            assert "tbar_display_item = 1" in saved.splitlines() and "absent-qa-item" in saved
            print("PASS no XAML bridge, unavailable plugin retained and native fallback persisted", flush=True)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--fixture"]:
        fixture()
    else:
        parser = argparse.ArgumentParser()
        parser.add_argument("runtime", type=Path)
        parser.add_argument("output", type=Path)
        parser.add_argument("--cycles", type=int, default=5)
        parser.add_argument("--no-bridge", action="store_true")
        parser.add_argument("--stall", action="store_true")
        parser.add_argument("--retry-icon", action="store_true")
        parser.add_argument("--stable-for", type=float, default=0.0)
        parser.add_argument("--notify-after", type=float, default=.15)
        parser.add_argument("--no-notice", action="store_true")
        parser.add_argument("--demand", action="store_true")
        args = parser.parse_args()
        args.runtime = args.runtime.resolve(strict=True)
        args.output.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=args.output.resolve()) as temp, private_desktop() as desk:
            suite(Path(temp), desk, args)
        print("PASS normal exit")
