# Compile a client outside the source tree. No installation or registration.
param(
    [Parameter(Mandatory)][string]$Sdk,
    [Parameter(Mandatory)][string]$Out,
    [ValidateSet('Debug','Release')][string]$Config = 'Release'
)
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $Out) { throw 'Choose a new directory for the external build' }
$sdkRoot = (Resolve-Path -LiteralPath $Sdk).Path
$source = Join-Path $Out 'Клиент с пробелами'
$generate = Join-Path $sdkRoot 'share/WinZero/scripts/new-app.ps1'
& $generate -Name TestApp -Dest $source -LinkMode package -Modules tray,settings -Publisher 'Проба & "Имя"' -Description 'SDK <Desktop>'
Add-Content -LiteralPath "$source/CMakeLists.txt" -Value 'set_target_properties(TestApp PROPERTIES OUTPUT_NAME "RenamedApp" DEBUG_POSTFIX "-dbg")'
$tools = Join-Path $source 'tools/msvc.cmd'
& $tools cmake -S $source -B "$Out/bin" -G Ninja "-DCMAKE_BUILD_TYPE=$Config" "-DCMAKE_PREFIX_PATH=$sdkRoot" '-DTestApp_BUILD_SETUP=ON' '-DAPP_VERSION=1.0.0-rc.1'
if ($LASTEXITCODE) {throw 'Configuration failed'}
& $tools cmake --build "$Out/bin"
if ($LASTEXITCODE) {throw 'Build failed'}
& $generate -Name Probe -Dest "$Out/Headless" -Profile Headless -LinkMode package
& "$Out/Headless/build.ps1" -Config $Config -Prefix $sdkRoot

$viewer = Join-Path $sdkRoot 'share/WinZero/examples/log_viewer'
& $tools cmake -S $viewer -B "$Out/Viewer" -G Ninja "-DCMAKE_BUILD_TYPE=$Config" "-DCMAKE_PREFIX_PATH=$sdkRoot"
if ($LASTEXITCODE) {throw 'Log viewer configuration failed'}
& $tools cmake --build "$Out/Viewer"
if ($LASTEXITCODE) {throw 'Log viewer build failed'}

$desktopName=if ($Config -eq 'Debug'){'RenamedApp-dbg.exe'}else{'RenamedApp.exe'}
foreach ($check in @(@("$Out/bin/$desktopName",$desktopName,'1.0.0-rc.1'),
                     @("$Out/Headless/build/$Config/Probe.exe",'Probe.exe','0.1.0'))) {
    $metadata=(Get-Item -LiteralPath $check[0]).VersionInfo
    if ($metadata.OriginalFilename -cne $check[1] -or $metadata.ProductVersion -cne $check[2] -or
        $metadata.FileVersion -cne $check[2]){throw "Application metadata mismatch for $($check[1])"}
}
