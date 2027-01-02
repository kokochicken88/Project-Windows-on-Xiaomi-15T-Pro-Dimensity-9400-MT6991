@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem ims_off_v0_9.cmd - IMS (VoLTE registration) off: 4G internet and SMS over the normal way only.
setlocal EnableExtensions
set "HERE=%~dp0"
set "KEY=HKLM\SYSTEM\CurrentControlSet\Services\KlimtModem\Parameters"
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

reg add %KEY% /v Ims /t REG_DWORD /d 0 /f >nul
if errorlevel 1 (
  echo ERROR: could not write the setting - is the driver installed?
  pause
  exit /b 1
)
echo IMS ^(VoLTE registration^) off: 4G internet and SMS over the normal way only.
echo It takes effect after restarting Windows.
choice /c YN /m "Restart now"
if errorlevel 2 exit /b 0
shutdown /r /t 0
