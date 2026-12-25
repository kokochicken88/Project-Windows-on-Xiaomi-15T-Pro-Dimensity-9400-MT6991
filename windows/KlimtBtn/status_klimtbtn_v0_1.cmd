@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
setlocal EnableExtensions
set "HERE=%~dp0"
set "OUT=%HERE%klimtbtn_status.txt"
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%status_klimtbtn_v0_1.ps1" -OutFile "%OUT%"
if /i not "%~1"=="nopause" pause
endlocal
