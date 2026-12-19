# WinZero 1.3 source contracts

1.3 keeps the frozen 1.0 (16 headers) and 1.1 (5 additive headers) inventories byte-for-byte unchanged and adds three opt-in C++20 headers recorded in `tests/api-1.3.json` (24 public headers total):

- `winzero/animation.h` (`winzero::core`): `Animated<T>` (`float`, `double`, `Vec2`, `ColorRgba`), `EvaluateEase`, `LerpRgb`, `LerpColor`, `TabTransition`, `SmoothScroll`, and `AnimationDriver` (timer active only during motion, honors `SPI_GETCLIENTAREAANIMATION`, DPI, hide/minimize/close, and bypasses smoothing for fractional touchpad deltas).
- `winzero/interactive_list.h` (`winzero::core`): `InteractiveRow`, `InteractiveRowSource` (derives from `RowSource`), `RowSourceAdapter`, `InteractiveList`, and `CountChildHwnds`. Supports fixed and variable heights (`RowHeights`), bounded overscan reads and LRU text cache, stable-ID selection/focus/anchor retention across mutations, stale-action blocking via `(id, revision, version)`, wheel/touchpad/scrollbar/keyboard navigation, and single-blit native UIA peers.
- `winzero/inspector.h` (`winzero::core`): `PerformanceInspector`, `ScopedLayoutTimer`, `FrameSample`, `InspectorSummary`, and `InspectorOptions`. Disabled diagnostics cost a single relaxed atomic load and leave normal startup untouched. Exported JSON traces record timings, display/DWM intervals, dirty area ratios, cache hit counts, live HWND counts, and fixed trigger tags without user text or paths.

1.2 keeps the 1.1 inventory, including the C++20 minimum. Only the generated version fields change. Compile the implementation and the new Log Viewer example in C++23. The optional Boost headers are private to the implementation.

The 1.1 source API was approved on 2026-12-15 against the v1.1.0-rc.3 headers. It keeps the 16 headers approved for 1.0 on 2026-12-14 and adds five opt-in headers. The package check verifies all 21 installed headers against the 1.0 inventory and the 1.1 additions. It normalizes line endings and verifies the generated version fields separately. The package manifest lists all public header hashes. Incompatible changes require a new candidate and a migration note before release. Compatibility is at the C++20 source level with the matching MSVC toolset and static CRT. The five opt-in modules are listed in [modules.txt](../cmake/modules.txt). Compile each public header on its own and after Windows SDK headers. The project generates both tests at build time.

| Target or feature | Public headers | Scope |
|---|---|---|
| `winzero::base` | `base.h`, `runtime.h`, `blocks.h`, `version.h` | UTF, clocks, files, CNG, SemVer, task execution, scratch storage, snapshots |
| `winzero::core` | `winzero.h`, `platform.h`, `window.h`, `canvas.h`, `ui.h`, `controls.h` | Desktop and two-stage initialization |
| `winzero::core`, optional headers | `region.h`, `table.h`, `open_request.h` | [Partial windows, virtual tables and typed open requests](log-viewer.md) |
| `winzero::tray` | `tray.h` | Tray icon and hotkeys |
| `winzero::settings` | `settings.h` | INI v2, autostart and process statistics |
| `winzero::images` | `images.h`, `decoder.h` | WIC decode, PNG, JPEG, scaling and worker cache |
| `winzero::net_lan` | `net_lan.h` | HTTP, text WebSocket, QR, local firewall status |
| `winzero::updater` | `updater.h` | Release announcements and checked manual downloads |
| Header-only extension | `lazy.h` | Explicit lifetime for function pointers |
| Opt-in Desktop example | `dialogs.h` | Open, save and folder selection on an STA |
| `winzero::all` | Include the headers you need | Convenience target for core and all five modules |
| Realtime Preview | `templates/realtime` | SDL3 and D3D12, scene input and visuals are experimental |

Public includes start with `winzero/`. All other headers under src, generated payload descriptions, test hooks and protocol internals are private. The simulator and renderer are examples. They can evolve independently of base. After a freeze, obsolete calls should have an adapter, a migration note and a deprecation cycle before removal in a major release.

## Ownership and cancellation

Run and destroy an AppWindow on its UI thread. Run may be called again after it returns. OnPaint can run before COM. OnAfterFirstFrame starts services once, including at hidden startup. OnFirstShow observes the first reveal of a hidden window. MarkReady belongs to the UI thread after the required worker results have arrived. RequestQuit and ordinary close both consult OnCloseRequested. Destruction closes the mailbox, requests worker stop, joins workers, calls OnDestroy and releases the apartment.

Obtain GetUiSender on the UI thread and give that closure to external producers. It retains a weak reference to one generation. A false result means no delivery. PostToUi takes a callback by value. Up to 1,024 ordered commands and 64 progress keys can wait. PostProgress replaces the pending callback for a key. Each drain yields after roughly 1 ms between callbacks. A callback runs to completion. CancelledCallbacks reports queued callbacks dropped at close. StartWorker reclaims already completed thread handles before adding a new worker. An application owns any independently created threads and must stop them before its window object expires.

