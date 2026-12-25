@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem install_klimtaudio_v0_1.cmd - run ON THE PHONE in Windows (Run as administrator)
rem Optional arg: 0 (virtual/no HW), 1 (read-only HW probe + virtual), 2 (full live HW, default)
setlocal EnableExtensions
set HERE=%~dp0
set OUT=%HERE%klimtaudio_status.txt
set KA_MODE=2
if not "%~1"=="" set KA_MODE=%~1

net session >nul 2>&1
if errorlevel 1 (
  echo ERROR: not elevated - long-press this file and choose "Run as administrator"
  pause
  exit /b 1
)

if not "%KA_MODE%"=="0" if not "%KA_MODE%"=="1" if not "%KA_MODE%"=="2" (
  echo ERROR: invalid mode "%KA_MODE%" - use 0, 1, or 2
  pause
  exit /b 1
)

for %%f in (KlimtAudio.sys KlimtAudio.inf klimtaudio.cat klimt_test_2020.cer devcon.exe) do (
  if not exist "%HERE%%%f" (
    echo ERROR: %%f is missing next to this script
    pause
    exit /b 1
  )
)

echo == 1/4 trust the test certificate
certutil -f -addstore Root "%HERE%klimt_test_2020.cer" >nul
if errorlevel 1 (
  echo ERROR: certutil Root failed
  pause
  exit /b 1
)
certutil -f -addstore TrustedPublisher "%HERE%klimt_test_2020.cer" >nul
if errorlevel 1 (
  echo ERROR: certutil TrustedPublisher failed
  pause
  exit /b 1
)

echo == 2/4 pre-configure Mode=%KA_MODE% and clear boot guard
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio\Parameters /v Mode /t REG_DWORD /d %KA_MODE% /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >nul
reg add HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >nul

echo == 3/4 install / update Root\KlimtAudio
"%HERE%devcon.exe" find "Root\KlimtAudio" | findstr /i /c:"No matching devices" >nul
if errorlevel 1 (
  echo device exists - updating KlimtAudio driver
  "%HERE%devcon.exe" update "%HERE%KlimtAudio.inf" "Root\KlimtAudio"
) else (
  echo creating Root\KlimtAudio device
  "%HERE%devcon.exe" install "%HERE%KlimtAudio.inf" "Root\KlimtAudio"
)
echo devcon exit code %errorlevel%

echo == 4/4 waiting 10 s for Windows Audio endpoints, then collecting status
echo    (if the window title starts with "Select", press Esc - a tap in the window pauses QuickEdit)
for %%s in (10 5) do (
  echo    ... %%s s
  timeout /t 5 /nobreak >nul
)

call "%HERE%status_klimtaudio_v0_1.cmd" nopause
echo.
echo Saved: %OUT%
echo Check Settings -^> System -^> Sound for Speakers (SIA9187) and Microphone (Dual DMIC),
echo play audio and test Sound Recorder. status_klimtaudio_v0_1.cmd collects the driver state again.
pause
endlocal
