"""Sample only processes spawned by our portable test host, on a private desktop."""
import argparse
import csv
import hashlib
import os
from pathlib import Path
import shutil
import statistics
import tempfile
import time
import psutil
from native_windows import H, k, native_process, private_desktop, send, u, window_for

parser = argparse.ArgumentParser()
parser.add_argument("runtime", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--seconds", type=int, default=12)
parser.add_argument("--cycles", type=int, default=4, help="number of prompt open/close pairs")
parser.add_argument("--stress", type=int, default=0, help="additional monitoring/helper cycles after sampling")
parser.add_argument("--plugins", type=Path)
args = parser.parse_args()
runtime = args.runtime.resolve(strict=True)
out = args.output.resolve()
out.mkdir(exist_ok=True, parents=True)
samples = []
started = time.monotonic()


def check(condition, label):
    if not condition:
        raise AssertionError(label)
    print("PASS", label, flush=True)


def children(host, role):
    path = Path(host.exe()).parent / role
    matches = []
    for child in host.children():
        try:
            if Path(child.exe()) == path:
                matches.append(child)
        except psutil.NoSuchProcess:
            # During an intentional stop, the child can exit between
            # enumerating PIDs and obtaining its path.
            continue
    return matches


def wait_for(host, role, count, seconds=5):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        found = children(host, role)
        if len(found) == count:
            return found
        time.sleep(0.1)
    raise RuntimeError("Expected %s instances of %s, got %s" % (count, role, len(found)))


def measure(host, phase, roles, seconds):
    samples_this_phase = []
    expected = sorted(["TrafficMonitor.exe"] + roles)
    system_console = Path(os.environ["SystemRoot"]) / "System32" / "conhost.exe"
    identities = None
    for tick in range(seconds + 1):
        group = [host] + host.children(recursive=True)
        names = sorted(p.name() for p in group)
        # Include any actual console host in the totals, only when it belongs
        # to the helper and has the expected system path.
        helpers = [p.pid for p in group if p.name() == "TrafficMonitorSensors.exe"]
        consoles = [p for p in group if p.ppid() in helpers and Path(p.exe()) == system_console]
        check_names = sorted(p.name() for p in group if p not in consoles) == expected and all(
            p in consoles or Path(p.exe()).parent == Path(host.exe()).parent for p in group
        )
        if not check_names:
            raise RuntimeError(f"{phase}: expected {expected}, got {names}")
        current = sorted(p.pid for p in group)
        if identities is None:
            identities = current
            print("group", phase, ", ".join(names), flush=True)
        if current != identities:
            raise RuntimeError(f"{phase}: process group changed while sampling")
        totals = {}
        for p in group:
            with p.oneshot():
                times = p.cpu_times()
                mem = p.memory_info()
                io = p.io_counters()
                row = {
                    "phase": phase,
                    "seconds": round(time.monotonic() - started, 3),
                    "pid": p.pid,
                    "name": p.name(),
                    "cpu": times.user + times.system,
                    "private": mem.private,
                    "working": mem.rss,
                    "threads": p.num_threads(),
                    "handles": p.num_handles(),
                    "reads": io.read_count,
                    "writes": io.write_count,
                }
                samples.append(row)
                for key in ["cpu", "private", "working", "threads", "handles", "reads", "writes"]:
                    totals[key] = totals.get(key, 0) + row[key]
        totals["clock"] = time.monotonic()
        samples_this_phase.append(totals)
        if tick < seconds:
            time.sleep(1)
    before = samples_this_phase[0]
    after = samples_this_phase[-1]
    duration = after["clock"] - before["clock"]
    cpu = (after["cpu"] - before["cpu"]) * 100 / (duration * os.cpu_count())
    private = statistics.median(r["private"] for r in samples_this_phase) / 2**20
    working = statistics.median(r["working"] for r in samples_this_phase) / 2**20
    print(
        f'{phase}: {len(identities)} processes, {duration:.2f}s, cpu={cpu:.4f}%, private={private:.2f} MiB, ws={working:.2f} MiB, handles={before["handles"]}->{after["handles"]}, threads={after["threads"]}',
        flush=True,
    )


def mark(host, process_handle, phase, cycle):
    with host.oneshot():
        values = dict(phase=phase, cycle=cycle, handles=host.num_handles(), threads=host.num_threads(),
                      gdi=u.GetGuiResources(H(process_handle), 0), user=u.GetGuiResources(H(process_handle), 1),
                      private=host.memory_info().private, working=host.memory_info().rss,
                      children=len(host.children(recursive=True)))
    with (out / "cycles.csv").open("a", newline="", encoding="utf8") as f:
        writer = csv.DictWriter(f, fieldnames=values.keys())
        if not f.tell():
            writer.writeheader()
        writer.writerow(values)
    if values["children"]:
        raise RuntimeError("unreleased child after " + phase)
    if values["gdi"] < 1 or values["user"] < 1:
        raise RuntimeError("GUI resource counter unavailable")


def suite(folder, desk):
    helper = "TrafficMonitorSensors.exe"
    prompts = "PromptLibrary.exe"
    for name in ("TrafficMonitor.exe", helper, prompts):
        shutil.copyfile(runtime / name, folder / name)
        print(name, hashlib.sha256((folder / name).read_bytes()).hexdigest(), flush=True)
    if args.plugins:
        dst = folder / "plugins"
        dst.mkdir()
        for name in ["PluginDemo.dll", "crash-data.dll", "hang-data.dll"]:
            shutil.copyfile(args.plugins / name, dst / name)
    (folder / "global_cfg.ini").write_text("[config]\nportable_mode = true\n", encoding="utf8")
    (folder / "config.ini").write_text(
        "[config]\nhide_main_window = true\nshow_task_bar_wnd = false\n"
        "[general]\nshow_notify_icon = true\nmonitor_time_span = 1000\ncheck_update_when_start = false\n"
        "[modules]\nmonitor_enabled = true\nprompt_library_enabled = false\nportable_prompts = true\n"
        "advanced_sensors_enabled = false\ngpu_counters_enabled = false\nhwinfo_shared_enabled = false\n",
        encoding="utf8",
    )
    with native_process(
        folder / "TrafficMonitor.exe", desk, folder, [], "TrafficMonitor_TaskBarPlusPlus"
    ) as (window, p):
        host = psutil.Process(p.pid)
        time.sleep(2.4)
        if args.plugins:
            # One healthy PluginDemo and two failed workers. No user DLLs.
            kids = wait_for(host, "TrafficMonitor.exe", 1)
            check(host.is_running() and kids[0].is_running(), "host and demo survive crashing/hung plugins")
            for i in range(4):
                send(window, 0x111, 33666)
                wait_for(host, "TrafficMonitor.exe", 0)
                time.sleep(0.3)
                send(window, 0x111, 33666)
                time.sleep(2.5)
                wait_for(host, "TrafficMonitor.exe", 1)
                check(host.is_running(), f"isolated plugins restart cycle {i+1}")
            measure(host, "isolated-demo", ["TrafficMonitor.exe"], args.seconds)
            return
        measure(host, "basic", [], args.seconds)
        send(window, 0x111, 33666)
        time.sleep(0.65)
        measure(host, "paused", [], args.seconds)
        send(window, 0x111, 33666)
        time.sleep(0.5)
        for i in range(args.cycles):
            send(window, 0x111, 33667)
            panel = wait_for(host, prompts, 1)[0]
            flyout = window_for(panel.pid, "TBPPPromptLibraryWnd", 101)
            check(flyout and (folder / "prompts.sqlite3").exists(), "portable flyout " + str(i + 1))
            if i == 0:
                measure(host, "panel-open", [prompts], args.seconds)
            u.PostMessageW(H(flyout), 0x10, 0, 0)
            wait_for(host, prompts, 0)
            mark(host, p.process, "panel", i+1)
        measure(host, "panel-closed", [], args.seconds)
        send(window, 0x111, 33670)
        time.sleep(0.4)
        wait_for(host, helper, 0)
        check(not host.children(), "advanced mode without consumers stays unloaded")
        u.PostMessageW(H(window), 0x111, 33674, 0)
        settings = window_for(host.pid, "#32770", 5201)
        check(bool(settings), "sensor inspector opens")
        try:
            wait_for(host, helper, 1)
            time.sleep(0.8)
            measure(host, "sensor-view", [helper], args.seconds)
        finally:
            u.PostMessageW(H(settings), 0x10, 0, 0)
            time.sleep(0.25)
        wait_for(host, helper, 0)
        measure(host, "sensor-closed", [], args.seconds)
        for i in range(args.stress):
            # Turning off the monitor must still allow independent prompt use.
            send(window, 0x111, 33666)
            time.sleep(0.45)
            mark(host, p.process, "paused", i+1)
            if i == 0:
                send(window, 0x111, 33667)
                launcher = wait_for(host, prompts, 1)[0]
                panel = window_for(launcher.pid, "TBPPPromptLibraryWnd", 101)
                check(panel, "prompt opens while monitoring is paused")
                u.PostMessageW(H(panel), 0x10, 0, 0)
                wait_for(host, prompts, 0)
            send(window, 0x111, 33666)
            time.sleep(0.3)
            mark(host, p.process, "resumed", i+1)
            u.PostMessageW(H(window), 0x111, 33674, 0)
            inspector = window_for(host.pid, "#32770", 5201)
            if not inspector:
                raise RuntimeError("missing inspector")
            try:
                wait_for(host, helper, 1)
                time.sleep(0.35)
            finally:
                u.PostMessageW(H(inspector), 0x10, 0, 0)
            wait_for(host, helper, 0)
            time.sleep(0.2)
            mark(host, p.process, "inspector", i+1)
        if args.stress:
            check(not host.children(), f"{args.stress} pause/resume and independent sensor start/stop pairs")
        check(k.WaitForSingleObject(p.process, 0) != 0, "host remained alive")
    check(not host.is_running(), "clean application exit")


try:
    with tempfile.TemporaryDirectory(dir=out) as temp, private_desktop() as desk:
        suite(Path(temp), desk)
finally:
    if samples:
        with (out / "lifecycle.csv").open("w", newline="", encoding="utf-8") as f:
            writer = csv.DictWriter(f, fieldnames=samples[0].keys())
            writer.writeheader()
            writer.writerows(samples)
