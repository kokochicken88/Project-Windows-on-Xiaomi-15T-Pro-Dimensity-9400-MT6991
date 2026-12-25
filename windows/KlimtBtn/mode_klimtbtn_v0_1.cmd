@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem mode_klimtbtn_v0_1.cmd - Configure KlimtBtn v0.1 Sleep action / Mode / Torch current
rem Usage (Run as administrator):
rem   mode_klimtbtn_v0_1.cmd sleep       (1x Power -> HID Sleep 0x82 + powercfg SBUTTONACTION=1 Sleep)
rem   mode_klimtbtn_v0_1.cmd displayoff  (1x Power -> HID Sleep 0x82 + powercfg SBUTTONACTION=4 Screen Off)
rem   mode_klimtbtn_v0_1.cmd lock        (1x Power -> HID Win+L Lock)
rem   mode_klimtbtn_v0_1.cmd torch <mA>  (set torch current 25..300 mA, default 150)
rem   mode_klimtbtn_v0_1.cmd mode <0|1|2>
setlocal EnableExtensions
set "HERE=%~dp0"

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: not elevated - run as administrator
  pause
  exit /b 1
)

if /i "%~1"=="sleep" (
  reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v SleepMode /t REG_DWORD /d 0 /f >nul
  powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 1
  powercfg /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 1
  powercfg /setactive SCHEME_CURRENT
  echo Configured: 1x Power -> HID Sleep 0x82 [SBUTTONACTION=1 Sleep]
  goto :show
)
if /i "%~1"=="displayoff" (
  reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v SleepMode /t REG_DWORD /d 0 /f >nul
  powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 4
  powercfg /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 4
  powercfg /setactive SCHEME_CURRENT
  echo Configured: 1x Power -> HID Sleep 0x82 [SBUTTONACTION=4 Turn off display]
  goto :show
)
if /i "%~1"=="lock" (
  reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v SleepMode /t REG_DWORD /d 2 /f >nul
  echo Configured: 1x Power -> HID Win+L Lock
  goto :show
)
if /i "%~1"=="torch" (
  if "%~2"=="" (
    echo ERROR: specify current in mA [25..300]
    exit /b 1
  )
  reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v TorchMa /t REG_DWORD /d %~2 /f >nul
  echo Configured: TorchMa=%~2 mA [clamped to 25..300 mA in driver]
  goto :show
)
if /i "%~1"=="mode" (
  if "%~2"=="" (
    echo ERROR: specify mode 0, 1, or 2
    exit /b 1
  )
  reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v Mode /t REG_DWORD /d %~2 /f >nul
  reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
  reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul
  echo Set Mode=%~2 - re-run install_klimtbtn_v0_1.cmd %~2 or restart device to apply.
  goto :show
)

echo Usage:
echo   mode_klimtbtn_v0_1.cmd sleep
echo   mode_klimtbtn_v0_1.cmd displayoff
echo   mode_klimtbtn_v0_1.cmd lock
echo   mode_klimtbtn_v0_1.cmd torch ^<25..300^>
echo   mode_klimtbtn_v0_1.cmd mode ^<0^|1^|2^>
exit /b 1

:show
timeout /t 1 /nobreak >nul
call "%HERE%status_klimtbtn_v0_1.cmd" nopause
endlocal
