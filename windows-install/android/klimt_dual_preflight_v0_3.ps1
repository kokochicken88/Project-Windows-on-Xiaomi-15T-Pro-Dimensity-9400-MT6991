# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  klimt_dual_preflight_v0_3.ps1 (2026-11-14) v0.3 - READ-ONLY preflight for the klimt dual boot (plan B).
  Nothing on the phone is changed: no partition is written, the file system is not touched.
  It computes the exact plan (userdata shrunk online from its end, then klimt_esp 512 MiB, klimt_msr 16 MiB and
  klimt_win before flashinfo), checks free space, pinned/swap files, OTA state and the GPT, builds the new GPT into
  plan files (never the disk) and copies the report, plan.env, the plan files and a full GPT backup to the PC.
  v0.3: the phone's own sgdisk is a stripped build (that caused all 10 blockers of v0.2). This version pushes
  klimt_gpt (our GPT tool: reads, verifies and plans the GPT) and klimt_sgdisk (full sgdisk 1.0.10, used read-only
  as an independent check).
  Android booted, rooted, USB debugging on.
    powershell -ExecutionPolicy Bypass -File .\klimt_dual_preflight_v0_3.ps1 [-WinMiB 98304] [-Out <folder>]
#>
param([string]$Adb = '', [int]$WinMiB = 98304, [string]$Out = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (!$Out) { $Out = Join-Path $here 'klimt_preflight' }
if (!$Adb) {
    $c = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($c) { $Adb = $c.Source } else { throw 'adb.exe not found - pass -Adb <path>' }
}
$sh = Join-Path $here 'klimt_dual_preflight_v0_3.sh'
$tools = @(
    @{ Name = 'klimt_f2fs_resize'; Run = '';          Want = 'klimt_f2fs_resize v0\.5' },
    @{ Name = 'klimt_gpt';         Run = '';          Want = 'klimt_gpt v0\.[12]' },
    @{ Name = 'klimt_sgdisk';      Run = '--version'; Want = 'sgdisk\) version 1\.0\.10' }
)
foreach ($f in @($sh) + @($tools | ForEach-Object { Join-Path $here $_.Name })) { if (!(Test-Path $f)) { throw "$f missing (build the tools with build_android_tools.sh first)" } }
if ($WinMiB -lt 32768 -or $WinMiB -gt 204800) { throw "-WinMiB $WinMiB is outside 32768..204800" }
$dev = @((& $Adb devices) | Where-Object { $_ -match "`tdevice$" })
if ($dev.Count -ne 1) { throw "need exactly one adb device in 'device' state (found $($dev.Count))" }
$id = (& $Adb shell "su -c 'id'") -join ' '
if ($id -notmatch 'uid=0') { throw "no root shell (su -c id returned: $id)" }
Write-Host 'OK   adb device and root shell'

foreach ($t in $tools) {
    $bin = Join-Path $here $t.Name
    $ph = "/data/local/tmp/$($t.Name)"
    & $Adb push $bin $ph | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "adb push of $($t.Name) failed" }
    & $Adb shell "su -c 'chmod 755 $ph'" | Out-Null
    $want = (Get-FileHash -LiteralPath $bin -Algorithm SHA256).Hash.ToLower()
    $got = ((& $Adb shell "su -c 'sha256sum $ph'") -join ' ').Split(' ')[0]
    if ($got -ne $want) { throw "$($t.Name) on the phone does not match ($got vs $want)" }
    $ver = (& $Adb shell "su -c '$ph $($t.Run) 2>&1; echo rc=`$?'") -join ' '
    if ($ver -notmatch $t.Want) { throw "$($t.Name) does not run on the phone: $ver" }
    Write-Host ("OK   {0,-18} runs on the phone  {1}" -f $t.Name, $want.Substring(0, 16))
}
& $Adb push $sh /data/local/tmp/klimt_dual_preflight_v0_3.sh | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'adb push of the preflight script failed' }

Write-Host "     running the read-only preflight for Windows $WinMiB MiB (usually under a minute) ..."
& $Adb shell "su -c 'sh /data/local/tmp/klimt_dual_preflight_v0_3.sh $WinMiB'"
$done = (& $Adb shell "su -c 'cat /data/local/tmp/klimt_preflight/done.txt 2>/dev/null'") -join ''
if ($done -notmatch 'DONE') { & $Adb shell "su -c 'cat /data/local/tmp/klimt_preflight/report.txt 2>/dev/null'"; throw 'the preflight did not finish on the phone (see above)' }
$dest = Join-Path $Out (Get-Date -Format 'yyyyMMdd_HHmmss')
New-Item -ItemType Directory -Force -Path $dest | Out-Null
& $Adb pull /data/local/tmp/klimt_preflight $dest | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'adb pull failed (the phone copy was kept)' }
$base = Join-Path $dest 'klimt_preflight'
foreach ($f in 'report.txt', 'plan.env', 'gpt_primary.bin', 'gpt_backup.bin', 'gptplan\new_primary.bin', 'gptplan\new_backup.bin') {
    if (!(Test-Path (Join-Path $base $f))) { Write-Host "WARN $f was not copied" }
}
$utf8 = New-Object System.Text.UTF8Encoding($false)
$report = [IO.File]::ReadAllLines((Join-Path $base 'report.txt'), $utf8)
& $Adb shell "su -c 'rm -rf /data/local/tmp/klimt_preflight'" | Out-Null
Write-Host '----- report.txt -----'
$report | ForEach-Object { Write-Host $_ }
$res = ($report | Where-Object { $_ -match '^PREFLIGHT:' }) -join ''
Write-Host "=== $res  (saved to ${base}: report.txt, plan.env, gptplan\, full GPT backup gpt_primary.bin + gpt_backup.bin) ==="
