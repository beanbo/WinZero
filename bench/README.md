# Benchmark protocol

Run from an interactive Windows session. Run the same unsigned or signed Release binaries that you intend to distribute. Keep the system, display, input document and power mode fixed. Run the clock tests separately from other load. A virtual display, a trace or a cold launch needs its own series.

```powershell
$exe = 'build/Clang/Release/WinZeroMinimal.exe'
python bench/bench.py audit $exe --minimal --budget-kb 280
python bench/bench.py run $exe --runs 30 --budget-ms 60 --budget-inproc-ms 30 --out build/start.json
python bench/bench.py run $exe --runs 3 --phase2 --out build/action.json
python bench/bench.py run $exe --runs 3 --hidden --out build/hidden.json
python bench/bench.py run $exe --runs 1 --trace --out build/trace.json
python bench/bench.py compare $exe $exe --runs 30 --out build/aa.json
python bench/bench.py compare previous/WinZeroMinimal.exe $exe --runs 30 --legacy --out build/ab.json
```

The reference PC limits for a warm Minimal launch are **60 ms wall p50** and **30 ms in-process p50**. Both must pass on the distributed Release x64 executable outside MSIX. The earlier 45 ms and 16 ms figures remain optimization targets. Use the same QPC boundaries and the same 3% / 5% regression checks. See the [December 13 retest](../docs/minimal-startup-2026-12-13.ru.md) for the measurements.

Each output path must be new. For legacy comparisons both sides use the original UTC boundary. Never mix that series with schema 2 QPC timing. For new releases drop `--legacy`. The optional `--input` records a file hash. Supply the actual application arguments separately with `--args`. The harness cannot infer document content. Use a fixture-specific action or independent screenshot comparison.

## Reading the result

- A Job Object owns the suspended child. Assignment must succeed before the thread resumes. Exit, wait, memory statistics, report ownership and monotonic ordering must all succeed. The command returns a nonzero status on invalid input, API failure, timeout, signal or budget violation. The first run is stored separately without assuming a cold system cache. Each sample records `resume_previous_count`. [ResumeThread](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-resumethread) returns the prior suspend count. The launcher releases one suspension. Additional waits remain in the wall time and are subject to the same timeout.
- Schema 2 retains `present_utc_ms`, `dpi_scale` and `t_content_ms`. `launch_qpc` is sampled just before process creation, `start_qpc` at entry to `Run` and `present_qpc` after a successful frame and DwmFlush. The frequency is in ticks per second. DwmFlush is a software synchronization point. The pixel counter rejects a uniformly blank surface.
- `--phase2` requires explicit `MarkReady()` and `OnBenchAction()`. Minimal sends a button down and up and checks the increment. Showcase checks a theme change. The hidden scenario records readiness first, then the first opening and the action. Missing completion is a timeout. `--trace` samples a fixed list of loaded system DLLs immediately after the boundary. An OS dependency may be loaded without a direct import.
- `working_set_bytes` is a process sample. `job_peak_commit_bytes` is the high-water mark of job commit. `exe_bytes` is the on-disk size. Video memory and physical input-to-photon latency require separate instruments.
- A comparison alternates AB and BA. Use at least 30 pairs. The output contains raw samples, paired deltas, p50, nearest-rank p95, maxima and p99 for at least 100 observations. A control outside 3% at p50 or 5% at p95 indicates insufficient data. Repeat a threshold signal independently. Record repeatable regressions for review.

## Saved reports and log fixtures

Use `python bench/bench.py reports before.json after.json --out delta.json` for two successful schema 2 reports from matching scenarios, architectures and environments. A historical delta has no paired release verdict. For an acceptance measurement use the original alternating executable comparison.

Use `python bench/logdata.py build/logs` and `python bench/logrun.py build/logs/fixtures.json build/observations.json build/Clang/Release/WinZeroLogViewer.exe --runs 30`. A second executable adds alternating pairs. Build the baseline in bench/reference against the installed 1.0.0 SDK. Warm samples, initial samples, row digests, controls, index, first match and completion are separate. See [Log Viewer](../docs/log-viewer.md).

## Preview

`python bench/realtime.py old.exe new.exe build/frames` launches five pairs at each of two scene sizes. The workload warms for 30 seconds and records 120 seconds. Check object counts, resolution, quality, timing and simulation debt. The reported intervals include swapchain waits. Pass --background to use an unminimized, non-activating render window behind other applications. The renderer records the adapter, driver backend and refresh rate. Inspect the complete series.json, the per-run device reports and CSV files. The command returns a nonzero exit if either frame percentile exceeds the profile limit or if there is debt at the end.

For a separate Windows GPU measurement, run this after the regular series.

```powershell
python bench/present.py build/Clang/Release/WinZeroRealtime.exe C:/Tools/PresentMon.exe build/gpu-timing
```

The optional [PresentMon console tool](https://github.com/GameTechDev/PresentMon/blob/main/README-ConsoleApplication.md) must support v2 metrics. The helper filters by the child PID and leaves input tracking off. It requests a unique trace session with no elevation. It does not stop existing sessions. An unavailable trace or missing GPU activity fails the observation. GPUBusy, GPUWait and total GPUTime are recorded separately. A submitted frame interval alone cannot establish input-to-photon latency.

## Warm file range comparison

Build `read_range.cpp` with the Release base library and the same compiler and runtime used by the SDK. It prepares a private 8 GiB sparse file, writes a 64 KiB tail and validates every byte of both results. Each measurement includes the open, copy to an owned buffer and close. Mapping also includes creating the mapping and view, then releasing both. The benchmark alternates the order over ten warm-ups and 100 measured pairs. It requires a local volume with sparse file support. The result describes repeated reads from a warm cache.

## Optional scheduler comparison

The standalone experiment in schedulers.cpp expects an external [enkiTS checkout](https://github.com/dougbinks/enkiTS/tree/c947c2c4acfc1af535a28ab0bc9af0081242305c). Compile it with TaskScheduler.cpp and the Release base library. It verifies all output elements before summarizing 100 interleaved samples per backend. No enkiTS source or binary is included in the SDK. Keep CPU measurements separate from the cost of blocking I/O.

## Reproduce the 1.2 CPU probes

Set `WINZERO_BENCHMARKS=ON` as a CMake cache option in a separate Release build. Each program reads integer commands from stdin. Zero exits. Use the same input file, alternate complete processes in both orders, and include an identical-build control. Preserve the first sample separately.

- `wz_bench_kernel` accepts 1 for 10,000 simulation steps, 320 for reduction or 1280 for enlargement. Check the returned hash after timing. For pixel parity compile `resize_parity.cpp` with the candidate and a copy of `v1.1.0:modules/images/src/resize.cpp` with both ResizeBgra overloads renamed ReferenceResize.
- `wz_bench_document <path-to-million.log>` accepts 1. Columns give indexing, first match and total filter time in ms, followed by row count, hit count, ID checksum and reserved bytes. The GUI exercise additionally records time until the matching row is displayed.
- `wz_bench_table` accepts the visible row count. Compare 16, 80 and 256 rows. It returns microseconds per Show and total C++ allocation requests over 200 steps. Build once with the pinned Boost root and once with an empty root.
