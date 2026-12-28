"""Native panel regression using a private Windows desktop and synthetic documents.

This exercises real window procedures. It does not send system keystrokes, import
user data or touch the user's clipboard. All children receive an explicit --db.
"""
import argparse
import ctypes as c
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import tempfile
import time
from native_windows import (
    H,
    click,
    focus_id,
    k,
    key,
    native_process,
    private_desktop,
    send,
    set_text,
    snapshot as capture,
    u,
    window_for,
)

parser = argparse.ArgumentParser()
parser.add_argument("exe", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--theme", choices=["dark", "light", "default"], default="default")
args = parser.parse_args()
exe = args.exe.resolve(strict=True)
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=True)
os.environ["TBPP_THEME"] = args.theme
print("Panel SHA256", hashlib.sha256(exe.read_bytes()).hexdigest(), args.theme, flush=True)


def panel(db, *params):
    return native_process(
        exe, desktop_name, db.parent, ["--db", str(db), *params], "TBPPPromptLibraryWnd", 111
    )


def snapshot(window, name):
    capture(window, name, out)


def cli(db, *params, success=True):
    p = subprocess.run([str(exe), "--db", str(db), *params], cwd=db.parent, capture_output=True, timeout=25)
    assert (p.returncode == 0) == success, (params[0], p.returncode, p.stderr.decode("utf8", "replace"))
    return p


def verify(condition, description):
    if not condition:
        raise AssertionError(description)
    print("PASS", description, flush=True)


def confirm_delete(window, proc, accept):
    # The actual modal TaskDialog, owned only by this synthetic library.
    button = u.GetDlgItem(window, 114)
    assert u.IsWindowEnabled(H(button)) and u.PostMessageW(H(button), 0xF5, 0, 0)
    popup = window_for(proc.pid, "#32770")
    if not popup:
        raise RuntimeError("missing delete confirmation")
    assert u.PostMessageW(H(popup), 0x0400 + 102, 101 if accept else 2, 0)
    deadline = time.monotonic() + 3
    while u.IsWindow(H(popup)) and time.monotonic() < deadline:
        time.sleep(0.05)
    verify(not u.IsWindow(H(popup)), "delete choice applied")
    time.sleep(0.15)


