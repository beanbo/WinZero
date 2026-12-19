# Change log

## 1.3.0 — Smooth animations, interactive virtual lists and performance inspector

- Add three opt-in C++20 headers inventoried in `tests/api-1.3.json`, keeping the 21 frozen 1.0 and 1.1 public headers unchanged and preserving the single-transfer frame path from 1.2.1.
- `winzero/animation.h`: monotonic transitions for numbers, positions, colors and opacity with retargeting, reversal, cancellation, stall fast-forward, DPI snapping, reduced-motion support, `TabTransition`, `SmoothScroll` (direct fractional touchpad deltas without double smoothing) and an idle-free `AnimationDriver`.
- `winzero/interactive_list.h`: virtualized interactive lists supporting 1,000,000+ rows with fixed or variable heights, bounded overscan reads and LRU text cache, stable-ID selection and focus retention across mutations, stale-action blocking, wheel/touchpad/scrollbar/keyboard navigation and visible-only UI Automation peers.
- `winzero/inspector.h`: toggleable `F12` / `Ctrl+Shift+I` performance overlay with frame graph, CPU p50/p95/p99, separate display/DWM timing, phase breakdown, dirty/hit overlays, pause, slowest-frame selection and metadata-only JSON trace export. Disabled diagnostics perform only a single relaxed atomic check.
- Add the standalone `WinZeroStudio` interactive demo covering animations, a 1,000,000-row list and an HPControl-style test stand. Rebuild applications that statically link WinZero to pick up the new components.

## 1.2.1 — Consistent desktop frames

- Fix a visible mix of old and new buttons during page changes and scrolling. A single bitmap transfer now covers the entire canvas, including the areas occupied by accessible controls.
- Move the native accessibility controls together. Rows that remain visible keep their control identity when another row enters or leaves the viewport.
- Keep keyboard navigation, native text fields and the C++20 public API. Rebuild applications that link WinZero statically to pick up the fix.

## 1.2.0 — C++23 implementation and responsive document processing

- Keep the 21 C++20 public headers and ship ordinary COFF libraries separately from the Clang LTO application build.
- Index complete UTF-8 lines in the read buffer, retain split lines, and report distinct read, cancellation and encoding failures.
- Use the completed index when measuring repeated search and verify the first displayed match. Historical 1.1 timings include a second indexing pass.
- Reuse horizontal sample coordinates when scaling BGRA images. Check visible IDs with optional Boost.Unordered or a sorted vector.
- Release superseded worker captures outside the queue lock and clean up interrupted manual downloads.

## 1.1.0 — Log Viewer and large documents

- Open UTF-8 logs and scroll through the first page while the index builds. Filter with Ctrl+F, reverse the order with F4 and retain the original line ID across both operations.
- Add optional virtual tables, retained painting, cancellable block reads, typed file-open requests and a reusable image decoder. Existing 1.0 client sources keep their public headers.
- Restore the complete index after clearing an early search. Keep thumbnails visible after scrolling, filtering and sorting.
- Fix the lifetime of hash objects used for SHA-1 and SHA-256. Rebuild applications that statically link the earlier base library.
- Compare saved benchmark reports and check the first visible row and first scroll independently of window creation.

Windows 11 x64, MSVC 2022 and one monitor remain the supported configuration. Realtime remains in Preview. Installation is manual. Check SHA256SUMS before using the unsigned files.

## 1.0.0 — Windows 11 x64

- The WinZero SDK supports the C++20 source API with MSVC 2022 and the static CRT. It includes base, Desktop, Headless, tray, images, settings, updater, local networking and a per-user installer with rollback.
- Use the SDK ZIP for development or the standalone examples to try WinZero. Setup installs Showcase for the current user. See the migration guide before upgrading a 0.1.0 installation.
- Executables are unsigned. Install updates manually after checking the matching SHA-256 entry in SHA256SUMS.
- Support covers one monitor. Mixed-DPI transitions are experimental. Realtime remains a preview, Inno is an example and ARM64 has compile-only evidence.
- The package check compares the installed headers to the approved 1.0 source API independently of the supplied manifest.

- Draw five-digit object IDs in the existing marker batch. Verify the glyphs by reading the GPU image at three scene sizes. Exercise SDL composition events, committed Unicode input and text-input shutdown.
- Compare warm 64 KiB reads and mapped views of an 8 GiB sparse file. Report the average of both middle observations for the scheduler median.

## 1.0.0-rc.3 — release candidate

- Register the Showcase notification icon concurrently with the local server and editor after the first frame. Keep an independent icon handle across DPI changes. Readiness still requires a working tray, editor, server and preview.
- Exercise immediate exit, exit while the native edit opens and hide/restore/exit with a real tray icon in separate processes.

## 1.0.0-rc.2 — superseded local candidate

- Embed the full application version and numeric Windows version in Headless and Realtime executables. Carry the candidate suffix into the dialogs example.
- Check every packaged Windows executable for the expected version strings, original file name and numeric version. Detect a missing or stale version before reviewing the release.

## 1.0.0-rc.1 — superseded local candidate

- Expose Canvas actions, toggles and single-selection tabs through native accessibility providers after the first frame. Preserve the system IME for East Asian input and follow Windows high-contrast colors.
- Add a verified recovery path for single-file 0.1.0 installations. Keep both versions of the settings when rolling back.
- Support an opt-in desktop shortcut, a second readiness check at the installed path, bounded staging retries and a completion signal for the per-user uninstaller.
- Distinguish an empty GitHub release channel from a failed request. Keep automatic execution off. Check local firewall policy without modifying it.
- Track the actual thread suspension count and retain any extra wait in the benchmark. Include the public header inventory in the package manifest.

## 1.0.0-dev.5 — development snapshot

- Interrupt HTTP and WebSocket input waits when the server stops. An idle client could previously hold up window shutdown.
- Keep the remote end open in five shutdown tests, including a stop requested from a callback and a subsequent restart.

## 1.0.0-dev.4 — superseded development snapshot

- Reclaim completed Windows worker handles between bursts of work.
- Check settings migration in memory before switching installation slots. Preserve the last working rollback copy until the new package passes its probe.
- Commit registration values together. Recover on failed relaunch and decline removal when a required file is locked.
- Add a single-process endurance test, delayed-read and virtual-list checks, keyboard and tray scenarios and an allocator counter.
- Add a non-activating SDL3 measurement mode and an independent PresentMon collection tool.

## 1.0.0-dev.3 — development snapshot

- Introduced independent base, Desktop and Headless consumers, a relocatable CMake package and a separate SDL3 Preview.
- Added strict build checks, CTest manifests, paired startup measurements, PE audits and negative controls.
- Bounded UI and network queues, owned worker lifetimes and made the LAN example local by default.
- Added transactional file writes, INI v2 migration and explicit autostart results.
- Corrected Canvas coverage, image compositing, clipping and layout reuse. Added native controls, plugin leases and an image-preview cache.
- Added SemVer-aware manual update checks and journaled per-user setup with two installation slots.
- Automatic update execution is disabled. See [limitations](docs/limits.md) and [migration](docs/migration.md).

## 0.1.0

Original Desktop kit and five opt-in modules at 78f0994.
