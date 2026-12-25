# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# KlimtXhci v0.4 EWDK build + sign + catalog (ASCII). Run via build_klimtxhci_v0_4.cmd inside the EWDK window.
# Output: package-klimtxhci-v0_4\ (KlimtXhci.sys, KlimtXhci.inf, KlimtXhci.cat), all signed with "klimt WoA Test 2020".
# The UCX 1.1 headers and ucx01000.lib are looked up in the kit (EWDK) and handed to msbuild.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

function Get-KitRoots {
    $roots = New-Object System.Collections.Generic.List[string]
    foreach ($v in @($env:WDKContentRoot, $env:WindowsSdkDir, $env:UniversalCRTSdkDir)) {
        if ($v -and (Test-Path $v)) { $roots.Add($v.TrimEnd('\')) }
    }
    foreach ($d in Get-PSDrive -PSProvider FileSystem) {
        foreach ($r in @('Program Files\Windows Kits\10', 'Program Files (x86)\Windows Kits\10')) {
            $p = Join-Path $d.Root $r
            if (Test-Path $p) { $roots.Add($p) }
        }
    }
    return ($roots | Select-Object -Unique)
}

$roots = Get-KitRoots
if (!$roots) { throw 'no Windows Kits 10 folder found - run this inside the EWDK window' }
$ucxInc = $null
$ucxLib = $null
foreach ($r in $roots) {
    if (!$ucxInc -and (Test-Path (Join-Path $r 'Include'))) {
        $h = Get-ChildItem -Path (Join-Path $r 'Include') -Filter ucxclass.h -Recurse -ErrorAction SilentlyContinue |
             Where-Object { $_.DirectoryName -match '\\km\\ucx\\1\.1$' } | Sort-Object FullName -Descending | Select-Object -First 1
        if ($h) { $ucxInc = $h.DirectoryName }
    }
    if (!$ucxLib -and (Test-Path (Join-Path $r 'Lib'))) {
        # the UCX client stub is ucxstub.lib (km\arm64\ucx\<ver>\); older kits call it ucx01000.lib
        $all = @(Get-ChildItem -Path (Join-Path $r 'Lib') -Recurse -File -ErrorAction SilentlyContinue |
                 Where-Object { $_.Name -match '^(ucxstub|ucx01000)\.lib$' -and $_.FullName -match '\\arm64\\' })
        $l = $all | Where-Object { $_.FullName -match '\\ucx\\(01\.0+|1\.1)\\' } | Sort-Object FullName | Select-Object -First 1
        if (!$l) { $l = $all | Sort-Object FullName | Select-Object -First 1 }
        if ($l) { $ucxLib = $l.FullName }
    }
}
if (!$ucxInc) { throw 'UCX 1.1 headers (Include\<ver>\km\ucx\1.1\ucxclass.h) not found in the kit' }
if (!$ucxLib) {
    Write-Host 'Every *ucx*.lib in the kit:'
    foreach ($r in $roots) { if (Test-Path (Join-Path $r 'Lib')) { Get-ChildItem -Path (Join-Path $r 'Lib') -Recurse -File -Filter '*ucx*.lib' -ErrorAction SilentlyContinue | ForEach-Object { '   ' + $_.FullName } } }
    throw 'no UCX stub library (ucxstub.lib / ucx01000.lib) for arm64 found in the kit (see the list above)'
}
Write-Host "OK   UCX headers $ucxInc"
Write-Host "OK   UCX library $ucxLib"

$build = Join-Path $PSScriptRoot ('build-klimtxhci-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
& msbuild.exe 'KlimtXhci_v0_4.vcxproj' /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 "/p:OutDir=$build\out\" "/p:IntDir=$build\obj\" "/p:KlimtUcxInc=$ucxInc" "/p:KlimtUcxLib=$ucxLib" /m /nologo /v:minimal
$msb = $LASTEXITCODE
$sys = Get-ChildItem -LiteralPath $build -Filter KlimtXhci.sys -Recurse | Select-Object -First 1
if (!$sys) { throw "MSBuild failed ($msb): no KlimtXhci.sys produced. Output kept in $build" }
if ($msb -ne 0) { Write-Warning "MSBuild returned $msb but KlimtXhci.sys exists (EWDK signing task crash is known); continuing." }

function Find-KitTool([string]$name) {
    $c = Get-Command $name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    foreach ($r in $roots) {
        $p = Join-Path $r 'bin'
        if (Test-Path $p) {
            $f = Get-ChildItem -Path $p -Filter $name -Recurse -ErrorAction SilentlyContinue |
                 Where-Object { $_.FullName -match '\\(x64|x86)\\' } | Sort-Object FullName -Descending | Select-Object -First 1
            if ($f) { return $f.FullName }
        }
    }
    return $null
}
$signtool = Find-KitTool 'signtool.exe'; $inf2cat = Find-KitTool 'Inf2Cat.exe'
if (!$signtool -or !$inf2cat) { throw 'signtool.exe / Inf2Cat.exe not found - mount the EWDK ISO' }
$subj = 'CN=klimt WoA Test 2020'
$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subj -and $_.HasPrivateKey -and $_.NotBefore -lt (Get-Date '2021-01-01') } | Select-Object -First 1
if (!$cert) { throw "$subj not found in CurrentUser\My - run windows\new-test-cert.ps1 once on this PC" }

$pkg = Join-Path $PSScriptRoot 'package-klimtxhci-v0_4'
if (Test-Path $pkg) { Remove-Item $pkg -Recurse -Force }
New-Item -ItemType Directory -Path $pkg | Out-Null
Copy-Item $sys.FullName, (Join-Path $PSScriptRoot 'KlimtXhci.inf') $pkg
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $pkg 'KlimtXhci.sys') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "signtool failed on KlimtXhci.sys ($LASTEXITCODE)" }
$ok = $false
$out = @()
foreach ($os in '10_GE_ARM64', '10_NI_ARM64', '10_CO_ARM64', '10_VB_ARM64', '10_RS5_ARM64') {
    $out = & $inf2cat "/driver:$pkg" "/os:$os" 2>&1
    if ($LASTEXITCODE -eq 0 -and (Test-Path (Join-Path $pkg 'KlimtXhci.cat'))) { Write-Host "OK   Inf2Cat /os:$os"; $ok = $true; break }
    Write-Host "--   Inf2Cat /os:$os not accepted"
}
if (!$ok) { $out | ForEach-Object { "   $_" }; throw 'Inf2Cat failed for every ARM64 target' }
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $pkg 'KlimtXhci.cat') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "signtool failed on KlimtXhci.cat ($LASTEXITCODE)" }
foreach ($n in 'KlimtXhci.sys', 'KlimtXhci.cat') {
    $s = Get-AuthenticodeSignature -LiteralPath (Join-Path $pkg $n)
    if ($s.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw "$n is not signed by the 2020 test cert" }
}
Write-Host ("OK   package {0}  KlimtXhci.sys sha256 {1}" -f $pkg, (Get-FileHash (Join-Path $pkg 'KlimtXhci.sys')).Hash.Substring(0, 16))
Write-Host '=== KlimtXhci v0.4 BUILD OK ==='
