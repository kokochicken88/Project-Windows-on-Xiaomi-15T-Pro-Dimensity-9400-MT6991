# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# Read diagnostics from an offline Windows SYSTEM hive. Elevated PowerShell.
param([string]$W = 'E:')
$ErrorActionPreference = 'Stop'
$hive = Join-Path $W 'Windows\System32\config\SYSTEM'
if (!(Test-Path -LiteralPath $hive)) { throw "SYSTEM hive not found: $hive" }
$alias = 'KlimtAudit_' + [guid]::NewGuid().ToString('N')
$loaded = $false
$select = $null
try {
    & reg.exe load "HKLM\$alias" $hive
    if ($LASTEXITCODE -ne 0) { throw "reg load failed: $LASTEXITCODE" }
    $loaded = $true
    $select = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey("$alias\Select")
    if ($null -eq $select) { throw 'SYSTEM\Select is missing' }
    $current = $select.GetValue('Current')
    if ($null -eq $current -or [int]$current -lt 1 -or [int]$current -gt 999) {
        throw 'Invalid SYSTEM\Select\Current'
    }
    $select.Close()
    $select = $null
    $cs = 'ControlSet{0:D3}' -f [int]$current
    foreach ($key in "HKLM\$alias\$cs\Enum\ACPI\KLMT0001", "HKLM\$alias\$cs\Services\KlimtTouch") {
        Write-Host "== $key"
        & reg.exe query $key /s
        if ($LASTEXITCODE -ne 0) { Write-Warning "Key query failed ($LASTEXITCODE): $key" }
    }
} finally {
    if ($null -ne $select) { $select.Close() }
    if ($loaded) {
        & reg.exe unload "HKLM\$alias"
        if ($LASTEXITCODE -ne 0) { Write-Warning "Could not unload HKLM\$alias ($LASTEXITCODE)" }
    }
}
