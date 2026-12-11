@echo off
setlocal

rem Builds four_weights.asi, a 32-bit DLL for Mafia's LS3DF 1.2 (patch 1.2).
rem Needs Visual Studio 2017 or newer with the x86 C++ tools, or a developer
rem prompt with cl.exe already on PATH.

cd /d "%~dp0"

where cl.exe >nul 2>nul
if not errorlevel 1 goto have_cl

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vs

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH goto no_vs

call "%VSPATH%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
if errorlevel 1 goto no_vs

:have_cl
if not exist build mkdir build

cl /nologo /LD /O2 /MT /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS ^
    /Fo:build\ /Fd:build\ ^
    src\asi.cpp src\log.cpp src\detour.cpp src\ext4.cpp src\skin.cpp src\shadow.cpp ^
    /link /OUT:build\four_weights.asi /SUBSYSTEM:WINDOWS /RELEASE ^
    kernel32.lib user32.lib

if errorlevel 1 goto failed

echo.
echo Built build\four_weights.asi
echo Copy it into the game folder next to Game.exe; an ASI loader loads it.
exit /b 0

:no_vs
echo Could not find Visual Studio's x86 C++ tools.
echo Run this script from an x86 developer prompt, or install the
echo "Desktop development with C++" workload with x86 support.
exit /b 1

:failed
echo Build failed.
exit /b 1
