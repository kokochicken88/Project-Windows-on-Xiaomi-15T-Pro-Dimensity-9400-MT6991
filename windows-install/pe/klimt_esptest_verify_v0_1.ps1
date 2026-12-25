# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  klimt_esptest_verify_v0_1.ps1 (2026-11-14) - PC check of the KlimtUfs v0.5 ESP write test (PE builder, -Mode EspTest).
  After boot 1 and boot 2 the stick holds klimt_verify1 / klimt_verify2 = the files read back from klimt_esp.
    powershell -ExecutionPolicy Bypass -File .\klimt_esptest_verify_v0_1.ps1 -Usb D
#>
param([Parameter(Mandatory = $true)][string]$Usb)
$ErrorActionPreference = 'Stop'
$Usb = $Usb.Trim().TrimEnd(':', '\').ToUpperInvariant()
$man = "$($Usb):\klimt_esptest\manifest.txt"
if (!(Test-Path -LiteralPath $man)) { throw "$man not found - is $($Usb): the klimt EspTest stick?" }
$lines = [IO.File]::ReadAllLines($man, (New-Object System.Text.UTF8Encoding($false))) | Where-Object { $_ -match '^[0-9a-f]{64}  ' }
Write-Host "     manifest: $($lines.Count) files"
foreach ($f in 'pe_esptest.txt') { if (Test-Path "$($Usb):\$f") { Write-Host "----- $($Usb):\$f -----"; Get-Content "$($Usb):\$f" | ForEach-Object { Write-Host "  $_" } } }
$all = 0
foreach ($v in 'klimt_verify1', 'klimt_verify2') {
    $dir = "$($Usb):\$v"
    if (!(Test-Path -LiteralPath $dir)) { Write-Host "MISSING $dir (that boot has not run yet)"; $all++; continue }
    $bad = 0; $miss = 0
    foreach ($l in $lines) {
        $h, $rel = $l -split '  ', 2
        $p = Join-Path $dir ($rel -replace '/', '\')
        if (!(Test-Path -LiteralPath $p)) { $miss++; if ($miss -le 5) { Write-Host "  missing $rel" }; continue }
        if ((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLower() -ne $h) { $bad++; if ($bad -le 5) { Write-Host "  DIFFERENT $rel" } }
    }
    $extra = @(Get-ChildItem -LiteralPath $dir -Recurse -File | Where-Object { $_.Name -ne 'manifest.txt' }).Count - ($lines.Count - $miss)
    if ($bad -eq 0 -and $miss -eq 0) { Write-Host "OK   $($v): all $($lines.Count) files identical to what was written" }
    else { Write-Host "FAIL $($v): $bad different, $miss missing"; $all++ }
    if ($extra -ne 0) { Write-Host "     note: $extra unexpected extra files in $v" }
}
if ($all -eq 0) { Write-Host '=== ESPTEST PC CHECK: PASS (boot 1 and boot 2 read back exactly what was written) ===' }
else { Write-Host "=== ESPTEST PC CHECK: NOT PASSED ($all problem(s)) ===" }
