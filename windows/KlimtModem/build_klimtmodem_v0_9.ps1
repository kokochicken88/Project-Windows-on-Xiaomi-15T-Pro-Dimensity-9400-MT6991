# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# build_klimtmodem_v0_9.ps1 - Build + test-sign KlimtModem v0.9 (NDIS miniport + ARM64 installer)
# Run inside EWDK environment: build_klimtmodem_v0_9.cmd
param(
    [string]$Thumbprint = '',
    [string]$Subject    = 'CN=klimt WoA Test 2020'
)

$ErrorActionPreference = 'Stop'
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Ver  = 'v0_9'
$Proj = Join-Path $Here 'KlimtModem_v0_9.vcxproj'
$Src1 = Join-Path $Here 'KlimtModem_v0_9.c'
$Src2 = Join-Path $Here 'KlimtModemCore_v0_9.c'
$Src3 = Join-Path $Here 'KlimtModemStr_v0_9.c'
$Hdr  = Join-Path $Here 'KlimtModemOs_v0_9.h'
$Hdr2 = Join-Path $Here 'klimt_md_handover_v0_3.h'
$Src4 = Join-Path $Here 'KlimtModemNet_v0_9.c'
$Src5 = Join-Path $Here 'KlimtModemEth_v0_9.c'
$Hdr3 = Join-Path $Here 'KlimtModemNet_v0_9.h'
$Inf  = Join-Path $Here 'KlimtModem.inf'
$InstSrc = Join-Path $Here 'klimtmodem_inst_v0_9.c'
$SmsSrc = Join-Path $Here 'klimtsms_v0_9.c'
$SmsPdu = Join-Path $Here 'KlimtSmsPdu_v0_9.h'
$Src6 = Join-Path $Here 'KlimtModemCtl_v0_9.c'
$Hdr4 = Join-Path $Here 'KlimtModemCtl_v0_9.h'
$Pkg  = Join-Path $Here "package-klimtmodem-$Ver"
$Log  = Join-Path $Here "build_klimtmodem_$Ver.log"

$PhoneFiles = @(
    'install_klimtmodem_v0_9.cmd',
    'status_klimtmodem_v0_9.cmd',
    'mode1_radio_off_v0_9.cmd',
    'mode2_4g_on_v0_9.cmd',
    'mode0_modem_off_v0_9.cmd',
    'uninstall_klimtmodem_v0_9.cmd',
    'ims_off_v0_9.cmd',
    'ims_on_v0_9.cmd',
    'klimt_wifi_state_v0_9.ps1'
)

function Say([string]$m) { Write-Host "== $m" }
function Die([string]$m) { Write-Host "!! $m" -ForegroundColor Red; exit 1 }
function Sha([string]$f) { (Get-FileHash -Algorithm SHA256 -LiteralPath $f).Hash.ToLower() }

function Get-KitRoots {
    $roots = @()
    foreach ($v in @($env:WDKContentRoot, $env:WindowsSdkDir)) {
        if ($v -and (Test-Path -LiteralPath $v)) { $roots += $v }
    }
    foreach ($d in [System.IO.DriveInfo]::GetDrives()) {
        if ($d.IsReady) {
            $p = Join-Path $d.RootDirectory.FullName 'Program Files\Windows Kits\10'
            if (Test-Path -LiteralPath $p) { $roots += $p }
        }
    }
    $x86 = 'C:\Program Files (x86)\Windows Kits\10'
    if (Test-Path -LiteralPath $x86) { $roots += $x86 }
    return @($roots | Select-Object -Unique)
}

