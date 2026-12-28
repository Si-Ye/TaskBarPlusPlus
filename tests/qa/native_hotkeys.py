"""Private-desktop registration lifetime and WM_HOTKEY dispatch, without keyboard injection.
A first unmodified launch checks the default template. Every panel test uses a
separate portable library. No user clipboard or real application receives input.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
from pathlib import Path
import shutil
import tempfile
import time

import psutil
from native_windows import H, k, u, native_process, private_desktop, send
from native_first_frame import observe

u.RegisterHotKey.argtypes = [H, c.c_int, w.UINT, w.UINT]
u.UnregisterHotKey.argtypes = [H, c.c_int]
u.GetForegroundWindow.restype = H
u.GetPropW.argtypes = [H, w.LPCWSTR]
u.GetPropW.restype = H
HOST_CLASS = "TrafficMonitor_TaskBarPlusPlus"
KEYS = [(3, 0x20), (7, ord("P"))]


def check(value, label):
    if not value:
        raise AssertionError(label)
    print("PASS", label, flush=True)


def available(mods, vk):
    # Only used on a newly created, noninteractive desktop.
    if not u.RegisterHotKey(None, 0x313, mods, vk):
        return False
    if not u.UnregisterHotKey(None, 0x313):
        raise c.WinError(c.get_last_error())
    return True


def wait_for(fn, error, seconds=6):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(0.06)
    raise RuntimeError(error)


def run(folder, desktop, runtime):
    host = folder / "TrafficMonitor.exe"
    for file in ("TrafficMonitor.exe", "PromptLibrary.exe", "TrafficMonitorSensors.exe", "global_cfg.ini", "default_config.ini"):
        shutil.copyfile(runtime / file, folder / file)
    print("host", hashlib.sha256(host.read_bytes()).hexdigest(), flush=True)
    check(all(available(*key) for key in KEYS), "isolated hotkeys free before test")
    cfg = folder / "config.ini"
    with native_process(host,desktop,folder,[],HOST_CLASS) as (hwnd, proc):
        time.sleep(1.6)
        check(cfg.is_file(), "first launch creates portable configuration")
        text = cfg.read_text(encoding="utf-8-sig")
        check(all(value in text for value in ("prompt_library_enabled = true", "click_opens_prompts = true",
              "prompt_library_hotkey = Ctrl+Alt+Space", "tbar_display_item = 527", "↑", "↓",
              "gpu_auto_enabled = true", "gpu_counters_enabled = false")),
              "actual packaged template enabled, UTF-8 arrows preserved")
        check(not psutil.Process(proc.pid).children(), "no dedicated helper or panel on first idle launch")
        check(not any(available(*key) for key in KEYS), "both hotkeys registered")
    check(all(available(*key) for key in KEYS), "hotkeys released on exit")
    raw = cfg.read_text(encoding="utf-8-sig")
    check("portable_prompts = false" in raw, "normal default database location")
    raw = raw.replace("portable_prompts = false", "portable_prompts = true")
    cfg.write_text(raw,encoding="utf-8-sig")
    with native_process(host,desktop,folder,[],HOST_CLASS) as (hwnd,proc):
        target = psutil.Process(proc.pid)

        time.sleep(1.2)
        times = []
        for turn in range(6):
            check(not any(available(*key) for key in KEYS), f"hotkey registration cycle {turn+1}")
            start = time.perf_counter()
            assert u.PostMessageW(H(hwnd), 0x312, 0x7101, 3 | (0x20 << 16))
            flyout, frames = observe(None, start)
            owner = w.DWORD()
            assert u.GetWindowThreadProcessId(flyout, c.byref(owner))
            assert any(p.pid == owner.value and Path(p.exe()) == folder / "PromptLibrary.exe"
                       for p in target.children())
            check(len(frames) == 1, f"WM_HOTKEY stable geometry {frames}")
            times.append(frames[0][0])
            check((folder/"prompts.sqlite3").exists() and u.GetPropW(H(flyout),"TBPP.Controller") == hwnd,
                  "panel belongs to test controller and private database")
            send(hwnd, 0x111, 33669)
            wait_for(lambda: not target.children(), "host-controlled panel did not exit")
            check(all(available(*key) for key in KEYS), "both registrations released on disable")
            u.PostMessageW(H(hwnd), 0x312, 0x7101, 3 | (0x20 << 16))
            time.sleep(0.25)
            check(not target.children(), "disabled module ignores stale hotkey notification")
            send(hwnd, 0x111, 33669)
            time.sleep(0.18)
        print("WM_HOTKEY to first visible HWND detection (ms, includes cloaked time)", times, flush=True)
        check(k.WaitForSingleObject(proc.process,0) != 0,"controller remains alive")
    check(all(available(*key) for key in KEYS), "no retained hotkeys after all cycles")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("runtime", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.resolve()) as temp, private_desktop() as desk:
        run(Path(temp),desk,args.runtime.resolve(strict=True))
