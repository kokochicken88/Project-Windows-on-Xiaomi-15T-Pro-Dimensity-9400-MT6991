@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
setlocal
set "RC=0"

net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please run this script as Administrator.
    set "RC=1"
    goto :done
)

set "HERE=%~dp0"
set "REGKEY=HKLM\SYSTEM\CurrentControlSet\Services\KlimtSptFix\Parameters"
set "ARG1=%~1"

if "%ARG1%"=="" (
    echo Usage:
    echo   mode_klimtspt_v0_1.cmd 1          [Mode 1: read-only diagnostic snapshot]
    echo   mode_klimtspt_v0_1.cmd 2          [Mode 2: disarm MT6363 SELFWDT 0x0A14 bit 0]
    echo   mode_klimtspt_v0_1.cmd autostart  [Enable system auto-start at boot]
    echo   mode_klimtspt_v0_1.cmd manual     [Disable auto-start at boot]
    goto :done
)

if /I "%ARG1%"=="autostart" (
    sc config KlimtSptFix start= system
    goto :show
)
if /I "%ARG1%"=="manual" (
    sc config KlimtSptFix start= demand
    goto :show
)
if "%ARG1%"=="1" goto :setmode
if "%ARG1%"=="2" goto :setmode

echo [ERROR] Invalid argument: %ARG1%
set "RC=1"
goto :done

:setmode
echo == Stopping KlimtSptFix...
sc stop KlimtSptFix >nul 2>&1
for /L %%I in (1,1,10) do (
    sc query KlimtSptFix | findstr /I "STOPPED" >nul && goto :stopped
    ping -n 2 127.0.0.1 >nul
)
:stopped
echo == Setting Mode=%ARG1%...
reg add "%REGKEY%" /v Mode /t REG_DWORD /d %ARG1% /f >nul
reg add "%REGKEY%" /v GuardRunning /t REG_DWORD /d 0 /f >nul
echo == Starting KlimtSptFix...
sc start KlimtSptFix
ping -n 4 127.0.0.1 >nul

:show
call "%HERE%status_klimtspt_v0_1.cmd" nopause

:done
echo %CMDCMDLINE% | find /I "/c" >nul && pause
exit /b %RC%
