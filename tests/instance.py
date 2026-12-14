from pathlib import Path
import subprocess as sp
import sys

app = Path(sys.argv[1]).absolute()
receiver = sp.Popen([app],stdout=sp.PIPE)
children = []
try:
    if receiver.stdout.readline().strip() != b"ready":
        raise RuntimeError("no receiving window")
    if sp.call([app,"--unsupported"],timeout=4)!=4:
        raise RuntimeError("unexpected command accepted")
    children = [sp.Popen([app,str(i),"C:\\Папка с пробелами\\漢字\\","","escaped \"quotes\""])
                for i in range(20)]
    results = [child.wait(timeout=10) for child in children]
    if any(results) or receiver.wait(timeout=10):
        raise RuntimeError(f"request delivery failed {results}")
finally:
    for child in [receiver,*children]:
        if child.poll() is None:
            child.kill()
            child.wait()

import ctypes as c
from ctypes import wintypes as w
u=c.WinDLL("user32",use_last_error=True)
u.FindWindowW.argtypes=[w.LPCWSTR,w.LPCWSTR]
u.FindWindowW.restype=w.HWND
u.GetWindowThreadProcessId.argtypes=[w.HWND,c.POINTER(w.DWORD)]
u.SendMessageTimeoutW.argtypes=[w.HWND,w.UINT,w.WPARAM,w.LPARAM,w.UINT,w.UINT,c.POINTER(c.c_ssize_t)]
receiver = sp.Popen([app,"--sync-close"],stdout=sp.PIPE)
try:
    if receiver.stdout.readline().strip()!=b"ready":
        raise RuntimeError("no receiving window")
    hwnd = u.FindWindowW(r"WinZero.IPCTest.Local\WinZero.TestRequests",None)
    owner = w.DWORD()
    u.GetWindowThreadProcessId(hwnd,c.byref(owner))
    result = c.c_ssize_t()
    if owner.value!=receiver.pid or not u.SendMessageTimeoutW(hwnd,16,0,0,2,2000,c.byref(result)):
        raise RuntimeError("close not delivered")
    if receiver.wait(timeout=3)!=0:
        raise RuntimeError("synchronous close failed")
finally:
    if receiver.poll() is None:
        receiver.kill()
        receiver.wait()
