# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# KlimtTouch v0.2r: inject into the OFFLINE Windows image (elevated PowerShell, ASCII, safe to re-run)
param([string]$W = 'E:')
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$pkg  = Join-Path $here 'package-v0_2r'
$inf  = Join-Path $pkg 'KlimtTouch.inf'
if (!(Test-Path "$W\Windows\System32\ntoskrnl.exe")) { Write-Host ">>> $W is not the offline Windows partition. Use -W X:"; exit 1 }
if (!(Test-Path $inf)) { Write-Host ">>> $inf not found - run build_touch_v0_2r.cmd first"; exit 1 }
$marker = Join-Path $pkg 'BUILD_COMPLETE.json'
if (!(Test-Path $marker)) { throw 'No successful v0.2r build marker. Run build_touch_v0_2r.cmd.' }
$hashes = Get-Content -LiteralPath $marker -Raw | ConvertFrom-Json
foreach ($name in @('KlimtTouch.sys','KlimtTouch.inf','KlimtTouch.cat')) {
  if ((Get-FileHash (Join-Path $pkg $name) -Algorithm SHA256).Hash -ne $hashes.$name) { throw "Package changed since build: $name" }
}
$s = Get-AuthenticodeSignature (Join-Path $pkg 'KlimtTouch.sys')
if ($null -eq $s.SignerCertificate) { throw 'KlimtTouch.sys has no signature - it would not load (Code 52).' }
& dism.exe "/Image:$W\" /Add-Driver "/Driver:$inf" /ForceUnsigned
if ($LASTEXITCODE -ne 0) { Write-Host ">>> DISM failed ($LASTEXITCODE)"; exit 1 }
& dism.exe "/Image:$W\" /Get-Drivers /Format:Table | Select-String -Pattern 'klimtouch|KlimtTouch|klimt WoA'
Write-Host '=== KlimtTouch v0.2r injected ==='
