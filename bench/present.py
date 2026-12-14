"""Supplementary process-scoped GPU timing. Run separately from the acceptance trials."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import statistics
import subprocess as sp
import time
import uuid

from realtime import percentile


def diagnostic(exe, presentmon, count, output):
    command = [exe,"--load",str(count),"--background"]
    folder = output/str(count)
    folder.mkdir()
    with (folder/"frames.csv").open("xb") as frames, (folder/"device.txt").open("xb") as device:
        started = time.monotonic()
        with sp.Popen(command, stdout=frames, stderr=device, stdin=sp.DEVNULL,
                      creationflags=sp.CREATE_NO_WINDOW) as child:
            print("scene",count,"pid",child.pid,flush=True)
            try:
                # The renderer has 30 s of warm-up. Wait for recorded rows before starting a trace.
                deadline = started+50
                while time.monotonic()<deadline and child.poll() is None:
                    with (folder/"frames.csv").open("rb") as observed:
                        if observed.read(2048).count(b"\n")>10:
                            break
                    time.sleep(.5)
                else:
                    raise RuntimeError("no measurements after warm-up")
                with (folder/"monitor.txt").open("xb") as log:
                    monitor=sp.run([presentmon,"--process_id",str(child.pid),"--no_console_stats",
                                    "--timed","80","--terminate_after_timed","--no_track_input",
                                    "--session_name","WinZero_"+uuid.uuid4().hex,
                                    "--output_file",folder/"presents.csv","--v2_metrics"],
                                   stdout=log,stderr=sp.STDOUT,stdin=sp.DEVNULL,timeout=100,
                                   creationflags=sp.CREATE_NO_WINDOW)
                code=child.wait(timeout=max(5,190-(time.monotonic()-started)))
            except BaseException:
                child.kill()
                child.wait()
                raise
            if code or monitor.returncode:
                raise RuntimeError(f"scene exit {code}, monitor exit {monitor.returncode}")
    with (folder/"presents.csv").open(encoding="utf-8-sig") as file:
        rows=list(csv.DictReader(file))
    if len(rows)<100 or any(int(r["ProcessID"])!=child.pid for r in rows):
        raise ValueError("insufficient or unrelated samples")
    result={"count":count, "samples":len(rows), "pid":child.pid}
    for metric in ("GPUBusy","GPUTime","GPUWait","CPUBusy","CPUWait","DisplayLatency","DisplayedTime"):
        values=[float(r[metric]) for r in rows if r.get(metric) not in (None,"","NA","N/A")]
        if not values:
            continue
        if not all(math.isfinite(x) and x>=0 for x in values):
            raise ValueError(f"invalid {metric}")
        result[metric]={"samples":len(values),"p50":statistics.median(values),
                        "p95":percentile(values,.95),"p99":percentile(values,.99)}
    if "GPUBusy" not in result or result["GPUBusy"]["p95"]<=0:
        raise ValueError("no GPU busy data for this process")
    print(json.dumps(result),flush=True)
    return result


if __name__=="__main__":
    cli=argparse.ArgumentParser()
    cli.add_argument("program",type=Path)
    cli.add_argument("monitor",type=Path)
    cli.add_argument("dest",type=Path)
    args=cli.parse_args()
    args.dest.mkdir(parents=True,exist_ok=False)
    report={"program":hashlib.sha256(args.program.read_bytes()).hexdigest(),
            "monitor":hashlib.sha256(args.monitor.read_bytes()).hexdigest(),"runs":[]}
    for n in (5000,20000):
        report["runs"].append(diagnostic(args.program.resolve(),args.monitor.resolve(),n,args.dest.resolve()))
        (args.dest/"measurements.json").write_text(json.dumps(report,indent=2))
