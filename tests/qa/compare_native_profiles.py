"""Interleaved x64 comparison on one private desktop with the same shell fixture.
Runs only verified local builds. The installed program and all personal profiles stay untouched.
No conclusion about the real Explorer's rendering or the discrete GPU may be drawn from these data.
"""
import argparse
import csv
from ctypes import wintypes as w
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import shutil
from statistics import median
import sys
import tempfile
import time

import psutil
from native_windows import H, u, native_process, private_desktop, snapshot as capture
from live_soak import application, owner
from live_power import power, active_display_routes, AdapterStatus


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def wait_bar(tray,pid,timeout):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        bar=u.FindWindowExW(tray,None,"#32770","TrafficMonitorTaskbarWindow")
        if bar and owner(bar)==pid and u.IsWindowVisible(H(bar)):return bar
        time.sleep(.1)
    raise RuntimeError("no visible reference test child")


def sample(host, tray, child, expected):
    alive=[host]+host.children(recursive=True)
    if not u.IsWindowVisible(H(child)) or owner(child)!=host.pid:
        raise RuntimeError("changed or invisible monitor child")
    if u.FindWindowExW(tray,None,"#32770","TrafficMonitorTaskbarWindow")!=child:
        raise RuntimeError("lost test parent")
    rect=w.RECT()
    if not u.GetWindowRect(child,c.byref(rect)): raise RuntimeError("test geometry unavailable")
    parent=w.RECT()
    if not u.GetWindowRect(tray,c.byref(parent)):raise RuntimeError("test parent unavailable")
    if rect.right<=rect.left or rect.bottom<=rect.top or rect.top<parent.top or rect.bottom>parent.bottom or rect.left<parent.left or rect.right>parent.right:
        raise RuntimeError("off-bar rendering")
    data=dict(left=rect.left,top=rect.top,width=rect.right-rect.left,height=rect.bottom-rect.top,count=len(alive))
    for p in alive:
        metrics=application(p)
        for k,v in metrics.items():
            data[k]=data.get(k,0)+v
    if {p.pid for p in alive} != expected:
        raise RuntimeError("Changed process group during measurement")
    data["power"]=power()
    return data


