# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# build_klimtspt_v0_1.ps1 - build + test-sign KlimtSptFix v0.1 (MT6363 SELFWDT 0x0A14 disarm + diag)
# Run inside EWDK prompt: build_klimtspt_v0_1.cmd
param(
    [string]$Thumbprint = '',
    [string]$Subject    = 'CN=klimt WoA Test 2020'
)

$ErrorActionPreference = 'Stop'
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Ver  = 'v0_1'
$Proj = Join-Path $Here 'KlimtSptFix_v0_1.vcxproj'
$Src1 = Join-Path $Here 'KlimtSptFix_v0_1.c'
$Src2 = Join-Path $Here 'KlimtSptCore_v0_1.c'
$Hdr  = Join-Path $Here 'KlimtSptCore_v0_1.h'
$Pkg  = Join-Path $Here "package-klimtspt-$Ver"
$Log  = Join-Path $Here "build_klimtspt_$Ver.log"

$PhoneScripts = @(
    'install_klimtspt_v0_1.cmd',
    'mode_klimtspt_v0_1.cmd',
    'status_klimtspt_v0_1.cmd',
    'status_klimtspt_v0_1.ps1',
    'uninstall_klimtspt_v0_1.cmd'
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

Say "KlimtSptFix $Ver build (Release|ARM64)"
Set-Location -LiteralPath $Here

foreach ($f in @($Proj, $Src1, $Src2, $Hdr)) {
    if (-not (Test-Path -LiteralPath $f)) { Die "missing required file: $f" }
}
foreach ($s in $PhoneScripts) {
    $p = Join-Path $Here $s
    if (-not (Test-Path -LiteralPath $p)) { Die "missing phone file: $s" }
}

$msbuild = Get-Command msbuild.exe -ErrorAction SilentlyContinue
if (-not $msbuild) {
    Die 'msbuild.exe not found - open the EWDK prompt first (D:\LaunchBuildEnv.cmd or E:\LaunchBuildEnv.cmd)'
}
$kitRoots = Get-KitRoots
$signtool = Find-KitTool 'signtool.exe' $kitRoots 'bin' '\\(x64|x86)\\'
if (-not $signtool) { Die 'signtool.exe not found in Windows Kits\10' }

Say "msbuild  $($msbuild.Source)"
Say "signtool $signtool"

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

Say 'msbuild Release|ARM64 (KlimtSptFix.sys)'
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

$sysOut = Join-Path $Here 'out\ARM64\Release\KlimtSptFix.sys'
if (-not (Test-Path -LiteralPath $sysOut)) { Die "expected output missing: $sysOut" }

Say "staging $Pkg"
if (Test-Path -LiteralPath $Pkg) { Remove-Item -LiteralPath $Pkg -Recurse -Force }
New-Item -ItemType Directory -Path $Pkg | Out-Null

$sysPkg = Join-Path $Pkg 'KlimtSptFix.sys'
Copy-Item -LiteralPath $sysOut -Destination $sysPkg
foreach ($s in $PhoneScripts) {
    Copy-Item -LiteralPath (Join-Path $Here $s) -Destination (Join-Path $Pkg $s)
}

$cerPkg = Join-Path $Pkg 'klimt_test_2020.cer'
[System.IO.File]::WriteAllBytes($cerPkg, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))

Say 'signing KlimtSptFix.sys'
Sign-File $sysPkg

$sig = Get-AuthenticodeSignature -LiteralPath $sysPkg
Say "signature status: $($sig.Status)  signer=$($sig.SignerCertificate.Subject)"

$shaPath = Join-Path $Pkg 'SHA256.txt'
$lines = @()
Get-ChildItem -LiteralPath $Pkg -File | Sort-Object Name | ForEach-Object {
    $lines += "$(Sha $_.FullName)  $($_.Name)"
}
Set-Content -LiteralPath $shaPath -Value $lines -Encoding ASCII

Say "DONE: $Pkg"
Get-ChildItem -LiteralPath $Pkg -File | Format-Table Name, Length -AutoSize
