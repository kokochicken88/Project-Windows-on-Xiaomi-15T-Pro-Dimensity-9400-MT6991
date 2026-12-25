# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  klimt_espcheck_v0_1.ps1 (2026-11-14) - Android side of the ESP write test (read-only). Needs the manifest the PE
  builder wrote next to itself (pe\esptest_manifest.txt) or on the stick (klimt_esptest\manifest.txt).
    powershell -ExecutionPolicy Bypass -File .\klimt_espcheck_v0_1.ps1 -Manifest ..\pe\esptest_manifest.txt
#>
param([Parameter(Mandatory = $true)][string]$Manifest, [string]$Adb = '', [string]$Out = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (!$Out) { $Out = Join-Path $here 'klimt_espcheck' }
$ph = '/data/local/tmp/klimt_espcheck'
if (!$Adb) {
    $c = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($c) { $Adb = $c.Source } else { throw 'adb.exe not found - pass -Adb <path>' }
}
function Sh([string]$cmd) { return ((& $Adb shell "su -c '$cmd'") -join "`n") }
if (!(Test-Path -LiteralPath $Manifest)) { throw "$Manifest not found" }
$dev = @((& $Adb devices) | Where-Object { $_ -match "`tdevice$" })
if ($dev.Count -ne 1) { throw "need exactly one adb device in 'device' state (found $($dev.Count))" }
if ((Sh 'id') -notmatch 'uid=0') { throw 'no root shell' }
Sh "mkdir -p $ph && chown -R 2000:2000 $ph && chmod -R u+rwX,go+rX $ph" | Out-Null
& $Adb push (Join-Path $here 'klimt_espcheck_v0_1.sh') "$ph/klimt_espcheck_v0_1.sh" | Out-Null
& $Adb push $Manifest "$ph/manifest.txt" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'adb push failed' }
Write-Host '     mounting klimt_esp read-only and hashing the test files ...'
Sh "sh $ph/klimt_espcheck_v0_1.sh" | Out-Null
$done = Sh "cat $ph/done.txt 2>/dev/null"
$dest = Join-Path $Out (Get-Date -Format 'yyyyMMdd_HHmmss')
New-Item -ItemType Directory -Force -Path $dest | Out-Null
& $Adb pull "$ph/espcheck.txt" $dest | Out-Null
$rp = Join-Path $dest 'espcheck.txt'
if (Test-Path $rp) { Get-Content $rp | ForEach-Object { Write-Host $_ } }
Write-Host "=== $done  (saved to $dest) ==="
