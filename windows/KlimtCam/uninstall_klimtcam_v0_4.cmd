@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
setlocal

net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please right-click and Run as Administrator.
    pause
    exit /b 1
)

echo Stopping and removing KlimtCam service...
sc stop KlimtCam >nul 2>&1
ping -n 2 127.0.0.1 >nul
sc delete KlimtCam >nul 2>&1
if exist "%SystemRoot%\System32\drivers\KlimtCam.sys" del /f /q "%SystemRoot%\System32\drivers\KlimtCam.sys"
echo [OK] KlimtCam removed cleanly.
pause
exit /b 0
