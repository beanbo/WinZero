# Release rehearsal

The 1.1 source API was approved against v1.1.0-rc.3 on 2026-12-15. It adds five separately inventoried headers to the 1.0 contract. The 1.0, 1.1 and 1.2 release tracks admit x64 final builds and numbered RCs. The log viewer is an additional standalone example in 1.1. Validate the final tagged files under their own version, checksums and workflow run. The CI definition and the release-draft workflow have separate permissions. Workflow files alone do not configure a protected environment.

The 1.2.1 patch uses the 1.2 profile, the same approved header inventory and a separate version check for the patch number. Run the desktop.presentation test in both configurations. It compares the first window surface after a page change against the backing bitmap before queued child paints can hide stale pixels.

The 1.3.0 release keeps the 1.2 build profile and all 21 frozen 1.0/1.1 headers unchanged, adds three opt-in C++20 headers (`animation.h`, `interactive_list.h`, `inspector.h`) tracked in `tests/api-1.3.json` (24 public headers total) and ships the standalone `WinZeroStudio` demo alongside `WinZeroLogViewer`.

## Release profile for 1.2

Prepare LLVM 23.1.7 and Boost 1.88.0 with the explicit dependency script and verify their pinned archive digests. Build Release executables using clang-cl plus LLD with LLVM LTO. Separately run `./build.ps1 -Sdk` to produce the regular COFF SDK from the same commit, in `build/ClangSdk/Release`. Check the installed headers and static runtime with an external C++20 consumer. Verify the Boost license, test an offline client without Boost or LLVM and test the optional source fallback separately. Keep the 1.0 and 1.1 frozen inventories unchanged.

## Build and independent checks

1. Start from a reviewed commit and an empty output directory on Windows 11 x64. Record the full commit, toolset, SDK, display, session, architecture and build flags. Check VERSION against the proposed tag. The development suffix must never pass release admission.
2. Build Debug and Release. Run tests/verify.py for each and retain the output and PE inventory. Run the same tests under Ninja Multi-Config and Visual Studio when changing packaging. Compile all headers independently, including after Windows headers. Keep diagnostic instrumentation and normal Release metrics separate.
3. Install Release with CMake into a new SDK prefix. Run scripts/check-consumer.ps1 against a moved copy. Use the generated client's actual filename, including OUTPUT_NAME. Exercise both Desktop and Headless, and verify an opt-in Realtime profile independently.
4. Use a disposable interactive VM profile with a checkpoint, no personal data and a unique application ID. Build the installer fixture in tests/installer with CMAKE_PREFIX_PATH pointing at the installed SDK. Copy its Release executables, PreviousModule.dll, remove-installed.ps1 and content.txt to a new test directory. Run `python tests/installer/vm.py --isolated-profile <test-directory>` as an ordinary user. Never run this fixture against a real product. The injected exit 74 is confined to NewSetup in the test project.
5. Use a new empty profile for each clean run. The fixture checks the initial install, opt-in desktop shortcut, post-move readiness, shell shortcut, document refusal, failing startup, EXE rename, removal of an obsolete DLL, relaunch, four first-install and thirteen upgrade cut points, rollback, locked uninstall, retry and reinstall. At completion inspect the profile, registration and remaining files. The installed removal helper waits for its parent. Verify the final state even after a successful parent exit. Run `python tests/installer/slot_busy.py --isolated-profile <test-directory>` for transient and persistent staging locks. The installed removal case verifies final error delivery and a successful retry.
6. Rehearse the **actual** package separately. Preserve the previous user profile. Exercise manual update and recovery on the supported previous version. Verify all embedded and unpacked files by SHA-256. Run the two independent clients and a long interactive workload. Obtain the performance series on the designated physical machine.
7. For packaging, use a neutral build directory to avoid developer paths in MSVC libraries. Use `python scripts/package.py build/Clang/Release build/sdk dist --sha <full-commit>` with a new directory. Check for private identifiers, debug files, undeclared dependencies and missing notices. Verify the archive with `python scripts/check-package.py dist --tag <tag> --sha <full-commit> --manifest-hash <sha256>`. For public candidates add `--release`. Keep the unsigned/manual policy visible. If signing is introduced, sign nested binaries before embedding them and sign the installer before hashing.

## Approval and recovery

