# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# KlimtTouch v0.2r EWDK build wrapper (ASCII). Fresh build dir each run; signs SYS/CAT if the WDK did not.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$build   = Join-Path $PSScriptRoot ('build-v0_2r-' + [guid]::NewGuid().ToString('N'))
$package = Join-Path $PSScriptRoot 'package-v0_2r'
$marker  = Join-Path $package 'BUILD_COMPLETE.json'
if (Test-Path $marker) { Remove-Item -LiteralPath $marker }
New-Item -ItemType Directory -Path $build | Out-Null
& msbuild.exe 'KlimtTouch_v0_2r.vcxproj' /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 "/p:OutDir=$build\out\" "/p:IntDir=$build\obj\" /m /nologo /v:minimal
$msb = $LASTEXITCODE
$candidates = @(Get-ChildItem -LiteralPath $build -Filter KlimtTouch.inf -Recurse | Where-Object {
    (Test-Path (Join-Path $_.DirectoryName 'KlimtTouch.sys')) -and (Test-Path (Join-Path $_.DirectoryName 'KlimtTouch.cat'))
})
if ($msb -ne 0) {
    # EWDK 28000: the WDK "DrvCat" task can crash (missing Microsoft.Kits.Logger) AFTER the SYS is signed and the CAT is generated.
    # The build dir is brand new (GUID), so a complete SYS/INF/CAT set here can only come from this build. Continue and self-sign.
    if ($candidates.Count -eq 0) { throw "MSBuild failed ($msb) and no complete SYS/INF/CAT package was produced. Output retained at $build" }
    Write-Warning "MSBuild returned $msb after producing SYS/INF/CAT (known EWDK DrvCat crash). Continuing; unsigned files will be signed below."
}
if ($candidates.Count -eq 0) { throw "No complete SYS/INF/CAT package found in $build" }
$names  = @('KlimtTouch.sys','KlimtTouch.inf','KlimtTouch.cat')
$source = $candidates[0].DirectoryName
foreach ($item in $candidates) { foreach ($name in $names) {
    if ((Get-FileHash (Join-Path $item.DirectoryName $name)).Hash -ne (Get-FileHash (Join-Path $source $name)).Hash) {
        throw 'Multiple different driver packages found. Build not marked complete.' } } }

function Find-SignTool {
    $c = Get-Command signtool.exe -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    $roots = @($env:WindowsSdkDir, $env:WDKContentRoot) + @(Get-PSDrive -PSProvider FileSystem | ForEach-Object { Join-Path $_.Root 'Program Files\Windows Kits\10' })
    foreach ($r in $roots) { if ($r -and (Test-Path $r)) {
        $f = Get-ChildItem -Path (Join-Path $r 'bin') -Filter signtool.exe -Recurse -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match '\\x64\\' } | Select-Object -First 1
        if ($f) { return $f.FullName } } }
    throw 'signtool.exe not found (run inside the EWDK window).'
}
function Get-TestCert {
    $c = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq 'CN=klimt WoA Test 2020' -and $_.HasPrivateKey } | Select-Object -First 1
    if (!$c) { throw 'CN=klimt WoA Test 2020 not found in CurrentUser\My - run windows\new-test-cert.ps1 once on this PC' }
    return $c
}
$signtool = $null
foreach ($name in @('KlimtTouch.sys','KlimtTouch.cat')) {      # SYS first: the CAT holds the SYS PE hash (signature excluded)
    $path = Join-Path $source $name
    $sig  = Get-AuthenticodeSignature $path
    if (($null -ne $sig.SignerCertificate) -and ($sig.Status -ne 'HashMismatch')) {
        Write-Host ("OK   {0} already signed by {1}" -f $name, $sig.SignerCertificate.Subject); continue }
    if (!$signtool) { $signtool = Find-SignTool; $cert = Get-TestCert }
    Write-Host "SIGN $name with $($cert.Subject) ($($cert.Thumbprint))"
    & $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My $path
    if ($LASTEXITCODE -ne 0) { throw "signtool failed on $name ($LASTEXITCODE)" }
    $sig = Get-AuthenticodeSignature $path
    if (($null -eq $sig.SignerCertificate) -or ($sig.Status -eq 'HashMismatch')) { throw "Signing did not take effect: $name" }
}
New-Item -ItemType Directory -Path $package -Force | Out-Null
$hashes = @{}
foreach ($name in $names) {
    Copy-Item -LiteralPath (Join-Path $source $name) -Destination (Join-Path $package $name) -Force
    $hashes[$name] = (Get-FileHash (Join-Path $package $name) -Algorithm SHA256).Hash
}
$hashes | ConvertTo-Json | Set-Content -LiteralPath $marker -Encoding ASCII
foreach ($name in @('KlimtTouch.sys','KlimtTouch.cat')) {
    $s = Get-AuthenticodeSignature (Join-Path $package $name)
    Write-Host ("SIG  {0}: Status={1} Signer={2}" -f $name, $s.Status, $s.SignerCertificate.Subject)
}
Write-Host "=== KlimtTouch v0.2r BUILD OK: $package ==="
