@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem build_klimtaudio_v0_1.cmd - build and test-sign KlimtAudio v0.1 (Release|ARM64) inside EWDK
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_klimtaudio_v0_1.ps1" %*
set RC=%errorlevel%
endlocal & exit /b %RC%
