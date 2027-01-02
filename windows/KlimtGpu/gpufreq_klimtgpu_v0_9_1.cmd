@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem gpufreq_klimtgpu_v0_9_1.cmd - GPU frequency menu for KlimtGpu v0.9.1 (double-click)
rem Uses klimtgpu_info_v0_9_1.exe in this folder.  Administrator rights are only needed to keep a chosen
rem frequency for the next Windows starts.
setlocal EnableExtensions
cd /d "%~dp0"
set KG_EXE=%~dp0klimtgpu_info_v0_9_1.exe
if not exist "%KG_EXE%" (
  echo ERROR: klimtgpu_info_v0_9_1.exe is not in this folder [run this from the package folder]
  pause
  exit /b 1
)
if /i "%~1"=="noadmin" goto :menu
net session >nul 2>&1
if not errorlevel 1 goto :menu
echo Requesting administrator rights...
powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs -WorkingDirectory '%~dp0'"
if not errorlevel 1 exit /b
echo No administrator rights: changes work, but are gone after a restart.
:menu
echo.
echo ================ GPU frequency (KlimtGpu v0.9.1) ================
echo   1  show the frequency now, and whether it is really reached
echo   2  watch for 3 minutes while a game runs [writes klimtgpu_freq_watch.txt]
echo   3  set a frequency in MHz
echo   4  automatic again
echo   5  list all levels
echo   6  measure the memory speed [writes klimtgpu_mem.txt]
echo   7  never change the clock, only watch [from the next restart]
echo   8  change the clock again [normal; from the next restart]
echo   9  GPU caches off [slow, as before v0.9.1: only if the picture is wrong; from the next restart]
echo   10 GPU caches on [normal; from the next restart]
echo   0  end
set KG_SEL=
set /p KG_SEL=choice: 
if "%KG_SEL%"=="1" "%KG_EXE%" freq
if "%KG_SEL%"=="2" "%KG_EXE%" freq watch 180
if "%KG_SEL%"=="3" call :setfreq
if "%KG_SEL%"=="4" "%KG_EXE%" freq auto
if "%KG_SEL%"=="5" "%KG_EXE%" freq list
if "%KG_SEL%"=="6" "%KG_EXE%" mem
if "%KG_SEL%"=="7" call :control 0
if "%KG_SEL%"=="8" call :control 1
if "%KG_SEL%"=="9" call :cache 0
if "%KG_SEL%"=="10" call :cache 7
if "%KG_SEL%"=="0" exit /b 0
if "%KG_SEL%"=="" exit /b 0
goto :menu

:setfreq
echo   338 to 1612 MHz.  Automatic uses 962 [about 6 W at full load]; 1612 is about 16 W, so it heats up fast.
set KG_MHZ=
set /p KG_MHZ=MHz: 
if "%KG_MHZ%"=="" exit /b 0
"%KG_EXE%" freq set %KG_MHZ%
exit /b 0

:control
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v GpuFreqControl /t REG_DWORD /d %1 /f >nul
if errorlevel 1 (echo   NOT saved: administrator rights are needed) else (echo   saved [GpuFreqControl = %1]; restart Windows to use it)
exit /b 0

:cache
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v GpuCache /t REG_DWORD /d %1 /f >nul
if errorlevel 1 (echo   NOT saved: administrator rights are needed) else (echo   saved [GpuCache = %1]; restart Windows to use it)
exit /b 0
