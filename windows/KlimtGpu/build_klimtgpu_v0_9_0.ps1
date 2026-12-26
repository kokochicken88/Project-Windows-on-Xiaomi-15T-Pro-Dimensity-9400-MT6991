# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
# build_klimtgpu_v0_9_0.ps1 - KlimtGpu v0.9.0 (Mali-G925 render-only WDDM 2.2 adapter, pIMP G6: GPU execution)
# Run inside the EWDK build environment (LaunchBuildEnv.cmd), from this folder:
#     build_klimtgpu_v0_9_0.cmd  [-Firmware <path to mali_csffw.bin>]
# Output: package-klimtgpu-v0_9_0\ (KlimtGpu.sys, KlimtGpuUmd.dll, KlimtGpu.inf, klimtgpu.cat, klimtgpu_csffw.bin,
#         the test programs, klimt_test_2020.cer, the in-Windows scripts, SHA256.txt)
# mali_csffw.bin is Arm's GPU firmware and not in this repository.  Copy it from your own phone into this folder; it is
# /vendor/firmware/mali_csffw.bin there, README.md shows the commands.
# Signing: the certificate "CN=klimt WoA Test 2020" in CurrentUser\My (windows\new-test-cert.ps1 makes it once per PC).
param(
    [string]$Firmware = ""
)
$ErrorActionPreference = "Stop"
$Here    = Split-Path -Parent $MyInvocation.MyCommand.Path
$Ver     = "v0_9_0"
$Proj    = Join-Path $Here "KlimtGpu_v0_9_0.vcxproj"
$ProjU   = Join-Path $Here "KlimtGpuUmd_v0_5.vcxproj"
$ProjT   = Join-Path $Here "kmtest_klimtgpu_v0_9_0.vcxproj"
$ProjI   = Join-Path $Here "klimtgpu_info_v0_9_0.vcxproj"
$ProjD   = Join-Path $Here "klimtvdec_test_v0_9_0.vcxproj"
$Pkg     = Join-Path $Here "package-klimtgpu-$Ver"
$Log     = Join-Path $Here "build_klimtgpu_$Ver.log"
$CertCN  = "CN=klimt WoA Test 2020"
$FwMagic = [uint32]3287366254   # 0xC3F13A6E, first dword of a Mali CSF firmware image

function Say($m)  { Write-Host "== $m" }
function Die($m)  { Write-Host "!! $m" -ForegroundColor Red; exit 1 }
function Sha($f)  { (Get-FileHash -Algorithm SHA256 -LiteralPath $f).Hash }

function Find-Tool([string]$Name) {
    $c = Get-Command $Name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    $roots = @()
    foreach ($v in @($env:WDKContentRoot, $env:WindowsSdkDir)) { if ($v) { $roots += $v } }
    foreach ($d in [System.IO.DriveInfo]::GetDrives()) {
        if ($d.IsReady) { $roots += (Join-Path $d.RootDirectory.FullName "Program Files\Windows Kits\10") }
    }
    $roots += "C:\Program Files (x86)\Windows Kits\10"
    foreach ($r in $roots) {
        $bin = Join-Path $r "bin"
        if (-not (Test-Path -LiteralPath $bin)) { continue }
        $hit = Get-ChildItem -LiteralPath $bin -Recurse -File -Filter $Name -ErrorAction SilentlyContinue |
               Where-Object { $_.FullName -match '\\(x64|x86)\\' } |
               Sort-Object FullName -Descending | Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    return $null
}

Say "KlimtGpu $Ver build"
Set-Location -LiteralPath $Here

# ---- 1. firmware
if ($Firmware -eq "") {
    $cands = @((Join-Path $Here "mali_csffw.bin"), (Join-Path $Here "klimtgpu_csffw.bin"))
    foreach ($d in [System.IO.DriveInfo]::GetDrives()) {
        if ($d.IsReady) { $cands += (Join-Path $d.RootDirectory.FullName "klimt\gpu\mali_csffw.bin") }
    }
    foreach ($c in $cands) { if (Test-Path -LiteralPath $c) { $Firmware = $c; break } }
}
if ($Firmware -eq "" -or -not (Test-Path -LiteralPath $Firmware)) {
    Die "mali_csffw.bin not found - copy it from your phone into this folder (see README.md) or pass -Firmware <path>"
}
$fwBytes = [System.IO.File]::ReadAllBytes($Firmware)
if ($fwBytes.Length -lt 4096 -or $fwBytes.Length -gt 16777216) { Die "firmware size $($fwBytes.Length) is not plausible" }
$magic = [System.BitConverter]::ToUInt32($fwBytes, 0)
if ($magic -ne $FwMagic) { Die ("firmware magic 0x{0:X8} is not 0xC3F13A6E (Mali CSF image)" -f $magic) }
Say ("firmware $Firmware  $($fwBytes.Length) bytes  sha256 " + (Sha $Firmware).Substring(0,16))

# ---- 2. tools
$msbuild = Get-Command msbuild -ErrorAction SilentlyContinue
if (-not $msbuild) { Die "msbuild not found - run LaunchBuildEnv.cmd of the EWDK first, then this script in that window" }
$signtool = Find-Tool "signtool.exe"
$inf2cat  = Find-Tool "Inf2Cat.exe"
$infverif = Find-Tool "infverif.exe"
if (-not $signtool) { Die "signtool.exe not found in the kit" }
if (-not $inf2cat)  { Die "Inf2Cat.exe not found in the kit" }
Say "msbuild  $($msbuild.Source)"
Say "signtool $signtool"
Say "inf2cat  $inf2cat"

$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $CertCN -and $_.HasPrivateKey } |
        Sort-Object NotAfter -Descending | Select-Object -First 1
