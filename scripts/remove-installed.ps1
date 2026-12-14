# Synchronous per-user removal. Use the SHA-256 from the reviewed package.
# Only this process creates the result handles. No user-supplied path reaches the helper.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z][A-Za-z0-9_.-]*$')][string]$AppId,
    [Parameter(Mandatory)][ValidatePattern('^[A-Fa-f0-9]{64}$')][string]$SetupSha256
)
$ErrorActionPreference='Stop'
if ($AppId.EndsWith('.') -or $AppId.Contains([char]10)) {throw 'Invalid application ID'}
$parent=Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'Programs'
$root=Join-Path $parent $AppId
$key="HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$AppId"
$record=Get-ItemProperty -LiteralPath $key
if ($record.WinZeroOwner -cne $AppId -or $record.InstallLocation -ne $root){throw 'Unexpected installation owner'}
function Confirm-LocalItem([string]$Path,[bool]$Directory) {
    $file=Get-Item -LiteralPath $Path -Force
    if ($file.PSIsContainer -ne $Directory -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)){
        throw 'Unexpected installation path'
    }
}
Confirm-LocalItem $parent $true
Confirm-LocalItem $root $true
$current=Join-Path $root '.wz-current'
Confirm-LocalItem $current $false
$slot=[IO.File]::ReadAllText($current)
if ($slot -cnotin @('A','B')){throw 'Wrong active slot'}
$dir=Join-Path $root ".wz-$slot"
Confirm-LocalItem $dir $true
$exe=Join-Path $dir 'Uninstall.exe'
Confirm-LocalItem $exe $false
if ($record.QuietUninstallString -ne ('"'+$exe+'" /uninstall /S')){throw 'Unexpected registration'}
$nonce=[guid]::NewGuid().ToString('N')
$done=[Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,"Local\WinZero.Removed.$nonce")
$incomplete=[Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,"Local\WinZero.Incomplete.$nonce")
$process=$null
try {
    $lock=[IO.File]::Open($exe,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try {
        if ((Get-FileHash -InputStream $lock -Algorithm SHA256).Hash -ne $SetupSha256){throw 'Uninstaller checksum mismatch'}
        $start=[Diagnostics.ProcessStartInfo]::new($exe,"/uninstall /S /receipt=$nonce")
        $start.WorkingDirectory=[Environment]::GetFolderPath('System')
        $start.UseShellExecute=$false
        $start.CreateNoWindow=$true
        $process=[Diagnostics.Process]::Start($start)
    } finally {$lock.Dispose()}
    if (!$process.WaitForExit(60000)){throw 'Uninstaller timeout. Check the active installation before retrying.'}
    if ($process.ExitCode -ne 0){throw "Uninstall request failed with code $($process.ExitCode)"}
    $result=[Threading.WaitHandle]::WaitAny([Threading.WaitHandle[]]@($done,$incomplete),45000)
    if ($result -eq 1){throw 'Final cleanup failed. Resolve file locks and retry removal.'}
    if ($result -ne 0){throw 'Final cleanup unconfirmed'}
    if ((Test-Path -LiteralPath $exe) -or (Test-Path -LiteralPath $current) -or
        ((Test-Path -LiteralPath $key) -and (Get-ItemProperty -LiteralPath $key).WinZeroOwner)){
        throw 'Removal receipt received but installation is still present'
    }
    "Removed $AppId and confirmed final cleanup"
} finally {
    if($process){$process.Dispose()}
    $done.Dispose()
    $incomplete.Dispose()
}