The Windows workflow on a trusted tag must have completed successfully. A branch run produces WinZero-x64-branch. Only WinZero-x64-tag from a tag push can supply the release draft. The tag and the branch may point to the same commit, so the two artifact names must differ. A reviewer must confirm the complete evidence matrix, API status and independent VM download. Protect the winzero-release environment, restrict tags and require human review. Keep repository write access out of PR jobs. See [GitHub's Actions security guidance](https://docs.github.com/en/actions/reference/security/secure-use).

The protected variable WINZERO_APPROVAL_SHA256 binds five reviewed strings joined with a slash in this order.

1. Exact tag
2. Complete commit ID
3. Successful Windows run ID
4. Lowercase SHA-256 of manifest.json
5. Lowercase SHA-256 of the reviewed evidence

Hash the UTF-8 bytes with no trailing newline. Dispatch the draft workflow on that tag only. An absent approval, failed run, unrelated tag or changed file must stop the draft. The workflow reuses exact bytes, downloads its draft and rechecks the manifest. Publication remains manual after a fresh installation of the retrieved draft and final approval. After publication, download once more through the public channel, repeat the hashes and verify both an upgrade and a fresh launch. Do not silently overwrite an existing version. Withdraw the offer, document recovery and move to a new version if a defect is found.


## Opt-in night cases

Standard builds compile the standalone soak and shell tests without adding long or input-driving tasks to the normal test list. A fresh build directory is recommended.

- Run the soak binary with argument 3600 for a full hour in one process. It reports CSV rows every 30 seconds. Verify the last time, command count, progress, cancellations, handles, GDI objects, resident cache and exit status. The CMake option WINZERO_TEST_SOAK adds the same case to CTest.
- Use WINZERO_TEST_SHELL only on an available Windows desktop. The shell test uses a real test icon, a duplicate hotkey, 100 resizes, synthetic DPI changes, file drops and capture loss. The language case sends the configured shortcut to the focused test window, checks the character and restores the original layout. It assumes two layouts. A separate Alt+Shift test is available for the VM.
- WINZERO_REALTIME with WINZERO_TEST_SHELL also builds the GPU device scenario. The test owns both windows. It checks an unavailable backend, capture loss on a focus change, minimize and restore, 100 resize and input cycles, and resource recreation. It can click its own unobstructed client area if Windows declines foreground activation. The input latency is measured from an injected SDL event to submission. In the follow-up preview the same test reads back every numeric beacon label from a GPU target at all three scene sizes. It injects an SDL pre-edit event and checks UTF-16 input through the test window. Run the separate Windows IME test for actual composition.
- Run dialog_scenario with --isolated-profile in an empty directory on the VM. It tests cancellation and selection in three shell dialogs. A successful selection can enter the test account's Recent Items.
- For the architecture negative test, pass the absolute path of a test-only x86 build of tests/plugin.cpp to the x64 desktop test. The requested module must be rejected before lookup.
- The allocation probe counts C++ allocation requests during 10,000 warmed ticks with 1, 2 and 8 workers. OS thread-pool internals are outside this counter. The slow-read test inserts a five-second delay immediately before the file read and checks a live input message and an independent loopback HTTP request within that interval.


## Additional acceptance cases

- Run `python tests/package_negative.py dist <source-commit>` against the exact package directory. The test only changes temporary copies. Verify the release track separately with `scripts/check-package.py --release` and the expected tag, commit and reviewed manifest hash.
- Run `first_use.exe` from the build directory with `sample.dll` present. Each process separately reports two measurements per operation. The HTTP rows report start and stop times. Do not mix these with frame zero timings.
- On the reference display, run `scroll.exe --large` for pixel comparisons. Run `scroll.exe --display` separately for 1,000 visible frames per scale. The latter requires an available 3440 × 1440 desktop and writes application CPU times, intervals after DwmFlush and the change in DWM refresh count. Record other CPU and GPU load. A gap in submissions does not establish a hardware display fault.
- In a disposable Hyper-V profile with no open shell windows, `tray_recovery.exe --isolated-profile` requests a graceful restart of the registered shell through [Restart Manager](https://learn.microsoft.com/en-us/windows/win32/api/restartmanager/nf-restartmanager-rmshutdown). It refuses unregistered or unrelated restart targets. It checks the new shell process, TaskbarCreated broadcast and icon rectangle. Keep this out of normal CTest.
- The [IME test](../tests/ime_scenario.cpp) requires a Japanese input profile already enabled in the VM. It runs with `--isolated-profile`, selects the Japanese service, checks an actual committed hiragana character and restores the previous language. The application preserves the input context automatically for available East Asian layouts. See [ImmDisableIME](https://learn.microsoft.com/en-us/windows/win32/api/imm/nf-imm-immdisableime) and [input profile activation](https://learn.microsoft.com/en-us/windows/win32/api/msctf/nf-msctf-itfinputprocessorprofilemgr-activateprofile).
- For Narrator, run `python tests/screen_reader.py --isolated-profile` inside the test VM with the Release executables in `bin` and Narrator initially off. The test validates focus rectangles on three distinct controls. Speech evaluation requires audio hardware.
- `firewall.exe --inspect` compares local rule status on STA and MTA threads. It uses a temporary loopback listener. It does not create rules or claim connectivity from another machine. `release_channel.exe --live` reads the public channels without launching installers.
- For `tests/installer/migrate.py --isolated-profile <directory>`, place the reviewed 0.1.0 EXE and Setup in the test directory as `previous.exe` and `previous-setup.exe`. Supply the new files as `updated.exe` and `updated-setup.exe`, along with `migrate-v01.ps1`. Use an empty disposable profile. The test verifies both the original and the edited settings after recovery.
