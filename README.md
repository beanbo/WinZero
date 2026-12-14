# WinZero

[Русский](README.ru.md) · [Windows CI](https://github.com/beanbo/WinZero/actions/workflows/test.yml) · [API](docs/api.md) · [Migration](docs/migration.md)

WinZero is a C++20 kit for Windows 11. Desktop renders its first frame into a CPU bitmap with DirectWrite and GDI. A console application can use the same files, timers and task interfaces without linking the window library. The SDL3 renderer is an opt-in preview. Version 1.0 supports one monitor. Mixed-DPI moves between displays are experimental. Updates require manual installation after checking the published SHA-256 hashes.

**1.0.0-rc.3 is a release candidate for testing.** The supported test target is Windows 11 x64 with Visual Studio 2022 and the Desktop development with C++ workload. Install the CMake tools and Ninja, PowerShell 7 and Python 3.10 or later. The optional screenshot test uses Pillow. The basic Windows build has no package downloads.

## Create and build an application

From a checkout, in PowerShell, choose a new directory.

```powershell
./scripts/new-app.ps1 -Name Reader -Dest ../Reader -Profile Desktop -Modules tray,settings
../Reader/build.ps1 -Config Release -Setup
python bench/bench.py run ../Reader/build/Release/Reader.exe --runs 10 --phase2
```

The generated project includes its own Visual Studio bootstrap. The ignored `.winzero-local` file points to this checkout. Pass `-WinZeroDir` to override it. Use `-Profile Headless` for a console application. For `-Profile Realtime`, supply an installed SDL3 CMake package, the Windows SDK DXC compiler and Python. See [recipes](docs/recipes.md) for all dependency modes.

## Build and verify this checkout

```powershell
./build.ps1 -Config Release
./tools/msvc.cmd python tests/verify.py build/Release --config Release
./build.ps1 -Config Debug
./tools/msvc.cmd python tests/verify.py build/Debug --config Debug
./tools/msvc.cmd cmake --install build/Release --prefix build/sdk
```

Use an interactive Windows session for GUI tests. CTest validates each required group, including negative benchmark controls, shutdown under load, byte-level rendering and embedded setup content. Per-user installation tests run separately on a disposable VM. See [release checks](docs/release.md).

## Use the installed SDK

```cmake
cmake_minimum_required(VERSION 3.25)
project(Reader VERSION 0.1.0 LANGUAGES CXX RC)
find_package(WinZero CONFIG REQUIRED COMPONENTS core settings)
winzero_add_app(Reader VERSION "0.1.0" HOT_SOURCES main.cpp MODULES settings)
```

```cpp
#include <winzero/winzero.h>

class Reader final : public wz::AppWindow {
    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        c.DrawTextUtf8("Ready", 24, 24, 240, 36, 20, ui.GetTheme().text);
    }
    void OnAfterFirstFrame() override { MarkReady(); }
};
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    Reader app;
    return app.Run(instance, {});
}
```

Set `CMAKE_PREFIX_PATH` to the unpacked SDK directory. The regular frame benchmark works on this example. The phase-two benchmark also requires an application-specific `OnBenchAction`.

## Measurement and distribution

| x64 Release file | Candidate, bytes | Maximum, bytes |
|---|---:|---:|
| Minimal | 284,160 | 286,720 |
| Showcase with all five modules | 515,584 | 532,480 |

For the unsigned 1.0.0-rc.3 kit, warm Minimal startup on the reference PC must meet both medians of **60 ms from launch** and **30 ms from entry into `Run`**. Both clocks stop after the first visible frame and `DwmFlush`. The 45 ms / 16 ms optimization targets and relative regression checks remain in place. Use the [benchmark protocol](bench/README.md) and report VM and physical results separately. On the physical reference PC, four RC3 series of 30 warm starts gave medians of **51.86–52.42 ms** from launch and **25.62–26.30 ms** inside the process. See the [RC3 acceptance report](docs/acceptance-1.0.0-rc.3.ru.md) and [machine-readable baseline](bench/baseline-v1.0.json) for p95 variability, the exact build and open release checks. ARM64 has compile-only evidence.

Showcase starts its companion server on loopback. LAN sharing requires an explicit action. Updates are manual. A release notification cannot execute a downloaded file. Read the [limitations](docs/limits.md) before installing.
