"""Hold a real directory handle across promotion. No file or child is forced closed."""
from pathlib import Path
import ctypes as c
from ctypes import wintypes as w
import os
import subprocess as sp
import sys
import time
import winreg

if len(sys.argv)!=3 or sys.argv[1]!="--isolated-profile" or c.windll.shell32.IsUserAnAdmin():
    raise SystemExit("use --isolated-profile <fixture directory> on a disposable VM")

folder=Path(sys.argv[2]).absolute()
product="WinZeroVmProbe"
profile=Path(os.environ["LOCALAPPDATA"])/product
root=profile.parent/"Programs"/product
stage=root/".wz-S"
setup=folder/"NewSetup.exe"
exe=folder/"RenamedApp.exe"
key="Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"+product
kernel=c.WinDLL("kernel32",use_last_error=True)
kernel.CreateFileW.argtypes=[w.LPCWSTR,w.DWORD,w.DWORD,c.c_void_p,w.DWORD,w.DWORD,w.HANDLE]
kernel.CreateFileW.restype=w.HANDLE
kernel.CloseHandle.argtypes=[w.HANDLE]

def registered():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,key) as record:
            return winreg.QueryValueEx(record,"WinZeroOwner")[0]
    except FileNotFoundError:
        return None

def check(ok,reason):
    if not ok:
        raise RuntimeError(reason)


def scenario(duration):
    check(not root.exists() and not registered(),"fixture in use")
    child=sp.Popen([setup,"/S"],creationflags=sp.CREATE_NO_WINDOW)
    until=time.monotonic()+8
    while not (stage/"Uninstall.exe").exists() and child.poll() is None and time.monotonic()<until:
        time.sleep(.002)
    handle=kernel.CreateFileW(str(stage),0x80000000,3,None,3,0x02000000,None)
    check(handle!=w.HANDLE(-1).value,"failed to hold staging directory")
    try:
        check(child.poll() is None,"missed staging window")
        time.sleep(duration)
        held=child.poll()
        check(not registered() and not (root/".wz-current").exists(),"published while locked")
    finally:
        kernel.CloseHandle(handle)
    rc=child.wait(timeout=12)
    print(f"hold={duration}s exit_while_held={held} exit={rc}",flush=True)
    if rc!=0:
        check(not registered() and (stage/"RenamedApp.exe").read_bytes()==exe.read_bytes(),"ownership after refusal")
        sp.run([setup,"/S"],timeout=20,check=True,creationflags=sp.CREATE_NO_WINDOW)
    check(registered()==product and (root/".wz-A/RenamedApp.exe").read_bytes()==exe.read_bytes(),"recovery")
    sp.run([setup,"/S","/uninstall"],timeout=20,check=True,creationflags=sp.CREATE_NO_WINDOW)
    check(not registered() and not root.exists(),"residual fixture")
    return rc,held


check(not profile.exists(),"profile already present")
short=scenario(.55)
long=scenario(3.5)
check(short==(0,None),"short transient lock must recover without a second invocation")
check(long==(3,3),"persistent lock must produce a bounded refusal")
print("PASS transient staging lock, bounded refusal, retry and cleanup")
