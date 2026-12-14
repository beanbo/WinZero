"""Opt-in Hyper-V test of the Narrator focus rectangle over real Minimal controls.
Run from the root of the isolated kit with WinZeroMinimal and UI tests in bin/.
This test never records or changes audio.
"""
import subprocess as sp,ctypes as c,ctypes.wintypes as wt,time
from pathlib import Path
import sys,winreg
if sys.argv[1:]!=['--isolated-profile']:
    raise SystemExit('Only for the isolated interactive VM')
with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,r'HARDWARE\DESCRIPTION\System\BIOS') as key:
    if winreg.QueryValueEx(key,'SystemProductName')[0]!='Virtual Machine':raise SystemExit('Not a guest')
assert not c.windll.shell32.IsUserAnAdmin()
u=c.windll.user32
def run(argv):
 return sp.run(argv,creationflags=sp.CREATE_NO_WINDOW,capture_output=True,timeout=45)
def ids():
 r=run(['tasklist.exe','/FI','IMAGENAME eq Narrator.exe','/FO','CSV','/NH'])
 return [int(line.split(b'","')[1]) for line in r.stdout.splitlines() if line.lower().startswith(b'"narrator.exe"')]
def active():
 flag=wt.BOOL()
 assert u.SystemParametersInfoW(70,0,c.byref(flag),0)
 return bool(flag.value)
def toggle():
 for key in [0x5b,0x11,13]:u.keybd_event(key,0,0,0)
 for key in [13,0x11,0x5b]:u.keybd_event(key,0,2,0)
def detail(owned):
 u.GetWindowThreadProcessId.argtypes=[wt.HWND,c.POINTER(wt.DWORD)]
 u.GetWindowTextW.argtypes=[wt.HWND,wt.LPWSTR,c.c_int]
 u.GetClassNameW.argtypes=[wt.HWND,wt.LPWSTR,c.c_int]
 u.IsWindowVisible.argtypes=[wt.HWND]
 listing=[]
 @c.WINFUNCTYPE(wt.BOOL,wt.HWND,wt.LPARAM)
 def inspect(h,_):
    pid=wt.DWORD()
    u.GetWindowThreadProcessId(h,c.byref(pid))
    if pid.value in owned and u.IsWindowVisible(h):
        name=c.create_unicode_buffer(256)
        u.GetClassNameW(h,name,256)
        title=c.create_unicode_buffer(256)
        u.GetWindowTextW(h,title,256)
        listing.append((name.value,title.value[:64]))
    return True
 u.EnumWindows(inspect,0)
 print('Reader windows',ascii(listing),'UIA listening',c.windll.UIAutomationCore.UiaClientsAreListening(),flush=True)
def exercises():
 for case in ('keyboard','controls_uia'):
    a=run([Path('bin',case+'.exe')])
    print(case,a.returncode,(a.stdout+a.stderr).decode(errors="replace").strip(),flush=True)
    a.check_returncode()
def focus_check(owned):
 class Info(c.Structure):
    _fields_=[('size',wt.DWORD),('flags',wt.DWORD),('active',wt.HWND),('focus',wt.HWND),
        ('capture',wt.HWND),('menu',wt.HWND),('move',wt.HWND),('caret',wt.HWND),('rect',wt.RECT)]
 u.GetGUIThreadInfo.argtypes=[wt.DWORD,c.POINTER(Info)]
 u.FindWindowW.argtypes=[wt.LPCWSTR,wt.LPCWSTR]
 u.FindWindowW.restype=wt.HWND
 u.FindWindowExW.argtypes=[wt.HWND,wt.HWND,wt.LPCWSTR,wt.LPCWSTR]
 u.FindWindowExW.restype=wt.HWND
 u.GetWindowRect.argtypes=[wt.HWND,c.POINTER(wt.RECT)]
 u.GetForegroundWindow.restype=wt.HWND
 u.PostMessageW.argtypes=[wt.HWND,wt.UINT,wt.WPARAM,wt.LPARAM]
 def rect(h):
    value=wt.RECT()
    if not u.GetWindowRect(h,c.byref(value)):return None
    return (value.left,value.top,value.right,value.bottom)
 def cursor():
    h=u.FindWindowW('HighlightCursorClass',None)
    owner=wt.DWORD()
    if h:u.GetWindowThreadProcessId(h,c.byref(owner))
    if h and owner.value in owned:return rect(h)
 exe=Path('bin/WinZeroMinimal.exe')
 p=sp.Popen([exe,'--show'],creationflags=sp.CREATE_NO_WINDOW)
 try:
    for _ in range(120):
        h=u.FindWindowW(r"WinZero.Starter.Local\WinZero_Starter_SingleInstance",None)
        pid=wt.DWORD()
        tid=u.GetWindowThreadProcessId(h,c.byref(pid)) if h else 0
        if pid.value==p.pid and u.FindWindowExW(h,None,'Button','Test Action'):break
        time.sleep(.1)
    assert h and pid.value==p.pid and tid
    time.sleep(.7)
    print("owned app foreground",h==u.GetForegroundWindow(),"initial cursor",cursor())
    for step in range(4):
        info=Info()
        info.size=c.sizeof(Info)
        assert u.GetGUIThreadInfo(tid,c.byref(info)) and info.active==h
        dest=info.focus or h
        assert u.PostMessageW(dest,0x100,9,1)
        assert u.PostMessageW(dest,0x101,9,0xc0000001)
        time.sleep(.9)
        assert u.GetGUIThreadInfo(tid,c.byref(info))
        name=c.create_unicode_buffer(100)
        u.GetWindowTextW(info.focus,name,100)
        bounds=rect(info.focus)
        overlay=cursor()
        print('focus',name.value,'button',bounds,'cursor',overlay,flush=True)
        assert name.value in ('Light Theme','Dark Theme','Test Action','Copy Version')
        if step==0: first=name.value
        assert name.value==[first,'Test Action','Copy Version',first][step]
        assert overlay and bounds and all(abs(x-y)<=8 for x,y in zip(overlay,bounds))
 finally:
    if h and pid.value==p.pid:u.PostMessageW(h,0x8000+103,0,0)
    try:p.wait(timeout=6)
    except sp.TimeoutExpired:p.kill();p.wait()
assert not ids() and not active()
detail([])
exercises()
owned=[]
toggle()
try:
 time.sleep(7)
 owned=ids()
 print('Narrator',len(owned),'active',active(),flush=True)
 if owned:
    detail(owned)
    exercises()
    focus_check(owned)
    detail(owned)
    print('remained',ids()==owned,'screenreader',active())
 else:raise RuntimeError('Narrator could not start')
finally:
 if ids() and (not owned or ids()==owned):
    toggle()
    time.sleep(3)
 print('remaining',len(ids()),'active',active(),flush=True)
 assert not ids() and not active()
