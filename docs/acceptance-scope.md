# Test and release scope

The primary build target is MSVC 2022 on Windows 11 x64. The development kit supports offline builds from an installed SDK, direct source checkout and an explicitly pinned Git source. The build directory and architecture are part of the evidence. Results for one configuration never imply results for another.

The desktop examples exercise native painting, input, notifications and worker startup. The independent computational test checks 10,000 simulation steps against one-, two- and eight-worker runs, including the first divergent command, retained snapshot leases and bounded scratch storage. The sparse-file test reads the final 64 KiB of an 8 GiB logical file.

The normal CTest profile never installs an application or edits the account's real autostart entries. The isolated registry test redirects the process's predefined HKCU key to a newly owned test subtree. HTTP and WebSocket fixtures bind IPv4 loopback on a port selected by Windows. The installer fixture requires a separate private VM run.

The [RC3 report](acceptance-1.0.0-rc.3.ru.md) and [baseline](../bench/baseline-v1.0.json) identify the exact x64 kit and its measurements. The [Minimal retest](minimal-startup-2026-12-13.ru.md) records the earlier decision about startup budgets. The local RC3 checks include two independent clients, an hour of continuous workload and 20 GPU trials. A later source-only preview adds numeric labels. Its measurements are recorded separately.

The 1.0 source API was approved on 2026-12-14 for single-monitor Windows 11 x64. Mixed-DPI operation remains experimental. Spoken accessibility output and the exact downloaded release assets require separate checks. The development kit does not publish tags, deploy updates or change third-party production applications.
