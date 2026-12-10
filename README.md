<div align="center">
  <h1>WinZero</h1>
  <p>
    <strong>English</strong> &nbsp;|&nbsp;
    <a href="README.ru.md">Русский</a>
  </p>
  <p>
    <strong>Instant Native Windows 11 C++20 App Kit</strong><br/>
    ~40 ms cold launch · ~312 KB standalone <code>.exe</code> · 0% GPU · Zero WebView2 / Electron / VC++ Redist
  </p>
  <p>
    <img src="https://img.shields.io/badge/C%2B%2B20-Win32%20%2B%20DirectWrite-1b263b?style=for-the-badge" alt="C++20 Win32" />
    <img src="https://img.shields.io/badge/Launch-~40%20ms-10b981?style=for-the-badge" alt="40ms launch" />
    <img src="https://img.shields.io/badge/Minimal%20EXE-312%20KB-38bdf8?style=for-the-badge" alt="312 KB EXE" />
    <img src="https://img.shields.io/badge/License-MIT-6366f1?style=for-the-badge" alt="MIT License" />
  </p>
</div>

---

**WinZero** distills the Windows startup-engineering architecture proven in **[FastMD](https://github.com/beanbo/FastMD)** and **[DotaHelper](https://github.com/beanbo/DotaHelper)** into a clean, reusable C++20 micro-kit, CMake toolchain, opt-in module library, benchmark harness, and AI-agent playbook.

Instead of shipping a 100 MB Chromium runtime or paying a 200 ms D3D11/WinUI GPU init penalty before the first frame, WinZero gives you raw Win32 speed with modern Windows 11 polish out of the box.

## Measured Numbers

Measured on Windows 11 (Ryzen 9 7950X, Defender RTP enabled) via `python bench\bench.py run ... --runs 10` (`CreateProcessW` → first composed frame after `DwmFlush`):

| Target | Size on disk | Wall-clock median | In-process (`wWinMain` → `DwmFlush`) | Peak RAM | Eager DLL imports |
|---|---:|---:|---:|---:|---|
| **`WinZeroMinimal.exe`** (`core` only) | **312.5 KB** | **39.8 ms** | **14.8 ms** | **3.5 MB** | `USER32`, `GDI32`, `dwmapi`, `KERNEL32` |
| **`WinZeroShowcase.exe`** (all 5 modules) | **514.0 KB** | **41.7 ms** | **15.3 ms** | **4.5 MB** | + `ADVAPI32` (everything else `/DELAYLOAD`) |
| **`WinZeroShowcase-Setup.exe`** (installer) | **653.0 KB** | — | — | — | Self-extracting zero-admin per-user setup |

## Why WinZero Is Instant

Every default in `cmake/WinZeroApp.cmake` and `wz::AppWindow` enforces the measured FastMD startup laws:

1. **CPU-rendered Frame 0 (`DirectWrite -> GDI 32-bpp DIB`)** — zero Direct2D, zero Direct3D, zero GPU context before Frame 0 (saves ~150–250 ms of GPU driver init).
2. **Hot (`/O2`) vs Cold (`/O1`) + Lazy DLL split** — Windows Defender taxes `CreateProcessW` by ~1.2–1.9 ms per MB of `.exe`. `winzero_add_app()` compiles cold code at `/O1` with `/LTCG /OPT:REF /OPT:ICF`, static CRT `/MT`, and `winzero_add_lazy_dll()` keeps heavy subsystems out of the `.exe`.
3. **Strict two-phase lifecycle** — `ImmDisableIME(0)` skips 12–35 ms of TSF/IME activation before Frame 0; `DWMWA_TRANSITIONS_FORCEDISABLED` removes the 40–80 ms fade; `OnAfterFirstFrame()` initializes STA COM, activates `ITfThreadMgr` (restoring `Ctrl+Shift` / `Alt+Shift` language switching in text fields!), and launches workers/tray/sockets only after Frame 0 is on screen.
4. **Automatic `/DELAYLOAD`** — `dwrite`, `ole32`, `shell32`, `imm32`, `uxtheme`, `bcrypt`, `windowscodecs`, `winhttp`, `ws2_32`, `iphlpapi`, `oleaut32` are never loaded eagerly at process creation.
5. **Built-in `--bench` speed guard** — every WinZero binary automatically supports `--bench --bench-out=<json>` and reports honest post-`DwmFlush` latency.

## Architecture & Opt-In Modules

Unused modules cost **0 bytes** in your executable.

| Target / Module | Header | Capabilities |
|---|---|---|
| `winzero::core` *(always linked)* | `winzero/winzero.h` | `wz::AppWindow` (2-phase boot, PerMonitorV2 DPI, Mica, dark/light titlebar, single-instance, `PostToUi`, `--bench`), `wz::Canvas` (DWrite ClearType + CJK locale, SDF AA shapes, clip stack, BGRA image & QR blitting), `wz::UiContext` (cards, buttons, tabs, toggles, pills, progress bars, toasts, tooltips), `wz::NativeEditHost`, `wz::Platform` (UTF-8, QPC, atomic I/O, CNG SHA-256/SHA-1, clipboard) |
| `winzero::tray` | `winzero/tray.h` | `wz::TrayIcon` (`NOTIFYICONDATAW`, popup menus, balloons), `wz::ParseHotkey` & `wz::GlobalHotkey` |
| `winzero::images` | `winzero/images.h` | Delay-loaded WIC PNG/JPEG/WebP decode & JPEG encode + CPU area-box/bilinear `ResizeBgra` |
| `winzero::settings` | `winzero/settings.h` | Zero-dep atomic UTF-8 INI store (`%LOCALAPPDATA%\<App>`), HKCU registry helpers, Windows Autostart, live CPU/RAM/uptime `GetResourceStats` |
| `winzero::updater` | `winzero/updater.h` | Zero-OpenSSL WinHTTP GitHub Releases checker + `bcrypt` SHA-256 verification + silent installer launch |
| `winzero::net_lan` | `winzero/net_lan.h` | Zero-dep WinSock2 HTTP/1.1 + RFC 6455 WebSocket server, LAN IPv4 discovery (filters VPN/Tailscale/WSL/Docker), Windows Firewall COM check + UAC `netsh` opener, native QR matrix/SVG (`qrcodegen`) |
| `modules/installer/` | `winzero_add_setup()` / `AppSetup.iss.in` | Zero-admin per-user self-extracting C++ `Setup.exe` (no MSIX virtualization) + Inno Setup 6 template |

## Quick Start

### 1. Build WinZero & Showcase

Requires Visual Studio 2022+ with the **Desktop development with C++** workload (includes CMake & Ninja).

```powershell
pwsh -NoProfile -File build.ps1 -Config Release
python bench\bench.py run build\Release\WinZeroMinimal.exe build\Release\WinZeroShowcase.exe --runs 10
```

### 2. Scaffold a New App in One Command

```powershell
pwsh -NoProfile -File scripts\new-app.ps1 -Name MyTool -Dest C:\Main\Projects\MyTool -Modules tray,settings
pwsh -NoProfile -File C:\Main\Projects\MyTool\build.ps1 -Config Release
```

### 3. Minimal Application (~45 lines)

```cpp
#include "winzero/winzero.h"

class MyTool final : public wz::AppWindow {
protected:
    void OnAfterFirstFrame() override {
        // Safe for COM, timers, tray, WIC images, sockets, background threads
    }

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        const auto& t = ui.GetTheme();
        ui.Card(c, 24.0f, 24.0f, c.WidthDip() - 48.0f, 150.0f);
        c.DrawTextUtf8("Hello from WinZero!", 44.0f, 44.0f, 400.0f, 28.0f, 18.0f, t.text, true);
        ui.Button(c, "btn_ping", "Toggle Theme", 44.0f, 92.0f, 140.0f, 34.0f,
                  [this]() { SetTheme(GetTheme().is_dark ? wz::Theme::Light() : wz::Theme::Dark()); },
                  wz::ButtonStyle::Primary);
    }
};

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    wz::WindowOptions opts;
    opts.title = "MyTool";
    opts.class_name = "MyTool.Main";
    MyTool app;
    return app.Run(hInst, opts);
}
```

### 4. Using WinZero from CMake (`FetchContent` or local checkout)

```cmake
include(FetchContent)
FetchContent_Declare(
    winzero
    GIT_REPOSITORY https://github.com/beanbo/WinZero.git
    GIT_TAG main
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(winzero)
winzero_init_toolchain()

winzero_add_app(MyTool
    NAME "MyTool"
    VERSION 0.1.0
    HOT_SOURCES  src/main.cpp
    COLD_SOURCES src/settings_panel.cpp
    MODULES      tray settings updater
)
```

## Working with AI Coding Agents

Read [AGENT_GUIDE.md](AGENT_GUIDE.md) for the strict startup-engineering rules, module cheat sheet, and verification gate used when prompting an agent to build a new Windows app on WinZero.

## License

MIT — see [LICENSE](LICENSE). Includes Project Nayuki's MIT-licensed `qrcodegen` inside `third_party/qrcodegen` (compiled only when `winzero::net_lan` is linked).
