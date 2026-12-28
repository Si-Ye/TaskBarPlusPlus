"""Verify portable controller isolation using two private Windows desktops."""
import argparse
from pathlib import Path
import shutil
import tempfile
from native_windows import H, u, k, private_desktop, native_process, relaunch

parser=argparse.ArgumentParser()
parser.add_argument("runtime",type=Path)
parser.add_argument("output",type=Path)
args=parser.parse_args()
args.output.mkdir(parents=True,exist_ok=False)
kind="TrafficMonitor_TaskBarPlusPlus"


def prepare(root):
    root.mkdir()
    target=root/"TrafficMonitor.exe"
    shutil.copyfile(args.runtime/"TrafficMonitor.exe",target)
    (root/"global_cfg.ini").write_text("[config]\nportable_mode = true\n",encoding="utf8")
    (root/"config.ini").write_text(
        "[general]\ncheck_update_when_start = false\nshow_notify_icon = true\n"
        "[config]\nhide_main_window = true\nshow_task_bar_wnd = false\n"
        "[modules]\nmonitor_enabled = false\nprompt_library_enabled = false\nportable_prompts = true\n"
        "[other]\nno_multistart_warning = true\n",encoding="utf8")
    return target


with tempfile.TemporaryDirectory(dir=args.output.resolve()) as td:
    first=prepare(Path(td)/"first")
    second=prepare(Path(td)/"second")
    with private_desktop() as one:
        with native_process(first,one,first.parent,[],kind) as (a,p):
            relaunch(second,one,second.parent,[])
            assert u.IsWindow(H(a)) and k.WaitForSingleObject(p.process,0)!=0
            print("PASS second controller on same desktop refused",flush=True)
            with private_desktop() as two:
                relaunch(first,two,first.parent,[])
                assert not u.FindWindowExW(None,None,kind,None)
                print("PASS same profile on separate desktop refused",flush=True)
                with native_process(second,two,second.parent,[],kind) as (b,q):
                    assert p.pid!=q.pid and k.WaitForSingleObject(p.process,0)!=0
                    print("PASS independent profiles on independent desktops",flush=True)
            assert u.IsWindow(H(a)) and k.WaitForSingleObject(p.process,0)!=0
            print("PASS closing one preserves the other",flush=True)
