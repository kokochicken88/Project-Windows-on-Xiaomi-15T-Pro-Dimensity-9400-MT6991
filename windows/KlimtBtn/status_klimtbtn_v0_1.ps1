# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# status_klimtbtn_v0_1.ps1 - Live status snapshot for KlimtBtn v0.1
param([string]$OutFile = '')

function Get-U32($obj, [string]$name, [uint32]$def = 0) {
    if ($null -eq $obj) { return $def }
    $prop = $obj.PSObject.Properties[$name]
    if ($null -eq $prop -or $null -eq $prop.Value) { return $def }
    $v = [int64]$prop.Value
    if ($v -lt 0) { $v = $v + 4294967296 }
    return [uint32]($v -band 4294967295)
}

function Ev-Name([uint32]$code) {
    switch ($code) {
        1  { return 'INIT' }
        2  { return 'VOL_UP' }
        3  { return 'VOL_DN' }
        4  { return 'PWR_SLEEP' }
        5  { return 'PWR_WAKE' }
        6  { return 'PWR_LOCK' }
        7  { return 'PWR_LONG' }
        8  { return 'TORCH_ON' }
        9  { return 'TORCH_OFF' }
        10 { return 'TORCH_TIMEOUT' }
        11 { return 'TORCH_FAULT' }
        12 { return 'SHUTDOWN' }
        default { return "EV$code" }
    }
}

$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('================ KlimtBtn v0.1 Status ================')

$svc = Get-Service -Name 'KlimtBtn' -ErrorAction SilentlyContinue
$svcState = if ($svc) { $svc.Status.ToString().ToUpper() } else { 'NOT_INSTALLED' }
$lines.Add("Services  : KlimtBtn=$svcState")

$pnp = Get-PnpDevice -InstanceId 'ROOT\HIDCLASS\*' -ErrorAction SilentlyContinue | Where-Object { $_.FriendlyName -like '*klimt*' }
if ($pnp) {
    foreach ($d in $pnp) {
        $lines.Add("PnP Dev   : $($d.FriendlyName)  Status=$($d.Status)  Id=$($d.InstanceId)")
    }
}

