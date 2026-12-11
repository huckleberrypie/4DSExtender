@echo off
setlocal

rem Alternate build for four_weights.asi using the Zig toolchain's clang and
rem mingw runtime, so no Visual Studio (or cl.exe) is needed.
rem Only "zig c++" is used, which has not changed across Zig 0.10 - 0.15.
rem
rem Zig is looked for in this order:
rem   1. ZIG - the zig.exe itself, or a directory holding it;
rem   2. zig.exe on PATH;
rem   3. a private copy fetched earlier by this script;
rem   4. a new private copy installed with pip (needs Python, no admin).

cd /d "%~dp0"

set "ZIGEXE="

if defined ZIG if exist "%ZIG%\zig.exe" set "ZIGEXE=%ZIG%\zig.exe"
if not defined ZIGEXE if defined ZIG if exist "%ZIG%" set "ZIGEXE=%ZIG%"
if not defined ZIGEXE for %%i in (zig.exe) do set "ZIGEXE=%%~$PATH:i"
if not defined ZIGEXE if exist "%TEMP%\four_weights_zig\ziglang\zig.exe" set "ZIGEXE=%TEMP%\four_weights_zig\ziglang\zig.exe"
if not defined ZIGEXE call :fetch
if not defined ZIGEXE goto no_zig

for /f "delims=" %%v in ('"%ZIGEXE%" version') do set "ZIGVER=%%v"
echo Using zig %ZIGVER% (%ZIGEXE%)
echo.

if not exist build mkdir build

"%ZIGEXE%" c++ -target x86-windows-gnu -std=c++98 -O2 ^
    -Wall -Wextra -Wno-unused-parameter -D_CRT_SECURE_NO_WARNINGS ^
    -shared -o build\four_weights.dll ^
    src\asi.cpp src\log.cpp src\detour.cpp src\ext4.cpp src\skin.cpp src\shadow.cpp ^
    -lkernel32 -luser32

if errorlevel 1 goto failed

rem The ASI loader only cares about the extension, but keep .asi as the artifact.
copy /y build\four_weights.dll build\four_weights.asi >nul
if errorlevel 1 goto failed

echo.
echo Built build\four_weights.asi with zig %ZIGVER%
echo Copy it into the game folder next to Game.exe; an ASI loader loads it.
exit /b 0

:fetch
set "PY="
where py >nul 2>nul
if not errorlevel 1 set "PY=py -3"
if not defined PY where python >nul 2>nul
if not errorlevel 1 if not defined PY set "PY=python"
if not defined PY exit /b 0

echo zig was not found; installing a private copy into "%TEMP%\four_weights_zig"
echo (the ziglang wheel from PyPI; nothing is installed system-wide)
%PY% -m pip install --quiet --disable-pip-version-check --target "%TEMP%\four_weights_zig" ziglang
if exist "%TEMP%\four_weights_zig\ziglang\zig.exe" set "ZIGEXE=%TEMP%\four_weights_zig\ziglang\zig.exe"
exit /b 0

:no_zig
echo Could not find a Zig compiler, and could not fetch one.
echo Install Zig from https://ziglang.org/download/ and either put zig.exe on
echo PATH or point ZIG at it, for example:
echo     set ZIG=C:\zig\zig.exe
echo     build_zig.bat
echo Or build with Visual Studio instead: build.bat
exit /b 1

:failed
echo Build failed.
exit /b 1