function Find-KitTool([string]$Name, [string[]]$Roots, [string]$SubDir, [string]$ArchRegex) {
    $c = Get-Command $Name -ErrorAction SilentlyContinue
    if ($c -and $SubDir -eq 'bin') { return $c.Source }
    foreach ($r in $Roots) {
        $base = Join-Path $r $SubDir
        if (-not (Test-Path -LiteralPath $base)) { continue }
        $hit = Get-ChildItem -LiteralPath $base -Recurse -File -Filter $Name -ErrorAction SilentlyContinue |
               Where-Object { $_.FullName -match $ArchRegex } |
               Sort-Object FullName -Descending | Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    return $null
}

Say "KlimtModem $Ver build (Release|ARM64)"
Set-Location -LiteralPath $Here

foreach ($f in @($Proj, $Src1, $Src2, $Src3, $Src4, $Src5, $Hdr, $Hdr2, $Hdr3, $Inf, $InstSrc, $SmsSrc, $SmsPdu, $Src6, $Hdr4)) {
    if (-not (Test-Path -LiteralPath $f)) { Die "missing required file: $f" }
}
foreach ($s in $PhoneFiles) {
    $p = Join-Path $Here $s
    if (-not (Test-Path -LiteralPath $p)) { Die "missing phone file: $s" }
}

$msbuild = Get-Command msbuild.exe -ErrorAction SilentlyContinue
if (-not $msbuild) {
    Die 'msbuild.exe not found - run inside EWDK prompt'
}
$kitRoots = Get-KitRoots
$signtool = Find-KitTool 'signtool.exe' $kitRoots 'bin' '\\(x64|x86)\\'
$inf2cat  = Find-KitTool 'Inf2Cat.exe'  $kitRoots 'bin' '\\(x86|x64)\\'
$infverif = Find-KitTool 'infverif.exe' $kitRoots 'Tools' '\\(x64|x86)\\'
if (-not $infverif) { $infverif = Find-KitTool 'infverif.exe' $kitRoots 'bin' '\\(x64|x86)\\' }
if (-not $signtool) { Die 'signtool.exe not found' }
if (-not $inf2cat)  { Die 'Inf2Cat.exe not found' }

Say "msbuild  $($msbuild.Source)"
Say "signtool $signtool"
Say "inf2cat  $inf2cat"

# ---- locate test signing cert
$cert  = $null
$store = ''
foreach ($loc in @('CurrentUser', 'LocalMachine')) {
    $c = Get-ChildItem -Path "Cert:\$loc\My" -ErrorAction SilentlyContinue |
         Where-Object { $_.Thumbprint -eq $Thumbprint -and $_.HasPrivateKey } |
         Select-Object -First 1
    if (-not $c) {
        $c = Get-ChildItem -Path "Cert:\$loc\My" -ErrorAction SilentlyContinue |
             Where-Object { $_.Subject -eq $Subject -and $_.HasPrivateKey } |
             Sort-Object NotAfter -Descending | Select-Object -First 1
    }
    if ($c) { $cert = $c; $store = $loc; break }
}
if (-not $cert) {
    Die "certificate '$Subject' with private key not found - run windows\new-test-cert.ps1 once on this PC"
}
Say "cert     $($cert.Subject)  $($cert.Thumbprint)  ($store\My, valid to $($cert.NotAfter))"

function Sign-File([string]$Path) {
    $argsList = @('sign', '/fd', 'SHA256', '/sha1', $cert.Thumbprint, '/s', 'My')
    if ($store -eq 'LocalMachine') { $argsList += '/sm' }
    $argsList += $Path
    $ErrorActionPreference = 'Continue'
    & $signtool @argsList | Out-Host
    $r = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($r -ne 0) { Die "signtool failed on $Path (exit $r)" }
}

# ---- 1. Build Release|ARM64 KlimtModem.sys
Say 'msbuild Release|ARM64 (KlimtModem.sys)'
foreach ($d in @('out', 'obj')) {
    $p = Join-Path $Here $d
    if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force }
}
$ErrorActionPreference = 'Continue'
& $msbuild.Source $Proj /nologo /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 /v:minimal "/flp:LogFile=$Log;Verbosity=normal" | Out-Host
$rc = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $Log) {
    $warn = Select-String -LiteralPath $Log -Pattern ': warning C|: error C|: warning LNK|: error LNK|: fatal error' -ErrorAction SilentlyContinue
    if ($warn) {
        Write-Host '---- compiler/linker messages:'
        $warn | ForEach-Object { Write-Host $_.Line }
        Write-Host '----'
    }
}
if ($rc -ne 0) { Die "msbuild failed (exit $rc), log: $Log" }

$sysOut = Join-Path $Here 'out\ARM64\Release\KlimtModem.sys'
if (-not (Test-Path -LiteralPath $sysOut)) { Die "missing output: $sysOut" }

