# Explicit download step for CI or a local release build. CMake does not fetch these packages.
[CmdletBinding()]
param(
    [string]$Destination = "$PSScriptRoot/../build/dependencies",
    [string]$Archives,
    [switch]$Offline
)
$ErrorActionPreference='Stop'
$root=(New-Item -ItemType Directory -Force -Path $Destination).FullName
if (!$Archives) { $Archives=$root }
function Expand-WinZeroDependency([string]$Url,[string]$Sha,[string]$Directory,[string[]]$Members) {
    $file=[Uri]::UnescapeDataString(($Url -split '/')[-1])
    $path=Join-Path $Archives $file
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
        if ($Offline) { throw "Missing $file" }
        & curl.exe -q -fsSL --retry 3 --proto '=https' --proto-redir '=https' $Url -o $path
        if ($LASTEXITCODE) { throw "Download failed for $file" }
    }
    if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $Sha) { throw "Unexpected SHA-256 for $file" }
    $path=(Resolve-Path -LiteralPath $path).Path
    if (Test-Path -LiteralPath (Join-Path $root $Directory)) {
        throw "Use a fresh extraction directory for $Directory"
    }
    Push-Location $root
    try {
        # LLVM uses a large zstd window, beyond the limit in some libarchive builds.
        if ($file.EndsWith('.zst')) {
            $tar=Join-Path $root ([IO.Path]::GetFileNameWithoutExtension($file))
            if (Test-Path -LiteralPath $tar) { throw "Use a fresh destination" }
            & 7z.exe x -bd -bso0 $path
            if ($LASTEXITCODE) { throw "Cannot decompress $file" }
            & 7z.exe x -bd -bso0 $tar @Members
            if ($LASTEXITCODE) { throw "Cannot extract $file" }
            Remove-Item -LiteralPath $tar
        } else {
            & cmake -E tar xf $path -- @Members
            if ($LASTEXITCODE) { throw "Cannot extract $file" }
        }
    } finally { Pop-Location }
}
$llvm='clang+llvm-23.1.7-x86_64-pc-windows-msvc'
Expand-WinZeroDependency 'https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.7/clang%2Bllvm-23.1.7-x86_64-pc-windows-msvc.tar.zst' '525654af41500b4ead89a02f1657d23fc1351ffb3950a936155fd19bf77c5322' $llvm @("$llvm/bin","$llvm/lib/clang")
Expand-WinZeroDependency 'https://archives.boost.io/release/1.88.0/source/boost_1_88_0.tar.bz2' '46d9d2c06637b219270877c9e16155cbd015b6dc84349af064c088e9b5b12f7b' 'boost_1_88_0' @('boost_1_88_0/boost','boost_1_88_0/LICENSE_1_0.txt')
$env:WINZERO_LLVM_BIN="$root/$llvm/bin"
$env:WINZERO_BOOST_ROOT="$root/boost_1_88_0"
if (!(Test-Path "$env:WINZERO_LLVM_BIN/clang-cl.exe") -or !(Test-Path "$env:WINZERO_BOOST_ROOT/boost/version.hpp")) {
    throw 'Incomplete toolchain'
}
Write-Host "Using LLVM in $env:WINZERO_LLVM_BIN and Boost in $env:WINZERO_BOOST_ROOT"
