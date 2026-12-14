"""Test the signed-off 0.1.0 -> current bridge on disposable Windows only."""
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import hashlib
import json
import os
import subprocess as sp
import sys
import time
import winreg

if len(sys.argv)!=3 or sys.argv[1]!="--isolated-profile" or c.windll.shell32.IsUserAnAdmin():
    raise SystemExit("use --isolated-profile <fixture directory> in an unprivileged VM")

folder=Path(sys.argv[2]).absolute()
old=folder/"previous-setup.exe"
new=folder/"updated-setup.exe"
script=folder/"migrate-v01.ps1"
name="WinZeroShowcase"
local=Path(os.environ["LOCALAPPDATA"])
root=local/"Programs"/name
profile=local/name
settings=profile/"settings.ini"
backup=profile/"WinZero-Migration-0.1.0"
foreign=root/"foreign-document.txt"
link=Path(os.environ["APPDATA"])/"Microsoft/Windows/Start Menu/Programs"/(name+".lnk")
key="Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"+name
app=root/(name+".exe")
setup=root/(name+"-Setup.exe")
def registration():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,key) as record:
            return dict((k,(v,t)) for k,v,t in (winreg.EnumValue(record,i) for i in range(winreg.QueryInfoKey(record)[1])))
    except FileNotFoundError:
        return None

def check(ok,details):
    if not ok: raise RuntimeError(details)

def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def run(*args,ok=True):
    result=sp.run(args,creationflags=sp.CREATE_NO_WINDOW,capture_output=True,timeout=140)
    if (result.returncode==0)!=ok:
        print(result.stdout[-700:],result.stderr[-700:])
        raise RuntimeError("unexpected child status "+str(result.returncode))
    return result.stdout+result.stderr

def migrate(*params,digest=None,ok=True):
    return run("powershell.exe","-NoLogo","-NoProfile","-NonInteractive","-WindowStyle","Hidden",
               "-File",script,"-AppId",name,"-PreviousExeSha256",digest or sha(folder/"previous.exe"),
               "-PreviousSetupSha256",sha(old),"-Setup",new,"-SetupSha256",sha(new),*params,ok=ok)

u=c.WinDLL("user32",use_last_error=True)
u.FindWindowW.restype=w.HWND
u.FindWindowW.argtypes=[w.LPCWSTR,w.LPCWSTR]
u.GetWindowThreadProcessId.argtypes=[w.HWND,c.POINTER(w.DWORD)]
u.GetDlgItem.argtypes=[w.HWND,c.c_int]
u.GetDlgItem.restype=w.HWND
u.SendMessageTimeoutW.argtypes=[w.HWND,w.UINT,w.WPARAM,w.LPARAM,w.UINT,w.UINT,c.POINTER(c.c_ssize_t)]
def message(h,m,wp=0,lp=0):
    out=c.c_ssize_t()
    check(u.SendMessageTimeoutW(h,m,wp,lp,2,5000,c.byref(out)),f"message {m}")
    return out.value

def edit_current(path):
    child=sp.Popen([path,"--show"],cwd=path.parent,creationflags=sp.CREATE_NO_WINDOW)
    try:
        for i in range(120):
            h=u.FindWindowW(r"WinZero.Showcase.Local\WinZero_Showcase_SingleInstance",None)
            pid=w.DWORD()
            if h: u.GetWindowThreadProcessId(h,c.byref(pid))
            field=u.GetDlgItem(h,3001) if pid.value==child.pid else 0
            if field:break
            time.sleep(.1)
        check(field,"native note not found")
        time.sleep(.3)
        buf=c.create_unicode_buffer(256)
        message(field,13,256,c.addressof(buf))
        check(buf.value==note,"migrated note differs")
        value=c.create_unicode_buffer(edited)
        check(message(field,12,0,c.addressof(value)),"edit failed")
        message(h,0x8000+103)
        check(child.wait(timeout=10)==0,"normal close")
        return settings.read_bytes()
    finally:
        if child.poll() is None:child.kill();child.wait()

created=not profile.exists()
check(registration() is None and not any(p.exists() for p in (link,root,settings,backup)),"prior installation or profile")
profile.mkdir(exist_ok=True)
note="Старый профиль 漢字"
edited="  Новое значение 💬  "
initial=("# WinZero Settings\nnote = "+note+"\nminimize_to_tray = false\n").encode()
settings.write_bytes(initial)
run(old,"/S")
before=registration()
check(before and before["DisplayVersion"][0]=="0.1.0" and "WinZeroOwner" not in before,"expected legacy registry")
check(sha(app)==sha(folder/"previous.exe") and sha(setup)==sha(old),"legacy binaries")
foreign.write_bytes(b"unchanged")
link_hash=sha(link)
def verify_old():
    check(sha(app)==sha(folder/"previous.exe") and sha(setup)==sha(old),"old files")
    check(registration()==before and settings.read_bytes()==initial and sha(link)==link_hash,"legacy registration, shortcut or data")
    check(foreign.read_bytes()==b"unchanged","unrelated document")
check(b"Checksum mismatch" in migrate(digest="0"*64,ok=False),"missing digest refusal")
check(not backup.exists(),"side effects before validation")
verify_old()
print("PASS mismatching legacy hash refused, previous state intact",flush=True)
with winreg.OpenKey(winreg.HKEY_CURRENT_USER,key,0,winreg.KEY_SET_VALUE) as k:
    winreg.SetValueEx(k,"Foreign",0,winreg.REG_SZ,"fixture")
    try:
        check(b"Unrecognized registration" in migrate(ok=False),"foreign registration not refused")
    finally:winreg.DeleteValue(k,"Foreign")
verify_old()
print("PASS foreign registry refused",flush=True)
migrate()
current=registration()
exe=Path(current["DisplayIcon"][0])
check(current["WinZeroOwner"][0]==name and sha(exe)==sha(folder/"updated.exe"),"wrong installed version")
check(settings.read_bytes()==initial and not app.exists() and not setup.exists(),"migration changed profile or left old EXE")
print("PASS legacy to current",current["DisplayVersion"][0],sha(exe),flush=True)
saved=edit_current(exe)
check(saved.startswith(b"# WinZero Settings v2") and edited.encode() in saved,"v2 edit missing")
check(foreign.read_bytes()==b"unchanged","deleted foreign document")
migrate("-Restore")
verify_old()
copies=list(backup.glob("after-*.ini"))
check(len(copies)==1 and copies[0].read_bytes()==saved,"lost newer profile")
print("PASS restored all legacy values, files, shortcut, profile and retained v2",sha(copies[0]),flush=True)
# Delete only the verified test objects. No registry key belonging to another test is eligible.
verify_old()
check(not any(item.is_dir() for item in backup.iterdir()),"foreign directory")
check({item.name for item in backup.iterdir()}=={"application.exe","previous-setup.exe","migration.json","settings.ini","shortcut.lnk",copies[0].name},"foreign file")
for p in (app,setup,settings,link,foreign,*backup.iterdir()):p.unlink()
backup.rmdir()
root.rmdir()
if created:profile.rmdir()
check(registration()==before,"wrong registration owner")
winreg.DeleteKey(winreg.HKEY_CURRENT_USER,key)
check(registration() is None,"legacy key still present")
