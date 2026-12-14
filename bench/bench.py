from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import hashlib
import math
import platform
import struct
import uuid
if __package__:
    from .pe import audit
else:
    from pe import audit
import pathlib
import statistics
import sys
import tempfile

k32 = ctypes.WinDLL("kernel32", use_last_error=True)

CREATE_SUSPENDED = 0x4
JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000
EPOCH_DIFF_100NS = 116444736000000000


class STARTUPINFOW(ctypes.Structure):
    _fields_ = [
        ("cb", wt.DWORD), ("lpReserved", wt.LPWSTR), ("lpDesktop", wt.LPWSTR), ("lpTitle", wt.LPWSTR),
        ("dwX", wt.DWORD), ("dwY", wt.DWORD), ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD),
        ("dwXCountChars", wt.DWORD), ("dwYCountChars", wt.DWORD), ("dwFillAttribute", wt.DWORD),
        ("dwFlags", wt.DWORD), ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD),
        ("lpReserved2", ctypes.c_void_p), ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE),
        ("hStdError", wt.HANDLE),
    ]


class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [
        ("hProcess", wt.HANDLE), ("hThread", wt.HANDLE),
        ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD),
    ]


class JOBOBJECT_BASIC_LIMIT_INFORMATION(ctypes.Structure):
    _fields_ = [
        ("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64),
        ("LimitFlags", wt.DWORD), ("MinimumWorkingSetSize", ctypes.c_size_t),
        ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wt.DWORD),
        ("Affinity", ctypes.c_size_t), ("PriorityClass", wt.DWORD), ("SchedulingClass", wt.DWORD),
    ]


class IO_COUNTERS(ctypes.Structure):
    _fields_ = [(n, ctypes.c_uint64) for n in (
        "ReadOperationCount", "WriteOperationCount", "OtherOperationCount",
        "ReadTransferCount", "WriteTransferCount", "OtherTransferCount",
    )]


class JOBOBJECT_EXTENDED_LIMIT_INFORMATION(ctypes.Structure):
    _fields_ = [
        ("BasicLimitInformation", JOBOBJECT_BASIC_LIMIT_INFORMATION),
        ("IoInfo", IO_COUNTERS),
        ("ProcessMemoryLimit", ctypes.c_size_t),
        ("JobMemoryLimit", ctypes.c_size_t),
        ("PeakProcessMemoryUsed", ctypes.c_size_t),
        ("PeakJobMemoryUsed", ctypes.c_size_t),
    ]


k32.GetSystemTimePreciseAsFileTime.argtypes = [ctypes.POINTER(ctypes.c_ulonglong)]
k32.CreateJobObjectW.restype = wt.HANDLE
k32.CreateJobObjectW.argtypes = [ctypes.c_void_p, wt.LPCWSTR]
k32.SetInformationJobObject.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD]
k32.QueryInformationJobObject.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
k32.AssignProcessToJobObject.argtypes = [wt.HANDLE, wt.HANDLE]
k32.CreateProcessW.argtypes = [
    wt.LPCWSTR, ctypes.c_wchar_p, ctypes.c_void_p, ctypes.c_void_p,
    wt.BOOL, wt.DWORD, ctypes.c_void_p, wt.LPCWSTR,
    ctypes.POINTER(STARTUPINFOW), ctypes.POINTER(PROCESS_INFORMATION),
]
k32.ResumeThread.argtypes = [wt.HANDLE]
k32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
k32.WaitForSingleObject.restype = wt.DWORD
k32.CloseHandle.argtypes = [wt.HANDLE]


def precise_utc_ms() -> float:
    ft = ctypes.c_ulonglong(0)
    k32.GetSystemTimePreciseAsFileTime(ctypes.byref(ft))
    return (ft.value - EPOCH_DIFF_100NS) / 10000.0


k32.ResumeThread.restype = wt.DWORD
k32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
k32.TerminateProcess.argtypes = [wt.HANDLE, wt.UINT]


def require(result, operation):
    if not result:
        raise OSError(ctypes.get_last_error(), operation)
    return result


def qpc(fn=k32.QueryPerformanceCounter):
    value = ctypes.c_int64()
    require(fn(ctypes.byref(value)), fn.__name__)
    return value.value


def number(data, key):
    value = data[key]
    if type(value) not in (int, float) or not math.isfinite(value) or value <= 0:
        raise ValueError(f"invalid {key}")
    return value


