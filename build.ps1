# Builds WinZero libraries, minimal template, showcase app, and self-extracting setup
param(
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release',
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$env:VSLANG = '1033'
Set-Location $PSScriptRoot
$msvc = Join-Path $PSScriptRoot 'tools\msvc.cmd'
$build = "build\$Config"
if ($Clean -and (Test-Path $build)) { Remove-Item $build -Recurse -Force }
& $msvc cmake -S . -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Config"
if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed' }
& $msvc cmake --build $build
if ($LASTEXITCODE -ne 0) { throw 'build failed' }

foreach ($name in @('WinZeroMinimal.exe', 'WinZeroShowcase.exe', 'WinZeroShowcase-Setup.exe')) {
    $exe = Join-Path $PSScriptRoot "$build\$name"
    if (Test-Path $exe) {
        $len = (Get-Item $exe).Length
        Write-Host ("Built {0,-28} {1,6:N1} KB ({2} bytes)" -f $name, ($len / 1KB), $len)
    }
}
