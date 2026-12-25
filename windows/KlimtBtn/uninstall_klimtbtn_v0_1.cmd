@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem uninstall_klimtbtn_v0_1.cmd - safely turn off Torch and remove Root\KlimtBtn
setlocal EnableExtensions
set "HERE=%~dp0"

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: not elevated - run as administrator
  pause
  exit /b 1
)

echo == 1/2 Turning off rear Torch if active...
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v TorchCmd /t REG_DWORD /d 1 /f >nul 2>&1
timeout /t 1 /nobreak >nul

echo == 2/2 Removing Root\KlimtBtn device...
if exist "%HERE%klimtbtn_inst.exe" (
  "%HERE%klimtbtn_inst.exe" remove "Root\KlimtBtn"
) else (
  echo WARNING: klimtbtn_inst.exe not found next to script
)

echo Done.
pause
endlocal
