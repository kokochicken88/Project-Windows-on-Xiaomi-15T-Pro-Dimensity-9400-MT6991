# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# klimt_dattr v0.6 build (ASCII). Run via build_klimt_dattr_v0_6.cmd inside the EWDK window.
# Output: tools-v0_6\klimt_dattr.exe (ARM64 console, static CRT) - picked up by ..\pe\klimt_pe_build_v0_31.ps1
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
foreach ($f in 'klimt_dattr_v0_6.c', 'klimt_fat32_v0_1.h', 'klimt_dattr_v0_6.vcxproj') {
    if (!(Test-Path -LiteralPath $f)) { throw "$f missing" }
}
$build = Join-Path $PSScriptRoot ('build-klimtdattr-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $build | Out-Null
& msbuild.exe 'klimt_dattr_v0_6.vcxproj' /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 "/p:OutDir=$build\out\" "/p:IntDir=$build\obj\" /nologo /v:minimal
$exe = Get-ChildItem -LiteralPath $build -Filter klimt_dattr.exe -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
if (!$exe) { throw "klimt_dattr.exe did not build (msbuild $LASTEXITCODE). Output kept in $build" }
$td = Join-Path $PSScriptRoot 'tools-v0_6'
if (Test-Path $td) { Remove-Item $td -Recurse -Force }
New-Item -ItemType Directory -Path $td | Out-Null
Copy-Item $exe.FullName (Join-Path $td 'klimt_dattr.exe')
$t = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes((Join-Path $td 'klimt_dattr.exe')))
if ($t -notmatch 'klimt_dattr v0\.6' -or $t -notmatch 'cmpfile' -or $t -notmatch 'mdreg') { throw 'built exe is not klimt_dattr v0.6' }
Write-Host ("OK   tool {0}  sha256 {1}" -f (Join-Path $td 'klimt_dattr.exe'), (Get-FileHash (Join-Path $td 'klimt_dattr.exe')).Hash.Substring(0, 16))
Remove-Item $build -Recurse -Force -ErrorAction SilentlyContinue
Write-Host '=== klimt_dattr v0.6 BUILD OK ==='
