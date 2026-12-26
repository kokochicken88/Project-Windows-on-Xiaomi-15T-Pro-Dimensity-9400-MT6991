@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026 Ko_KO_CHICKEN
rem status_klimtgpu_v0_9_0.cmd - collect KlimtGpu state into klimtgpu_status.txt (run as administrator)
rem v0.9.0: kmtest runs inside a DxgKrnl ETW session (klimtgpu_test.etl: dxgkrnl / VidMm messages saying why a call
rem was refused); the last-128 DDI ring (DdiTraceRecent) and the install resume task are listed too.
setlocal EnableExtensions
cd /d "%~dp0"
net session >nul 2>&1
if errorlevel 1 (
  echo Requesting administrator rights...
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs -WorkingDirectory '%~dp0'"
  exit /b
)
set KG_OUT=%~dp0klimtgpu_status.txt
echo === KlimtGpu v0.9.0 status %date% %time% > "%KG_OUT%"
echo. >> "%KG_OUT%"
echo ---- device ACPI\KLMT0010 >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-PnpDevice -InstanceId 'ACPI\KLMT0010\*' -ErrorAction SilentlyContinue | ForEach-Object { $_ | Format-List InstanceId,FriendlyName,Class,Status,Problem,ConfigManagerErrorCode,Service | Out-String -Width 200; Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName DEVPKEY_Device_DriverVersion,DEVPKEY_Device_DriverInfPath,DEVPKEY_Device_ProblemStatus -ErrorAction SilentlyContinue | Format-Table -AutoSize KeyName,Data | Out-String -Width 200 }" >> "%KG_OUT%" 2>&1
powershell -NoProfile -ExecutionPolicy Bypass -Command "$v = (Get-PnpDeviceProperty -InstanceId 'ACPI\KLMT0010\0' -KeyName DEVPKEY_Device_DriverVersion -ErrorAction SilentlyContinue).Data; if ($v -and $v -ne '0.9.0.0') { '*** GPU0 runs driver ' + $v + ', NOT 0.9.0.0 of this package: run install_klimtgpu_v0_9_0.cmd again in a boot where GPU0 is present ***' }" >> "%KG_OUT%" 2>&1
echo ---- display adapters >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-CimInstance Win32_VideoController | Format-List Name,PNPDeviceID,Status,ConfigManagerErrorCode,DriverVersion,AdapterCompatibility,VideoProcessor | Out-String -Width 200" >> "%KG_OUT%" 2>&1
echo ---- Microsoft Basic Display (BDD, owns the boot framebuffer) >> "%KG_OUT%"
sc query BasicDisplay >> "%KG_OUT%" 2>&1
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.Service -eq 'BasicDisplay' -or $_.InstanceId -like 'ROOT\BasicDisplay*' -or $_.Class -eq 'Display' } | Format-Table -AutoSize InstanceId,Status,Class,Service,FriendlyName | Out-String -Width 220" >> "%KG_OUT%" 2>&1
echo ---- monitors / display paths >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-PnpDevice -Class Monitor -ErrorAction SilentlyContinue | Format-Table -AutoSize InstanceId,Status,FriendlyName | Out-String -Width 220; Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBasicDisplayParams -ErrorAction SilentlyContinue | Format-Table -AutoSize InstanceName,Active | Out-String -Width 220" >> "%KG_OUT%" 2>&1
echo ---- software key of the GPU0 adapter (UserModeDriverName) >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}' -ErrorAction SilentlyContinue | ForEach-Object { $p = Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue; if ($p.MatchingDeviceId -like '*KLMT0010*') { $_.PSChildName + '  UserModeDriverName = ' + ($p.UserModeDriverName -join ' ; ') } }" >> "%KG_OUT%" 2>&1
echo ---- install resume task (only exists between an install restart and the next logon) >> "%KG_OUT%"
schtasks /query /tn KlimtGpuInstallResume >> "%KG_OUT%" 2>&1
echo ---- driver packages >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-WindowsDriver -Online -ErrorAction SilentlyContinue | Where-Object { $_.OriginalFileName -like '*klimtgpu.inf' } | Format-List Driver,OriginalFileName,Version,Date,ClassName | Out-String -Width 200" >> "%KG_OUT%" 2>&1
echo ---- GraphicsDrivers (DisableAutoAcpiPostDeivce must be 1) >> "%KG_OUT%"
reg query HKLM\SYSTEM\CurrentControlSet\Control\GraphicsDrivers >> "%KG_OUT%" 2>&1
echo ---- GPU self-test in Windows (decoded) >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters' -ErrorAction SilentlyContinue; if (-not $p) { 'no Parameters key'; exit }; $r = @{0='not run (yet)';1='OK - GPU executed the command stream in Windows';2='skipped (Mode 0)';10='MMIO map failed';11='GPUEB not ready / precondition';12='IPI no reply';13='GPU power on failed';14='GPU_ID unexpected';15='firmware file not found';16='firmware parse failed';17='no memory';18='soft reset timeout';19='L2 power timeout';20='AS update failed';21='MCU did not boot';22='global interface (PING/config) failed';23='CSG0 START not acked';24='command stream did not complete';25='resources missing';26='stopped before the test';27='GPUEB shared memory not usable (left untouched)';30='Mode 2: self-test OK, GPU runtime UP';31='Mode 2: runtime bring-up FAILED (see RunFail)'}; $h = @{0='not run';1='OK (page above 4 GB written correctly)';2='ALIAS - GPU dropped address bits above 4 GB';3='no write seen';4='no page pair available';5='fault'}; $res = [int]$p.Result; 'Mode ' + $p.Mode + ' / ModeUsed ' + $p.ModeUsed + '   Result ' + $res + ' = ' + $r[$res] + '   Step ' + $p.Step; 'GPU_ID 0x{0:X8}  shader 0x{1:X8}  MCU boot {2} us  iface 0x{3:X8}  PING {4} us  GLB cfg {5} us  CSG start {6} us  stream {7} us' -f $p.GpuId,$p.ShaderPresent,$p.McuBootUs,$p.IfaceVersion,$p.PingUs,$p.GlbCfgUs,$p.CsgStartUs,$p.StreamUs; 'target 0x{0:X8} 0x{1:X8} 0x{2:X8} (expect C0FFEE42 600DF00D 0000D00E)  CS fault 0x{3:X8} fatal 0x{4:X8}' -f $p.Target0,$p.Target1,$p.Target2,$p.CsFault,$p.CsFatal; 'JOB interrupts {0} (last 0x{1:X8}) ISR total {2}  high test {3} = {4}  PA 0x{5:X8}{6:X8}' -f $p.JobIrqs,$p.JobIrqLast,$p.IsrCount,$p.HighTest,$h[[int]$p.HighTest],$p.HighPaHi,$p.HighPaLo; 'power on ret {0}  off ret {1}  MFG status 0x{2:X8}  shmem0 0x{3:X8}  magic src {4}  guard trips {5}  self-test aborted {6}  perf queries {7}' -f $p.PowerOnRet,$p.PowerOffRet,$p.MfgStatusOn,$p.ShmemWord0,$p.MagicSource,$p.GuardTrips,$p.SelfTestAborted,$p.PerfQueries" >> "%KG_OUT%" 2>&1
echo ---- v0.9.0 GPU runtime (Mode 2, decoded) >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters' -ErrorAction SilentlyContinue; if (-not $p) { exit }; $f = [int]$p.RunFail; 'runtime active {0}  starts {1}  step {2}  RunFail 0x{3:X8} (= result {4} at step {5}; 0xFF = self-test failed first)  power ret {6}' -f $p.RunActive,$p.RunStarts,$p.RunStep,$f,($f -shr 8),($f -band 0xFF),$p.RunPowerRet; 'fences submitted {0} completed {1}  GPU submits {2}  completions {3}  CSG irqs {4}  ring full {5}  tiler OOM {6}' -f $p.LastSubmitted,$p.LastFence,$p.RunGpuSubmits,$p.RunCompletions,$p.RunIrqJob,$p.RunRingFull,$p.RunTilerOom; 'slots started {0} failed {1} none-free {2}  root unknown {3}  root installs {4}  root sets {5} (last 0x{6:X8}{7:X8} seg {8})  TLB flushes {9}  PTE writes {10}  allocations {11}  VA bits {12}' -f $p.RunSlotStarts,$p.RunSlotFail,$p.RunNoSlot,$p.RunRootUnknown,$p.RunRootInstalls,$p.RootSets,$p.LastRootHi,$p.LastRootLo,$p.LastRootSeg,$p.RunTlbFlushes,$p.PteWrites,$p.Allocs,$p.VaBits; 'MMU faults {0} (AS {1} status 0x{2:X8} addr 0x{3:X8}{4:X8})  CS fault 0x{5:X8} info 0x{6:X8}  CS fatal 0x{7:X8} info 0x{8:X8}  TDR resets {9}' -f $p.RunMmuFaults,$p.RunFaultAs,$p.RunFaultStatus,$p.RunFaultAddrHi,$p.RunFaultAddrLo,$p.RunCsFault,$p.RunCsFaultInfo,$p.RunCsFatal,$p.RunCsFatalInfo,$p.TdrResets" >> "%KG_OUT%" 2>&1
echo ---- klimtgpu_info_v0_9_0.exe (adapter strings, GPU identification, previous start / breadcrumbs) >> "%KG_OUT%"
if exist "%~dp0klimtgpu_info_v0_9_0.exe" (
  "%~dp0klimtgpu_info_v0_9_0.exe" >nul 2>&1 <nul
  if exist "%~dp0klimtgpu_info_v0_9_0.txt" type "%~dp0klimtgpu_info_v0_9_0.txt" >> "%KG_OUT%"
) else (
  echo     klimtgpu_info_v0_9_0.exe not in this folder >> "%KG_OUT%"
)
echo ---- kmtest_klimtgpu_v0_9_0.exe (only when the runtime is up) >> "%KG_OUT%"
set KG_RUN=0
for /f "tokens=3" %%V in ('reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v RunActive 2^>nul ^| findstr /i RunActive') do set KG_RUN=%%V
if "%KG_RUN%"=="0x1" (
  if exist "%~dp0kmtest_klimtgpu_v0_9_0.exe" (
    logman stop KlimtGpuTest -ets >nul 2>&1
    del /q "%~dp0klimtgpu_test.etl" >nul 2>&1
    logman start KlimtGpuTest -p {802EC45A-1E99-4B83-9920-87C98277BA9D} 0xFFFFFFFFFFFFFFFF 5 -o "%~dp0klimtgpu_test.etl" -bs 256 -nb 64 256 -max 64 -ets >nul 2>&1
    if errorlevel 1 echo     ^(DxgKrnl trace for kmtest could not be started^) >> "%KG_OUT%"
    "%~dp0kmtest_klimtgpu_v0_9_0.exe" >nul 2>&1
    logman stop KlimtGpuTest -ets >nul 2>&1
    if exist "%~dp0kmtest_klimtgpu_v0_9_0.log" type "%~dp0kmtest_klimtgpu_v0_9_0.log" >> "%KG_OUT%"
    echo     ^(runtime counters after kmtest:^) >> "%KG_OUT%"
    reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters /v RunCompletions >> "%KG_OUT%" 2>&1
  ) else (
    echo     kmtest_klimtgpu_v0_9_0.exe not in this folder >> "%KG_OUT%"
  )
) else (
  echo     runtime not active ^(RunActive %KG_RUN%^) - kmtest skipped >> "%KG_OUT%"
)
echo ---- video decoder: klimtvdec_test_v0_9_0.txt >> "%KG_OUT%"
if exist "%~dp0klimtvdec_test_v0_9_0.txt" (type "%~dp0klimtvdec_test_v0_9_0.txt" >> "%KG_OUT%") else (echo     not run yet: video_klimtgpu_v0_9_0.cmd >> "%KG_OUT%")
echo ---- service + parameters >> "%KG_OUT%"
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu /s >> "%KG_OUT%" 2>&1
echo ---- DDI trace (what dxgkrnl called, in order, and what the driver answered) >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters'; $p = Get-ItemProperty $k -ErrorAction SilentlyContinue; if (-not $p -or -not $p.DdiTrace) { 'no DdiTrace (adapter not started with v0.5+ yet)'; exit }; $n = @('?','StartDevice','QueryAdapterInfo','StopDevice','CreateDevice','CreateContext','CreateProcess','DestroyProcess','GetNodeMetadata','CalibrateGpuClock','GetRootPageTableSize','SetRootPageTable','BuildPagingBuffer','SubmitCommand','SubmitCommandVirtual','CreateAllocation','DescribeAllocation','GetStandardAllocationDriverData','Escape','QueryChildRelations','QueryChildStatus','QueryDeviceDescriptor','SetPowerState','SetStablePowerState','ControlInterrupt','GetScanLine','SetVidPnSourceAddress','IsSupportedVidPn','RecommendFunctionalVidPn','EnumVidPnCofuncModality','SetVidPnSourceVisibility','CommitVidPn','UpdateActiveVidPnPresentPath','RecommendMonitorModes','QueryVidPnHWCapability','SetPointerPosition','SetPointerShape','SystemDisplayEnable','SystemDisplayWrite','StopDeviceAndReleasePostDisplayOwnership','PreemptCommand','ResetFromTimeout','DestroyDevice','OpenAllocation','CloseAllocation','DestroyAllocation','DestroyContext','Render','Present','Patch'); $q = @{1='DRIVERCAPS';2='QUERYSEGMENT';3='RESERVED';4='QUERYSEGMENT2';5='QUERYSEGMENT3';6='NUMPOWERCOMPONENTS';7='POWERCOMPONENTINFO';8='PREFERREDGPUNODE';9='POWERCOMPONENTPSTATEINFO';10='HISTORYBUFFERPRECISION';11='QUERYSEGMENT4';12='SEGMENTMEMORYSTATE';13='GPUMMUCAPS';14='PAGETABLELEVELDESC';15='PHYSICALADAPTERCAPS';16='DISPLAY_DRIVERCAPS_EXTENSION';24='NODEPERFDATA';25='ADAPTERPERFDATA';26='ADAPTERPERFDATA_CAPS';47='64BITONLYCAPS'}; $b = [byte[]]$p.DdiTrace; 'DdiTraceCount = ' + $p.DdiTraceCount + '   (entries listed below: ' + ($b.Length / 8) + ')'; for ($i = 0; $i + 8 -le $b.Length; $i += 8) { $c = [BitConverter]::ToUInt32($b, $i); $s = [BitConverter]::ToUInt32($b, $i + 4); $d = $c -shr 16; $a = $c -band 0xFFFF; $nm = if ($d -lt $n.Count) { $n[$d] } else { 'ddi' + $d }; if ($d -eq 2 -and $q.ContainsKey([int]$a)) { $nm += ' ' + $q[[int]$a] }; '{0,3}  {1,-48} arg 0x{2:X4}  -> 0x{3:X8}' -f ($i / 8), $nm, $a, $s }" >> "%KG_OUT%" 2>&1
echo ---- DDI trace, the LAST 128 calls (v0.9.0; written every 10 s) >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$k = 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters'; $p = Get-ItemProperty $k -ErrorAction SilentlyContinue; if (-not $p -or -not $p.DdiTraceRecent) { 'no DdiTraceRecent (driver older than v0.9.0)'; exit }; $n = @('?','StartDevice','QueryAdapterInfo','StopDevice','CreateDevice','CreateContext','CreateProcess','DestroyProcess','GetNodeMetadata','CalibrateGpuClock','GetRootPageTableSize','SetRootPageTable','BuildPagingBuffer','SubmitCommand','SubmitCommandVirtual','CreateAllocation','DescribeAllocation','GetStandardAllocationDriverData','Escape','QueryChildRelations','QueryChildStatus','QueryDeviceDescriptor','SetPowerState','SetStablePowerState','ControlInterrupt','GetScanLine','SetVidPnSourceAddress','IsSupportedVidPn','RecommendFunctionalVidPn','EnumVidPnCofuncModality','SetVidPnSourceVisibility','CommitVidPn','UpdateActiveVidPnPresentPath','RecommendMonitorModes','QueryVidPnHWCapability','SetPointerPosition','SetPointerShape','SystemDisplayEnable','SystemDisplayWrite','StopDeviceAndReleasePostDisplayOwnership','PreemptCommand','ResetFromTimeout','DestroyDevice','OpenAllocation','CloseAllocation','DestroyAllocation','DestroyContext','Render','Present','Patch'); $q = @{1='DRIVERCAPS';2='QUERYSEGMENT';3='RESERVED';4='QUERYSEGMENT2';5='QUERYSEGMENT3';6='NUMPOWERCOMPONENTS';7='POWERCOMPONENTINFO';8='PREFERREDGPUNODE';9='POWERCOMPONENTPSTATEINFO';10='HISTORYBUFFERPRECISION';11='QUERYSEGMENT4';12='SEGMENTMEMORYSTATE';13='GPUMMUCAPS';14='PAGETABLELEVELDESC';15='PHYSICALADAPTERCAPS';16='DISPLAY_DRIVERCAPS_EXTENSION';24='NODEPERFDATA';25='ADAPTERPERFDATA';26='ADAPTERPERFDATA_CAPS';47='64BITONLYCAPS'}; $b = [byte[]]$p.DdiTraceRecent; 'last calls (ring) - total traced ' + $p.DdiTraceCount + '   (entries listed below, oldest first: ' + ($b.Length / 8) + ')'; for ($i = 0; $i + 8 -le $b.Length; $i += 8) { $c = [BitConverter]::ToUInt32($b, $i); $s = [BitConverter]::ToUInt32($b, $i + 4); $d = $c -shr 16; $a = $c -band 0xFFFF; $nm = if ($d -lt $n.Count) { $n[$d] } else { 'ddi' + $d }; if ($d -eq 2 -and $q.ContainsKey([int]$a)) { $nm += ' ' + $q[[int]$a] }; '{0,3}  {1,-48} arg 0x{2:X4}  -> 0x{3:X8}' -f ($i / 8), $nm, $a, $s }" >> "%KG_OUT%" 2>&1
echo ---- Windows build and display kernel >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$c = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'; 'Windows ' + $c.DisplayVersion + ' build ' + $c.CurrentBuild + '.' + $c.UBR; foreach ($f in 'dxgkrnl.sys','dxgmms2.sys') { $v = (Get-Item (Join-Path $env:windir ('System32\drivers\' + $f))).VersionInfo; $f + ' ' + $v.FileMajorPart + '.' + $v.FileMinorPart + '.' + $v.FileBuildPart + '.' + $v.FilePrivatePart }" >> "%KG_OUT%" 2>&1
echo ---- DxgKrnl adapter registry (render-only adapters show here) >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}' -ErrorAction SilentlyContinue | ForEach-Object { $p = Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue; '{0}  {1}  {2}  {3}' -f $_.PSChildName,$p.DriverDesc,$p.MatchingDeviceId,$p.DriverVersion }" >> "%KG_OUT%" 2>&1
echo ---- events: DxgKrnl Admin / Operational, System display + bugcheck (newest first) >> "%KG_OUT%"
wevtutil qe Microsoft-Windows-DxgKrnl-Admin /c:40 /rd:true /f:text >> "%KG_OUT%" 2>&1
wevtutil qe Microsoft-Windows-DxgKrnl-Operational /c:60 /rd:true /f:text >> "%KG_OUT%" 2>&1
wevtutil qe System /c:20 /rd:true /f:text /q:"*[System[Provider[@Name='Microsoft-Windows-WER-SystemErrorReporting' or @Name='BugCheck' or @Name='Display' or @Name='Microsoft-Windows-Kernel-PnP' or @Name='KlimtGpu']]]" >> "%KG_OUT%" 2>&1
wevtutil qe Microsoft-Windows-Kernel-PnP/Configuration /c:30 /rd:true /f:text >> "%KG_OUT%" 2>&1
echo ---- setupapi (KLMT0010 / klimtgpu sections) >> "%KG_OUT%"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$f = Join-Path $env:windir 'INF\setupapi.dev.log'; if (Test-Path $f) { $l = Get-Content -LiteralPath $f; $hit = @(); for ($i = 0; $i -lt $l.Count; $i++) { if ($l[$i] -match 'KLMT0010|klimtgpu') { $hit += $i } }; if ($hit.Count -gt 0) { $s = [Math]::Max(0, $hit[0] - 5); $e = [Math]::Min($l.Count - 1, $hit[-1] + 40); $l[$s..$e] } }" >> "%KG_OUT%" 2>&1
echo ---- boot traces (this boot = .etl, earlier boots = .001 .002 ...) >> "%KG_OUT%"
logman stop KlimtDxgBoot -ets >nul 2>&1
reg query HKLM\SYSTEM\CurrentControlSet\Control\WMI\Autologger\KlimtDxgBoot >> "%KG_OUT%" 2>&1
dir /o-d %SystemRoot%\System32\LogFiles\WMI\KlimtDxgBoot.etl* >> "%KG_OUT%" 2>&1
for %%F in (%SystemRoot%\System32\LogFiles\WMI\KlimtDxgBoot.etl*) do copy /y "%%F" "%~dp0" >nul 2>&1
echo ---- crash dumps >> "%KG_OUT%"
if exist %windir%\Minidump\*.dmp (
  dir /o-d %windir%\Minidump >> "%KG_OUT%" 2>&1
  if not exist "%~dp0dumps" mkdir "%~dp0dumps"
  copy /y %windir%\Minidump\*.dmp "%~dp0dumps\" >nul 2>&1
  echo     minidumps copied to the dumps folder >> "%KG_OUT%"
) else (
  echo     no minidumps >> "%KG_OUT%"
)
echo status written to %KG_OUT%
if /i not "%~1"=="nopause" pause
endlocal
