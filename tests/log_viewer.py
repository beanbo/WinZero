"""Interactive test. Operates only on the owned test process. Long mode is opt-in."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time
import uuid

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'bench'))
import logdata
import logrun

u=c.WinDLL('user32',use_last_error=True)
u.FindWindowW.argtypes=[w.LPCWSTR,w.LPCWSTR]
u.FindWindowW.restype=w.HWND
u.GetWindowThreadProcessId.argtypes=[w.HWND,c.POINTER(w.DWORD)]
u.GetDlgItem.argtypes=[w.HWND,c.c_int]
u.GetDlgItem.restype=w.HWND
u.SendMessageTimeoutW.argtypes=[w.HWND,w.UINT,w.WPARAM,w.LPARAM,w.UINT,w.UINT,c.POINTER(c.c_ssize_t)]
u.IsWindowVisible.argtypes=[w.HWND]
u.PostMessageW.argtypes=[w.HWND,w.UINT,w.WPARAM,w.LPARAM]
window_class=r"WinZero.LogViewer.Local\WinZero_LogViewer_v1"


def call(h,msg,wp=0,lp=0):
    data=c.c_ssize_t()
    if not u.SendMessageTimeoutW(h,msg,wp,lp,2,3500,c.byref(data)):
        raise c.WinError(c.get_last_error())
    return data.value


def wait(fn,timeout=12):
    until=time.monotonic()+timeout
    while time.monotonic()<until:
        value=fn()
        if value:
            return value
        time.sleep(.025)
    raise TimeoutError("condition on line "+str(fn.__code__.co_firstlineno))


class Client:
    def __init__(self,exe,base,stats,delay):
        self.exe=exe.absolute()
        self.base=base.absolute()
        self.stats=stats.absolute()
        assert not u.FindWindowW(window_class,None), "another viewer is active"
        self.proc=sp.Popen([self.exe,'--delay-index',str(delay),'--stats',self.stats,self.base/'million.log'],
                           creationflags=sp.CREATE_NO_WINDOW)

    def attach(self):
        def owned():
            h=u.FindWindowW(window_class,None)
            pid=w.DWORD()
            if h and u.GetWindowThreadProcessId(h,c.byref(pid)) and pid.value==self.proc.pid:
                return h
            if self.proc.poll() is not None:
                raise RuntimeError("viewer exited "+str(self.proc.returncode))
        self.h=wait(owned)
        self.list=wait(lambda:u.GetDlgItem(self.h,402))
        self.edit=wait(lambda:u.GetDlgItem(self.h,401))
        wait(lambda:self.row(0).startswith("Row 1, "))

    def row(self,index):
        if not u.IsWindowVisible(self.list) or index<0 or index>=call(self.list,0x18b):
            return ''
        size=call(self.list,0x18a,index)
        if not 0<size<8192:
            return ''
        text=c.create_unicode_buffer(8192)
        return text.value if call(self.list,0x189,index,c.addressof(text))>0 else ''

    def key(self,key):
        call(self.h,0x100,key,1)

    def query(self,text):
        buf=c.create_unicode_buffer(text)
        assert call(self.edit,0xc,0,c.addressof(buf))
        self.key(0x72)

    def open(self,path,token=None):
        return sp.Popen([self.exe,'--open',token or uuid.uuid4().hex,self.base/path],
                        creationflags=sp.CREATE_NO_WINDOW)

    def close(self):
        if getattr(self,"h",None) and self.proc.poll() is None:
            u.PostMessageW(self.h,0x8000+103,0,0)
        try:
            self.proc.wait(timeout=10)
        except sp.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
            raise

    def summary(self):
        assert self.proc.returncode==0
        data=json.loads(self.stats.read_bytes())
        assert data["cache_bytes"]<=64*1024*1024
        print("final",data,flush=True)
        return data


def exercise(exe,folder,fixtures):
    info=fixtures['files']['million.log']
    info['bytes']=(folder/'million.log').stat().st_size
    path=folder/'million.log'
    result=logrun.run(exe,path,info,500)
    assert result['line_ms']<=result['scroll_ms']<result['index_ms']<=result['search_ms']
    assert result['index_ms']-result['scroll_ms']>=480
    print("verified shell, row hashes, scroll before index, search",result['rows'],flush=True)
    stats=folder.parent/'session.json'
    app=Client(exe,folder,stats,300)
    children=[]
    try:
        app.attach()
        call(app.h,0x20a,(-120 & 0xffff)<<16)
        wait(lambda:app.row(0).startswith('Row 3, '))
        wait(lambda:f"of {info['rows']}," in app.row(0))
        app.key(0x23)
        wait(lambda:app.row(call(app.list,0x18b)-1).startswith(f"Row {info['rows']}, "))
        app.key(0x24)
        wait(lambda:app.row(0).startswith('Row 1, '))
        for _ in range(16):
            app.key(0x28)
        wait(lambda:app.row(call(app.list,0x188)).startswith('Row 17, '))
        app.key(0x73)
        wait(lambda:app.row(call(app.list,0x188)).startswith('Row 17, ') and
             int(app.row(0).split(',')[0].split()[1])>17)
        app.query("needle")
        wait(lambda:f"of {len(info['matches'])}," in app.row(0))
        assert app.row(call(app.list,0x188)).startswith("Row 17, ")
        app.query("not-in-this-file")
        wait(lambda:not u.IsWindowVisible(app.list))
        app.query("")
        wait(lambda:f"of {info['rows']}," in app.row(0))
        print("verified navigation, filter, stable selection and sorting",flush=True)
        names=[]
        for i in range(20):
            name="запись %02d 漢字.log"%i
            (folder/name).write_text("unique document %d\n"%i,encoding='utf-8')
            names.append(name)
        token=uuid.uuid4().hex
        for i,name in enumerate(names):
            children.append(app.open(name,token if not i else None))
        codes=[ch.wait(timeout=20) for ch in children]
        assert codes==[0]*20,codes
        assert app.open(names[0],token).wait(timeout=8)==0
        assert app.open(names[1],token).wait(timeout=8)==4
        assert app.open("invalid.log").wait(timeout=8)==13
        assert app.open("missing.log").wait(timeout=8)==13
        for name in ['million.log','small.log','million.log']:
            assert app.open(name).wait(timeout=10)==0
        wait(lambda:f"of {info['rows']}," in app.row(0))
        print("verified 20 requests, duplicate ID, conflict, failed opens and A-B-A",flush=True)
    finally:
        for ch in children:
            if ch.poll() is None:
                ch.kill()
                ch.wait()
        app.close()
    summary=app.summary()
    assert summary["opened"]==25 and summary["shown"]==23 and summary['partial']>0


def early_filter(exe, folder, count):
    # Submit the first query while the viewer still has only a prefix index.
    app=Client(exe,folder,folder.parent/'early-filter.json',1800)
    try:
        app.attach()
        assert 'of 256,' in app.row(0), "initial page must still be a prefix"
        app.query("needle")
        wait(lambda:app.row(0).startswith("Row 17, "))
        app.key(0x73)
        app.query("")
        wait(lambda:f"of {count}," in app.row(0),7)
        app.key(0x24)
        wait(lambda:app.row(0).startswith(f"Row {count}, "))
        app.query("needle")
        wait(lambda:app.row(0).startswith(f"Row {count//7919*7919}, "))
        print("PASS early search, reverse, clear to full index, search again",flush=True)
    finally:
        app.close()


if __name__=="__main__":
    cli=argparse.ArgumentParser()
    cli.add_argument('exe',type=Path)
    cli.add_argument('--rows',type=int,default=20000)
    args=cli.parse_args()
    with tempfile.TemporaryDirectory(prefix='winzero-viewer-') as tmp:
        folder=Path(tmp)/'fixtures'
        fixtures=logdata.build(folder,args.rows)
        exercise(args.exe.absolute(),folder,fixtures)
        if args.rows>=7919: early_filter(args.exe.absolute(),folder,args.rows)