def validate(data, token, launch, end, freq, phase, legacy, hidden=False):
    if not isinstance(data, dict):
        raise ValueError("report must be a JSON object")
    content = number(data, "t_content_ms")
    number(data, "dpi_scale")
    utc = number(data, "present_utc_ms")
    if legacy:
        wall = utc - launch
        if not content <= wall <= end - launch + 1:
            raise ValueError("invalid legacy timing")
        return {"t_content_ms": content, "wall_ms": wall, "scope": "legacy-frame-only"}
    if data["schema"] != 2 or data["run_id"] != token or data["status"] != "ok":
        raise ValueError("invalid report identity or status")
    start, frame = (number(data, k) for k in ("start_qpc", "present_qpc"))
    if type(start) is not int or type(frame) is not int or not launch <= start < frame <= end or data["frequency"] != freq:
        raise ValueError("invalid QPC interval")
    if abs(content - (frame-start)*1000/freq) > .01:
        raise ValueError("inconsistent time")
    number(data, "content_pixels")
    number(data, "working_set_bytes")
    if phase:
        ready, action = (number(data, k) for k in ("ready_qpc", "action_qpc"))
        ordered = start <= ready <= frame <= action <= end if hidden else frame <= ready <= action <= end
        if not ordered or data["action"] != "accepted":
            raise ValueError("failed phase 2 action")
        data["ready_ms"] = (ready-launch)*1000/freq
        data["action_ms"] = (action-launch)*1000/freq
        if hidden:
            data["first_open_ms"] = (frame-ready)*1000/freq
    return dict(data, launch_qpc=launch, wall_ms=(frame-launch)*1000/freq)


def run_once(exe, extra_args="", timeout_ms=10000, phase=False, legacy=False, hidden=False):
    if not 0 < timeout_ms < 0xffffffff:
        raise ValueError("invalid timeout")
    with tempfile.TemporaryDirectory(prefix="wz_bench_") as td:
        report = pathlib.Path(td) / "result.json"
        token = uuid.uuid4().hex
        cmd = f'"{exe}" --bench --bench-out="{report}" --bench-id={token} '
        if hidden:
            phase = True
            cmd += "--bench-hidden "
        cmd += ("--bench-phase2 " if phase else "") + extra_args
        buf = ctypes.create_unicode_buffer(cmd)
        pi, si = PROCESS_INFORMATION(), STARTUPINFOW()
        si.cb = ctypes.sizeof(si)
        ext = JOBOBJECT_EXTENDED_LIMIT_INFORMATION()
        ext.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        job = require(k32.CreateJobObjectW(None, None), "CreateJobObject")
        done = False
        try:
            require(k32.SetInformationJobObject(job, 9, ctypes.byref(ext), ctypes.sizeof(ext)), "SetInformationJobObject")
            freq = qpc(k32.QueryPerformanceFrequency)
            launch = precise_utc_ms() if legacy else qpc()
            require(k32.CreateProcessW(str(exe), buf, None, None, False, CREATE_SUSPENDED | 0x08000000,
                    None, str(exe.parent), ctypes.byref(si), ctypes.byref(pi)), "CreateProcess")
            require(k32.AssignProcessToJobObject(job, pi.hProcess), "AssignProcessToJobObject")
            previous = k32.ResumeThread(pi.hThread)
            if previous == 0xffffffff:
                raise OSError(ctypes.get_last_error(), "ResumeThread failed before the first frame")
            if previous == 0:
                raise OSError("ResumeThread returned suspend count 0 for a suspended child")
            # A count above one means an additional suspension is still held.
            # Release only our own. Keep the entire wait in the external time.
            wait = k32.WaitForSingleObject(pi.hProcess, timeout_ms)
            if wait == 258:
                raise TimeoutError(f"child timeout after ResumeThread (previous count {previous})")
            require(wait == 0, "WaitForSingleObject")
            done = True
            end = precise_utc_ms() if legacy else qpc()
            rc, size = wt.DWORD(), wt.DWORD()
            require(k32.GetExitCodeProcess(pi.hProcess, ctypes.byref(rc)), "GetExitCodeProcess")
            if rc.value:
                raise RuntimeError(f"child exit {rc.value}")
            require(k32.QueryInformationJobObject(job, 9, ctypes.byref(ext), ctypes.sizeof(ext),
                    ctypes.byref(size)), "QueryInformationJobObject")
            if size.value != ctypes.sizeof(ext) or not ext.PeakJobMemoryUsed:
                raise RuntimeError("incomplete job statistics")
            if not report.is_file() or report.stat().st_size > 65536:
                raise ValueError("missing or oversized report")
            data = validate(json.loads(report.read_bytes()), token, launch, end, freq, phase, legacy, hidden)
            return dict(data, resume_previous_count=previous, job_peak_commit_bytes=ext.PeakJobMemoryUsed)
        finally:
            # A suspended process may not have been assigned to the job yet.
            if pi.hProcess and not done:
                k32.TerminateProcess(pi.hProcess, 1)
                k32.WaitForSingleObject(pi.hProcess, 3000)
            for handle in (pi.hThread, pi.hProcess, job):
                if handle:
                    k32.CloseHandle(handle)


