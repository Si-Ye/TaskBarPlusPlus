"""Read-only measurements of an installed TaskBarPlusPlus x64 process group.
No desktop input, clipboard or window text reads. Always keep existing apps alive.
"""
import argparse
import collections
import csv
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import statistics
import time

import psutil
from live_power import H, k, u, power

k.OpenProcess.restype=H
k.OpenProcess.argtypes=[w.DWORD,w.BOOL,w.DWORD]
k.CloseHandle.argtypes=[H]
u.GetGuiResources.argtypes=[H,w.DWORD]
u.GetGuiResources.restype=w.DWORD
u.FindWindowExW.argtypes=[H,H,w.LPCWSTR,w.LPCWSTR]
u.FindWindowExW.restype=H
u.WindowFromPoint.argtypes=[w.POINT]
u.WindowFromPoint.restype=H
u.GetWindowThreadProcessId.argtypes=[H,c.POINTER(w.DWORD)]
u.GetWindowRect.argtypes=[H,c.POINTER(w.RECT)]
u.IsWindowVisible.argtypes=[H]
u.GetAncestor.argtypes=[H,w.UINT]
u.GetAncestor.restype=H
u.GetForegroundWindow.restype=H
u.GetDlgItem.argtypes=[H,c.c_int]
u.GetDlgItem.restype=H
u.GetDlgCtrlID.argtypes=[H]
u.GetDlgCtrlID.restype=c.c_int


class FocusInfo(c.Structure):
    _fields_=[("cb",w.DWORD),("flags",w.DWORD),("active",H),("focus",H),("more",H*4),("rect",w.RECT)]


def panel_focus(panel_pids):
    """Return aggregate own-window activity, never clipboard, text or key values."""
    if not panel_pids:return 0,0
    front=u.GetForegroundWindow()
    if owner(front) not in panel_pids:return 0,0
    lookup=u.GetDlgItem(front,101)
    if not lookup:return 1,0
    info=FocusInfo()
    info.cb=c.sizeof(info)
    return 1,int(bool(u.GetGUIThreadInfo(0,c.byref(info))) and info.focus==lookup)


def owner(hwnd):
    pid=w.DWORD()
    if hwnd: u.GetWindowThreadProcessId(hwnd,c.byref(pid))
    return pid.value


