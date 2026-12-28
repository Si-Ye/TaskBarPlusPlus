"""Recompute the release numbers from anonymous per-process and point-counter data."""
from pathlib import Path
from collections import Counter
import csv
import json
from statistics import median
import argparse

from summarize_native import process_groups,cycles


def read_csv(path):
    with path.open(encoding="utf-8-sig",newline="") as f:
        return list(csv.DictReader(f))


def steady(samples, processors, time_key="elapsed"):
    seconds=float(samples[-1][time_key])-float(samples[0][time_key])
    gap=max(float(b[time_key])-float(a[time_key]) for a,b in zip(samples,samples[1:]))
    if seconds<=0:raise ValueError("invalid interval")
    delta=float(samples[-1]["cpu"])-float(samples[0]["cpu"])
    if delta<0:raise ValueError("process lifetime changed")
    obj={"seconds":round(seconds,3),"n":len(samples),"cpu_pct":round(100*delta/seconds/processors,6),
         "max_gap_s":round(gap,3),"power":dict(Counter(r["power"] for r in samples))}
    for key in ("private","working","handles","threads","gdi","user","width","height","count",
                "panels","helpers","workers","group_private","group_working","group_handles","group_threads",
                "group_gdi","group_user","left","right"):
        if key not in samples[0]:continue
        scale=2**20 if "private" in key or "working" in key else 1
        values=[round(int(row[key])/scale,4) for row in samples]
        obj[key]=dict(low=min(values),high=max(values),first=values[0],last=values[-1],median=median(values))
    for key in ("reads","writes","read_bytes","write_bytes"):
        obj[key]=int(samples[-1][key])-int(samples[0][key])
    if "hits" in samples[0]:
        if "observed_group_cpu_delta" in samples[-1]:
            group_delta=float(samples[-1]["observed_group_cpu_delta"])-float(samples[0]["observed_group_cpu_delta"])
            obj["group_cpu_pct"]=round(100*group_delta/seconds/processors,6)
            obj["group_changes"]=int(samples[-1]["process_group_changes"])-int(samples[0]["process_group_changes"])
            if not obj["group_changes"]:
                for key in ("group_reads","group_writes","group_read_bytes","group_write_bytes"):
                    obj[key]=int(samples[-1][key])-int(samples[0][key])
        obj["hits_27"]=sum(row["hits"]=="27" for row in samples)
        obj["single_visible"]=sum(row["bars"]=="1" and row["shown"]=="1" for row in samples)
        obj["hidden_child"]=sum(row["bars"]=="1" and row["shown"]=="0" for row in samples)
        obj["visible_bad_hits"]=sum(row["shown"]=="1" and row["hits"]!="27" for row in samples)
        obj["missing_child"]=sum(row["bars"]=="0" for row in samples)
        obj["duplicate_child"]=sum(int(row["bars"])>1 for row in samples)
        obj["outside_cover"]=sum(int(row["tray_hits"])<27 for row in samples)
        obj["bad_target_in_shell"]=sum(row["tray_hits"]=="27" and row["hits"]!="27" for row in samples)
        for k in ("settings_foreground","panel_foreground","search_focused"):
            if k in samples[0]:obj[k+"_samples"]=sum(int(row[k]) for row in samples)
        increments=[]
        for a,b in zip(samples,samples[1:]):
            if all(a[k]==b[k] for k in ("panels","helpers","workers","descendants")):
                t=float(b[time_key])-float(a[time_key])
                c=float(b["group_cpu"])-float(a["group_cpu"])
                if c>=0:increments.append((t,c))
        if increments:
            obj["group_cpu_adjacent_pct"]=round(sum(c for _,c in increments)*100/(sum(t for t,_ in increments)*processors),6)
            obj["group_covered_seconds"]=round(sum(t for t,_ in increments),3)
    return obj


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("data",type=Path)
    parser.add_argument("output",type=Path)
    args=parser.parse_args()
    d=args.data
    info=json.loads((d/"comparison/inputs.json").read_text(encoding="utf8"))
    n=info["processors"]
    summary={"logical_processors":n,"metrics_units":{"private":"MiB","working":"MiB","cpu_pct":"machine-normalized percent"},
             "comparison":{}}
    for name in ("official","base","patch"):
        rows=[steady(read_csv(d/f"comparison/{name}-{i}.csv"),n) for i in range(1,4)]
        group_size=2 if "worker" in info and name=="patch" else 1
        if not all(r["n"]==info["duration"]+1 and r["count"]["high"]==r["count"]["low"]==group_size
                   and set(r["power"])=={"AC"} for r in rows):
            raise RuntimeError("comparison scope mismatch")
        stats={"rounds":rows,"cpu_pct":median(r["cpu_pct"] for r in rows)}
        for col in ("private","working","handles","threads","gdi","user","width","height"):
            stats[col]=median(r[col]["median"] for r in rows)
        summary["comparison"][name]=stats
        print(name,stats["cpu_pct"],stats["private"],stats["working"],stats["handles"],stats["threads"])
    real=read_csv(d/"live.csv")
    summary["live"]=steady(real,n)
    summary["pre_fix_soak"]=steady(read_csv(d/"pre-fix-measurement.csv"),n)
    if "worker" in info:
        if len(real)<2 or float(real[-1]["elapsed"])<1800:raise RuntimeError("incomplete final soak")
        if not info.get("metrics") or "GPU" not in info["metrics"]:raise RuntimeError("missing GPU comparison")
        five=min(range(len(real)),key=lambda index:abs(float(real[index]["elapsed"])-300))
        summary["live_first_five_minutes"]=steady(real[:five+1],n)
        if (d/"after-comparison.csv").is_file():
            after=read_csv(d/"after-comparison.csv")
            if float(after[-1]["elapsed"])<300:raise RuntimeError("incomplete separate measurement")
            summary["after_comparison"]=steady(after,n)
    summary["isolated"]=process_groups(d/"resources.csv",n)
    summary["isolated"].update(process_groups(d/"plugins.csv",n))
    summary["cycles"]=cycles(d/"cycles.csv")
    print("live",*[summary["live"][k] for k in ("n","seconds","cpu_pct","hits_27","single_visible","max_gap_s")])
    for label,val in summary["cycles"].items():
        print(label,val["cycles"],*(f"{k} {val[k]['first']} to {val[k]['last']}" for k in ("handles","gdi","user","children")))
    args.output.write_text(json.dumps(summary,ensure_ascii=False,indent=2)+"\n",encoding="utf8")


if __name__=="__main__":
    main()
