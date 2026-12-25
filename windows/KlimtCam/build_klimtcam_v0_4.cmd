@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem build_klimtcam_v0_4.cmd - build and test-sign KlimtCam v0.4 (Release|ARM64) inside EWDK
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_klimtcam_v0_4.ps1" %*
set RC=%errorlevel%
endlocal & exit /b %RC%