if (-not $cert) { Die "certificate '$CertCN' with private key not found in CurrentUser\My - run windows\new-test-cert.ps1 once on this PC" }
Say "cert     $($cert.Thumbprint)  valid to $($cert.NotAfter)"

# ---- 3. compile
Say "msbuild Release|ARM64 (KlimtGpu.sys + KlimtGpuUmd.dll)"
foreach ($d in @("out", "obj")) { $p = Join-Path $Here $d; if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force } }
& $msbuild.Source $Proj /nologo /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 /v:minimal "/flp:LogFile=$Log;Verbosity=normal" | Out-Host
$rc = $LASTEXITCODE
$LogU = Join-Path $Here "build_klimtgpuumd_$Ver.log"
if ($rc -eq 0) {
    & $msbuild.Source $ProjU /nologo /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 /v:minimal "/flp:LogFile=$LogU;Verbosity=normal" | Out-Host
    $rc = $LASTEXITCODE
}
$LogT = Join-Path $Here "build_kmtest_$Ver.log"
if ($rc -eq 0) {
    & $msbuild.Source $ProjT /nologo /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 /v:minimal "/flp:LogFile=$LogT;Verbosity=normal" | Out-Host
    $rc = $LASTEXITCODE
}
$LogI = Join-Path $Here "build_info_$Ver.log"
if ($rc -eq 0) {
    Say "msbuild klimtgpu_info (ARM64 Release)"
    & $msbuild.Source $ProjI /nologo /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 /v:minimal "/flp:LogFile=$LogI;Verbosity=normal" | Out-Host
    $rc = $LASTEXITCODE
}
$LogD = Join-Path $Here "build_vdectest_$Ver.log"
if ($rc -eq 0) {
    Say "msbuild klimtvdec_test (ARM64 Release)"
    & $msbuild.Source $ProjD /nologo /t:Rebuild /p:Configuration=Release /p:Platform=ARM64 /v:minimal "/flp:LogFile=$LogD;Verbosity=normal" | Out-Host
    $rc = $LASTEXITCODE
}
$warn = Select-String -LiteralPath @($Log, $LogU, $LogT, $LogI, $LogD) -Pattern ': warning C|: error C|: warning LNK|: error LNK' -ErrorAction SilentlyContinue
if ($warn) {
    Write-Host "---- compiler/linker messages:"
    $warn | ForEach-Object { Write-Host $_.Line }
    Write-Host "----"
}
if ($rc -ne 0) { Die "msbuild failed (exit $rc), full logs build_*.log in this folder" }
$kmt = Join-Path $Here "out\ARM64\Release\kmtest_klimtgpu_v0_9_0.exe"
if (-not (Test-Path -LiteralPath $kmt)) { Die "kmtest_klimtgpu_v0_9_0.exe not produced (looked at $kmt)" }
$kgi = Join-Path $Here "out\ARM64\Release\klimtgpu_info_v0_9_0.exe"
if (-not (Test-Path -LiteralPath $kgi)) { Die "klimtgpu_info_v0_9_0.exe not produced (looked at $kgi)" }
$vdt = Join-Path $Here "out\ARM64\Release\klimtvdec_test_v0_9_0.exe"
if (-not (Test-Path -LiteralPath $vdt)) { Die "klimtvdec_test_v0_9_0.exe not produced (looked at $vdt)" }
$sys = Join-Path $Here "out\ARM64\Release\KlimtGpu.sys"
if (-not (Test-Path -LiteralPath $sys)) { Die "KlimtGpu.sys not produced (looked at $sys)" }
$umd = Join-Path $Here "out\ARM64\Release\KlimtGpuUmd.dll"
if (-not (Test-Path -LiteralPath $umd)) { Die "KlimtGpuUmd.dll not produced (looked at $umd)" }
# Device.Graphics.AdapterBase.DriverVersion: the UMD file version must equal DriverVer (checked here, not a cause of 549)
$infText = Get-Content -LiteralPath (Join-Path $Here "KlimtGpu.inf") -Raw
if ($infText -notmatch '(?m)^DriverVer\s*=\s*[0-9/]+\s*,\s*([0-9.]+)') { Die "DriverVer not found in KlimtGpu.inf" }
$drvVer = $Matches[1]
$umdVer = (Get-Item -LiteralPath $umd).VersionInfo
$umdFile = "{0}.{1}.{2}.{3}" -f $umdVer.FileMajorPart, $umdVer.FileMinorPart, $umdVer.FileBuildPart, $umdVer.FilePrivatePart
$sysVer = (Get-Item -LiteralPath $sys).VersionInfo
$sysFile = "{0}.{1}.{2}.{3}" -f $sysVer.FileMajorPart, $sysVer.FileMinorPart, $sysVer.FileBuildPart, $sysVer.FilePrivatePart
Say "DriverVer $drvVer   KlimtGpuUmd.dll $umdFile   KlimtGpu.sys $sysFile"
if ($umdFile -ne $drvVer) { Die "KlimtGpuUmd.dll file version $umdFile does not equal DriverVer $drvVer" }

