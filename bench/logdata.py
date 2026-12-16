"""Reproducible, machine-independent UTF-8 logs. No production data."""
import argparse
import hashlib
import json
from pathlib import Path


def build(folder, count=1_000_000, seed=110):
    if count < 128:
        raise ValueError("use at least 128 rows")
    folder.mkdir(parents=True, exist_ok=False)
    files = {}

    def record(name, rows, valid=True):
        digest = hashlib.sha256()
        first, last, matches = [], None, []
        n = 0
        with (folder/name).open("xb") as f:
            for n, line in enumerate(rows, 1):
                if n <= 3:
                    first.append(hashlib.sha256(line).hexdigest())
                last = line
                if b"needle" in line:
                    matches.append(n)
                row = line + b"\r\n"
                f.write(row)
                digest.update(row)
        files[name] = dict(rows=n,bytes=(folder/name).stat().st_size, first=first, last=hashlib.sha256(last).hexdigest() if last else None,
                           matches=matches, valid=valid, sha256=digest.hexdigest())

    def stream(n):
        state = seed
        for i in range(1, n+1):
            state = (state*1664525 + 1013904223) & 0xffffffff
            level = ("INFO","WARN","DEBUG","ERROR")[state >> 30]
            msg = "needle • контроль 漢字" if i % 7919 == 0 or i == 17 else "checkpoint accepted"
            if i in (27,28):
                yield b"12:34:56\tINFO\tDuplicate message"
            else:
                yield f"{i//3600%24:02}:{i//60%60:02}:{i%60:02}\t{level}\t{msg} / batch {state:08X}".encode()
    record("small.log",stream(256))
    record("million.log",stream(count))
    record("empty.log",[])
    record("boundary.log",[b'a'*65535+"😀".encode(),b'x'*65529, b'needle', b'last'])
    record("invalid.log",[b'\xf0\x80\x80broken'],False)
    manifest=dict(seed=seed,files=files,absent='missing.log',selection=28)
    (folder/"fixtures.json").write_text(json.dumps(manifest,indent=2)+"\n",encoding="utf-8")
    return manifest


if __name__=="__main__":
    cli=argparse.ArgumentParser()
    cli.add_argument("folder",type=Path)
    cli.add_argument("--rows",type=int,default=1_000_000)
    cli.add_argument("--seed",type=int,default=110)
    args=cli.parse_args()
    for name,value in build(args.folder,args.rows,args.seed)['files'].items():
        print(name,value['rows'],value['sha256'])
