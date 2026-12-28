"""Verify a forwarded hotkey cannot replace an editor during conflict resolution."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from contextlib import closing
from pathlib import Path
import sqlite3
import struct
import tempfile
import time

from native_taskbar_events import wait
from native_windows import H, click, native_process, private_desktop, send, set_text, u, window_for


class CopyData(c.Structure):
    _fields_ = [("tag", c.c_size_t), ("size", w.DWORD), ("payload", c.c_void_p)]


def forward(panel, mode):
    magic = 0x54425050
    payload = struct.pack("<4I2Q4I", magic, 2, 0, mode, 0, 0, 0, 0, 0, 0) + bytes(4)
    data = c.create_string_buffer(payload)
    copy = CopyData(magic, len(payload), c.addressof(data))
    return send(panel, 0x004A, 0, c.addressof(copy))


def run(exe, folder, desk):
    db = folder / "conflict.db"
    with native_process(exe, desk, folder, ["--db", str(db)], "TBPPPromptLibraryWnd", 101) as (panel, child):
        assert forward(panel, 1) == 1, "real WM_COPYDATA command not accepted before conflict"
        set_text(panel, 105, "test")
        set_text(panel, 111, "initial")
        click(panel, 113)
        with closing(sqlite3.connect(db)) as conn:
            assert conn.execute("select content from prompts").fetchall() == [("initial",)]
            conn.execute("update prompts set content='external'")
            conn.commit()
        set_text(panel, 111, "local edit")
        assert u.PostMessageW(H(u.GetDlgItem(panel, 113)), 0xF5, 0, 0)
        popup = window_for(child.pid, "#32770")
        assert popup and not u.IsWindowEnabled(H(panel))
        try:
            # Only issue a destructive view change once the guard is verified.
            browse = forward(panel, 0)
            new = forward(panel, 1) if browse == 0 else None
            print("modal forwarded browse/new", browse, new, flush=True)
            assert u.IsWindow(H(popup))
        finally:
            assert u.PostMessageW(H(popup), 0x0400 + 102, 101, 0)
            wait(lambda: not u.IsWindow(H(popup)), "conflict dialog did not close")
        send(panel, 0)
        with closing(sqlite3.connect(db)) as conn:
            rows = conn.execute("select content from prompts order by id").fetchall()
            assert rows == [("external",), ("local edit",)]
        assert browse == 0 and new == 0, "accepted a launch inside a conflict dialog"
        assert forward(panel, 1) == 1, "launch remains blocked after conflict"
        time.sleep(.08)
        assert send(u.GetDlgItem(panel, 111), 0x0E) == 0
        print("PASS conflict resolves once, both versions survive, forwarding resumes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.resolve()) as temp, private_desktop() as desk:
        run(args.exe.resolve(strict=True), Path(temp), desk)
