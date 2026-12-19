"""Verify the reader on a complete kit and on independent corruptions of copies."""
from pathlib import Path
import hashlib
from zipfile import ZipFile, ZIP_DEFLATED
import importlib.util
import json
import shutil
import sys
import tempfile

checker = Path(__file__).resolve().parents[1] / "scripts" / "check-package.py"
spec = importlib.util.spec_from_file_location("check_package", checker)
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def check_privacy():
    packer_spec = importlib.util.spec_from_file_location("packer", checker.with_name("package.py"))
    packer = importlib.util.module_from_spec(packer_spec)
    packer_spec.loader.exec_module(packer)
    with tempfile.TemporaryDirectory() as work:
        lib = Path(work)/"sample.lib"
        magic = b"!<arch>\n"
        # One spurious marker created only by deleting an unrelated NUL.
        lib.write_bytes(magic+b"gH\0p_"+b"test")
        packer.check_private(lib, lib.name)
        for marker in ("GhP_", "github_"+"pat_", "ghs_", "gho_", "ghu_", "ghr_",
                       "C:"+"/Users/"+"account", "-----BEGIN "+"PRIVATE KEY-----"):
            for encoding in ("ascii", "utf-16le", "utf-16be", "utf-32le", "utf-32be"):
                lib.write_bytes(magic+b"X"+(marker+"TEST").encode(encoding))
                try:
                    packer.check_private(lib,lib.name)
                except ValueError as exc:
                    if marker in str(exc):
                        raise AssertionError("diagnostic disclosed matched bytes") from exc
                else:
                    raise AssertionError("missing marker in "+encoding)
        # In a local MSVC library the NUL-terminated STL identifier follows two
        # binary values. Only the heuristic that flattens NULs sees a prefix.
        fields = b"g\0\0ho\0\0"
        symbol = b"_Convert_decimal_string_to_floating_type\0"
        record = fields + symbol
        lib.write_bytes(magic + record)
        packer.check_private(lib,lib.name)
        for marker in (b"gh\0p_"+b"x"*36, fields+b"_"+b"x"*36,
                       fields+symbol[:-1]+b"x\0", b"gho"+symbol,
                       record+b"gh\0o_"+b"x"*36, record+b"ghp_TEST",
                       record+"ghu_TEST".encode("utf-16le")):
            lib.write_bytes(magic+marker)
            try:
                packer.check_private(lib,lib.name)
            except ValueError:
                continue
            raise AssertionError("a second or different marker was accepted")
        lib.write_bytes(record)
        try:
            packer.check_private(lib,lib.name)
        except ValueError:
            pass
        else:
            raise AssertionError("COFF handling was applied to plain data")
        print("privacy controls passed")


