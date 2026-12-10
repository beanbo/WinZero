<#
.SYNOPSIS
    Scaffolds a new instant Windows 11 C++20 app powered by WinZero.
.EXAMPLE
    pwsh scripts\new-app.ps1 -Name ClipboardSpy -Dest C:\Main\Projects\ClipboardSpy -Modules tray,settings
#>
param(
    [Parameter(Mandatory = $true)][string]$Name,
    [Parameter(Mandatory = $true)][string]$Dest,
    [string[]]$Modules = @(),
    [string]$Publisher = 'beanbo',
    [string]$Description = '',
    [ValidateSet('local', 'fetchcontent')][string]$LinkMode = 'local'
)
$ErrorActionPreference = 'Stop'

if ($Name -notmatch '^[A-Za-z][A-Za-z0-9_-]*$') {
    throw "Name must start with a letter and contain only letters, digits, '_' or '-'"
}

$validModules = @('tray', 'images', 'settings', 'updater', 'net_lan')
$normModules = @()
foreach ($m in $Modules) {
    foreach ($part in ($m -split ',')) {
        $p = $part.Trim().ToLowerInvariant()
        if (-not $p) { continue }
        if ($validModules -notcontains $p) {
            throw "Unknown WinZero module '$p'. Valid modules: $($validModules -join ', ')"
        }
        if ($normModules -notcontains $p) { $normModules += $p }
    }
}

$winZeroRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$winZeroCmake = $winZeroRoot.Replace('\', '/')
if (-not $Description) { $Description = "$Name — Instant native Windows 11 app powered by WinZero" }

New-Item -ItemType Directory -Force (Join-Path $Dest 'src') | Out-Null

$modulesBlock = ''
if ($normModules.Count -gt 0) {
    $modulesBlock = "`n    MODULES`n        " + ($normModules -join ' ')
}

$defaultWinZeroDir = if ($LinkMode -eq 'local') { $winZeroCmake } else { '' }

$cmakeContent = @"
cmake_minimum_required(VERSION 3.25)
project($Name VERSION 0.1.0 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "`${CMAKE_BINARY_DIR}")

set(WINZERO_DIR "$defaultWinZeroDir" CACHE PATH "Optional path to local WinZero checkout")
set(WINZERO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WINZERO_BUILD_SETUP OFF CACHE BOOL "" FORCE)

if(WINZERO_DIR AND EXISTS "`${WINZERO_DIR}/CMakeLists.txt")
    add_subdirectory("`${WINZERO_DIR}" "`${CMAKE_BINARY_DIR}/_winzero")
else()
    include(FetchContent)
    FetchContent_Declare(
        winzero
        GIT_REPOSITORY https://github.com/beanbo/WinZero.git
        GIT_TAG main
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(winzero)
endif()

winzero_init_toolchain()

winzero_add_app($Name
    NAME "$Name"
    VERSION `${PROJECT_VERSION}
    DESCRIPTION "$Description"
    PUBLISHER "$Publisher"
    HOT_SOURCES
        src/main.cpp
    # Put cold-path sources here (/O1 for smaller EXE):
    # COLD_SOURCES
    #     src/cold_feature.cpp$modulesBlock
)

option(${Name}_BUILD_SETUP "Build per-user self-extracting Setup.exe" OFF)
if(${Name}_BUILD_SETUP)
    winzero_add_setup(${Name}-Setup
        APP_TARGET $Name
        NAME "$Name"
        VERSION `${PROJECT_VERSION}
        PUBLISHER "$Publisher"
        DESCRIPTION "$Description"
    )
endif()
"@

Set-Content -Path (Join-Path $Dest 'CMakeLists.txt') -Value $cmakeContent -Encoding UTF8

$starterMain = Get-Content (Join-Path $winZeroRoot 'templates\starter\src\main.cpp') -Raw
$starterMain = $starterMain.Replace('WinZero.Starter', "$Name.Main").Replace('WinZero_Starter_SingleInstance', "${Name}_SingleInstance")
Set-Content -Path (Join-Path $Dest 'src\main.cpp') -Value $starterMain -Encoding UTF8

Copy-Item (Join-Path $winZeroRoot 'templates\starter\build.ps1') (Join-Path $Dest 'build.ps1') -Force
Copy-Item (Join-Path $winZeroRoot '.gitignore') (Join-Path $Dest '.gitignore') -Force

Write-Host "Scaffolded WinZero app '$Name' at $Dest"
Write-Host "Build:  pwsh -NoProfile -File `"$Dest\build.ps1`""
Write-Host "Bench:  python `"$winZeroRoot\bench\bench.py`" run `"$Dest\build\Release\$Name.exe`" --runs 10"
