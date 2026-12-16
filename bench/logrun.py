"""Time shell, document, scrolling and search against independently computed fixture values."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import statistics
import subprocess as sp
import tempfile
import time
import uuid

fields = ("shell_ms","line_ms","scroll_ms","index_ms","search_ms","all_matches_ms","controls_ms")


def check(row, token, info):
    if not token or row["id"] != token or not row["ok"]:
        raise ValueError("wrong or failed run")
    if row["first"] != info["first"][0] or row["scrolled"] != info["first"][2]:
        raise ValueError("wrong visible page")
    if row["matches"]!=len(info["matches"]) or row["last"] != info["last"] or row["rows"] != info["rows"] or row["match"] != info["matches"][0]:
        raise ValueError("wrong index or search")
    if "match_paint_ms" in row:
        if (row["visible_match"] != row["match"] or not math.isfinite(row["match_paint_ms"])
                or row["match_paint_ms"] < row["all_matches_ms"] or row["scan_reads"] < 2
                or row["scan_bytes"] != 2*info["bytes"] or row["index_bytes"] < 8*(row["rows"]+1)
                or ("match_digest" in info and row["match_digest"] != info["match_digest"])):
            raise ValueError("wrong displayed match or scan statistics")
    if not all(math.isfinite(row[k]) and row[k] > 0 for k in fields):
        raise ValueError("invalid timestamps")
    if not (row["shell_ms"] <= row["line_ms"] <= row["scroll_ms"] <= row["search_ms"]
            and row["index_ms"] <= row["search_ms"] <= row["all_matches_ms"]):
        raise ValueError("invalid event order")


def run(exe, path, info, delay=0):
    with tempfile.TemporaryDirectory(prefix="wzlog-") as work:
        result=Path(work)/'sample.json'
        token=uuid.uuid4().hex
        start=time.perf_counter_ns()
        sp.run([exe,'--exercise',path,result,token,str(delay)],check=True,timeout=35,
               creationflags=sp.CREATE_NO_WINDOW)
        duration=(time.perf_counter_ns()-start)/1e6
        row=json.loads(result.read_bytes())
        check(row,token,info)
        if duration+1 < row["all_matches_ms"]:
            raise ValueError("duration shorter than reported search")
        row["exit_ms"]=duration
        return row


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("manifest",type=Path)
    parser.add_argument("out",type=Path)
    parser.add_argument("exe",type=Path,nargs="+")
    parser.add_argument("--runs",type=int,default=30)
    parser.add_argument("--file",choices=["small.log","million.log"],default="million.log")
    parser.add_argument("--delay",type=int,default=0)
    args=parser.parse_args()
    if args.runs<1 or (len(args.exe)>1 and args.runs<30) or args.delay<0 or args.delay>10000:
        parser.error("invalid runs or delay")
    info=json.loads(args.manifest.read_bytes())['files'][args.file]
    path=args.manifest.absolute().parent/args.file
    if hashlib.sha256(path.read_bytes()).hexdigest()!=info['sha256']:
        raise ValueError("fixture changed")
    info["bytes"]=path.stat().st_size
    with path.open("rb") as stream:
        first_hit=next(line for line in stream if b"needle" in line)
        info["match_digest"]=hashlib.sha256(first_hit.rstrip(b"\r\n")).hexdigest()
    result=dict(schema=1,input=info["sha256"],delay=args.delay,results=[])
    if args.out.exists():
        raise FileExistsError(args.out)
    args.out.parent.mkdir(parents=True,exist_ok=True)
    for exe in args.exe:
        result['results'].append(dict(name=exe.name,sha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                                      first=run(exe.absolute(),path,info,args.delay),warm=[]))
    for pair in range(args.runs):
        order=range(len(args.exe))
        for i in reversed(order) if pair%2 else order:
            sample=run(args.exe[i].absolute(),path,info,args.delay)
            result['results'][i]['warm'].append(dict(pair=pair,**sample))
    for item in result['results']:
        item['summary']={}
        extra=("match_paint_ms",) if "match_paint_ms" in item["first"] else ()
        for key in fields+extra:
            v=sorted(r[key] for r in item['warm'])
            item['summary'][key]=dict(p50=statistics.median(v),p95=v[math.ceil(.95*len(v))-1])
        print(item['name'],item['summary'],flush=True)
    with args.out.open('x',encoding='utf-8') as f:
        json.dump(result,f,indent=2)


if __name__=="__main__":
    main()
