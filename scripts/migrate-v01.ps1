# Explicit bridge for the single-EXE v0.1.0 layout. Supply hashes from
# independently verified builds, never from an unknown installation.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z][A-Za-z0-9_.-]*$')][string]$AppId,
    [Parameter(Mandatory)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$PreviousExeSha256,
    [Parameter(Mandatory)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$PreviousSetupSha256,
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$SetupSha256,
    [switch]$Restore
)
$ErrorActionPreference='Stop'
if ($AppId.EndsWith('.') -or $AppId.Contains([char]10)) {throw 'Invalid application ID'}
if ([Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)){throw 'Use the non-elevated owner account'}
$local=[Environment]::GetFolderPath('LocalApplicationData')
$parent=Join-Path $local 'Programs'
$root=Join-Path $parent $AppId
$profileDir=Join-Path $local $AppId
$profileFile=Join-Path $profileDir 'settings.ini'
$backup=Join-Path $profileDir 'WinZero-Migration-0.1.0'
$recordFile=Join-Path $backup 'migration.json'
$oldApp=Join-Path $root "$AppId.exe"
$oldSetup=Join-Path $root "$AppId-Setup.exe"
$shortcut=Join-Path ([Environment]::GetFolderPath('Programs')) "$AppId.lnk"
$uninstall="Software\Microsoft\Windows\CurrentVersion\Uninstall\$AppId"
$registry=[Microsoft.Win32.Registry]::CurrentUser
$setupFile=(Get-Item -LiteralPath $Setup).FullName
$fixed=[ordered]@{
    DisplayName=$AppId
    DisplayVersion='0.1.0'
    InstallLocation=$root
    DisplayIcon=$oldApp
    UninstallString=('"'+$oldSetup+'" /uninstall')
    QuietUninstallString=('"'+$oldSetup+'" /uninstall /S')
}
function Confirm-Item([string]$Path,[bool]$Directory) {
    $file=Get-Item -LiteralPath $Path -Force
    if ($file.PSIsContainer -ne $Directory -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)){
        throw 'Unexpected item or reparse point'
    }
}
function Get-VerifiedHash([string]$Path) {
    Confirm-Item $Path $false
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}
function Confirm-Hash([string]$Path,[string]$Expected) {
    if (!$Expected -or (Get-VerifiedHash $Path) -ne $Expected){throw 'Checksum mismatch'}
}
function Copy-Verified([string]$From,[string]$To,[string]$Hash) {
    Confirm-Hash $From $Hash
    [IO.File]::Copy($From,$To,$false)
    Confirm-Hash $To $Hash
}
function Confirm-Shortcut([string]$Path) {
    Confirm-Item $Path $false
    $shell=New-Object -ComObject WScript.Shell
    $link=$shell.CreateShortcut($Path)
    if ($link.TargetPath -ne $oldApp -or $link.Arguments){throw 'Foreign shortcut'}
}
function Read-Registration {
    $values=[ordered]@{}
    $key=$registry.OpenSubKey($uninstall)
    if (!$key){return $null}
    try {
        if ($key.SubKeyCount){throw 'Registration has unrelated subkeys'}
        foreach ($field in $key.GetValueNames()) {
            if ($field -in @('EstimatedSize','NoModify','NoRepair') -and $key.GetValueKind($field) -eq [Microsoft.Win32.RegistryValueKind]::DWord){
                $values[$field]=$key.GetValue($field)
                continue
            }
            if ($field -notin @($fixed.Keys) -and $field -notin @('Publisher','URLInfoAbout')){
                throw 'Unrecognized registration field'
            }
            if ($key.GetValueKind($field) -ne [Microsoft.Win32.RegistryValueKind]::String){throw 'Unexpected registration type'}
            $values[$field]=$key.GetValue($field)
        }
        foreach ($field in $fixed.Keys) {
            if ($values[$field] -ne $fixed[$field]){throw 'Wrong legacy identity'}
        }
        return $values
    } finally {$key.Close()}
}
function Invoke-VerifiedSetup([string]$Arguments) {
    $lock=[IO.File]::Open($setupFile,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try {
        if ((Get-FileHash -InputStream $lock -Algorithm SHA256).Hash -ne $SetupSha256){throw 'Setup changed'}
        $info=[Diagnostics.ProcessStartInfo]::new($setupFile,$Arguments)
        $info.UseShellExecute=$false
        $info.CreateNoWindow=$true
        $info.WorkingDirectory=[Environment]::GetFolderPath('System')
        $nonce=[guid]::NewGuid().ToString('N')
        $info.EnvironmentVariables['WINZERO_MIGRATION']=$nonce
        $request=[Threading.EventWaitHandle]::new($true,[Threading.EventResetMode]::ManualReset,"Local\WinZero.Migration.$AppId.$nonce")
        $process=[Diagnostics.Process]::Start($info)
    } finally {$lock.Dispose()}
    try {
        if (!$process.WaitForExit(90000)){throw 'Setup still running. Wait for it before recovery.'}
        if ($process.ExitCode -ne 0){throw "Setup returned $($process.ExitCode)"}
    } finally {$process.Dispose();$request.Dispose()}
}
function Confirm-Idle {
    foreach ($process in Get-Process -Name $AppId -ErrorAction SilentlyContinue) {
        if (!$process.Path -or $process.Path.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase)){
            throw 'Close the previous or current application first'
        }
    }
    $run=$registry.OpenSubKey('Software\Microsoft\Windows\CurrentVersion\Run')
    if ($run) {
        try {
            if ($run.GetValueNames() -contains $AppId){throw 'Disable the old startup entry in the application first'}
        } finally {$run.Close()}
    }
}
function Restore-Previous {
    Confirm-Item $backup $true
    Confirm-Item $recordFile $false
    $record=Get-Content -LiteralPath $recordFile -Raw -Encoding UTF8|ConvertFrom-Json
    if ($record.AppId -cne $AppId -or $record.setup -ne $SetupSha256){throw 'Wrong recovery record'}
    Confirm-Hash "$backup\application.exe" $PreviousExeSha256
    Confirm-Hash "$backup\previous-setup.exe" $PreviousSetupSha256
    Confirm-Hash "$backup\shortcut.lnk" $record.link
    Confirm-Shortcut "$backup\shortcut.lnk"
    if ($record.settings){Confirm-Hash "$backup\settings.ini" $record.settings}
    if (Test-Path -LiteralPath $oldApp){Confirm-Hash $oldApp $PreviousExeSha256}
    if (Test-Path -LiteralPath $oldSetup){Confirm-Hash $oldSetup $PreviousSetupSha256}
    if (Test-Path -LiteralPath $profileFile){Confirm-Item $profileFile $false}
    $installed=$registry.OpenSubKey($uninstall)
    if ($installed) {
        try {
            $managed=$installed.GetValue('WinZeroOwner') -ceq $AppId
            if ($managed -and $installed.GetValue('InstallLocation') -ne $root){throw 'Unexpected recovery root'}
        } finally {$installed.Close()}
        if ($managed) {
            Confirm-Item $root $true
            $pointer=Join-Path $root '.wz-current'
            Confirm-Item $pointer $false
            $slot=[IO.File]::ReadAllText($pointer)
            if ($slot -cnotin @('A','B')){throw 'Unexpected slot'}
            Confirm-Item "$root\.wz-$slot" $true
            Confirm-Hash "$root\.wz-$slot\Uninstall.exe" $SetupSha256
            Invoke-VerifiedSetup '/uninstall /S'
        } else {
            $null=Read-Registration
        }
    }
    if (!(Test-Path -LiteralPath $root)){[void][IO.Directory]::CreateDirectory($root)}
    Confirm-Item $root $true
    if (Test-Path -LiteralPath "$root\.wz-current"){throw 'Active slot prevents recovery'}
    foreach ($item in @(@("$backup\application.exe",$oldApp,$PreviousExeSha256),
                        @("$backup\previous-setup.exe",$oldSetup,$PreviousSetupSha256),
                        @("$backup\shortcut.lnk",$shortcut,$record.link))) {
        if (Test-Path -LiteralPath $item[1]){Confirm-Hash $item[1] $item[2]}
        else {Copy-Verified $item[0] $item[1] $item[2]}
    }
    # Never discard changes made after the upgrade, even if the old profile
    # originally did not exist.
    if (Test-Path -LiteralPath $profileFile) {
        $hash=Get-VerifiedHash $profileFile
        if ($hash -ne $record.settings) {
            $later=Join-Path $backup ('after-'+[guid]::NewGuid().ToString('N')+'.ini')
            [IO.File]::Move($profileFile,$later)
            Confirm-Hash $later $hash
        }
    }
    if ($record.settings -and !(Test-Path -LiteralPath $profileFile)){
        Copy-Verified "$backup\settings.ini" $profileFile $record.settings
    }
    if (!(Read-Registration)){
        $key=$registry.CreateSubKey($uninstall)
        try {
            foreach ($field in $fixed.Keys){$key.SetValue($field,$fixed[$field])}
            foreach ($field in 'EstimatedSize','NoModify','NoRepair'){
                if ($null -ne $record.$field){$key.SetValue($field,[int]$record.$field,[Microsoft.Win32.RegistryValueKind]::DWord)}
            }
            foreach ($field in 'Publisher','URLInfoAbout'){
                if ($null -ne $record.$field){$key.SetValue($field,[string]$record.$field)}
            }
        } finally {$key.Close()}
    }
    $null=Read-Registration
    "Restored verified $AppId 0.1.0 and retained the recovery folder"
}
Confirm-Item $parent $true
if (Test-Path -LiteralPath $profileDir){Confirm-Item $profileDir $true}
if (Test-Path -LiteralPath $root){Confirm-Item $root $true}
Confirm-Hash $setupFile $SetupSha256
if ($setupFile.StartsWith($root+'\',[StringComparison]::OrdinalIgnoreCase) -or
    [Diagnostics.FileVersionInfo]::GetVersionInfo($setupFile).InternalName -cne $AppId){throw 'Expected external matching Setup'}
$mutex=[Threading.Mutex]::new($false,"Local\WinZero.Legacy.$AppId")
if (!$mutex.WaitOne(0)){throw 'Migration already active'}
try {
    $inUse=$null
    if ([Threading.Mutex]::TryOpenExisting("Local\WinZero.Install.$AppId",[ref]$inUse)){
        $inUse.Dispose()
        throw 'Installation already active'
    }
    Confirm-Idle
    if ($Restore){Restore-Previous;return}
    if (Test-Path -LiteralPath $backup){throw 'Previous recovery folder exists. Review it before another migration.'}
    $reg=Read-Registration
    if (!$reg){throw 'No legacy registration'}
    Confirm-Hash $oldApp $PreviousExeSha256
    Confirm-Hash $oldSetup $PreviousSetupSha256
    Confirm-Shortcut $shortcut
    if (@(Get-ChildItem -LiteralPath $root -Force -Filter '.wz-*').Count){throw 'Install journal already present'}
    $record=[ordered]@{AppId=$AppId;setup=$SetupSha256;link=(Get-VerifiedHash $shortcut)
        settings=$null;Publisher=$reg.Publisher;URLInfoAbout=$reg.URLInfoAbout;EstimatedSize=$reg.EstimatedSize;NoModify=$reg.NoModify;NoRepair=$reg.NoRepair}
    if (Test-Path -LiteralPath $profileFile){$record.settings=Get-VerifiedHash $profileFile}
    [void](New-Item -ItemType Directory -Path $backup)
    Confirm-Item $backup $true
    Copy-Verified $oldApp "$backup\application.exe" $PreviousExeSha256
    Copy-Verified $oldSetup "$backup\previous-setup.exe" $PreviousSetupSha256
    Copy-Verified $shortcut "$backup\shortcut.lnk" $record.link
    if ($record.settings){Copy-Verified $profileFile "$backup\settings.ini" $record.settings}
    [IO.File]::WriteAllText($recordFile,($record|ConvertTo-Json),[Text.UTF8Encoding]::new($false))
    $null=Read-Registration
    Confirm-Idle
    try {
        foreach ($item in @(@($oldApp,$PreviousExeSha256),@($oldSetup,$PreviousSetupSha256),@($shortcut,$record.link))){
            Confirm-Hash $item[0] $item[1]
            Remove-Item -LiteralPath $item[0] -ErrorAction Stop
        }
        $null=Read-Registration
        $registry.DeleteSubKey($uninstall)
        Invoke-VerifiedSetup '/S'
        if (!(Test-Path -LiteralPath "$root\.wz-current")){throw 'No active installation after migration'}
        if ($record.settings){Confirm-Hash $profileFile $record.settings}
        "Migrated $AppId. Keep the recovery folder until the new version is accepted."
    } catch {
        if ($_.Exception.Message -notlike 'Setup still running*'){Restore-Previous}
        throw
    }
} finally {
    $mutex.ReleaseMutex()
    $mutex.Dispose()
}