def check(folder, expected_sha):
    check_privacy()
    original = json.loads((folder/"manifest.json").read_bytes())
    original_hash = digest(folder/"manifest.json")
    tag = "v"+original["version"]
    package.validate(folder,tag,expected_sha,original_hash,False)

    def rejected(name, *, revision=expected_sha, version=tag, approved=original_hash, release=False):
        try:
            package.validate(temp,version,revision,approved,release)
        except ValueError as exc:
            print("rejected",name,str(exc))
            return
        raise AssertionError("accepted "+name)

    with tempfile.TemporaryDirectory() as work:
        temp = Path(work)/"test"
        shutil.copytree(folder,temp)
        rejected("tag",version=tag+".wrong")
        rejected("revision",revision="0"*40)
        rejected("approval",approved="f"*64)
        if "-dev" in tag:
            rejected("development release",release=True)
        executable = next(temp.glob("WinZeroMinimal*.exe"))
        with executable.open("ab") as out:
            out.write(b"changed")
        rejected("changed executable")
        shutil.copyfile(folder/executable.name,executable)
        sums=temp/"SHA256SUMS"
        with sums.open("ab") as out:
            out.write(sums.read_bytes().splitlines()[0]+b"\n")
        rejected("duplicate checksum")
        shutil.copyfile(folder/sums.name,sums)
        sdk=next(temp.glob("*.zip"))
        sdk.rename(temp/"unexpected.zip")
        rejected("wrong SDK name")
        (temp/"unexpected.zip").rename(sdk)
        # Recalculate outer hashes to isolate the inner validation checks.
        def rewrite(values):
            file=temp/"manifest.json"
            file.write_text(json.dumps(values),encoding="utf-8")
            sums.write_text("".join(f"{digest(p)}  {p.name}\n" for p in sorted(temp.iterdir()) if p!=sums),
                            encoding="utf-8")
            return digest(file)
        if original.get("version_resources")==1:
            for field, version, original_name in [
                    ("numeric version", "99.0.0", "WinZeroMinimal.exe"),
                    ("suffix", original["version"]+".unexpected", "WinZeroMinimal.exe"),
                    ("name", original["version"], "WrongName.exe")]:
                try:
                    package.check_version(executable,version,original_name)
                except ValueError as exc:
                    print("rejected",field,str(exc))
                else:
                    raise AssertionError("incorrect Windows version accepted")
        if original["version"].split("-",1)[0] in ("1.2.0","1.2.1","1.3.0"):
            if any(row["name"]=="Boost.Unordered" for row in original["third_party"]):
                doc=dict(original,third_party=[])
                rejected("missing Boost declaration",approved=rewrite(doc))
            name = next(n for n in original["files"] if n.startswith("WinZeroLogViewer-"))
            (temp/name).unlink()
            doc = dict(original, files={k:v for k,v in original["files"].items() if k != name})
            rejected("missing viewer", approved=rewrite(doc))
            shutil.copyfile(folder/name, temp/name)
            with ZipFile(folder/sdk.name) as src, ZipFile(sdk, "w", ZIP_DEFLATED) as dest:
                for n in src.namelist():
                    dest.writestr(n, src.read(n))
                dest.writestr("lib/foreign.lib", b"unlisted")
            doc = dict(original, files=dict(original["files"]))
            doc["files"][sdk.name] = digest(sdk)
            rejected("unlisted library", approved=rewrite(doc))
            shutil.copyfile(folder/sdk.name, sdk)
        if "headers" in original:
            doc=dict(original,headers={})
            rejected("header inventory",approved=rewrite(doc))
            doc=dict(original,modules=[])
            rejected("component inventory",approved=rewrite(doc))
        if package.release_track(tag) or tag.startswith(("v1.1.0-", "v1.2.0-", "v1.2.1-", "v1.3.0-")):
            # An internally consistent manifest must still fail after an unapproved public change.
            with ZipFile(folder/sdk.name) as src, ZipFile(sdk, "w", ZIP_DEFLATED) as dest:
                for name in src.namelist():
                    body = src.read(name)
                    if name == "include/winzero/base.h":
                        body += b"\nvoid UnexpectedApi();\n"
                        new_hash = hashlib.sha256(body).hexdigest()
                    dest.writestr(name, body)
            doc = dict(original, files=dict(original["files"]), headers=dict(original["headers"]))
            doc["headers"]["base.h"] = new_hash
            doc["files"][sdk.name] = digest(sdk)
            try:
                package.validate(temp, tag, expected_sha, rewrite(doc), package.release_track(tag))
            except ValueError as exc:
                if str(exc) != "approved API differs: base.h":
                    raise
                print("rejected API drift after updating all submitted checksums")
            else:
                raise AssertionError("accepted unapproved public header")
            shutil.copyfile(folder/sdk.name, sdk)
        binary=bytearray(executable.read_bytes())
        header=int.from_bytes(binary[60:64],"little")
        binary[header+4:header+6]=b"\0\0"
        executable.write_bytes(binary)
        doc=dict(original,files=dict(original["files"]))
        doc["files"][executable.name]=digest(executable)
        rejected("wrong machine",approved=rewrite(doc))
    package.validate(folder,tag,expected_sha,original_hash,False)


if __name__=="__main__":
    check(Path(sys.argv[1]),sys.argv[2])
