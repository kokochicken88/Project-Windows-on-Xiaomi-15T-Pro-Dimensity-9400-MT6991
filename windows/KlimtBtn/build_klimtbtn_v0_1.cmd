@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_klimtbtn_v0_1.ps1" %*
exit /b %errorlevel%
