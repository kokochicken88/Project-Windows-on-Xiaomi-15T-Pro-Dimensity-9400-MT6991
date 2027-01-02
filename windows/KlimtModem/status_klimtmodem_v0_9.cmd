@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem status_klimtmodem_v0_9.cmd - collects the state and both logs into klimtmodem_status.txt next to this file
setlocal EnableExtensions
set "HERE=%~dp0"
set "KEY=HKLM\SYSTEM\CurrentControlSet\Services\KlimtModem\Parameters"
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)

set "OUT=%HERE%klimtmodem_status.txt"
set "LOGS=%SystemRoot%\KlimtModem"
echo == KlimtModem v0.9 status  %DATE% %TIME% > "%OUT%"
reg query %KEY% >> "%OUT%" 2>&1
sc query KlimtModem >> "%OUT%" 2>&1
"%HERE%klimtmodem_inst.exe" find "Root\KlimtModemNet" >> "%OUT%" 2>&1
echo older device:>> "%OUT%"
"%HERE%klimtmodem_inst.exe" find "Root\KlimtModem" >> "%OUT%" 2>&1
pnputil /enum-devices /class Net /problem >> "%OUT%" 2>&1
netsh interface ipv4 show interfaces >> "%OUT%" 2>&1
netsh interface ipv6 show interfaces >> "%OUT%" 2>&1
echo web test:>> "%OUT%"
curl.exe -s -o nul -m 15 -w "http %%{http_code} in %%{time_total} s, %%{size_download} bytes" http://www.msftconnecttest.com/connecttest.txt >> "%OUT%" 2>&1
echo.>> "%OUT%"
echo.>> "%OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%klimt_wifi_state_v0_9.ps1" >> "%OUT%" 2>&1
echo.>> "%OUT%"
dir /o-d "%SystemRoot%\Minidump" >> "%OUT%" 2>&1
echo.>> "%OUT%"
echo ===== klimtmodem_log.txt (this start) =====>> "%OUT%"
type "%LOGS%\klimtmodem_log.txt" >> "%OUT%" 2>&1
echo.>> "%OUT%"
echo ===== klimtmodem_prev.txt (the start before) =====>> "%OUT%"
type "%LOGS%\klimtmodem_prev.txt" >> "%OUT%" 2>&1
echo.
reg query %KEY% /v State
echo.
set "DMP="
for /f "delims=" %%i in ('dir /b /a-d /o-d "%SystemRoot%\Minidump\*.dmp" 2^>nul') do if not defined DMP set "DMP=%%i"
if defined DMP copy /y "%SystemRoot%\Minidump\%DMP%" "%HERE%klimt_last_bsod.dmp" >nul
echo Saved: %OUT%
echo It can contain addresses of your connection: look through it before you post it.
if defined DMP echo If there was a blue screen, the crash dump is klimt_last_bsod.dmp. Dumps contain memory: do not post them in public.
pause
endlocal
