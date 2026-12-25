# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  decode_klimtcpufreq_v0_1.ps1 (ASCII) - decodes the KlimtCpuFreq diagnostics of the last Windows boot that the
  PE Fix run (klimt_pe_build_v0_31) copies into pe_fixhive.txt (section "===== Services KlimtCpuFreq").
  Usage:  powershell -ExecutionPolicy Bypass -File decode_klimtcpufreq_v0_1.ps1 -File D:\pe_fixhive.txt
#>
param([string]$File = 'D:\pe_fixhive.txt')
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $File)) { throw "not found: $File" }
$in = $false; $v = @{}
foreach ($l in Get-Content -LiteralPath $File) {
    if ($l -match '^===== Services KlimtCpuFreq') { $in = $true; continue }
    if ($in -and $l -match '^=====|^----- ') { break }
    if ($in -and $l -match '^\s+(\S+)\s+REG_DWORD\s+0x([0-9a-fA-F]+)') { if (!$v.ContainsKey($Matches[1])) { $v[$Matches[1]] = [Convert]::ToUInt32($Matches[2], 16) } }
}
if (!$v.ContainsKey('Version')) { Write-Host 'No KlimtCpuFreq diagnostics (not installed yet, or Windows was not started since).'; exit 0 }
function V($n) { if ($v.ContainsKey($n)) { $v[$n] } else { '-' } }
function N($n) { if ($v.ContainsKey($n)) { [double]$v[$n] } else { 0.0 } }
$state = @{ 1 = 'governor RUNNING'; 2 = 'Mode 0 (idle) / stopped'; 3 = 'fixed frequency'; 8 = 'FDVFS NOT present (did nothing)'; 9 = 'ERROR' }
Write-Host ("KlimtCpuFreq v0.{0}  State {1} ({2})  Err 0x{3:X}  Mode {4}  alive {5} s" -f (V 'Version'), (V 'State'), $state[[int](V 'State')], [int](V 'Err'), (V 'Mode'), (V 'AliveSec'))
Write-Host ("  FDVFS magic 0x{0:X8} (ABCD0001 expected)   D2 table {1} OPPs {2}..{3} MHz (Err bit 2 = built-in table used)" -f [uint32](V 'Magic'), (V 'LutN'), (V 'LutLow'), (V 'LutTop'))
Write-Host ("  range used {0}..{1} MHz   now {2} MHz (request value {3} = ceil(kHz/26000))" -f (V 'MinOpp'), (V 'MaxOpp'), (V 'CurMHz'), (V 'ReqVal'))
$lo = (N 'LoopLowUs'); $hi = (N 'LoopHighUs')
$r = if ($hi -gt 0) { '{0:N2}' -f ($lo / $hi) } else { '-' }
$e = if ((N 'MinOpp') -gt 0) { '{0:N2}' -f ((N 'MaxOpp') / (N 'MinOpp')) } else { '-' }
Write-Host ("  self test: same loop {0} us at MinOpp, {1} us at MaxOpp -> ratio {2} (expected about {3} if the clock really changes)" -f $lo, $hi, $r, $e)
Write-Host ("  samples {0}  ups {1}  downs {2}  average {3} MHz  average load {4:N1} %" -f (V 'Samples'), (V 'Ups'), (V 'Downs'), (V 'AvgMHz'), ((N 'UtilAvg') / 10))
$names = '<1000', '1000-1499', '1500-1999', '2000-2499', '2500-2999', '3000-3499', '3500-3699', '>=3700'
$tot = 0; for ($i = 0; $i -lt 8; $i++) { $tot += (N "Band$i") }
for ($i = 0; $i -lt 8; $i++) {
    $s = (N "Band$i"); $p = if ($tot -gt 0) { 100 * $s / $tot } else { 0 }
    Write-Host ("  {0,-10} MHz : {1,7} s  {2,5:N1} %  {3}" -f $names[$i], $s, $p, ('#' * [int]($p / 2)))
}
