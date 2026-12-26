@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem video_klimtgpu_v0_9_0.cmd - hardware video decoder menu for KlimtGpu v0.9.0 (double-click, or drop an .ivf file on it)
rem Uses klimtvdec_test_v0_9_0.exe and klimtvdec_small.bin in this folder.  No administrator rights needed.
rem Everything is also written to klimtvdec_test_v0_9_0.txt in this folder.
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0"
set "KV_EXE=%~dp0klimtvdec_test_v0_9_0.exe"
if not exist "%KV_EXE%" (
  echo ERROR: klimtvdec_test_v0_9_0.exe is not in this folder [run this from the package folder]
  pause
  exit /b 1
)
if not "%~1"=="" (
  "%KV_EXE%" play "%~1"
  pause
  exit /b 0
)
:menu
echo.
echo ================ hardware video decoder (KlimtGpu v0.9.0) ================
echo   [vcp5_8k.bin, the 8K clips for 3 to 5, is not part of the repository]
echo   1  is it there? [asks the driver only, does not start the decoder]
echo   2  test: small clips, then 8K if vcp5_8k.bin is found in this folder or in the root of a drive
echo   3  show the 8K VP9 clip in a window for 20 seconds
echo   4  show the 8K AV1 clip
echo   5  show the 8K HEVC clip
echo   6  show your own .ivf file [VP9 or AV1]
echo   7  switch the video decoder off [from the next Windows start]
echo   8  switch it on again [normal]
echo   0  end
set "KV_SEL="
set /p "KV_SEL=choice: "
if not defined KV_SEL exit /b 0
if "%KV_SEL%"=="1" "%KV_EXE%" info
if "%KV_SEL%"=="2" "%KV_EXE%" test
if "%KV_SEL%"=="3" "%KV_EXE%" play vcp5_8k.bin#0 20
if "%KV_SEL%"=="4" "%KV_EXE%" play vcp5_8k.bin#1 20
if "%KV_SEL%"=="5" "%KV_EXE%" play vcp5_8k.bin#2 20
if "%KV_SEL%"=="6" call :own
if "%KV_SEL%"=="7" call :mode 0
if "%KV_SEL%"=="8" call :mode 1
if "%KV_SEL%"=="0" exit /b 0
goto :menu

:own
set "KV_FILE="
set /p "KV_FILE=file (drag it into this window): "
if not defined KV_FILE exit /b 0
set "KV_FILE=%KV_FILE:"=%"
"%KV_EXE%" play "%KV_FILE%"
exit /b 0

:mode
echo   Windows asks for administrator rights now.
powershell -NoProfile -ExecutionPolicy Bypass -Command "try { $p = Start-Process reg.exe -ArgumentList 'add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v VdecMode /t REG_DWORD /d %1 /f' -Verb RunAs -Wait -PassThru; exit $p.ExitCode } catch { exit 1 }"
if errorlevel 1 (echo   NOT saved) else (echo   saved [VdecMode = %1]; restart Windows to use it)
exit /b 0
