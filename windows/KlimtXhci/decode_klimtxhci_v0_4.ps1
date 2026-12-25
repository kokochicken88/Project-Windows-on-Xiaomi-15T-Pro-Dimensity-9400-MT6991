# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  decode_klimtxhci_v0_4.ps1 (ASCII) - decodes the KlimtXhci v0.1..v0.4 diagnostics that klimt_pe_build_v0_26 -Mode Fix
  copies into pe_fixhive.txt (section "===== Services KlimtXhci").
  Usage:  powershell -ExecutionPolicy Bypass -File decode_klimtxhci_v0_4.ps1 -File D:\pe_fixhive.txt
#>
param([string]$File = 'D:\pe_fixhive.txt')
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $File)) { throw "not found: $File" }
$lines = Get-Content -LiteralPath $File
$in = $false; $v = @{}
foreach ($l in $lines) {
    if ($l -match '^===== Services KlimtXhci') { $in = $true; continue }
    if ($in -and $l -match '^=====|^----- ') { break }
    if ($in -and $l -match '^\s+(\S+)\s+REG_DWORD\s+0x([0-9a-fA-F]+)') { $v[$Matches[1]] = [Convert]::ToUInt32($Matches[2], 16) }
}
if (!$v.ContainsKey('Version')) { Write-Host 'No KlimtXhci diagnostics in this file (driver not installed yet, or it never started in Windows).'; exit 0 }
function HexV($n) { if ($v.ContainsKey($n)) { '0x{0:X}' -f $v[$n] } else { '-' } }
function Val($n) { if ($v.ContainsKey($n)) { $v[$n] } else { '-' } }
$state = @{ 0 = 'loaded, not started'; 1 = 'hardware prepared'; 2 = 'RUNNING'; 3 = 'stopped in order'; 8 = 'refused to start (Mode 0 or boot guard)'; 9 = 'start error' }
$st = [int](Val 'State')
Write-Host ("KlimtXhci v0.{0}  State {1} ({2})  InitStep {3}  InitSts {4}  alive {5} s" -f $v['Version'], $st, $state[$st], (Val 'InitStep'), (HexV 'InitSts'), (Val 'AliveSec'))
Write-Host ("  Mode {0}  GuardRunning {1}  GuardTrips {2}" -f (Val 'Mode'), (Val 'GuardRunning'), (Val 'GuardTrips'))
$o = [uint32](Val 'Offsets')
Write-Host ("  caps: slots {0} ports {1} (USB2 {2}, USB3 {3})  HCCPARAMS1 {4}  CAPLENGTH 0x{5:X} RTSOFF 0x{6:X} DBOFF 0x{7:X}  scratchpads {8}" -f (Val 'MaxSlots'), (Val 'MaxPorts'), (Val 'Ports20'), (Val 'Ports30'), (HexV 'HccParams1'), ($o -shr 24), ((($o -shr 12) -band 0xFFF) * 16), (($o -band 0xFFF) * 16), (Val 'Scratch'))
Write-Host ("  USBCMD {0} USBSTS {1} PORTSC1 {2} PORTSC2 {3} PORTSC3 {4} PORTSC4 {5}" -f (HexV 'UsbCmd'), (HexV 'UsbSts'), (HexV 'PortSc01'), (HexV 'PortSc02'), (HexV 'PortSc03'), (HexV 'PortSc04'))
Write-Host ("  events {0} (via interrupt: {1} interrupts; via 16 ms poll: {2} of {3} polls)  stray {4}" -f (Val 'Events'), (Val 'Intrs'), (Val 'PollEvents'), (Val 'PollRuns'), (Val 'Stray'))
Write-Host ("  commands {0} timeouts {1}   slots enabled {2}  configures {3}   transfers ok {4} errors {5}  cancels {6} recovers {7}" -f (Val 'Cmds'), (Val 'CmdTimeouts'), (Val 'SlotsEnabled'), (Val 'Configs'), (Val 'Xfers'), (Val 'XferErrs'), (Val 'Cancels'), (Val 'Recovers'))
Write-Host ("  v0.2: root hub interrupt transfers {0} (failed {1}), control URBs in {2}, capability queries {3}, controller resets {4}, NoSsPort {5}" -f (Val 'RhIntReqs'), (Val 'RhIntFails'), (Val 'RhCtrlIn'), (Val 'CapQueries'), (Val 'Resets'), (Val 'NoSsUsed'))
Write-Host ("  root hub: control {0}  interrupt completions {1}  port events {2}   unsupported URBs {3}  pool fails {4}  job queue full {5}  last HSE/HCE USBSTS {6}" -f (Val 'RhCtrl'), (Val 'RhInts'), (Val 'PortEvents'), (Val 'Unsupported'), (Val 'PoolFail'), (Val 'JobFull'), (HexV 'LastUsbSts'))
$spd = @{ 1 = 'FS'; 2 = 'LS'; 3 = 'HS'; 4 = 'SS' }
$xt = @{ 1 = 'Iso OUT'; 2 = 'Bulk OUT'; 3 = 'Int OUT'; 4 = 'Control'; 5 = 'Iso IN'; 6 = 'Bulk IN'; 7 = 'Int IN' }
for ($j = 0; $j -lt 8; $j++) {
    $e = $v[('Ep{0:D2}' -f $j)]; if (!$e) { continue }
    Write-Host ("  EP ctx: slot {0} dci {1} {2} {3}  MTK dw5 pkts {4} cs {5}" -f ($e -shr 24), (($e -shr 19) -band 0x1F), $xt[[int](($e -shr 16) -band 7)], $spd[[int](($e -shr 12) -band 0xF)], ($e -band 0x7F), (($e -shr 8) -band 7))
}
$cc = @{ 1 = 'Success'; 2 = 'DataBuffer'; 3 = 'Babble'; 4 = 'USB Transaction Error'; 5 = 'TRB Error'; 6 = 'Stall'; 7 = 'Resource'; 8 = 'Bandwidth'; 9 = 'No Slots'; 11 = 'Slot Not Enabled'; 12 = 'EP Not Enabled'; 13 = 'Short Packet'; 17 = 'Parameter'; 19 = 'Context State'; 26 = 'Stopped'; 255 = 'TIMEOUT' }
$trb = @{ 9 = 'EnableSlot'; 10 = 'DisableSlot'; 11 = 'AddressDevice'; 12 = 'ConfigureEP'; 13 = 'EvaluateCtx'; 14 = 'ResetEP'; 15 = 'StopEP'; 16 = 'SetTRDeq'; 17 = 'ResetDevice'; 23 = 'NoOp' }
function CcS($c) { if ($cc.ContainsKey([int]$c)) { "$c $($cc[[int]$c])" } else { "$c" } }
$n = [int](Val 'EvCount'); $cnt = [Math]::Min($n, 32)
Write-Host "  events ($n total, last $cnt, oldest first):"
for ($i = 0; $i -lt $cnt; $i++) {
    $e = $v[('Ev{0:D2}' -f $i)]; $c = $e -shr 24; $d = $e -band 0xFFFFFF
    $t = switch ($c) {
        1 { "START v0.$d" }
        2 { "HC start: step $($d -shr 16) status 0x{0:X4} (19 = running + NoOp ok, 18 = NoOp failed, 11..15 = halt/reset/run timeout)" -f ($d -band 0xFFFF) }
        3 { "caps: slots $($d -shr 16) ports $(($d -shr 8) -band 0xFF) CSZ $(($d -shr 4) -band 1) AC64 $($d -band 1)" }
        4 { "protocol: ports $($d -shr 16)..$(($d -shr 16) + (($d -shr 12) -band 0xF) - 1) USB $(($d -shr 8) -band 0xF).$('{0:X2}' -f ($d -band 0xFF))" }
        5 { $ch = ($d -shr 8) -band 0x7F; $nm = @(); $bits = 'CSC', 'PEC', 'WRC', 'OCC', 'PRC', 'PLC', 'CEC'; for ($b = 0; $b -lt 7; $b++) { if ($ch -band (1 -shl $b)) { $nm += $bits[$b] } }
            "port $($d -shr 16) event: changes [$($nm -join ' ')] speed $($spd[[int](($d -shr 4) -band 0xF)]) CCS $($d -band 1) PED $(($d -shr 1) -band 1)" }
        6 { $ty = $d -shr 16; "cmd $($trb[[int]$ty]) -> $(CcS (($d -shr 8) -band 0xFF)) slot $($d -band 0xFF)" }
        7 { "cmd TIMEOUT $($trb[[int]$d])" }
        8 { if (($d -shr 16) -eq 0xFF) { "EnableSlot FAILED cc $(CcS ($d -band 0xFF))" } else { "slot $($d -shr 16) enabled: $($spd[[int](($d -shr 8) -band 0xFF)]) root port $($d -band 0xFF)" } }
        9 { $a = ($d -shr 8) -band 0xFF; if ($a -eq 0xBB) { "slot $($d -shr 16) AddressDevice(BSR=1) -> $(CcS ($d -band 0xFF))" } else { "slot $($d -shr 16) AddressDevice -> address $a, $(CcS ($d -band 0xFF))" } }
        10 { "slot $($d -shr 16) ConfigureEP (ctx entries $(($d -shr 8) -band 0xFF)) -> $(CcS ($d -band 0xFF))" }
        11 { "EP ctx slot $($d -shr 19) dci $(($d -shr 14) -band 0x1F) $($xt[[int](($d -shr 11) -band 7)]) MTK dw5=0x{0:X3}" -f ($d -band 0x7FF) }
        12 { "transfer ERROR slot $($d -shr 16) dci $(($d -shr 8) -band 0xFF): $(CcS ($d -band 0xFF))" }
        13 { if ((($d -band 0xF0) -eq 0xC0)) { "EP reset (drop+add) slot $($d -shr 16) dci $(($d -shr 8) -band 0xFF) cc $($d -band 0xF)" } else { "EP recover slot $($d -shr 16) dci $(($d -shr 8) -band 0xFF) state $(($d -shr 4) -band 0xF) setdeq cc $($d -band 0xF)" } }
        14 { "transfer cancelled slot $($d -shr 16) dci $(($d -shr 8) -band 0xFF)" }
        15 { "root hub: unknown request type 0x{0:X2} req {1} wValue {2} -> STALL" -f ($d -shr 16), (($d -shr 8) -band 0xFF), ($d -band 0xFF) }
        16 { "ResetDevice slot $($d -shr 8) -> $(CcS ($d -band 0xFF))" }
        17 { "DisableSlot slot $($d -shr 8) -> $(CcS ($d -band 0xFF))" }
        18 { "hub info slot $($d -shr 16): ports $(($d -shr 8) -band 0xFF) TTs $(($d -shr 4) -band 0xF) TT think $($d -band 0xF)" }
        19 { "BOOT GUARD: previous boot ended while running (trip $d of 3)" }
        20 { "buffer pool exhausted/failed (code 0x{0:X})" -f $d }
        21 { "unsupported URB function 0x{0:X}" -f $d }
        22 { "host controller event cc $(CcS $d)" }
        23 { $f = @{ 1 = 'ENABLE'; 2 = 'SUSPEND'; 4 = 'RESET'; 8 = 'POWER'; 16 = 'C_CONNECTION'; 17 = 'C_ENABLE'; 18 = 'C_SUSPEND'; 19 = 'C_OVERCURRENT'; 20 = 'C_RESET' }
             $fe = ($d -shr 8) -band 0xFF; "port $($d -shr 16) $(if ($d -band 1) { 'SET' } else { 'CLEAR' }) $($f[[int]$fe])" }
        24 { "slot $($d -shr 16) ep0 max packet -> $($d -band 0xFFFF)" }
        25 { "job queue FULL (type $d)" }
        26 { "root hub info: USB2 ports $($d -shr 8), USB3 ports $($d -band 0xFF)" }
        27 { "UCX controller reset request #$d" }
        28 { "UcxUsbDeviceCreate failed 0x{0:X}" -f $d }
        29 { "new USB device: $($spd[[int]($d -shr 20)]) depth $(($d -shr 16) -band 0xF) root port $(($d -shr 8) -band 0xFF) route 0x{0:X2}" -f ($d -band 0xFF) }
        31 { if ($d -eq 0xEEEEEE) { 'USB2 port info: BAD request (no array)' } else { "USB2 port info: UCX asked $($d -shr 16) port(s), info size $(($d -shr 4) -band 0xFFF), filled $($d -band 0xF)" } }
        32 { if ($d -eq 0xEEEEEE) { 'USB3 port info: BAD request' } else { "USB3 port info: UCX asked $($d -shr 16) port(s), info size $(($d -shr 4) -band 0xFFF), filled $($d -band 0xF)" } }
        33 { switch ($d -shr 8) { 0 { if (($d -band 0xFF) -eq 0xCC) { 'root hub interrupt transfer CANCELLED by UCX' } else { "root hub interrupt transfer #$($d -band 0xFF) pending" } } 1 { "root hub interrupt transfer completed at once, change map 0x{0:X2}" -f ($d -band 0xFF) } 2 { 'root hub interrupt transfer: a second one arrived, old one cancelled' } 3 { 'root hub interrupt transfer: could not be held (already cancelled)' } default { "root hub interrupt 0x{0:X}" -f $d } } }
        34 { if ($d -eq 0xFFFFFF) { 'root hub control URB without URB' } else { "root hub control URB in: type 0x{0:X2} req {1} wValue-lo {2}" -f ($d -shr 16), (($d -shr 8) -band 0xFF), ($d -band 0xFF) } }
        35 { $g = @{ 0xCEEB23 = 'CHAINED_MDLS'; 0x051E1F = 'STATIC_STREAMS'; 0x5C630D = 'SELECTIVE_SUSPEND'; 0x563183 = 'FUNCTION_SUSPEND'; 0x8A8A27 = 'HIGH_BANDWIDTH_ISOCH'; 0xA885A6 = 'DEVICE_CONNECTION_HIGH_SPEED_COMPATIBLE'; 0x2F776C = 'DEVICE_CONNECTION_SUPER_SPEED_COMPATIBLE'; 0xB76D52 = 'CLEAR_TT_BUFFER_ON_ASYNC_TRANSFER_CANCEL'; 0x6E6472 = 'TIME_SYNC' }
             $nm = if ($g.ContainsKey([int]$d)) { $g[[int]$d] } else { 'unknown' }; "UCX capability query 0x{0:X6} ({1})" -f $d, $nm }
        36 { if ($d -eq 1) { '  -> answered NOT_SUPPORTED' } else { '  -> answered NOT_IMPLEMENTED (unknown GUID)' } }
        37 { "NoSsPort = $d (1 = USB3 port hidden from Windows)" }
        30 { "USB legacy support: semaphores before 0x{0:X2} after 0x{1:X2} (bit0 BIOS, bit8 OS), waited {2} x100 us" -f ($d -shr 16), (($d -shr 8) -band 0xFF), ($d -band 0xFF) }
        default { "code $c data 0x{0:X6}" -f $d }
    }
    Write-Host ("    {0,2}: {1}" -f $i, $t)
}