def geometry(pid):
    tray=u.FindWindowExW(None,None,"Shell_TrayWnd",None)
    if not tray:return (0,0,0,0,0,0,0)
    cursor=None
    bars=[]
    while True:
        cursor=u.FindWindowExW(tray,cursor,"#32770","TrafficMonitorTaskbarWindow")
        if not cursor:break
        if owner(cursor)==pid:bars.append(cursor)
    if not bars: return (0,0,0,0,0,0,0)
    bar=bars[0]
    r=w.RECT()
    assert u.GetWindowRect(bar,c.byref(r))
    hits=tray_hits=0
    for x in range(1,10):
        for y in range(1,4):
            t=u.WindowFromPoint(w.POINT(r.left+x*(r.right-r.left)//10,r.top+y*(r.bottom-r.top)//4))
            if t==bar: hits+=1
            if u.GetAncestor(t,2)==tray:tray_hits+=1
    return len(bars),int(bool(u.IsWindowVisible(bar))),hits,tray_hits,r.left,r.right,r.bottom-r.top


def lookup(folder):
    matches=[]
    for p in psutil.process_iter(["name"]):
        if (p.info["name"] or "").lower() not in ("trafficmonitor.exe","trafficmonitorsensors.exe","promptlibrary.exe"):
            continue
        try:
            if Path(p.exe()).parent==folder:matches.append(p)
        except (psutil.NoSuchProcess,psutil.AccessDenied):
            pass
    return matches


def application(p):
    with p.oneshot():
        times=p.cpu_times()
        io=p.io_counters()
        mem=p.memory_info()
        h=k.OpenProcess(0x1000,False,p.pid)
        if not h:raise c.WinError(c.get_last_error())
        try:
            return dict(cpu=times.user+times.system,private=mem.private,working=mem.rss,handles=p.num_handles(),
                        threads=p.num_threads(),gdi=u.GetGuiResources(h,0),user=u.GetGuiResources(h,1),
                        reads=io.read_count,writes=io.write_count,read_bytes=io.read_bytes,write_bytes=io.write_bytes)
        finally:
            k.CloseHandle(h)


def snapshot(host, folder, tracked=None):
    row=application(host)
    values=geometry(host.pid)
    row.update(dict(zip(("bars","shown","hits","tray_hits","left","right","height"),values)))
    # Do not send SHAppBarMessage on the sampler thread. It can block when
    # Explorer is between generations, causing a gap just when we need data.
    primary=u.FindWindowExW(None,None,"Shell_TrayWnd",None)
    r=w.RECT()
    area=-1
    if primary and u.GetWindowRect(primary,c.byref(r)):
        area=max(0,min(u.GetSystemMetrics(1),r.bottom)-max(0,r.top))
    row.update(power=power(),tray_exposed_px=area,panels=0,workers=0,helpers=0,descendants=0)
    group={host.pid:host}
    panel_pids=set()
    processes={(host.pid,host.create_time()):row["cpu"]}
    for p in lookup(folder)+host.children(recursive=True):
        group[p.pid]=p
    total={name:row[name] for name in ("cpu","private","working","handles","threads","gdi","user",
                                      "reads","writes","read_bytes","write_bytes")}
    for p in group.values():
        if p.pid==host.pid:continue
        try:
            metric=application(p)
            processes[(p.pid,p.create_time())]=metric["cpu"]
            name=p.name().lower()
            if name=="promptlibrary.exe":panel_pids.add(p.pid)
            row[{"promptlibrary.exe":"panels","trafficmonitorsensors.exe":"helpers","trafficmonitor.exe":"workers"}.get(name,"descendants")]+=1
            for key in total:total[key]+=metric[key]
        except psutil.NoSuchProcess:continue
    row.update({"group_"+key:value for key,value in total.items()})
    if tracked is not None:
        # Use process creation time as well as PID. Never export process IDs
        # or titles. Short-lived children between samples remain a lower bound.
        previous = tracked.get("processes")
        if previous is not None:
            tracked["changes"] += int(previous.keys() != processes.keys())
            tracked["cpu"] += sum(max(0.0, seconds - previous.get(identity, 0.0))
                                  for identity,seconds in processes.items())
        tracked["processes"] = processes
        row["observed_group_cpu_delta"] = tracked["cpu"]
        row["process_group_changes"] = tracked["changes"]
    row["panel_foreground"],row["search_focused"]=panel_focus(panel_pids)
    front=u.GetForegroundWindow()
    row["settings_foreground"]=int(owner(front)==host.pid and bool(u.GetDlgItem(front,5200)))
    return row


def run(runtime, out, seconds, interval):
    folder=runtime.resolve(strict=True)
    out.mkdir(parents=True,exist_ok=False)
    controller=u.FindWindowExW(None,None,"TrafficMonitor_TaskBarPlusPlus",None)
    pid=owner(controller)
    if not pid:raise RuntimeError("no active controller on this desktop")
    host=psutil.Process(pid)
    assert Path(host.exe())==folder/"TrafficMonitor.exe"
    digest=hashlib.sha256(Path(host.exe()).read_bytes()).hexdigest()
    print("Controller SHA256",digest,flush=True)
    records=[]
    tracked={"cpu":0.0,"changes":0}
    before=time.monotonic()
    next_log=60
    with (out/"steady.csv").open("x",encoding="utf8",newline="") as f:
        while True:
            stamp=time.monotonic()-before
            if not host.is_running():raise RuntimeError("observed controller exited at second "+str(int(stamp)))
            row={"elapsed":round(stamp,3),**snapshot(host,folder,tracked)}
            if not records:
                csvout=csv.DictWriter(f,fieldnames=row)
                csvout.writeheader()
            csvout.writerow(row)
            records.append(row)
            if len(records)==1 or stamp>=next_log or stamp>=seconds:
                f.flush()
                print(f"{stamp:.1f}s visible={row['shown']} hits={row['hits']}/27 handles={row['handles']} GDI={row['gdi']} USER={row['user']} private={row['private']/2**20:.2f} MiB panels={row['panels']} helpers={row['helpers']}",flush=True)
                if stamp>=next_log:next_log=(int(stamp)//60+1)*60
            if stamp>=seconds:break
            time.sleep(max(0.05,min(interval,seconds-stamp)))
    first,last=records[0],records[-1]
    summary={"host_sha256":digest,"interval_s":interval,"elapsed":last["elapsed"],"samples":len(records),
             "max_sample_gap_s":round(max(b["elapsed"]-a["elapsed"] for a,b in zip(records,records[1:])),3),
             "cpu_machine_percent":round((last["cpu"]-first["cpu"])*100/last["elapsed"]/os.cpu_count(),5),
             "group_cpu_machine_percent":round(100*tracked["cpu"]/last["elapsed"]/os.cpu_count(),5),
             "process_group_changes":tracked["changes"],
             "logical_processors":os.cpu_count(),"power":dict(collections.Counter(r["power"] for r in records)),
             "direct_taskbar_shown":sum(int(r["shown"] and r["bars"]==1) for r in records),
             "full_27_hits":sum(r["hits"]==27 for r in records),
             "external_occlusion":sum(r["tray_hits"]<27 for r in records),
             "in_tray_incomplete_hits":sum(r["tray_hits"]==27 and r["hits"]<27 for r in records)}
    for name in ("private","working","handles","threads","gdi","user","panels","helpers","workers","group_private","group_working","group_handles","group_threads","group_gdi","group_user"):
        v=[r[name] for r in records]
        summary[name]=dict(first=v[0],last=v[-1],median=statistics.median(v),low=min(v),high=max(v))
    for name in ("read_bytes","write_bytes","reads","writes"):
        summary[name]=last[name]-first[name]
        if not tracked["changes"]:
            summary["group_"+name]=last["group_"+name]-first["group_"+name]
    for name in ("panel_foreground","search_focused","settings_foreground"):
        summary[name+"_samples"]=sum(row[name] for row in records)
    (out/"summary.json").write_text(json.dumps(summary,indent=2)+"\n",encoding="utf8")
    print("Observed",len(records),"samples, host CPU",summary["cpu_machine_percent"],
          "% group CPU",summary["group_cpu_machine_percent"],"% changed groups",tracked["changes"],flush=True)


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("runtime",type=Path)
    parser.add_argument("output",type=Path)
    parser.add_argument("--seconds",type=int,default=1800)
    parser.add_argument("--interval",type=float,default=2)
    args=parser.parse_args()
    if not 1<=args.seconds<=14400 or not 0.25<=args.interval<=30:raise ValueError("duration/interval")
    run(args.runtime,args.output,args.seconds,args.interval)
