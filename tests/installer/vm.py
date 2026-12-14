"""Opt-in disposable Windows profile only. Run after a VM checkpoint."""
from pathlib import Path
import ctypes
import hashlib
import os
import subprocess as sp
import sys
import time
import winreg
import contextlib

if len(sys.argv)!=3 or sys.argv[1]!="--isolated-profile" or ctypes.windll.shell32.IsUserAnAdmin():
    raise SystemExit("use --isolated-profile <fixture directory> in a non-elevated VM account")
src = Path(sys.argv[2]).absolute()
product = "WinZeroVmProbe"
profile = Path(os.environ["LOCALAPPDATA"])/product
root = profile.parent/"Programs"/product
link = Path(os.environ["APPDATA"])/"Microsoft/Windows/Start Menu/Programs"/(product+".lnk")
key = "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"+product
run = r"Software\WinZeroVmProbeRun"
desktop_dir=ctypes.create_unicode_buffer(32768)
if ctypes.windll.shell32.SHGetFolderPathW(None,0x10,None,0,desktop_dir)!=0:
    raise RuntimeError("no per-user desktop")
desktop=Path(desktop_dir.value)/(product+".lnk")
settings = profile/"settings.ini"
marker = profile/"migrate"
expected_profile = "# WinZero Settings\nnote =   Тест 漢字  \n[view]\npoint = 1.234567890123\n".encode()

def exists(subkey):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,subkey):
            return True
    except FileNotFoundError:
        return False

@contextlib.contextmanager
def cut(point):
    print("cut",point)
    os.environ["WZ_TEST_INTERRUPT"]=point
    try:
        yield
    finally:
        del os.environ["WZ_TEST_INTERRUPT"]

def failed_relaunch():
    os.environ["WZ_TEST_REFUSE_RELAUNCH"]="1"
    try:
        invoke("New","/relaunch",rc=6)
    finally:
        del os.environ["WZ_TEST_REFUSE_RELAUNCH"]
    check(not started.exists(),"unrequested second process after relaunch failed")
    check(settings.read_bytes()==expected_profile,"failed relaunch changed settings")


def run_value():
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER,run) as k:
        return winreg.QueryValueEx(k,product)[0]

def update_value(command):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER,run,0,winreg.KEY_SET_VALUE) as k:
        winreg.SetValueEx(k,product,0,winreg.REG_SZ,command)

def startup(exe):
    return f'"{exe}" --minimized'



def check(ok, text):
    if not ok:
        raise AssertionError(text)


def read():
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,key) as k:
            return {field:winreg.QueryValueEx(k,field)[0] for field in
                    ("DisplayVersion","InstallLocation","DisplayIcon","UninstallString","WinZeroOwner")}
    except FileNotFoundError:
        return {}


def invoke(name,*flags,rc=0):
    file = src/(name+"Setup.exe") if isinstance(name,str) else name
    got = sp.call([file,"/S",*flags],timeout=30,creationflags=sp.CREATE_NO_WINDOW)
    print(file.name,flags,got,flush=True)
    check(got==rc, f"expected {rc}, got {got}")
    check(document.read_bytes()==original,"changed document")


def verify(version,binary,dll=False):
    data = read()
    check(data["DisplayVersion"]==version and data["WinZeroOwner"]==product and
          Path(data["InstallLocation"])==root, "wrong registry")
    exe = Path(data["DisplayIcon"])
    check(exe.name==binary and exe.parent.parent==root and link.is_file(),"wrong app or link")
    for name in [binary,"content.txt"]+(["PreviousModule.dll"] if dll else []):
        check((exe.parent/name).read_bytes()==(src/name).read_bytes(), "bad file "+name)
    check((exe.parent/"PreviousModule.dll").exists()==dll,"obsolete DLL")
    check((exe.parent/"Uninstall.exe").exists(),"no uninstall")
    check(not (root/".wz-pending").exists(),"incomplete commit")
    print(version,binary,hashlib.sha256(exe.read_bytes()).hexdigest())
    return exe


def wait_launch(version):
    for _ in range(100):
        if started.exists() and started.read_text()==version:
            time.sleep(.25)
            return
        time.sleep(.05)
    raise RuntimeError("no launch")


check(not exists(key) and not exists(run) and not any(p.exists() for p in (profile,root,link,desktop)),
      "fixture already in use")
profile.mkdir()
original = "Данные пользователя №42\r\n".encode()
document = profile/"document.txt"
document.write_bytes(original)
started = profile/"started"
settings.write_bytes(expected_profile)
with winreg.CreateKey(winreg.HKEY_CURRENT_USER,run) as k:
    winreg.SetValueEx(k,product,0,winreg.REG_SZ,"foreign")
