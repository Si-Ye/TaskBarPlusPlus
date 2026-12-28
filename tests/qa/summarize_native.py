"""Recompute performance summaries from the native acceptance CSV files."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median


def rows(path):
    with path.open(encoding="utf-8-sig", newline="") as f:
        return list(csv.DictReader(f))


def describe(records, cpu_count):
    start, end = records[0], records[-1]
    interval = end["s"] - start["s"]
    if interval <= 0:
        raise ValueError("Empty interval")
    delta_cpu = end["cpu"] - start["cpu"]
    if delta_cpu < 0:
        raise ValueError("counter reset")
    output = dict(interval_s=round(interval,3), samples=len(records),
                  cpu_percent=round(100 * delta_cpu / cpu_count / interval, 5))
    for key in ("private_MiB","working_MiB","handles","threads","gdi","user"):
        if key in start:
            vals = [r[key] for r in records]
            output[key] = dict(median=round(median(vals),3), first=round(vals[0],3), last=round(vals[-1],3),
                               low=round(min(vals),3), high=round(max(vals),3))
    for key in ("reads","writes"):
        output[key] = int(end[key] - start[key])
    return output


def process_groups(path, cpu_count):
    # Every tick in native_lifecycle.py writes a block with the same process set.
    phases = {}
    for r in rows(path):
        phases.setdefault(r["phase"],[]).append(r)
    result = {}
    for phase, all_rows in phases.items():
        key = "pid" if "pid" in all_rows[0] else "process"
        group = set(r[key] for r in all_rows)
        stride = len(group)
        samples = []
        for i in range(0,len(all_rows),stride):
            block = all_rows[i:i+stride]
            if set(r[key] for r in block) != group or len(block) != stride:
                raise ValueError("incomplete sample for " + phase)
            totals = {name:sum(float(r[name]) for r in block)
                      for name in ("cpu","private","working","handles","threads","reads","writes")}
            totals["s"] = float(block[-1]["seconds"])
            totals["private_MiB"] = totals["private"] / (1024**2)
            totals["working_MiB"] = totals["working"] / (1024**2)
            samples.append(totals)
        summary = describe(samples,cpu_count)
        summary["processes"] = sorted(r["name"] for r in all_rows[:stride])
        result[phase] = summary
    return result


def cycles(path):
    result = {}
    groups = {}
    for r in rows(path):
        groups.setdefault(r["phase"],[]).append(r)
    for phase, group in groups.items():
        data = {"cycles":len(group)}
        if [int(r["cycle"]) for r in group] != list(range(1,len(group)+1)):
            raise ValueError("inconsistent stop cycles")
        for key in ("handles","threads","gdi","user","private","working","children"):
            values = [int(row[key]) for row in group]
            data[key] = dict(first=values[0],last=values[-1],low=min(values),high=max(values))
        result[phase]=data
    return result


def live(path, cpu_count):
    records=[]
    for r in rows(path):
        records.append(dict(s=float(r["t"]),cpu=float(r["cpu"]),private_MiB=float(r["private_MiB"]),
                            working_MiB=float(r["ws_MiB"]),
                            **{key:int(r[key]) for key in ("handles","threads","gdi","user","reads","writes")}))
    return describe(records,cpu_count)


if __name__ == "__main__":
    p=argparse.ArgumentParser()
    p.add_argument("--processors",type=int,required=True)
    p.add_argument("--resources",type=Path, required=True)
    p.add_argument("--plugins",type=Path, required=True)
    p.add_argument("--cycles",type=Path, required=True)
    p.add_argument("--bars",type=Path,nargs="+",required=True)
    p.add_argument("--output",type=Path,required=True)
    args=p.parse_args()
    phases = process_groups(args.resources,args.processors)
    phases.update(process_groups(args.plugins,args.processors))
    stressed=cycles(args.cycles)
    bars=[live(path,args.processors) for path in args.bars]
    medians={"cpu_percent":median(r["cpu_percent"] for r in bars)}
    for key in ("private_MiB","working_MiB","handles","threads","gdi","user"):
        medians[key]=median(r[key]["median"] for r in bars)
    result=dict(logical_processors=args.processors,groups=phases,stress=stressed,taskbar_rounds=bars,
                taskbar_medians=medians)
    args.output.write_text(json.dumps(result,ensure_ascii=False,indent=2)+"\n",encoding="utf8")
    for name,values in phases.items():
        print(name,len(values["processes"]),values["cpu_percent"],values["private_MiB"]["median"],
              values["working_MiB"]["median"],values["handles"]["first"],values["handles"]["last"])
    print("taskbar",medians)
    for name,data in stressed.items():
        print(name,data["cycles"],*(f"{k} {data[k]['first']}->{data[k]['last']}"
                                  for k in ("handles","gdi","user","children")))
