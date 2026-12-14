"""Opt-in long test in an interactive session. No system input or files outside the fixture."""
from log_viewer import Client, call, wait, logdata
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
from pathlib import Path
import tempfile
import json
import time
import csv


class Memory(c.Structure):
    _fields_=[('size',w.DWORD),('faults',w.DWORD),('peak',c.c_size_t),('working',c.c_size_t),
              ('other',c.c_size_t*6)]


def counters(app):
    k=c.windll.kernel32
    u=c.windll.user32
    h=w.HANDLE(int(app.proc._handle))
    handles=w.DWORD()
    mem=Memory()
    mem.size=c.sizeof(mem)
    if not k.GetProcessHandleCount(h,c.byref(handles)) or not k.K32GetProcessMemoryInfo(h,c.byref(mem),mem.size):
        raise c.WinError()
    return handles.value,u.GetGuiResources(h,0),u.GetGuiResources(h,1),round(mem.working/1048576,2)


def main(exe,out,seconds):
    out.mkdir(exist_ok=False,parents=True)
    with tempfile.TemporaryDirectory(prefix="WinZero-soak-") as work:
        folder=Path(work)/'fixture'
        info=logdata.build(folder,100000)
        app=Client(exe,folder,out/'summary.json',40)
        start=time.monotonic()
        cycles=0
        samples=[]
        try:
            app.attach()
            print("pid",app.proc.pid,"sha256",hashlib.sha256(exe.read_bytes()).hexdigest(),flush=True)
            with (out/'live.csv').open('x',newline='') as raw:
                writer=csv.writer(raw)
                writer.writerow(('seconds','pid','cycles','handles','gdi','user','working_set_mib'))
                def record():
                    stamp=round(time.monotonic()-start,3)
                    point=(stamp,app.proc.pid,cycles,*counters(app))
                    samples.append(point)
                    writer.writerow(point)
                    raw.flush()
                record()
                while time.monotonic()-start<seconds:
                    assert app.proc.poll() is None
                    begin=time.monotonic()
                    name='small.log' if cycles%2==0 else 'million.log'
                    assert app.open(name).wait(timeout=12)==0
                    wait(lambda:app.row(0).startswith("Row 1, "))
                    call(app.h,0x20a,(-120&0xffff)<<16)
                    wait(lambda:app.row(0).startswith("Row 3, "))
                    # An in-flight query must not replace the results of its successor.
                    app.query("not-present")
                    app.query("needle")
                    n=len(info['files'][name]['matches'])
                    wait(lambda:app.row(0).startswith(f"Row 17, 1 of {n},"))
                    app.key(0x24)
                    wait(lambda:app.row(call(app.list,0x188)).startswith("Row 17,"))
                    app.key(0x73)
                    wait(lambda:app.row(0).startswith(f"Row {info['files'][name]['matches'][-1]},"))
                    app.query("")
                    count=info['files'][name]['rows']
                    wait(lambda:f'of {count},' in app.row(0))
                    app.key(0x23)
                    app.key(0x24)
                    wait(lambda:app.row(0).startswith(f"Row {count},"))
                    cycles+=1
                    time.sleep(max(.1,3-(time.monotonic()-begin)))
                    if cycles%5==0:
                        record()
                record()
        finally:
            app.close()
        result=app.summary()
        assert result["opened"]==result["shown"]==cycles and result['generation']==cycles+1
        assert result['actions']>=cycles*3 and result['partial']>0
        assert len({r[1] for r in samples})==1 and samples[-1][0]>=seconds
        if seconds>=3600:
            assert cycles>=500
            assert max(b[0]-a[0] for a,b in zip(samples,samples[1:]))<45
            early=samples[2:12]
            late=samples[-10:]
            for col in (3,4,5):
                assert max(s[col] for s in late)<=max(s[col] for s in early)+8
        print("PASS elapsed",samples[-1][0],"cycles",cycles,"first",samples[0],"last",samples[-1],flush=True)


if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument('exe',type=Path)
    p.add_argument('out',type=Path)
    p.add_argument('--seconds',type=int,default=3600)
    args=p.parse_args()
    if args.seconds<3: p.error("duration must be at least three seconds")
    main(args.exe.absolute(),args.out,args.seconds)
