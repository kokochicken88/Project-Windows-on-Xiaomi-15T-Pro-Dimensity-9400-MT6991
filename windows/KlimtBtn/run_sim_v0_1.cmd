@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
setlocal EnableDelayedExpansion
set "KITDRV="
for %%D in (D E F G H) do (
    if not defined KITDRV if exist "%%D:\Program Files\Microsoft Visual Studio" set "KITDRV=%%D:"
)
if not defined KITDRV (
    echo !! EWDK drive not found on D:..H:
    exit /b 1
)
for /d %%V in ("%KITDRV%\Program Files\Microsoft Visual Studio\*") do (
    if exist "%%V\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%V\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCVARS (
    echo !! vcvars64.bat not found under %KITDRV%
    exit /b 1
)
for /d %%K in ("%KITDRV%\Program Files\Windows Kits\10\Include\10.0.*") do set "KITVER=%%~nxK"
call "%VCVARS%" >nul
set "INCLUDE=!INCLUDE!;%KITDRV%\Program Files\Windows Kits\10\Include\%KITVER%\ucrt;%KITDRV%\Program Files\Windows Kits\10\Include\%KITVER%\um;%KITDRV%\Program Files\Windows Kits\10\Include\%KITVER%\shared"
set "LIB=!LIB!;%KITDRV%\Program Files\Windows Kits\10\Lib\%KITVER%\ucrt\x64;%KITDRV%\Program Files\Windows Kits\10\Lib\%KITVER%\um\x64"
pushd "%~dp0"
cl /nologo /W4 /WX /O2 /DKBTN_HOST_TEST /Fe:test_klimtbtn_sim_v0_1.exe KlimtBtnCore_v0_1.c test_klimtbtn_sim_v0_1.c
if errorlevel 1 (
    popd
    exit /b 1
)
test_klimtbtn_sim_v0_1.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
