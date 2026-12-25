@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem mode_klimtaudio_v0_1.cmd - set Parameters\Mode and restart Root\KlimtAudio (run as administrator)
rem   usage: mode_klimtaudio_v0_1.cmd 0   virtual audio only (no HW access)
rem          mode_klimtaudio_v0_1.cmd 1   read-only HW probe + virtual audio
rem          mode_klimtaudio_v0_1.cmd 2   full live hardware (SIA9187 speakers + Dual DMIC)
setlocal EnableExtensions
set HERE=%~dp0
cd /d "%HERE%"

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: run this from an administrator command prompt
  exit /b 1
)

if not "%~1"=="0" if not "%~1"=="1" if not "%~1"=="2" (
  echo usage: mode_klimtaudio_v0_1.cmd 0 ^| 1 ^| 2
  exit /b 1
)

reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio\Parameters /v Mode /t REG_DWORD /d %~1 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio /v ImagePath >nul 2>&1
if not errorlevel 1 reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio /v Start /t REG_DWORD /d 3 /f >nul
echo Mode set to %~1 and boot guard cleared.

if exist "%HERE%devcon.exe" (
  echo restarting Root\KlimtAudio ...
  "%HERE%devcon.exe" restart "Root\KlimtAudio"
) else (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "$d = Get-PnpDevice -InstanceId 'ROOT\KLIMTAUDIO\*' -ErrorAction SilentlyContinue | Select-Object -First 1; if (-not $d) { Write-Host 'Root\KlimtAudio not present'; exit 2 }; pnputil /restart-device $d.InstanceId; exit $LASTEXITCODE"
)
if errorlevel 1 (
  echo restart did not complete - reboot Windows to apply the new mode
  exit /b 0
)

echo waiting 10 s ...
timeout /t 10 /nobreak >nul
call "%HERE%status_klimtaudio_v0_1.cmd" nopause
endlocal
