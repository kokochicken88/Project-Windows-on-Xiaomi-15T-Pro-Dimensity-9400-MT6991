# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  klimt_wrcheck_v0_2.ps1 (2026-11-14) v0.2 - READ-ONLY check of the KlimtUfs v0.5 write test, run from the PC (Android, root).
    powershell -ExecutionPolicy Bypass -File .\klimt_wrcheck_v0_2.ps1 -Step Before    (before booting WinPE)
    powershell -ExecutionPolicy Bypass -File .\klimt_wrcheck_v0_2.ps1 -Step After     (back in Android afterwards)
    powershell -ExecutionPolicy Bypass -File .\klimt_wrcheck_v0_2.ps1 -Step After -Expect esp-head   (after the ESP write test)
  v0.2: -Expect lists regions that must change (esp-head, msr-all, win-head, win-tail); everything else must not.
  Results: klimt_wrcheck\<time>_<step> next to this script. The phone keeps before.hash between the two runs.
#>
param([Parameter(Mandatory = $true)][ValidateSet('Before', 'After')][string]$Step,
      [ValidateSet('esp-head', 'msr-all', 'win-head', 'win-tail')][string[]]$Expect = @(),
      [string]$Adb = '', [string]$Out = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (!$Out) { $Out = Join-Path $here 'klimt_wrcheck' }
$ph = '/data/local/tmp/klimt_wrcheck'
$s = $Step.ToLower()
if (!$Adb) {
    $c = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($c) { $Adb = $c.Source } else { throw 'adb.exe not found - pass -Adb <path>' }
}
function Sh([string]$cmd) { return ((& $Adb shell "su -c '$cmd'") -join "`n") }
$dev = @((& $Adb devices) | Where-Object { $_ -match "`tdevice$" })
if ($dev.Count -ne 1) { throw "need exactly one adb device in 'device' state (found $($dev.Count))" }
if ((Sh 'id') -notmatch 'uid=0') { throw 'no root shell' }
Sh "mkdir -p $ph && chown -R 2000:2000 $ph && chmod -R u+rwX,go+rX $ph" | Out-Null
$sh = Join-Path $here 'klimt_wrcheck_v0_2.sh'
& $Adb push $sh "$ph/klimt_wrcheck_v0_2.sh" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'adb push failed' }
Write-Host "     hashing the UFS regions ($Step) ..."
$ex = ($Expect -join ',')
Sh "sh $ph/klimt_wrcheck_v0_2.sh $s $ex" | Out-Null
$done = Sh "cat $ph/${s}_done.txt 2>/dev/null"
$dest = Join-Path $Out ((Get-Date -Format 'yyyyMMdd_HHmmss') + "_$s")
New-Item -ItemType Directory -Force -Path $dest | Out-Null
& $Adb pull $ph $dest | Out-Null
$rp = Join-Path $dest "klimt_wrcheck\$s.txt"
if (Test-Path $rp) { [IO.File]::ReadAllLines($rp, (New-Object System.Text.UTF8Encoding($false))) | ForEach-Object { Write-Host $_ } }
Write-Host "=== $done  (saved to $dest) ==="
