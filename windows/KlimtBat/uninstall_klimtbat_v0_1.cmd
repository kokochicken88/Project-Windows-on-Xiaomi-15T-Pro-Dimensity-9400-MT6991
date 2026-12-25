@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem uninstall_klimtbat_v0_1.cmd - remove or disable KlimtBat (run as administrator)
rem   usage: uninstall_klimtbat_v0_1.cmd           remove Root\KlimtBat device and driver package
rem          uninstall_klimtbat_v0_1.cmd disable   keep package installed, only disable the device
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
    "%HERE%devcon.exe" disable "Root\KlimtBat"
  ) else (
    powershell -NoProfile -ExecutionPolicy Bypass -Command "$d = Get-PnpDevice -InstanceId 'ROOT\KLIMTBAT\*' -ErrorAction SilentlyContinue | Select-Object -First 1; if (-not $d) { Write-Host 'Root\KlimtBat not present'; exit 0 }; pnputil /disable-device $d.InstanceId; exit $LASTEXITCODE"
  )
  echo disable done (exit %errorlevel%)
  exit /b 0
)

echo == 1/3 removing Root\KlimtBat device
if exist "%HERE%devcon.exe" (
  "%HERE%devcon.exe" remove "Root\KlimtBat"
) else (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-PnpDevice -InstanceId 'ROOT\KLIMTBAT\*' -ErrorAction SilentlyContinue | ForEach-Object { pnputil /remove-device $_.InstanceId }"
)

echo == 2/3 removing KlimtBat driver package(s) from driver store
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p = Get-WindowsDriver -Online -ErrorAction SilentlyContinue | Where-Object { $_.OriginalFileName -like '*klimtbat.inf' }; if (-not $p) { Write-Host 'no KlimtBat package installed'; exit 0 }; foreach ($x in $p) { Write-Host ('removing ' + $x.Driver); pnputil /delete-driver $x.Driver /uninstall /force }"

echo == 3/3 disabling residual service entry (if any)
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat /v ImagePath >nul 2>&1
if not errorlevel 1 reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat /v Start /t REG_DWORD /d 4 /f >nul

echo KlimtBat v0.1 removed.
endlocal