$regPath = 'HKLM:\SYSTEM\CurrentControlSet\Services\KlimtBtn\Parameters'
$k = Get-ItemProperty -Path $regPath -ErrorAction SilentlyContinue
if (-not $k) {
    $lines.Add('Registry  : Parameters key not found')
} else {
    $mode    = Get-U32 $k 'ActiveMode' (Get-U32 $k 'Mode' 0)
    $smode   = Get-U32 $k 'ActiveSleepMode' (Get-U32 $k 'SleepMode' 0)
    $dstate  = Get-U32 $k 'DrvState' 0
    $ticks   = Get-U32 $k 'Ticks' 0
    $mapf    = Get-U32 $k 'MapFail' 0
    $gtrips  = Get-U32 $k 'GuardTrips' 0
    $spmiOk  = Get-U32 $k 'SpmiOk' 0
    $spmiErr = Get-U32 $k 'SpmiErr' 0
    $id6363  = Get-U32 $k 'Mt6363Id' 0
    $id6379  = Get-U32 $k 'Mt6379Id' 0
    $topSt   = Get-U32 $k 'TopStatus' 0
    $gpioDin = Get-U32 $k 'GpioDin' 0
    $fledEn  = Get-U32 $k 'FledEn' 0
    $fledFlt = Get-U32 $k 'FledFlt' 0
    $dispSt  = Get-U32 $k 'DisplayState' 1
    $capS3   = Get-U32 $k 'CapS3' 0
    $capS4   = Get-U32 $k 'CapS4' 0
    $capAo   = Get-U32 $k 'CapAoAc' 0
    $tOn     = Get-U32 $k 'TorchOn' 0
    $tAct    = Get-U32 $k 'TorchActualMa' 0
    $tCfg    = Get-U32 $k 'TorchCfgMa' 150
    $tMaxS   = Get-U32 $k 'TorchMaxSec' 600
    $tTog    = Get-U32 $k 'TorchToggles' 0
    $tTo     = Get-U32 $k 'TorchTimeouts' 0
    $tFlt    = Get-U32 $k 'TorchFaults' 0
    $vUp     = Get-U32 $k 'VolUpEvents' 0
    $vDn     = Get-U32 $k 'VolDnEvents' 0
    $slp     = Get-U32 $k 'SleepEvents' 0
    $wak     = Get-U32 $k 'WakeEvents' 0
    $lng     = Get-U32 $k 'LongPressIgnored' 0
    $hidOk   = Get-U32 $k 'HidSent' 0
    $hidErr  = Get-U32 $k 'HidErr' 0
    $evCnt   = Get-U32 $k 'EvCount' 0

    $pwrNow   = if (($topSt -band 0x02) -eq 0) { 'DOWN' } else { 'up' }
    $volDnNow = if (($topSt -band 0x08) -eq 0) { 'DOWN' } else { 'up' }
    $volUpNow = if (($gpioDin -band 0x10000000) -eq 0) { 'DOWN' } else { 'up' }
    $smName   = if ($smode -eq 2) { 'WIN_L_LOCK' } else { 'HID_SLEEP_0x82' }
    $dispName = switch ($dispSt) { 0 { 'OFF' } 1 { 'ON' } 2 { 'DIMMED' } default { "$dispSt" } }

    $lines.Add("Driver    : Mode=$mode DrvState=$dstate Ticks=$ticks MapFail=$mapf GuardTrips=$gtrips")
    $lines.Add("Buses     : SPMI ok=$spmiOk err=$spmiErr | MT6363_ID=0x$($id6363.ToString('X8')) MT6379_ID=0x$($id6379.ToString('X2'))")
    $lines.Add("Live Keys : Vol+=$volUpNow (GPIO60 DIN=0x$($gpioDin.ToString('X8'))) | Vol-=$volDnNow Pwr=$pwrNow (0x1E=0x$($topSt.ToString('X2')))")
    $lines.Add("Counters  : Vol+=$vUp Vol-=$vDn Sleep=$slp Wake=$wak LongIgn=$lng | HID ok=$hidOk err=$hidErr")
    $lines.Add("Power/Slp : SleepMode=$smName Display=$dispName | WinCaps S3=$capS3 S4=$capS4 ModernStandby(AoAc)=$capAo")
    $lines.Add("Torch LED : On=$tOn Current=${tAct}mA (Cfg=${tCfg}mA Max=${tMaxS}s) | 0x20E=0x$($fledEn.ToString('X2')) Flt=0x$($fledFlt.ToString('X6'))")
    $lines.Add("Torch Cnt : Toggles=$tTog Timeouts=$tTo Faults=$tFlt")

    $evBytes = $k.Events
    if ($evBytes -is [byte[]] -and $evBytes.Length -ge 4 -and $evCnt -gt 0) {
        $n = [Math]::Min($evCnt, [uint32]($evBytes.Length / 4))
        $start = if ($evCnt -gt 32) { $evCnt - 32 } else { 0 }
        $evParts = New-Object System.Collections.Generic.List[string]
        for ($i = $start; $i -lt $evCnt; $i++) {
            $slot = [int]($i % 32)
            $raw = [BitConverter]::ToUInt32($evBytes, $slot * 4)
            $code = ($raw -shr 24) -band 0xFF
            $data = $raw -band 0xFFFFFF
            $evParts.Add("$(Ev-Name $code)(0x$($data.ToString('X')))")
        }
        $lines.Add("Events($evCnt): " + ($evParts -join ', '))
    }
}

$text = ($lines -join "`r`n")
Write-Host $text
if ($OutFile -ne '') {
    [System.IO.File]::WriteAllText($OutFile, $text + "`r`n", [System.Text.Encoding]::ASCII)
}