def summary(values):
    ordered = sorted(values)
    result = {"p50": statistics.median(values), "p95": ordered[math.ceil(.95*len(values))-1],
              "max": ordered[-1], "min": ordered[0]}
    if len(values) >= 100:
        result["p99"] = ordered[math.ceil(.99*len(values))-1]
    return result


def compare(first, second, control=False):
    for key in ("scenario", "environment"):
        if first[key] != second[key]:
            raise ValueError(f"incompatible {key}")
    a, b = first["warm_runs"], second["warm_runs"]
    if len(a) < 30 or len(a) != len(b) or any(row["pair"]!=i for rows in (a,b) for i,row in enumerate(rows)):
        raise ValueError("need at least 30 matched pairs")
    diff = {}
    for key in ("wall_ms", "t_content_ms"):
        x, y = ([number(r, key) for r in rows] for rows in (a, b))
        sx, sy = summary(x), summary(y)
        delta = {p: sy[p]/sx[p]-1 for p in ("p50", "p95")}
        signal = any((abs(delta[p]) if control else delta[p]) > budget
                     for p, budget in (("p50", .03), ("p95", .05)))
        diff[key] = dict(relative=delta, signal=signal, paired_ms=summary([j-i for i, j in zip(x, y)]))
    return diff


def reports(files):
    """Two independent files are historical observations even if their pair numbers match."""
    docs = [json.loads(p.read_bytes()) for p in files]
    if any(d.get("schema") != 2 or d.get("status") != "ok" for d in docs):
        raise ValueError("need successful schema 2 reports")
    left, right = (doc["results"] for doc in docs)
    if not left or len(left) != len(right):
        raise ValueError("different result counts")
    changes = []
    for a, b in zip(left, right):
        for key in ("machine", "environment", "scenario"):
            if a[key] != b[key]:
                raise ValueError("incompatible " + key)
        scenario = a["scenario"]
        group = [a["warm_runs"], b["warm_runs"]]
        for samples in group:
            if not samples or [x["pair"] for x in samples] != list(range(len(samples))):
                raise ValueError("invalid or missing observation")
            if not scenario["legacy"]:
                ids = {x["run_id"] for x in samples if x["status"] == "ok"}
                if len(ids) != len(samples):
                    raise ValueError("invalid or reused observation")
        fields = ["wall_ms", "t_content_ms", "job_peak_commit_bytes"]
        if not scenario["legacy"]:
            fields.append("working_set_bytes")
        if scenario["phase2"]:
            fields += ["ready_ms", "action_ms"]
        if scenario["hidden"]:
            fields.append("first_open_ms")
        stats = {}
        for key in fields:
            old, new = (summary([number(r, key) for r in samples]) for samples in group)
            stats[key] = {"before":old, "after":new, "relative":{p:new[p]/old[p]-1 for p in ("p50","p95")}}
        imports = {key:{"added":sorted(set(b[key])-set(a[key])),
                        "removed":sorted(set(a[key])-set(b[key]))} for key in ("imports","delay")}
        changes.append(dict(files=[a["name"],b["name"]], counts=list(map(len, group)),
                            delta_bytes=number(b,"exe_bytes")-number(a,"exe_bytes"),
                            imports=imports, metrics=stats))
    return dict(schema=1, scope="historical-unpaired", results=changes)


