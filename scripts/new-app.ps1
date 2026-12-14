#Requires -Version 7
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z][A-Za-z0-9_-]*$')][string]$Name,
    [Parameter(Mandatory)][string]$Dest,
    [ValidateSet('Desktop','Headless','Realtime')][string]$Profile = 'Desktop',
    [string[]]$Modules = @(),
    [string]$Publisher = $Name,
    [string]$Description = $Name,
    [ValidateSet('local','fetchcontent','package')][string]$LinkMode = 'local',
    [string]$Revision
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$registry = Get-Content -LiteralPath "$root/cmake/modules.txt"
$enabled = @()
foreach ($item in $Modules) {
    foreach ($part in $item.Split(',')) {
        $key = $part.Trim().ToLowerInvariant()
        if ($key -notin $registry -or $Profile -ne 'Desktop') { throw "Unsupported $Profile module $key" }
        if ($key -notin $enabled) { $enabled += $key }
    }
}
if ($LinkMode -eq 'fetchcontent' -and $Revision -notmatch '^[a-fA-F0-9]{40}$') {
    throw 'FetchContent requires -Revision with a complete commit SHA'
}
if ($LinkMode -eq 'local' -and !(Test-Path -LiteralPath "$root/CMakeLists.txt")) {
    $LinkMode = 'package'
}
if (Test-Path -LiteralPath $Dest) {
    if (!(Test-Path -LiteralPath $Dest -PathType Container) -or (Get-ChildItem -LiteralPath $Dest -Force)) {
        throw 'Destination must be new or empty'
    }
}
function ConvertTo-CMakeArgument([string]$Text) {
    if ($Text -match '[\r\n;]' -or $Text.Contains('$<')) { throw 'Invalid metadata' }
    $delimiter = '='
    while ($Text.Contains("]$delimiter]")) { $delimiter += '=' }
    return "[$delimiter[$Text]$delimiter]"
}
$publisherArg = ConvertTo-CMakeArgument $Publisher
$descriptionArg = ConvertTo-CMakeArgument $Description
$link = switch ($LinkMode) {
    'local' { @'
set(WINZERO_DIR "" CACHE PATH "WinZero source checkout")
if(NOT WINZERO_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.winzero-local")
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/.winzero-local" WINZERO_DIR LIMIT_COUNT 1 ENCODING UTF-8)
endif()
add_subdirectory("${WINZERO_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/sdk" EXCLUDE_FROM_ALL)
'@ }
    'package' { 'find_package(WinZero CONFIG REQUIRED)' }
    'fetchcontent' { @"
include(FetchContent)
FetchContent_Declare(winzero GIT_REPOSITORY https://github.com/beanbo/WinZero.git
    GIT_TAG $Revision GIT_SHALLOW FALSE GIT_SUBMODULES "")
FetchContent_MakeAvailable(winzero)
"@ }
}
$moduleArgs = if ($enabled.Count) { 'MODULES ' + ($enabled -join ' ') } else { '' }
$body = switch ($Profile) {
    Desktop { @"
set(publisher $publisherArg)
set(description $descriptionArg)
winzero_add_app($Name NAME "$Name" VERSION "`${APP_VERSION}"
    PUBLISHER "`${publisher}" DESCRIPTION "`${description}"
    HOT_SOURCES src/main.cpp $moduleArgs)
option(${Name}_BUILD_SETUP "Build per-user Setup" OFF)
if(${Name}_BUILD_SETUP)
    winzero_add_setup(${Name}-Setup APP_TARGET $Name APP_ID "$Name"
        PUBLISHER "`${publisher}" DESCRIPTION "`${description}")
endif()
enable_testing()
add_test(NAME first_frame COMMAND $Name --bench --bench-out=frame.json)
"@ }
    Headless { "winzero_add_headless($Name src/main.cpp VERSION `"`${APP_VERSION}`")`nenable_testing()`nadd_test(NAME replay COMMAND $Name)" }
    Realtime { "winzero_add_realtime($Name src/main.cpp VERSION `"`${APP_VERSION}`")`nenable_testing()`nadd_test(NAME replay COMMAND $Name --replay)" }
}
$cmake = @"
cmake_minimum_required(VERSION 3.25)
project($Name VERSION 0.1.0 LANGUAGES C CXX RC)
$link
set(APP_VERSION "0.1.0" CACHE STRING "Application SemVer")
$body
"@
[IO.Directory]::CreateDirectory("$Dest/src") | Out-Null
[IO.Directory]::CreateDirectory("$Dest/tools") | Out-Null
Set-Content -LiteralPath "$Dest/CMakeLists.txt" -Value $cmake -Encoding utf8NoBOM
if ($LinkMode -eq 'local') {
    Set-Content -LiteralPath "$Dest/.winzero-local" -Value $root.Replace('\','/') -Encoding utf8NoBOM
}
if ($Profile -eq 'Desktop') {
    $source = (Get-Content "$root/templates/starter/src/main.cpp" -Raw).Replace('WinZero.Starter',"$Name.Main").Replace('WinZero_Starter_SingleInstance',"${Name}_SingleInstance")
    Set-Content -LiteralPath "$Dest/src/main.cpp" -Value $source -Encoding utf8NoBOM
} else {
    Copy-Item "$root/templates/headless/simulation.h" "$Dest/src"
    if ($Profile -eq 'Realtime') {
        Copy-Item "$root/templates/realtime/*" "$Dest/src"
    } else {
        Copy-Item "$root/templates/headless/main.cpp" "$Dest/src"
    }
}
Copy-Item "$root/tools/msvc.cmd" "$Dest/tools"
Copy-Item "$root/templates/starter/build.ps1" $Dest
Copy-Item "$root/.gitignore" $Dest
Add-Content -LiteralPath "$Dest/.gitignore" -Value '.winzero-local'
Write-Host "Created $Profile project $Name in $Dest"
