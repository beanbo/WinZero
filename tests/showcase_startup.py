"""Stop Showcase during startup and verify real tray delivery before hiding."""
from pathlib import Path
import ctypes as c
from ctypes import wintypes as w
import os
import subprocess as sp
import sys
import tempfile
import time

app=Path(sys.argv[1]).absolute()
u=c.WinDLL("user32",use_last_error=True)
u.FindWindowW.restype=w.HWND
u.FindWindowW.argtypes=[w.LPCWSTR,w.LPCWSTR]
u.GetWindowThreadProcessId.argtypes=[w.HWND,c.POINTER(w.DWORD)]
u.GetDlgItem.argtypes=[w.HWND,c.c_int]
u.GetDlgItem.restype=w.HWND
u.IsWindowVisible.argtypes=[w.HWND]
u.PostMessageW.argtypes=[w.HWND,w.UINT,w.WPARAM,w.LPARAM]
shell=c.WinDLL("shell32")
klass=r"WinZero.Showcase.Local\WinZero_Showcase_SingleInstance"


class Notify(c.Structure):
    _fields_=[("size",w.DWORD),("hwnd",w.HWND),("uid",w.UINT),("guid",c.c_byte*16)]


def visible_icon(hwnd):
    item=Notify(c.sizeof(Notify),hwnd,1)
    rect=w.RECT()
    code=shell.Shell_NotifyIconGetRect(c.byref(item),c.byref(rect))
    return code>=0 and rect.right>rect.left and rect.bottom>rect.top


def check(ok,details):
    if not ok:
        raise RuntimeError(details)


def wait(get,timeout=8):
    deadline=time.monotonic()+timeout
    while time.monotonic()<deadline:
        result=get()
        if result:
            return result
        time.sleep(.005)
    raise RuntimeError(f"timeout at {get.__code__.co_firstlineno}")


def owned(child):
    if child.poll() is not None:
        raise RuntimeError(f"child exited with {child.returncode}")
    hwnd=u.FindWindowW(klass,None)
    pid=w.DWORD()
    if hwnd:
        u.GetWindowThreadProcessId(hwnd,c.byref(pid))
    if pid.value==child.pid:
        return hwnd


def send(child,hwnd,msg,wp=0):
    check(owned(child)==hwnd and u.PostMessageW(hwnd,msg,wp,0),"message rejected")


def start(profile,mode):
    child=sp.Popen([app,"--show"],cwd=profile,env=dict(os.environ,LOCALAPPDATA=profile),
                   creationflags=sp.CREATE_NO_WINDOW)
    try:
        hwnd=wait(lambda:owned(child))
        if mode!="immediate":
            wait(lambda:u.GetDlgItem(hwnd,3001))
        if mode=="hide":
            send(child,hwnd,0x10)
            wait(lambda:owned(child) and not u.IsWindowVisible(hwnd) and visible_icon(hwnd))
            send(child,hwnd,0x111,2001)
            wait(lambda:u.IsWindowVisible(hwnd))
        started=time.monotonic()
        send(child,hwnd,0x8000+103)
        check(child.wait(timeout=10)==0,"shutdown")
        wait(lambda:not visible_icon(hwnd),3)
        return (time.monotonic()-started)*1000
    finally:
        if child.poll() is None:
            child.kill()
            child.wait(timeout=8)


check(not u.FindWindowW(klass,None),"another Showcase is open")
count=int(sys.argv[2]) if len(sys.argv)>2 else 4
check(1<=count<=100,"invalid iteration count")
with tempfile.TemporaryDirectory() as profile:
    for mode in ("immediate","edit","hide"):
        times=[start(profile,mode) for _ in range(count)]
        print(mode,len(times),"max close ms",round(max(times),2),flush=True)
