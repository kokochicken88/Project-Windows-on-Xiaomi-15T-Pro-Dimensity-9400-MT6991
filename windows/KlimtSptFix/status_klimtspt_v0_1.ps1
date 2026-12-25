# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# status_klimtspt_v0_1.ps1 - Live MT6363 SELFWDT / SPT disarm & PMIC diagnostic view
$ErrorActionPreference = 'SilentlyContinue'

function SvcState([string]$Name) {
    $s = Get-Service -Name $Name -ErrorAction SilentlyContinue
    if (-not $s) { return 'NOT_INSTALLED' }
    return $s.Status.ToString().ToUpper()
}

function RegVal($Props, [string]$Name, $Def = 0) {
    if ($null -eq $Props) { return $Def }
    $p = $Props.PSObject.Properties[$Name]
    if ($null -eq $p) { return $Def }
    return [uint32]$p.Value
}

$resMap = @{
    0 = 'INIT'
    1 = 'READONLY (Mode 1, zero writes)'
    2 = 'ALREADY_OFF (0x0A14 bit 0 already 0)'
    3 = 'DISARMED_OK (0x0A14 bit 0 cleared & verified!)'
    4 = 'WRITE_BLOCKED (0x0A14 bit 0 stayed 1 - PMIF MPU?)'
    5 = 'CHIP_MISMATCH (refused write)'
    6 = 'BUS_ERROR'
}

$statusPath = 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtSptFix\Parameters\Status'
$p = Get-ItemProperty -Path $statusPath -ErrorAction SilentlyContinue

Write-Host '================ KlimtSptFix v0.1 Status ================'
Write-Host ("Services  : KlimtSptFix={0}  KlimtBtn={1}" -f (SvcState 'KlimtSptFix'), (SvcState 'KlimtBtn'))

if ($null -eq $p) {
    Write-Host 'Status    : No telemetry yet (is KlimtSptFix running?)'
    exit 0
}

$mode   = RegVal $p 'Mode'
$ticks  = RegVal $p 'Ticks'
$res    = RegVal $p 'Result'
$cid    = RegVal $p 'ChipId'
$cidOk  = RegVal $p 'ChipIdOk'
$blk    = RegVal $p 'WriteBlocked'
$wAtt   = RegVal $p 'WriteAttempts'
$disCnt = RegVal $p 'DisarmCount'
$rearm  = RegVal $p 'RearmSeen'
$bef    = RegVal $p 'SelfWdtBefore'
$aft    = RegVal $p 'SelfWdtAfter'
$now    = RegVal $p 'SelfWdtNow'

$resTxt = if ($resMap.ContainsKey([int]$res)) { $resMap[[int]$res] } else { "UNKNOWN($res)" }

Write-Host ("Driver    : Mode={0}  Ticks={1}  MapFail={2}  GuardTrips={3}" -f `
    $mode, $ticks, (RegVal $p 'MapFail'), (RegVal $p 'GuardTrips'))
Write-Host ("SPMI Bus  : ok={0}  err={1}  lockTimeouts={2}  busErr={3}" -f `
    (RegVal $p 'SpmiOk'), (RegVal $p 'SpmiErr'), (RegVal $p 'LockTimeouts'), (RegVal $p 'BusErrors'))
Write-Host ("MT6363 ID : 0x{0:X8} (ok={1})" -f $cid, $cidOk)
Write-Host ("SELFWDT   : 0x0A14  Before=0x{0:X2} -> After=0x{1:X2} -> Now=0x{2:X2}" -f $bef, $aft, $now)
Write-Host ("Verdict   : {0}" -f $resTxt)
Write-Host ("Counters  : WriteAttempts={0}  DisarmCount={1}  RearmSeen={2}  WriteBlocked={3}" -f `
    $wAtt, $disCnt, $rearm, $blk)

Write-Host '---- MT6363 Live Snapshot (read-only) ----'
Write-Host ("PON/POFF  : PON[0xC]=0x{0:X2}  POFF[0xD]=0x{1:X4}  POFF2[0xF]=0x{2:X2}  THR[0x10]=0x{3:X2}  TOP[0x1E]=0x{4:X2}" -f `
    (RegVal $p 'PonSts'), (RegVal $p 'PoffSts'), (RegVal $p 'PoffSts2'), (RegVal $p 'StsThrLoc'), (RegVal $p 'TopStatus'))
Write-Host ("WDT/PMRC  : WDTRSTB[0x139]=0x{0:X2}  PMRC[0x190..1]=0x{1:X2}/0x{2:X2}  VR_SDN4_5[0x218]=0x{3:X4}" -f `
    (RegVal $p 'WdtRstb'), (RegVal $p 'PmrcEn0'), (RegVal $p 'PmrcEn1'), (RegVal $p 'VrSdnMode45'))
Write-Host ("STRUP/PSC : HOLD[0xA08]=0x{0:X2}  PHASE[0xA0D]=0x{1:X2}  C11[0xA0E]=0x{2:X2}  C12[0xA0F]=0x{3:X2}  C10[0xA10]=0x{4:X2}  C4[0xA1A]=0x{5:X2}" -f `
    (RegVal $p 'PwrHold'), (RegVal $p 'BootPhase'), (RegVal $p 'StrupCon11'), (RegVal $p 'StrupCon12'), (RegVal $p 'PscCon10'), (RegVal $p 'StrupCon4'))
$va15c0 = RegVal $p 'Va15Con0'
Write-Host ("VA15 LDO  : CON0[0x1CB1]=0x{0:X2} (EN={1} LPM={2})  CON1[0x1CB2]=0x{3:X2}  OP_EN[0x1CB5]=0x{4:X2}  VOSEL[0x1F24]=0x{5:X2}" -f `
    $va15c0, ($va15c0 -band 1), (($va15c0 -shr 1) -band 1), (RegVal $p 'Va15Con1'), (RegVal $p 'Va15OpEn'), (RegVal $p 'Va15Vosel'))
Write-Host ("TOPRGU    : MODE=0x{0:X8}  STA=0x{1:X8}  NR=0x{2:X8}  NR2=0x{3:X8}" -f `
    (RegVal $p 'RguMode'), (RegVal $p 'RguSta'), (RegVal $p 'RguNr'), (RegVal $p 'RguNr2'))
Write-Host ("PMIF-MPU  : CTRL=0x{0:X8}  RGN_EN=0x{1:X8}  RGN_EN2=0x{2:X8}  OTHERS=0x{3:X8}" -f `
    (RegVal $p 'MpuCtrl'), (RegVal $p 'MpuRgnEn'), (RegVal $p 'MpuRgnEn2'), (RegVal $p 'MpuOthersEn'))
