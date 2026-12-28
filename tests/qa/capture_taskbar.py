"""Capture only the visible, verified TrafficMonitor taskbar child, never a desktop screenshot."""
import argparse
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import psutil
from native_windows import H, u, gp, GdiStartup, snapshot

parser=argparse.ArgumentParser()
parser.add_argument("runtime",type=Path)
parser.add_argument("output",type=Path)
args=parser.parse_args()
runtime=args.runtime.resolve(strict=True)
args.output.mkdir(parents=True,exist_ok=False)
shell=u.FindWindowExW(None,None,"Shell_TrayWnd",None)
if not shell:raise RuntimeError("Explorer not found")
bar=None
while True:
    bar=u.FindWindowExW(shell,bar,"#32770","TrafficMonitorTaskbarWindow")
    if not bar:raise RuntimeError("missing monitored child")
    own=w.DWORD()
    if u.GetWindowThreadProcessId(bar,c.byref(own)) and psutil.Process(own.value).exe().casefold()==str(runtime/"TrafficMonitor.exe").casefold():
        break
rect=w.RECT()
assert u.IsWindowVisible(H(bar)) and u.GetWindowRect(bar,c.byref(rect))
if not (0<rect.right-rect.left<=1800 and 0<rect.bottom-rect.top<=180):
    raise RuntimeError("not a taskbar-sized window")
ctx=H()
assert gp.GdiplusStartup(c.byref(ctx),c.byref(GdiStartup(1)),None)==0
try:
    snapshot(bar,"bar",args.output)
    print("PASS visible owned native child",rect.right-rect.left,rect.bottom-rect.top)
finally:
    gp.GdiplusShutdown(ctx)
