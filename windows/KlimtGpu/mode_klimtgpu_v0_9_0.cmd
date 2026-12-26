@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem mode_klimtgpu_v0_9_0.cmd - set Parameters\Mode and restart the GPU0 device (run as administrator)
rem   usage: mode_klimtgpu_v0_9_0.cmd 0   adapter only (no GPU hardware access)
rem          mode_klimtgpu_v0_9_0.cmd 1   adapter + one hardware self-test (also clears the boot guard)
rem          mode_klimtgpu_v0_9_0.cmd 2   self-test, then the GPU runtime stays up (work executes on the GPU)
setlocal EnableExtensions
cd /d "%~dp0"
net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: run this from an administrator command prompt
  exit /b 1
)
if not "%~1"=="0" if not "%~1"=="1" if not "%~1"=="2" (
  echo usage: mode_klimtgpu_v0_9_0.cmd 0, 1 or 2
  exit /b 1
)
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v Mode /t REG_DWORD /d %~1 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul
reg delete HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v SelfTestAborted /f >nul 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v StartAborts /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v DisabledByAbort /t REG_DWORD /d 0 /f >nul
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu /v ImagePath >nul 2>&1
if not errorlevel 1 reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu /v Start /t REG_DWORD /d 3 /f >nul
echo Mode set to %~1, boot guard and start-abort switch cleared, service Start 3.
powershell -NoProfile -ExecutionPolicy Bypass -Command "$v = (Get-PnpDeviceProperty -InstanceId 'ACPI\KLMT0010\0' -KeyName DEVPKEY_Device_DriverVersion -ErrorAction SilentlyContinue).Data; $p = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters' -ErrorAction SilentlyContinue; $m = 0; if ($p -and $p.ModeUsed) { $m = [int]$p.ModeUsed }; if ($v -and $m -eq 2) { exit 7 } else { exit 0 }"
if errorlevel 7 (
  echo GPU0 has the GPU runtime on [Mode 2]: NOT restarting it live
  echo [that would freeze Windows].  Restart Windows to apply the new mode.
  exit /b 0
)
echo restarting ACPI\KLMT0010 ...
powershell -NoProfile -ExecutionPolicy Bypass -Command "$d = Get-PnpDevice -InstanceId 'ACPI\KLMT0010\*' -ErrorAction SilentlyContinue | Select-Object -First 1; if (-not $d) { Write-Host 'GPU0 not present'; exit 2 }; pnputil /restart-device $d.InstanceId; exit $LASTEXITCODE"
if errorlevel 1 (
  echo restart did not complete - reboot Windows to apply the new mode
  exit /b 0
)
echo waiting 40 s ...
timeout /t 40 /nobreak >nul
call "%~dp0status_klimtgpu_v0_9_0.cmd" nopause
endlocal
