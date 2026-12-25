# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  klimt_dual_apply_v0_3.ps1 (2026-11-14) v0.3 - APPLY the klimt dual-boot plan B, one step per run.
  Uses the plan files from a PASSED preflight v0.3 (folder klimt_preflight\<time>\klimt_preflight).
  Run the steps in this order, Android booted each time (rooted, USB debugging on):
    1. -Step Shrink    shrink the /data f2fs online (GPT untouched), then the phone reboots
    2. -Step Gpt       write the new GPT (userdata smaller + klimt_esp/klimt_msr/klimt_win), then the phone reboots
    3. -Step Check     read-only check of the result
    (-Step Rollback    writes the original GPT back; the f2fs stays small, Android keeps working)
    powershell -ExecutionPolicy Bypass -File .\klimt_dual_apply_v0_3.ps1 -Step Shrink -Plan .\klimt_preflight\<time>\klimt_preflight
  Every run copies the phone's apply folder (reports, rollback files) to klimt_apply\<time>_<step> next to this script.
#>
param(
    [Parameter(Mandatory = $true)][ValidateSet('Shrink', 'Gpt', 'Check', 'Rollback')][string]$Step,
    [Parameter(Mandatory = $true)][string]$Plan,
    [string]$Adb = '', [string]$Out = ''
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
if (!$Out) { $Out = Join-Path $here 'klimt_apply' }
$ph = '/data/local/tmp/klimt_apply'
$s = $Step.ToLower()
if (!$Adb) {
    $c = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($c) { $Adb = $c.Source } else { throw 'adb.exe not found - pass -Adb <path>' }
}
$utf8 = New-Object System.Text.UTF8Encoding($false)
function Sh([string]$cmd) { return ((& $Adb shell "su -c '$cmd'") -join "`n") }

# ---------------- plan files on the PC
$envf = Join-Path $Plan 'plan.env'
$planFiles = 'old_primary.bin', 'old_backup.bin', 'new_primary.bin', 'new_backup.bin'
foreach ($f in @($envf) + @($planFiles | ForEach-Object { Join-Path (Join-Path $Plan 'gptplan') $_ })) { if (!(Test-Path $f)) { throw "$f missing - pass the klimt_preflight folder of a PASSED preflight v0.3" } }
$report = [IO.File]::ReadAllLines((Join-Path $Plan 'report.txt'), $utf8)
if (($report | Where-Object { $_ -eq 'PREFLIGHT: PASS' }).Count -ne 1) { throw "the preflight in $Plan did not PASS" }
$pe = @{}
foreach ($l in [IO.File]::ReadAllLines($envf, $utf8)) { if ($l -match '^([A-Z0-9_]+)=(.*)$') { $pe[$Matches[1]] = $Matches[2] } }
$h1 = (Get-FileHash -LiteralPath (Join-Path $Plan 'gptplan\new_primary.bin') -Algorithm SHA256).Hash.ToLower()
$h2 = (Get-FileHash -LiteralPath (Join-Path $Plan 'gptplan\new_backup.bin') -Algorithm SHA256).Hash.ToLower()
if ($h1 -ne $pe['NEW_PRIMARY_SHA256'] -or $h2 -ne $pe['NEW_BACKUP_SHA256']) { throw 'the plan files do not match plan.env (damaged copy?)' }
Write-Host "OK   plan $Plan"
Write-Host "     userdata #$($pe['UN']) -> LBA $($pe['US'])-$($pe['NUE'])  f2fs $($pe['BC']) -> $($pe['NEWBLK']) blocks"
Write-Host "     #$($pe['N1']) klimt_esp $($pe['ES'])-$($pe['EE'])  #$($pe['N2']) klimt_msr $($pe['MS'])-$($pe['ME'])  #$($pe['N3']) klimt_win $($pe['WS'])-$($pe['WE'])"

# ---------------- phone
$dev = @((& $Adb devices) | Where-Object { $_ -match "`tdevice$" })
if ($dev.Count -ne 1) { throw "need exactly one adb device in 'device' state (found $($dev.Count))" }
if ((Sh 'id') -notmatch 'uid=0') { throw 'no root shell' }
Write-Host 'OK   adb device and root shell'
if ($Step -eq 'Shrink') {
    $bat = Sh 'dumpsys battery'
    $lvl = if ($bat -match 'level:\s*(\d+)') { [int]$Matches[1] } else { -1 }
    if ($lvl -lt 50) { throw "battery level is $lvl %; charge to at least 50 % first" }
    Write-Host "OK   battery $lvl %"
}
# v0.2: adb push runs as the shell user (uid 2000); a folder made through su belongs to root -> "Permission denied"
Sh "mkdir -p $ph/gptplan && chown -R 2000:2000 $ph && chmod -R u+rwX,go+rX $ph" | Out-Null
if ((Sh "stat -c %u $ph/gptplan") -notmatch '^2000') { throw "cannot hand $ph to the shell user" }
$tools = @(
    @{ Name = 'klimt_f2fs_resize'; Run = '';          Want = 'klimt_f2fs_resize v0\.5' },
    @{ Name = 'klimt_gpt';         Run = '';          Want = 'klimt_gpt v0\.[12]' },
    @{ Name = 'klimt_sgdisk';      Run = '--version'; Want = 'sgdisk\) version 1\.0\.10' }
)
foreach ($t in $tools) {
    $bin = Join-Path $here $t.Name
    if (!(Test-Path $bin)) { throw "$bin missing (build the tools with build_android_tools.sh first)" }
    & $Adb push $bin "$ph/$($t.Name)" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "adb push of $($t.Name) failed" }
    Sh "chmod 755 $ph/$($t.Name)" | Out-Null
    $want = (Get-FileHash -LiteralPath $bin -Algorithm SHA256).Hash.ToLower()
    $got = (Sh "sha256sum $ph/$($t.Name)").Split(' ')[0]
    if ($got -ne $want) { throw "$($t.Name) on the phone does not match" }
    if ((Sh "$ph/$($t.Name) $($t.Run) 2>&1; echo rc=`$?") -notmatch $t.Want) { throw "$($t.Name) does not run on the phone" }
}
$push = @(@{ L = (Join-Path $here 'klimt_dual_apply_v0_3.sh'); R = "$ph/klimt_dual_apply_v0_3.sh" }, @{ L = $envf; R = "$ph/plan.env" })
foreach ($f in $planFiles) { $push += @{ L = (Join-Path (Join-Path $Plan 'gptplan') $f); R = "$ph/gptplan/$f" } }
foreach ($p in $push) {
    & $Adb push $p.L $p.R | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "adb push of $($p.L) failed" }
    $want = (Get-FileHash -LiteralPath $p.L -Algorithm SHA256).Hash.ToLower()
    if ((Sh "sha256sum $($p.R)").Split(' ')[0] -ne $want) { throw "$($p.R) on the phone does not match the PC copy" }
}
Write-Host 'OK   tools, script and plan files on the phone (SHA-256 checked)'

