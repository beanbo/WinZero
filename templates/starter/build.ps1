param(
    [ValidateSet('Release','Debug')][string]$Config = 'Release',
    [string]$WinZeroDir,
    [string]$Prefix,
    [string]$Build,
    [switch]$Setup,
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'
$msvc = Join-Path $PSScriptRoot 'tools/msvc.cmd'
if (!(Test-Path $msvc)) { $msvc = Join-Path $PSScriptRoot '../../tools/msvc.cmd' }
if (!$Build) { $Build = Join-Path $PSScriptRoot "build/$Config" }
$options = @("-DCMAKE_BUILD_TYPE=$Config")
if ($WinZeroDir) { $options += "-DWINZERO_DIR=$WinZeroDir" }
if ($Prefix) { $options += "-DCMAKE_PREFIX_PATH=$Prefix" }
if ($Setup) {
    $name = [regex]::Match((Get-Content "$PSScriptRoot/CMakeLists.txt" -Raw),'project\(([\w-]+)').Groups[1].Value
    $options += "-D${name}_BUILD_SETUP=ON"
}
if ($Clean) { $options += '--fresh' }
& $msvc cmake -S $PSScriptRoot -B $Build -G Ninja @options
if ($LASTEXITCODE) { throw 'CMake configure failed' }
& $msvc cmake --build $Build
if ($LASTEXITCODE) { throw 'Compilation failed' }
