"""Exercise capture and paste with a synthetic native Edit target.
The isolated desktop verifies capture and the no-foreground guard. The session
desktop only touches the two test windows. Clipboard testing is opt-in and
requires an exclusive, noninteractive window station.
"""
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from native_windows import H, u, k, native_process, private_desktop, click, send, snapshot, relaunch

u.CreateWindowExW.restype = H
u.GetForegroundWindow.restype = H
u.CreateWindowStationW.restype = H
u.GetProcessWindowStation.restype = H
u.SetProcessWindowStation.argtypes = [H]
u.CloseWindowStation.argtypes = [H]
u.GetClipboardData.restype = H
k.GlobalLock.restype = c.c_void_p
k.GlobalLock.argtypes = [H]
k.GlobalUnlock.argtypes = [H]


def target():
    hwnd = u.CreateWindowExW(
        0x80, "EDIT", "before SELECTED after", 0x10CF0004, 90, 90, 420, 140, None, None, None, None
    )
    if not hwnd:
        raise c.WinError(c.get_last_error())
    u.SetForegroundWindow(H(hwnd))
    u.SetFocus(H(hwnd))
    send(hwnd, 0xB1, 7, 15)
    msg = w.MSG()
    while u.IsWindow(H(hwnd)) and u.GetMessageW(c.byref(msg), None, 0, 0) > 0:
        u.TranslateMessage(c.byref(msg))
        u.DispatchMessageW(c.byref(msg))


def text_of(hwnd):
    text = c.create_unicode_buffer(2048)
    send(hwnd, 0x0D, len(text), c.addressof(text))
    return text.value


def verify(condition, detail):
    if not condition:
        raise AssertionError(detail)
    print("PASS", detail, flush=True)


def test(exe, folder, desktop, output):
    # Read only the OS sequence number and presence of broad nontext formats.
    # The user's clipboard is never opened or set by the --session tests.
    initial_sequence = u.GetClipboardSequenceNumber() if "--session" in sys.argv else None
    had_nontext = bool(initial_sequence and any(u.IsClipboardFormatAvailable(i) for i in (2,8,15,17)))
    source = folder / "source.json"
    source.write_text(
        json.dumps(
            {
                "format": "tbpp-prompt-library",
                "version": 1,
                "prompts": [{"title": "发送示例", "content": "替换文本 A+B ✓"}],
            }
        ),
        encoding="utf8",
    )
    db = folder / "paste.db"
    subprocess.run([exe, "--db", db, "--import", source], capture_output=True, check=True, timeout=8)
    with native_process(
        Path(sys.executable),
        desktop,
        folder,
        ["-B", str(Path(__file__).resolve()), "--target-test"],
        "Edit",
    ) as (edit, t):
        verify(text_of(edit) == "before SELECTED after", "synthetic text field")
        route = ["--target", str(edit), str(t.pid)]
        if "--session" not in sys.argv:
            recovery = folder / "recovery.db"
            draft = dict(version=1,id=0,revision=0,favorite=False,title="draft",
                         body="draft before interruption",category="",tags="",source="")
            Path(str(recovery)+".draft.json").write_text(json.dumps(draft),encoding="utf8")
            with native_process(exe,desktop,folder,["--db",str(recovery),"--quick-capture",*route],
                                "TBPPPromptLibraryWnd",111) as (recovered,proc):
                verify(text_of(u.GetDlgItem(recovered,111))==draft["body"],"preserve prior draft during capture")
                exported=folder/"incoming.json"
                subprocess.run([exe,"--export",exported,"--db",recovery],capture_output=True,check=True,timeout=8)
                prompts=json.loads(exported.read_text(encoding="utf8"))["prompts"]
                verify(len(prompts)==1 and prompts[0]["content"]=="SELECTED","preserve incoming selection separately")
            with native_process(exe,desktop,folder,["--db",str(db),*route],
                                "TBPPPromptLibraryWnd",111) as (pinned,proc):
                click(pinned,118)
                verify(u.IsWindowEnabled(H(u.GetDlgItem(pinned,134))),"pinned target initially valid")
                relaunch(exe,desktop,folder,["--db",str(db),"--target","1","1"])
                verify(not u.IsWindowEnabled(H(u.GetDlgItem(pinned,134))),"invalid activation clears previous destination")
        with native_process(
            exe,
            desktop,
            folder,
            ["--quick-capture", "--db", str(folder / "test.db"), *route],
            "TBPPPromptLibraryWnd",
            111,
        ) as (panel, p):
            verify(text_of(u.GetDlgItem(panel, 111)) == "SELECTED", "quick capture uses original selection")
            if "--clipboard" in sys.argv:
                verify(not u.IsClipboardFormatAvailable(13), "capture never writes clipboard")
        send(edit, 0xB1, 7, 15)
        focused = u.SetForegroundWindow(H(edit))
        print("focus request for test edit", bool(focused), flush=True)
        with native_process(
            exe, desktop, folder, ["--db", str(db), *route], "TBPPPromptLibraryWnd", 111
        ) as (panel, p):
            if "--session" in sys.argv and u.GetForegroundWindow() not in (panel, edit):
                u.SetForegroundWindow(H(panel))
                time.sleep(0.18)
            active = u.GetForegroundWindow()
            print(
                "test foreground",
                "panel"
                if active == panel
                else "edit"
                if active == edit
                else "none"
                if not active
                else "external",
                flush=True,
            )
            if "--session" not in sys.argv:
                snapshot(panel, "ready-to-paste", output)
            elif active not in (panel, edit):
                raise RuntimeError("Foreground left the test windows, stopped")
            verify(u.IsWindowEnabled(H(u.GetDlgItem(panel, 134))), "paste enabled with a valid target")
            click(panel, 134)
            time.sleep(0.3)
            if "--session" not in sys.argv and active not in (panel, edit):
                verify(text_of(edit) == "before SELECTED after", "reject paste without verified foreground")
                if "--clipboard" not in sys.argv:
                    return
            else:
                verify(text_of(edit) == "before 替换文本 A+B ✓ after", "replace only original Edit selection")
                if initial_sequence is not None:
                    verify(initial_sequence == u.GetClipboardSequenceNumber(), "clipboard sequence remains unchanged")
                    print("Existing nontext formats present during test",had_nontext,flush=True)
                verify(
                    k.WaitForSingleObject(p.process, 2500) == 0,
                    "successful paste dismisses unpinned flyout",
                )
            if "--clipboard" not in sys.argv:
                return
            verify(not u.IsClipboardFormatAvailable(13), "native Edit paste preserves clipboard")
        with native_process(exe, desktop, folder, ["--db", str(db)], "TBPPPromptLibraryWnd", 111) as (
            panel,
            p,
        ):
            click(panel, 132)
            verify(k.WaitForSingleObject(p.process, 2500) == 0, "copy dismisses unpinned flyout")
            assert u.OpenClipboard(None)
            try:
                data = u.GetClipboardData(13)
                ptr = k.GlobalLock(data)
                assert ptr
                try:
                    verify(c.wstring_at(ptr) == "替换文本 A+B ✓", "clipboard holds full unicode text")
                finally:
                    k.GlobalUnlock(data)
            finally:
                u.CloseClipboard()


