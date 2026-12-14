# WinZero development decisions

The 1.0 source contract was approved on 2026-12-14 for C++20 on Windows 11 x64 with MSVC 2022.
It includes base, Desktop, Headless, tray, images, settings, updater, net_lan, the CMake SDK,
generator, lazy DLL interface and the per-user Setup. Install updates manually after checking
the published hashes. Executable downloads are never launched automatically. ARM64 and the
Inno example carry no runtime support commitment in this release.
The supported desktop configuration has one monitor. Multi-monitor operation,
transitions between different DPIs and display removal are experimental in 1.0.
Base contains no window types. Desktop retains the core entry points. Headless consumes
base directly. Realtime and experimental adapters are preview only. A plugin owns all
objects it allocates. The C boundary is explicitly versioned.

Minimal has a 286720 byte cap. Showcase retains all five modules and a 532480 byte cap.
Treat each extra import and first call separately. No background service starts before
the first visible frame. Hidden startup has a separate readiness event.

Treat LAN input, update feeds, archive contents and existing installations as untrusted.
Default to loopback, deny unsolicited mutation, retain the previous complete data on
failure and require manual installation. A digest alone never authorizes execution.
Publisher identity, signing, key rotation and revocation remain release decisions.

Preview, ARM64 hardware support, real consumer adoption and public release require
recorded evidence. Do not infer them from an x64 unit test or a tag.

## Per-user update

Stage into an isolated slot and verify the whole file set and hidden launch probe. Keep the existing rollback slot until that check succeeds. Register the product through a [Windows registry transaction](https://learn.microsoft.com/en-us/windows/win32/api/winreg/nf-winreg-regcreatekeytransactedw). The file switch, shortcuts and startup command are covered by a separate recovery journal. Reopening the installer after interruption recovers the last committed version. A failed process creation for an explicit relaunch restores the previous pointer and registration. Check for locked files before cleanup. An installed helper keeps the per-product mutex open while removing the final files.

## Candidate boundaries

The proposed 1.0 source surface and cancellation contracts are listed in [API](api.md). A change in that surface after candidate review needs a compatibility decision, a new candidate and new measurements. Realtime remains an optional Preview. Inno is a template example. The supported Windows 11 x64 Setup uses the same slot ownership model for both the Start menu and an optional desktop shortcut. It verifies the staged program again in its destination directory. A short lock may defer promotion by up to two seconds. A persistent lock aborts activation.

The release manifest lists the installed public header hashes and static libraries. Distribution is manual. Check the trusted tag and all approval inputs before any public draft. A local kit does not prove that the repository environment has been protected.

Showcase registers its notification icon on a worker after the first visible frame. It keeps a copy of the icon until the worker has joined and the tray entry is gone. The UI reads the worker-owned tray only after the completion flag is published. An early request to hide waits for registration. A failed registration brings the window to the foreground. Setup readiness is independent of these services and never starts them.
