"""Create a new synthetic DB through a directory alias, then open the real path."""
import argparse
import ctypes as c
from pathlib import Path
import time

from native_windows import H, k, u, click, native_process, private_desktop, relaunch

parser = argparse.ArgumentParser()
parser.add_argument("exe", type=Path)
parser.add_argument("directory", type=Path)
parser.add_argument("alias", type=Path)
args = parser.parse_args()
exe = args.exe.resolve(strict=True)
directory = args.directory.resolve(strict=True)
alias = args.alias.absolute()
if alias.resolve(strict=True) != directory or alias == directory:
    raise ValueError("expected a second path for the test directory")
db = directory / "新建库.sqlite3"
via = alias / db.name
if db.exists():
    raise FileExistsError(db)
with private_desktop() as desk:
    with native_process(exe,desk,directory,["--db",str(via)],"TBPPPromptLibraryWnd",101) as (wnd,proc):
        assert db.exists() and via.samefile(db)
        click(wnd,118)
        for index,second in enumerate([db,via,db]):
            relaunch(exe,desk,directory,["--db",str(second),"--new"])
            time.sleep(0.15)
            assert u.IsWindowVisible(H(u.GetDlgItem(wnd,111)))
            assert k.WaitForSingleObject(proc.process,0)!=0
            click(wnd,125)
            print("PASS same editor for new database opened by alias and real path",index+1,flush=True)
