# Builds WinZero libraries, minimal template, showcase app, and self-extracting setup
param(
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release',
    [ValidateSet('x64','arm64')][string]$Arch = 'x64',
    [ValidateSet('Clang', 'MSVC')][string]$Toolchain = 'Clang',
    [string]$LlvmBin = $env:WINZERO_LLVM_BIN,
    [string]$BoostRoot = $env:WINZERO_BOOST_ROOT,
    [switch]$Sdk,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$env:VSLANG = '1033'
$env:WZ_ARCH = if ($Arch -eq 'arm64') { 'arm64' } else { 'amd64' }
Set-Location $PSScriptRoot
$msvc = Join-Path $PSScriptRoot 'tools\msvc.cmd'
$profileName = if ($Sdk) { "${Toolchain}Sdk" } else { $Toolchain }
$build = "build\$profileName\$Config"
if ($Arch -ne 'x64') { $build = "build\$profileName\$Arch\$Config" }
$options = @('-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',"-DWINZERO_BOOST_ROOT=$BoostRoot")
if ($Toolchain -eq 'Clang') {
    if (!$LlvmBin) {
        $clang = Get-Command clang-cl.exe -ErrorAction SilentlyContinue
        if ($clang) { $LlvmBin = Split-Path -Parent $clang.Source }
    }
    foreach ($program in 'clang-cl','lld-link','llvm-lib') {
        if (!$LlvmBin -or !(Test-Path -LiteralPath "$LlvmBin/$program.exe" -PathType Leaf)) {
            throw "Supply -LlvmBin for LLVM 23.1.7 or use -Toolchain MSVC"
        }
    }
    $LlvmBin = (Resolve-Path -LiteralPath $LlvmBin).Path
    $lto = if (!$Sdk -and $Config -eq 'Release') { 'ON' } else { 'OFF' }
    $options += @("-DCMAKE_C_COMPILER=$LlvmBin/clang-cl.exe","-DCMAKE_CXX_COMPILER=$LlvmBin/clang-cl.exe",
        "-DCMAKE_LINKER=$LlvmBin/lld-link.exe","-DCMAKE_AR=$LlvmBin/llvm-lib.exe","-DWINZERO_LLVM_LTO=$lto")
}
if ($Sdk) { $options += @('-DBUILD_TESTING=OFF','-DWINZERO_BUILD_EXAMPLES=OFF') }
if ($Clean) { $options += '--fresh' }
& $msvc cmake -S . -B $build "-DPython3_EXECUTABLE=$((Get-Command python.exe).Source)" -G Ninja "-DCMAKE_BUILD_TYPE=$Config" @options
if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed' }
if ($Toolchain -eq 'Clang') {
    $cpp = @(Get-Content "$build/compile_commands.json" -Raw | ConvertFrom-Json | ForEach-Object { $_ } |
        Where-Object { $_.file -like '*.cpp' -and $_.file -notmatch '[/\\]headers[/\\]' })
    if (!$cpp.Count -or @($cpp | Where-Object { $_.command -notmatch '/clang:-std=c\+\+23(\s|$)' }).Count) {
        throw 'Missing C++23 mode in compile commands'
    }
}
$compile = @('--parallel','6')
if ($Clean) { $compile += '--clean-first' }
& $msvc cmake --build $build @compile
if ($LASTEXITCODE -ne 0) { throw 'build failed' }

foreach ($name in @('WinZeroHeadless.exe', 'WinZeroLogViewer.exe', 'WinZeroStudio.exe', 'WinZeroMinimal.exe', 'WinZeroShowcase.exe', 'WinZeroShowcase-Setup.exe')) {
    $exe = Join-Path $PSScriptRoot "$build\$name"
    if (Test-Path $exe) {
        $len = (Get-Item $exe).Length
        Write-Host ("Built {0,-28} {1,6:N1} KB ({2} bytes)" -f $name, ($len / 1KB), $len)
    }
}
