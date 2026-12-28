"""Real host, private desktop. Never requests unrestricted GPU collection."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import re
import os
import shutil
import sys
import tempfile
import time

import psutil
from native_taskbar_events import wait
from native_windows import H, click, native_process, private_desktop, require_visible_control, send, snapshot, u, window_for


def label(control):
    text = c.create_unicode_buffer(160)
    send(control, 0x000D, len(text), c.addressof(text))
    return text.value


def helper(host):
    children = [p for p in host.children() if p.name().lower() == "trafficmonitorsensors.exe"]
    assert len(children) <= 1, "multiple sensor helpers"
    if not children:
        return None
    child = children[0]
    assert Path(child.exe()).parent == Path(host.exe()).parent
    return child


def blocked_provider(folder, desktop, args):
    shutil.copyfile(args.runtime / "TrafficMonitor.exe", folder / "TrafficMonitor.exe")
    shutil.copyfile(args.runtime / "global_cfg.ini", folder / "global_cfg.ini")
    shutil.copyfile(args.fake, folder / "TrafficMonitorSensors.exe")
    os.environ["FAKE_WORKER_MODE"] = "hang"
    (folder / "config.ini").write_text(
        "[general]\nmonitor_time_span = 1000\ncheck_update_when_start = false\nshow_notify_icon = true\n"
        "[config]\nshow_task_bar_wnd = true\nhide_main_window = true\n"
        "[task_bar]\ntbar_display_item = 543\ndisable_d2d = true\n"
        "[modules]\nmonitor_enabled = true\nprompt_library_enabled = false\n"
        "gpu_auto_enabled = true\ngpu_counters_enabled = false\nadvanced_sensors_enabled = false\n", encoding="utf8")
    fixture = str(Path(__file__).with_name("native_taskbar_events.py").resolve())
    with native_process(Path(sys.executable), desktop, folder, ["-B", fixture, "--fixture"], "Shell_TrayWnd"):
        for scenario, message in (("battery", "电池"), ("unknown_display", "未确认")):
            os.environ["FAKE_WORKER_MODE"] = scenario
            marker = folder / (scenario + ".txt")
            os.environ["FAKE_WORKER_MARKER"] = str(marker)
            with native_process(folder / "TrafficMonitor.exe", desktop, folder, [],
                                "TrafficMonitor_TaskBarPlusPlus") as (host, proc):
                process = psutil.Process(proc.pid)
                wait(lambda: marker.exists() and marker.stat().st_size and not helper(process),
                     "no worker shutdown on blocked route", 8)
                pid = marker.read_text()
                assert u.PostMessageW(H(host), 0x111, 32829, 0)
                window = window_for(proc.pid, "#32770", 5201)
                assert window
                try:
                    require_visible_control(window, 5201)
                    click(window, 5201)
                    status = label(u.GetDlgItem(window, 5009))
                    print("simulated", scenario, status, flush=True)
                    assert message in status and "%" not in status
                    time.sleep(2.2)
                    assert not helper(process) and marker.read_text() == pid
                    send(host, 0x218 if scenario == "battery" else 0x7E, 10 if scenario == "battery" else 32)
                    wait(lambda: marker.stat().st_size and marker.read_text() != pid and not helper(process),
                         "missing single event-triggered retry", 6)
                finally:
                    send(window, 0x10)
            print("PASS protected status, no dedicated worker, event retry", scenario, flush=True)
        del os.environ["FAKE_WORKER_MARKER"]
        os.environ["FAKE_WORKER_MODE"] = "transient"
        with native_process(folder / "TrafficMonitor.exe", desktop, folder, [],
                            "TrafficMonitor_TaskBarPlusPlus") as (host, proc):
            process = psutil.Process(proc.pid)
            child = wait(lambda: helper(process), "no transient test worker", 7)
            assert u.PostMessageW(H(host), 0x111, 32829, 0)
            window = window_for(proc.pid, "#32770", 5201)
            assert window
            try:
                require_visible_control(window, 5201)
                click(window, 5201)
                status = lambda: label(u.GetDlgItem(window, 5009))
                wait(lambda: "重新确认" in status(), "temporary route error not identified", 3)
                wait(lambda: "23%" in status(), "did not recover without a display event", 8)
                assert child.is_running() and helper(process).pid == child.pid
                print("PASS simulated temporary route failure recovers without an event", flush=True)
            finally:
                send(window, 0x10)
        os.environ["FAKE_WORKER_MODE"] = "hang"
        with native_process(folder / "TrafficMonitor.exe", desktop, folder, [],
                            "TrafficMonitor_TaskBarPlusPlus") as (host, proc):
            process = psutil.Process(proc.pid)
            child = wait(lambda: helper(process), "no isolated GPU request", 7)
            assert child.cmdline()[-2:] == ["--queries", "gpu.active_load_percent"]
            delays = []
            while child.is_running() and len(delays) < 65:
                start = time.perf_counter()
                send(host, 0)
                delays.append(time.perf_counter() - start)
                time.sleep(.1)
            assert not child.is_running() and max(delays) < .45, "host hung with blocked provider"
            print(f"PASS timeout isolated, max WM_NULL {max(delays):.3f}s", flush=True)
            child = wait(lambda: helper(process), "timeout did not trigger retry", 8)
            time.sleep(.3)
            begin = time.perf_counter()
            send(host, 0x111, 33666)
            wait(lambda: not child.is_running(), "paused host retained stuck helper", 2)
            paused = time.perf_counter() - begin
            assert paused < .45 and process.is_running()
            send(host, 0x111, 33666)
            child = wait(lambda: helper(process), "restart after timeout failed", 7)
            time.sleep(.3)
            exit_at = time.perf_counter()
        elapsed = time.perf_counter() - exit_at
        assert elapsed < 2 and not child.is_running()
        print(f"PASS blocked helper pause {paused:.3f}s, controlled exit {elapsed:.3f}s", flush=True)


def main_window(folder, desktop, args):
    # No taskbar or plugin demand. Hiding a configured legacy skin leaves
    # hide_main_window=false, just like the full-screen auto-hide branch.
    for name in ("TrafficMonitor.exe", "TrafficMonitorSensors.exe", "global_cfg.ini"):
        shutil.copyfile(args.runtime / name, folder / name)
    skin = folder / "skins" / "test"
    skin.mkdir(parents=True)
    layout = '<gpu x="4" y="4" width="130" show="true" align="0"/>'
    (skin / "skin.xml").write_text(
        '<root><skin><text_color>16777215</text_color></skin><layout text_height="20">'
        f'<layout_s width="140" height="32">{layout}</layout_s>'
        f'<layout_l width="140" height="32">{layout}</layout_l></layout></root>', encoding="utf8")
    (folder / "config.ini").write_text(
        "[general]\nmonitor_time_span = 1000\ncheck_update_when_start = false\nshow_notify_icon = true\n"
        "[config]\nshow_task_bar_wnd = false\nhide_main_window = false\nalways_on_top = false\nskin_selected = test\n"
        "position_x = 100\nposition_y = 140\n[modules]\nmonitor_enabled = true\nprompt_library_enabled = false\n"
        "gpu_auto_enabled = true\ngpu_counters_enabled = false\nadvanced_sensors_enabled = false\n", encoding="utf8")
    with native_process(folder / "TrafficMonitor.exe", desktop, folder, [],
                        "TrafficMonitor_TaskBarPlusPlus") as (host, proc):
        time.sleep(1.4)
        assert u.IsWindowVisible(H(host))
        assert u.PostMessageW(H(host), 0x111, 32829, 0)
        window = window_for(proc.pid, "#32770", 5201)
        assert window
        try:
            require_visible_control(window, 5201)
            click(window, 5201)
            control = u.GetDlgItem(window, 5009)
            wait(lambda: "%" in label(control), "missing skin GPU demand", 9)
            print("PASS visible skin", label(control), flush=True)
            u.ShowWindowAsync(H(host), 0)
            wait(lambda: not u.IsWindowVisible(H(host)), "test host remained visible")
            time.sleep(2.6)
            print("hidden skin", label(control), flush=True)
            assert "暂停" in label(control) and "%" not in label(control), "subscribed while hidden"
            assert not helper(psutil.Process(proc.pid))
            u.ShowWindowAsync(H(host), 4)
            wait(lambda: u.IsWindowVisible(H(host)) and "%" in label(control), "no GPU after restore", 9)
            print("PASS hidden skin releases, restore acquires fresh data", flush=True)
        finally:
            send(window, 0x10)


def exercise(folder, desktop, args):
    for name in ("TrafficMonitor.exe", "TrafficMonitorSensors.exe", "global_cfg.ini"):
        shutil.copyfile(args.runtime / name, folder / name)
    exe = folder / "TrafficMonitor.exe"
    cfg = folder / "config.ini"
    cfg.write_text(
        "[general]\nshow_notify_icon = true\nmonitor_time_span = 1000\ncheck_update_when_start = false\n"
        "[config]\nhide_main_window = true\nshow_task_bar_wnd = true\n"
        "[task_bar]\ntbar_display_item = 543\ndisable_d2d = true\ntask_bar_wnd_on_left = true\n"
        "[modules]\nmonitor_enabled = true\nprompt_library_enabled = false\nportable_prompts = true\n"
        "advanced_sensors_enabled = false\ngpu_counters_enabled = false\nhwinfo_shared_enabled = false\n",
        encoding="utf8")
    fixture = str(Path(__file__).with_name("native_taskbar_events.py").resolve())
    with native_process(Path(sys.executable), desktop, folder, ["-B", fixture, "--fixture"],
                        "Shell_TrayWnd") as (tray, _):
        for mode in ("legacy", "automatic", "restart", "disabled"):
            if mode in ("automatic", "disabled"):
                text = cfg.read_text(encoding="utf-8-sig")
                text = re.sub(r"(?m)^gpu_auto_enabled\s*=.*\n?", "", text)
                text = text.replace("[modules]", "[modules]\ngpu_auto_enabled = " +
                                    ("true" if mode == "automatic" else "false"))
                cfg.write_text(text, encoding="utf-8-sig")
            with native_process(exe, desktop, folder, [], "TrafficMonitor_TaskBarPlusPlus") as (host, proc):
                def bar():
                    wnd = u.FindWindowExW(tray, None, "#32770", "TrafficMonitorTaskbarWindow")
                    owner = w.DWORD()
                    if (wnd and u.GetWindowThreadProcessId(wnd, c.byref(owner))
                            and owner.value == proc.pid and u.IsWindowVisible(H(wnd))):
                        return wnd
                wait(bar, "missing embedded monitor", 9)
                time.sleep(1.2)
                assert u.PostMessageW(H(host), 0x111, 32829, 0)
                settings = window_for(proc.pid, "#32770", 5201)
                assert settings
                try:
                    require_visible_control(settings, 5201)
                    click(settings, 5201)
                    choice = u.GetDlgItem(settings, 5009)
                    assert choice
                    def status():
                        return label(choice)
                    def reading():
                        return re.search(r"(?<!\d)(?:100|[0-9]{1,2})\s*%", status())
                    print(mode, status(), flush=True)
                    if mode in ("automatic", "restart"):
                        assert "自动保护" in status(), "does not support protected GPU mode"
                        if args.require_active:
                            wait(reading, "no usage for a verified active display", 9)
                            print("PASS active GPU", status(), flush=True)
                            snapshot(bar(), "gpu-" + mode, args.output)
                            if mode == "automatic":
                                snapshot(settings, "gpu-settings", args.output)
                                for _ in range(2):
                                    assert send(tray, 0x8002, 1)
                                    wait(lambda: not bar() and not reading(), "stale GPU on folded bar", 6)
                                    assert not helper(psutil.Process(proc.pid))
                                    assert send(tray, 0x8002, 0)
                                    wait(lambda: bar() and reading(), "no recovery after expansion", 9)
                                send(host, 0x2B1, 7, 0)
                                wait(lambda: not bar() and not reading(), "stale GPU on lock", 6)
                                assert not helper(psutil.Process(proc.pid))
                                send(host, 0x2B1, 8, 0)
                                wait(lambda: bar() and reading(), "no reading after unlock", 9)
                                print("PASS drop and resume demand on collapse and simulated lock", flush=True)
                    else:
                        assert "关" in status() and not reading(), "opt-out was not respected"
                    worker = helper(psutil.Process(proc.pid))
                    if mode in ("automatic", "restart") and args.require_active:
                        assert worker and worker.cmdline()[-2:] == ["--queries", "gpu.active_load_percent"], (
                            "protected mode must isolate the GPU provider without granting VRAM or other access")
                    elif mode in ("legacy", "disabled"):
                        assert not worker, "disabled mode retained a GPU worker"
                finally:
                    send(settings, 0x10)
                wait(lambda: not u.IsWindow(H(settings)), "settings did not finish closing")
            saved = cfg.read_text(encoding="utf-8-sig")
            assert "gpu_counters_enabled = false" in saved.splitlines()
            if mode in ("automatic", "restart"):
                assert "gpu_auto_enabled = true" in saved.splitlines()
                if mode == "automatic":
                    # Preserve the two test-profile sections used by Verify-Config.
                    lines = []
                    section = ""
                    for line in saved.splitlines():
                        if line.startswith("["):
                            section = line
                        if section == "[modules]" or (section == "[general]" and
                            (line == section or line.startswith("check_update_when_start "))):
                            lines.append(line)
                    (args.output / "test-config.ini").write_text("\n".join(lines)+"\n", encoding="utf8")
    print("PASS explicit off, manual counters stay off, automatic configuration and restart")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("runtime", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--skin", action="store_true", help="only on an eligible active display")
    parser.add_argument("--fake", type=Path, help="fake_sensor_worker.exe to test a blocked provider")
    parser.add_argument("--require-active", action="store_true",
                        help="only for an AC system with one directly connected, active PCI display adapter")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.resolve()) as temp, private_desktop() as desk:
        if args.fake:
            blocked_provider(Path(temp), desk, args)
        elif args.skin:
            main_window(Path(temp), desk, args)
        else:
            exercise(Path(temp), desk, args)
