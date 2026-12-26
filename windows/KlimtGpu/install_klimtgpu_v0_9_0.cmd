@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem install_klimtgpu_v0_9_0.cmd - install KlimtGpu v0.9.0 on klimt (run in Windows, as administrator,
rem from the package-klimtgpu-v0_9_0 folder).   usage: install_klimtgpu_v0_9_0.cmd [0, 1 or 2]
rem   2 (default in v0.9.0) = adapter + the v0.6 self-test, then the GPU runtime stays up: the GPU stays
rem     powered, the CSF MCU stays booted and submitted work runs on the Mali (kmtest_klimtgpu_v0_9_0.exe);
rem   1 = adapter + ONE hardware self-test 5 s after the adapter starts, GPU off again (v0.6 behaviour);
rem   0 = adapter only, GPU hardware untouched.
rem GPU frequency (v0.9.0, Parameters, not set here): GpuFreqLevel = level 0..51 (absent = automatic),
rem   GpuFreqControl = 0 (never change the clock, only watch).  gpufreq_klimtgpu_v0_9_0.cmd sets the level.
rem Options (Parameters, not set here): VaBits48 = 1 (48-bit VA fallback), ApertureCoherent = 1
rem   (aperture segment reported cache coherent, v0.6 value) - only if a v0.9.0 adapter start fails.
rem Also: GraphicsDrivers\DisableAutoAcpiPostDeivce = 1 (without it dxgkrnl makes GPU0 the boot display
rem device and refuses the start), the boot trace (4 boots, flushed every second), service Start 3 (also
rem when the same package was installed before), short power-button press = clean shutdown.
rem A DxgKrnl ETW trace runs during the install and is saved as klimtgpu_install.etl in this folder.
rem v0.9.0: double-click is fine (asks for administrator rights itself, waits for a key at the end).
rem   If GPU0 has the GPU runtime on (Mode 2 in use; v0.7.0/0.7.1: runtime thread stuck holding RunLock; v0.7.2:
rem   runtime stop path not yet proven on the phone), GPU0 is not restarted live.  Then this script sets Mode 0, stages the package, registers
rem   a one-time logon task that runs this script again ("2 resume"), and restarts Windows.  After the
rem   restart and logon the install continues by itself.
setlocal EnableExtensions
cd /d "%~dp0"
net session >nul 2>&1
if errorlevel 1 (
  echo Requesting administrator rights...
  if "%~1"=="" (
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs -WorkingDirectory '%~dp0'"
  ) else (
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -ArgumentList '%*' -Verb RunAs -WorkingDirectory '%~dp0'"
  )
  if errorlevel 1 (echo ERROR: could not get administrator rights & pause)
  exit /b
)
set KG_MODE=%~1
if "%KG_MODE%"=="" set KG_MODE=2
if not "%KG_MODE%"=="0" if not "%KG_MODE%"=="1" if not "%KG_MODE%"=="2" (
  echo ERROR: mode must be 0, 1 or 2
  pause
  exit /b 1
)
set KG_TASK=KlimtGpuInstallResume
set KG_RESUMECMD=C:\KlimtGpu\klimtgpu_install_resume.cmd
if /i "%~2"=="resume" (
  echo === resumed after the restart
  schtasks /delete /tn %KG_TASK% /f >nul 2>&1
  del /f /q "%KG_RESUMECMD%" >nul 2>&1
)
for %%F in (KlimtGpu.sys KlimtGpuUmd.dll KlimtGpu.inf klimtgpu.cat klimtgpu_csffw.bin klimt_test_2020.cer kmtest_klimtgpu_v0_9_0.exe) do (
  if not exist "%%F" (
    echo ERROR: %%F missing in this folder
    pause
    exit /b 1
  )
)
echo === KlimtGpu v0.9.0 install, mode %KG_MODE%

echo --- test signing state
bcdedit /enum {current} | findstr /i "testsigning nointegritychecks"
echo     (KlimtXhci/KlimtUfs already load with the same certificate, so this should be fine)

