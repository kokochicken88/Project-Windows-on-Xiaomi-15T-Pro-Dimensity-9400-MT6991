@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0status_klimtspt_v0_1.ps1"
if /I "%~1" NEQ "nopause" (
    echo %CMDCMDLINE% | find /I "/c" >nul && pause
)
exit /b 0
