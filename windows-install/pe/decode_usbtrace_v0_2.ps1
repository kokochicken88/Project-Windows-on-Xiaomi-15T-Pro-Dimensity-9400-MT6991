# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  decode_usbtrace_v0_2.ps1 (ASCII) - run on the PC (not the phone) in the EWDK window or a normal PowerShell.
  Turns the USB boot trace from the phone (pe_usbtrace.etl, written by the KlimtUsbTrace autologger that
  klimt_pe_build_v0_30 -XhciTrace sets up) into text:
    1. usbtrace_events.txt  - Microsoft-Windows-USB-USBHUB3 / -UCX manifest events (decoded with the PC's own
                              registered manifests through Get-WinEvent).
    2. usbtrace_wpp.txt     - usbhub3 / ucx01000 WPP debug messages, best effort: downloads the public symbols of
                              the phone's own usbhub3.sys / ucx01000.sys (pe_bin\), extracts the trace formats with
                              tracepdb and decodes with tracefmt (both are in the EWDK).
  Then it packs everything into usbtrace_decoded.zip - send that zip.
  Usage:  powershell -ExecutionPolicy Bypass -File decode_usbtrace_v0_2.ps1 -Dir D:\
          (-Dir = the folder holding pe_usbtrace.etl and pe_bin\, normally the PE stick root)
#>
param([string]$Dir = 'D:\')
$ErrorActionPreference = 'Stop'
$etl = Join-Path $Dir 'pe_usbtrace.etl'
if (!(Test-Path -LiteralPath $etl)) { throw "not found: $etl (boot Windows once after the -XhciTrace Fix, shut down, then run the PE Fix again)" }
$out = Join-Path $env:TEMP ('klimt-usbtrace-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $out | Out-Null
Copy-Item -LiteralPath $etl -Destination (Join-Path $out 'pe_usbtrace.etl')
$etlc = Join-Path $out 'pe_usbtrace.etl'
Write-Host ("etl size {0:N0} bytes, work folder {1}" -f (Get-Item $etlc).Length, $out)

# ---- 1. manifest events
$ev = Join-Path $out 'usbtrace_events.txt'
$n = 0; $bad = 0
$sw = New-Object System.IO.StreamWriter($ev, $false, [Text.Encoding]::UTF8)
try {
    Get-WinEvent -Path $etlc -Oldest -ErrorAction SilentlyContinue | ForEach-Object {
        $e = $_
        if ($e.ProviderName -notmatch 'USB') { return }
        $n++
        $msg = $null
        try { $msg = $e.Message } catch { $msg = $null }
        $props = ''
        try { $props = (($e.Properties | ForEach-Object { $v = $_.Value; if ($v -is [byte[]]) { ($v | ForEach-Object { $_.ToString('X2') }) -join '' } else { "$v" } }) -join ' | ') } catch { $bad++ }
        $sw.WriteLine(('{0:HH:mm:ss.fffffff} {1} id={2} task={3} opcode={4} kw=0x{5:X}' -f $e.TimeCreated, $e.ProviderName, $e.Id, $e.TaskDisplayName, $e.OpcodeDisplayName, $e.Keywords))
        if ($msg) { $sw.WriteLine('    ' + ($msg -replace "`r?`n", ' / ')) }
        if ($props) { $sw.WriteLine('    [' + $props + ']') }
    }
} finally { $sw.Close() }
Write-Host "OK   $n USB manifest events -> usbtrace_events.txt"

# ---- 2. WPP (best effort)
function Find-Tool([string]$name) {
    $c = Get-Command $name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    $roots = @($env:WDKContentRoot, $env:WindowsSdkDir) + (Get-PSDrive -PSProvider FileSystem | ForEach-Object { Join-Path $_.Root 'Program Files\Windows Kits\10'; Join-Path $_.Root 'Program Files (x86)\Windows Kits\10' })
    foreach ($r in $roots) {
        if (!$r -or !(Test-Path $r)) { continue }
        $f = Get-ChildItem -Path $r -Filter $name -Recurse -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1
        if ($f) { return $f.FullName }
    }
    return $null
}
$wpp = Join-Path $out 'usbtrace_wpp.txt'
$log = Join-Path $out 'usbtrace_wpp_log.txt'
# v0.2: native tools write to stderr - must not stop the script; the symbol store has folders named *.pdb
$ErrorActionPreference = 'Continue'
$symchk = Find-Tool 'symchk.exe'; $tracepdb = Find-Tool 'tracepdb.exe'; $tracefmt = Find-Tool 'tracefmt.exe'
"symchk $symchk`r`ntracepdb $tracepdb`r`ntracefmt $tracefmt" | Set-Content -LiteralPath $log -Encoding ASCII
$bin = Join-Path $Dir 'pe_bin'
if ($symchk -and $tracepdb -and $tracefmt -and (Test-Path $bin)) {
    $sym = Join-Path $out 'sym'; $tmf = Join-Path $out 'tmf'
    New-Item -ItemType Directory -Path $sym, $tmf | Out-Null
    foreach ($s in 'usbhub3.sys', 'ucx01000.sys', 'usbxhci.sys') {
        $p = Join-Path $bin $s
        if (!(Test-Path $p)) { continue }
        & $symchk /if $p /s "SRV*$sym*https://msdl.microsoft.com/download/symbols" /oc $sym 2>&1 | Out-File -Append -LiteralPath $log -Encoding ASCII
    }
    Get-ChildItem -Path $sym -Filter *.pdb -Recurse -File | ForEach-Object {
        "pdb $($_.FullName)" | Out-File -Append -LiteralPath $log -Encoding ASCII
        & $tracepdb -f $_.FullName -p $tmf 2>&1 | Out-File -Append -LiteralPath $log -Encoding ASCII
    }
    $tc = @(Get-ChildItem -Path $tmf -Filter *.tmf -ErrorAction SilentlyContinue).Count
    "tmf files: $tc" | Out-File -Append -LiteralPath $log -Encoding ASCII
    if ($tc -gt 0) {
        & $tracefmt $etlc -p $tmf -o $wpp -nosummary 2>&1 | Out-File -Append -LiteralPath $log -Encoding ASCII
        Write-Host "OK   WPP decoded with $tc trace format files -> usbtrace_wpp.txt"
    } else { Write-Host '--   no WPP trace formats in the public symbols (fine - the manifest events are the main part)' }
} else { Write-Host '--   symchk / tracepdb / tracefmt not found (run inside the EWDK window for the WPP part) - skipped' }

$ErrorActionPreference = 'Stop'
$zip = Join-Path $Dir 'usbtrace_decoded.zip'
if (Test-Path $zip) { Remove-Item $zip -Force }
$files = @(Get-ChildItem -LiteralPath $out -File | Where-Object { $_.Name -ne 'pe_usbtrace.etl' } | ForEach-Object { $_.FullName })
Compress-Archive -Path $files -DestinationPath $zip
Write-Host "=== done: $zip (send this, together with the usual pe_*.txt 7z) ==="
