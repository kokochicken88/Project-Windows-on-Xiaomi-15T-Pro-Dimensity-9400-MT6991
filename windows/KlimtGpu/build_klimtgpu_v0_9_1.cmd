@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem build_klimtgpu_v0_9_1.cmd - run in the EWDK window (LaunchBuildEnv.cmd), from this folder.
rem   usage: build_klimtgpu_v0_9_1.cmd [-Firmware C:\path\mali_csffw.bin]
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_klimtgpu_v0_9_1.ps1" %*
exit /b %errorlevel%
