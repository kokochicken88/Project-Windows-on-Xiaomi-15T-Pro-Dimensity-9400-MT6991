@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem install_klimtmodem_v0_9.cmd - run ON THE PHONE in Windows (double-click). Replaces older versions; keeps the Mode you had.
setlocal EnableExtensions
set "HERE=%~dp0"
set "KEY=HKLM\SYSTEM\CurrentControlSet\Services\KlimtModem\Parameters"
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

for %%f in (KlimtModem.sys KlimtModem.inf klimtmodem.cat klimt_test_2020.cer klimtmodem_inst.exe) do (
  if not exist "%HERE%%%f" (
    echo ERROR: %%f is missing next to this script
    pause
    exit /b 1
  )
)

echo == 1/4 Trusting the test signing certificate...
certutil -f -addstore Root "%HERE%klimt_test_2020.cer" >nul
if errorlevel 1 goto :cert
certutil -f -addstore TrustedPublisher "%HERE%klimt_test_2020.cer" >nul
if errorlevel 1 goto :cert

echo == 2/4 Settings (an existing Mode is kept)...
reg query %KEY% /v Mode >nul 2>&1
if errorlevel 1 reg add %KEY% /v Mode /t REG_DWORD /d 1 /f >nul
rem the new driver waits while this script works; after the restart it starts at once
reg add %KEY% /v StartDelayMs /t REG_DWORD /d 120000 /f >nul
reg add %KEY% /v Running /t REG_DWORD /d 0 /f >nul
rem received SMS are kept in a folder that only administrators can read
if not exist "%SystemRoot%\KlimtModem\sms" mkdir "%SystemRoot%\KlimtModem\sms"
icacls "%SystemRoot%\KlimtModem\sms" /inheritance:r /grant:r *S-1-5-18:(OI)(CI)F *S-1-5-32-544:(OI)(CI)F >nul

echo == 3/4 Removing the older device (v0.1 to v0.4)...
"%HERE%klimtmodem_inst.exe" remove "Root\KlimtModem"
"%HERE%klimtmodem_inst.exe" remove "Root\KlimtModemNet"

echo == 4/4 Installing the network adapter Root\KlimtModemNet...
"%HERE%klimtmodem_inst.exe" install "%HERE%KlimtModem.inf" "Root\KlimtModemNet"
if errorlevel 1 echo An error above is normal while the older version is still running. The restart finishes it.
"%HERE%klimtmodem_inst.exe" metered "Root\KlimtModemNet"
reg add %KEY% /v StartDelayMs /t REG_DWORD /d 1000 /f >nul

echo.
echo ============================================================
echo  Restart Windows now. About 20 s after the desktop appears,
echo  4G connects by itself (if Mode is 2). SMS: klimtsms.exe,
echo  next to this file.
echo  If no new network adapter shows up after the restart,
echo  run this file once more and restart again.
echo ============================================================
choice /c YN /m "Restart now"
if errorlevel 2 exit /b 0
shutdown /r /t 0
exit /b 0

:cert
echo ERROR: could not add the certificate
pause
exit /b 1
