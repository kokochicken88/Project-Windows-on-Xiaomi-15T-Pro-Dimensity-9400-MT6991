@echo off
rem SPDX-License-Identifier: MIT
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem install_panvk_v0_16.cmd - register PanVK (KlimtGpu v0.7.6) as a Vulkan driver for the Vulkan loader (v0.9: vulkan-1.dll always built).
rem Double-click is fine: asks for administrator rights itself and waits for a key at the end.
rem Needed before test_panvk_v0_16.cmd (vulkaninfo / vkcube go through the loader) and for normal
rem Vulkan programs (games); vktest alone loads the DLL directly.
rem   copies libvulkan_panfrost.dll + panfrost_icd.json to C:\KlimtGpu\vulkan
rem   HKLM\SOFTWARE\Khronos\Vulkan\Drivers  "C:\KlimtGpu\vulkan\panfrost_icd.json" = 0
rem   vulkan-1.dll -> C:\Windows\System32 only if none is there yet (programs in this folder use the local copy)
rem v0.16: tries on this GPU how Minecraft's terrain draws are set up fastest (two short tests) and writes the
rem   result to C:\KlimtGpu\vulkan\instance_mode.txt (2 = by the hardware, 1 = short code, 0 = Mesa's code)
rem Log: install_panvk_v0_16.log in this folder.
setlocal
cd /d "%~dp0"
net session >nul 2>&1
if errorlevel 1 (
  echo Requesting administrator rights...
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs -WorkingDirectory '%~dp0'"
  if errorlevel 1 (echo ERROR: could not elevate - right-click the file and choose "Run as administrator" & pause)
  exit /b
)
set LOG=%~dp0install_panvk_v0_16.log
echo install_panvk v0.16  %DATE% %TIME% > "%LOG%"
echo folder: %~dp0 >> "%LOG%"
for %%F in (libvulkan_panfrost.dll panfrost_icd.json vktest_panvk_v0_16.exe) do if not exist "%%F" (call :fail "%%F missing in %~dp0" & goto :end)
set DST=C:\KlimtGpu\vulkan
if not exist "%DST%" mkdir "%DST%"
copy /y libvulkan_panfrost.dll "%DST%\" >> "%LOG%" 2>&1 || (call :fail "copy libvulkan_panfrost.dll failed (in use?)" & goto :end)
copy /y panfrost_icd.json "%DST%\" >> "%LOG%" 2>&1 || (call :fail "copy panfrost_icd.json failed" & goto :end)
reg add HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v "%DST%\panfrost_icd.json" /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1 || (call :fail "registry write failed" & goto :end)
if exist vulkan-1.dll (
  if exist C:\Windows\System32\vulkan-1.dll (
    call :say "vulkan-1.dll already in System32 - left as it is"
  ) else (
    copy /y vulkan-1.dll C:\Windows\System32\ >> "%LOG%" 2>&1 && call :say "vulkan-1.dll copied to System32"
  )
) else (
  call :say "no vulkan-1.dll in this folder (build was run with WITH_LOADER=0)"
)
rem v0.10: crash dumps (Windows Error Reporting LocalDumps, minidump) for the test programs -> C:\KlimtGpu\dumps
if not exist C:\KlimtGpu\dumps mkdir C:\KlimtGpu\dumps
icacls C:\KlimtGpu\dumps /grant *S-1-5-32-545:(OI)(CI)M >> "%LOG%" 2>&1
for %%E in (vulkaninfo.exe vkcube.exe vktest_panvk_v0_16.exe javaw.exe java.exe) do (
  reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\%%E" /v DumpFolder /t REG_EXPAND_SZ /d C:\KlimtGpu\dumps /f >> "%LOG%" 2>&1
  reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\%%E" /v DumpType /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
  reg add "HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\%%E" /v DumpCount /t REG_DWORD /d 5 /f >> "%LOG%" 2>&1
)
call :say "crash dumps for vulkaninfo / vkcube / vktest go to C:\KlimtGpu\dumps"
rem v0.16: per-second performance log of every Vulkan program with a window -> C:\KlimtGpu\perf\<program>_<pid>.txt
rem        delete C:\KlimtGpu\perf\on.txt to switch it off
if not exist C:\KlimtGpu\perf mkdir C:\KlimtGpu\perf
icacls C:\KlimtGpu\perf /grant *S-1-5-32-545:(OI)(CI)M >> "%LOG%" 2>&1
echo performance log on - delete this file to switch it off > C:\KlimtGpu\perf\on.txt
call :say "performance log switched on: C:\KlimtGpu\perf"
rem v0.16: which way of setting up indirect draws works on this GPU
del /f /q "%DST%\instance_mode.txt" >nul 2>&1
set BEST=0
call :say "testing the GPU (a few seconds)..."
call :try 2
if "%TRC%"=="0" (set BEST=2) else (
  call :try 1
)
if "%BEST%"=="0" if "%TRC%"=="0" set BEST=1
>"%DST%\instance_mode.txt" echo %BEST%
if "%BEST%"=="2" call :say "terrain draws: set up by the hardware (best)"
if "%BEST%"=="1" call :say "terrain draws: short code (good; the hardware way did not pass the test)"
if "%BEST%"=="0" call :say "WARNING: both new ways failed the test, Mesa's slow code stays - send install_panvk_v0_16.log"
reg query HKLM\SOFTWARE\Khronos\Vulkan\Drivers >> "%LOG%" 2>&1
call :say "OK: installed, %DST%\panfrost_icd.json registered"
goto :end
:say
echo %~1
echo %~1 >> "%LOG%"
exit /b 0
rem :try N - run vktest's draw test with KGDRM_INSTANCE=N, at most 60 s; TRC = 0 when every draw was right
:try
set KGDRM_INSTANCE=%1
set KGDRM_PERF=0
echo ---- draw test, way %1 >> "%LOG%"
powershell -NoProfile -Command "$p = Start-Process -FilePath '%~dp0vktest_panvk_v0_16.exe' -ArgumentList '--draws-only','%DST%\libvulkan_panfrost.dll' -WorkingDirectory '%~dp0' -NoNewWindow -PassThru -RedirectStandardOutput '%~dp0try%1_out.txt' -RedirectStandardError '%~dp0try%1_err.txt'; $null = $p.Handle; if (-not $p.WaitForExit(60000)) { $p.Kill(); exit 99 }; exit $p.ExitCode"
set TRC=%ERRORLEVEL%
set KGDRM_INSTANCE=
set KGDRM_PERF=
type "%~dp0try%1_out.txt" >> "%LOG%" 2>nul
type "%~dp0try%1_err.txt" >> "%LOG%" 2>nul
echo exit code %TRC% >> "%LOG%"
findstr /c:"G7" /c:"G8" "%~dp0try%1_out.txt" 2>nul
del /q "%~dp0try%1_out.txt" "%~dp0try%1_err.txt" >nul 2>&1
if not "%TRC%"=="0" (
  call :say "way %1 failed (exit code %TRC%) - giving the GPU 20 s to recover"
  timeout /t 20 /nobreak >nul
)
exit /b 0
:fail
echo ERROR: %~1
echo ERROR: %~1 >> "%LOG%"
exit /b 0
:end
echo.
echo Log: %LOG%
pause
endlocal