# ---- 4. package
if (Test-Path -LiteralPath $Pkg) { Remove-Item -LiteralPath $Pkg -Recurse -Force }
New-Item -ItemType Directory -Path $Pkg | Out-Null
Copy-Item -LiteralPath $sys -Destination $Pkg
Copy-Item -LiteralPath $umd -Destination $Pkg
Copy-Item -LiteralPath (Join-Path $Here "KlimtGpu.inf") -Destination $Pkg
Copy-Item -LiteralPath $kmt -Destination $Pkg
Copy-Item -LiteralPath $kgi -Destination $Pkg
Copy-Item -LiteralPath $vdt -Destination $Pkg
Copy-Item -LiteralPath $Firmware -Destination (Join-Path $Pkg "klimtgpu_csffw.bin")
foreach ($s in @("install_klimtgpu_v0_9_0.cmd", "status_klimtgpu_v0_9_0.cmd", "uninstall_klimtgpu_v0_9_0.cmd",
                 "mode_klimtgpu_v0_9_0.cmd", "gpufreq_klimtgpu_v0_9_0.cmd", "video_klimtgpu_v0_9_0.cmd", "klimtvdec_small.bin")) {
    $f = Join-Path $Here $s
    if (-not (Test-Path -LiteralPath $f)) { Die "$s missing next to this script" }
    Copy-Item -LiteralPath $f -Destination $Pkg
}
$psys = Join-Path $Pkg "KlimtGpu.sys"

Say "sign KlimtGpu.sys"
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My $psys | Out-Host
if ($LASTEXITCODE -ne 0) { Die "signtool (sys) failed" }
Say "sign KlimtGpuUmd.dll"
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $Pkg "KlimtGpuUmd.dll") | Out-Host
if ($LASTEXITCODE -ne 0) { Die "signtool (dll) failed" }

Say "sign kmtest_klimtgpu_v0_9_0.exe"
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $Pkg "kmtest_klimtgpu_v0_9_0.exe") | Out-Host
if ($LASTEXITCODE -ne 0) { Die "signtool (kmtest) failed" }
Say "sign klimtgpu_info_v0_9_0.exe"
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $Pkg "klimtgpu_info_v0_9_0.exe") | Out-Host
if ($LASTEXITCODE -ne 0) { Die "signtool (info) failed" }
Say "sign klimtvdec_test_v0_9_0.exe"
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $Pkg "klimtvdec_test_v0_9_0.exe") | Out-Host
if ($LASTEXITCODE -ne 0) { Die "signtool (vdectest) failed" }

Say "Inf2Cat"
$ok = $false
foreach ($os in @("10_VB_ARM64,10_GE_ARM64", "10_VB_ARM64,10_NI_ARM64", "10_VB_ARM64")) {
    & $inf2cat "/driver:$Pkg" "/os:$os" /uselocaltime | Out-Host
    if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath (Join-Path $Pkg "klimtgpu.cat"))) { $ok = $true; Say "catalog for $os"; break }
    Write-Host "   (Inf2Cat /os:$os failed, trying the next OS list)"
}
if (-not $ok) { Die "Inf2Cat failed for every OS list" }

Say "sign klimtgpu.cat"
& $signtool sign /fd sha256 /sha1 $cert.Thumbprint /s My (Join-Path $Pkg "klimtgpu.cat") | Out-Host
if ($LASTEXITCODE -ne 0) { Die "signtool (cat) failed" }

if ($infverif) {
    Say "infverif /w (informational only)"
    & $infverif /w (Join-Path $Pkg "KlimtGpu.inf") | Out-Host
    Write-Host "   infverif exit $LASTEXITCODE (not fatal)"
}

Export-Certificate -Cert $cert -FilePath (Join-Path $Pkg "klimt_test_2020.cer") -Type CERT | Out-Null

$lines = @()
Get-ChildItem -LiteralPath $Pkg -File | Sort-Object Name | ForEach-Object { $lines += ("{0}  {1}" -f (Sha $_.FullName), $_.Name) }
[System.IO.File]::WriteAllLines((Join-Path $Pkg "SHA256.txt"), $lines)
$lines | ForEach-Object { Write-Host "   $_" }
Say "package: $Pkg"
Write-Host "=== KlimtGpu v0.9.0 BUILD OK ==="
