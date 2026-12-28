"""Cold and forwarded launch geometry of the actual EXE on a private desktop.

Use a synthetic caret at a height where a short list fits below the caret and
a tall list fits above. No focus request or input on the session desktop.
This measures visible HWND geometry, not the compositor's physical scanout.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from native_taskbar_events import assert_test_desktop
from native_windows import (H, Process, Startup, click, focus_id, k, native_process,
                            private_desktop, relaunch, send, snapshot, u)

PANEL = "TBPPPromptLibraryWnd"
dwm = c.WinDLL("dwmapi")
dwm.DwmGetWindowAttribute.argtypes = [H, w.DWORD, c.c_void_p, w.DWORD]


def caret_target():
    assert_test_desktop()
    # Use a real, local caret, not SetCursorPos or input injection.
    work = w.RECT()
    assert u.SystemParametersInfoW(0x30, 0, c.byref(work), 0)
    dpi = u.GetDpiForSystem()
    anchor = work.bottom - round(500 * dpi / 96)
    hwnd = u.CreateWindowExW(0x80, "STATIC", "", 0x90000000,
                            work.right - 80, anchor - 20, 60, 40, None, None, None, None)
    assert hwnd and u.IsWindowVisible(H(hwnd))
    u.SetFocus(H(hwnd))
    assert u.CreateCaret(H(hwnd), None, 1, 10)
    assert u.SetCaretPos(10, 10)
    msg = w.MSG()
    while u.IsWindow(H(hwnd)) and u.GetMessageW(c.byref(msg), None, 0, 0) > 0:
        u.TranslateMessage(c.byref(msg))
        u.DispatchMessageW(c.byref(msg))


def rect(window):
    r = w.RECT()
    if u.GetWindowRect(H(window), c.byref(r)):
        return (r.left, r.top, r.right - r.left, r.bottom - r.top)


def observe(pid, begin):
    assert_test_desktop()
    frames = []
    window = None
    end = begin + 6
    while time.perf_counter() < end:
        if not window:
            candidate = u.FindWindowExW(None, None, PANEL, None)
            owner = w.DWORD()
            if (candidate and u.GetWindowThreadProcessId(candidate, c.byref(owner))
                    and (pid is None or owner.value == pid)):
                window = candidate
            else:
                time.sleep(.001)
                continue
        if u.IsWindowVisible(H(window)):
            pos = rect(window)
            if pos and (not frames or frames[-1][1] != pos):
                frames.append((round((time.perf_counter()-begin)*1000, 2), pos))
                end = min(end, time.perf_counter()+.11)
            if frames and time.perf_counter()-begin > frames[0][0]/1000 + .025:
                time.sleep(.001)
    assert frames and window, "no visible private-desktop panel"
    send(window, 0)
    cloaked = w.DWORD()
    if dwm.DwmGetWindowAttribute(window, 14, c.byref(cloaked), c.sizeof(cloaked)) == 0:
        assert not (cloaked.value & 1), "application left the panel cloaked"
    final = rect(window)
    if final != frames[-1][1]:
        frames.append((round((time.perf_counter()-begin)*1000, 2), final))
    return window, frames


def trial(exe, desk, folder, route, n, kind, output, theme):
    assert_test_desktop()
    db = folder / f"{theme}-{kind}-{n}.db"
    if n:
        fixture = folder / "sample.json"
        rows = [dict(title=f"示例 {i}", content=f"本地测试 {i}") for i in range(n)]
        fixture.write_text(json.dumps(dict(format="tbpp-prompt-library", version=1,
                                           prompts=rows)), encoding="utf8")
        subprocess.run([exe, "--db", db, "--import", fixture], check=True, timeout=10, capture_output=True)
    if kind == "recovery":
        draft = dict(version=1, id=0, revision=0, favorite=False, title="", body="本地草稿",
                     category="", tags="", source="")
        Path(str(db)+".draft.json").write_text(json.dumps(draft), encoding="utf8")
    params = ["--db", str(db), *route]
    if kind == "new":
        params.append("--new")
    info = Startup()
    info.cb = c.sizeof(info)
    info.desktop = desk
    proc = Process()
    cmd = c.create_unicode_buffer(subprocess.list2cmdline([str(exe), *params]))
    begin = time.perf_counter()
    assert k.CreateProcessW(str(exe), cmd, None, None, False, 0, None, str(folder),
                            c.byref(info), c.byref(proc))
    k.CloseHandle(proc.thread)
    window = None
    try:
        window, frames = observe(proc.pid, begin)
        print(theme, kind, n, "visible (ms, x/y/w/h)", frames, flush=True)
        if kind == "browse":
            assert focus_id(proc.tid) == 101
            assert send(u.GetDlgItem(window, 104), 0x18B) == n
            if n == 2:
                snapshot(window, f"short-{theme}", output)
                start = rect(window)
                relaunch(exe, desk, folder, params)
                assert u.IsWindowVisible(H(window)) and rect(window) == start
                click(window, 118)
                relaunch(exe, desk, folder, [*params, "--new"])
                assert rect(window) == start and u.IsWindowVisible(H(u.GetDlgItem(window, 111)))
                print("PASS same window, repeated activation, pinned new editor", flush=True)
        else:
            assert u.IsWindowVisible(H(u.GetDlgItem(window, 111)))
            assert focus_id(proc.tid) == 105, focus_id(proc.tid)
        return len(frames) == 1
    finally:
        if window:
            u.PostMessageW(H(window), 0x10, 0, 0)
        if k.WaitForSingleObject(proc.process, 3000) != 0:
            k.TerminateProcess(proc.process, 99)
            k.WaitForSingleObject(proc.process, 3000)
            k.CloseHandle(proc.process)
            raise RuntimeError("private panel failed to exit")
        k.CloseHandle(proc.process)


def run(args):
    exe = args.exe.resolve(strict=True)
    print("Panel SHA256", hashlib.sha256(exe.read_bytes()).hexdigest(), flush=True)
    args.output.mkdir(parents=True, exist_ok=True)
    checks = []
    with private_desktop() as desk, tempfile.TemporaryDirectory(dir=args.output.resolve()) as temp:
        folder = Path(temp)
        with native_process(Path(sys.executable), desk, folder,
                            ["-B", str(Path(__file__).resolve()), "--caret"], "Static") as (edit, t):
            route = ["--target", str(edit), str(t.pid)]
            for theme in ("dark", "light"):
                os.environ["TBPP_THEME"] = theme
                for n in (0, 1, 2, 3, 4, 5, 9):
                    checks.append(trial(exe, desk, folder, route, n, "browse", args.output, theme))
                for kind in ("new", "recovery"):
                    checks.append(trial(exe, desk, folder, route, 0, kind, args.output, theme))
    if not all(checks):
        raise AssertionError(f"Visible popup moved or resized on {checks.count(False)}/{len(checks)} launches")
    print(f"PASS {len(checks)} first visible rectangles matched the settled window")


if __name__ == "__main__":
    if sys.argv[1:] == ["--caret"]:
        caret_target()
    else:
        parser = argparse.ArgumentParser()
        parser.add_argument("exe", type=Path)
        parser.add_argument("output", type=Path)
        run(parser.parse_args())
