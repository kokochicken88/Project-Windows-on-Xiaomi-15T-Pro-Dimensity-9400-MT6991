# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026-2027 Ko_KO_CHICKEN
<#
  klimt_modemfiles_v0_1.ps1 - run on the PC while the phone is in Android (root, USB debugging).
    powershell -ExecutionPolicy Bypass -File .\klimt_modemfiles_v0_1.ps1
  Makes the folder klimt_modemfiles next to this script. Copy that folder to the phone, start Windows there and
  double-click klimt_modemfiles_put_v0_1.cmd in it.
  The folder holds your IMEI and radio calibration. Keep it private and never upload it.
#>
param([string]$Adb = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$dest = Join-Path $here 'klimt_modemfiles'
$ph = '/data/local/tmp/klimt_modemfiles'
if (!$Adb) {
    $c = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($c) { $Adb = $c.Source } else { throw 'adb.exe not found - pass -Adb <path>' }
}
function Sh([string]$cmd) { return ((& $Adb shell "su -c '$cmd'") -join "`n") }
if (Test-Path -LiteralPath $dest) { throw "$dest exists already - rename or delete it first" }
$dev = @((& $Adb devices) | Where-Object { $_ -match "`tdevice$" })
if ($dev.Count -ne 1) { throw "need exactly one adb device in 'device' state (found $($dev.Count))" }
if ((Sh 'id') -notmatch 'uid=0') { throw 'no root shell' }
Sh "rm -rf $ph; mkdir -p $ph && chown 2000:2000 $ph" | Out-Null
& $Adb push (Join-Path $here 'klimt_modemfiles_v0_1.sh') "$ph/run.sh" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'adb push failed' }
Sh "sh $ph/run.sh $ph" | Out-Null
$done = Sh "cat $ph/done.txt 2>/dev/null"
try {
    if ($done -notmatch 'MODEMFILES: OK') { throw "the copy failed on the phone: $done" }
    Sh "chown -R 2000:2000 $ph" | Out-Null
    New-Item -ItemType Directory -Path $dest | Out-Null
    $tar = Join-Path $dest 'modemfiles.tar'
    & $Adb pull "$ph/modemfiles.tar" $tar | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'adb pull failed' }
    & "$env:SystemRoot\System32\tar.exe" -xf $tar -C $dest
    if ($LASTEXITCODE -ne 0) { throw 'unpacking failed' }
    Remove-Item -LiteralPath $tar
    Copy-Item -LiteralPath (Join-Path $here 'klimt_modemfiles_put_v0_1.cmd') -Destination $dest
} finally {
    Sh "rm -rf $ph" | Out-Null
}
Write-Host "=== $done ==="
if ($done -notmatch 'vendor.name=klimt_global') { Write-Host 'This is not the global model: read "Other models" in the README before you build.' }
Write-Host "Copy this folder to the phone: $dest"
