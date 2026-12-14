"""Read-only check of exact release bytes. Accepting a local kit never grants permission to publish."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
from pathlib import Path
import re
import struct
from zipfile import ZipFile


def check_version(path,version,original):
    """Read both Windows resource strings and the fixed numeric version."""
    api=c.WinDLL("version",use_last_error=True)
    api.GetFileVersionInfoSizeW.argtypes=[w.LPCWSTR,c.POINTER(w.DWORD)]
    api.GetFileVersionInfoSizeW.restype=w.DWORD
    api.GetFileVersionInfoW.argtypes=[w.LPCWSTR,w.DWORD,w.DWORD,c.c_void_p]
    api.VerQueryValueW.argtypes=[c.c_void_p,w.LPCWSTR,c.POINTER(c.c_void_p),c.POINTER(w.UINT)]
    filename=str(path.absolute())
    size=api.GetFileVersionInfoSizeW(filename,None)
    if not size:
        raise ValueError(f"no version resource in {path.name}")
    buf=c.create_string_buffer(size)
    if not api.GetFileVersionInfoW(filename,0,size,buf):
        raise ValueError(f"cannot read version resource in {path.name}")

    def query(field):
        address=c.c_void_p()
        length=w.UINT()
        if not api.VerQueryValueW(buf,field,c.byref(address),c.byref(length)) or not address.value or not length.value:
            raise ValueError(f"missing version field {field} in {path.name}")
        return address,length.value

    address,length=query("\\")
    numbers=tuple(int(n) for n in re.split("[-+]",version,maxsplit=1)[0].split("."))+(0,)
    if len(numbers)!=4 or length<24:
        raise ValueError("invalid numeric version")
    signature,_,file_hi,file_lo,product_hi,product_lo=struct.unpack("<6I",c.string_at(address,24))
    for high,low in [(file_hi,file_lo),(product_hi,product_lo)]:
        if signature!=0xfeef04bd or (high>>16,high&65535,low>>16,low&65535)!=numbers:
            raise ValueError(f"numeric version mismatch in {path.name}")
    for field,want in [("FileVersion",version),("ProductVersion",version),("OriginalFilename",original)]:
        address,length=query("\\StringFileInfo\\040904b0\\"+field)
        if c.wstring_at(address,length).rstrip("\0")!=want:
            raise ValueError(f"{field} mismatch in {path.name}")


def release_track(tag):
    return re.fullmatch(r"v1[.](0|1)[.]0(-rc[.][1-9][0-9]*)?", tag) is not None


def check_api(sdk, version, modules):
    """Compare the SDK contents to the reviewed interface independently of the submitted manifest."""
    reference = Path(__file__).resolve().parents[1] / "tests" / "api-1.0.json"
    frozen = json.loads(reference.read_bytes())
    extension = version.startswith("1.1.0")
    if extension:
        delta = json.loads(reference.with_name("api-1.1.json").read_bytes())
        if (delta["release"] != "1.1.0" or delta["base"] != frozen["release"] or
                set(delta["added"]) & set(frozen["headers"])):
            raise ValueError("invalid additive API inventory")
        frozen["headers"].update(delta["added"])
    if modules != frozen["modules"]:
        raise ValueError("component set differs from approved API")
    names = [name for name in sdk.namelist() if name.startswith("include/") and not name.endswith("/")]
    expected = {"include/winzero/" + name for name in frozen["headers"]}
    if len(names) != len(expected) or set(names) != expected:
        raise ValueError("include tree differs from approved API")
    for name, digest in frozen["headers"].items():
        body = sdk.read("include/winzero/" + name).replace(b"\r\n", b"\n")
        if name == "version.h":
            definition = f'WINZERO_VERSION_STR "{version}"'.encode()
            if body.count(definition) != 1:
                raise ValueError("unexpected SDK version declaration")
            body = body.replace(definition, b'WINZERO_VERSION_STR "@VERSION@"')
            if extension:
                # The only change to an existing header is the generated version.
                if b"#define WINZERO_VERSION_MINOR 1\n" not in body:
                    raise ValueError("wrong SDK minor version")
                body = body.replace(b"#define WINZERO_VERSION_MINOR 1\n",
                                    b"#define WINZERO_VERSION_MINOR 0\n", 1)
        if hashlib.sha256(body).hexdigest() != digest:
            raise ValueError("approved API differs: " + name)


def validate(folder,tag,sha,manifest_hash,release):
    def require(ok,message):
        if not ok:
            raise ValueError(message)
    def digest(p):
        return hashlib.sha256(p.read_bytes()).hexdigest()

    manifest=folder/"manifest.json"
    require(digest(manifest)==manifest_hash,"manifest hash differs from review")
    def unique(pairs):
        result=dict(pairs)
        require(len(result)==len(pairs),"duplicate manifest key")
        return result

    m=json.loads(manifest.read_bytes(),object_pairs_hook=unique)
    version=m["version"]
    arch=m["arch"]
    require(tag=="v"+version and m["commit"]==sha and re.fullmatch("[0-9a-f]{40}",sha),"revision mismatch")
    require(arch in ("x64","arm64") and re.fullmatch(r"[0-9A-Za-z.+-]+",version),"bad platform or version")
    if release:
        require(release_track(tag) and arch=="x64","unapproved release track")
    stem=f"{version}-{arch}"
    archive=f"WinZero-SDK-{stem}.zip"
    expected={f"WinZeroMinimal-{stem}.exe",f"WinZeroShowcase-{stem}.exe",
              f"WinZeroHeadless-{stem}.exe",f"WinZeroShowcase-{stem}-Setup.exe",archive}
    if version.startswith("1.1.0"):
        expected.add(f"WinZeroLogViewer-{stem}.exe")
    require(m["schema"]==1 and set(m["files"])==expected and m["trust"]=="manual-only","unexpected package")
    require({p.name for p in folder.iterdir()}==expected|{"SHA256SUMS","manifest.json"},"unexpected contents")
    sums=set()
    for name in expected|{"manifest.json"}:
        path=folder/name
        require(not path.is_symlink() and path.is_file(),"invalid artifact")
        actual=digest(path)
        if name in expected:
            require(m["files"][name]==actual,f"artifact hash differs: {name}")
        sums.add(actual+"  "+name)
        if name.endswith(".exe"):
            binary=path.read_bytes()
            require(binary[:2]==b"MZ" and len(binary)>=64,"bad executable")
            offset,=struct.unpack_from("<I",binary,60)
            require(offset+6<=len(binary) and binary[offset:offset+4]==b"PE\0\0","bad PE")
            machine,=struct.unpack_from("<H",binary,offset+4)
            require(machine=={"x64":0x8664,"arm64":0xaa64}[arch],"wrong PE architecture")
            if release or m.get("version_resources")==1 or not name.startswith("WinZeroHeadless-"):
                check_version(path,version,name.replace("-"+stem,""))
            if name.startswith("WinZeroMinimal-"):
                require(len(binary)<=286720,"Minimal size")
            if name==f"WinZeroShowcase-{stem}.exe":
                require(len(binary)<=532480,"Showcase size")
    require((folder/"SHA256SUMS").is_file() and not (folder/"SHA256SUMS").is_symlink(),"invalid checksum file")
    lines=(folder/"SHA256SUMS").read_text().splitlines()
    require(len(lines)==len(sums) and set(lines)==sums,"checksum list mismatch")
    with ZipFile(folder/archive) as sdk:
        files=sdk.namelist()
        require(len(files)==len(set(f.casefold() for f in files)) and
                all(not f.startswith("/") and "\\" not in f and ":" not in f and ".." not in f.split("/")
                    for f in files),"unsafe SDK member")
        require(all((info.external_attr>>16)&0o170000 != 0o120000 for info in sdk.infolist()),
                "SDK links are not allowed")
        require(sdk.testzip() is None and sdk.read("share/WinZero/VERSION").decode().strip()==version,"bad archive")
        for path in ("share/WinZero/LICENSE","share/WinZero/licenses/qrcodegen/qrcodegen.hpp",
                     "include/winzero/window.h","lib/cmake/WinZero/WinZeroConfig.cmake"):
            require(path in files,"missing "+path)
        if version.startswith("1.1.0"):
            for name in ("CMakeLists.txt","main.cpp","probe.h","lane.h","document.h"):
                require("share/WinZero/examples/log_viewer/"+name in files, "incomplete Log Viewer project")
        if release or release_track(tag) or version.startswith("1.1.0-") or "headers" in m:
            require(m.get("build")=={"configuration":"Release","platform":"windows","runtime":"static"},
                    "wrong build profile")
            components=["base","core",*sdk.read("share/WinZero/cmake/modules.txt").decode().splitlines()]
            require(m["modules"]==components and len(set(components))==7,"wrong component inventory")
            for component in components:
                require(f"lib/winzero_{component}.lib" in files,"missing library "+component)
            for script in ("new-app","migrate-v01","remove-installed"):
                require(f"share/WinZero/scripts/{script}.ps1" in files,"missing helper "+script)
            headers={Path(name).name:hashlib.sha256(sdk.read(name)).hexdigest() for name in files
                     if name.startswith("include/winzero/") and name.endswith(".h")}
            require(m.get("headers")==headers and len(headers)>=16,"public headers differ")
            require(f'WINZERO_VERSION_STR "{version}"' in sdk.read("include/winzero/version.h").decode(),
                    "wrong SDK header version")
            if release_track(tag) or version.startswith("1.1.0-"):
                check_api(sdk, version, components)
    print("Verified",tag,arch,sha)


if __name__=="__main__":
    cli=argparse.ArgumentParser()
    cli.add_argument("folder",type=Path)
    cli.add_argument("--tag",required=True)
    cli.add_argument("--sha",required=True)
    cli.add_argument("--manifest-hash",required=True)
    cli.add_argument("--release",action="store_true")
    validate(**vars(cli.parse_args()))
