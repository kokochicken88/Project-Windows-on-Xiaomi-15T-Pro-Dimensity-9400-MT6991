@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem uninstall_klimtaudio_v0_1.cmd - remove or disable KlimtAudio (run as administrator)
rem   usage: uninstall_klimtaudio_v0_1.cmd           remove Root\KlimtAudio device and driver package
rem          uninstall_klimtaudio_v0_1.cmd disable   keep package installed, only disable the device
setlocal EnableExtensions
set HERE=%~dp0
cd /d "%HERE%"

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: run this from an administrator command prompt
  exit /b 1
)

if /i "%~1"=="disable" (
  if exist "%HERE%devcon.exe" (
    "%HERE%devcon.exe" disable "Root\KlimtAudio"
  ) else (
    powershell -NoProfile -ExecutionPolicy Bypass -Command "$d = Get-PnpDevice -InstanceId 'ROOT\KLIMTAUDIO\*' -ErrorAction SilentlyContinue | Select-Object -First 1; if (-not $d) { Write-Host 'Root\KlimtAudio not present'; exit 0 }; pnputil /disable-device $d.InstanceId; exit $LASTEXITCODE"
  )
  echo disable done (exit %errorlevel%)
  exit /b 0
)

echo == 1/3 removing Root\KlimtAudio device
if exist "%HERE%devcon.exe" (
  "%HERE%devcon.exe" remove "Root\KlimtAudio"
) else (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-PnpDevice -InstanceId 'ROOT\KLIMTAUDIO\*' -ErrorAction SilentlyContinue | ForEach-Object { pnputil /remove-device $_.InstanceId }"
)

echo == 2/3 removing KlimtAudio driver package(s) from driver store
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p = Get-WindowsDriver -Online -ErrorAction SilentlyContinue | Where-Object { $_.OriginalFileName -like '*klimtaudio.inf' }; if (-not $p) { Write-Host 'no KlimtAudio package installed'; exit 0 }; foreach ($x in $p) { Write-Host ('removing ' + $x.Driver); pnputil /delete-driver $x.Driver /uninstall /force }"

echo == 3/3 disabling residual service entry (if any)
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio /v ImagePath >nul 2>&1
if not errorlevel 1 reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio /v Start /t REG_DWORD /d 4 /f >nul

echo KlimtAudio v0.1 removed.
endlocal