echo --- GPU0 device
powershell -NoProfile -ExecutionPolicy Bypass -Command "$d = Get-PnpDevice -InstanceId 'ACPI\KLMT0010\*' -ErrorAction SilentlyContinue | Where-Object { $_.Present }; if ($d) { $d | Format-Table -AutoSize InstanceId,Status,Class,FriendlyName | Out-String -Width 200 | Write-Host; exit 0 } else { exit 3 }"
set KG_PRESENT=1
if errorlevel 3 set KG_PRESENT=0
if "%KG_PRESENT%"=="0" goto :nostuck
echo --- is the GPU runtime on (Mode 2 in use)? then GPU0 is not restarted live
powershell -NoProfile -ExecutionPolicy Bypass -Command "$v = (Get-PnpDeviceProperty -InstanceId 'ACPI\KLMT0010\0' -KeyName DEVPKEY_Device_DriverVersion -ErrorAction SilentlyContinue).Data; $p = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters' -ErrorAction SilentlyContinue; $m = 0; if ($p -and $p.ModeUsed) { $m = [int]$p.ModeUsed }; Write-Host ('    GPU0 driver ' + $v + ', mode in use ' + $m); if ($v -and $m -eq 2) { exit 7 } else { exit 0 }"
if not errorlevel 7 goto :nostuck
echo.
echo     YES - the GPU runtime is on [v0.7.0/0.7.1: stuck thread; v0.7.2+: the runtime stop path is not
echo     yet proven on the phone]: GPU0 is not restarted live, the switch happens at a Windows restart.
echo     Setting Mode 0, staging the new package, and continuing automatically after a restart.
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v Mode /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul
certutil -addstore -f Root klimt_test_2020.cer >nul
certutil -addstore -f TrustedPublisher klimt_test_2020.cer >nul
pnputil /add-driver KlimtGpu.inf
if not exist C:\KlimtGpu mkdir C:\KlimtGpu
> "%KG_RESUMECMD%" echo @call "%~f0" %KG_MODE% resume
schtasks /create /tn %KG_TASK% /sc onlogon /rl highest /it /ru "%USERDOMAIN%\%USERNAME%" /tr "%KG_RESUMECMD%" /f
if errorlevel 1 (
  echo.
  echo     The logon task could not be created: after the restart, double-click
  echo     install_klimtgpu_v0_9_0.cmd once more yourself.
)
echo.
echo === Press any key to restart Windows now.  After the restart, log on: the install continues
echo     by itself in a new window.  [If the restart hangs, hold the power button; it still works.]
pause >nul
shutdown /r /t 0
exit /b 0
:nostuck
if "%KG_PRESENT%"=="0" (
  echo NOTE: GPU0 is NOT present in this boot - the package can only be staged now.
  echo       Windows does NOT switch an already installed GPU0 to the new package by itself:
  echo       run this install AGAIN in a boot where GPU0 is present
  echo       [\klimt\gpu\mali_csffw.bin on the EFI system partition, no nowddm file].
)

echo --- trust the test certificate
certutil -addstore -f Root klimt_test_2020.cer >nul
if errorlevel 1 echo WARNING: certutil Root failed
certutil -addstore -f TrustedPublisher klimt_test_2020.cer >nul
if errorlevel 1 echo WARNING: certutil TrustedPublisher failed

echo --- GraphicsDrivers\DisableAutoAcpiPostDeivce = 1 (GPU0 must not become the boot display device)
reg add HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers /v DisableAutoAcpiPostDeivce /t REG_DWORD /d 1 /f >nul
if errorlevel 1 (
  echo ERROR: could not write DisableAutoAcpiPostDeivce
  exit /b 1
)

echo --- parameters (Mode %KG_MODE%, boot guard cleared)
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v Mode /t REG_DWORD /d %KG_MODE% /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul
reg delete HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v SelfTestAborted /f >nul 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v StartAborts /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v DisabledByAbort /t REG_DWORD /d 0 /f >nul
reg delete HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v DdiTrace /f >nul 2>&1
reg delete HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v DdiTraceCount /f >nul 2>&1

echo --- display state before install (klimtgpu_before.txt)
sc query BasicDisplay > "%~dp0klimtgpu_before.txt" 2>&1
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.Service -eq 'BasicDisplay' -or $_.Class -eq 'Display' -or $_.Class -eq 'Monitor' } | Format-Table -AutoSize InstanceId,Status,Class,Service,FriendlyName | Out-String -Width 220" >> "%~dp0klimtgpu_before.txt" 2>&1
echo --- DxgKrnl trace start
logman stop KlimtGpuInst -ets >nul 2>&1
logman start KlimtGpuInst -p {802EC45A-1E99-4B83-9920-87C98277BA9D} 0xFFFFFFFFFFFFFFFF 5 -o "%~dp0klimtgpu_install.etl" -bs 256 -nb 64 256 -max 128 -ets
if errorlevel 1 echo WARNING: trace not started (install continues)

