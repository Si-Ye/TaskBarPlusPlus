"""Test host settings and lifecycle on a new, nonvisible desktop, with portable fixtures."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import os
from pathlib import Path
import shutil
import tempfile
import time

from native_windows import H, click, k, native_process, private_desktop, require_visible_control, send, snapshot, u, window_for

parser = argparse.ArgumentParser()
parser.add_argument("runtime", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--theme", choices=["dark", "light", "default"], default="default")
args = parser.parse_args()
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=True)
os.environ["TBPP_THEME"] = args.theme
host_class = "TrafficMonitor_TaskBarPlusPlus"


def check(condition, label):
    if not condition:
        raise AssertionError(label)
    print("PASS", label, flush=True)


class ProcessEntry(c.Structure):
    _fields_ = [
        ("size", w.DWORD),
        ("count", w.DWORD),
        ("pid", w.DWORD),
        ("heap", c.c_size_t),
        ("module", w.DWORD),
        ("threads", w.DWORD),
        ("parent", w.DWORD),
        ("priority", w.LONG),
        ("flags", w.DWORD),
        ("image", w.WCHAR * 260),
    ]


class IO(c.Structure):
    _fields_ = [
        (key, c.c_ulonglong)
        for key in ("reads", "writes", "ops", "read_bytes", "write_bytes", "other_bytes")
    ]


k.CreateToolhelp32Snapshot.restype = H
k.OpenProcess.restype = H
k.GetProcessIoCounters.argtypes = [H, c.POINTER(IO)]


def helper_of(parent):
    h = k.CreateToolhelp32Snapshot(2, 0)
    if h == H(-1).value:
        raise c.WinError(c.get_last_error())
    try:
        entry = ProcessEntry()
        entry.size = c.sizeof(entry)
        ok = k.Process32FirstW(H(h), c.byref(entry))
        while ok:
            if entry.parent == parent and entry.image.lower() == "trafficmonitorsensors.exe":
                return entry.pid
            ok = k.Process32NextW(H(h), c.byref(entry))
        return 0
    finally:
        k.CloseHandle(h)


def verify_helper(parent):
    pid = helper_of(parent)
    check(pid != 0, "on-demand helper launched")
    process = k.OpenProcess(0x1000 | 0x100000 | 1, False, pid)
    if not process:
        raise c.WinError(c.get_last_error())
    try:
        start, end = IO(), IO()
        assert k.GetProcessIoCounters(process, c.byref(start))
        time.sleep(4.2)
        assert k.GetProcessIoCounters(process, c.byref(end))
        count = end.writes - start.writes
        check(2 <= count <= 5, "1000 ms subscription, helper writes over 4.2 s = " + str(count))
        assert k.TerminateProcess(process, 99) and k.WaitForSingleObject(process, 3000) == 0
    finally:
        k.CloseHandle(process)
    started = time.monotonic()
    while time.monotonic() - started < 9 and helper_of(parent) in (0, pid):
        time.sleep(0.12)
    check(helper_of(parent) not in (0, pid), "helper restart while settings open")


def settings(host, proc, group, folder):
    started = time.perf_counter()
    assert u.PostMessageW(H(host), 0x111, 32829, 0)
    wnd = window_for(proc.pid, "#32770", 5200)
    if not wnd:
        raise RuntimeError("Settings unavailable")
    try:
        first = u.GetDlgItem(wnd, 5201)
        ready = bool(first and u.IsWindowVisible(H(first)) and u.IsWindowEnabled(H(first)))
        # The presence of 5200 identifies this dialog before WM_INITDIALOG
        # has created and laid out the remaining navigation controls.
        for item in range(5200, 5205):
            require_visible_control(wnd, item)
        elapsed = time.perf_counter() - started
        check(elapsed < 3, f"all tabs ready in {elapsed:.3f}s; second tab ready at discovery={ready}")
        for i, name in enumerate(["taskbar", "sensors", "library", "appearance", "advanced"]):
            if i:
                click(wnd, 5200 + i)
            if i == 1 and group == 0:
                click(wnd, 5008)
                time.sleep(1.55)
                verify_helper(proc.pid)
                time.sleep(0.8)
            if i == 2:
                time.sleep(0.3)
                check(helper_of(proc.pid) == 0, "unused helper released")
            if group == 0:
                snapshot(wnd, "settings-" + name, folder)
                if i == 0:
                    snapshot(wnd, "settings-taskbar-repeat", folder)
        click(wnd, 5200)
        if group == 0:
            click(wnd, 5006)
    finally:
        u.PostMessageW(H(wnd), 0x10, 0, 0)
    time.sleep(0.18)
    check(not u.IsWindow(H(wnd)), f"close settings cycle {group+1}")


def suite(folder):
    # This host smoke has no Shell. Taskbar geometry is verified separately.
    for name in ["TrafficMonitor.exe", "TrafficMonitorSensors.exe"]:
        shutil.copyfile(args.runtime / name, folder / name)
    (folder / "global_cfg.ini").write_text("[config]\nportable_mode = true\n", encoding="utf8")
    config = folder / "config.ini"
    config.write_text(
        "[config]\nhide_main_window = true\nshow_task_bar_wnd = false\n"
        "[general]\nmonitor_time_span = 1000\nshow_notify_icon = true\n"
        "[task_bar]\ntbar_display_item = 15\ntaskbar_compress_spacing = true\n"
        "[modules]\nmonitor_enabled = true\nprompt_library_enabled = false\n"
        "advanced_sensors_enabled = false\ngpu_counters_enabled = false\n",
        encoding="utf8",
    )
    exe = folder / "TrafficMonitor.exe"
    print("Host SHA256", hashlib.sha256(exe.read_bytes()).hexdigest(), args.theme, flush=True)
    with private_desktop() as desktop:
        with native_process(exe, desktop, folder, [], host_class) as (window, p):
            time.sleep(1.6)
            check(k.WaitForSingleObject(p.process, 0) != 0, "host running")
            check(helper_of(p.pid) == 0, "no helper during basic monitoring")
            for turn in range(3):
                settings(window, p, turn, out)
            assert u.PostMessageW(H(window), 0x111, 33405, 0)
            order = window_for(p.pid, "#32770", 1017)
            check(bool(order), "open metric selector")
            require_visible_control(order, 1017)
            listing = u.GetDlgItem(order, 1017)
            check(send(listing, 0x18B) >= 19, "advanced metrics listed")
            for control in (1136, 1137, 1118, 1, 2):
                item = u.GetDlgItem(order, control)
                rect = w.RECT()
                check(item and u.IsWindowVisible(H(item)) and u.GetWindowRect(H(item), c.byref(rect))
                      and rect.right > rect.left and rect.bottom > rect.top,
                      f"visible selector button {control}")
            check(send(listing, 0x188) == 0, "first metric selected")
            click(order, 1137)
            check(send(listing, 0x188) == 1, "reorder down")
            click(order, 1136)
            check(send(listing, 0x188) == 0, "reorder up")
            click(order, 1118)
            check(send(listing, 0x188) == 0, "restore metric order")
            snapshot(order, "metrics", out)
            snapshot(order, "metrics-repeat", out)
            click(order, 2)
            elapsed = []
            for _ in range(6):
                start = time.perf_counter()
                send(window, 0x111, 33666)
                elapsed.append(time.perf_counter() - start)
                time.sleep(0.35)
                send(window, 0x111, 33666)
                time.sleep(0.075)
            check(
                max(elapsed) < 1.0,
                f"6 stop/restart cycles, longest pause command {max(elapsed)*1000:.0f} ms",
            )
            send(window, 0x111, 33666)
            time.sleep(0.65)
            check(k.WaitForSingleObject(p.process, 0) != 0, "tray host survives pause")
        text = config.read_text(encoding="utf-8-sig")
        check("monitor_enabled = false" in text, "paused config persisted")
        check("taskbar_compress_spacing = false" in text, "settings change persisted")
        check("advanced_sensors_enabled = true" in text, "advanced switch persisted")
        with native_process(exe, desktop, folder, [], host_class) as (window, p):
            time.sleep(1.3)
            check(helper_of(p.pid) == 0, "no helper with no subscriptions after restart")
            send(window, 0x111, 33666)
            time.sleep(0.8)
        check(
            "monitor_enabled = true" in config.read_text(encoding="utf-8-sig"),
            "restart read persisted switch",
        )


with tempfile.TemporaryDirectory(dir=out) as temp:
    suite(Path(temp))
