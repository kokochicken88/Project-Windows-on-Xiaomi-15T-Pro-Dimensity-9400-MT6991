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

echo == Stopping and removing KlimtSptFix...
sc stop KlimtSptFix >nul 2>&1
for /L %%I in (1,1,10) do (
    sc query KlimtSptFix | findstr /I "STOPPED" >nul && goto :del
    ping -n 2 127.0.0.1 >nul
)
:del
sc delete KlimtSptFix >nul 2>&1
ping -n 2 127.0.0.1 >nul
del /F /Q "%SystemRoot%\System32\drivers\KlimtSptFix.sys" >nul 2>&1
echo == KlimtSptFix removed.

:done
echo %CMDCMDLINE% | find /I "/c" >nul && pause
exit /b %RC%