echo --- DxgKrnl boot trace (autologger KlimtDxgBoot: last 4 boots kept, buffers flushed every second)
logman delete autosession\KlimtDxgBoot >nul 2>&1
del /q %SystemRoot%\System32\LogFiles\WMI\KlimtDxgBoot.etl* >nul 2>&1
logman create trace autosession\KlimtDxgBoot -p {802EC45A-1E99-4B83-9920-87C98277BA9D} 0xFFFFFFFFFFFFFFFF 5 -o %SystemRoot%\System32\LogFiles\WMI\KlimtDxgBoot.etl -max 64 >nul
if errorlevel 1 echo WARNING: boot trace not created (install continues)
reg add HKLM\SYSTEM\CurrentControlSet\Control\WMI\Autologger\KlimtDxgBoot /v FileMax /t REG_DWORD /d 4 /f >nul 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Control\WMI\Autologger\KlimtDxgBoot /v FlushTimer /t REG_DWORD /d 1 /f >nul 2>&1
reg add HKLM\SYSTEM\CurrentControlSet\Control\WMI\Autologger\KlimtDxgBoot /v Start /t REG_DWORD /d 1 /f >nul 2>&1
echo --- DxgKrnl Operational event log on
wevtutil sl Microsoft-Windows-DxgKrnl/Operational /e:true >nul 2>&1
echo --- short press of the power button = clean shutdown (also with a black screen)
powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS PBUTTONACTION 3 >nul 2>&1
powercfg /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS PBUTTONACTION 3 >nul 2>&1
powercfg /setactive SCHEME_CURRENT >nul 2>&1

echo --- pnputil /add-driver /install
pnputil /add-driver KlimtGpu.inf /install
set KG_RC=%errorlevel%
echo     pnputil exit %KG_RC%
rem pnputil does not rerun AddService when this exact package was installed before: set Start 3 here
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu /v ImagePath >nul 2>&1
if not errorlevel 1 reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu /v Start /t REG_DWORD /d 3 /f >nul

if "%KG_PRESENT%"=="0" goto :staged
echo --- waiting 5 s
timeout /t 5 /nobreak >nul
echo --- which driver GPU0 runs now (must be 0.9.0.0)
powershell -NoProfile -ExecutionPolicy Bypass -Command "$v = (Get-PnpDeviceProperty -InstanceId 'ACPI\KLMT0010\0' -KeyName DEVPKEY_Device_DriverVersion -ErrorAction SilentlyContinue).Data; $i = (Get-PnpDeviceProperty -InstanceId 'ACPI\KLMT0010\0' -KeyName DEVPKEY_Device_DriverInfPath -ErrorAction SilentlyContinue).Data; Write-Host ('    GPU0 driver ' + $v + ' (' + $i + ')'); if ($v -ne '0.9.0.0') { exit 5 } else { exit 0 }"
if errorlevel 5 (
  echo.
  echo *** WARNING: GPU0 is NOT on 0.9.0.0 - pnputil did not switch it [see the pnputil lines above].
  echo ***          Restart Windows, then run this install once more.
  echo.
)
logman stop KlimtGpuInst -ets >nul 2>&1

call "%~dp0status_klimtgpu_v0_9_0.cmd" nopause
echo.
echo === installed, and the status was collected [klimtgpu_status.txt, kmtest log, klimtgpu_test.etl].
echo     The status must show GPU0 on 0.9.0.0.
echo     If not: restart Windows once and double-click status_klimtgpu_v0_9_0.cmd.
echo     Video decoder: double-click video_klimtgpu_v0_9_0.cmd [needs a UEFI image that was built with VIDEO=1].
echo     GPU frequency: double-click gpufreq_klimtgpu_v0_9_0.cmd [1 = show, 2 = watch while a game runs].
pause
endlocal
exit /b 0
:staged
logman stop KlimtGpuInst -ets >nul 2>&1
echo.
echo === ONLY STAGED - GPU0 still runs its old driver.  Now:
echo     1. boot so that GPU0 is present [\klimt\gpu\mali_csffw.bin on the EFI system partition, no nowddm file]
echo     2. run install_klimtgpu_v0_9_0.cmd AGAIN as administrator; it must show "GPU0 driver 0.9.0.0"
pause
endlocal
exit /b 0