def exercise(variant, exe, cfg, output, desktop, tray, i, args):
    with tempfile.TemporaryDirectory(dir=output) as td:
        run=Path(td)
        shutil.copyfile(exe,run/"TrafficMonitor.exe")
        with_worker = args.gpu and variant == "patch"
        if with_worker:
            worker = exe.with_name("TrafficMonitorSensors.exe")
            shutil.copyfile(worker, run/worker.name)
            assert digest(worker) == digest(run/worker.name)
        shutil.copyfile(cfg,run/"config.ini")
        (run/"global_cfg.ini").write_text("[config]\nportable_mode = true\n",encoding="utf8")
        assert digest(run/"TrafficMonitor.exe")==digest(exe)
        assert digest(run/"config.ini")==digest(cfg)
        cls="TrafficMonitor_TaskBarPlusPlus" if variant=="patch" else "TrafficMonitor_r7XZaS4p"
        print("begin",variant,i,digest(exe),flush=True)
        with native_process(run/"TrafficMonitor.exe",desktop,run,[],cls) as (controller,p):
            host=psutil.Process(p.pid)
            if Path(host.exe())!=run/"TrafficMonitor.exe": raise RuntimeError("unexpected process")
            child=wait_bar(tray,p.pid,10)
            if args.gpu:
                for _ in range(args.warmup):
                    if power()!="AC" or ("NVIDIA","NVIDIA") not in active_display_routes():
                        raise RuntimeError("AC or direct route changed during GPU warm-up")
                    time.sleep(1)
            else:
                time.sleep(args.warmup)
            targets = host.children(recursive=True)
            if with_worker:
                if (len(targets)!=1 or Path(targets[0].exe()) != run/"TrafficMonitorSensors.exe" or
                        targets[0].cmdline()[-2:] != ["--queries","gpu.active_load_percent"]):
                    raise RuntimeError("Missing or unexpected protected GPU worker")
            elif targets:
                raise RuntimeError("Unexpected child for single-process profile")
            expected = {p.pid for p in [host]+targets}
            if args.gpu:
                capture(child, f"{variant}-{i}", output)
            first=time.monotonic()
            data=[]
            with (output/f"{variant}-{i}.csv").open("x",encoding="utf-8",newline="") as fh:
                for n in range(args.seconds+1):
                    if n:
                        time.sleep(max(0,first+n-time.monotonic()))
                    r={"elapsed":round(time.monotonic()-first,4),**sample(host,tray,child,expected)}
                    if args.gpu and (r["power"]!="AC" or ("NVIDIA","NVIDIA") not in active_display_routes()):
                        raise RuntimeError("AC or direct route changed during GPU comparison")
                    if not data:
                        writer=csv.DictWriter(fh,fieldnames=r.keys())
                        writer.writeheader()
                    writer.writerow(r)
                    data.append(r)
            if len({r["power"] for r in data})!=1:raise RuntimeError("Power source changed during measurement")
            elapsed=round(data[-1]["elapsed"]-data[0]["elapsed"],4)
            summary=dict(variant=variant,round=i,elapsed=elapsed,power=data[0]["power"],samples=len(data),
                         cpu_pct=round(100*(data[-1]["cpu"]-data[0]["cpu"])/elapsed/os.cpu_count(),6))
            for key in ("private","working","handles","threads","gdi","user","count","width","height"):
                summary[key]=median(r[key] for r in data)
            for key in ("reads","writes","read_bytes","write_bytes"):
                summary[key]=data[-1][key]-data[0][key]
        if host.is_running():raise RuntimeError("host still active")
        print("PASS",variant,i,f'{summary["cpu_pct"]:.5f}% private {summary["private"]/2**20:.2f} MiB',
              "processes",summary["count"],"width",summary["width"],"height",summary["height"],flush=True)
        return summary


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--references",type=Path,required=True)
    parser.add_argument("--runtime",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--warmup",type=int,default=30)
    parser.add_argument("--seconds",type=int,default=120)
    parser.add_argument("--rounds",type=int,choices=[1,2,3],default=3)
    parser.add_argument("--gpu",action="store_true",help="five metrics, AC and active NVIDIA output only")
    args=parser.parse_args()
    if args.warmup<1 or args.seconds<2:raise ValueError("invalid sample window")
    out=args.output.resolve()
    out.mkdir(exist_ok=False,parents=True)
    cfg=Path(__file__).resolve().with_name("baseline-config.ini")
    if args.gpu:
        cfg=cfg.with_name("baseline-gpu.ini")
    builds={n:(args.references/n/"Bin/x64/Release (lite)/TrafficMonitor.exe").resolve(strict=True) for n in ("official","base")}
    builds["patch"]=(args.runtime/"TrafficMonitor.exe").resolve(strict=True)
    info=dict(ini=digest(cfg),binaries={n:digest(p) for n,p in builds.items()},warmup=args.warmup,
              duration=args.seconds,processors=os.cpu_count(),mode="private Win32 desktop and same simulated shell")
    if args.gpu:
        info["worker"]=digest(builds["patch"].with_name("TrafficMonitorSensors.exe"))
        info["metrics"]=["upload","download","CPU","RAM","GPU"]
    print("condition",info["mode"],"configuration",info["ini"],flush=True)
    (out/"inputs.json").write_text(json.dumps(info,indent=2)+"\n",encoding="utf8")
    order=["official","base","patch"]
    results=[]
    with private_desktop() as desktop:
        fixture=str(Path(__file__).resolve().with_name("native_taskbar_events.py"))
        with native_process(Path(sys.executable),desktop,out,["-B",fixture,"--fixture"],"Shell_TrayWnd") as (tray,proc):
            for i in range(args.rounds):
                for variant in order[i:]+order[:i]:
                    if variant!="patch" or args.gpu:
                        # Legacy builds collect PDH groups independently of their display mask.
                        # Do not run them on a laptop with a sleeping discrete adapter.
                        with AdapterStatus() as devices:
                            physical=[v for key,v in devices.sample().items() if key.startswith("NVIDIA-")]
                        if power()!="AC" or physical!=["D0"] or ("NVIDIA","NVIDIA") not in active_display_routes():
                            raise RuntimeError("Reference run deferred outside the AC/discrete-output test setup")
                    entry=exercise(variant,builds[variant],cfg,out,desktop,tray,i+1,args)
                    results.append(entry)
                    (out/"rounds.json").write_text(json.dumps(results,indent=2)+"\n",encoding="utf8")
                    if owner(tray)!=proc.pid:raise RuntimeError("fixture changed")
    for v in order:
        r=[row for row in results if row["variant"]==v]
        print("MEDIAN",v,median(row["cpu_pct"] for row in r),
              *[round(median(row[k] for row in r)/2**20,3) for k in ("private","working")],
              *[median(row[k] for row in r) for k in ("handles","threads","gdi","user")],flush=True)


if __name__=="__main__":
    main()
