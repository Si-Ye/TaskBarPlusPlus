"""Operate real settings menus in a private desktop. All counters are synthetic."""
import argparse
from ctypes import wintypes as w
import ctypes as c
import os
from pathlib import Path
import shutil
import sys
import tempfile
import time
import psutil

from native_windows import H, u, click, native_process, private_desktop, require_visible_control, send, window_for
from native_taskbar_events import assert_test_desktop, wait
from native_gpu import label, helper

u.GetMenuState.argtypes = [H, w.UINT, w.UINT]
u.GetMenuState.restype = w.UINT


def choose(settings, pid, index):
    assert_test_desktop()
    control = require_visible_control(settings, 5009)
    assert u.PostMessageW(H(control), 0xF5, 0, 0)
    popup = window_for(pid, "#32768", wait=3)
    assert popup, "GPU mode popup did not open"
    try:
        # The native menu runs its own message loop. Post only to this
        # verified test process and desktop, never to the system input queue.
        owner = w.DWORD()
        assert u.GetWindowThreadProcessId(popup, c.byref(owner)) and owner.value == pid
        menu = send(popup, 0x1e1)
        assert menu and u.GetMenuItemCount(H(menu)) == 3
        def highlighted():
            return [n for n in range(3) if u.GetMenuState(H(menu), n, 0x400) & 0x80]

        def press(vk):
            bits = (u.MapVirtualKeyW(vk, 0) << 16) | 1
            if vk == 0x28: bits |= 0x1000000
            assert u.PostMessageW(H(popup), 0x100, vk, bits)
            assert u.PostMessageW(H(popup), 0x101, vk, bits | 0xc0000000)
            time.sleep(.08)

        # The Home key can leave TrackPopupMenu without a highlighted
        # entry on a non-input desktop. Navigate from the observed state.
        history=[highlighted()]
        for _ in range(4):
            if history[-1] == [index]:
                break
            press(0x28)
            history.append(highlighted())
        print("requested", index, "observed selection", history,flush=True)
        assert history[-1] == [index]
        press(0x0D)
        wait(lambda: not u.IsWindowVisible(H(popup)), "mode popup did not dismiss", 2)
    finally:
        if u.IsWindowVisible(H(popup)):
            u.PostMessageW(H(settings), 0x1F, 0, 0)


def run(folder, desk, args):
    assert_test_desktop()
    os.environ["FAKE_WORKER_MODE"] = "healthy"
    for item in ("TrafficMonitor.exe", "global_cfg.ini"):
        shutil.copyfile(args.runtime / item, folder / item)
    fake = args.fake.resolve(strict=True)
    if fake.name.lower() != "fake_sensor_worker.exe":
        raise RuntimeError("this test requires the controlled fake worker, not a real sensor provider")
    shutil.copyfile(fake, folder / "TrafficMonitorSensors.exe")
    cfg = folder / "config.ini"
    cfg.write_text("[general]\ncheck_update_when_start = false\nmonitor_time_span = 1000\nshow_notify_icon = true\n"
                   "[config]\nhide_main_window = true\nshow_task_bar_wnd = true\n"
                   "[task_bar]\ntbar_display_item = 543\ndisable_d2d = true\n"
                   "[modules]\nmonitor_enabled = true\nadvanced_sensors_enabled = false\n"
                   "gpu_auto_enabled = false\ngpu_counters_enabled = false\nprompt_library_enabled = false\n",
                   encoding="utf8")
    fixture = str(Path(__file__).with_name("native_taskbar_events.py").resolve())
    with native_process(Path(sys.executable), desk, folder, ["-B", fixture, "--fixture"], "Shell_TrayWnd"):
        with native_process(folder / "TrafficMonitor.exe", desk, folder, [],
                            "TrafficMonitor_TaskBarPlusPlus") as (host, proc):
            process = psutil.Process(proc.pid)
            time.sleep(1.5)
            assert not helper(process)
            assert u.PostMessageW(H(host), 0x111, 32829, 0)
            settings = window_for(proc.pid, "#32770", 5201)
            assert settings
            try:
                require_visible_control(settings, 5201)
                click(settings, 5201)
                choices = ["自动保护", "关闭", "全部显卡"]
                for index in (0, 2, 1, 0, 1, 2, 0):
                    choose(settings, proc.pid, index)
                    # Returning from the popup precedes helper startup and
                    # the synchronous preferences save. Wait for both to commit.
                    control = u.GetDlgItem(settings, 5009)
                    wait(lambda: choices[index] in label(control), "setting not applied: " + label(control), 3)
                    if index == 1:
                        wait(lambda: not helper(process), "GPU helper retained with collection off")
                    else:
                        worker = wait(lambda: helper(process), "no controlled worker")
                        permission = "gpu.load_percent" if index == 2 else "gpu.active_load_percent"
                        assert worker.cmdline()[-2:] == ["--queries", permission]
                    print("PASS menu and fake worker permission", choices[index], flush=True)
            finally:
                send(settings, 0x10)
        saved = cfg.read_text(encoding="utf-8-sig").splitlines()
        assert "gpu_auto_enabled = true" in saved and "gpu_counters_enabled = false" in saved
        print("PASS final selection persisted without widening GPU permissions")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("runtime", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--fake", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(dir=args.output.resolve()) as temp, private_desktop() as desk:
        run(Path(temp), desk, args)
