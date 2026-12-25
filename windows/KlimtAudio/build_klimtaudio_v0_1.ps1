# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# build_klimtaudio_v0_1.ps1 - build + test-sign KlimtAudio v0.1 (MT6991 AFE + SIA9187 + Dual DMIC, pIMP)
# Run inside the EWDK prompt (D:\LaunchBuildEnv.cmd or E:\LaunchBuildEnv.cmd), from this folder:
#     build_klimtaudio_v0_1.cmd
# Optional parameters:
#     -Thumbprint <sha1>   -Subject <CN>   -Devcon <path to arm64 devcon.exe>
# Output: package-klimtaudio-v0_1\ (KlimtAudio.sys, KlimtAudio.inf, klimtaudio.cat, klimt_test_2020.cer,
#         devcon.exe, phone install/status/mode/uninstall scripts, SHA256.txt)
param(
    [string]$Thumbprint = '',
    [string]$Subject    = 'CN=klimt WoA Test 2020',
    [string]$Devcon     = ''
)

$ErrorActionPreference = 'Stop'
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Ver  = 'v0_1'
$Proj = Join-Path $Here 'KlimtAudio_v0_1.vcxproj'
$Hdr  = Join-Path $Here 'KlimtAudio_v0_1.h'
$Src1 = Join-Path $Here 'KlimtAudioHw_v0_1.cpp'
$Src2 = Join-Path $Here 'KlimtAudioMini_v0_1.cpp'
$Inf  = Join-Path $Here 'KlimtAudio.inf'
$Pkg  = Join-Path $Here "package-klimtaudio-$Ver"
$Log  = Join-Path $Here "build_klimtaudio_$Ver.log"

$PhoneScripts = @(
    'install_klimtaudio_v0_1.cmd',
    'status_klimtaudio_v0_1.cmd',
    'mode_klimtaudio_v0_1.cmd',
    'uninstall_klimtaudio_v0_1.cmd'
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

Say "KlimtAudio $Ver build (Release|ARM64)"
Set-Location -LiteralPath $Here

# ---- 1. check inputs
foreach ($f in @($Proj, $Hdr, $Src1, $Src2, $Inf)) {
    if (-not (Test-Path -LiteralPath $f)) { Die "missing required file: $f" }
}
foreach ($s in $PhoneScripts) {
    $p = Join-Path $Here $s
    if (-not (Test-Path -LiteralPath $p)) { Die "missing phone script: $s" }
}

# ---- 2. locate tools
$msbuild = Get-Command msbuild.exe -ErrorAction SilentlyContinue
if (-not $msbuild) {
    Die 'msbuild.exe not found - open the EWDK prompt first (D:\LaunchBuildEnv.cmd or E:\LaunchBuildEnv.cmd)'
}
$kitRoots = Get-KitRoots
$signtool = Find-KitTool 'signtool.exe' $kitRoots 'bin'   '\\(x64|x86)\\'
$inf2cat  = Find-KitTool 'Inf2Cat.exe'  $kitRoots 'bin'   '\\(x86|x64)\\'
$infverif = Find-KitTool 'infverif.exe' $kitRoots 'Tools' '\\(x64|x86)\\'
if (-not $infverif) { $infverif = Find-KitTool 'infverif.exe' $kitRoots 'bin' '\\(x64|x86)\\' }

if ($Devcon -eq '') {
    $Devcon = Find-KitTool 'devcon.exe' $kitRoots 'Tools' '\\arm64\\'
    if (-not $Devcon) {
        $localDevcon = Join-Path $Here 'devcon.exe'
        if (Test-Path -LiteralPath $localDevcon) { $Devcon = $localDevcon }
    }
}
if (-not $signtool) { Die 'signtool.exe not found in Windows Kits\10' }
if (-not $inf2cat)  { Die 'Inf2Cat.exe not found in Windows Kits\10' }
if (-not $Devcon -or -not (Test-Path -LiteralPath $Devcon)) {
    Die 'arm64 devcon.exe not found in EWDK Tools\*\arm64 - pass -Devcon <path to arm64 devcon.exe>'
}

Say "msbuild  $($msbuild.Source)"
Say "signtool $signtool"
Say "inf2cat  $inf2cat"
Say "devcon   $Devcon"

# ---- 3. locate test signing certificate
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

# ---- 4. compile Release|ARM64
Say 'msbuild Release|ARM64 (KlimtAudio.sys)'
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
if ($rc -ne 0) { Die "msbuild failed (exit $rc), full log: $Log" }

$sys = Join-Path $Here 'out\ARM64\Release\KlimtAudio.sys'
if (-not (Test-Path -LiteralPath $sys)) { Die "KlimtAudio.sys not produced at $sys" }

# ---- 5. stage driver files, sign .sys, generate + sign catalog
if (Test-Path -LiteralPath $Pkg) { Remove-Item -LiteralPath $Pkg -Recurse -Force }
New-Item -ItemType Directory -Path $Pkg | Out-Null
Copy-Item -LiteralPath $sys -Destination $Pkg
Copy-Item -LiteralPath $Inf -Destination $Pkg

$psys = Join-Path $Pkg 'KlimtAudio.sys'
$pinf = Join-Path $Pkg 'KlimtAudio.inf'
$pcat = Join-Path $Pkg 'klimtaudio.cat'

Say 'sign KlimtAudio.sys'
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
    Write-Host "   (Inf2Cat /os:$os failed with exit $r, trying next OS list)"
}
if (-not $catOk) { Die 'Inf2Cat failed for every OS list' }

Say 'sign klimtaudio.cat'
Sign-File $pcat

foreach ($f in @($psys, $pcat)) {
    $sig = Get-AuthenticodeSignature -LiteralPath $f
    if (-not $sig.SignerCertificate -or $sig.SignerCertificate.Thumbprint -ne $cert.Thumbprint) {
        Die "signature verification failed on $f"
    }
}

if ($infverif) {
    Say 'infverif /w (informational only)'
    $ErrorActionPreference = 'Continue'
    & $infverif /w $pinf | Out-Host
    $ivr = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    Write-Host "   infverif exit $ivr (not fatal)"
}

# ---- 6. add cert, arm64 devcon, phone scripts, SHA256 manifest
Export-Certificate -Cert $cert -FilePath (Join-Path $Pkg 'klimt_test_2020.cer') -Type CERT | Out-Null
Copy-Item -LiteralPath $Devcon -Destination (Join-Path $Pkg 'devcon.exe')
foreach ($s in $PhoneScripts) {
    Copy-Item -LiteralPath (Join-Path $Here $s) -Destination $Pkg
}

$lines = @()
Get-ChildItem -LiteralPath $Pkg -File | Sort-Object Name | ForEach-Object {
    $lines += ('{0}  {1}' -f (Sha $_.FullName), $_.Name)
}
[System.IO.File]::WriteAllLines((Join-Path $Pkg 'SHA256.txt'), $lines)
$lines | ForEach-Object { Write-Host "   $_" }

Say "package: $Pkg"
Write-Host '=== KlimtAudio v0.1 BUILD OK ===' -ForegroundColor Green
