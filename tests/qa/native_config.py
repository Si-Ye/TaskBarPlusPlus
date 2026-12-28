"""Exercise real host INI reads, atomic replacement failure, recovery and session cancellation.
Uses only a fresh test profile in a nonvisible desktop. Nothing ends the Windows session.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
from pathlib import Path
import shutil
import tempfile
import time

from native_windows import H, k, u, native_process, private_desktop, send, window_for

k.CreateFileW.argtypes = [w.LPCWSTR, w.DWORD, w.DWORD, c.c_void_p, w.DWORD, w.DWORD, H]
k.CreateFileW.restype = H
parser = argparse.ArgumentParser()
parser.add_argument("runtime", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
args.runtime = args.runtime.resolve(strict=True)
args.output.mkdir(parents=True, exist_ok=True)

def check(condition, description):
    if not condition:
        raise AssertionError(description)
    print("PASS", description, flush=True)


def run(root, desk):
    exe = root / "TrafficMonitor.exe"
    shutil.copyfile(args.runtime / exe.name, exe)
    print("host", hashlib.sha256(exe.read_bytes()).hexdigest(), flush=True)
    cfg = root / "config.ini"
    (root / "global_cfg.ini").write_text("[config]\nportable_mode = true\n",encoding="utf8")
    body = ("[config]\nhide_main_window = true\nshow_task_bar_wnd = false\n"
            "[general]\nmonitor_time_span = 1000\nshow_notify_icon = true\ncheck_update_when_start = false\n"
            "[task_bar]\ntbar_display_item = 15\nup_string = \"↑ 中文上传 \"\n"
            "down_string = \"↓ 数值 \"\ndisable_d2d = true\n"
            "[modules]\nmonitor_enabled = true\nprompt_library_enabled = false\nportable_prompts = true\n"
            "advanced_sensors_enabled = false\ngpu_counters_enabled = false\nhwinfo_shared_enabled = false\n"
            "[native-test]\nmarker = 记录★\n")
    cfg.write_text(body,encoding="utf8")
    cls = "TrafficMonitor_TaskBarPlusPlus"
    # A failure to read must not turn into a first run, even if the file
    # becomes available again between the warning and process shutdown.
    for protected in (cfg, root / "global_cfg.ini"):
        original = protected.read_bytes()
        lock = k.CreateFileW(str(protected), 0x80000000, 0, None, 3, 0x80, None)
        if lock in (None, c.c_void_p(-1).value):
            raise c.WinError(c.get_last_error())
        try:
            with native_process(exe, desk, root, [], "#32770") as (notice, child):
                check(not window_for(child.pid, cls, wait=0.3), "no host with locked " + protected.name)
                k.CloseHandle(lock)
                lock = None
                u.PostMessageW(H(notice), 0x10, 0, 0)
                check(k.WaitForSingleObject(child.process, 3000) == 0, "blocked startup exits safely")
        finally:
            if lock:
                k.CloseHandle(lock)
        check(protected.read_bytes() == original, "no delayed replacement of " + protected.name)
    damaged = b"\xef\xbb\xbf[config]\n\xff=broken\n"
    cfg.write_bytes(damaged)
    with native_process(exe, desk, root, [], "#32770") as (notice, child):
        check(not window_for(child.pid, cls, wait=0.3), "malformed UTF-8 blocks startup")
        u.PostMessageW(H(notice), 0x10, 0, 0)
        check(k.WaitForSingleObject(child.process, 3000) == 0, "bad encoding exits safely")
    check(cfg.read_bytes() == damaged,"malformed configuration preserved")
    cfg.write_text(body,encoding="utf8")
    with native_process(exe, desk, root, [], cls) as (wnd, p):
        time.sleep(1.85)
        before = cfg.read_bytes()
        # Check the cancellation path using messages to our single test HWND.
        # No session broadcast or system shutdown call is made.
        check(send(wnd, 0x11, 0, 1) == 1, "session close query accepted")
        send(wnd, 0x16, 0, 1)
        check(cfg.read_bytes() == before and k.WaitForSingleObject(p.process, 0) != 0,
              "cancelled session does not save or shut down")
        # Permit reads and writes, deny delete/rename. A direct truncating write
        # would succeed and lose the original, so verify that no byte changes.
        handle = k.CreateFileW(str(cfg), 0x80000000, 3, None, 3, 0x80, None)
        if handle in (None, c.c_void_p(-1).value):
            raise c.WinError(c.get_last_error())
        try:
            assert u.PostMessageW(H(wnd), 0x111, 33670, 0)
            modal = window_for(p.pid,"#32770",wait=6)
            if not modal:
                seen = []
                h = None
                while True:
                    h = u.FindWindowExW(None,h,None,None)
                    if not h:
                        break
                    owner = w.DWORD()
                    if u.GetWindowThreadProcessId(h,c.byref(owner)) and owner.value == p.pid and u.IsWindowVisible(H(h)):
                        label = c.create_unicode_buffer(100)
                        u.GetClassNameW(H(h),label,100)
                        seen.append(label.value)
                print("test host visible classes", seen, "config unchanged", before==cfg.read_bytes(), flush=True)
            check(bool(modal) and not u.IsWindowEnabled(H(wnd)), "failed atomic replacement is reported")
            check(cfg.read_bytes() == before, "existing profile byte-identical on failed save")
            check(not list(root.glob("config.ini.tmp.*")), "failed staging file reclaimed")
            assert u.PostMessageW(H(modal),0x10,0,0)
            time.sleep(0.15)
        finally:
            k.CloseHandle(handle)
        send(wnd,0x111,33670)
        time.sleep(0.25)
        after = cfg.read_bytes()
        check(after != before and after.startswith(b"\xef\xbb\xbf"),"successful retry writes UTF-8 signature")
        text = after.decode("utf-8-sig")
        check("↑ 中文上传" in text and "↓ 数值" in text and "记录★" in text and "鈫" not in text,
              "no-BOM UTF-8 labels and unrelated section survive")
        check("advanced_sensors_enabled = false" in text, "new config contains the current switch")
        check(not list(root.glob("config.ini.tmp.*")), "no temp files after commit")
    with native_process(exe,desk,root,[],cls) as (wnd,p):
        time.sleep(1.5)
        send(wnd,0x111,33670)
        time.sleep(0.3)
        stored = cfg.read_text(encoding="utf-8-sig")
        check("advanced_sensors_enabled = true" in stored and "↑ 中文上传" in stored,
              "restart reads the preserved preferences")
    check(not list(root.glob("config.ini.tmp.*")), "clean exits")


with tempfile.TemporaryDirectory(dir=args.output.resolve()) as temp, private_desktop() as desktop:
    run(Path(temp), desktop)
