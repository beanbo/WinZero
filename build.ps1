# Builds WinZero libraries, minimal template, showcase app, and self-extracting setup
param(
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release',
    [ValidateSet('x64','arm64')][string]$Arch = 'x64',
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$env:VSLANG = '1033'
$env:WZ_ARCH = if ($Arch -eq 'arm64') { 'arm64' } else { 'amd64' }
Set-Location $PSScriptRoot
$msvc = Join-Path $PSScriptRoot 'tools\msvc.cmd'
$build = "build\$Config"
if ($Arch -ne 'x64') { $build = "build\$Arch\$Config" }
$options = @()
if ($Clean) { $options += '--fresh' }
& $msvc cmake -S . -B $build "-DPython3_EXECUTABLE=$((Get-Command python.exe).Source)" -G Ninja "-DCMAKE_BUILD_TYPE=$Config" @options
if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed' }
$compile = @()
if ($Clean) { $compile += '--clean-first' }
& $msvc cmake --build $build @compile
if ($LASTEXITCODE -ne 0) { throw 'build failed' }

foreach ($name in @('WinZeroHeadless.exe', 'WinZeroLogViewer.exe', 'WinZeroMinimal.exe', 'WinZeroShowcase.exe', 'WinZeroShowcase-Setup.exe')) {
    $exe = Join-Path $PSScriptRoot "$build\$name"
    if (Test-Path $exe) {
        $len = (Get-Item $exe).Length
        Write-Host ("Built {0,-28} {1,6:N1} KB ({2} bytes)" -f $name, ($len / 1KB), $len)
    }
}
