"""Reproduce the old data loss scenarios with the executable from the release ZIP."""
import argparse
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3
import subprocess
import tempfile


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    print("PASS", message, flush=True)


def invoke(db, option, path, success=True):
    result = subprocess.run([exe, "--db", db, option, path], cwd=root, capture_output=True, timeout=50)
    if result.returncode != (0 if success else 1):
        raise AssertionError(f"{option} returned {result.returncode}, expected success={success}")
    return result.stdout.decode("utf8")


def create_json(path, rows):
    with path.open("w", encoding="utf8", newline="") as f:
        json.dump(dict(format="tbpp-prompt-library", version=1, prompts=rows), f, ensure_ascii=False)


def read_rows(db):
    with closing(sqlite3.connect(db)) as conn:
        if conn.execute("pragma integrity_check").fetchall() != [("ok",)]:
            raise RuntimeError("damaged test DB")
        return conn.execute("select id,title,content from prompts order by id").fetchall()


def test():
    body = ('例文 😀e\u0301\t\r\n{{date}}\\ % _ " \n' * 9000) + '末尾  '
    live, source, exported = root / "当前库.db", root / "in.json", root / "out.json"
    tags = ["a,b", "中文，逗号", "分号;内", '含"引号']
    create_json(source, [dict(title="多行内容",content=body,tags=tags)])
    invoke(live, "--import", source)
    invoke(live, "--export", exported)
    row = json.loads(exported.read_text(encoding="utf8"))["prompts"][0]
    check(row["content"] == body and sorted(row["tags"]) == sorted(tags),
          f"{len(body)} characters, mixed CRLF/LF, combining marks, emoji, spaces and quoted tags")
    before = read_rows(live)
    good = root / "备份.sqlite3"
    invoke(live, "--backup", good)
    damaged = root / "damaged.db"
    broken = b"broken file " * 500
    damaged.write_bytes(broken)
    output = invoke(damaged, "--restore", good)
    check(read_rows(damaged) == before, "restore to damaged destination")
    rollback = Path(output.partition(" rollback=")[2].strip()).resolve(strict=True)
    check(rollback.parent == root and rollback.read_bytes() == broken, "preserve damaged original byte-for-byte")
    bad = root / "invalid-schema.db"
    with closing(sqlite3.connect(bad)) as conn:
        conn.executescript("""
        pragma user_version=2;
        create table prompts(id integer,title text,content text,category text,favorite integer,
                             created_at integer,updated_at integer,source_app text);
        create table tags(id integer,name text);
        create table prompt_tags(prompt_id integer,tag_id integer);
        """)
    invoke(live,"--restore",bad,False)
    check(read_rows(live) == before, "reject v2 schema without keys and preserve live library")
    with closing(sqlite3.connect(live)) as other:
        other.execute("begin immediate")
        invoke(live,"--restore",good,False)
        other.rollback()
    check(read_rows(live) == before,"reject restore while an independent SQLite client owns a write transaction")
    create_json(source,[dict(title="不同正文",content="part one"),dict(title="缺少正文")])
    invoke(live,"--import",source,False)
    check(read_rows(live) == before,"invalid final import row rolls back earlier rows")
    big = root / "big.db"
    blank = root / "blank.db"
    for i in range(2):
        create_json(source, [dict(title=f"group{i}-{n}", content="中"*990000) for n in range(3)])
        invoke(big,"--import",source)
    invoke(big,"--export",exported)
    size = exported.stat().st_size
    invoke(blank,"--import",exported)
    rows = read_rows(blank)
    check(size > 16 * 1024**2 and len(rows) == 6 and all(r[2] == "中"*990000 for r in rows),
          f"{size} byte JSON exported, reimported, six rows compared exactly")
    with exported.open("ab") as f:
        f.write(b" trailing")
    invoke(live, "--import",exported,False)
    check(read_rows(live) == before, "large invalid file rejected after final byte with no partial commit")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("prompt_exe", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    exe = args.prompt_exe.resolve(strict=True)
    args.output.mkdir(parents=True, exist_ok=True)
    print("prompt",hashlib.sha256(exe.read_bytes()).hexdigest(),flush=True)
    with tempfile.TemporaryDirectory(dir=args.output.resolve()) as temp:
        root = Path(temp)
        test()
