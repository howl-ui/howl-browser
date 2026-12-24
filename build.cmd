@echo off
rem Builds the browser and its installer, and runs the tests.  Usage: build [release|debug|testing]
setlocal
cd /d "%~dp0"
set "PRESET=%~1"
if "%PRESET%"=="" set "PRESET=release"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vs
set "VS="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS goto no_vs
where npm >nul 2>nul || goto no_node

if not defined VSCMD_VER call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
where cmake >nul 2>nul || goto no_cmake

cmake --preset %PRESET% || exit /b 1
cmake --build --preset %PRESET% || exit /b 1
ctest --preset %PRESET% || exit /b 1
echo.
echo Browser:   build\%PRESET%\HowlBrowser.exe
echo Installer: build\%PRESET%\HowlBrowserSetup.exe
exit /b 0

:no_vs
echo Visual Studio 2022 or later with "Desktop development with C++" is required.
exit /b 1
:no_node
echo Node.js 20 or later is required to compile the TypeScript UI.
exit /b 1
:no_cmake
echo CMake was not found. Add "C++ CMake tools for Windows" in the Visual Studio Installer.
exit /b 1