def suite(run):
    db = run / "示例库.sqlite3"
    example = [
        ("会议纪要整理", "整理以下会议记录，提取结论、待办事项与负责人。", "工作", ["会议", "总结"], True),
        ("中英双语翻译", "将下文译成自然、简洁的英文，保留原文中的专业术语。", "写作", ["翻译"], False),
        ("代码审查", "请优先检查异常路径和边界条件，并附上最小复现步骤。", "开发", ["C++", "测试"], True),
        ("每周计划", "## 本周目标\r\n- 确认优先级\r\n- 梳理剩余任务\r\n\r\n日期 {{date}}", "工作", ["计划"], False),
        ("产品文案润色", "保留原意，精简表述，并为每一段拟定一个小标题。", "写作", ["文案"], False),
        ("排错记录", "记录问题、环境和解决方案。", "开发", ["诊断"], False),
    ]
    source = run / "sample.json"
    rows = [
        dict(
            title=t,
            content=b,
            category=cat,
            tags=tags,
            favorite=star,
            updatedAt=1798300000000 - i * 7200000,
        )
        for i, (t, b, cat, tags, star) in enumerate(example)
    ]
    source.write_text(
        json.dumps(dict(format="tbpp-prompt-library", version=1, prompts=rows), ensure_ascii=False),
        encoding="utf8",
    )
    cli(db, "--import", source)
    backup = run / "snapshot.sqlite3"
    cli(db, "--backup", backup)
    with panel(db) as (wnd, p):
        snapshot(wnd, "list")
        verify(focus_id(p.tid) == 101, "focus starts on search")
        search = u.GetDlgItem(wnd, 101)
        listing = u.GetDlgItem(wnd, 104)
        verify(send(listing, 0x18B) == len(rows), "list size")
        verify(send(listing, 0x18E) == 0 and send(listing, 0x188) == 0, "first result selected and visible")
        key(search, 0x28)
        verify(send(listing, 0x188) == 1, "keyboard Down selects next")
        set_text(wnd, 101, "边界")
        time.sleep(0.18)
        verify(send(listing, 0x18B) == 1, "search full content")
        snapshot(wnd, "filter")
        click(wnd, 128)
        click(wnd, 122)
        verify(send(listing, 0x18B) == 2, "favorites")
        click(wnd, 121)
        click(wnd, 126)
        snapshot(wnd, "edit")
        cli(db, "--restore", backup, success=False)
        cli(db, "--import", source, success=False)
        verify(True, "restore and import blocked with open editor")
        click(wnd, 108)
        click(wnd, 113)
        click(wnd, 125)
        click(wnd, 102)
        verify(focus_id(p.tid) == 105, "New focuses title")
        set_text(wnd, 105, "项目进度小结")
        set_text(wnd, 106, "工作")
        set_text(wnd, 107, '"a,b", 周报')
        set_text(wnd, 111, "## 本周进展\r\n\r\n请将以下内容整理为周报。\r\n\r\n- 已完成的工作\r\n- 下周的计划\r\n\r\n生成日期 {{date}}")
        snapshot(wnd, "new")
        click(wnd, 110)
        snapshot(wnd, "preview")
        body = c.create_unicode_buffer(512)
        send(u.GetDlgItem(wnd, 112), 0x0D, len(body), c.addressof(body))
        verify("已完成的工作" in body.value and "下周的计划" in body.value and "{{date}}" not in body.value,
               "RichEdit keeps both bullets and expands date")
        click(wnd, 109)
        verify(focus_id(p.tid) == 111, "editor focus")
        key(u.GetDlgItem(wnd, 111), 9)
        verify(focus_id(p.tid) == 113, "Tab to Save")
        time.sleep(1.55)
        verify(u.IsWindowEnabled(H(u.GetDlgItem(wnd, 114))), "Delete enabled after autosave")
        click(wnd, 113)
        click(wnd, 125)
        verify(send(listing, 0x18B) == 7, "new row visible")
        key(search, 0x1B)
        verify(k.WaitForSingleObject(p.process, 2000) == 0, "Esc dismiss")
    exported = run / "out.json"
    cli(db, "--export", exported)
    data = json.loads(exported.read_text(encoding="utf8"))["prompts"]
    row = next(x for x in data if x["title"] == "项目进度小结")
    verify(
        "a,b" in row["tags"] and "周报" in row["tags"] and "{{date}}" in row["content"],
        "tags and variables intact",
    )
    cli(db, "--restore", backup)
    with closing(sqlite3.connect(db)) as conn:
        verify(conn.execute("select count(*) from prompts").fetchone()[0] == 6, "restore after closing")
    # Editing and deletion after restore must never bring back stale cached fields.
    with panel(db) as (wnd, p):
        set_text(wnd, 101, "会议纪要整理")
        time.sleep(0.22)
        click(wnd, 126)
        changed = "已修改 ✓\r\n" + ("中😀e\u0301\t{{date}} %  " * 8000) + "\r\n末尾  "
        set_text(wnd, 111, changed)
        click(wnd, 113)
        with closing(sqlite3.connect(db)) as conn:
            saved = conn.execute("select content from prompts where title = ?", (example[0][0],)).fetchone()
            verify(saved and saved[0] == changed, "GUI saves long multiline Unicode text exactly")
        confirm_delete(wnd, p, False)
        with closing(sqlite3.connect(db)) as conn:
            verify(conn.execute("select count(*) from prompts").fetchone()[0] == 6, "cancel preserves record")
        confirm_delete(wnd, p, True)
        with closing(sqlite3.connect(db)) as conn:
            verify(conn.execute("select count(*) from prompts").fetchone()[0] == 5, "delete persists")
    with panel(db) as (wnd, p):
        verify(send(u.GetDlgItem(wnd, 104), 0x18B) == 5, "restart rereads deletion")
    fresh = run / "empty.sqlite3"
    with panel(fresh) as (wnd, p):
        snapshot(wnd, "empty")
        click(wnd, 130)
        editor = u.GetDlgItem(wnd, 111)
        for i in range(18):
            send(editor, 0x0102, ord("a") + i)
            time.sleep(0.25)
        verify(send(editor, 0x000E) == 18, "continuous typing")
        assert k.TerminateProcess(p.process, 99)
        assert k.WaitForSingleObject(p.process, 3000) == 0
    with panel(fresh) as (wnd, p):
        n = send(u.GetDlgItem(wnd, 111), 0x000E)
        verify(13 <= n <= 18, "recovered continuous typing: " + str(n) + "/18")
        snapshot(wnd, "recovery")
        click(wnd, 113)
        verify(not Path(str(fresh) + ".draft.json").exists(), "recovery saved and cleared")
        click(wnd, 125)
        click(wnd, 118)
        with panel(db, "--new") as (wnd2, p2):
            verify(wnd2 != wnd and p.pid != p2.pid, "per-library instance separation")
    print("PASS suite", flush=True)


with private_desktop() as desktop_name:
    with tempfile.TemporaryDirectory(dir=out) as temp:
        suite(Path(temp))