# ---------------- confirmation
$confirm = @{
    Shrink   = @('SHRINK', @(
            'Step 1 of 3: shrink the Android /data file system online.',
            '- The Android screen goes black (framework stopped) while the kernel moves data; adb stays connected.',
            '- The partition table is NOT changed in this step. Your data stays, but have a full backup before you go on.',
            '- Keep the USB cable connected and do not touch the phone until this window says it is finished.'))
    Gpt      = @('WRITE GPT', @(
            'Step 2 of 3: write the new partition table (GPT) of the UFS LU2.',
            '- Changes only: entry count 97 -> 100, userdata end, 3 new entries, the CRCs. Everything else stays byte-identical.',
            '- Preloader and LK of OS2.0.201.0 accept a 100-entry table (one phone runs with it). Other firmware versions',
            '  were not checked. If the bootloader cannot read the table the phone may not boot, and there is no known way',
            '  to recover this chip from a dead boot chain.',
            '- Rollback files are saved; -Step Rollback restores the original GPT as long as Android still boots.'))
    Rollback = @('ROLLBACK', @('Write the ORIGINAL partition table back (the f2fs stays small; Android keeps working).'))
}
if ($confirm.ContainsKey($Step)) {
    Write-Host ''
    $confirm[$Step][1] | ForEach-Object { Write-Host "  $_" -ForegroundColor Yellow }
    $ans = Read-Host "Type $($confirm[$Step][0]) to continue (anything else cancels)"
    if ($ans -cne $confirm[$Step][0]) { Write-Host 'cancelled - nothing was changed'; exit 1 }
}

# ---------------- run on the phone (detached, so a USB hiccup cannot kill it) and wait
Sh "rm -f $ph/${s}_done.txt $ph/${s}_report.txt" | Out-Null
Sh "cd $ph && setsid nohup sh $ph/klimt_dual_apply_v0_3.sh $s </dev/null >$ph/${s}_console.txt 2>&1 &" | Out-Null
$t0 = Get-Date
Write-Host "     running step $Step on the phone ..."
$doneTxt = ''
while ($true) {
    Start-Sleep -Seconds 3
    $doneTxt = (& $Adb shell "su -c 'cat $ph/${s}_done.txt 2>/dev/null'" 2>$null) -join ''
    if ($doneTxt) { break }
    $el = [int]((Get-Date) - $t0).TotalSeconds
    if ($el % 30 -lt 3) { Write-Host "     ... $el s" }
}
$dest = Join-Path $Out ((Get-Date -Format 'yyyyMMdd_HHmmss') + "_$s")
New-Item -ItemType Directory -Force -Path $dest | Out-Null
& $Adb pull $ph $dest | Out-Null
if ($LASTEXITCODE -ne 0) { Write-Host 'WARN adb pull failed; the phone copy is kept' }
$rp = Join-Path $dest "klimt_apply\${s}_report.txt"
Write-Host "----- ${s}_report.txt -----"
if (Test-Path $rp) { [IO.File]::ReadAllLines($rp, $utf8) | ForEach-Object { Write-Host $_ } }
Write-Host "=== $doneTxt  (saved to $dest) ==="

$ok = $doneTxt -match '^[A-Z]+: OK'
if ($ok -and $Step -ne 'Check') {
    $next = @{ Shrink = '-Step Gpt'; Gpt = '-Step Check'; Rollback = '(nothing; Android keeps the smaller /data)' }[$Step]
    $ans = Read-Host 'Reboot the phone now? (Y = reboot)'
    if ($ans -eq 'Y' -or $ans -eq 'y') { & $Adb reboot; Write-Host "rebooting. When Android is back, run this script with $next" }
    else { Write-Host "not rebooted. Reboot yourself, then run this script with $next" }
} elseif (!$ok) {
    Write-Host 'The step did NOT finish cleanly. Read the lines above; if they say "Do NOT reboot", leave the phone on and work it out from the report.' -ForegroundColor Red
}
