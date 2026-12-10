# WinZero Benchmarking Guide

Every `wz::AppWindow` executable automatically supports the `--bench` self-report contract:

1. Immediately records `boot_start_sec_` on `AppWindow::Run()` entry.
2. Runs Frame 0 (window creation, DWM setup, `OnPaint`, `UpdateWindow`).
3. Calls `DwmFlush()` so the frame is genuinely composed on screen.
4. Writes `{"t_content_ms": ..., "present_utc_ms": ..., "dpi_scale": ...}` and exits before `OnAfterFirstFrame()`.

## Running a Speed Guard

```powershell
python bench\bench.py run build\Release\WinZeroMinimal.exe build\Release\WinZeroShowcase.exe --runs 10 --budget-ms 85 --budget-kb 1500
```

## Measuring Honestly

- **Run 0 (`First ms`) is separated**: after a fresh build, Windows Defender scans the new `.exe` inside `CreateProcessW` (~1.2–1.9 ms/MB + first-seen scan). Always evaluate warm medians (`Wall med`) for launch speed and track `Size KB` closely.
- **Avoid MSIX-virtualized parent shells**: launching benchmarks from inside an MSIX desktop app inherits AppData/HKCU virtualization (1.3–2.4× slower I/O). Run release measurements from a plain Windows Terminal / PowerShell / Explorer context.
- **Never cheat Frame 0**: do not report a blank splash screen and call it ready. Frame 0 must render real initial content.
