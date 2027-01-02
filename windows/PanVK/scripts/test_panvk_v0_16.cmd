@echo off
rem SPDX-License-Identifier: MIT
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem test_panvk_v0_16.cmd - PanVK through the normal Vulkan loader (pIMP G6).  Runs as a normal user (like a game).
rem v0.16: 1b times 32768 small draws the way Minecraft draws its terrain, with each of the three ways of setting them
rem   up (0 = Mesa's code, 1 = short code, 2 = by the hardware) and says which one install_panvk picked.
rem v0.15: vkcube also runs in a big window (1200x2400, 600 frames: the cost of showing full-size frames) and the
rem   per-second performance logs (C:\KlimtGpu\perf, also those of games) are copied into this folder.  In part 1 look at
rem   "100 submit + wait round trips": 828 ms with v0.13 on eight cores, about 20 ms expected now.
rem v0.13: same runs as v0.12; the counters now include MultiSubmits / MultiRefused (KlimtGpu 0.7.8 multi-stream
rem   packets: MultiSubmits must grow, MultiRefused must stay 0).
rem Needs install_panvk_v0_16.cmd first (registers the ICD, puts vulkan-1.dll in System32 if none is there).
rem   1. vktest_panvk_v0_16.exe   direct-ICD regression (transfer, compute, graphics G1-G3, window) - also
rem                              checks the v0.7 render-pass hang does not come back
rem   2. vulkaninfo.exe          through vulkan-1.dll (this folder's copy); --summary into the report,
rem                              the full listing into vulkaninfo_v0_16.txt; loader messages (VK_LOADER_DEBUG)
rem   3. vkcube.exe              the Khronos spinning cube: 1500 frames in a 480x480 window, timed
rem   4. KlimtGpu counters + TDR snapshot
rem   5. memory speed and GPU clock (needs the package-klimtgpu-v0_9_1 folder next to this one)
rem Every program is stopped after 180 s if it hangs.  Result: panvk_test_v0_16.txt.
setlocal EnableExtensions
cd /d "%~dp0"
set OUT=%~dp0panvk_test_v0_16.txt
set KEY=HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters
del /q "%~dp0run*_out.txt" "%~dp0run*_err.txt" "%~dp0vulkaninfo_v0_16.txt" "%~dp0kgdrm_v0_16*.log" "%~dp0*.dmp" >nul 2>&1
del /q C:\KlimtGpu\dumps\*.dmp >nul 2>&1
del /q "%~dp0perf_*.txt" >nul 2>&1
echo panvk test v0.16  %DATE% %TIME% > "%OUT%"
tasklist /fi "imagename eq javaw.exe" 2>nul | findstr /i "javaw.exe" >nul
if not errorlevel 1 (
  echo.
  echo  *** Minecraft is still running.  It shares the GPU with these tests and makes them slow.  Close it now.
  echo.
  pause
)
tasklist /fi "imagename eq javaw.exe" 2>nul | findstr /i "javaw.exe" >nul
if not errorlevel 1 (echo NOTE: javaw.exe was running during the tests >> "%OUT%")
echo ---- files >> "%OUT%"
for %%F in (libvulkan_panfrost.dll vulkan-1.dll vkcube.exe vulkaninfo.exe) do (
  if exist "%%F" (certutil -hashfile "%%F" SHA256 | findstr /v "CertUtil" >> "%OUT%") else (echo %%F MISSING >> "%OUT%")
)
echo ---- loader setup >> "%OUT%"
reg query HKLM\SOFTWARE\Khronos\Vulkan\Drivers >> "%OUT%" 2>&1
if exist C:\Windows\System32\vulkan-1.dll (
  powershell -NoProfile -Command "$f = Get-Item C:\Windows\System32\vulkan-1.dll; 'System32\vulkan-1.dll: {0}  {1} bytes  {2}' -f $f.VersionInfo.FileVersion, $f.Length, $f.LastWriteTime" >> "%OUT%" 2>&1
) else (
  echo System32\vulkan-1.dll: none - run install_panvk_v0_16.cmd for programs outside this folder >> "%OUT%"
)
set MESA_LOG=stderr

echo [1/4] vktest (a window with a rotating triangle opens for about 10 seconds)...
echo ---- 1. vktest_panvk_v0_16.exe (direct ICD) >> "%OUT%"
set PANVK_DEBUG=startup
call :run 1 "%~dp0vktest_panvk_v0_16.exe" "'%~dp0libvulkan_panfrost.dll'"
set PANVK_DEBUG=
echo ---- 1b. draw set-up: 0 = Mesa's code, 1 = short code, 2 = by the hardware >> "%OUT%"
if exist C:\KlimtGpu\vulkan\instance_mode.txt (
  set /p IMODE=<C:\KlimtGpu\vulkan\instance_mode.txt
) else (set IMODE=none, run install_panvk_v0_16.cmd)
echo in use: %IMODE% >> "%OUT%"
set KGDRM_PERF=0
for %%M in (0 1 2) do (
  echo        way %%M...
  call :draws %%M
)
set KGDRM_PERF=

echo [2/4] vulkaninfo...
echo ---- 2. vulkaninfo --summary (VK_LOADER_DEBUG=error,warn,driver) >> "%OUT%"
set VK_LOADER_DEBUG=error,warn,driver
call :run 2 "%~dp0vulkaninfo.exe" "'--summary'"
set VK_LOADER_DEBUG=
powershell -NoProfile -Command "$p = Start-Process -FilePath '%~dp0vulkaninfo.exe' -WorkingDirectory '%~dp0' -NoNewWindow -PassThru -RedirectStandardOutput '%~dp0vulkaninfo_v0_16.txt' -RedirectStandardError '%~dp0run2b_err.txt'; $null = $p.Handle; if (-not $p.WaitForExit(180000)) { $p.Kill(); exit 99 }; exit $p.ExitCode"
echo full vulkaninfo exit code %ERRORLEVEL% (listing in vulkaninfo_v0_16.txt) >> "%OUT%"
findstr /c:"fillModeNonSolid" /c:"multiDrawIndirect " /c:"shaderDrawParameters" /c:"synchronization2 " /c:"pushDescriptor " /c:"dynamicRendering " "%~dp0vulkaninfo_v0_16.txt" >> "%OUT%" 2>&1

echo [3/4] vkcube (1500 frames in a 480x480 window)...
echo ---- 3. vkcube --c 1500 --width 480 --height 480 --suppress_popups >> "%OUT%"
call :cube 3 1500 120 480 480
set CUBE_RC=%ERRORLEVEL%
if "%CUBE_RC%"=="99" (
  echo vkcube hung.  Waiting 45 s for the GPU to recover...
  timeout /t 45 /nobreak >nul
)
echo [4/4] vkcube (600 frames in a 1200x2400 window)...
echo ---- 3b. vkcube --c 600 --width 1200 --height 2400 --suppress_popups >> "%OUT%"
call :cube 4 600 120 1200 2400
goto aftertrace
:aftertrace
echo ---- performance logs (C:\KlimtGpu\perf) >> "%OUT%"
for %%F in (C:\KlimtGpu\perf\*_*.txt) do copy /y "%%F" "%~dp0perf_%%~nxF" >nul 2>&1
dir "%~dp0perf_*.txt" | findstr /i ".txt" >> "%OUT%" 2>&1
echo ---- Minecraft settings and mods >> "%OUT%"
for /d %%V in (C:\KlimtGpu\minecraft\.minecraft\versions\*) do call :mc "%%~V"
echo ---- kgdrm logs >> "%OUT%"
dir "%~dp0kgdrm_v0_16*.log" | findstr /i ".log" >> "%OUT%" 2>&1
echo ---- crash dumps (C:\KlimtGpu\dumps) >> "%OUT%"
copy /y C:\KlimtGpu\dumps\*.dmp "%~dp0" >nul 2>&1
dir /b "%~dp0*.dmp" >> "%OUT%" 2>&1

echo waiting 11 s for the KlimtGpu counters...
timeout /t 11 /nobreak >nul
echo ---- 4. KlimtGpu counters >> "%OUT%"
for %%V in (Version RunActive RunGpuSubmits MultiSubmits MultiRefused RunSlotStarts RunMmuFaults RunFaultStatus RunFaultAddrLo RunFaultAddrHi RunCsFault RunCsFaultInfo RunCsFatal RunCsFatalInfo RunTilerOom GpuCacheUsed GpuCacheFail NcPtes RunCleanFails RunRingFull TdrResets TdrSnapCount PteWrites LastFence LastSubmitted) do (
  reg query %KEY% /v %%V 2>nul | findstr /i %%V >> "%OUT%"
)
echo ---- KlimtGpu TDR snapshot (only if a TDR happened since boot) >> "%OUT%"
reg query %KEY% /v TdrSnap >> "%OUT%" 2>&1
echo ---- 5. memory speed (klimtgpu_info mem, from the KlimtGpu package) >> "%OUT%"
set KGI=
for %%R in ("%~dp0.." "D:" "C:" "C:\KlimtGpu") do for /d %%D in ("%%~R\package-klimtgpu-v*") do for %%E in ("%%~D\klimtgpu_info_v*.exe") do set "KGI=%%~E"
if not defined KGI (echo not measured: no package-klimtgpu-v... folder found >> "%OUT%" & goto :nomem)
echo %KGI% >> "%OUT%"
echo measuring the memory speed...
"%KGI%" mem <nul >> "%OUT%" 2>&1
"%KGI%" freq <nul >> "%OUT%" 2>&1
:nomem
type "%OUT%"
echo.
echo Done.  Everything is in this folder (txt, perf logs, bmp, .dmp files).
pause
endlocal
exit /b 0

rem :cube N frames seconds width height - vkcube, timed; stdout+stderr into the report; exit code 99 = killed
:cube
powershell -NoProfile -Command "$w = [Diagnostics.Stopwatch]::StartNew(); $p = Start-Process -FilePath '%~dp0vkcube.exe' -ArgumentList '--c','%2','--width','%4','--height','%5','--suppress_popups' -WorkingDirectory '%~dp0' -PassThru -RedirectStandardOutput '%~dp0run%1_out.txt' -RedirectStandardError '%~dp0run%1_err.txt'; $null = $p.Handle; if (-not $p.WaitForExit(%3 * 1000)) { $p.Kill(); 'vkcube: killed after %3 s'; exit 99 }; $s = $w.Elapsed.TotalSeconds; 'vkcube: exit code {0}, {1:N1} s for %2 frames = {2:N1} FPS (includes start-up)' -f $p.ExitCode, $s, (%2 / $s); exit $p.ExitCode" >> "%OUT%" 2>&1
set CRC=%ERRORLEVEL%
type "%~dp0run%1_out.txt" >> "%OUT%" 2>nul
echo -- vkcube stderr >> "%OUT%"
type "%~dp0run%1_err.txt" >> "%OUT%" 2>nul
exit /b %CRC%

rem :mc folder - the settings that matter for the frame rate, and the mods
:mc
if not exist "%~1\options.txt" exit /b 0
echo %~nx1 >> "%OUT%"
findstr /b "renderDistance simulationDistance maxFps enableVsync graphics preferredGraphics mipmapLevels ao:" "%~1\options.txt" >> "%OUT%" 2>nul
dir /b "%~1\mods" >> "%OUT%" 2>nul
exit /b 0

rem :draws N - vktest's draw test with KGDRM_INSTANCE=N
:draws
set KGDRM_INSTANCE=%1
echo -- way %1 >> "%OUT%"
call :run 1d%1 "%~dp0vktest_panvk_v0_16.exe" "'--draws-only','%~dp0libvulkan_panfrost.dll'" quiet
set KGDRM_INSTANCE=
findstr /c:"G7" /c:"G8" /c:"RESULT" "%~dp0run1d%1_out.txt" >> "%OUT%" 2>nul
echo exit code %RC% >> "%OUT%"
if not "%RC%"=="0" (
  type "%~dp0run1d%1_err.txt" >> "%OUT%" 2>nul
  timeout /t 20 /nobreak >nul
)
exit /b 0

rem :run N exe "'arg','arg'" - start, wait at most 180 s, append stdout + stderr + exit code to the report
:run
powershell -NoProfile -Command "$p = Start-Process -FilePath '%~2' -ArgumentList %~3 -WorkingDirectory '%~dp0' -NoNewWindow -PassThru -RedirectStandardOutput '%~dp0run%1_out.txt' -RedirectStandardError '%~dp0run%1_err.txt'; $null = $p.Handle; if (-not $p.WaitForExit(180000)) { $p.Kill(); exit 99 }; exit $p.ExitCode"
set RC=%ERRORLEVEL%
if "%~4"=="quiet" exit /b 0
type "%~dp0run%1_out.txt" >> "%OUT%" 2>nul
echo -- stderr >> "%OUT%"
type "%~dp0run%1_err.txt" >> "%OUT%" 2>nul
echo exit code %RC% (99 = killed after 180 s) >> "%OUT%"
exit /b 0
