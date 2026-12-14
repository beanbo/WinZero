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
