# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  klimt_slotcheck_v0_1.ps1 - READ-ONLY comparison of the two boot slots, run from the PC (Android, root).
    powershell -ExecutionPolicy Bypass -File .\klimt_slotcheck_v0_1.ps1
  READY = the other slot is complete. FILL = only logo and/or rotfw are empty there; images are saved to flash.
  STOP  = anything else differs: do not use the other slot.
  Results: klimt_slotcheck\<time> next to this script.
#>
param([string]$Adb = '', [string]$Out = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (!$Out) { $Out = Join-Path $here 'klimt_slotcheck' }
$ph = '/data/local/tmp/klimt_slotcheck'
if (!$Adb) {
    $c = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($c) { $Adb = $c.Source } else { throw 'adb.exe not found - pass -Adb <path>' }
}
function Sh([string]$cmd) { return ((& $Adb shell "su -c '$cmd'") -join "`n") }
$dev = @((& $Adb devices) | Where-Object { $_ -match "`tdevice$" })
if ($dev.Count -ne 1) { throw "need exactly one adb device in 'device' state (found $($dev.Count))" }
if ((Sh 'id') -notmatch 'uid=0') { throw 'no root shell' }
Sh "rm -rf $ph; mkdir -p $ph && chown -R 2000:2000 $ph && chmod -R u+rwX,go+rX $ph" | Out-Null
& $Adb push (Join-Path $here 'klimt_slotcheck_v0_1.sh') "$ph/klimt_slotcheck_v0_1.sh" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'adb push failed' }
Write-Host '     comparing the two slots ...'
Sh "sh $ph/klimt_slotcheck_v0_1.sh" | Out-Null
$done = Sh "cat $ph/done.txt 2>/dev/null"
if ($done -notmatch 'SLOTCHECK:') { throw 'the check did not finish on the phone' }
$dest = Join-Path $Out (Get-Date -Format 'yyyyMMdd_HHmmss')
New-Item -ItemType Directory -Force -Path $dest | Out-Null
& $Adb pull "$ph/." $dest | Out-Null
$rp = Join-Path $dest 'slotcheck.txt'
if (!(Test-Path -LiteralPath $rp)) { throw 'adb pull failed' }
$utf8 = New-Object System.Text.UTF8Encoding($false)
$lines = [IO.File]::ReadAllLines($rp, $utf8)
$lines | ForEach-Object { Write-Host $_ }
foreach ($l in $lines) {
    if ($l -match 'saved (\S+\.img) .*sha256 ([0-9a-f]{64})') {
        $f = Join-Path $dest $Matches[1]; $want = $Matches[2]
        if (!(Test-Path -LiteralPath $f) -or (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash.ToLower() -ne $want) { throw "$f was not copied correctly - do not flash it" }
        Write-Host "OK   $f matches the phone"
    }
}
Sh "rm -rf $ph" | Out-Null
Write-Host "=== $done  (saved to $dest) ==="
