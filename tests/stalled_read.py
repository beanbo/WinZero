"""Send input and fetch a separate file while a worker is inside a delayed read."""
import ctypes as c
from ctypes import wintypes as w
import http.client
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

u = c.WinDLL("user32",use_last_error=True)
u.SendMessageTimeoutW.argtypes = [w.HWND,w.UINT,w.WPARAM,w.LPARAM,w.UINT,w.UINT,c.POINTER(c.c_ssize_t)]
u.GetWindowThreadProcessId.argtypes = [w.HWND,c.POINTER(w.DWORD)]

with tempfile.TemporaryDirectory() as work:
    child = Path(work)
    (child/"sample.dat").write_bytes(b"012data5678")
    (child/"short.txt").write_bytes(b"local fixture")
    app = sp.Popen([sys.argv[1],work],stdout=sp.PIPE,creationflags=sp.CREATE_NO_WINDOW)
    try:
        hwnd,port = map(int,app.stdout.readline().split())
        owner = w.DWORD()
        u.GetWindowThreadProcessId(hwnd,c.byref(owner))
        if owner.value!=app.pid or not 1<=port<=65535:
            raise RuntimeError("invalid test process")
        result = c.c_ssize_t()
        start = time.perf_counter()
        if not u.SendMessageTimeoutW(hwnd,0x102,ord("Я"),0,2,1000,c.byref(result)):
            raise RuntimeError("input blocked")
        sent = time.perf_counter()
        conn = http.client.HTTPConnection("127.0.0.1",port,timeout=1)
        try:
            conn.request("GET","/document")
            response = conn.getresponse()
            body = response.read()
        finally:
            conn.close()
        done = time.perf_counter()
        if response.status!=200 or body!=b"local fixture" or done-start>2 or app.poll() is not None:
            raise RuntimeError("independent local request did not complete during the stall")
        print(f"input_ms={(sent-start)*1000:.3f} independent_http_ms={(done-sent)*1000:.3f}")
        if app.wait(timeout=8)!=0:
            raise RuntimeError("unexpected data, delay or shutdown")
        print(app.stdout.read().decode().strip())
    finally:
        if app.poll() is None:
            app.kill()
            app.wait()