# An earlier, unowned installation with a matching product ID must be left alone.
with winreg.CreateKey(winreg.HKEY_CURRENT_USER,key) as k:
    winreg.SetValueEx(k,"DisplayVersion",0,winreg.REG_SZ,"0.1.0")
    invoke("New",rc=4)
    check(winreg.QueryValueEx(k,"DisplayVersion")[0]=="0.1.0" and not root.exists(),"overwrote legacy registration")
winreg.DeleteKey(winreg.HKEY_CURRENT_USER,key)
for point in ("registry-open","registry-owner","registry-values","registry-commit"):
    with cut(point):
        invoke("New",rc=74)
    if point!="registry-commit":
        check(not exists(key),"incomplete registry key leaked")
    invoke("New")
    verify("1.0.0-rc.1","RenamedApp.exe")
    invoke("New","/uninstall")
    check(not exists(key) and not root.exists() and not link.exists(),"first-install recovery")
    check(run_value()=="foreign" and settings.read_bytes()==expected_profile,"first-install damaged data")
failed_relaunch()
check(not exists(key) and not link.exists() and not (root/".wz-current").exists(),"published a failed first launch")
check(run_value()=="foreign","changed unrelated startup value")
desktop.write_bytes(original)
invoke("Old","/desktop",rc=4)
check(desktop.read_bytes()==original and not exists(key),"replaced an unowned desktop link")
desktop.unlink()
invoke("Old","/desktop")
check(desktop.is_file(),"missing opted-in desktop shortcut")
check(not started.exists(),"unexpected /S launch")
old = verify("0.9.0","First Client.exe",True)
foreign = root/"outside.txt"
foreign.write_bytes(original)
update_value(startup(old))
os.startfile(desktop)
wait_launch("0.9.0")
started.unlink()
os.environ["WZ_TEST_DESTINATION_FAIL"]="1"
try:
    invoke("New",rc=6)
finally:
    del os.environ["WZ_TEST_DESTINATION_FAIL"]
verify("0.9.0","First Client.exe",True)
check(not (root/".wz-B").exists() and settings.read_bytes()==expected_profile,"late verification failure")
print("PASS failed final-path probe, original slot and desktop shortcut preserved")
os.startfile(link)
wait_launch("0.9.0")
started.unlink()
refuse = profile/"refuse"
refuse.touch()
client = sp.Popen([old],creationflags=sp.CREATE_NO_WINDOW)
try:
    wait_launch("0.9.0")
    first = sp.Popen([src/"NewSetup.exe","/S"],creationflags=sp.CREATE_NO_WINDOW)
    try:
        for _ in range(150):
            if (profile/"refused").is_file() or first.poll() is not None:
                break
            time.sleep(.025)
        check((profile/"refused").is_file() and first.poll() is None,"no refusal checkpoint")
        invoke("New",rc=3)
        check(first.wait(timeout=12)==2,"update ignored veto")
        check((profile/"refused").read_text()=="0.9.0","wrong app was asked to close")
        (profile/"refused").unlink()
        print("PASS concurrent installer busy, first installer cancelled")
    finally:
        if first.poll() is None:
            first.wait(timeout=12)
    check(client.poll() is None,"force closed")
    verify("0.9.0","First Client.exe",True)
finally:
    refuse.unlink()
    if client.poll() is None:
        hwnd = ctypes.windll.user32.FindWindowW("WinZero.VmProbe",None)
        pid = ctypes.c_uint32()
        ctypes.windll.user32.GetWindowThreadProcessId(hwnd,ctypes.byref(pid))
        if pid.value==client.pid:
            ctypes.windll.user32.PostMessageW(hwnd,16,0,0)
        client.wait(timeout=10)
started.unlink()
invoke("Bad",rc=6)
verify("0.9.0","First Client.exe",True)
# Unknown versions are rejected by the staged client without saving defaults.
incompatible=b"# WinZero Settings v99\nnote=preserve\n"
settings.write_bytes(incompatible)
invoke("New",rc=6)
check(settings.read_bytes()==incompatible and run_value()==startup(old),"failed migration modified profile")
verify("0.9.0","First Client.exe",True)
settings.write_bytes(expected_profile)
# Only the dedicated test build has cut points. Process termination bypasses normal cleanup.
for point in ("manifest","payload","staged","verified","promoted","journal","registry-open","registry-owner",
              "registry-values","registry-commit","registration","autostart","switched"):
    with cut(point):
        invoke("New",rc=74)
    check(settings.read_bytes()==expected_profile,"verification wrote settings")
    if point in ("registry-open","registry-owner","registry-values"):
        check(read()["DisplayVersion"]=="0.9.0","incomplete registration visible")
    check((root/".wz-current").read_text()==("B" if point=="switched" else "A"),"wrong committed slot")
    check(foreign.read_bytes()==original and old.read_bytes()==(src/"First Client.exe").read_bytes(),
          "previous copy unavailable")
    if point!="switched":
        invoke("New")
        verify("1.0.0-rc.1","RenamedApp.exe")
    invoke("New","/rollback")
    verify("0.9.0","First Client.exe",True)
    check(run_value()==startup(old) and settings.read_bytes()==expected_profile,"incorrect rollback")
