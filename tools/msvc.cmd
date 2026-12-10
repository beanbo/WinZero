@echo off
rem Runs the given command inside an x64 MSVC developer environment: the newest Visual Studio 2022+ or Build Tools
rem with the C++ workload, found via vswhere.
rem Example: msvc.cmd cmake -G Ninja -S . -B build/Release -DCMAKE_BUILD_TYPE=Release
rem          msvc.cmd cmake --build build/Release
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
set "VSDIR="
for /f "usebackq delims=" %%i in (`vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
  echo msvc.cmd: no Visual Studio 2022+ with the "Desktop development with C++" workload found 1>&2
  exit /b 1
)
call "%VSDIR%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 -no_logo >nul
if errorlevel 1 exit /b 1
%*
