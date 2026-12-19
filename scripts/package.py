"""Package an installed, tested SDK and its exact Release binaries. Does not publish."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"bench"))
from pe import audit


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def git(*args):
    return subprocess.check_output(["git","-C",ROOT,*args],text=True).strip()


def check_private(path, label):
    # Report the category only. A matching string may itself be sensitive.
    raw = path.read_bytes().lower()
    data = raw.replace(b"\0", b"").replace(b"/", b"\\")
    for marker, category in ((b":\\users\\", "profile path"),
                             (b":\\main\\projects\\", "local workspace"),
                             (b"-----begin private key-----", "private key")):
        if marker in data:
            raise ValueError(f"{category} in {label}, offset {data.index(marker)}")
    # Removing arbitrary zeros from a COFF archive can join unrelated symbol bytes.
    # Check every byte alignment, including unaligned wide strings. Keep the
    # conservative collapsed-byte test for text and long token-shaped sequences.
    archive = path.suffix.lower() == ".lib" and raw.startswith(b"!<arch>\n")
    for prefix in ("ghp_", "github_pat_", "gho_", "ghu_", "ghs_", "ghr_"):
        ascii_prefix = prefix.encode()
        if ascii_prefix not in data:
            continue
        if not archive or any(prefix.encode(encoding) in raw for encoding in
                              ("ascii", "utf-16le", "utf-16be", "utf-32le", "utf-32be")):
            raise ValueError(f"token prefix in {label}")
        # MSVC 14.44 emits this pair of fields immediately before a complete
        # STL name. Preserve that boundary only in the mixed-width heuristic.
        # The original bytes above and all other markers are still checked.
        fields = b"g\0\0ho\0\0"
        symbol = b"_convert_decimal_string_to_floating_type\0"
        separated = raw.replace(fields + symbol, fields + b"!" + symbol)
        if re.search(re.escape(ascii_prefix)+rb"[a-z0-9_]{20,}", separated.replace(b"\0", b"")):
            raise ValueError(f"token prefix in {label}")


def package(build, sdk, out, arch, sha):
    require(git("rev-parse","HEAD")==sha and not git("status","--porcelain","--untracked-files=no"),
            "unexpected revision or modified tracked files")
    version = (ROOT/"VERSION").read_text().strip()
    require((sdk/"share/WinZero/VERSION").read_text().strip()==version,"wrong SDK")
    require(f'WINZERO_VERSION_STR "{version}"' in (sdk/"include/winzero/version.h").read_text(),"wrong header")
    components = ["base","core",*(ROOT/"cmake/modules.txt").read_text().splitlines()]
    for component in components:
        require((sdk/"lib"/f"winzero_{component}.lib").is_file(),f"missing {component}")
    for path in ("share/WinZero/LICENSE","share/WinZero/licenses/qrcodegen/qrcodegen.hpp",
                 "share/WinZero/cmake/WinZeroApp.cmake","lib/cmake/WinZero/WinZeroConfig.cmake"):
        require((sdk/path).is_file(),f"missing {path}")
    metadata = dict(schema=1,commit=sha,version=version,arch=arch,modules=components,files={},
                    trust="manual-only",third_party=[dict(name="Nayuki qrcodegen",license="MIT",
                    source_sha256=digest(ROOT/"third_party/qrcodegen/qrcodegen.cpp"))])
    if (sdk/"share/WinZero/licenses/boost/LICENSE_1_0.txt").is_file():
        metadata["third_party"].append(dict(name="Boost.Unordered",version="1.88.0",license="BSL-1.0",
            source_sha256="46d9d2c06637b219270877c9e16155cbd015b6dc84349af064c088e9b5b12f7b"))
    headers = sorted((sdk/"include/winzero").glob("*.h"))
    public = sorted(list((ROOT/"core/include/winzero").glob("*.h"))+
                    list((ROOT/"modules").glob("*/include/winzero/*.h")))
    require({h.name for h in headers}=={h.name for h in public}|{"version.h"},"incomplete public headers")
    for h in public:
        require(digest(h)==digest(sdk/"include/winzero"/h.name),"stale installed header "+h.name)
    metadata["headers"]={h.name:digest(h) for h in headers}
    metadata["version_resources"]=1
    metadata["build"]={"configuration":"Release","platform":"windows","runtime":"static"}
    out.mkdir(parents=True,exist_ok=False)
    stem=f"{version}-{arch}"
    archive=out/f"WinZero-SDK-{stem}.zip"
    with zipfile.ZipFile(archive,"x",compression=zipfile.ZIP_DEFLATED,compresslevel=6) as z:
        for path in sorted(sdk.rglob("*")):
            if not path.is_file():
                continue
            name=path.relative_to(sdk).as_posix()
            require(not path.is_symlink() and path.suffix.lower() not in (".pdb",".log",".key",".pfx",".pyc",".obj"),
                    f"unexpected SDK file {name}")
            check_private(path, name)
            z.write(path,name)
    metadata["files"][archive.name]=digest(archive)
    executables = ["WinZeroMinimal","WinZeroShowcase","WinZeroShowcase-Setup","WinZeroHeadless"]
    base = version.split("-", 1)[0]
    if base in ("1.1.0", "1.2.0", "1.2.1", "1.3.0"):
        executables.append("WinZeroLogViewer")
    if base == "1.3.0":
        executables.append("WinZeroStudio")
    for name in executables:
        source=build/(name+".exe")
        pe=audit(source)
        require(pe["machine"]==arch,"architecture mismatch")
        if name=="WinZeroMinimal":
            require(pe["exe_bytes"]<=286720 and set(pe["imports"])<=
                    {"kernel32.dll","user32.dll","gdi32.dll","dwmapi.dll"},"minimal budget")
        if name=="WinZeroShowcase":
            require(pe["exe_bytes"]<=532480,"showcase budget")
        require(version.encode("utf-16-le") in source.read_bytes(),"missing version resource")
        check_private(source, name)
        filename = f"WinZeroShowcase-{stem}-Setup.exe" if name.endswith("-Setup") else f"{name}-{stem}.exe"
        shutil.copyfile(source,out/filename)
        metadata["files"][filename]=pe["sha256"]
    (out/"manifest.json").write_text(json.dumps(metadata,indent=2)+"\n",encoding="utf-8")
    lines=[f"{digest(path)}  {path.name}\n" for path in sorted(out.iterdir())]
    (out/"SHA256SUMS").write_text("".join(lines),encoding="utf-8",newline="\n")
    print("Prepared",version,arch,sha)


if __name__=="__main__":
    cli=argparse.ArgumentParser()
    for arg in ("build","sdk","out"):
        cli.add_argument(arg,type=Path)
    cli.add_argument("--arch",choices=("x64","arm64"),default="x64")
    cli.add_argument("--sha",required=True)
    package(**vars(cli.parse_args()))
