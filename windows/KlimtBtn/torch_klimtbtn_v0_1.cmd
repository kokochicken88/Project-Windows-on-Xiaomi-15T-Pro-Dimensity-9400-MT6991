@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem torch_klimtbtn_v0_1.cmd - Manual rear camera Torch LED control (Run as administrator)
rem Usage:
rem   torch_klimtbtn_v0_1.cmd              (toggle ON/OFF)
rem   torch_klimtbtn_v0_1.cmd on [mA]      (turn ON, optional 25..300 mA, default 150)
rem   torch_klimtbtn_v0_1.cmd off          (turn OFF)
rem   torch_klimtbtn_v0_1.cmd toggle
setlocal EnableExtensions
set "HERE=%~dp0"
set "ACT=toggle"
if not "%~1"=="" set "ACT=%~1"

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: not elevated - run as administrator
  pause
  exit /b 1
)

set "CMDVAL="
if /i "%ACT%"=="off"    set "CMDVAL=1"
if /i "%ACT%"=="0"      set "CMDVAL=1"
if /i "%ACT%"=="on"     set "CMDVAL=2"
if /i "%ACT%"=="1"      set "CMDVAL=2"
if /i "%ACT%"=="toggle" set "CMDVAL=3"

if not defined CMDVAL (
  echo Usage: torch_klimtbtn_v0_1.cmd [on [25..300] ^| off ^| toggle]
  exit /b 1
)

if not "%~2"=="" (
  reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v TorchMa /t REG_DWORD /d %~2 /f >nul
)
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters /v TorchCmd /t REG_DWORD /d %CMDVAL% /f >nul
echo Sent Torch command: %ACT% (cmd=%CMDVAL%)
timeout /t 1 /nobreak >nul
call "%HERE%status_klimtbtn_v0_1.cmd" nopause
endlocal
