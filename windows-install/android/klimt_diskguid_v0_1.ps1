# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  klimt_diskguid_v0_1.ps1 (2026-11-14) - write a random disk GUID into the LU2 GPT (it is all zeros today).
  Only the disk-GUID bytes and header CRCs of both GPT headers change; checked before and after writing.
  Android booted, rooted. Uses klimt_gpt (v0.2) and klimt_sgdisk from this folder.
    powershell -ExecutionPolicy Bypass -File .\klimt_diskguid_v0_1.ps1
#>
param([string]$Adb = '', [string]$Out = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (!$Out) { $Out = Join-Path $here 'klimt_diskguid' }
$ph = '/data/local/tmp/klimt_diskguid'
if (!$Adb) {
    $c = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($c) { $Adb = $c.Source } else { throw 'adb.exe not found - pass -Adb <path>' }
}
function Sh([string]$cmd) { return ((& $Adb shell "su -c '$cmd'") -join "`n") }
$dev = @((& $Adb devices) | Where-Object { $_ -match "`tdevice$" })
if ($dev.Count -ne 1) { throw "need exactly one adb device in 'device' state (found $($dev.Count))" }
if ((Sh 'id') -notmatch 'uid=0') { throw 'no root shell' }
Sh "mkdir -p $ph && chown -R 2000:2000 $ph && chmod -R u+rwX,go+rX $ph" | Out-Null
foreach ($t in @(@{ N = 'klimt_gpt'; R = ''; W = 'klimt_gpt v0\.2' }, @{ N = 'klimt_sgdisk'; R = '--version'; W = 'version 1\.0\.10' })) {
    $bin = Join-Path $here $t.N
    if (!(Test-Path $bin)) { throw "$bin missing (build the tools with build_android_tools.sh first)" }
    & $Adb push $bin "$ph/$($t.N)" | Out-Null
    Sh "chmod 755 $ph/$($t.N)" | Out-Null
    if ((Sh "sha256sum $ph/$($t.N)").Split(' ')[0] -ne (Get-FileHash -LiteralPath $bin -Algorithm SHA256).Hash.ToLower()) { throw "$($t.N) on the phone does not match" }
    if ((Sh "$ph/$($t.N) $($t.R) 2>&1") -notmatch $t.W) { throw "$($t.N) does not run on the phone" }
}
& $Adb push (Join-Path $here 'klimt_diskguid_v0_1.sh') "$ph/klimt_diskguid_v0_1.sh" | Out-Null
Write-Host ''
Write-Host '  Writes a random disk GUID into both LU2 GPT headers (16 bytes + CRC each). Partition entries do not change.' -ForegroundColor Yellow
Write-Host '  The bootloader checks only the signature and the CRCs; the old GPT regions are saved for rollback.' -ForegroundColor Yellow
if ((Read-Host 'Type SET GUID to continue') -cne 'SET GUID') { Write-Host 'cancelled - nothing was changed'; exit 1 }
Sh "sh $ph/klimt_diskguid_v0_1.sh" | Out-Null
$done = Sh "cat $ph/done.txt 2>/dev/null"
$dest = Join-Path $Out (Get-Date -Format 'yyyyMMdd_HHmmss')
New-Item -ItemType Directory -Force -Path $dest | Out-Null
& $Adb pull $ph $dest | Out-Null
$rp = Join-Path $dest 'klimt_diskguid\diskguid.txt'
if (Test-Path $rp) { Get-Content $rp | ForEach-Object { Write-Host $_ } }
Write-Host "=== $done  (saved to $dest; rollback plan in klimt_diskguid\rollback) ==="
