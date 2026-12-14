"""Inspect the *embedded* payload without executing Setup or writing HKCU."""
import ctypes as c
from ctypes import wintypes as w
import hashlib
from pathlib import Path
import sys

kernel = c.WinDLL("kernel32",use_last_error=True)
kernel.LoadLibraryExW.argtypes = [w.LPCWSTR,w.HANDLE,w.DWORD]
kernel.LoadLibraryExW.restype = w.HMODULE
kernel.FindResourceW.argtypes = [w.HMODULE,c.c_void_p,c.c_void_p]
kernel.FindResourceW.restype = w.HANDLE
kernel.LoadResource.argtypes = [w.HMODULE,w.HANDLE]
kernel.LoadResource.restype = w.HGLOBAL
kernel.SizeofResource.argtypes = [w.HMODULE,w.HANDLE]
kernel.SizeofResource.restype = w.DWORD
kernel.LockResource.argtypes = [w.HGLOBAL]
kernel.LockResource.restype = c.c_void_p
kernel.FreeLibrary.argtypes = [w.HMODULE]


def extract(setup, files):
    handle=kernel.LoadLibraryExW(str(Path(setup).absolute()),None,0x22)
    if not handle:
        raise c.WinError(c.get_last_error())
    try:
        for index,path in enumerate(files,101):
            res=kernel.FindResourceW(handle,index,10)
            if not res:
                raise RuntimeError(f"missing resource {index}")
            size=kernel.SizeofResource(handle,res)
            address=kernel.LockResource(kernel.LoadResource(handle,res))
            if not address or not size:
                raise RuntimeError(f"unreadable resource {index}")
            data=c.string_at(address,size)
            expected=Path(path).read_bytes()
            if data!=expected:
                raise RuntimeError(f"wrong payload bytes for {index}")
            print(index,Path(path).name,hashlib.sha256(data).hexdigest())
        if kernel.FindResourceW(handle,101+len(files),10):
            raise RuntimeError("unexpected extra resource")
    finally:
        kernel.FreeLibrary(handle)


if __name__=="__main__":
    extract(sys.argv[1],sys.argv[2:])
