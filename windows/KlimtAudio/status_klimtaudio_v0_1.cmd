@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem status_klimtaudio_v0_1.cmd - collect KlimtAudio v0.1 state into klimtaudio_status.txt (run as administrator)
setlocal EnableExtensions
cd /d "%~dp0"
set KA_OUT=%~dp0klimtaudio_status.txt

echo === KlimtAudio v0.1 status %date% %time% > "%KA_OUT%"
echo. >> "%KA_OUT%"

echo ---- PnP devices (Root\KlimtAudio, Class MEDIA, Class AudioEndpoint) >> "%KA_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\KLIMTAUDIO*' -or $_.Class -eq 'MEDIA' -or $_.Class -eq 'AudioEndpoint' } | ForEach-Object { $_ | Format-List InstanceId,FriendlyName,Class,Status,Problem,ConfigManagerErrorCode,Service | Out-String -Width 200; if ($_.InstanceId -like 'ROOT\KLIMTAUDIO*') { Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName DEVPKEY_Device_DriverVersion,DEVPKEY_Device_DriverInfPath,DEVPKEY_Device_ProblemStatus -ErrorAction SilentlyContinue | Format-Table -AutoSize KeyName,Data | Out-String -Width 200 } }" >> "%KA_OUT%" 2>&1

echo ---- Win32_SoundDevice and Audio Services >> "%KA_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-CimInstance Win32_SoundDevice -ErrorAction SilentlyContinue | Format-List Name,DeviceID,Status,StatusInfo,ConfigManagerErrorCode,Manufacturer | Out-String -Width 200; Get-Service Audiosrv,AudioEndpointBuilder -ErrorAction SilentlyContinue | Format-Table -AutoSize Name,Status,StartType | Out-String -Width 160" >> "%KA_OUT%" 2>&1

echo ---- driver packages >> "%KA_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-WindowsDriver -Online -ErrorAction SilentlyContinue | Where-Object { $_.OriginalFileName -like '*klimtaudio.inf' } | Format-List Driver,OriginalFileName,Version,Date,ClassName | Out-String -Width 200" >> "%KA_OUT%" 2>&1

echo ---- decoded KlimtAudio hardware summary >> "%KA_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtAudio\Parameters' -ErrorAction SilentlyContinue; if (-not $p) { Write-Output 'Parameters key not found' } else { Write-Output ('State={0} ModeUsed={1} AfeRef={2} SpkHwOn={3} MicHwOn={4} LastErr=0x{5:X8}' -f $p.State,$p.ModeUsed,$p.AfeRefCount,$p.SpkHwOn,$p.MicHwOn,$p.LastErr); Write-Output ('PWR audio=0x{0:X8} adspInf=0x{1:X8} adspAo=0x{2:X8} VlpA0=0x{3:X8} VlpFenc=0x{4:X8}' -f $p.PwrAudio,$p.PwrAdspInf,$p.PwrAdspAo,$p.VlpA0,$p.VlpFenc); Write-Output ('I2C0 ok={0} SIA9187 L=0x{1:X4} R=0x{2:X4} (expect 0x5D90)' -f $p.I2c0Ok,$p.AmpLId,$p.AmpRId); Write-Output ('SPK starts={0} hwStarts={1} ticks={2} cur=0x{3:X8} gainQ15={4} capQ15={5}' -f $p.SpkStarts,$p.SpkHwStarts,$p.SpkTicks,$p.SpkCur,$p.SpkGainQ15L,$p.MaxGainQ15); Write-Output ('MIC starts={0} hwStarts={1} ticks={2} cur=0x{3:X8} peak24=0x{4:X6} gainQ8={5}' -f $p.MicStarts,$p.MicHwStarts,$p.MicTicks,$p.MicCur,$p.MicPeak,$p.MicGainQ8L) }" >> "%KA_OUT%" 2>&1

echo ---- raw service + parameters registry >> "%KA_OUT%"
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtAudio /s >> "%KA_OUT%" 2>&1

echo ---- System / Kernel-PnP / Audio / BugCheck events (newest first) >> "%KA_OUT%"
wevtutil qe System /c:25 /rd:true /f:text /q:"*[System[Provider[@Name='Microsoft-Windows-Kernel-PnP' or @Name='Microsoft-Windows-Audio' or @Name='Microsoft-Windows-WER-SystemErrorReporting' or @Name='BugCheck' or @Name='KlimtAudio']]]" >> "%KA_OUT%" 2>&1

echo ---- setupapi (KLIMTAUDIO / klimtaudio sections) >> "%KA_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$f = Join-Path $env:windir 'INF\setupapi.dev.log'; if (Test-Path $f) { $l = Get-Content -LiteralPath $f; $hit = @(); for ($i = 0; $i -lt $l.Count; $i++) { if ($l[$i] -match 'KLIMTAUDIO|klimtaudio') { $hit += $i } }; if ($hit.Count -gt 0) { $s = [Math]::Max(0, $hit[0] - 5); $e = [Math]::Min($l.Count - 1, $hit[-1] + 40); $l[$s..$e] } }" >> "%KA_OUT%" 2>&1

echo ---- crash dumps >> "%KA_OUT%"
if exist %windir%\Minidump\*.dmp (
  dir /o-d %windir%\Minidump >> "%KA_OUT%" 2>&1
  if not exist "%~dp0dumps" mkdir "%~dp0dumps"
  copy /y %windir%\Minidump\*.dmp "%~dp0dumps\" >nul 2>&1
  echo     minidumps copied to the dumps folder >> "%KA_OUT%"
) else (
  echo     no minidumps >> "%KA_OUT%"
)

echo status written to %KA_OUT%
if /i not "%~1"=="nopause" pause
endlocal
