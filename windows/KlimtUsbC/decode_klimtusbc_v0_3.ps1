# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  decode_klimtusbc_v0_3.ps1 (ASCII) - decodes the KlimtUsbC diagnostics that klimt_pe_build_v0_31 -Mode Fix
  copies into pe_fixhive.txt (section "===== Services KlimtUsbC").
  Usage:  powershell -ExecutionPolicy Bypass -File decode_klimtusbc_v0_3.ps1 -File D:\pe_fixhive.txt
#>
param([string]$File = 'D:\pe_fixhive.txt')
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $File)) { throw "not found: $File" }
$lines = Get-Content -LiteralPath $File
$in = $false; $v = @{}
foreach ($l in $lines) {
    if ($l -match '^===== Services KlimtUsbC') { $in = $true; continue }
    if ($in -and $l -match '^=====|^----- ') { break }
    if ($in -and $l -match '^\s+(\S+)\s+REG_DWORD\s+0x([0-9a-fA-F]+)') { $v[$Matches[1]] = [Convert]::ToUInt32($Matches[2], 16) }
}
if (!$v.ContainsKey('Version')) { Write-Host 'No KlimtUsbC diagnostics in this file (driver not installed yet, or it never ran in Windows).'; exit 0 }
function HexV($n) { if ($v.ContainsKey($n)) { '0x{0:X}' -f $v[$n] } else { '-' } }
$state = @{ 0 = 'idle (Mode 0)'; 1 = 'waiting for xHCI RS=1'; 2 = 'running'; 3 = 'monitor only (Mode 1)'; 9 = 'MMIO map failed' }
Write-Host ("KlimtUsbC v0.{0}  Mode {1}  State {2} ({3})" -f $v['Version'], $v['ModeUsed'], $v['State'], $state[[int]$v['State']])
Write-Host ("  wait: reason {0} (1 = RS=1 stable 5 s, 2 = 150 s timeout) after {1} ms   ticks {2} (x0.5 s)" -f $v['WaitReason'], $v['WaitMs'], $v['Ticks'])
Write-Host ("  SPMI ok {0} err {1}   I2C err {2}   CP ok {3} id {4} (0x85 = SC858x)  up {5}" -f $v['SpmiOk'], $v['SpmiErr'], $v['I2cErr'], $v['CpOk'], (HexV 'CpId'), (HexV 'CpUp'))
Write-Host ("  Source {0} UseDrp {1} OtgOn {2} OtgFailed {3} OffPending {4} GateCut {5}" -f $v['Source'], $v['UseDrp'], $v['OtgOn'], $v['OtgFailed'], $v['OtgOffPending'], $v['GateCut'])
Write-Host ("  OTG on {0} / off {1}   attach {2} detach {3}   gate cut {4} back {5}   VBUS cycles {6}   RS edges {7}" -f $v['OtgOnCount'], $v['OtgOffCount'], $v['AttachCount'], $v['DetachCount'], $v['GateCuts'], $v['GateBacks'], $v['VbusCycles'], $v['RsEdges'])
Write-Host ("  last: CC {0} PWR {1} ROLE {2} 0x108 {3} USBCMD {4} PORTSC1 {5} PORTSC2 {6} ports {7}" -f (HexV 'LastCc'), (HexV 'LastPw'), (HexV 'LastRole'), (HexV 'Last108'), (HexV 'LastUsbCmd'), (HexV 'PortSc1'), (HexV 'PortSc2'), $v['MaxPorts'])
$fail = @{ 0x11 = 'PWR_STATUS read fail'; 0x12 = 'external VBUS present'; 0x13 = 'TCPC not source'; 0x14 = 'VOTG verify'; 0x15 = '0x135 read'; 0x16 = '0x135 unlock/clear'; 0x17 = '0x108 read'; 0x18 = '0x108 write' }
$n = [int]$v['EvCount']; $cnt = [Math]::Min($n, 32); $first = $n - $cnt
Write-Host "  events ($n total, last $cnt):"
for ($i = $first; $i -lt $n; $i++) {
    $e = $v[('Ev{0:D2}' -f ($i % 32))]; $c = $e -shr 24; $d = $e -band 0xFFFFFF
    $t = switch ($c) {
        1 { "START v0.$d" }
        2 { "xHCI wait done: reason $($d -shr 20), $((($d -band 0xFFFFF) * 100)) ms" }
        3 { $k = $d -shr 16; $r = ($d -shr 8) -band 0xFF; $o = $d -band 0xFF
            "adopt: " + @('', 'VBUS already on (UEFI + reattach agent)', 'source role, VBUS off', 'sink role')[$k] + (" role=0x{0:X2} 108=0x{1:X2}" -f $r, $o) }
        4 { 'OTG ON, VBUS seen at stage ' + @('E0', 'E1 hz0/buck1', 'E2 uug_full', 'E3 cp init', 'hold')[$d] }
        5 { "OTG FAIL 0x{0:X2} {1}" -f $d, $fail[[int]$d] }
        6 { 'OTG OFF ' + @('(108 write fail)', 'ok', '(restore gave up)')[$d] }
        7 { "detach cc=0x{0:X2}" -f $d }
        8 { if ($d -band 0x100) { "attach (DRP) cc=0x{0:X2}" -f ($d -band 0xFF) } else { "attach cc=0x{0:X2}" -f $d } }
        9 { if ($d -eq 0xFF) { 'DRP role write FAILED' } else { 'external VBUS gone -> DRP look4connection' } }
        10 { "xHCI stopped (USBCMD 0x{0:X}) -> VBUS cut" -f $d }
        11 { "VBUS back after $($d * 100) ms" }
        12 { "no CCS 6 s -> VBUS cycle #$d" }
        13 { if ($d) { 'HOLD end (SPMI fail) -> OTG off' } else { 'HOLD end: no VBUS seen -> OTG off' } }
        14 { "SPMI lost ($d ticks) -> OTG off" }
        15 { "port connect mask -> $d" }
        16 { if ($d -band 0xF00000) { "SC858x not reachable (I2C upstream/clock, up=$($d -band 0xF))" } else { "SC858x id 0x{0:X2} ok={1}" -f ($d -band 0xFF), ($d -shr 8) } }
        17 { "Mode $d" }
        default { "code $c data 0x{0:X}" -f $d }
    }
    Write-Host ("    {0,3}: {1}" -f $i, $t)
}
