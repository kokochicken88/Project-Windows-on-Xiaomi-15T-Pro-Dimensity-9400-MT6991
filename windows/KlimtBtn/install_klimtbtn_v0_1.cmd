@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem install_klimtbtn_v0_1.cmd - run ON THE PHONE in Windows (Run as administrator)
rem Optional arg: 2 (active buttons + torch, default), 1 (strict read-only probe), 0 (disabled)
setlocal EnableExtensions
set "HERE=%~dp0"
set "KB_MODE=2"
if not "%~1"=="" set "KB_MODE=%~1"

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: not elevated - long-press this file and choose "Run as administrator"
  pause
  exit /b 1
)

if not "%KB_MODE%"=="0" if not "%KB_MODE%"=="1" if not "%KB_MODE%"=="2" (
  echo ERROR: invalid mode "%KB_MODE%" - use 0, 1, or 2
  pause
  exit /b 1
)

for %%f in (KlimtBtn.sys KlimtBtn.inf klimtbtn.cat klimt_test_2020.cer klimtbtn_inst.exe) do (
  if not exist "%HERE%%%f" (
    echo ERROR: %%f is missing next to this script
    pause
    exit /b 1
  )
)

echo == 1/5 Trusting test signing certificate...
certutil -f -addstore Root "%HERE%klimt_test_2020.cer" >nul
if errorlevel 1 (
  echo ERROR: certutil Root failed
  pause
  exit /b 1
)
certutil -f -addstore TrustedPublisher "%HERE%klimt_test_2020.cer" >nul
if errorlevel 1 (
  echo ERROR: certutil TrustedPublisher failed
  pause
  exit /b 1
)

echo == 2/5 Pre-configuring Mode=%KB_MODE%, TorchMa=150, TorchMaxSec=600, SleepMode=0...
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v Mode /t REG_DWORD /d %KB_MODE% /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v SleepMode /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v TorchMa /t REG_DWORD /d 150 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v TorchMaxSec /t REG_DWORD /d 600 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v TorchCmd /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul

echo == 3/5 Installing / updating Root\KlimtBtn [VHF HID + MT6379 Torch]...
"%HERE%klimtbtn_inst.exe" install "%HERE%KlimtBtn.inf" "Root\KlimtBtn"
if errorlevel 1 (
  echo ERROR: klimtbtn_inst.exe failed with exit code %errorlevel%
  pause
  exit /b 1
)

echo == 4/5 Waiting 4 seconds for hardware probe and configuring Windows Sleep button policy...
timeout /t 4 /nobreak >nul
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p='HKLM:\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters'; $k=Get-ItemProperty -Path $p -ErrorAction SilentlyContinue; $s3=0; $ao=0; if ($k) { if ($null -ne $k.CapS3) { $s3=[int]$k.CapS3 }; if ($null -ne $k.CapAoAc) { $ao=[int]$k.CapAoAc } }; if ($s3 -eq 1 -or $ao -eq 1) { Write-Host '   Platform supports ACPI Sleep/Modern Standby -> setting SBUTTONACTION=1 [Sleep]'; powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 1; powercfg /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 1 } else { Write-Host '   Platform has no ACPI S3/S0ix -> setting SBUTTONACTION=4 [Turn off display] for 1x Power sleep/wake'; powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 4; powercfg /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS SBUTTONACTION 4 }; powercfg /setactive SCHEME_CURRENT"

echo == 5/5 Collecting KlimtBtn v0.1 live status...
call "%HERE%status_klimtbtn_v0_1.cmd" nopause
echo.
echo Usage on phone:
echo   - Volume Up / Volume Down        : Volume + / Volume - [hold for repeat]
echo   - Power 1x short press           : Sleep / Wake screen
echo   - Power 2x quick short presses   : Toggle rear camera Torch ON / OFF [150 mA safe]
echo   - Power long press [>0.55 s]     : Ignored [safe for force reboot]
echo   - Manual torch test              : torch_klimtbtn_v0_1.cmd on / off / toggle
pause
endlocal
