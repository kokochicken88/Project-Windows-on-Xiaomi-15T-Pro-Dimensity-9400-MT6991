@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem KlimtCpuFreq v0.1 build (ASCII). Run INSIDE the EWDK window (E:\LaunchBuildEnv.cmd).
cd /d "%~dp0"
where msbuild.exe 1>nul 2>nul
if errorlevel 1 goto nomsbuild
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_klimtcpufreq_v0_1.ps1" %*
exit /b %ERRORLEVEL%
:nomsbuild
echo ERROR: msbuild not found. Run E:\LaunchBuildEnv.cmd first, then run this script in THAT window.
exit /b 1