failed_relaunch()
verify("0.9.0","First Client.exe",True)
check(run_value()==startup(old),"failed relaunch left new startup target")
print("PASS relaunch failure on clean install and upgrade")
marker.touch()
invoke("New","/relaunch")
wait_launch("1.0.0-rc.1")
new = verify("1.0.0-rc.1","RenamedApp.exe")
marker.unlink()
migrated=settings.read_bytes()
check(migrated.startswith(b"# WinZero Settings v2") and "note=  Тест 漢字  ".encode() in migrated,
      "new program did not save the correct v2 profile")
check(run_value()==startup(new),"startup target did not change")
# A second bad update must not consume the known-good rollback slot.
invoke("Bad",rc=6)
verify("1.0.0-rc.1","RenamedApp.exe")
check(old.is_file() and settings.read_bytes()==migrated,"lost rollback slot after verification failure")
invoke("New","/rollback")
verify("0.9.0","First Client.exe",True)
check(run_value()==startup(old),"wrong startup path after rollback")
started.unlink()
os.startfile(link)
wait_launch("0.9.0")
check(settings.read_bytes()==migrated,"rolled back application rewrote profile")
invoke("New")
verify("1.0.0-rc.1","RenamedApp.exe")
started.unlink(missing_ok=True)
os.startfile(desktop)
wait_launch("1.0.0-rc.1")
started.unlink()
for held in (new.parent/"content.txt",new.parent/".wz-files",root/".wz-current",link,desktop):
    print("lock",held.name)
    with held.open("rb"):
        invoke("New","/uninstall",rc=8)
    check(run_value()==startup(new),"changed startup during refused removal")
    verify("1.0.0-rc.1","RenamedApp.exe")
    check(settings.read_bytes()==migrated,"profile change during refused removal")
# Only the caller owns the completion handles. Test late failures after
# the first process has exited, in addition to preflight lock refusal.
uninstaller=new.parent/"Uninstall.exe"
invoke(uninstaller,"/uninstall","/receipt=unsafe",rc=1)
verify("1.0.0-rc.1","RenamedApp.exe")
expected_hash=hashlib.sha256(uninstaller.read_bytes()).hexdigest()
def remove_and_wait(digest, outcome):
    script=src/"remove-installed.ps1"
    result=sp.run(["powershell.exe","-NoLogo","-NoProfile","-NonInteractive","-WindowStyle","Hidden",
                   "-File",script,"-AppId",product,"-SetupSha256",digest],
                  capture_output=True,timeout=110,creationflags=sp.CREATE_NO_WINDOW)
    response=result.stdout+result.stderr
    if outcome.encode() not in response:
        print(response[-800:])
        raise RuntimeError("missing final result")
    check((result.returncode==0)==(outcome=="confirmed final cleanup"),"incorrect final status")
    print("receipt",outcome,result.returncode)
remove_and_wait("0"*64,"checksum mismatch")
verify("1.0.0-rc.1","RenamedApp.exe")
with uninstaller.open("rb"):
    remove_and_wait(expected_hash,"Final cleanup failed")
check(exists(key) and uninstaller.is_file() and settings.read_bytes()==migrated,"cannot retry late failure")
remove_and_wait(expected_hash,"confirmed final cleanup")
check(not exists(key) and not link.exists() and not desktop.exists() and foreign.read_bytes()==original,"uninstall ownership")
try:
    run_value()
    raise AssertionError("owned startup value remains")
except FileNotFoundError:
    pass
update_value("foreign")
invoke("New")
new = verify("1.0.0-rc.1","RenamedApp.exe")
invoke("New","/uninstall")
check(not read() and not link.exists() and not desktop.exists() and list(root.iterdir())==[foreign],"remaining installed files")
check(foreign.read_bytes()==original,"foreign file changed")
check(run_value()=="foreign" and settings.read_bytes()==migrated,"cleanup damaged foreign data")
winreg.DeleteKey(winreg.HKEY_CURRENT_USER,run)
settings.unlink()
foreign.unlink()
root.rmdir()
document.unlink()
started.unlink(missing_ok=True)
profile.rmdir()
print("PASS 4 first-install cuts, 13 upgrade cuts, legacy refusal, migration, rollback, locks, reinstall")
