@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem status_klimtbat_v0_1.cmd - collect KlimtBat v0.1 state into klimtbat_status.txt (run as administrator)
setlocal EnableExtensions
cd /d "%~dp0"
set KB_OUT=%~dp0klimtbat_status.txt

echo === KlimtBat v0.1 status %date% %time% > "%KB_OUT%"
echo. >> "%KB_OUT%"

echo ---- PnP devices (Root\KlimtBat and Class Battery) >> "%KB_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\KLIMTBAT*' -or $_.Class -eq 'Battery' } | ForEach-Object { $_ | Format-List InstanceId,FriendlyName,Class,Status,Problem,ConfigManagerErrorCode,Service | Out-String -Width 200; Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName DEVPKEY_Device_DriverVersion,DEVPKEY_Device_DriverInfPath,DEVPKEY_Device_ProblemStatus -ErrorAction SilentlyContinue | Format-Table -AutoSize KeyName,Data | Out-String -Width 200 }" >> "%KB_OUT%" 2>&1

echo ---- Win32_Battery >> "%KB_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue | Format-List Name,DeviceID,Status,BatteryStatus,EstimatedChargeRemaining,EstimatedRunTime,DesignVoltage,DesignCapacity,FullChargeCapacity | Out-String -Width 200" >> "%KB_OUT%" 2>&1

echo ---- WMI root\wmi Battery classes >> "%KB_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "foreach ($c in @('BatteryStatus','BatteryStaticData','BatteryFullChargedCapacity','BatteryCycleCount','BatteryRuntime')) { Write-Output ('[' + $c + ']'); Get-CimInstance -Namespace root\wmi -ClassName $c -ErrorAction SilentlyContinue | Format-List * | Out-String -Width 200 }" >> "%KB_OUT%" 2>&1

echo ---- driver packages >> "%KB_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-WindowsDriver -Online -ErrorAction SilentlyContinue | Where-Object { $_.OriginalFileName -like '*klimtbat.inf' } | Format-List Driver,OriginalFileName,Version,Date,ClassName | Out-String -Width 200" >> "%KB_OUT%" 2>&1

echo ---- decoded BQ28Z610 summary from Parameters >> "%KB_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtBat\Parameters' -ErrorAction SilentlyContinue; if (-not $p) { Write-Output 'Parameters key not found' } else { $curr = [int]$p.CurrMa; $avg = [int]$p.AvgCurrMa; $rate = [int]$p.RateMw; $tc = if ($p.Temp01K) { [math]::Round(($p.Temp01K / 10.0) - 273.15, 1) } else { 0 }; Write-Output ('State={0} ModeUsed={1} UpOk={2} Valid={3} Polls={4} ReadOk={5} ReadErr={6} SanityErr={7} Notifies={8}' -f $p.State,$p.ModeUsed,$p.UpOk,$p.Valid,$p.Polls,$p.ReadOk,$p.ReadErr,$p.SanityErr,$p.Notifies); Write-Output ('RSOC={0}%% Volt={1}mV Curr={2}mA Avg={3}mA Temp={4}C RM={5}mAh FCC={6}mAh DC={7}mAh SOH={8}%% Cyc={9}' -f $p.Rsoc,$p.VoltMv,$curr,$avg,$tc,$p.RmMah,$p.FccMah,$p.DcMah,$p.Soh,$p.CycleCount); Write-Output ('PowerState=0x{0:X} Cap={1}mWh Fcc={2}mWh Dc={3}mWh Rate={4}mW BattStat=0x{5:X4} Chg={6}mV/{7}mA' -f $p.PowerState,$p.CapMwh,$p.FccMwh,$p.DcMwh,$rate,$p.BattStat,$p.ChgMv,$p.ChgMa); Write-Output ('ClassInitSt=0x{0:X8} WmiRegSt=0x{1:X8} CkCfg=0x{2:X8} CkFenc=0x{3:X8} WrapCg=0x{4:X8} PinMode=0x{5:X8} I2cTim=0x{6:X4} I2cDiv=0x{7:X4}' -f $p.ClassInitSt,$p.WmiRegSt,$p.CkCfg,$p.CkFenc,$p.WrapCg,$p.PinMode,$p.I2cTim,$p.I2cDiv); Write-Output ('LastErr: Cmd=0x{0:X2} St=0x{1:X8} Intr=0x{2:X8} Fifo=0x{3:X8} Dbg=0x{4:X8}' -f $p.LastErrCmd,$p.LastErrSt,$p.LastErrIntr,$p.LastErrFifo,$p.LastErrDbg) }" >> "%KB_OUT%" 2>&1

echo ---- raw service + parameters registry >> "%KB_OUT%"
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtBat /s >> "%KB_OUT%" 2>&1

echo ---- powercfg batteryreport >> "%KB_OUT%"
powercfg /batteryreport /output "%~dp0klimtbat_report.html" /duration 1 >> "%KB_OUT%" 2>&1

echo ---- System / Kernel-PnP / BugCheck events (newest first) >> "%KB_OUT%"
wevtutil qe System /c:25 /rd:true /f:text /q:"*[System[Provider[@Name='Microsoft-Windows-Kernel-Power' or @Name='Microsoft-Windows-Kernel-PnP' or @Name='Microsoft-Windows-WER-SystemErrorReporting' or @Name='BugCheck' or @Name='KlimtBat']]]" >> "%KB_OUT%" 2>&1

echo ---- setupapi (KLIMTBAT / klimtbat sections) >> "%KB_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$f = Join-Path $env:windir 'INF\setupapi.dev.log'; if (Test-Path $f) { $l = Get-Content -LiteralPath $f; $hit = @(); for ($i = 0; $i -lt $l.Count; $i++) { if ($l[$i] -match 'KLIMTBAT|klimtbat') { $hit += $i } }; if ($hit.Count -gt 0) { $s = [Math]::Max(0, $hit[0] - 5); $e = [Math]::Min($l.Count - 1, $hit[-1] + 40); $l[$s..$e] } }" >> "%KB_OUT%" 2>&1

echo ---- crash dumps >> "%KB_OUT%"
if exist %windir%\Minidump\*.dmp (
  dir /o-d %windir%\Minidump >> "%KB_OUT%" 2>&1
  if not exist "%~dp0dumps" mkdir "%~dp0dumps"
  copy /y %windir%\Minidump\*.dmp "%~dp0dumps\" >nul 2>&1
  echo     minidumps copied to the dumps folder >> "%KB_OUT%"
) else (
  echo     no minidumps >> "%KB_OUT%"
)

echo status written to %KB_OUT%
if /i not "%~1"=="nopause" pause
endlocal
