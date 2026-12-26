@echo off
rem SPDX-License-Identifier: MIT
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem build_panvk_win_v0_14.cmd - double-click on the PC: runs scripts\build_panvk_win_v0_14.sh in WSL (Ubuntu)
rem from this folder.  Result: panvk-klimtgpu-win-v0_14\ next to this file (copy it to the phone).
rem The EWDK ISO must be mounted as E:
cd /d "%~dp0"
wsl --cd "%~dp0." -e bash scripts/build_panvk_win_v0_14.sh
echo.
if exist "%~dp0panvk-klimtgpu-win-v0_14\libvulkan_panfrost.dll" (echo === BUILD OK: panvk-klimtgpu-win-v0_14 is next to this file) else (echo === BUILD FAILED - see the text above)
pause
