@echo off
rem SPDX-License-Identifier: MIT
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem uninstall_panvk_v0_16.cmd - remove the PanVK Vulkan driver registration and C:\KlimtGpu\vulkan.
rem Double-click is fine: asks for administrator rights itself.  vulkan-1.dll in System32 is left alone.
setlocal
cd /d "%~dp0"
net session >nul 2>&1
if errorlevel 1 (
  echo Requesting administrator rights...
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs -WorkingDirectory '%~dp0'"
  if errorlevel 1 (echo ERROR: could not elevate - right-click the file and choose "Run as administrator" & pause)
  exit /b
)
set DST=C:\KlimtGpu\vulkan
reg delete HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v "%DST%\panfrost_icd.json" /f >nul 2>&1 && echo registry entry removed
if exist "%DST%\libvulkan_panfrost.dll" del /f "%DST%\libvulkan_panfrost.dll" && echo libvulkan_panfrost.dll removed
if exist "%DST%\panfrost_icd.json" del /f "%DST%\panfrost_icd.json" && echo panfrost_icd.json removed
if exist "%DST%\instance_mode.txt" del /f "%DST%\instance_mode.txt"
rd "%DST%" 2>nul
for %%E in (vulkaninfo.exe vkcube.exe vktest_panvk_v0_16.exe javaw.exe java.exe) do reg delete "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\%%E" /f >nul 2>&1
echo crash-dump settings removed (C:\KlimtGpu\dumps kept)
if exist C:\KlimtGpu\perf\on.txt del /f C:\KlimtGpu\perf\on.txt && echo performance log switched off (C:\KlimtGpu\perf kept)
echo done
echo.
pause
endlocal
