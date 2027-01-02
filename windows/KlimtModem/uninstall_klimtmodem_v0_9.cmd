@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem uninstall_klimtmodem_v0_9.cmd - turn the driver off and remove the network adapter
setlocal EnableExtensions
set "HERE=%~dp0"
set "KEY=HKLM\SYSTEM\CurrentControlSet\Services\KlimtModem\Parameters"
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

reg add %KEY% /v Mode /t REG_DWORD /d 0 /f >nul 2>&1
"%HERE%klimtmodem_inst.exe" remove "Root\KlimtModemNet"
"%HERE%klimtmodem_inst.exe" remove "Root\KlimtModem"
echo.
echo Received SMS stay in %SystemRoot%\KlimtModem\sms (delete the folder if you do not want them).
echo The radio is switched off by the next restart. Please restart Windows.
pause
endlocal