A worker must cooperate with cancellation. WinHTTP checks cancellation between synchronous calls. It can take until the current operation's timeout to return. ScopedCom owns a successful initialization on exactly one thread. Inspect Result for a model conflict. WIC entry points expect an MTA-compatible worker.

WindowsExecutor runs one batch at a time per instance. Run returns after completion, cancellation or failure. One worker runs inline. Use a separate executor for blocking I/O. Scratch spans expire on Reset. A snapshot lease owns the slot until the last reader releases it. Publish returns zero when all slots are held. TraceBuffer borrows caller storage, is single-producer, and drops excess events.

HttpServer::Stop on the owner thread stops accepting connections, requests cancellation and joins its worker pool. A server callback may request Stop without joining its own thread. The owner must still call Stop or destroy the server after the callback returns. Socket reads check for cancellation while idle and during partial requests. A callback that blocks on application code must provide its own cancellation path.

## Drawing and input

After frame zero each visible Canvas Button, Toggle and TabButton exposes a native child with a matching name, role and state. Tabs expose single-choice selection. The parent still draws the pixels and handles pointer capture. Tab and Shift+Tab traverse enabled children. Keep widget IDs unique and stable across frames. Omit the callback to disable a button. A modal replaces the previous set of actions. App-managed EDIT windows and controls added through AddControl keep their native providers. An application that supplies its own provider can disable WindowOptions::accessible_controls.

Since 1.2.1 the canvas controls have empty native paint regions. Their bounds are available through UI Automation and GetWindowRect. The parent presents their pixels in the same transfer as the rest of the frame. Use a persistent item ID for a scrolling control so that a row entering or leaving the viewport does not replace the providers of adjacent rows.

When a Chinese, Japanese or Korean keyboard is present at startup, the UI thread retains its IME. Set WindowOptions::native_ime for applications that may add a new composition language during the process lifetime. The application never installs language packs. High-contrast Windows colors take priority over a light or dark preference. The normal palette returns when that mode ends.

Rectangles use half-open edges. Drawing coordinates are DIPs. ScrollFrame and Scanline use physical pixels. ScrollFrame::Damage includes the old and new overlay positions. The returned list is borrowed until the next call. Redraw every affected widget and rebuild its hit geometry. Use a full redraw whenever content identity or placement is uncertain. A plain fill may cost less than moving pixels.

RgbaImage stores BGRA. The alpha mode is explicit. Mark opaque only when all alpha bytes are 255. Canvas::Layout returns one owned DirectWrite reference. Release it once. Cached layouts are shared, so treat them as read-only. DirectWrite metrics and hit testing are available on that same layout. Styles, text and bounds identify a layout. Changing locale or font clears the cache. Use cache=false for rapidly changing values.

Prepare image previews on workers. Supply a stable source identity, a revision, output size, filter, DPI and alpha mode. Publish only if the requesting UI generation still matches. Stats distinguishes retained output from temporary work. The memory budget excludes leases retained by consumers and allocations internal to a codec.

## Data

Read failures retain the previous output. ReadFileRange reads exactly the requested span. WriteFileBytes writes to an exclusively created sibling and publishes by replacement. Last successful replacement wins. Flush requests file flushing and write-through replacement. Storage hardware and filesystem semantics determine durability after power loss.

SettingsStore publishes only a successful parse. CanMigrate and CanMigrateForApp validate the read, serialization and parse of the current data in memory. An absent profile is acceptable. A malformed or unrecognized file fails this check without writing defaults. INI v2 uses UTF-8, an optional preserved BOM, the header `# WinZero Settings v2`, flat keys before sections and an equals sign without padding. Escapes cover backslash, carriage return and newline. Duplicate keys, invalid UTF-8 and unknown versions are errors. GetInt and GetDouble require full consumption. Non-finite setters leave the prior value unchanged. ChangeAutostart returns success, actual enabled state and a Windows error code.

## Processes and CLI

- `--show`, `--minimized`, `--dark` and `--light` affect the window. `--bench`, `--bench-out`, `--bench-id`, `--bench-phase2`, `--bench-hidden` and `--bench-trace` are described in [the benchmark protocol](../bench/README.md).
- Run returns 0 after normal exit. 1 reports a window, render or benchmark failure. 2 reports invalid startup data or mutex failure. Second-instance outcomes include 3 for timeout, 4 for a rejected request and 5 for invalid delivery. Successful delivery requires the application's OnSecondInstance result. Foreground activation is best-effort. The installation probe reserves exit 71 internally. The hidden OnInstallVerify hook runs after bitmap initialization and before normal services. Use it to validate required DLLs and read settings without mutating state. Return false to decline activation.
- Setup accepts `/S`, `/uninstall`, `/relaunch`, `/desktop` and `/rollback`. A desktop shortcut is opt-in. The verified target follows slot changes. An existing unowned link stops an explicit request. Codes 0–8 mean success, failure, cancellation, busy, ownership mismatch, invalid payload, readiness failure, recovery required and incomplete cleanup. For installed self-removal, a zero exit from the parent confirms handoff only. The SDK script [remove-installed.ps1](../scripts/remove-installed.ps1) waits for the cleanup result and checks the final state. The private receipt token for that helper is accepted only during silent removal.
