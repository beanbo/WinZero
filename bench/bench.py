"""WinZero honest startup & footprint benchmark harness (Windows only, stdlib + ctypes).

Launches any WinZero executable inside a Windows Job Object with `--bench --bench-out=<tmp>`,
capturing:
  - t_content_ms : in-process time from wWinMain entry until DwmFlush() after Frame 0
  - wall_ms      : external wall-clock time from CreateProcessW() until DwmFlush()
  - peak_ram_mb  : Job Object peak process commit memory
  - exe_kb       : executable binary size on disk (Defender CreateProcess tax ~1.2-1.9 ms/MB)

Run from a normal Explorer/cmd/PowerShell context — never judge absolute numbers from inside
an MSIX-virtualized host (AppData/HKCU virtualization adds 1.3-2.4x I/O latency).
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import os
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


def run_once(exe: pathlib.Path, extra_args: str, timeout_ms: int) -> dict:
    with tempfile.TemporaryDirectory(prefix="wz_bench_") as td:
        out_file = pathlib.Path(td) / "result.json"
        cmd = f'"{exe}" --bench --bench-out="{out_file}"'
        if extra_args:
            cmd += f" {extra_args}"

        job = k32.CreateJobObjectW(None, None)
        ext = JOBOBJECT_EXTENDED_LIMIT_INFORMATION()
        ext.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        k32.SetInformationJobObject(job, 9, ctypes.byref(ext), ctypes.sizeof(ext))

        si = STARTUPINFOW()
        si.cb = ctypes.sizeof(si)
        pi = PROCESS_INFORMATION()
        cmd_buf = ctypes.create_unicode_buffer(cmd)

        t_launch_ms = precise_utc_ms()
        ok = k32.CreateProcessW(
            str(exe), cmd_buf, None, None, False, CREATE_SUSPENDED,
            None, str(exe.parent), ctypes.byref(si), ctypes.byref(pi),
        )
        if not ok:
            k32.CloseHandle(job)
            raise RuntimeError(f"CreateProcessW failed (err={ctypes.get_last_error()})")

        k32.AssignProcessToJobObject(job, pi.hProcess)
        k32.ResumeThread(pi.hThread)
        wait_res = k32.WaitForSingleObject(pi.hProcess, timeout_ms)

        qext = JOBOBJECT_EXTENDED_LIMIT_INFORMATION()
        ret_len = wt.DWORD(0)
        k32.QueryInformationJobObject(job, 9, ctypes.byref(qext), ctypes.sizeof(qext), ctypes.byref(ret_len))
        peak_mb = qext.PeakJobMemoryUsed / (1024.0 * 1024.0)

        k32.CloseHandle(pi.hThread)
        k32.CloseHandle(pi.hProcess)
        k32.CloseHandle(job)

        if wait_res != 0 or not out_file.exists():
            raise RuntimeError(f"App did not report bench JSON within {timeout_ms} ms")

        data = json.loads(out_file.read_text(encoding="utf-8"))
        wall_ms = data["present_utc_ms"] - t_launch_ms
        return {
            "t_content_ms": round(float(data["t_content_ms"]), 2),
            "wall_ms": round(float(wall_ms), 2),
            "peak_ram_mb": round(peak_mb, 2),
        }


def percentile(vals: list[float], p: float) -> float:
    s = sorted(vals)
    idx = min(len(s) - 1, max(0, int(round((len(s) - 1) * p))))
    return s[idx]


def main() -> int:
    ap = argparse.ArgumentParser(description="WinZero honest startup benchmark harness")
    sub = ap.add_subparsers(dest="cmd", required=True)
    rp = sub.add_parser("run", help="Benchmark one or more WinZero executables")
    rp.add_argument("exes", nargs="+", help="Path(s) to .exe built with WinZero")
    rp.add_argument("--runs", type=int, default=10, help="Measured warm runs after 1 warmup/Defender run")
    rp.add_argument("--args", default="", help="Extra CLI arguments passed to the exe")
    rp.add_argument("--timeout-ms", type=int, default=10000)
    rp.add_argument("--budget-ms", type=float, default=0.0, help="Fail if warm median wall_ms exceeds this budget")
    rp.add_argument("--budget-kb", type=float, default=0.0, help="Fail if exe size (KB) exceeds this budget")
    rp.add_argument("--out", default="", help="Optional JSON output file")
    ns = ap.parse_args()

    results = []
    failed = False

    print(f"{'Executable':<26} {'Size KB':>8} {'First ms':>9} {'Wall med':>9} {'Wall p90':>9} {'InProc':>8} {'Peak MB':>8}")
    print("-" * 84)

    for raw in ns.exes:
        exe = pathlib.Path(raw).resolve()
        if not exe.exists():
            print(f"ERROR: not found: {exe}", file=sys.stderr)
            return 2

        exe_bytes = exe.stat().st_size
        exe_kb = exe_bytes / 1024.0

        # Run 0: separated because Defender may scan a freshly compiled binary
        first = run_once(exe, ns.args, ns.timeout_ms)
        warm = [run_once(exe, ns.args, ns.timeout_ms) for _ in range(max(1, ns.runs))]

        wall_med = statistics.median(r["wall_ms"] for r in warm)
        wall_p90 = percentile([r["wall_ms"] for r in warm], 0.90)
        inproc_med = statistics.median(r["t_content_ms"] for r in warm)
        ram_med = statistics.median(r["peak_ram_mb"] for r in warm)

        print(f"{exe.name:<26} {exe_kb:8.1f} {first['wall_ms']:9.1f} {wall_med:9.1f} {wall_p90:9.1f} {inproc_med:8.1f} {ram_med:8.1f}")

        entry = {
            "exe": str(exe),
            "name": exe.name,
            "exe_bytes": exe_bytes,
            "exe_kb": round(exe_kb, 1),
            "first": first,
            "warm_runs": warm,
            "summary": {
                "wall_median_ms": round(wall_med, 2),
                "wall_p90_ms": round(wall_p90, 2),
                "t_content_median_ms": round(inproc_med, 2),
                "peak_ram_median_mb": round(ram_med, 2),
            },
        }
        results.append(entry)

        if ns.budget_ms > 0 and wall_med > ns.budget_ms:
            print(f"BUDGET FAIL: {exe.name} wall_median_ms={wall_med:.1f} > {ns.budget_ms:.1f}", file=sys.stderr)
            failed = True
        if ns.budget_kb > 0 and exe_kb > ns.budget_kb:
            print(f"BUDGET FAIL: {exe.name} exe_kb={exe_kb:.1f} > {ns.budget_kb:.1f}", file=sys.stderr)
            failed = True

    if ns.out:
        out_path = pathlib.Path(ns.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(json.dumps({"results": results}, indent=2), encoding="utf-8")

    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
