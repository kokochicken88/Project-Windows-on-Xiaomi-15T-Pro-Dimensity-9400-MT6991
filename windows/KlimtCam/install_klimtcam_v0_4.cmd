@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
setlocal
cd /d "%~dp0"

net session >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Please right-click and Run as Administrator.
    pause
    exit /b 1
)

echo ============================================================
echo   KlimtCam v0.4 - camera kernel driver setup
echo   Xiaomi 15T Pro (MT6991) Windows 11 ARM64
echo ============================================================

if exist "klimt_test_2020.cer" (
    echo [1/4] Installing test signing certificate to Root and TrustedPublisher...
    certutil -addstore -f Root "klimt_test_2020.cer" >nul 2>&1
    certutil -addstore -f TrustedPublisher "klimt_test_2020.cer" >nul 2>&1
)

echo [2/4] Stopping previous KlimtCam service if present...
sc stop KlimtCam >nul 2>&1
ping -n 2 127.0.0.1 >nul
sc delete KlimtCam >nul 2>&1
ping -n 2 127.0.0.1 >nul

echo [3/4] Copying KlimtCam.sys v0.4 to System32\drivers...
copy /y "%~dp0KlimtCam.sys" "%SystemRoot%\System32\drivers\KlimtCam.sys"
if errorlevel 1 (
    echo [ERROR] Failed to copy KlimtCam.sys.
    pause
    exit /b 1
)

echo [4/4] Creating and starting KlimtCam v0.4 kernel service (demand start)...
sc create KlimtCam type= kernel start= demand binPath= "\SystemRoot\System32\drivers\KlimtCam.sys" DisplayName= "KlimtCam MT6991 Camera Driver"
if errorlevel 1 (
    echo [ERROR] sc create failed.
    pause
    exit /b 1
)

sc start KlimtCam
if errorlevel 1 (
    echo [ERROR] sc start KlimtCam failed. Ensure test signing is enabled (bcdedit /set testsigning on).
    pause
    exit /b 1
)

echo.
echo [OK] KlimtCam v0.4 driver is RUNNING!
echo The driver only offers IOCTLs (KlimtCamIoctl_v0_2.h); a capture program is not included.
pause
exit /b 0
