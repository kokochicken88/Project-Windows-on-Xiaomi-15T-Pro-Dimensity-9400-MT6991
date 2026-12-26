@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem uninstall_klimtgpu_v0_9_0.cmd - remove KlimtGpu (run as administrator)
rem   usage: uninstall_klimtgpu_v0_9_0.cmd           remove the driver package from the system
rem          uninstall_klimtgpu_v0_9_0.cmd disable   keep it installed, only disable the GPU0 device
rem Without Windows: put an empty file \klimt\gpu\nowddm on a USB stick or the ESP and start
rem the phone; GPU0 is then hidden from Windows and the driver never loads.
setlocal EnableExtensions
cd /d "%~dp0"
net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: run this from an administrator command prompt
  exit /b 1
)
if /i "%~1"=="disable" (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "$d = Get-PnpDevice -InstanceId 'ACPI\KLMT0010\*' -ErrorAction SilentlyContinue | Select-Object -First 1; if (-not $d) { Write-Host 'GPU0 not present'; exit 0 }; pnputil /disable-device $d.InstanceId; exit $LASTEXITCODE"
  goto :disdone
)
logman stop KlimtDxgBoot -ets >nul 2>&1
logman delete autosession\KlimtDxgBoot >nul 2>&1
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p = Get-WindowsDriver -Online -ErrorAction SilentlyContinue | Where-Object { $_.OriginalFileName -like '*klimtgpu.inf' }; if (-not $p) { Write-Host 'no KlimtGpu package installed'; exit 0 }; foreach ($x in $p) { Write-Host ('removing ' + $x.Driver); pnputil /delete-driver $x.Driver /uninstall /force }"
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu /v ImagePath >nul 2>&1
if not errorlevel 1 reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu /v Start /t REG_DWORD /d 4 /f >nul
reg delete HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers /v DisableAutoAcpiPostDeivce /f >nul 2>&1
echo KlimtGpu removed, service disabled if it was still registered. Reboot Windows.
exit /b 0
:disdone
echo disable done, pnputil exit %errorlevel%
endlocal
