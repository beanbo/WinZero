# WinZero — AI Agent Engineering Guide

Use this guide whenever building or modifying a Windows desktop application on **WinZero**.

## Core Philosophy (FastMD Startup Laws)

WinZero exists to build **instant native Windows 11 desktop applications** (~15–60 ms to first rendered frame, <1.5 MB `.exe`, 0% GPU usage, static CRT, zero WebView2/Electron/Chromium bloat).

Never violate these laws:

1. **No GPU device before Frame 0** (+150–250 ms penalty). Always render UI on CPU via `wz::Canvas` (`DirectWrite -> GDI 32-bpp DIB`). Never initialize Direct2D hardware targets, D3D11, Vulkan, WebGPU, or WebView2 on the UI startup path.
2. **Keep `.exe` small** (~1.2–1.9 ms per MB Defender `CreateProcessW` tax on every launch).
   - Hot-path files go in `HOT_SOURCES` (`/O2`).
   - Cold-path files (dialogs, settings, networking, rare features) go in `COLD_SOURCES` (`/O1`).
   - Heavy subsystems (SVG, PDF, computer vision, ML, Rust crates) belong in a separate DLL created with `winzero_add_lazy_dll(...)` and loaded on a worker thread only when needed.
3. **Strict two-phase startup**:
   - **Phase 1 (`OnPaint` Frame 0):** zero COM, zero WIC image decoding, zero disk scans, zero sockets, zero tray/updater calls.
   - **Phase 2 (`OnAfterFirstFrame()`):** runs automatically right after Frame 0 is presented. WinZero initializes STA COM and activates `ITfThreadMgr` (restoring `Ctrl+Shift` / `Alt+Shift` language switching after `ImmDisableIME(0)`). Start background threads, tray icons, WIC loaders, timers, HTTP servers, and update checks **here only**.
4. **Delay-load everything off Frame 0:** `winzero::core` and every module already attach `/DELAYLOAD` for `dwrite`, `ole32`, `shell32`, `imm32`, `uxtheme`, `bcrypt`, `windowscodecs`, `winhttp`, `ws2_32`, `iphlpapi`, `oleaut32`. Add `/DELAYLOAD` for any extra Windows DLL you link.
5. **No MSIX:** ship as a portable `.exe` or zero-admin per-user installer (`winzero_add_setup(...)` or Inno Setup `PrivilegesRequired=lowest` to `%LOCALAPPDATA%\Programs\<App>`).

## Quick Scaffolding

From the WinZero repository:

```powershell
pwsh -NoProfile -File C:\Main\Projects\WinZero\scripts\new-app.ps1 `
    -Name MyTool `
    -Dest C:\Main\Projects\MyTool `
    -Modules tray,settings
```

Or consume WinZero in an existing `CMakeLists.txt` via `add_subdirectory` / `FetchContent`, then call:

```cmake
winzero_init_toolchain()
winzero_add_app(MyTool
    NAME "MyTool"
    VERSION ${PROJECT_VERSION}
    HOT_SOURCES src/main.cpp
    COLD_SOURCES src/worker.cpp
    MODULES tray settings
)
```

## Available Modules (Opt-In, Zero Cost When Unused)

| Module | Header | What it provides |
|---|---|---|
| `core` *(always linked)* | `#include "winzero/winzero.h"` | `wz::AppWindow`, `wz::Canvas` (DWrite->GDI SDF 2D), `wz::UiContext`, `wz::Theme`, `wz::NativeEditHost`, `wz::Platform` (UTF-8, QPC, atomic file I/O, CNG SHA-256/SHA-1, clipboard, `--bench`) |
| `tray` | `#include "winzero/tray.h"` | `wz::TrayIcon`, popup context menu, balloons, `wz::ParseHotkey`, `wz::GlobalHotkey` |
| `images` | `#include "winzero/images.h"` | Delay-loaded WIC `DecodeImageFile`, `DecodeImageMemory`, `EncodeJpegMemory`, `ResizeBgra` |
| `settings` | `#include "winzero/settings.h"` | `wz::SettingsStore` (atomic UTF-8 INI in `%LOCALAPPDATA%`), HKCU registry helpers, `GetAutostart`/`SetAutostart`, `GetResourceStats` (CPU/RAM/uptime) |
| `updater` | `#include "winzero/updater.h"` | `wz::WinHttpGet`, `wz::CheckGitHubRelease`, `wz::DownloadAndVerifyInstaller` (SHA-256 via `bcrypt`), `wz::LaunchInstaller` |
| `net_lan` | `#include "winzero/net_lan.h"` | Zero-dep WinSock2 `wz::HttpServer` (HTTP/1.1 + RFC 6455 WebSocket + static files), `DetectLanAddresses`, `GetFirewallPortStatus`, `OpenFirewallPortUac`, `GenerateQrMatrix` / `GenerateQrSvg` |
| `installer` | CMake `winzero_add_setup()` / `modules/installer/inno/AppSetup.iss.in` | Zero-admin per-user self-extracting C++ `Setup.exe` or multilingual Inno Setup 6 template |

## Building (MSVC is not on PATH)

Always build via `tools\msvc.cmd` (or `build.ps1`), which finds Visual Studio 2022+ via `vswhere` and invokes `VsDevCmd.bat -arch=amd64`:

```powershell
pwsh -NoProfile -File build.ps1 -Config Release
```

## Verification Gate (Required Before Marking Done)

1. **Zero-warning Release build** (`build.ps1 -Config Release`).
2. **Speed & size check**:
   ```powershell
   python C:\Main\Projects\WinZero\bench\bench.py run build\Release\MyTool.exe --runs 10 --budget-kb 1500
   ```
3. Verify `t_content_ms` stays low (typically ~10–25 ms in-process, ~45–75 ms warm wall clock) and `.exe` size stays within budget.
