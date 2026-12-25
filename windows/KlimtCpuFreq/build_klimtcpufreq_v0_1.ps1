# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# KlimtCpuFreq v0.1 EWDK build + embedded sign (ASCII). Run via build_klimtcpufreq_v0_1.cmd inside the EWDK window.
# Output: package-klimtcpufreq-v0_1\ (KlimtCpuFreq.sys). This is a legacy, non-PnP kernel service (no device node),
# so there is no INF/CAT: the PE builder (-Mode Fix -CpuFreq) installs it by creating the service key and copying
# the .sys. The .sys is embedded-signed with "klimt WoA Test 2020" (the same cert trusted by the Fix run), so it
# loads with testsigning on and the phone's 2024 clock (the cert is valid 2020..2045).
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$build = Join-Path $PSScriptRoot ('build-klimtcpufreq-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
& msbuild.exe 'KlimtCpuFreq_v0_1.vcxproj' /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 "/p:OutDir=$build\out\" "/p:IntDir=$build\obj\" /m /nologo /v:minimal
$msb = $LASTEXITCODE
$sys = Get-ChildItem -LiteralPath $build -Filter KlimtCpuFreq.sys -Recurse | Select-Object -First 1
if (!$sys) { throw "MSBuild failed ($msb): no KlimtCpuFreq.sys produced. Output kept in $build" }
if ($msb -ne 0) { Write-Warning "MSBuild returned $msb but KlimtCpuFreq.sys exists (EWDK signing task crash is known); continuing." }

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
$signtool = Find-KitTool 'signtool.exe'
if (!$signtool) { throw 'signtool.exe not found - mount the EWDK ISO' }
$subj = 'CN=klimt WoA Test 2020'
$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subj -and $_.HasPrivateKey -and $_.NotBefore -lt (Get-Date '2021-01-01') } | Select-Object -First 1
if (!$cert) { throw "$subj not found in CurrentUser\My - run windows\new-test-cert.ps1 once on this PC" }

$pkg = Join-Path $PSScriptRoot 'package-klimtcpufreq-v0_1'
if (Test-Path $pkg) { Remove-Item $pkg -Recurse -Force }
New-Item -ItemType Directory -Path $pkg | Out-Null
Copy-Item $sys.FullName (Join-Path $pkg 'KlimtCpuFreq.sys')
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $pkg 'KlimtCpuFreq.sys') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "signtool failed on KlimtCpuFreq.sys ($LASTEXITCODE)" }
$s = Get-AuthenticodeSignature -LiteralPath (Join-Path $pkg 'KlimtCpuFreq.sys')
if ($s.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw 'KlimtCpuFreq.sys is not signed by the 2020 test cert' }
Write-Host ("OK   package {0}  KlimtCpuFreq.sys sha256 {1}" -f $pkg, (Get-FileHash (Join-Path $pkg 'KlimtCpuFreq.sys')).Hash.Substring(0, 16))
Write-Host '=== KlimtCpuFreq v0.1 BUILD OK ==='