# ---- 2. Build Release|ARM64 klimtmodem_inst.exe (SetupAPI + NewDev, zero devcon.exe)
Say 'cl ARM64 Release (klimtmodem_inst.exe, klimtsms.exe)'
$vcvars = $null
foreach ($d in @('D:', 'E:', 'F:', 'G:', 'H:')) {
    $msvRoot = "$d\Program Files\Microsoft Visual Studio"
    if (Test-Path -LiteralPath $msvRoot) {
        $hit = Get-ChildItem -LiteralPath $msvRoot -Recurse -File -Filter 'vcvarsamd64_arm64.bat' -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($hit) { $vcvars = $hit.FullName; break }
    }
}
if (-not $vcvars) { Die 'vcvarsamd64_arm64.bat not found in EWDK' }
$kitRoot = $kitRoots[0].TrimEnd('\')
$kitVer = (Get-ChildItem -LiteralPath (Join-Path $kitRoot 'Include') -Directory -Filter '10.0.*' | Sort-Object Name -Descending | Select-Object -First 1).Name
$instExe = Join-Path $Here 'out\ARM64\Release\klimtmodem_inst.exe'
$smsExe  = Join-Path $Here 'out\ARM64\Release\klimtsms.exe'
$smsObj  = Join-Path $Here 'obj\klimtsms.obj'
$instObj = Join-Path $Here 'obj\klimtmodem_inst.obj'
$instBat = Join-Path $Here 'obj\build_inst.cmd'
$batLines = @(
    '@echo off',
    "call `"$vcvars`" >nul",
    "set `"INCLUDE=%INCLUDE%;$kitRoot\Include\$kitVer\ucrt;$kitRoot\Include\$kitVer\um;$kitRoot\Include\$kitVer\shared`"",
    "set `"LIB=%LIB%;$kitRoot\Lib\$kitVer\ucrt\arm64;$kitRoot\Lib\$kitVer\um\arm64`"",
    "cl /nologo /W4 /WX /O2 /MT /Fo:`"$instObj`" /Fe:`"$instExe`" `"$InstSrc`" setupapi.lib newdev.lib advapi32.lib",
    'if errorlevel 1 exit /b 1',
    "cl /nologo /W4 /utf-8 /O2 /MT /Fo:`"$smsObj`" /Fe:`"$smsExe`" `"$SmsSrc`" user32.lib gdi32.lib /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED `"/MANIFESTUAC:level='requireAdministrator' uiAccess='false'`""
)
Set-Content -LiteralPath $instBat -Value $batLines -Encoding ASCII
$ErrorActionPreference = 'Continue'
& cmd.exe /c "`"$instBat`"" | Out-Host
$rcInst = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if ($rcInst -ne 0 -or -not (Test-Path -LiteralPath $instExe)) { Die "klimtmodem_inst.exe build failed (exit $rcInst)" }
if (-not (Test-Path -LiteralPath $smsExe)) { Die 'klimtsms.exe build failed' }

# ---- 3. Stage driver package (.sys + .inf -> sign .sys -> Inf2Cat -> sign .cat)
Say "staging $Pkg"
if (Test-Path -LiteralPath $Pkg) { Remove-Item -LiteralPath $Pkg -Recurse -Force }
New-Item -ItemType Directory -Path $Pkg | Out-Null

$psys  = Join-Path $Pkg 'KlimtModem.sys'
$pinf  = Join-Path $Pkg 'KlimtModem.inf'
$pcat  = Join-Path $Pkg 'klimtmodem.cat'
$pinst = Join-Path $Pkg 'klimtmodem_inst.exe'

Copy-Item -LiteralPath $sysOut -Destination $psys
Copy-Item -LiteralPath $Inf    -Destination $pinf

Say 'signing KlimtModem.sys'
Sign-File $psys

Say 'Inf2Cat'
$catOk = $false
foreach ($os in @('10_VB_ARM64,10_GE_ARM64', '10_VB_ARM64,10_NI_ARM64', '10_RS5_ARM64', '10_VB_ARM64')) {
    $ErrorActionPreference = 'Continue'
    & $inf2cat "/driver:$Pkg" "/os:$os" /uselocaltime | Out-Host
    $r = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    if ($r -eq 0 -and (Test-Path -LiteralPath $pcat)) {
        $catOk = $true
        Say "catalog built for $os"
        break
    }
}
if (-not $catOk) { Die 'Inf2Cat failed for all OS targets' }

Say 'signing klimtmodem.cat'
Sign-File $pcat

if ($infverif) {
    Say 'infverif /w (informational)'
    $ErrorActionPreference = 'Continue'
    & $infverif /w $pinf | Out-Host
    $ErrorActionPreference = 'Stop'
}

# ---- 4. Add signed installer, cert, scripts and SHA256.txt
Copy-Item -LiteralPath $instExe -Destination $pinst
Say 'signing klimtmodem_inst.exe'
Sign-File $pinst
$psms = Join-Path $Pkg 'klimtsms.exe'
Copy-Item -LiteralPath $smsExe -Destination $psms
Say 'signing klimtsms.exe'
Sign-File $psms

foreach ($s in $PhoneFiles) {
    Copy-Item -LiteralPath (Join-Path $Here $s) -Destination (Join-Path $Pkg $s)
}

$cerPkg = Join-Path $Pkg 'klimt_test_2020.cer'
[System.IO.File]::WriteAllBytes($cerPkg, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))

$shaPath = Join-Path $Pkg 'SHA256.txt'
$lines = @()
Get-ChildItem -LiteralPath $Pkg -File | Sort-Object Name | ForEach-Object {
    $lines += "$(Sha $_.FullName)  $($_.Name)"
}
Set-Content -LiteralPath $shaPath -Value $lines -Encoding ASCII

Say "DONE: $Pkg"
Get-ChildItem -LiteralPath $Pkg -File | Format-Table Name, Length -AutoSize
