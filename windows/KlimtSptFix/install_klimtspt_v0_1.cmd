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
set "SYS=%HERE%KlimtSptFix.sys"
set "CER=%HERE%klimt_test_2020.cer"
set "DST=%SystemRoot%\System32\drivers\KlimtSptFix.sys"
set "REGKEY=HKLM\SYSTEM\CurrentControlSet\Services\KlimtSptFix\Parameters"

if not exist "%SYS%" (
    echo [ERROR] KlimtSptFix.sys not found next to this script: %SYS%
    set "RC=1"
    goto :done
)

echo == KlimtSptFix v0.1 Install [Auto-Start + Mode 2: Disarm MT6363 SELFWDT 0x0A14 bit 0]

if exist "%CER%" (
    echo == Importing test signing certificate...
    certutil -addstore -f Root "%CER%" >nul 2>&1
    certutil -addstore -f TrustedPublisher "%CER%" >nul 2>&1
)

sc query KlimtSptFix >nul 2>&1
if errorlevel 1 goto :svc_stopped

echo == Stopping existing KlimtSptFix...
sc stop KlimtSptFix >nul 2>&1
for /L %%I in (1,1,10) do (
    sc query KlimtSptFix | findstr /I "STOPPED" >nul && goto :svc_stopped
    ping -n 2 127.0.0.1 >nul
)
sc delete KlimtSptFix >nul 2>&1
ping -n 2 127.0.0.1 >nul

:svc_stopped

echo == Copying KlimtSptFix.sys to %DST%...
copy /Y "%SYS%" "%DST%" >nul
if errorlevel 1 (
    echo [ERROR] Copy failed. Is KlimtSptFix still loaded?
    set "RC=1"
    goto :done
)

sc query KlimtSptFix >nul 2>&1
if not errorlevel 1 goto :svc_config

echo == Creating KlimtSptFix kernel service [start= system auto-start]...
sc create KlimtSptFix type= kernel start= system binPath= "System32\drivers\KlimtSptFix.sys" DisplayName= "Klimt MT6363 Self-Protection-Timer Fix"
if errorlevel 1 (
    echo [ERROR] sc create failed.
    set "RC=1"
    goto :done
)
goto :svc_ready

:svc_config
echo == Ensuring KlimtSptFix auto-start at boot [start= system]...
sc config KlimtSptFix start= system >nul 2>&1

:svc_ready

echo == Setting defaults: Mode=2 [Disarm SELFWDT 0x0A14 bit 0]...
reg add "%REGKEY%" /v Mode /t REG_DWORD /d 2 /f >nul
reg add "%REGKEY%" /v GuardRunning /t REG_DWORD /d 0 /f >nul
reg add "%REGKEY%" /v GuardTrips /t REG_DWORD /d 0 /f >nul

echo == Starting KlimtSptFix...
sc start KlimtSptFix
if errorlevel 1 (
    echo [ERROR] sc start failed. Check testsigning via bcdedit and certificate import.
    set "RC=1"
    goto :done
)

echo == Waiting 3 seconds for initial MT6363 probe and disarm readback...
ping -n 4 127.0.0.1 >nul

call "%HERE%status_klimtspt_v0_1.cmd" nopause

:done
echo %CMDCMDLINE% | find /I "/c" >nul && pause
exit /b %RC%
