@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem install_klimtbat_v0_1.cmd - run ON THE PHONE in Windows (Run as administrator)
rem Optional arg: 0 (disabled), 1 (strict read-only clock), 2 (normal, default)
rem   1) trusts klimt_test_2020.cer (Root + TrustedPublisher)
rem   2) resets boot-guard counters and sets Parameters\Mode
rem   3) creates or updates Root\KlimtBat via arm64 devcon.exe
rem   4) waits 15 s and collects klimtbat_status.txt
setlocal EnableExtensions
set HERE=%~dp0
set OUT=%HERE%klimtbat_status.txt
set KB_MODE=2
if not "%~1"=="" set KB_MODE=%~1

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: not elevated - long-press this file and choose "Run as administrator"
  pause
  exit /b 1
)

if not "%KB_MODE%"=="0" if not "%KB_MODE%"=="1" if not "%KB_MODE%"=="2" (
  echo ERROR: invalid mode "%KB_MODE%" - use 0, 1, or 2
  pause
  exit /b 1
)

for %%f in (KlimtBat.sys KlimtBat.inf klimtbat.cat klimt_test_2020.cer devcon.exe) do (
  if not exist "%HERE%%%f" (
    echo ERROR: %%f is missing next to this script
    pause
    exit /b 1
  )
)

echo == 1/4 trust the test certificate
certutil -f -addstore Root "%HERE%klimt_test_2020.cer" >nul
if errorlevel 1 (
  echo ERROR: certutil Root failed
  pause
  exit /b 1
)
certutil -f -addstore TrustedPublisher "%HERE%klimt_test_2020.cer" >nul
if errorlevel 1 (
  echo ERROR: certutil TrustedPublisher failed
  pause
  exit /b 1
)

echo == 2/4 pre-configure Mode=%KB_MODE% and clear boot guard
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat\Parameters /v Mode /t REG_DWORD /d %KB_MODE% /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul

echo == 3/4 install / update Root\KlimtBat
"%HERE%devcon.exe" find "Root\KlimtBat" | findstr /i /c:"No matching devices" >nul
if errorlevel 1 (
  echo device exists - updating KlimtBat driver
  "%HERE%devcon.exe" update "%HERE%KlimtBat.inf" "Root\KlimtBat"
) else (
  echo creating Root\KlimtBat device
  "%HERE%devcon.exe" install "%HERE%KlimtBat.inf" "Root\KlimtBat"
)
echo devcon exit code %errorlevel%

echo == 4/4 waiting 15 s for BQ28Z610 polling, then collecting status
echo    (if the window title starts with "Select", press Esc - a tap in the window pauses QuickEdit)
for %%s in (15 10 5) do (
  echo    ... %%s s
  timeout /t 5 /nobreak >nul
)

call "%HERE%status_klimtbat_v0_1.cmd" nopause
echo.
echo Saved: %OUT%
echo Check the Windows taskbar battery icon (plug/unplug USB-C charger to verify charging state).
pause
endlocal
