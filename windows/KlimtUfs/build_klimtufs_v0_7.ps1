# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# KlimtUfs v0.7 build + sign + catalog (ASCII). Run via build_klimtufs_v0_7.cmd inside the EWDK window.
# Output: package-klimtufs-v0_7\ (KlimtUfs.sys, KlimtUfs.inf, KlimtUfs.cat) - used by windows-install\pe\klimt_pe_build_v0_31.ps1
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$build = Join-Path $PSScriptRoot ('build-klimtufs-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
& msbuild.exe 'KlimtUfs_v0_7.vcxproj' /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 "/p:OutDir=$build\out\" "/p:IntDir=$build\obj\" /m /nologo /v:minimal
$msb = $LASTEXITCODE
$sys = Get-ChildItem -LiteralPath $build -Filter KlimtUfs.sys -Recurse | Select-Object -First 1
if (!$sys) { throw "MSBuild failed ($msb): no KlimtUfs.sys produced. Output kept in $build" }
if ($msb -ne 0) { Write-Warning "MSBuild returned $msb but KlimtUfs.sys exists (EWDK signing task crash is known); continuing." }
function Find-KitTool([string]$name) {
    $c = Get-Command $name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    foreach ($d in Get-PSDrive -PSProvider FileSystem) {
        foreach ($r in @('Program Files\Windows Kits\10\bin', 'Program Files (x86)\Windows Kits\10\bin')) {
            $p = Join-Path $d.Root $r
            if (Test-Path $p) {
                $f = Get-ChildItem -Path $p -Filter $name -Recurse -ErrorAction SilentlyContinue |
                     Where-Object { $_.FullName -match '\\(x64|x86)\\' } | Sort-Object FullName -Descending | Select-Object -First 1
                if ($f) { return $f.FullName }
            }
        }
    }
    return $null
}
$signtool = Find-KitTool 'signtool.exe'; $inf2cat = Find-KitTool 'Inf2Cat.exe'
if (!$signtool -or !$inf2cat) { throw 'signtool.exe / Inf2Cat.exe not found - mount the EWDK ISO' }
$subj = 'CN=klimt WoA Test 2020'
$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subj -and $_.HasPrivateKey -and $_.NotBefore -lt (Get-Date '2021-01-01') } | Select-Object -First 1
if (!$cert) { throw "$subj not found in CurrentUser\My - run windows\new-test-cert.ps1 once on this PC" }
$pkg = Join-Path $PSScriptRoot 'package-klimtufs-v0_7'
if (Test-Path $pkg) { Remove-Item $pkg -Recurse -Force }
New-Item -ItemType Directory -Path $pkg | Out-Null
Copy-Item $sys.FullName, (Join-Path $PSScriptRoot 'KlimtUfs.inf') $pkg
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $pkg 'KlimtUfs.sys') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "signtool failed on KlimtUfs.sys ($LASTEXITCODE)" }
$ok = $false
foreach ($os in '10_GE_ARM64', '10_NI_ARM64', '10_CO_ARM64', '10_VB_ARM64', '10_RS5_ARM64') {
    $out = & $inf2cat "/driver:$pkg" "/os:$os" 2>&1
    if ($LASTEXITCODE -eq 0 -and (Test-Path (Join-Path $pkg 'KlimtUfs.cat'))) { Write-Host "OK   Inf2Cat /os:$os"; $ok = $true; break }
    Write-Host "--   Inf2Cat /os:$os not accepted"
}
if (!$ok) { $out | ForEach-Object { "   $_" }; throw 'Inf2Cat failed for every ARM64 target' }
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $pkg 'KlimtUfs.cat') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "signtool failed on KlimtUfs.cat ($LASTEXITCODE)" }
foreach ($n in 'KlimtUfs.sys', 'KlimtUfs.cat') {
    $s = Get-AuthenticodeSignature -LiteralPath (Join-Path $pkg $n)
    if ($s.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw "$n is not signed by the 2020 test cert" }
}
Write-Host ("OK   package {0}  KlimtUfs.sys sha256 {1}" -f $pkg, (Get-FileHash (Join-Path $pkg 'KlimtUfs.sys')).Hash.Substring(0, 16))
Write-Host '=== KlimtUfs v0.7 BUILD OK ==='