def main():
    parser = argparse.ArgumentParser()
    commands = parser.add_subparsers(dest="cmd", required=True)
    history = commands.add_parser("reports", help="Describe changes between saved reports without inferring pairs")
    history.add_argument("files", nargs=2, type=pathlib.Path)
    history.add_argument("--out", type=pathlib.Path)
    for name in ("run", "audit", "compare"):
        sub = commands.add_parser(name)
        sub.add_argument("exes", nargs=2 if name == "compare" else "+")
        sub.add_argument("--out", type=pathlib.Path)
        sub.add_argument("--budget-kb", type=float)
        if name == "audit":
            sub.add_argument("--minimal", action="store_true")
            sub.add_argument("--headless", action="store_true")
        else:
            sub.add_argument("--runs", type=int, default=30 if name == "compare" else 10)
            sub.add_argument("--args", default="")
            sub.add_argument("--trace", action="store_true")
            sub.add_argument("--hidden", action="store_true")
            sub.add_argument("--phase2", action="store_true")
            sub.add_argument("--legacy", action="store_true")
            sub.add_argument("--timeout-ms", type=int, default=10000)
            sub.add_argument("--budget-ms", type=float)
            sub.add_argument("--budget-inproc-ms", type=float)
            sub.add_argument("--input", type=pathlib.Path)
    ns = parser.parse_args()
    if ns.cmd == "reports":
        text = json.dumps(reports(ns.files), indent=2)
        if ns.out:
            ns.out.parent.mkdir(parents=True, exist_ok=True)
            with ns.out.open("x", encoding="utf-8") as file:
                file.write(text + "\n")
        print(text)
        return 0
    if getattr(ns,"trace",False):
        if ns.legacy or ns.cmd=="compare":
            raise ValueError("trace mode requires a dedicated schema 2 run")
        ns.args += " --bench-trace"
    if getattr(ns,"hidden",False):
        ns.phase2 = True
    for limit in ("budget_kb","budget_ms","budget_inproc_ms"):
        value = getattr(ns,limit,None)
        if value is not None and (not math.isfinite(value) or value<=0):
            raise ValueError(f"invalid {limit}")
    paths = [pathlib.Path(p).resolve(strict=True) for p in ns.exes]
    rows = [audit(p) for p in paths]
    output = {"schema": 2, "results": rows, "status": "ok"}
    failure = []
    if ns.out and ns.out.exists():
        raise ValueError("choose a new report name")
    for row in rows:
        if ns.budget_kb is not None and row["exe_bytes"] > ns.budget_kb*1024:
            failure.append("size")
    if ns.cmd == "audit":
        for row in rows:
            allowed = {"kernel32.dll"}
            if ns.minimal:
                allowed.update(("user32.dll", "gdi32.dll", "dwmapi.dll"))
            if ns.minimal or ns.headless:
                if set(row["imports"])-allowed or set(row["delay"])-(
                        {"bcrypt.dll","ole32.dll","shell32.dll","imm32.dll","uxtheme.dll","dwrite.dll","advapi32.dll"}
                        if ns.minimal else {"bcrypt.dll"}):
                    failure.append("unexpected imports")
        print(json.dumps(rows, indent=2))
    else:
        if ns.runs < (30 if ns.cmd == "compare" else 1) or ns.phase2 and ns.legacy:
            raise ValueError("invalid run count or phase")
        for path, row in zip(paths, rows):
            row.update(warm_runs=[], environment={"os": platform.version(), "machine": row["machine"],
                       "cpu": platform.processor(), "dpi": ctypes.windll.user32.GetDpiForSystem()},
                       scenario={"args": ns.args, "phase2": ns.phase2, "legacy": ns.legacy, "hidden": ns.hidden,
                       "input": hashlib.sha256(ns.input.read_bytes()).hexdigest() if ns.input else None})
        def launch(i):
            sample = run_once(paths[i], ns.args, ns.timeout_ms, ns.phase2, ns.legacy, ns.hidden)
            if ns.trace and not sample.get("modules"):
                raise RuntimeError("module trace missing")
            return sample
        for i, row in enumerate(rows):
            row["first"] = launch(i)
        for run in range(ns.runs):
            order = range(len(rows))
            for i in reversed(order) if run % 2 else order:
                rows[i]["warm_runs"].append(dict(launch(i), pair=run))
        for row in rows:
            keys = ["wall_ms","t_content_ms","job_peak_commit_bytes"]
            if not ns.legacy:
                keys.append("working_set_bytes")
            if ns.phase2:
                keys += ["ready_ms","action_ms"]
            if ns.hidden:
                keys.append("first_open_ms")
            row["summary"] = stats = {k: summary([r[k] for r in row["warm_runs"]])
                                      for k in keys}
            print(row["name"], row["exe_bytes"], stats)
            for limit, key in ((ns.budget_ms, "wall_ms"), (ns.budget_inproc_ms, "t_content_ms")):
                if limit is not None and stats[key]["p50"] > limit:
                    failure.append(key)
        if ns.cmd == "compare":
            control = rows[0]["sha256"] == rows[1]["sha256"]
            output["diff"] = diff = compare(*rows, control)
            print(diff)
            if any(d["signal"] for d in diff.values()):
                failure.append("insufficient data" if control else "repeat regression check")
    if failure:
        print("FAIL", failure, file=sys.stderr)
        output.update(status="failed", errors=failure)
    if ns.out:
        ns.out.parent.mkdir(parents=True, exist_ok=True)
        with ns.out.open("x", encoding="utf-8") as file:
            json.dump(output, file, indent=2)
    return int(bool(failure))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, KeyError, TypeError, AttributeError, ValueError, struct.error) as error:
        sys.exit(f"benchmark failed: {error}")
