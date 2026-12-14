"""Record five interleaved pairs per GPU profile. CSV reports submitted frame intervals, not GPU timestamps."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import subprocess
import time


def percentile(values, p):
    return sorted(values)[math.ceil(len(values)*p)-1]


def measure(exe, count, output, background=False):
    start = time.monotonic()
    args=[exe,"--load",str(count)]
    if background:
        args.append("--background")
    with output.open("xb") as file, output.with_suffix(".device.txt").open("xb") as log:
        with subprocess.Popen(args,stdin=subprocess.DEVNULL,stdout=file,stderr=log,
                              creationflags=subprocess.CREATE_NO_WINDOW) as child:
            print(output.stem,"pid",child.pid,flush=True)
            try:
                code=child.wait(timeout=195)
            except BaseException:
                child.kill()
                child.wait()
                raise
            if code:
                raise RuntimeError(f"{output}: child exit {code}")
    duration = time.monotonic()-start
    with output.open() as file:
        rows = list(csv.DictReader(file))
    width = 3440 if count==20000 else 2560
    if len(rows)<100 or duration < 149 or float(rows[-1]["elapsed_ms"]) < 149000:
        raise ValueError(f"{output}: insufficient samples")
    for row in rows:
        if [int(row[k]) for k in ("objects","visible","width","height")] != [count,count*2//5,width,1440]:
            raise ValueError(f"{output}: wrong workload {row}")
    if any(float(a["elapsed_ms"])>=float(b["elapsed_ms"]) for a,b in zip(rows,rows[1:])):
        raise ValueError(f"{output}: nonmonotonic samples")
    result = {"seconds":duration,"frames":len(rows),"max_debt":max(int(r["debt"]) for r in rows),
              "end_debt":int(rows[-1]["debt"]), "background":background}
    device = output.with_suffix(".device.txt").read_text(encoding="utf-8",errors="replace")
    if background and ("backend=direct3d12" not in device or "background=1" not in device or "ticks=" not in device):
        raise ValueError(f"{output}: missing GPU metadata")
    for field in ("frame_ms","simulation_ms","prepare_ms","acquire_ms","submit_ms"):
        values = [float(r[field]) for r in rows]
        if not all(math.isfinite(x) and x >= 0 for x in values):
            raise ValueError("invalid interval")
        result[field] = {str(p):percentile(values,p) for p in (.5,.95,.99)}
    thresholds = (16.67,25.0) if count==20000 else (8.33,12.0)
    result["within_budget"] = (result["end_debt"]==0 and
                               result["frame_ms"]["0.95"]<=thresholds[0] and
                               result["frame_ms"]["0.99"]<=thresholds[1] and
                               result["simulation_ms"]["0.95"]<=25.0)
    return result


if __name__=="__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("a",type=Path)
    parser.add_argument("b",type=Path)
    parser.add_argument("out",type=Path)
    parser.add_argument("--background",action="store_true",help="Keep a non-activating render window behind other applications")
    args = parser.parse_args()
    args.out.mkdir(parents=True)
    data = {"sha256":[hashlib.sha256(p.read_bytes()).hexdigest() for p in (args.a,args.b)],"runs":[]}
    for i in range(5):
        for count in (5000,20000):
            order = [("a",args.a),("b",args.b)]
            if i%2:
                order.reverse()
            for label,exe in order:
                key=f"{count}-{i+1}-{label}"
                result = measure(exe.absolute(),count,args.out/(key+".csv"),args.background)
                data["runs"].append({"key":key,**result})
                (args.out/"series.json").write_text(json.dumps(data,indent=2))
                print(key,result["frame_ms"],"debt",result["max_debt"],flush=True)

    if not all(row["within_budget"] for row in data["runs"]):
        raise SystemExit("frame budget exceeded or simulation debt remains")
