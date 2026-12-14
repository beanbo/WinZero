"""Desktop smoke test. Control only windows owned by our two children in a private profile."""
import ctypes
import ctypes.wintypes as wt
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

u = ctypes.WinDLL("user32",use_last_error=True)
u.FindWindowW.restype = wt.HWND
u.FindWindowW.argtypes = [wt.LPCWSTR,wt.LPCWSTR]
u.SendMessageTimeoutW.argtypes = [wt.HWND,wt.UINT,wt.WPARAM,wt.LPARAM,wt.UINT,wt.UINT,ctypes.POINTER(ctypes.c_ssize_t)]
u.GetDpiForWindow.argtypes = [wt.HWND]
u.IsWindowVisible.argtypes = [wt.HWND]
u.GetWindowThreadProcessId.argtypes = [wt.HWND,ctypes.POINTER(wt.DWORD)]
u.GetDlgItem.argtypes = [wt.HWND,ctypes.c_int]
u.GetDlgItem.restype = wt.HWND
folder = os.getenv("WZ_TEST_SCREENSHOTS")


def wait(fn):
    for _ in range(120):
        value = fn()
        if value:
            return value
        time.sleep(.05)
    raise RuntimeError("UI timeout")


def call(hwnd,msg,w=0,l=0):
    result = ctypes.c_ssize_t()
    if not u.SendMessageTimeoutW(hwnd,msg,w,l,2,5000,ctypes.byref(result)):
        raise ctypes.WinError(ctypes.get_last_error())
    return result.value


def own_window(app,name):
    hwnd = u.FindWindowW(name,None)
    pid = wt.DWORD()
    if hwnd:
        u.GetWindowThreadProcessId(hwnd,ctypes.byref(pid))
    if pid.value==app.pid:
        return hwnd
    if app.poll() is not None:
        raise RuntimeError(f"window creation failed {app.returncode}")


def capture(hwnd,name):
    if folder:
        from PIL import ImageGrab
        time.sleep(.35)
        image = ImageGrab.grab(window=hwnd)
        image.save(Path(folder,name+".png"))


def click(hwnd,x,y):
    dpi = u.GetDpiForWindow(hwnd)
    point = round(x*dpi/96)+(round(y*dpi/96)<<16)
    call(hwnd,0x201,1,point)
    call(hwnd,0x202,0,point)


def run(appname,klass,first):
    app = subprocess.Popen([appname,"--show"],cwd=profile,env=dict(os.environ,LOCALAPPDATA=profile),
                           creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        hwnd = wait(lambda:own_window(app,klass))
        wait(lambda:u.IsWindowVisible(hwnd))
        if klass.startswith("WinZero.Showcase"):
            field = wait(lambda:u.GetDlgItem(hwnd,3001))
            value = "Русский ввод 零 😀"
            if first:
                source = ctypes.create_unicode_buffer(value)
                if not call(field,0xC,0,ctypes.addressof(source)):
                    raise RuntimeError("text not accepted")
            buf = ctypes.create_unicode_buffer(256)
            call(field,0xd,256,ctypes.addressof(buf))
            if buf.value != value:
                raise RuntimeError("note round trip failed")
            if first:
                capture(hwnd,"showcase")
                click(hwnd,65,123)
                capture(hwnd,"lan")
                click(hwnd,76,170)
                capture(hwnd,"updates")
        else:
            capture(hwnd,"minimal")
            click(hwnd,73,222)
            capture(hwnd,"action")
        call(hwnd,0x8000+103)
        if app.wait(timeout=10)!=0:
            raise RuntimeError("shutdown failed")
    finally:
        if app.poll() is None:
            app.kill()
            app.wait()


with tempfile.TemporaryDirectory() as profile:
    run(Path(sys.argv[1]).absolute(),r"WinZero.Starter.Local\WinZero_Starter_SingleInstance",True)
    for first in (True,False):
        run(Path(sys.argv[2]).absolute(),r"WinZero.Showcase.Local\WinZero_Showcase_SingleInstance",first)
