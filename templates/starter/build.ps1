param(
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release',
    [string]$WinZeroDir = 'C:\Main\Projects\WinZero',
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$env:VSLANG = '1033'
Set-Location $PSScriptRoot

$msvc = Join-Path $WinZeroDir 'tools\msvc.cmd'
if (-not (Test-Path $msvc)) {
    throw "msvc.cmd not found at $msvc — pass -WinZeroDir <path-to-WinZero>"
}

$build = "build\$Config"
if ($Clean -and (Test-Path $build)) { Remove-Item $build -Recurse -Force }

$extraArgs = @()
if (Test-Path (Join-Path $WinZeroDir 'CMakeLists.txt')) {
    $extraArgs += "-DWINZERO_DIR=$WinZeroDir"
}

& $msvc cmake -S . -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Config" @extraArgs
if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed' }
& $msvc cmake --build $build
if ($LASTEXITCODE -ne 0) { throw 'build failed' }

Get-ChildItem $build -Filter '*.exe' | ForEach-Object {
    Write-Host ("Built {0} ({1:N1} KB / {2} bytes)" -f $_.Name, ($_.Length / 1KB), $_.Length)
}
