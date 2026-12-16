# Moving from 1.0 or 1.1 to 1.2

1. Keep the existing public headers, target names and application language standard. Rebuild your program with the matching x64 MSVC STL 14.44 and static CRT. Use separate Debug and Release SDK prefixes. A binary interface between arbitrary toolsets is outside the compatibility guarantee.
2. With the installed package, use `find_package(WinZero CONFIG REQUIRED)`. MSVC 2022 clients can stay on `/std:c++20`. The installed libraries contain regular COFF objects. LLVM and Boost are build inputs for the kit. They are unnecessary for client compilation. The standalone 1.2 Log Viewer example itself uses C++23.
3. For `add_subdirectory` or a pinned FetchContent commit, use a C++23 capable compiler. The WinZero directory selects `/clang:-std=c++23` or `/std:c++23preview` on MSVC 14.44. The parent project keeps its own language standard. A source build with no Boost root uses the standard container path. No dependency is downloaded by CMake.
4. For release builds, run `./build.ps1 -Config Release` and `./build.ps1 -Config Release -Sdk`. Install from `build/ClangSdk/Release`. LLVM LTO objects in `build/Clang/Release` require LLD. For an older 1.1 SDK compiled with MSVC /GL, link ordinary clang-cl objects with the matching Microsoft link.exe /LTCG.
5. Upgrade manually after checking SHA-256. Keep a working previous version and the user profile until the new version has passed the startup check. The installer cannot automatically run a downloaded update.

# Moving a 0.1 client to the development SDK

1. Keep winzero_add_app and the winzero/winzero.h include. Remove global runtime-library rewrites. The bootstrap now configures only WinZero targets. Rebuild all static clients with matching MSVC libraries. A binary mixing layouts from different builds is unsupported.
2. Keep the original --bench workflow for frame-only checks. Use the new harness with --legacy for an old executable. Add explicit readiness and an observable action for phase two. Use GetUiSender before handing work to another component.
3. Use CanMigrateForApp inside the installation probe. Load old settings before saving. Keep the old file for rollback. The legacy flat INI reader understands the historical separator. Writing the new format is explicit through Save. Use ChangeAutostart and inspect both success and enabled. A failed parse must not trigger a write of defaults.
4. An application that hides on close must check IsQuitRequested to distinguish explicit exit. Stop accepting worker results before releasing shared state. Decode version-4 tray messages and handle TaskbarCreated.
5. Give each product a stable application ID. Old installations without ownership metadata are rejected. Use the explicit procedure below for supported 0.1.0 installations. An older version may not understand INI v2. The SDK cannot reverse an arbitrary application's data migration.
6. Replace implicit LAN publication with a user-controlled scope. Provide an authorization predicate for writes. Remove dependencies on wildcard CORS and automatic rule creation. An existing updater using keyword matching should instead name the product and channel. Use the manual review flow.

The old Minimal and Showcase sources at 78f0994 were built through both consumption modes. The frozen client build file is [tests/compat.cmake](../tests/compat.cmake). No third-party application's production checkout needs to change to reproduce this exercise.


## Verified 0.1.0 installation

Use `scripts/migrate-v01.ps1` only with the original single-EXE layout, its matching Start menu shortcut, the same AppId and the original settings.ini profile. Close the app and disable its own legacy startup entry first. Run as the installing user without elevation. Obtain the old EXE and old Setup hashes from trusted copies and the new Setup hash from the reviewed package. Keep the new Setup outside the installation. Do not copy hash values from an unknown installation.

```powershell
$parameters = @{
    AppId = 'WinZeroShowcase'
    PreviousExeSha256 = $reviewedOldExeHash
    PreviousSetupSha256 = $reviewedOldSetupHash
    Setup = $newSetupPath
    SetupSha256 = $reviewedNewSetupHash
}
./scripts/migrate-v01.ps1 @parameters
```

The script checks file identity, shortcut target, registry values and the absence of a competing installation. It preserves an independent copy in `%LOCALAPPDATA%\<AppId>\WinZero-Migration-0.1.0`. Keep this folder private. It contains program files, the previous settings if present and the data required to recover registration. Keep it until the upgrade has been accepted. A second migration refuses to overwrite a backup.

To recover this specific migration, use `./scripts/migrate-v01.ps1 @parameters -Restore` with the same trusted hashes and Setup. If the newer profile changed, the script retains it alongside the backup as `after-<id>.ini`. Restore does not merge incompatible formats. It refuses to remove a different managed build. For an ordinary managed update between compatible formats, use the matching Setup with `/rollback /S`. Review a prior backup before attempting any subsequent migration.

## Confirmed removal

A caller outside the installation can run the trusted Setup with `/uninstall /S`. For installed self-removal use `./scripts/remove-installed.ps1 -AppId WinZeroShowcase -SetupSha256 $reviewedNewSetupHash`. This command checks the registered target and hash, starts the matching uninstaller, waits for its helper and verifies removal of the slot pointer, uninstaller and owned registration. A failed or timed-out confirmation is an error. Resolve any lock and retry. Never remove the profile to resolve an installer problem.
