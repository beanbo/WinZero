# WinZero engineering guide

Start with [the SDK contracts](docs/api.md), [known limits](docs/limits.md) and [the measurement protocol](bench/README.md). The root VERSION file owns the SDK SemVer. Use an application version for each separate consumer.

## Startup and shutdown

- Keep the first visible frame CPU-only. Draw actual initial content. Defer disk scans, COM, WIC, HTTP, tray registration and background work to OnAfterFirstFrame. Hidden startup intentionally precedes first show.
- Use StartWorker with a stop token. Prefer a sender obtained on the UI thread for external callbacks. Handle rejection, cancellation and close. A worker must never synchronously wait for the UI thread that joins it.
- A phase-two benchmark calls MarkReady only after the required work. Verify an actual state transition in OnBenchAction. Changing the button position also changes its test input.
- Expose stable control IDs and meaningful labels. Leave the IME enabled for composition languages and verify keyboard navigation and Narrator after the first frame. Keep tray and network state visible. Default to loopback. Check the actual state after settings or autostart changes. Keep error paths distinct from empty results.
- Avoid transferring ownership between different C++ runtimes. Plugin create and release calls belong to the same module. Keep leases until the call completes.
- Never silently execute release downloads. Review the [security policy](SECURITY.md).

For a memory-backed visible range use [VirtualTable](docs/log-viewer.md) and a stable RowSource. A RegionWindow painter receives a physical damage rectangle. Keep accessibility and hit testing synchronized after scroll. Parse files and prepare thumbnails on cancellable workers. Discard results from previous generations before changing UI state.

## Building

Use PowerShell 7 and the included tools/msvc.cmd. The release build uses clang-cl 23.1.7, C++23, Microsoft STL 14.44 and LLD. Use build.ps1 -Sdk to produce installable COFF libraries without LLVM LTO. Boost.Unordered is private to the table implementation when WINZERO_BOOST_ROOT is set. Public consumers retain C++20. Internal targets use C++23, a static CRT, UTF-8, strict warnings and target-local options. Keep third-party exceptions file-local. Use the profiles and module list from [recipes](docs/recipes.md). Generated bootstraps must not depend on a developer's personal path.

## Verification

Run the commands from the README for both configurations in an interactive test environment. Verify group membership with tests/verify.py and use the exact binary for the size gates. On a shared machine, use a dedicated VM for GUI automation, profiles and installation faults. Never restore a shared snapshot as an implicit cleanup step. Keep performance baselines separate per environment. The full release checklist and evidence requirements are in [release.md](docs/release.md).
