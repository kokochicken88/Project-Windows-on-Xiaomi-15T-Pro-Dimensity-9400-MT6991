@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem mode_klimtbat_v0_1.cmd - set Parameters\Mode and restart Root\KlimtBat (run as administrator)
rem   usage: mode_klimtbat_v0_1.cmd 0   disabled (no hardware access)
rem          mode_klimtbat_v0_1.cmd 1   strict read-only (never clears wrap clock gate)
rem          mode_klimtbat_v0_1.cmd 2   normal (default; clears wrap clock gate if gated)
setlocal EnableExtensions
set HERE=%~dp0
cd /d "%HERE%"

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: run this from an administrator command prompt
  exit /b 1
)

if not "%~1"=="0" if not "%~1"=="1" if not "%~1"=="2" (
  echo usage: mode_klimtbat_v0_1.cmd 0 ^| 1 ^| 2
  exit /b 1
)

reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat\Parameters /v Mode /t REG_DWORD /d %~1 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat /v ImagePath >nul 2>&1
if not errorlevel 1 reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat /v Start /t REG_DWORD /d 3 /f >nul
echo Mode set to %~1 and boot guard cleared.

if exist "%HERE%devcon.exe" (
  echo restarting Root\KlimtBat ...
  "%HERE%devcon.exe" restart "Root\KlimtBat"
) else (
  echo devcon.exe not found next to this script - restarting via pnputil ...
  powershell -NoProfile -ExecutionPolicy Bypass -Command "$d = Get-PnpDevice -InstanceId 'ROOT\KLIMTBAT\*' -ErrorAction SilentlyContinue | Select-Object -First 1; if (-not $d) { Write-Host 'Root\KlimtBat not present'; exit 2 }; pnputil /restart-device $d.InstanceId; exit $LASTEXITCODE"
)
if errorlevel 1 (
  echo restart did not complete - reboot Windows to apply the new mode
  exit /b 0
)

echo waiting 10 s ...
timeout /t 10 /nobreak >nul
call "%HERE%status_klimtbat_v0_1.cmd" nopause
endlocal