if __name__ == "__main__":
    if sys.argv[1] == "--target-test":
        target()
        sys.exit()
    exe = Path(sys.argv[1]).resolve(strict=True)
    out = Path(sys.argv[2]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    if "--session" in sys.argv:
        if "--clipboard" in sys.argv:
            raise RuntimeError("User clipboard excluded")
        with tempfile.TemporaryDirectory(dir=out) as folder:
            test(exe, Path(folder), "Default", out)
        sys.exit()
    if "--clipboard" not in sys.argv:
        with private_desktop() as desk:
            with tempfile.TemporaryDirectory(dir=out) as folder:
                test(exe, Path(folder), desk, out)
        sys.exit()
    initial = u.GetProcessWindowStation()
    # An ordinary user can request a system-named station. CWF_CREATE_ONLY
    # rejects an existing object, even if the same logon already uses one.
    station = u.CreateWindowStationW(None, 1, 0x00000147, None)
    if not station or station == initial:
        raise OSError("Cannot create test station", c.get_last_error())
    station_name = c.create_unicode_buffer(260)
    used = w.DWORD()
    if not u.GetUserObjectInformationW(H(station), 2, station_name, c.sizeof(station_name), c.byref(used)):
        raise c.WinError(c.get_last_error())
    name = station_name.value
    if not name or name.lower() == "winsta0":
        raise RuntimeError("Interactive station excluded")
    if not u.SetProcessWindowStation(station):
        raise OSError("Cannot bind test station", c.get_last_error())
    try:
        if u.GetProcessWindowStation() != station:
            raise RuntimeError("No private clipboard available")
        with private_desktop() as desk:
            with tempfile.TemporaryDirectory(dir=out) as folder:
                test(exe, Path(folder), name + "\\" + desk, out)
    finally:
        u.SetProcessWindowStation(initial)
        u.CloseWindowStation(station)
