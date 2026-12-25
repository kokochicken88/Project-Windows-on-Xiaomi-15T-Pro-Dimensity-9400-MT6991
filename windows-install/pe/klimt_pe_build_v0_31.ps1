# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
<#
  klimt_pe_build_v0_31.ps1 - makes a WinPE (ARM64) USB stick that installs Windows on the phone's UFS, or repairs /
  updates an installed Windows without booting it. Run in an elevated Windows PowerShell on the PC.

    .\klimt_pe_build_v0_31.ps1 -Iso <Windows 11 ARM64 ISO> -Usb <drive letter> [-Mode Check|EspTest|Install|Fix] ...

  -Usb   drive letter of an EMPTY FAT32-formatted USB stick. Nothing is formatted by this script.
  -Pkg   KlimtUfs package, default ..\..\windows\KlimtUfs\package-klimtufs-v0_7
  -Tool  klimt_dattr.exe, default ..\klimt_dattr\tools-v0_6\klimt_dattr.exe (put the hashes of YOUR phone into it first)

  -Mode Check    (default) lists the disks and the KlimtUfs state, writes nothing to the phone.
  -Mode EspTest  writes about 330 MB of random files to klimt_esp and reads them back (boot the stick twice).
  -Mode Install  formats klimt_esp + klimt_win and installs Windows from the ISO (-Index picks the edition, -WorkDir needs
                 about 25 GB). A stick installs once.
  -Mode Fix      works on the installed Windows, no formatting:
                   always        Microsoft's storufs.inf is removed as a candidate for the UFS controller (otherwise PnP switches
                                 to it at the second boot -> 0x7B), the test certificate is trusted, boot log on
                   -Drivers a,b  adds driver packages (re-signed with the test certificate)
                   -UsbC dir     installs the KlimtUsbC service (-UsbCMode 2 full, 1 monitor only, 0 idle; -RemoveUsbC disables)
                   -Xhci dir     installs KlimtXhci instead of Microsoft's usbxhci (-XhciRestore goes back; -XhciNoSs, -XhciTrace: debugging)
                   -CpuFreq dir  installs the KlimtCpuFreq service (-CpuFreqMode, -CpuFreqMin, -CpuFreqMax; -RemoveCpuFreq disables)
                   -HidePartitions  removes the drive letters of the Android partitions (needs one earlier Windows boot).
                                 Side effect: mountmgr NoAutoMount=1, so a USB stick Windows has never seen gets no letter
                                 by itself - assign one in Disk Management, or run Fix again after it was plugged in once.

  Safety on the phone: nothing is written unless the disk is the expected UFS (HN8T171EJKX151, 64577536 blocks), the KlimtUfs
  write fence is open, klimt_esp / klimt_win are at the expected offsets, and the hashes of the GPT and flashinfo equal
  the values compiled into klimt_dattr. The same regions are hashed again at the end.
  Results are saved to the stick (pe_*.txt). The phone shuts down by itself; do not hold the power key while it runs.
#>
param([Parameter(Mandatory = $true)][string]$Iso, [Parameter(Mandatory = $true)][string]$Usb, [string]$Pkg = '',
      [ValidateSet('Check', 'EspTest', 'Install', 'Fix')][string]$Mode = 'Check', [ValidateSet(0, 1, 4)][int]$SanPolicy = 0,
      [string]$Tool = '', [int]$Index = 0, [string[]]$Drivers = @(), [string]$WorkDir = $env:TEMP,
      [string]$UsbC = '', [ValidateSet(0, 1, 2)][int]$UsbCMode = 2, [switch]$RemoveUsbC, [switch]$HidePartitions,
      [string]$Xhci = '', [ValidateSet(0, 2)][int]$XhciMode = 2, [switch]$XhciRestore, [switch]$XhciNoSs, [switch]$XhciTrace,
      [string]$CpuFreq = '', [ValidateSet(0, 1, 2)][int]$CpuFreqMode = 1, [ValidateRange(300, 4000)][int]$CpuFreqMin = 800,
      [ValidateRange(300, 4000)][int]$CpuFreqMax = 3730, [switch]$RemoveCpuFreq)
$ErrorActionPreference = 'Stop'

function Clear-PeFileReadOnly {
    param([Parameter(Mandatory = $true)][string]$Path)
    $attributes = [IO.File]::GetAttributes($Path)
    if ($attributes -band [IO.FileAttributes]::ReadOnly) {
        [IO.File]::SetAttributes($Path, ($attributes -band (-bnot [IO.FileAttributes]::ReadOnly)))
    }
}

function Copy-PeFile {
    param(
        [Parameter(Mandatory = $true)][string]$Source,
        [Parameter(Mandatory = $true)][string]$Destination
    )
    try {
        $sourceFile = Get-Item -LiteralPath $Source -Force -ErrorAction Stop
        if ($sourceFile.PSIsContainer) { throw 'The source is a directory, not a file.' }
        if ($sourceFile.Length -gt 4294967295) { throw 'The file exceeds the FAT32 per-file limit (4 GiB minus 1 byte).' }
        [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Destination)) | Out-Null
        if ([IO.File]::Exists($Destination)) { Clear-PeFileReadOnly -Path $Destination }
        [IO.File]::Copy($Source, $Destination, $true)
        Clear-PeFileReadOnly -Path $Destination
        $targetFile = Get-Item -LiteralPath $Destination -Force -ErrorAction Stop
        if ($sourceFile.Length -ne $targetFile.Length) { throw 'File size differs after copying.' }
        $sourceHash = (Get-FileHash -LiteralPath $Source -Algorithm SHA256 -ErrorAction Stop).Hash
        $targetHash = (Get-FileHash -LiteralPath $Destination -Algorithm SHA256 -ErrorAction Stop).Hash
        if ($sourceHash -ne $targetHash) { throw 'SHA256 differs after copying.' }
    } catch {
        throw ("File copy failed.`n  Source: {0}`n  Target: {1}`n  Reason: {2}" -f $Source, $Destination, $_.Exception.Message)
    }
}

function Copy-PeTree {
    param(
        [Parameter(Mandatory = $true)][string]$Source,
        [Parameter(Mandatory = $true)][string]$Destination
    )
    Write-Host ("     copying {0} -> {1} (SHA256 verification)" -f $Source, $Destination)
    try {
        $sourceDirectory = Get-Item -LiteralPath $Source -Force -ErrorAction Stop
        if (!$sourceDirectory.PSIsContainer) { throw 'The source is not a directory.' }
        $sourceRoot = $sourceDirectory.FullName.TrimEnd('\')
        [IO.Directory]::CreateDirectory($Destination) | Out-Null
        # -Force includes hidden/system files. Relative names are never interpreted as wildcards.
        $entries = @(Get-ChildItem -LiteralPath $sourceRoot -Recurse -Force -ErrorAction Stop)
        $count = 0
        foreach ($entry in $entries) {
            $relative = $entry.FullName.Substring($sourceRoot.Length).TrimStart('\')
            $target = Join-Path $Destination $relative
            if ($entry.PSIsContainer) {
                [IO.Directory]::CreateDirectory($target) | Out-Null
            } else {
                Copy-PeFile -Source $entry.FullName -Destination $target
                $count++
            }
        }
        Write-Host ("OK   copied and verified {0} files: {1}" -f $count, $Destination)
    } catch {
        throw ("Directory copy failed.`n  Source: {0}`n  Target: {1}`n  Reason: {2}" -f $Source, $Destination, $_.Exception.Message)
    }
}

if (-not ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw 'Run this in an elevated (Administrator) PowerShell' }
$here = $PSScriptRoot
if (!$Pkg) { $Pkg = Join-Path $here '..\..\windows\KlimtUfs\package-klimtufs-v0_7' }
if (!(Test-Path $Pkg)) { throw "Driver package not found: $Pkg`n  Build it first in the EWDK window:  windows\KlimtUfs\build_klimtufs_v0_7.cmd" }
$Pkg = (Resolve-Path $Pkg).Path
foreach ($n in 'KlimtUfs.sys', 'KlimtUfs.inf', 'KlimtUfs.cat') { if (!(Test-Path (Join-Path $Pkg $n))) { throw "$n missing in $Pkg - run build_klimtufs_v0_7.cmd first" } }
if ($Mode -ne 'Check' -and (Get-Content -LiteralPath (Join-Path $Pkg 'KlimtUfs.inf') -Raw) -notmatch 'DriverVer\s*=\s*[0-9/]+,0\.([5-9]|[1-9][0-9])\.') { throw '-Mode EspTest needs KlimtUfs v0.5 or newer (write fence)' }
if ($SanPolicy -eq 0) { $SanPolicy = if ($Mode -ne 'Check') { 1 } else { 4 } }
foreach ($d in $Drivers) { if (!(Test-Path -LiteralPath $d -PathType Container)) { throw "-Drivers: folder not found: $d" } }
if (($UsbC -or $RemoveUsbC -or $HidePartitions) -and $Mode -ne 'Fix') { throw '-UsbC / -RemoveUsbC / -HidePartitions need -Mode Fix' }
if ($UsbC -and $RemoveUsbC) { throw 'use either -UsbC or -RemoveUsbC' }
if ($UsbC -and !(Test-Path -LiteralPath (Join-Path $UsbC 'KlimtUsbC.sys') -PathType Leaf)) { throw "-UsbC: no KlimtUsbC.sys in $UsbC" }
if (($Xhci -or $XhciRestore) -and $Mode -ne 'Fix') { throw '-Xhci / -XhciRestore need -Mode Fix' }
if ($Xhci -and $XhciRestore) { throw 'use either -Xhci or -XhciRestore' }
if ($XhciNoSs -and !$Xhci) { throw '-XhciNoSs needs -Xhci' }
if ($XhciTrace -and !$Xhci) { throw '-XhciTrace needs -Xhci' }
if (($CpuFreq -or $RemoveCpuFreq) -and $Mode -ne 'Fix') { throw '-CpuFreq / -RemoveCpuFreq need -Mode Fix' }
if ($CpuFreq -and $RemoveCpuFreq) { throw 'use either -CpuFreq or -RemoveCpuFreq' }
if ($CpuFreq -and !(Test-Path -LiteralPath (Join-Path $CpuFreq 'KlimtCpuFreq.sys') -PathType Leaf)) { throw "-CpuFreq: no KlimtCpuFreq.sys in $CpuFreq" }
if ($CpuFreqMax -lt $CpuFreqMin) { throw '-CpuFreqMax must be >= -CpuFreqMin' }
if ($Xhci) {
    foreach ($n in 'KlimtXhci.sys', 'KlimtXhci.inf', 'KlimtXhci.cat') { if (!(Test-Path -LiteralPath (Join-Path $Xhci $n) -PathType Leaf)) { throw "-Xhci: $n missing in $Xhci - run build_klimtxhci_v0_4.cmd first" } }
    $Xhci = (Resolve-Path -LiteralPath $Xhci).Path
}
if ($Mode -eq 'Install') {
    if (!(Test-Path -LiteralPath $WorkDir -PathType Container)) { New-Item -ItemType Directory -Path $WorkDir -Force | Out-Null }
    $WorkDir = (Resolve-Path -LiteralPath $WorkDir).Path
    $wfree = (Get-PSDrive -Name $WorkDir.Substring(0, 1)).Free
    if ($wfree -lt 25GB) { throw ("-WorkDir {0} has only {1:N1} GB free, the install image needs about 25 GB of work space - pass -WorkDir <folder on a drive with more space>" -f $WorkDir, ($wfree / 1GB)) }
    Write-Host ("OK   work folder {0} ({1:N0} GB free)" -f $WorkDir, ($wfree / 1GB))
}
Write-Host "     mode: $Mode   SanPolicy: $SanPolicy $(if ($SanPolicy -eq 1) { '(OnlineAll + NoAutoMount)' } else { '(OfflineInternal)' })"
$toolSrc = $null
if ($Mode -ne 'Check') {
    $cands = @()
    if ($Tool) { $cands += $Tool }
    $cands += (Join-Path $here '..\klimt_dattr\tools-v0_6\klimt_dattr.exe')
    foreach ($c in $cands) { if (Test-Path -LiteralPath $c -PathType Leaf) { $toolSrc = (Resolve-Path -LiteralPath $c).Path; break } }
    if ($Tool -and $toolSrc -ne (Resolve-Path -LiteralPath $Tool -ErrorAction SilentlyContinue).Path) { throw "-Tool $Tool not found" }
    if ($toolSrc) {
        $mz = [IO.File]::ReadAllBytes($toolSrc)
        $pe = [BitConverter]::ToInt32($mz, 0x3C)
        if ($mz[0] -ne 0x4D -or $mz[1] -ne 0x5A -or [BitConverter]::ToUInt16($mz, $pe + 4) -ne 0xAA64) { throw "$toolSrc is not an ARM64 Windows executable" }
        $txt = [Text.Encoding]::ASCII.GetString($mz)
        if ($txt -notmatch 'klimt_dattr v0\.[56]' -or $txt -notmatch 'IOCTL_VOLUME_ONLINE' -or $txt -notmatch 'SYNCHRONIZE CACHE' -or $txt -notmatch 'cmpfile') { throw "$toolSrc is not klimt_dattr v0.5/v0.6 (needs online + flush + regions/sha/cmpfile)" }
        if ($HidePartitions -and $txt -notmatch 'RESULT MDREG OK') { throw "-HidePartitions needs klimt_dattr v0.6 (mdreg); $toolSrc is older - run klimt_dattr\build_klimt_dattr_v0_6.cmd" }
        Write-Host ("OK   klimt_dattr {0}  sha256 {1}" -f $toolSrc, (Get-FileHash -LiteralPath $toolSrc).Hash.Substring(0, 16))
    } else {
        throw 'klimt_dattr v0.6 not found: put the hashes of your phone into klimt_dattr_v0_6.c and run klimt_dattr\build_klimt_dattr_v0_6.cmd'
    }
}
Write-Host ("OK   driver package {0}  KlimtUfs.sys sha256 {1}" -f $Pkg, (Get-FileHash (Join-Path $Pkg 'KlimtUfs.sys')).Hash.Substring(0, 16))

$Usb = $Usb.Trim().TrimEnd(':', '\').ToUpperInvariant()
if ($Usb -notmatch '^[A-Z]$') { throw '-Usb must be one drive letter, for example D or D:.' }
$vol = Get-Volume -DriveLetter $Usb -ErrorAction Stop
if ($vol.FileSystem -ne 'FAT32') { throw "$($Usb): is $($vol.FileSystem), format it FAT32 first (UEFI only reads FAT)" }
if ("$($Usb):" -ieq $env:SystemDrive) { throw "$($Usb): is this PC's system drive - refusing" }
$disk = Get-Partition -DriveLetter $Usb | Get-Disk
if ($disk.BusType -ne 'USB') { throw "$($Usb): is not on a USB disk (BusType $($disk.BusType)) - refusing" }
Write-Host "OK   target $($Usb): FAT32 on USB disk $($disk.Number) ($([math]::Round($disk.Size / 1073741824, 1)) GB)"

$isoPath = (Resolve-Path -LiteralPath $Iso -ErrorAction Stop).Path
$img = Mount-DiskImage -ImagePath $isoPath -PassThru
$work = $null
try {
    $isoVolumes = @($img | Get-Volume | Where-Object { $_.DriveLetter })
    if ($isoVolumes.Count -ne 1) { throw 'The mounted ISO must expose exactly one volume with a drive letter.' }
    $L = $isoVolumes[0].DriveLetter
    $isoRoot = "$($L):\"
    $usbRoot = "$($Usb):\"
    foreach ($folder in 'efi', 'boot') {
        $path = Join-Path $isoRoot $folder
        if (!(Test-Path -LiteralPath $path -PathType Container)) { throw "ISO is missing the required directory: $path. Use a complete ARM64 ISO." }
    }
    foreach ($relative in 'efi\boot\bootaa64.efi', 'efi\microsoft\boot\bcd', 'boot\boot.sdi', 'sources\boot.wim') {
        $path = Join-Path $isoRoot $relative
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "ISO is missing the required boot file: $path. Use a complete ARM64 ISO." }
        if ((Get-Item -LiteralPath $path -Force).Length -eq 0) { throw "ISO boot file is empty: $path" }
    }
    Write-Host "OK   ISO boot files: $($L):\efi\boot\bootaa64.efi, UEFI BCD, boot.sdi, boot.wim"
    # Exercise the actual root and copy targets, including pre-existing directories.
    # A writable volume root alone does not prove that an existing efi directory is writable.
    foreach ($relative in '', 'efi', 'boot', 'sources') {
        $probeDirectory = if ($relative) { Join-Path $usbRoot $relative } else { $usbRoot }
        $probe = Join-Path $probeDirectory ('klimt_write_probe_' + [guid]::NewGuid().ToString('N') + '.tmp')
        try {
            [IO.Directory]::CreateDirectory($probeDirectory) | Out-Null
            [IO.File]::WriteAllText($probe, 'klimt USB write test', [Text.Encoding]::ASCII)
            if ([IO.File]::ReadAllText($probe) -ne 'klimt USB write test') { throw 'Write/read-back mismatch.' }
            [IO.File]::Delete($probe)
        } catch {
            throw ("USB write test failed at {0}: {1}" -f $probeDirectory, $_.Exception.Message)
        } finally {
            if ([IO.File]::Exists($probe)) { Remove-Item -LiteralPath $probe -Force -ErrorAction SilentlyContinue }
        }
    }
    Write-Host 'OK   USB write/read/delete checks: root, efi, boot, sources'
    $wim = "$($L):\sources\boot.wim"
    if (!(Test-Path $wim)) { throw "no sources\boot.wim on the ISO" }
    $all = (& dism /English /Get-WimInfo /WimFile:$wim) -join "`n"
    $names = @{}
    foreach ($m in [regex]::Matches($all, 'Index : (\d+)\s+Name : ([^\r\n]+)')) { $names[[int]$m.Groups[1].Value] = $m.Groups[2].Value.Trim() }
    if ($names.Count -eq 0) { throw "could not read the images in $wim" }
    foreach ($k in ($names.Keys | Sort-Object)) { Write-Host ("     boot.wim index {0}: {1}" -f $k, $names[$k]) }
    $idx = $names.Keys | Sort-Object | Where-Object { $names[$_] -match 'Windows PE' } | Select-Object -First 1
    if (!$idx) {
        $idx = $names.Keys | Sort-Object | Select-Object -First 1
        Write-Warning "no plain 'Windows PE' image in this boot.wim (modified ISO?) - using index $idx; Setup\CmdLine will be redirected to the klimt checks"
    }
    $info = (& dism /English /Get-WimInfo /WimFile:$wim /Index:$idx) -join "`n"
    if ($info -notmatch 'Architecture : ARM64') { throw "boot.wim index $idx is not ARM64 - use a Windows 11 ARM64 ISO" }
    Write-Host "OK   using boot.wim index $idx ($($names[$idx])), ARM64"

    $work = Join-Path $env:TEMP ('klimt_pe_' + [guid]::NewGuid().ToString('N'))
    $mnt = Join-Path $work 'mnt'
    New-Item -ItemType Directory -Path $mnt | Out-Null
    & dism /English /Export-Image /SourceImageFile:$wim /SourceIndex:$idx /DestinationImageFile:"$work\boot.wim" /Bootable | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "dism export failed ($LASTEXITCODE)" }
    & dism /English /Mount-Image /ImageFile:"$work\boot.wim" /Index:1 /MountDir:$mnt | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "dism mount failed ($LASTEXITCODE)" }
    $committed = $false
    try {
        $missing = @('storport.sys', 'disk.sys', 'partmgr.sys', 'classpnp.sys') | Where-Object { !(Test-Path "$mnt\Windows\System32\drivers\$_") }
        if ($missing) { throw "this boot.wim lacks core storage drivers ($($missing -join ', ')) - it was trimmed; use the official Microsoft ISO" }
        foreach ($sx in @("$mnt\sources\setup.exe", "$mnt\setup.exe")) {
            if (Test-Path -LiteralPath $sx) {
                try {
                    & takeown.exe /F $sx /A 2>&1 | Out-Null
                    & icacls.exe $sx /grant '*S-1-5-32-544:F' 2>&1 | Out-Null
                    Rename-Item -LiteralPath $sx -NewName 'setup.exe.klimt-off' -Force -ErrorAction Stop
                    Write-Host ("OK   (extra) disabled {0} in the image" -f $sx.Substring($mnt.Length))
                } catch {
                    Write-Warning ("could not rename {0} ({1}) - not needed, Setup\CmdLine bypasses it" -f $sx.Substring($mnt.Length), $_.Exception.Message)
                }
            }
        }
        $wpi = "$mnt\Windows\System32\winpeshl.ini"
        try {
            [IO.File]::WriteAllText($wpi, "[LaunchApps]`r`n%SYSTEMROOT%\System32\cmd.exe, /k %SYSTEMROOT%\System32\startnet.cmd`r`n", [Text.Encoding]::ASCII)
            Write-Host 'OK   (extra) winpeshl.ini written: [LaunchApps] cmd.exe /k startnet.cmd'
        } catch {
            Write-Warning ("could not write winpeshl.ini ({0}) - not needed, Setup\CmdLine bypasses winpeshl" -f $_.Exception.Message)
        }
        & dism /English /Image:$mnt /Add-Driver "/Driver:$(Join-Path $Pkg 'KlimtUfs.inf')" /ForceUnsigned
        if ($LASTEXITCODE -ne 0) { throw "dism add-driver failed ($LASTEXITCODE)" }
        & reg.exe load 'HKLM\KPE_SYS' "$mnt\Windows\System32\config\SYSTEM" | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'reg load of the PE SYSTEM hive failed' }
        & reg.exe add 'HKLM\KPE_SYS\ControlSet001\Services\partmgr\Parameters' /v SanPolicy /t REG_DWORD /d $SanPolicy /f | Out-Null
        $sanOk = $LASTEXITCODE -eq 0
        $nam = if ($SanPolicy -eq 1) { 1 } else { 0 }
        & reg.exe add 'HKLM\KPE_SYS\ControlSet001\Services\mountmgr' /v NoAutoMount /t REG_DWORD /d $nam /f | Out-Null
        $sanOk = $sanOk -and ($LASTEXITCODE -eq 0)
        $sp = (& reg.exe query 'HKLM\KPE_SYS\ControlSet001\Services\partmgr\Parameters' /v SanPolicy 2>$null) -join ' '
        $na = (& reg.exe query 'HKLM\KPE_SYS\ControlSet001\Services\mountmgr' /v NoAutoMount 2>$null) -join ' '
        if ($sp -notmatch ('0x{0:x}\b' -f $SanPolicy) -or $na -notmatch ('0x{0:x}\b' -f $nam)) { $sanOk = $false }
        Write-Host ("     image partmgr SanPolicy={0}, mountmgr NoAutoMount={1} (read back)" -f $SanPolicy, $nam)
        $cl = (& reg.exe query 'HKLM\KPE_SYS\Setup' /v CmdLine 2>$null) | Where-Object { $_ -match 'CmdLine' }
        Write-Host ("     image Setup\CmdLine was: {0}" -f (($cl -join ' ') -replace '\s+', ' ').Trim())
        & reg.exe add 'HKLM\KPE_SYS\Setup' /v CmdLine /t REG_SZ /d 'X:\Windows\System32\cmd.exe /k X:\Windows\System32\startnet.cmd' /f | Out-Null
        $sanOk = $sanOk -and ($LASTEXITCODE -eq 0)
        $cl2 = (& reg.exe query 'HKLM\KPE_SYS\Setup' /v CmdLine 2>$null) | Where-Object { $_ -match 'CmdLine' }
        Write-Host ("     image Setup\CmdLine now: {0}" -f (($cl2 -join ' ') -replace '\s+', ' ').Trim())
        if (($cl2 -join ' ') -notmatch 'startnet\.cmd') { $sanOk = $false }
        [gc]::Collect(); Start-Sleep -Milliseconds 300
        & reg.exe unload 'HKLM\KPE_SYS' | Out-Null
        if (!$sanOk) { throw "could not set SanPolicy=$SanPolicy / NoAutoMount / Setup\CmdLine=cmd /k startnet.cmd in the PE image" }
        Write-Host "OK   KlimtUfs injected, SanPolicy=$SanPolicy, Setup\CmdLine=cmd /k startnet.cmd"
        if ($toolSrc) {
            Copy-Item -LiteralPath $toolSrc -Destination "$mnt\Windows\System32\klimt_dattr.exe" -Force
            if ((Get-FileHash -LiteralPath $toolSrc).Hash -ne (Get-FileHash -LiteralPath "$mnt\Windows\System32\klimt_dattr.exe").Hash) { throw 'klimt_dattr.exe copy into the image differs' }
            if ($toolSrc -match 'prebuilt' -and !(Test-Path "$mnt\Windows\System32\ucrtbase.dll")) { Write-Warning 'the prebuilt klimt_dattr needs ucrtbase.dll, which this image lacks - build it with klimt_dattr\build_klimt_dattr_v0_6.cmd' }
            Write-Host 'OK   klimt_dattr.exe -> X:\Windows\System32 (verified)'
        }
        $startnet = @'
@echo off
wpeinit
set OUT=X:\klimt
mkdir %OUT% 2>nul
echo.
echo ===== klimt WinPE UFS check (KlimtUfs v0.5, PE builder v0.11, mode Check) =====
(echo list disk& echo exit) > %OUT%\dp.txt
pnputil /enum-devices /deviceid "ACPI\KLMT0003" /services /drivers > %OUT%\pe_dev.txt 2>&1
type %OUT%\pe_dev.txt
echo waiting 5 s for the driver diagnostics thread ...
ping -n 6 127.0.0.1 >nul
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs\Parameters\Device > %OUT%\pe_diag.txt 2>&1
type %OUT%\pe_diag.txt
for %%n in (0 1 2 3) do ((echo select disk %%n& echo detail disk& echo exit) > %OUT%\dpd.txt & diskpart /s %OUT%\dpd.txt >> %OUT%\pe_detail.txt 2>&1)
type %OUT%\pe_detail.txt
diskpart /s %OUT%\dp.txt > %OUT%\pe_disks.txt 2>&1
echo.
echo ===== DISKS (one is this USB stick, Online; every extra disk is a UFS LU, Offline) =====
type %OUT%\pe_disks.txt
for %%d in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do if exist %%d:\klimt_pe.tag (copy /y %OUT%\pe_*.txt %%d:\ >nul & echo ===== results saved to %%d:\ =====)
echo Done. Photograph this screen. Hold the power key to turn off.
'@
        $espTest = @'
@echo off
setlocal enabledelayedexpansion
wpeinit
set OUT=X:\klimt
mkdir %OUT% 2>nul
rem v0.15: NoAutoMount, so give every USB disk's partition 1 a letter (never the UFS disk)
for %%n in (0 1 2 3 4 5) do call :usbassign %%n
set STK=
for %%d in (C D E F G H I J K L M N O P Q R T U V W Y Z) do if exist %%d:\klimt_pe.tag set STK=%%d:
set R=%OUT%\pe_esptest.txt
echo ===== klimt WinPE ESP write test (PE builder v0.19, SanPolicy @SANPOLICY@) ===== > %R%
if not defined STK (echo ERROR: the klimt stick ^(klimt_pe.tag^) was not found >> %R% & goto :fin)
echo stick %STK% >> %R%
if not exist %STK%\klimt_esptest\manifest.txt (echo ERROR: no test data on the stick ^(klimt_esptest^) >> %R% & goto :fin)
set BAD=0
for %%t in (diskpart.exe robocopy.exe reg.exe pnputil.exe PING.EXE) do if not exist "%SystemRoot%\System32\%%t" (echo ERROR: tool missing: %%t >> %R% & set BAD=1)
if !BAD!==1 goto :fin
pnputil /enum-devices /deviceid "ACPI\KLMT0003" /drivers > %OUT%\pe_dev.txt 2>&1
call :has %OUT%\pe_dev.txt "klimtufs.inf"
if !HIT!==0 (echo ERROR: KlimtUfs is not the active driver >> %R% & goto :fin)
ping -n 6 127.0.0.1 >nul
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs\Parameters\Device > %OUT%\pe_diag_before.txt 2>&1
set FO=
for /f "tokens=1,3" %%a in (%OUT%\pe_diag_before.txt) do if /i "%%a"=="FenceOk" set FO=%%b
if not "!FO!"=="0x1" (echo ERROR: write fence is not open ^(FenceOk=!FO!^) - nothing done >> %R% & goto :fin)
mountvol /N >> %R% 2>&1
(echo automount disable& echo exit) > %OUT%\am.txt
diskpart /s %OUT%\am.txt > %OUT%\am_out.txt 2>&1
set UD=
set UDN=0
for %%n in (0 1 2 3 4 5) do call :probe %%n
if not !UDN!==1 (echo ERROR: found !UDN! SKhynix UFS disks, need exactly 1 >> %R% & goto :fin)
echo UFS disk = !UD! >> %R%
set DAT=0
if exist %SystemRoot%\System32\klimt_dattr.exe set DAT=1
if !DAT!==1 (klimt_dattr info !UD! > %OUT%\pe_attr.txt 2>&1) else (echo klimt_dattr.exe not in this image > %OUT%\pe_attr.txt)
type %OUT%\pe_attr.txt >> %R%
(echo select disk !UD!& echo online disk noerr& echo attributes disk clear readonly noerr& echo exit) > %OUT%\on.txt
diskpart /s %OUT%\on.txt > %OUT%\on_out.txt 2>&1
type %OUT%\on_out.txt >> %R%
(echo select disk !UD!& echo attributes disk& echo detail disk& echo exit) > %OUT%\at.txt
diskpart /s %OUT%\at.txt > %OUT%\at_out.txt 2>&1
call :has %OUT%\at_out.txt "Current Read-only State : No"
if !HIT!==1 (echo UFS disk attributes: Current Read-only State : No >> %R%) else (type %OUT%\at_out.txt >> %R%)
if !HIT!==0 if !DAT!==1 (
  echo ----- still read-only: klimt_dattr clear ----- >> %R%
  klimt_dattr clear !UD! > %OUT%\pe_attr_clear.txt 2>&1
  type %OUT%\pe_attr_clear.txt >> %R%
  diskpart /s %OUT%\at.txt > %OUT%\at_out.txt 2>&1
  call :has %OUT%\at_out.txt "Current Read-only State : No"
  echo after klimt_dattr clear: writable=!HIT! >> %R%
)
if !HIT!==0 (call :evidence & echo ERROR: the UFS disk is still read-only - nothing written. See pe_attr*.txt, pe_reg.txt, pe_events.txt >> %R% & goto :fin)
set EP=
set EPN=0
for /l %%p in (90,1,100) do call :pprobe %%p
if !EPN!==0 (echo note: not in partitions 90-100, scanning 1-89 >> %R% & for /l %%p in (1,1,89) do call :pprobe %%p)
if not !EPN!==1 (echo ERROR: found !EPN! partitions at offset 160858898432 with the ESP type, need exactly 1 >> %R% & goto :fin)
echo klimt_esp = partition !EP! of disk !UD! >> %R%
(echo select disk !UD!& echo select partition !EP!& echo assign letter=S noerr& echo exit) > %OUT%\as.txt
diskpart /s %OUT%\as.txt > %OUT%\as_out.txt 2>&1
call :volon
type %OUT%\pe_online.txt >> %R%
if exist S:\EFI\Microsoft (echo ERROR: S: already holds \EFI\Microsoft - this ESP is in use, not touching it >> %R% & goto :fin)
if exist S:\klimt_done.tag goto :phase2
if not exist %STK%\klimt_allow_format.tag (
  if !DAT!==1 (klimt_dattr vol S: > %OUT%\pe_vol.txt 2>&1 & type %OUT%\pe_vol.txt >> %R%)
  echo ERROR: no S:\klimt_done.tag although boot 1 already ran with this stick ^(klimt_allow_format.tag is gone^): the data written in boot 1 did not survive. NOT formatting again - rebuild the stick to repeat the test. >> %R%
  goto :fin
)
echo ----- boot 1: format klimt_esp FAT32, write the test data, dismount, read it back to the stick ----- >> %R%
if !DAT!==1 (klimt_dattr vol S: > %OUT%\pe_vol.txt 2>&1 & type %OUT%\pe_vol.txt >> %R%)
(echo select disk !UD!& echo select partition !EP!& echo format fs=fat32 quick label=KLIMTESP& echo assign letter=S noerr& echo exit) > %OUT%\fmt.txt
diskpart /s %OUT%\fmt.txt > %OUT%\fmt_out.txt 2>&1
type %OUT%\fmt_out.txt >> %R%
set FMT=diskpart
if not exist S:\ (
  set FMT=
  echo ----- diskpart format failed: saving evidence, trying format.com ----- >> %R%
  call :evidence
  if exist %SystemRoot%\System32\format.com (format S: /FS:FAT32 /Q /Y /V:KLIMTESP < nul > %OUT%\fmt2_out.txt 2>&1) else (echo format.com not in this image > %OUT%\fmt2_out.txt)
  type %OUT%\fmt2_out.txt >> %R%
  call :remount
  if exist S:\ set FMT=format.com
)
if not defined FMT if !DAT!==1 (
  echo ----- format.com failed too: klimt_dattr mkfat32 ----- >> %R%
  klimt_dattr mkfat32 S: > %OUT%\pe_mkfat.txt 2>&1
  type %OUT%\pe_mkfat.txt >> %R%
  call :remount
  if exist S:\ set FMT=klimt_dattr
)
if not defined FMT (echo ERROR: S: not usable after diskpart format, format.com and mkfat32 >> %R% & goto :fin)
echo klimt_esp formatted by !FMT! >> %R%
del /f /q %STK%\klimt_allow_format.tag
if exist %STK%\klimt_allow_format.tag (echo ERROR: cannot delete %STK%\klimt_allow_format.tag - stopping before writing >> %R% & goto :fin)
robocopy %STK%\klimt_esptest S:\klimt_esptest /E /COPY:D /R:0 /W:0 /NP /NFL /NDL >> %R% 2>&1
if errorlevel 8 (echo ERROR: copy to the ESP failed ^(robocopy !errorlevel!^) >> %R% & goto :fin)
call :remount
if exist %STK%\klimt_verify1 rmdir /s /q %STK%\klimt_verify1
robocopy S:\klimt_esptest %STK%\klimt_verify1 /E /COPY:D /R:0 /W:0 /NP /NFL /NDL >> %R% 2>&1
if errorlevel 8 (echo ERROR: read-back from the ESP failed ^(robocopy !errorlevel!^) >> %R% & goto :fin)
echo klimt esp test boot 1 done > S:\klimt_done.tag
call :remount
if not exist S:\klimt_done.tag (echo ERROR: klimt_done.tag not readable after remount >> %R% & goto :fin)
echo RESULT boot 1: DONE - written, flushed, really dismounted and read back from the UFS to %STK%\klimt_verify1. The phone shuts down by itself; then boot THIS stick again. >> %R%
goto :fin
:phase2
echo ----- boot 2: read the ESP back after a power cycle ----- >> %R%
if exist %STK%\klimt_verify2 rmdir /s /q %STK%\klimt_verify2
robocopy S:\klimt_esptest %STK%\klimt_verify2 /E /COPY:D /R:0 /W:0 /NP /NFL /NDL >> %R% 2>&1
if errorlevel 8 (echo ERROR: read-back failed ^(robocopy !errorlevel!^) >> %R% & goto :fin)
echo RESULT boot 2: DONE - read back to %STK%\klimt_verify2. Now check on the PC and in Android. >> %R%
goto :fin
:has
set HIT=0
for /f "usebackq delims=" %%l in ("%~1") do (set "L=%%l" & if not "!L:%~2=!"=="!L!" set HIT=1)
goto :eof
:usbassign
(echo select disk %1& echo detail disk& echo exit) > %OUT%\u.txt
diskpart /s %OUT%\u.txt > %OUT%\u_out.txt 2>&1
call :has %OUT%\u_out.txt "HN8T171EJKX151"
if !HIT!==1 goto :eof
call :has %OUT%\u_out.txt "USB"
if !HIT!==0 goto :eof
(echo select disk %1& echo select partition 1& echo assign noerr& echo exit) > %OUT%\ua.txt
diskpart /s %OUT%\ua.txt >> %OUT%\usb_assign_out.txt 2>&1
goto :eof
:evidence
reg query HKLM\SYSTEM\CurrentControlSet\Services\partmgr /s > %OUT%\pe_reg.txt 2>&1
reg query HKLM\SYSTEM\CurrentControlSet\Services\mountmgr >> %OUT%\pe_reg.txt 2>&1
reg query HKLM\SYSTEM\CurrentControlSet\Enum\SCSI /s >> %OUT%\pe_reg.txt 2>&1
if exist %SystemRoot%\System32\wevtutil.exe (wevtutil qe System /c:300 /rd:true /f:text > %OUT%\pe_events.txt 2>&1) else (echo wevtutil.exe not in this image > %OUT%\pe_events.txt)
goto :eof
:probe
(echo select disk %1& echo detail disk& echo exit) > %OUT%\p.txt
diskpart /s %OUT%\p.txt > %OUT%\p_out.txt 2>&1
call :has %OUT%\p_out.txt "HN8T171EJKX151"
if !HIT!==1 (set UD=%1& set /a UDN+=1 >nul)
goto :eof
:pprobe
(echo select disk !UD!& echo select partition %1& echo detail partition& echo exit) > %OUT%\pp.txt
diskpart /s %OUT%\pp.txt > %OUT%\pp_out.txt 2>&1
call :has %OUT%\pp_out.txt "160858898432"
set H1=!HIT!
call :has %OUT%\pp_out.txt "c12a7328-f81f-11d2-ba4b-00a0c93ec93b"
if !H1!!HIT!==11 (set EP=%1& set /a EPN+=1 >nul & type %OUT%\pp_out.txt >> %R%)
goto :eof
:remount
if !DAT!==1 (klimt_dattr flush S: >> %OUT%\pe_flush.txt 2>&1)
(echo select disk !UD!& echo select partition !EP!& echo remove letter=S noerr& echo exit) > %OUT%\rm.txt
diskpart /s %OUT%\rm.txt >> %OUT%\rm_out.txt 2>&1
ping -n 3 127.0.0.1 >nul
diskpart /s %OUT%\as.txt >> %OUT%\rm_out.txt 2>&1
call :volon
ping -n 3 127.0.0.1 >nul
goto :eof
:volon
if !DAT!==1 (klimt_dattr online S: >> %OUT%\pe_online.txt 2>&1) else (echo klimt_dattr missing - cannot online S: >> %OUT%\pe_online.txt)
goto :eof
:fin
if defined EP if !DAT!==1 if exist S:\ (klimt_dattr flush S: >> %OUT%\pe_flush.txt 2>&1)
if exist %OUT%\pe_flush.txt (for /f "delims=" %%l in (%OUT%\pe_flush.txt) do (set "L=%%l" & if not "!L:RESULT=!"=="!L!" echo   flush: %%l >> %R%))
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs\Parameters\Device > %OUT%\pe_diag.txt 2>&1
(echo list disk& echo exit) > %OUT%\dp.txt
diskpart /s %OUT%\dp.txt > %OUT%\pe_disks.txt 2>&1
for /f "tokens=1,3" %%a in (%OUT%\pe_diag.txt) do for %%k in (KufsVersion TargetFailures GuidOk VpdCount VpdAdded VpdSynth VpdDev0 VpdDev1 Vpd0 Vpd1 Vpd2 Vpd3 Vpd4 Vpd5 Vpd6 Vpd7 MsCount MsSynth FenceOk GptCheck FenceAllowed FenceDenied FirstDenied FirstDeniedLba OpDenied FirstOpDenied BounceOut BounceIn OcsErrors ScsiErrors Resets ErrIrqs) do if /i "%%a"=="%%k" echo   %%a = %%b >> %R%
type %R%
if defined STK (copy /y %OUT%\pe_*.txt %STK%\ >nul & copy /y %OUT%\*_out.txt %STK%\ >nul & echo ===== results saved to %STK%\ =====)
echo Done. Photograph this screen. Shutting down in 60 s with wpeutil shutdown ^(flushes every disk^) - do NOT hold the power key.
ping -n 61 127.0.0.1 >nul
if exist %SystemRoot%\System32\wpeutil.exe (wpeutil shutdown) else (echo wpeutil.exe missing - now hold the power key)
'@
        $espTest = $espTest.Replace('@SANPOLICY@', [string]$SanPolicy)
        $install = @'
@echo off
setlocal enabledelayedexpansion
wpeinit
set OUT=X:\klimt
mkdir %OUT% 2>nul
for %%n in (0 1 2 3 4 5) do call :usbassign %%n
set STK=
for %%d in (C D E F G H I J K L M N O P Q R T U V Y Z) do if exist %%d:\klimt_pe.tag set STK=%%d:
set R=%OUT%\pe_install.txt
set EP=
echo ===== klimt WinPE Windows INSTALL (PE builder v0.20) ===== > %R%
if not defined STK (echo ERROR: the klimt stick ^(klimt_pe.tag^) was not found >> %R% & goto :fin)
echo stick %STK% >> %R%
set BAD=0
for %%t in (diskpart.exe reg.exe pnputil.exe PING.EXE dism.exe bcdboot.exe bcdedit.exe klimt_dattr.exe) do if not exist "%SystemRoot%\System32\%%t" (echo ERROR: tool missing: %%t >> %R% & set BAD=1)
if !BAD!==1 goto :fin
set IMG=
if exist %STK%\klimt_install\install.wim set IMG=/ImageFile:%STK%\klimt_install\install.wim
if exist %STK%\klimt_install\install.swm set IMG=/ImageFile:%STK%\klimt_install\install.swm /SWMFile:%STK%\klimt_install\install*.swm
if not defined IMG (echo ERROR: no install image in %STK%\klimt_install >> %R% & goto :fin)
echo image: !IMG! >> %R%
pnputil /enum-devices /deviceid "ACPI\KLMT0003" /drivers > %OUT%\pe_dev.txt 2>&1
call :has %OUT%\pe_dev.txt "klimtufs.inf"
if !HIT!==0 (echo ERROR: KlimtUfs is not the active driver >> %R% & goto :fin)
ping -n 6 127.0.0.1 >nul
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs\Parameters\Device > %OUT%\pe_diag_before.txt 2>&1
set FO=
for /f "tokens=1,3" %%a in (%OUT%\pe_diag_before.txt) do if /i "%%a"=="FenceOk" set FO=%%b
if not "!FO!"=="0x1" (echo ERROR: write fence is not open ^(FenceOk=!FO!^) - nothing done >> %R% & goto :fin)
(echo automount disable& echo exit) > %OUT%\am.txt
diskpart /s %OUT%\am.txt > %OUT%\am_out.txt 2>&1
set UD=
set UDN=0
for %%n in (0 1 2 3 4 5) do call :probe %%n
if not !UDN!==1 (echo ERROR: found !UDN! SKhynix UFS disks, need exactly 1 >> %R% & goto :fin)
echo UFS disk = !UD! >> %R%
echo ----- protected regions BEFORE ^(must equal the Android values^) ----- >> %R%
klimt_dattr regions !UD! %OUT%\pe_reg_before.txt >> %R% 2>&1
if errorlevel 1 (echo ERROR: the UFS is not in the state Android last saw - nothing done >> %R% & goto :fin)
set EP=
set EPN=0
for /l %%p in (95,1,100) do call :pprobe %%p 160858898432 c12a7328-f81f-11d2-ba4b-00a0c93ec93b E
if not !EPN!==1 (echo ERROR: found !EPN! klimt_esp partitions, need exactly 1 >> %R% & set EP=& goto :fin)
set WP=
set EPN=0
for /l %%p in (95,1,100) do call :pprobe %%p 161412546560 ebd0a0a2-b9e5-4433-87c0-68b6b72699c7 W
if not !EPN!==1 (echo ERROR: found !EPN! klimt_win partitions, need exactly 1 >> %R% & set EP=& goto :fin)
echo klimt_esp = partition !EP!, klimt_win = partition !WP! of disk !UD! >> %R%
if not exist %STK%\klimt_allow_install.tag (echo ERROR: klimt_allow_install.tag is gone - this stick already installed once. Rebuild the stick to install again. >> %R% & set EP=& goto :fin)
del /f /q %STK%\klimt_allow_install.tag
if exist %STK%\klimt_allow_install.tag (echo ERROR: cannot delete klimt_allow_install.tag >> %R% & set EP=& goto :fin)
echo ----- format klimt_esp FAT32 + klimt_win NTFS ----- >> %R%
call :letters
(echo select disk !UD!& echo select partition !EP!& echo format fs=fat32 quick label=SYSTEM& echo assign letter=S noerr& echo exit) > %OUT%\fs.txt
diskpart /s %OUT%\fs.txt > %OUT%\fs_out.txt 2>&1
type %OUT%\fs_out.txt >> %R%
(echo select disk !UD!& echo select partition !WP!& echo format fs=ntfs quick label=Windows& echo assign letter=W noerr& echo exit) > %OUT%\fw.txt
diskpart /s %OUT%\fw.txt > %OUT%\fw_out.txt 2>&1
type %OUT%\fw_out.txt >> %R%
call :volon
if not exist S:\ (echo ERROR: S: ^(klimt_esp^) not usable after format >> %R% & goto :fin)
if not exist W:\ (echo ERROR: W: ^(klimt_win^) not usable after format >> %R% & goto :fin)
echo ----- dism apply ^(this takes a while^) ----- >> %R%
echo applying Windows to W: - this takes 10-30 minutes, do not touch the phone ...
mkdir %OUT%\scratch 2>nul
dism /English /Apply-Image !IMG! /Index:1 /ApplyDir:W:\ /Verify /ScratchDir:%OUT%\scratch > %OUT%\pe_dism.txt 2>&1
set DE=!errorlevel!
type %OUT%\pe_dism.txt >> %R%
echo dism exit code !DE! >> %R%
if not "!DE!"=="0" (echo ERROR: dism apply failed >> %R% & goto :fin)
if not exist W:\Windows\System32\ntoskrnl.exe (echo ERROR: no W:\Windows\System32\ntoskrnl.exe after apply >> %R% & goto :fin)
echo ----- drivers + offline registry of the applied Windows ----- >> %R%
dism /English /Image:W:\ /Add-Driver /Driver:%STK%\klimt_install\drivers\klimtufs\KlimtUfs.inf /ForceUnsigned /ScratchDir:%OUT%\scratch > %OUT%\pe_adddrv.txt 2>&1
set AE=!errorlevel!
if not "!AE!"=="0" if exist W:\Windows\System32\Dism.exe (
  echo PE dism add-driver returned !AE! - retrying with the image's own W:\Windows\System32\Dism.exe >> %OUT%\pe_adddrv.txt
  W:\Windows\System32\Dism.exe /English /Image:W:\ /Add-Driver /Driver:%STK%\klimt_install\drivers\klimtufs\KlimtUfs.inf /ForceUnsigned /ScratchDir:%OUT%\scratch >> %OUT%\pe_adddrv.txt 2>&1
  set AE=!errorlevel!
)
for /d %%d in (%STK%\klimt_install\drivers\extra*) do (dism /English /Image:W:\ /Add-Driver /Driver:%%d /Recurse /ForceUnsigned /ScratchDir:%OUT%\scratch >> %OUT%\pe_adddrv.txt 2>&1 & if errorlevel 1 echo WARNING: extra driver folder %%d failed >> %R%)
type %OUT%\pe_adddrv.txt >> %R%
if not "!AE!"=="0" (echo ERROR: dism add-driver KlimtUfs failed ^(!AE!^) >> %R% & goto :fin)
if not exist W:\Windows\System32\drivers\KlimtUfs.sys (echo ERROR: KlimtUfs.sys is not in W:\Windows\System32\drivers after add-driver >> %R% & goto :fin)
set KH=
for /f "tokens=1" %%h in ('klimt_dattr sha W:\Windows\System32\drivers\KlimtUfs.sys') do set KH=%%h
set KE=
set /p KE=<%STK%\klimt_install\drivers\klimtufs.sha256
echo KlimtUfs.sys in Windows !KH! / package !KE! >> %R%
if /i not "!KH!"=="!KE!" (echo ERROR: W:\Windows\System32\drivers\KlimtUfs.sys differs from the package >> %R% & goto :fin)
reg load HKLM\KIN W:\Windows\System32\config\SYSTEM > %OUT%\pe_hive.txt 2>&1
if errorlevel 1 (type %OUT%\pe_hive.txt >> %R% & echo ERROR: cannot load W:\Windows\System32\config\SYSTEM >> %R% & goto :fin)
set KS=
for /f "tokens=3" %%a in ('reg query HKLM\KIN\ControlSet001\Services\KlimtUfs /v Start 2^>nul') do set KS=%%a
reg add HKLM\KIN\ControlSet001\Services\mountmgr /v NoAutoMount /t REG_DWORD /d 1 /f >> %OUT%\pe_hive.txt 2>&1
set H1=!errorlevel!
reg add HKLM\KIN\ControlSet001\Control\BitLocker /v PreventDeviceEncryption /t REG_DWORD /d 1 /f >> %OUT%\pe_hive.txt 2>&1
set H2=!errorlevel!
reg query HKLM\KIN\ControlSet001\Services\KlimtUfs /s >> %OUT%\pe_hive.txt 2>&1
reg query HKLM\KIN\ControlSet001\Services\mountmgr /v NoAutoMount >> %OUT%\pe_hive.txt 2>&1
reg unload HKLM\KIN >> %OUT%\pe_hive.txt 2>&1
type %OUT%\pe_hive.txt >> %R%
if not "!KS!"=="0x0" (echo ERROR: Services\KlimtUfs Start is "!KS!", must be 0x0 ^(boot start^) >> %R% & goto :fin)
if not "!H1!!H2!"=="00" (echo ERROR: could not set NoAutoMount / PreventDeviceEncryption >> %R% & goto :fin)
echo OK: KlimtUfs boot start, NoAutoMount=1, PreventDeviceEncryption=1 >> %R%
echo ----- bcdboot + testsigning ----- >> %R%
bcdboot W:\Windows /s S: /f UEFI > %OUT%\pe_bcdboot.txt 2>&1
set BE=!errorlevel!
type %OUT%\pe_bcdboot.txt >> %R%
if not "!BE!"=="0" echo WARNING: bcdboot returned !BE! ^(firmware boot entries are optional^) - checking the files it must have written >> %R%
if not exist S:\EFI\Microsoft\Boot\BCD (echo ERROR: no S:\EFI\Microsoft\Boot\BCD >> %R% & goto :fin)
if not exist S:\EFI\Boot\bootaa64.efi (echo ERROR: no S:\EFI\Boot\bootaa64.efi >> %R% & goto :fin)
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on > %OUT%\pe_bcd.txt 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} recoveryenabled no >> %OUT%\pe_bcd.txt 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /enum all >> %OUT%\pe_bcd.txt 2>&1
type %OUT%\pe_bcd.txt >> %R%
set TS=
for /f "tokens=1,2" %%a in (%OUT%\pe_bcd.txt) do if /i "%%a"=="testsigning" set TS=%%b
if /i not "!TS!"=="Yes" (echo ERROR: testsigning is not Yes in the new BCD >> %R% & goto :fin)
echo ----- read-back check: hash, flush + real dismount, remount from the UFS, hash again ----- >> %R%
call :shalist %OUT%\pe_sha1.txt
call :remount
call :shalist %OUT%\pe_sha2.txt
type %OUT%\pe_sha2.txt >> %R%
klimt_dattr cmpfile %OUT%\pe_sha1.txt %OUT%\pe_sha2.txt >> %R% 2>&1
if errorlevel 1 (echo ERROR: files read back from the UFS differ from what was written >> %R% & goto :fin)
echo ----- protected regions AFTER ----- >> %R%
klimt_dattr regions !UD! %OUT%\pe_reg_after.txt >> %R% 2>&1
klimt_dattr cmpfile %OUT%\pe_reg_before.txt %OUT%\pe_reg_after.txt >> %R% 2>&1
if errorlevel 1 (echo ERROR: a protected region changed >> %R% & goto :fin)
echo RESULT INSTALL: DONE - Windows on klimt_win, boot files on klimt_esp, read back from the UFS OK, protected regions unchanged. >> %R%
goto :fin
:shalist
if exist %1 del /f /q %1
for %%f in (W:\Windows\System32\ntoskrnl.exe W:\Windows\System32\hal.dll W:\Windows\System32\winload.efi W:\Windows\System32\ci.dll W:\Windows\System32\drivers\KlimtUfs.sys W:\Windows\System32\drivers\storport.sys W:\Windows\System32\drivers\disk.sys W:\Windows\System32\config\SYSTEM W:\Windows\System32\config\SOFTWARE S:\EFI\Microsoft\Boot\bootmgfw.efi S:\EFI\Microsoft\Boot\BCD S:\EFI\Boot\bootaa64.efi) do klimt_dattr sha %%f >> %1 2>&1
goto :eof
:letters
(echo select disk !UD!& echo select partition !EP!& echo assign letter=S noerr& echo select partition !WP!& echo assign letter=W noerr& echo exit) > %OUT%\as.txt
diskpart /s %OUT%\as.txt >> %OUT%\as_out.txt 2>&1
call :volon
goto :eof
:volon
klimt_dattr online S: >> %OUT%\pe_online.txt 2>&1
klimt_dattr online W: >> %OUT%\pe_online.txt 2>&1
goto :eof
:remount
klimt_dattr flush W: >> %OUT%\pe_flush.txt 2>&1
klimt_dattr flush S: >> %OUT%\pe_flush.txt 2>&1
(echo select disk !UD!& echo select partition !EP!& echo remove letter=S noerr& echo select partition !WP!& echo remove letter=W noerr& echo exit) > %OUT%\rm.txt
diskpart /s %OUT%\rm.txt >> %OUT%\rm_out.txt 2>&1
ping -n 3 127.0.0.1 >nul
call :letters
ping -n 3 127.0.0.1 >nul
goto :eof
:has
set HIT=0
for /f "usebackq delims=" %%l in ("%~1") do (set "L=%%l" & if not "!L:%~2=!"=="!L!" set HIT=1)
goto :eof
:usbassign
(echo select disk %1& echo detail disk& echo exit) > %OUT%\u.txt
diskpart /s %OUT%\u.txt > %OUT%\u_out.txt 2>&1
call :has %OUT%\u_out.txt "HN8T171EJKX151"
if !HIT!==1 goto :eof
call :has %OUT%\u_out.txt "USB"
if !HIT!==0 goto :eof
(echo select disk %1& echo select partition 1& echo assign noerr& echo exit) > %OUT%\ua.txt
diskpart /s %OUT%\ua.txt >> %OUT%\usb_assign_out.txt 2>&1
goto :eof
:probe
(echo select disk %1& echo detail disk& echo exit) > %OUT%\p.txt
diskpart /s %OUT%\p.txt > %OUT%\p_out.txt 2>&1
call :has %OUT%\p_out.txt "HN8T171EJKX151"
if !HIT!==1 (set UD=%1& set /a UDN+=1 >nul)
goto :eof
:pprobe
(echo select disk !UD!& echo select partition %1& echo detail partition& echo exit) > %OUT%\pp.txt
diskpart /s %OUT%\pp.txt > %OUT%\pp_out.txt 2>&1
call :has %OUT%\pp_out.txt "%2"
set H1=!HIT!
call :has %OUT%\pp_out.txt "%3"
if not !H1!!HIT!==11 goto :eof
if "%4"=="E" (set EP=%1) else (set WP=%1)
set /a EPN+=1 >nul
type %OUT%\pp_out.txt >> %R%
goto :eof
:fin
if defined EP (
  if exist W:\ klimt_dattr flush W: >> %OUT%\pe_flush.txt 2>&1
  if exist S:\ klimt_dattr flush S: >> %OUT%\pe_flush.txt 2>&1
)
if exist %OUT%\pe_flush.txt (for /f "delims=" %%l in (%OUT%\pe_flush.txt) do (set "L=%%l" & if not "!L:RESULT=!"=="!L!" echo   flush: %%l >> %R%))
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs\Parameters\Device > %OUT%\pe_diag.txt 2>&1
for /f "tokens=1,3" %%a in (%OUT%\pe_diag.txt) do for %%k in (KufsVersion FenceOk GptCheck FenceAllowed FenceDenied FirstDenied FirstDeniedLba OpDenied FirstOpDenied BounceOut BounceIn OcsErrors ScsiErrors Resets ErrIrqs) do if /i "%%a"=="%%k" echo   %%a = %%b >> %R%
type %R%
if defined STK (copy /y %OUT%\pe_*.txt %STK%\ >nul & copy /y %OUT%\*_out.txt %STK%\ >nul & echo ===== results saved to %STK%\ =====)
echo Done. Photograph this screen. Shutting down in 60 s with wpeutil shutdown ^(flushes every disk^) - do NOT hold the power key.
ping -n 61 127.0.0.1 >nul
if exist %SystemRoot%\System32\wpeutil.exe (wpeutil shutdown) else (echo wpeutil.exe missing - now hold the power key)
'@
        $fix = @'
@echo off
setlocal enabledelayedexpansion
wpeinit
set OUT=X:\klimt
mkdir %OUT% 2>nul
for %%n in (0 1 2 3 4 5) do call :usbassign %%n
set STK=
for %%d in (C D E F G H I J K L M N O P Q R T U V Y Z) do if exist %%d:\klimt_pe.tag set STK=%%d:
set R=%OUT%\pe_fix.txt
set EP=
echo ===== klimt WinPE FIX of the installed Windows (PE builder v0.31) ===== > %R%
if not defined STK (echo ERROR: the klimt stick ^(klimt_pe.tag^) was not found >> %R% & goto :fin)
echo stick %STK% >> %R%
set BAD=0
for %%t in (diskpart.exe reg.exe pnputil.exe PING.EXE dism.exe bcdboot.exe bcdedit.exe klimt_dattr.exe) do if not exist "%SystemRoot%\System32\%%t" (echo ERROR: tool missing: %%t >> %R% & set BAD=1)
if !BAD!==1 goto :fin
set IMG=
if exist %STK%\klimt_install\install.wim set IMG=/ImageFile:%STK%\klimt_install\install.wim
if exist %STK%\klimt_install\install.swm set IMG=/ImageFile:%STK%\klimt_install\install.swm /SWMFile:%STK%\klimt_install\install*.swm
pnputil /enum-devices /deviceid "ACPI\KLMT0003" /drivers > %OUT%\pe_dev.txt 2>&1
call :has %OUT%\pe_dev.txt "klimtufs.inf"
if !HIT!==0 (echo ERROR: KlimtUfs is not the active driver >> %R% & goto :fin)
ping -n 6 127.0.0.1 >nul
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs\Parameters\Device > %OUT%\pe_diag_before.txt 2>&1
set FO=
for /f "tokens=1,3" %%a in (%OUT%\pe_diag_before.txt) do if /i "%%a"=="FenceOk" set FO=%%b
if not "!FO!"=="0x1" (echo ERROR: write fence is not open ^(FenceOk=!FO!^) - nothing done >> %R% & goto :fin)
(echo automount disable& echo exit) > %OUT%\am.txt
diskpart /s %OUT%\am.txt > %OUT%\am_out.txt 2>&1
set UD=
set UDN=0
for %%n in (0 1 2 3 4 5) do call :probe %%n
if not !UDN!==1 (echo ERROR: found !UDN! SKhynix UFS disks, need exactly 1 >> %R% & goto :fin)
echo UFS disk = !UD! >> %R%
echo ----- protected regions BEFORE ^(must equal the Android values^) ----- >> %R%
klimt_dattr regions !UD! %OUT%\pe_reg_before.txt >> %R% 2>&1
if errorlevel 1 (echo ERROR: the UFS is not in the state Android last saw - nothing done >> %R% & goto :fin)
set EP=
set EPN=0
for /l %%p in (95,1,100) do call :pprobe %%p 160858898432 c12a7328-f81f-11d2-ba4b-00a0c93ec93b E
if not !EPN!==1 (echo ERROR: found !EPN! klimt_esp partitions, need exactly 1 >> %R% & set EP=& goto :fin)
set WP=
set EPN=0
for /l %%p in (95,1,100) do call :pprobe %%p 161412546560 ebd0a0a2-b9e5-4433-87c0-68b6b72699c7 W
if not !EPN!==1 (echo ERROR: found !EPN! klimt_win partitions, need exactly 1 >> %R% & set EP=& goto :fin)
echo klimt_esp = partition !EP!, klimt_win = partition !WP! of disk !UD! >> %R%
echo klimt_esp = S:, klimt_win = W: >> %R%
call :letters
if not exist W:\Windows\System32\ntoskrnl.exe (echo ERROR: no Windows on W: - nothing to fix >> %R% & goto :fin)
if not exist S:\EFI\Microsoft\Boot\BCD (echo ERROR: no S:\EFI\Microsoft\Boot\BCD - nothing to fix >> %R% & goto :fin)
echo ----- evidence from the installed Windows ^(before changes^) ----- >> %R%
dir W:\Windows\bootstat.dat W:\Windows\ntbtlog.txt W:\Windows\MEMORY.DMP W:\Windows\Minidump >> %R% 2>&1
if exist W:\Windows\INF\setupapi.offline.log copy /y W:\Windows\INF\setupapi.offline.log %OUT%\pe_setupapi_offline.txt >nul
if exist W:\Windows\ntbtlog.txt copy /y W:\Windows\ntbtlog.txt %OUT%\pe_ntbtlog_old.txt >nul
echo ----- last boot ntbtlog: Klimt drivers ----- >> %R%
if exist W:\Windows\ntbtlog.txt (for /f "delims=" %%l in ('type W:\Windows\ntbtlog.txt') do (set "L=%%l" & if not "!L:Klimt=!"=="!L!" echo   %%l >> %R%))
if exist W:\Windows\System32\winevt\Logs\System.evtx copy /y W:\Windows\System32\winevt\Logs\System.evtx %STK%\pe_system.evtx >nul
if exist %STK%\pe_system.evtx (echo System.evtx copied to the stick as pe_system.evtx >> %R%) else (echo note: System.evtx not copied >> %R%)
reg load HKLM\KIN W:\Windows\System32\config\SYSTEM > %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (type %OUT%\pe_fixhive.txt >> %R% & echo ERROR: cannot load W:\Windows\System32\config\SYSTEM >> %R% & goto :fin)
(echo ===== Select& reg query HKLM\KIN\Select& echo ===== DriverDatabase DeviceIds ACPI KLMT0003& reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\KLMT0003 /s& echo ===== DriverDatabase DriverInfFiles& reg query HKLM\KIN\DriverDatabase\DriverInfFiles /s /f klimtufs& echo ===== Services KlimtUfs& reg query HKLM\KIN\ControlSet001\Services\KlimtUfs /s& echo ===== Enum ACPI KLMT0003& reg query HKLM\KIN\ControlSet001\Enum\ACPI\KLMT0003 /s& echo ===== mountmgr& reg query HKLM\KIN\ControlSet001\Services\mountmgr& echo ===== partmgr& reg query HKLM\KIN\ControlSet001\Services\partmgr /s& echo ===== MountedDevices& reg query HKLM\KIN\MountedDevices& echo ===== storport boot drivers& reg query HKLM\KIN\ControlSet001\Services\storport /v Start& reg query HKLM\KIN\ControlSet001\Services\disk /v Start& reg query HKLM\KIN\ControlSet001\Services\partmgr /v Start& reg query HKLM\KIN\ControlSet001\Services\volmgr /v Start& reg query HKLM\KIN\ControlSet001\Services\Ntfs /v Start& reg query HKLM\KIN\ControlSet001\Services\acpi /v Start) >> %OUT%\pe_fixhive.txt 2>&1
(echo ===== DeviceIds ACPI CC_010901& reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\CC_010901& echo ===== DeviceIds CC_010901& reg query HKLM\KIN\DriverDatabase\DeviceIds\CC_010901& echo ===== Class 0000& reg query "HKLM\KIN\ControlSet001\Control\Class\{4d36e97b-e325-11ce-bfc1-08002be10318}\0000"& echo ===== Enum ACPI KLMT0001 touch& reg query HKLM\KIN\ControlSet001\Enum\ACPI\KLMT0001 /s& echo ===== Services KlimtTouch& reg query HKLM\KIN\ControlSet001\Services\KlimtTouch /s) >> %OUT%\pe_fixhive.txt 2>&1
(echo ===== Services KlimtUsbC ^(diagnostics of the last Windows boot^)& reg query HKLM\KIN\ControlSet001\Services\KlimtUsbC /s) >> %OUT%\pe_fixhive.txt 2>&1
(echo ===== Services KlimtCpuFreq ^(diagnostics of the last Windows boot^)& reg query HKLM\KIN\ControlSet001\Services\KlimtCpuFreq /s) >> %OUT%\pe_fixhive.txt 2>&1
(echo ===== Services KlimtXhci ^(diagnostics of the last Windows boot^)& reg query HKLM\KIN\ControlSet001\Services\KlimtXhci /s) >> %OUT%\pe_fixhive.txt 2>&1
(echo ===== Enum USB ^(root hubs and devices of the last Windows boot, with properties^)& reg query HKLM\KIN\ControlSet001\Enum\USB /s& echo ===== Autologger KlimtUsbTrace& reg query HKLM\KIN\ControlSet001\Control\WMI\Autologger\KlimtUsbTrace /s) > %OUT%\pe_xusbenum.txt 2>&1
if exist %STK%\pe_usbtrace.etl del /f /q %STK%\pe_usbtrace.etl >nul 2>&1
if exist W:\Windows\System32\LogFiles\WMI\KlimtUsbTrace.etl copy /y W:\Windows\System32\LogFiles\WMI\KlimtUsbTrace.etl %STK%\pe_usbtrace.etl >nul
if exist %STK%\pe_usbtrace.etl (echo USB boot trace copied to the stick as pe_usbtrace.etl >> %R%) else (echo note: no USB boot trace KlimtUsbTrace.etl yet >> %R%)
if not exist %STK%\pe_bin md %STK%\pe_bin >nul 2>&1
for %%f in (usbhub3.sys ucx01000.sys usbxhci.sys) do if exist W:\Windows\System32\drivers\%%f copy /y W:\Windows\System32\drivers\%%f %STK%\pe_bin\%%f >nul
(echo ===== Enum ACPI PNP0D10 USB controller& reg query HKLM\KIN\ControlSet001\Enum\ACPI\PNP0D10 /s& echo ===== DeviceIds ACPI PNP0D10& reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\PNP0D10& echo ===== DeviceIds star PNP0D10& reg query "HKLM\KIN\DriverDatabase\DeviceIds\*PNP0D10"& echo ===== DeviceIds ACPI CC_0C0330& reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\CC_0C0330& echo ===== DeviceIds CC_0C0330& reg query HKLM\KIN\DriverDatabase\DeviceIds\CC_0C0330& echo ===== Services USBXHCI Start& reg query HKLM\KIN\ControlSet001\Services\USBXHCI /v Start) >> %OUT%\pe_fixhive.txt 2>&1
echo ----- changes ----- >> %OUT%\pe_fixhive.txt
reg add HKLM\KIN\ControlSet001\Services\mountmgr /v NoAutoMount /t REG_DWORD /d 0 /f >> %OUT%\pe_fixhive.txt 2>&1
set H1=!errorlevel!
reg add HKLM\KIN\ControlSet001\Services\partmgr\Parameters /v SanPolicy /t REG_DWORD /d 1 /f >> %OUT%\pe_fixhive.txt 2>&1
set H2=!errorlevel!
reg add HKLM\KIN\ControlSet001\Services\KlimtUfs /v Start /t REG_DWORD /d 0 /f >> %OUT%\pe_fixhive.txt 2>&1
set H3=!errorlevel!
reg delete HKLM\KIN\DriverDatabase\DeviceIds\ACPI\CC_010901 /v storufs.inf /f >> %OUT%\pe_fixhive.txt 2>&1
reg delete HKLM\KIN\DriverDatabase\DeviceIds\CC_010901 /v storufs.inf /f >> %OUT%\pe_fixhive.txt 2>&1
set SV=
for /f "tokens=3" %%a in ('reg query HKLM\KIN\ControlSet001\Enum\ACPI\KLMT0003\0 /v Service 2^>nul') do set SV=%%a
echo KLMT0003 device node service: "!SV!" >> %OUT%\pe_fixhive.txt
if /i "!SV!"=="storufs" reg delete HKLM\KIN\ControlSet001\Enum\ACPI\KLMT0003 /f >> %OUT%\pe_fixhive.txt 2>&1
echo ===== after >> %OUT%\pe_fixhive.txt
set SU=0
reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\CC_010901 /v storufs.inf >> %OUT%\pe_fixhive.txt 2>&1
if not errorlevel 1 set SU=1
reg query HKLM\KIN\DriverDatabase\DeviceIds\CC_010901 /v storufs.inf >> %OUT%\pe_fixhive.txt 2>&1
if not errorlevel 1 set SU=1
set EN=0
set SV2=
for /f "tokens=3" %%a in ('reg query HKLM\KIN\ControlSet001\Enum\ACPI\KLMT0003\0 /v Service 2^>nul') do set SV2=%%a
if /i "!SV2!"=="storufs" set EN=1
reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\KLMT0003 >> %OUT%\pe_fixhive.txt 2>&1
reg query HKLM\KIN\ControlSet001\Services\mountmgr /v NoAutoMount >> %OUT%\pe_fixhive.txt 2>&1
reg query HKLM\KIN\ControlSet001\Services\partmgr\Parameters /v SanPolicy >> %OUT%\pe_fixhive.txt 2>&1
set UC=-
if exist %STK%\klimt_fix\usbc\KlimtUsbC.sys call :usbcinstall
if exist %STK%\klimt_fix\klimt_usbc_remove.tag call :usbcremove
set CF=-
if exist %STK%\klimt_fix\cpufreq\KlimtCpuFreq.sys call :cpufreqinstall
if exist %STK%\klimt_fix\klimt_cpufreq_remove.tag call :cpufreqremove
set HD=-
set NM=0
if exist %STK%\klimt_fix\klimt_hide.tag call :hideletters
set XH=-
if exist %STK%\klimt_fix\xhci\KlimtXhci.inf call :xhcibackup
if exist %STK%\klimt_fix\klimt_xhci_restore.tag call :xhcirestore
reg unload HKLM\KIN >> %OUT%\pe_fixhive.txt 2>&1
echo ===== certificate into the installed Windows ^(SOFTWARE hive^) >> %OUT%\pe_fixhive.txt
set CT=
if exist %STK%\klimt_fix\klimt_cert_thumb.txt set /p CT=<%STK%\klimt_fix\klimt_cert_thumb.txt
set H4=1
set H5=1
if defined CT (
  reg load HKLM\KSW W:\Windows\System32\config\SOFTWARE >> %OUT%\pe_fixhive.txt 2>&1
  reg import %STK%\klimt_fix\klimt_cert.reg >> %OUT%\pe_fixhive.txt 2>&1
  reg query HKLM\KSW\Microsoft\SystemCertificates\ROOT\Certificates\!CT! /v Blob >nul 2>&1
  if not errorlevel 1 set H4=0
  reg query HKLM\KSW\Microsoft\SystemCertificates\TrustedPublisher\Certificates\!CT! /v Blob >nul 2>&1
  if not errorlevel 1 set H5=0
  reg unload HKLM\KSW >> %OUT%\pe_fixhive.txt 2>&1
)
echo certificate !CT!: ROOT ok=!H4! ^(0=yes^), TrustedPublisher ok=!H5! >> %OUT%\pe_fixhive.txt
type %OUT%\pe_fixhive.txt >> %R%
if not "!H1!!H2!!H3!"=="000" (echo ERROR: could not change the SYSTEM hive >> %R% & goto :fin)
if "!SU!"=="1" (echo ERROR: storufs.inf is still a candidate for ACPI\CC_010901 >> %R% & goto :fin)
if "!EN!"=="1" (echo ERROR: Enum\ACPI\KLMT0003 still points to storufs >> %R% & goto :fin)
if not "!H4!!H5!"=="00" (echo ERROR: the certificate is not in ROOT and TrustedPublisher of the installed Windows >> %R% & goto :fin)
echo KlimtUsbC: !UC!   drive letters: !HD! >> %R%
if "!UC:~0,5!"=="ERROR" (echo ERROR: KlimtUsbC service install failed >> %R% & goto :fin)
if "!HD:~0,5!"=="ERROR" (echo ERROR: hiding the drive letters failed >> %R% & goto :fin)
echo KlimtCpuFreq: !CF! >> %R%
if "!CF:~0,5!"=="ERROR" (echo ERROR: KlimtCpuFreq service install failed >> %R% & goto :fin)
set DN=0
set DF=0
mkdir %OUT%\scratch 2>nul
for /d %%d in (%STK%\klimt_fix\drivers\extra*) do (set /a DN+=1 >nul & dism /English /Image:W:\ /Add-Driver /Driver:%%d /Recurse /ForceUnsigned /ScratchDir:%OUT%\scratch >> %OUT%\pe_fixdrv.txt 2>&1 & if errorlevel 1 set /a DF+=1 >nul)
if not "!DN!"=="0" (type %OUT%\pe_fixdrv.txt >> %R% & echo extra driver folders: !DN!, failed: !DF! >> %R%)
if not "!DF!"=="0" (echo ERROR: dism add-driver failed for !DF! folder^(s^) >> %R% & goto :fin)
if exist %STK%\klimt_fix\xhci\KlimtXhci.inf call :xhciinstall
if exist %OUT%\pe_xhci.txt type %OUT%\pe_xhci.txt >> %R%
echo KlimtXhci: !XH! >> %R%
if "!XH:~0,5!"=="ERROR" (echo ERROR: KlimtXhci step failed >> %R% & goto :fin)
if exist W:\Windows\System32\drivers\KlimtTouch.sys (echo KlimtTouch.sys is in W:\Windows\System32\drivers >> %R%) else (echo note: no KlimtTouch.sys in W:\Windows\System32\drivers ^(touch package not given or not boot-copied^) >> %R%)
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} bootlog yes > %OUT%\pe_fixbcd.txt 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} sos yes >> %OUT%\pe_fixbcd.txt 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {bootmgr} timeout 3 >> %OUT%\pe_fixbcd.txt 2>&1
bcdedit /store S:\EFI\Microsoft\Boot\BCD /enum {default} >> %OUT%\pe_fixbcd.txt 2>&1
type %OUT%\pe_fixbcd.txt >> %R%
echo ----- flush, protected regions AFTER ----- >> %R%
call :remount
klimt_dattr regions !UD! %OUT%\pe_reg_after.txt >> %R% 2>&1
klimt_dattr cmpfile %OUT%\pe_reg_before.txt %OUT%\pe_reg_after.txt >> %R% 2>&1
if errorlevel 1 (echo ERROR: a protected region changed >> %R% & goto :fin)
echo RESULT FIX: DONE - storufs removed as candidate, KLMT0003 device node reset, test certificate trusted, NoAutoMount=!NM!, SanPolicy=1, BCD bootlog+sos on, KlimtUsbC !UC!, letters !HD!, KlimtXhci !XH!, KlimtCpuFreq !CF!. Boot Windows from the UFS again. >> %R%
goto :fin
:usbcinstall
set UM=2
if exist %STK%\klimt_fix\usbc\usbc_mode.txt set /p UM=<%STK%\klimt_fix\usbc\usbc_mode.txt
echo ===== KlimtUsbC install ^(Mode !UM!^) >> %OUT%\pe_fixhive.txt
copy /y %STK%\klimt_fix\usbc\KlimtUsbC.sys W:\Windows\System32\drivers\KlimtUsbC.sys >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "UC=ERROR copy" & exit /b 0)
klimt_dattr cmpfile %STK%\klimt_fix\usbc\KlimtUsbC.sys W:\Windows\System32\drivers\KlimtUsbC.sys >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "UC=ERROR compare" & exit /b 0)
set UE=0
reg add HKLM\KIN\ControlSet001\Services\KlimtUsbC /v Type /t REG_DWORD /d 1 /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set UE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtUsbC /v Start /t REG_DWORD /d 1 /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set UE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtUsbC /v ErrorControl /t REG_DWORD /d 0 /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set UE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtUsbC /v ImagePath /t REG_EXPAND_SZ /d System32\drivers\KlimtUsbC.sys /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set UE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtUsbC /v DisplayName /t REG_SZ /d "klimt Type-C OTG VBUS" /f >> %OUT%\pe_fixhive.txt 2>&1
reg add HKLM\KIN\ControlSet001\Services\KlimtUsbC\Parameters /v Mode /t REG_DWORD /d !UM! /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set UE=1
reg query HKLM\KIN\ControlSet001\Services\KlimtUsbC /v Start >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set UE=1
if "!UE!"=="1" (set "UC=ERROR registry" & exit /b 0)
set "UC=installed Start=1 Mode=!UM!"
exit /b 0
:cpufreqinstall
set CM=1
set CL=800
set CH=3730
if exist %STK%\klimt_fix\cpufreq\cpufreq_mode.txt set /p CM=<%STK%\klimt_fix\cpufreq\cpufreq_mode.txt
if exist %STK%\klimt_fix\cpufreq\cpufreq_min.txt set /p CL=<%STK%\klimt_fix\cpufreq\cpufreq_min.txt
if exist %STK%\klimt_fix\cpufreq\cpufreq_max.txt set /p CH=<%STK%\klimt_fix\cpufreq\cpufreq_max.txt
echo ===== KlimtCpuFreq install ^(Mode !CM! !CL!..!CH! MHz^) >> %OUT%\pe_fixhive.txt
copy /y %STK%\klimt_fix\cpufreq\KlimtCpuFreq.sys W:\Windows\System32\drivers\KlimtCpuFreq.sys >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "CF=ERROR copy" & exit /b 0)
klimt_dattr cmpfile %STK%\klimt_fix\cpufreq\KlimtCpuFreq.sys W:\Windows\System32\drivers\KlimtCpuFreq.sys >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "CF=ERROR compare" & exit /b 0)
set CE=0
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq /v Type /t REG_DWORD /d 1 /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set CE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq /v Start /t REG_DWORD /d 1 /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set CE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq /v ErrorControl /t REG_DWORD /d 0 /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set CE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq /v ImagePath /t REG_EXPAND_SZ /d System32\drivers\KlimtCpuFreq.sys /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set CE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq /v DisplayName /t REG_SZ /d "klimt X925 frequency governor" /f >> %OUT%\pe_fixhive.txt 2>&1
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq\Parameters /v Mode /t REG_DWORD /d !CM! /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set CE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq\Parameters /v MinMHz /t REG_DWORD /d !CL! /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set CE=1
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq\Parameters /v MaxMHz /t REG_DWORD /d !CH! /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set CE=1
reg query HKLM\KIN\ControlSet001\Services\KlimtCpuFreq /v Start >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set CE=1
if "!CE!"=="1" (set "CF=ERROR registry" & exit /b 0)
set "CF=installed Start=1 Mode=!CM! !CL!..!CH! MHz"
exit /b 0
:cpufreqremove
reg add HKLM\KIN\ControlSet001\Services\KlimtCpuFreq /v Start /t REG_DWORD /d 4 /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "CF=ERROR disable" & exit /b 0)
set "CF=disabled (Start=4)"
exit /b 0
:xhcibackup
set "XH=ERROR backup"
if not exist W:\Windows\klimt_xhci_bak mkdir W:\Windows\klimt_xhci_bak
if not exist W:\Windows\klimt_xhci_bak exit /b 0
call :xbk "ACPI\PNP0D10" acpi_pnp0d10
call :xbk "*PNP0D10" star_pnp0d10
call :xbk "ACPI\CC_0C0330" acpi_cc0c0330
call :xbk "CC_0C0330" cc0c0330
set "XH=backup ok"
exit /b 0
:xbk
if exist W:\Windows\klimt_xhci_bak\%2.reg (copy /y W:\Windows\klimt_xhci_bak\%2.reg %STK%\pe_xhci_bak_%2.reg >nul & exit /b 0)
reg query "HKLM\KIN\DriverDatabase\DeviceIds\%~1" >nul 2>&1
if errorlevel 1 (echo DeviceIds %~1 not present, no backup needed >> %OUT%\pe_fixhive.txt & exit /b 0)
reg export "HKLM\KIN\DriverDatabase\DeviceIds\%~1" W:\Windows\klimt_xhci_bak\%2.reg /y >> %OUT%\pe_fixhive.txt 2>&1
copy /y W:\Windows\klimt_xhci_bak\%2.reg %STK%\pe_xhci_bak_%2.reg >nul
echo DeviceIds %~1 exported to W:\Windows\klimt_xhci_bak\%2.reg >> %OUT%\pe_fixhive.txt
exit /b 0
:xrs
if not exist W:\Windows\klimt_xhci_bak\%2.reg exit /b 0
set /a XN+=1 >nul
reg delete "HKLM\KIN\DriverDatabase\DeviceIds\%~1" /f >> %OUT%\pe_fixhive.txt 2>&1
reg import W:\Windows\klimt_xhci_bak\%2.reg >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 set XE=1
exit /b 0
:xhcirestore
echo ===== KlimtXhci RESTORE ^(usbxhci back^) >> %OUT%\pe_fixhive.txt
set XN=0
set XE=0
call :xrs "ACPI\PNP0D10" acpi_pnp0d10
call :xrs "*PNP0D10" star_pnp0d10
call :xrs "ACPI\CC_0C0330" acpi_cc0c0330
call :xrs "CC_0C0330" cc0c0330
if "!XN!"=="0" (set "XH=ERROR restore: no backup in W:\Windows\klimt_xhci_bak - KlimtXhci was never installed by PE v0.26" & exit /b 0)
if "!XE!"=="1" (set "XH=ERROR restore: reg import failed" & exit /b 0)
reg delete HKLM\KIN\ControlSet001\Enum\ACPI\PNP0D10 /f >> %OUT%\pe_fixhive.txt 2>&1
reg query HKLM\KIN\ControlSet001\Services\KlimtXhci >nul 2>&1
if not errorlevel 1 reg add HKLM\KIN\ControlSet001\Services\KlimtXhci /v Start /t REG_DWORD /d 4 /f >> %OUT%\pe_fixhive.txt 2>&1
set XU=0
reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\PNP0D10 /v usbxhci.inf >> %OUT%\pe_fixhive.txt 2>&1
if not errorlevel 1 set XU=1
reg query "HKLM\KIN\DriverDatabase\DeviceIds\*PNP0D10" /v usbxhci.inf >> %OUT%\pe_fixhive.txt 2>&1
if not errorlevel 1 set XU=1
if "!XU!"=="0" (set "XH=ERROR restore: usbxhci.inf is still not a candidate after the import" & exit /b 0)
set "XH=restored: usbxhci back as candidate (!XN! key(s)), PNP0D10 node reset, KlimtXhci Start=4"
exit /b 0
:xhciinstall
set XM=2
set XO=-
if exist %STK%\klimt_fix\xhci\xhci_mode.txt set /p XM=<%STK%\klimt_fix\xhci\xhci_mode.txt
if not "!XH!"=="backup ok" (set "XH=ERROR no backup of the DeviceIds keys - nothing installed" & exit /b 0)
echo ===== KlimtXhci install ^(Mode !XM!^) > %OUT%\pe_xhci.txt
dism /English /Image:W:\ /Add-Driver /Driver:%STK%\klimt_fix\xhci\KlimtXhci.inf /ForceUnsigned /ScratchDir:%OUT%\scratch >> %OUT%\pe_xhci.txt 2>&1
if errorlevel 1 (set "XH=ERROR dism add-driver KlimtXhci.inf" & exit /b 0)
reg load HKLM\KIN W:\Windows\System32\config\SYSTEM >> %OUT%\pe_xhci.txt 2>&1
if errorlevel 1 (set "XH=ERROR reg load SYSTEM after dism" & exit /b 0)
reg delete HKLM\KIN\DriverDatabase\DeviceIds\ACPI\PNP0D10 /v usbxhci.inf /f >> %OUT%\pe_xhci.txt 2>&1
reg delete "HKLM\KIN\DriverDatabase\DeviceIds\*PNP0D10" /v usbxhci.inf /f >> %OUT%\pe_xhci.txt 2>&1
reg delete HKLM\KIN\DriverDatabase\DeviceIds\ACPI\CC_0C0330 /v usbxhci.inf /f >> %OUT%\pe_xhci.txt 2>&1
reg delete HKLM\KIN\DriverDatabase\DeviceIds\CC_0C0330 /v usbxhci.inf /f >> %OUT%\pe_xhci.txt 2>&1
echo ----- DeviceIds ACPI PNP0D10 after >> %OUT%\pe_xhci.txt
reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\PNP0D10 > %OUT%\pe_xids.txt 2>&1
type %OUT%\pe_xids.txt >> %OUT%\pe_xhci.txt
set XK=0
for /f "tokens=1" %%v in (%OUT%\pe_xids.txt) do call :xchk %%v
set XU=0
reg query HKLM\KIN\DriverDatabase\DeviceIds\ACPI\PNP0D10 /v usbxhci.inf >nul 2>&1
if not errorlevel 1 set XU=1
reg query "HKLM\KIN\DriverDatabase\DeviceIds\*PNP0D10" /v usbxhci.inf >nul 2>&1
if not errorlevel 1 set XU=1
reg query HKLM\KIN\ControlSet001\Enum\ACPI\PNP0D10 /s /v Service > %OUT%\pe_xenum.txt 2>&1
type %OUT%\pe_xenum.txt >> %OUT%\pe_xhci.txt
call :has %OUT%\pe_xenum.txt "KlimtXhci"
rem v0.28: always reset the node, so a newer KlimtXhci package (higher DriverVer) is installed at the next boot
set "XR=reset"
reg delete HKLM\KIN\ControlSet001\Enum\ACPI\PNP0D10 /f >> %OUT%\pe_xhci.txt 2>&1
set XP=0
reg add HKLM\KIN\ControlSet001\Services\KlimtXhci\Parameters /v Mode /t REG_DWORD /d !XM! /f >> %OUT%\pe_xhci.txt 2>&1
if errorlevel 1 set XP=1
set XS=0
if exist %STK%\klimt_fix\xhci\xhci_noss.txt set /p XS=<%STK%\klimt_fix\xhci\xhci_noss.txt
reg add HKLM\KIN\ControlSet001\Services\KlimtXhci\Parameters /v NoSsPort /t REG_DWORD /d !XS! /f >> %OUT%\pe_xhci.txt 2>&1
reg add HKLM\KIN\ControlSet001\Services\KlimtXhci\Parameters /v GuardRunning /t REG_DWORD /d 0 /f >> %OUT%\pe_xhci.txt 2>&1
reg add HKLM\KIN\ControlSet001\Services\KlimtXhci\Parameters /v GuardTrips /t REG_DWORD /d 0 /f >> %OUT%\pe_xhci.txt 2>&1
set XT=0
if exist %STK%\klimt_fix\xhci\xhci_trace.txt set /p XT=<%STK%\klimt_fix\xhci\xhci_trace.txt
set "AL=HKLM\KIN\ControlSet001\Control\WMI\Autologger\KlimtUsbTrace"
reg delete !AL! /f >> %OUT%\pe_xhci.txt 2>&1
if "!XT!"=="1" call :xhcitrace
reg query HKLM\KIN\ControlSet001\Services\KlimtXhci /v Start >nul 2>&1
if not errorlevel 1 reg add HKLM\KIN\ControlSet001\Services\KlimtXhci /v Start /t REG_DWORD /d 3 /f >> %OUT%\pe_xhci.txt 2>&1
reg unload HKLM\KIN >> %OUT%\pe_xhci.txt 2>&1
if "!XK!"=="0" (set "XH=ERROR klimtxhci.inf is not listed under DeviceIds\ACPI\PNP0D10 after dism" & exit /b 0)
if "!XU!"=="1" (set "XH=ERROR usbxhci.inf is still a candidate for PNP0D10" & exit /b 0)
if "!XP!"=="1" (set "XH=ERROR Services\KlimtXhci\Parameters" & exit /b 0)
set "XH=installed: candidate !XO!, usbxhci removed, PNP0D10 node !XR!, Mode !XM!, NoSsPort !XS!, USB boot trace !XT!"
exit /b 0
:xhcitrace
set XT=E
reg add !AL! /v Start /t REG_DWORD /d 1 /f >> %OUT%\pe_xhci.txt 2>&1
if errorlevel 1 exit /b 0
reg add !AL! /v Guid /t REG_SZ /d {6b1d4c7e-3a52-4f1e-9d27-6c0e8a4b9d91} /f >> %OUT%\pe_xhci.txt 2>&1
reg add !AL! /v FileName /t REG_SZ /d C:\Windows\System32\LogFiles\WMI\KlimtUsbTrace.etl /f >> %OUT%\pe_xhci.txt 2>&1
reg add !AL! /v BufferSize /t REG_DWORD /d 64 /f >> %OUT%\pe_xhci.txt 2>&1
reg add !AL! /v MinimumBuffers /t REG_DWORD /d 16 /f >> %OUT%\pe_xhci.txt 2>&1
reg add !AL! /v MaximumBuffers /t REG_DWORD /d 128 /f >> %OUT%\pe_xhci.txt 2>&1
reg add !AL! /v FlushTimer /t REG_DWORD /d 1 /f >> %OUT%\pe_xhci.txt 2>&1
reg add !AL! /v MaxFileSize /t REG_DWORD /d 96 /f >> %OUT%\pe_xhci.txt 2>&1
reg add !AL! /v LogFileMode /t REG_DWORD /d 1 /f >> %OUT%\pe_xhci.txt 2>&1
reg add !AL! /v ClockType /t REG_DWORD /d 1 /f >> %OUT%\pe_xhci.txt 2>&1
for %%g in ({ac52ad17-cc01-4f85-8df5-4dce4333c99b} {36da592d-e43a-4e28-af6f-4bc57c5a11e8}) do (
  reg add !AL!\%%g /v Enabled /t REG_DWORD /d 1 /f >> %OUT%\pe_xhci.txt 2>&1
  reg add !AL!\%%g /v EnableLevel /t REG_DWORD /d 5 /f >> %OUT%\pe_xhci.txt 2>&1
  reg add !AL!\%%g /v MatchAnyKeyword /t REG_QWORD /d 0xFFFFFFFFFFFFFFFF /f >> %OUT%\pe_xhci.txt 2>&1
)
for %%g in ({6e6cc2c5-8110-490e-9905-9f2ed700e455} {6fb6e467-9ed4-4b73-8c22-70b97e22c7d9}) do (
  reg add !AL!\%%g /v Enabled /t REG_DWORD /d 1 /f >> %OUT%\pe_xhci.txt 2>&1
  reg add !AL!\%%g /v EnableLevel /t REG_DWORD /d 255 /f >> %OUT%\pe_xhci.txt 2>&1
  reg add !AL!\%%g /v EnableFlags /t REG_DWORD /d 0xFFFFFFFF /f >> %OUT%\pe_xhci.txt 2>&1
)
reg query !AL! /s >> %OUT%\pe_xhci.txt 2>&1
reg query !AL!\{ac52ad17-cc01-4f85-8df5-4dce4333c99b} /v MatchAnyKeyword >nul 2>&1
if errorlevel 1 exit /b 0
reg query !AL!\{6fb6e467-9ed4-4b73-8c22-70b97e22c7d9} /v EnableFlags >nul 2>&1
if errorlevel 1 exit /b 0
set XT=1
exit /b 0
:xchk
set "V=%~1"
if /i not "!V:~0,3!"=="oem" exit /b 0
reg query "HKLM\KIN\DriverDatabase\DriverInfFiles\!V!" /ve > %OUT%\pe_xinf.txt 2>&1
call :has %OUT%\pe_xinf.txt "klimtxhci"
if !HIT!==1 (set XK=1& set "XO=!V!")
exit /b 0
:usbcremove
reg add HKLM\KIN\ControlSet001\Services\KlimtUsbC /v Start /t REG_DWORD /d 4 /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "UC=ERROR disable" & exit /b 0)
set "UC=disabled Start=4"
exit /b 0
:hideletters
set HC=0
set HN=0
reg export HKLM\KIN\MountedDevices %OUT%\pe_mounted_before.reg /y >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "HD=ERROR export" & exit /b 0)
for /f "tokens=1" %%v in ('reg query HKLM\KIN\MountedDevices 2^>nul') do call :hideone check %%v
if not "!HC!"=="1" (set "HD=ERROR no \DosDevices\C: found - nothing removed" & exit /b 0)
klimt_dattr mdreg !UD! %OUT%\pe_mdreg.reg >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "HD=ERROR klimt_dattr mdreg - nothing removed" & exit /b 0)
set HU=0
set HK=0
for /f "tokens=1,3" %%v in ('reg query HKLM\KIN\MountedDevices 2^>nul') do call :hideone del %%v %%w
reg import %OUT%\pe_mdreg.reg >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "HD=ERROR reg import of the volume entries (letters already removed)" & exit /b 0)
set HV=0
for /f "tokens=1" %%v in ('reg query HKLM\KIN\MountedDevices 2^>nul') do call :hidecount %%v
set NM=1
call :usbletters
reg add HKLM\KIN\ControlSet001\Services\mountmgr /v NoAutoMount /t REG_DWORD /d !NM! /f >> %OUT%\pe_fixhive.txt 2>&1
if errorlevel 1 (set "HD=ERROR NoAutoMount=!NM!" & exit /b 0)
echo ===== MountedDevices after >> %OUT%\pe_fixhive.txt
reg query HKLM\KIN\MountedDevices >> %OUT%\pe_fixhive.txt 2>&1
reg query HKLM\KIN\ControlSet001\Services\mountmgr /v NoAutoMount >> %OUT%\pe_fixhive.txt 2>&1
if !HV! LSS 90 (set "HD=ERROR only !HV! volume entries after import" & exit /b 0)
set "HD=removed !HN! letter(s), C: kept, USB letters kept !HK!, USB letters given !HU!, !HV! volume entries, NoAutoMount=!NM!"
exit /b 0
:hidecount
set "V=%~1"
if /i "!V:~0,11!"=="\??\Volume{" set /a HV+=1 >nul
exit /b 0
:hideone
set "V=%~2"
set "VD=%~3"
if /i not "!V:~0,12!"=="\DosDevices\" exit /b 0
if /i "!V!"=="\DosDevices\C:" ((set HC=1) & exit /b 0)
if "%~1"=="check" exit /b 0
if /i "!VD:~0,16!"=="444D494F3A49443A" goto :hidedel
echo keeping !V! ^(not a GPT partition id, e.g. a USB stick^) >> %OUT%\pe_fixhive.txt
set /a HK+=1 >nul
exit /b 0
:usbletters
reg query HKLM\KIN\MountedDevices > %OUT%\pe_md_now.txt 2>&1
(for /f "tokens=1,3" %%a in (%OUT%\pe_md_now.txt) do (set "A=%%a" & if /i "!A:~0,12!"=="\DosDevices\" echo %%b)) > %OUT%\pe_md_dosdata.txt
for /f "tokens=1,3" %%a in (%OUT%\pe_md_now.txt) do call :usbone %%a %%b
exit /b 0
:usbone
set "V=%~1"
set "VD=%~2"
if /i not "!V:~0,11!"=="\??\Volume{" exit /b 0
if /i not "!VD:~0,44!"=="5F003F003F005F00550053004200530054004F005200" exit /b 0
call :has %OUT%\pe_md_dosdata.txt "!VD!"
if !HIT!==1 exit /b 0
set UL=
for %%L in (U V T Y X) do if not defined UL (reg query HKLM\KIN\MountedDevices /v \DosDevices\%%L: >nul 2>&1 || set UL=%%L)
if not defined UL (echo no free letter for USB volume !V! >> %OUT%\pe_fixhive.txt & exit /b 0)
reg add HKLM\KIN\MountedDevices /v \DosDevices\!UL!: /t REG_BINARY /d !VD! /f >> %OUT%\pe_fixhive.txt 2>&1
if not errorlevel 1 (set /a HU+=1 >nul & echo USB stick volume !V! gets \DosDevices\!UL!: >> %OUT%\pe_fixhive.txt & echo !VD!>> %OUT%\pe_md_dosdata.txt)
exit /b 0
:hidedel
echo removing !V! >> %OUT%\pe_fixhive.txt
reg delete HKLM\KIN\MountedDevices /v "!V!" /f >> %OUT%\pe_fixhive.txt 2>&1
if not errorlevel 1 set /a HN+=1 >nul
exit /b 0
:shalist %OUT%\pe_sha1.txt
call :remount
call :shalist %OUT%\pe_sha2.txt
type %OUT%\pe_sha2.txt >> %R%
klimt_dattr cmpfile %OUT%\pe_sha1.txt %OUT%\pe_sha2.txt >> %R% 2>&1
if errorlevel 1 (echo ERROR: files read back from the UFS differ from what was written >> %R% & goto :fin)
echo ----- protected regions AFTER ----- >> %R%
klimt_dattr regions !UD! %OUT%\pe_reg_after.txt >> %R% 2>&1
klimt_dattr cmpfile %OUT%\pe_reg_before.txt %OUT%\pe_reg_after.txt >> %R% 2>&1
if errorlevel 1 (echo ERROR: a protected region changed >> %R% & goto :fin)
echo RESULT INSTALL: DONE - Windows on klimt_win, boot files on klimt_esp, read back from the UFS OK, protected regions unchanged. >> %R%
goto :fin
:shalist
if exist %1 del /f /q %1
for %%f in (W:\Windows\System32\ntoskrnl.exe W:\Windows\System32\hal.dll W:\Windows\System32\winload.efi W:\Windows\System32\ci.dll W:\Windows\System32\drivers\KlimtUfs.sys W:\Windows\System32\drivers\storport.sys W:\Windows\System32\drivers\disk.sys W:\Windows\System32\config\SYSTEM W:\Windows\System32\config\SOFTWARE S:\EFI\Microsoft\Boot\bootmgfw.efi S:\EFI\Microsoft\Boot\BCD S:\EFI\Boot\bootaa64.efi) do klimt_dattr sha %%f >> %1 2>&1
goto :eof
:letters
(echo select disk !UD!& echo select partition !EP!& echo assign letter=S noerr& echo select partition !WP!& echo assign letter=W noerr& echo exit) > %OUT%\as.txt
diskpart /s %OUT%\as.txt >> %OUT%\as_out.txt 2>&1
call :volon
goto :eof
:volon
klimt_dattr online S: >> %OUT%\pe_online.txt 2>&1
klimt_dattr online W: >> %OUT%\pe_online.txt 2>&1
goto :eof
:remount
klimt_dattr flush W: >> %OUT%\pe_flush.txt 2>&1
klimt_dattr flush S: >> %OUT%\pe_flush.txt 2>&1
(echo select disk !UD!& echo select partition !EP!& echo remove letter=S noerr& echo select partition !WP!& echo remove letter=W noerr& echo exit) > %OUT%\rm.txt
diskpart /s %OUT%\rm.txt >> %OUT%\rm_out.txt 2>&1
ping -n 3 127.0.0.1 >nul
call :letters
ping -n 3 127.0.0.1 >nul
goto :eof
:has
set HIT=0
for /f "usebackq delims=" %%l in ("%~1") do (set "L=%%l" & if not "!L:%~2=!"=="!L!" set HIT=1)
goto :eof
:usbassign
(echo select disk %1& echo detail disk& echo exit) > %OUT%\u.txt
diskpart /s %OUT%\u.txt > %OUT%\u_out.txt 2>&1
call :has %OUT%\u_out.txt "HN8T171EJKX151"
if !HIT!==1 goto :eof
call :has %OUT%\u_out.txt "USB"
if !HIT!==0 goto :eof
(echo select disk %1& echo select partition 1& echo assign noerr& echo exit) > %OUT%\ua.txt
diskpart /s %OUT%\ua.txt >> %OUT%\usb_assign_out.txt 2>&1
goto :eof
:probe
(echo select disk %1& echo detail disk& echo exit) > %OUT%\p.txt
diskpart /s %OUT%\p.txt > %OUT%\p_out.txt 2>&1
call :has %OUT%\p_out.txt "HN8T171EJKX151"
if !HIT!==1 (set UD=%1& set /a UDN+=1 >nul)
goto :eof
:pprobe
(echo select disk !UD!& echo select partition %1& echo detail partition& echo exit) > %OUT%\pp.txt
diskpart /s %OUT%\pp.txt > %OUT%\pp_out.txt 2>&1
call :has %OUT%\pp_out.txt "%2"
set H1=!HIT!
call :has %OUT%\pp_out.txt "%3"
if not !H1!!HIT!==11 goto :eof
if "%4"=="E" (set EP=%1) else (set WP=%1)
set /a EPN+=1 >nul
type %OUT%\pp_out.txt >> %R%
goto :eof
:fin
if defined EP (
  if exist W:\ klimt_dattr flush W: >> %OUT%\pe_flush.txt 2>&1
  if exist S:\ klimt_dattr flush S: >> %OUT%\pe_flush.txt 2>&1
)
if exist %OUT%\pe_flush.txt (for /f "delims=" %%l in (%OUT%\pe_flush.txt) do (set "L=%%l" & if not "!L:RESULT=!"=="!L!" echo   flush: %%l >> %R%))
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs\Parameters\Device > %OUT%\pe_diag.txt 2>&1
for /f "tokens=1,3" %%a in (%OUT%\pe_diag.txt) do for %%k in (KufsVersion FenceOk GptCheck FenceAllowed FenceDenied FirstDenied FirstDeniedLba OpDenied FirstOpDenied BounceOut BounceIn OcsErrors ScsiErrors Resets ErrIrqs) do if /i "%%a"=="%%k" echo   %%a = %%b >> %R%
type %R%
if defined STK (copy /y %OUT%\pe_*.txt %STK%\ >nul & copy /y %OUT%\*_out.txt %STK%\ >nul & echo ===== results saved to %STK%\ =====)
echo Done. Photograph this screen. Shutting down in 60 s with wpeutil shutdown ^(flushes every disk^) - do NOT hold the power key.
ping -n 61 127.0.0.1 >nul
if exist %SystemRoot%\System32\wpeutil.exe (wpeutil shutdown) else (echo wpeutil.exe missing - now hold the power key)
'@

        if ($Mode -eq 'Fix') { $startnet = $fix; Write-Host 'OK   startnet = Fix mode' }
        if ($Mode -eq 'Install') {
            $tools = @('diskpart.exe', 'reg.exe', 'pnputil.exe', 'PING.EXE', 'dism.exe', 'bcdboot.exe', 'bcdedit.exe', 'wpeutil.exe', 'klimt_dattr.exe')
            $miss = @($tools | Where-Object { !(Test-Path -LiteralPath "$mnt\Windows\System32\$_") })
            Write-Host ('     PE tools for Install: ' + (($tools | ForEach-Object { if ($miss -contains $_) { "$_(missing)" } else { $_ } }) -join ' '))
            if ($miss.Count) { throw "this boot.wim lacks tools the install needs: $($miss -join ', ')" }
            Write-Host 'OK   all tools the install needs are in the PE image'
            $startnet = $install
        }
        if ($Mode -eq 'EspTest') {
            $tools = @('diskpart.exe', 'robocopy.exe', 'fc.exe', 'findstr.exe', 'reg.exe', 'pnputil.exe', 'PING.EXE', 'mountvol.exe', 'format.com', 'where.exe', 'wevtutil.exe', 'wpeutil.exe', 'ucrtbase.dll', 'klimt_dattr.exe')
            $need = @('diskpart.exe', 'robocopy.exe', 'reg.exe', 'pnputil.exe', 'PING.EXE')
            $have = @{}
            foreach ($t in $tools) { $have[$t] = Test-Path -LiteralPath "$mnt\Windows\System32\$t" }
            Write-Host ('     PE tools: ' + (($tools | ForEach-Object { if ($have[$_]) { $_ } else { "$_(missing)" } }) -join ' '))
            $miss = @($need | Where-Object { !$have[$_] })
            if ($miss.Count) { throw "this boot.wim lacks tools the ESP test needs: $($miss -join ', ')" }
            Write-Host 'OK   all tools the ESP test needs are in the image'
            $startnet = $espTest
        }
        $snText = ($startnet -replace "`r?`n", "`r`n")
        [IO.File]::WriteAllText("$mnt\Windows\System32\startnet.cmd", $snText, [Text.Encoding]::ASCII)
        if ([IO.File]::ReadAllText("$mnt\Windows\System32\startnet.cmd") -ne $snText) { throw 'startnet.cmd read-back mismatch' }
        Write-Host 'OK   startnet.cmd written and read back'
        & dism /English /Unmount-Image /MountDir:$mnt /Commit | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "dism unmount/commit failed ($LASTEXITCODE)" }
        $committed = $true
    } finally {
        if (!$committed) { & dism /English /Unmount-Image /MountDir:$mnt /Discard | Out-Null }
    }

    Copy-PeTree -Source (Join-Path $isoRoot 'efi') -Destination (Join-Path $usbRoot 'efi')
    Copy-PeTree -Source (Join-Path $isoRoot 'boot') -Destination (Join-Path $usbRoot 'boot')
    if (Test-Path -LiteralPath (Join-Path $isoRoot 'bootmgr.efi') -PathType Leaf) {
        Copy-PeFile -Source (Join-Path $isoRoot 'bootmgr.efi') -Destination (Join-Path $usbRoot 'bootmgr.efi')
    }
    Write-Host '     copying serviced boot.wim (SHA256 verification)'
    Copy-PeFile -Source "$work\boot.wim" -Destination (Join-Path $usbRoot 'sources\boot.wim')
    Write-Host 'OK   boot.wim copied and verified; builder output files are writable'
    $bcd = "$($Usb):\efi\microsoft\boot\bcd"
    if (!(Test-Path $bcd)) { throw "no \efi\microsoft\boot\bcd on the stick - this ISO has no UEFI BCD store" }
    $o = & bcdedit /store $bcd /set '{default}' testsigning on 2>&1
    if ($LASTEXITCODE -ne 0) { $o | ForEach-Object { "   bcdedit: $_" }; throw 'bcdedit testsigning on failed (see bcdedit message above)' }
    $e = (& bcdedit /store $bcd /enum '{default}' 2>&1) -join "`n"
    if ($e -notmatch '(?m)^testsigning\s+Yes') { $e; throw 'testsigning is not Yes in the stick BCD after setting it' }
    Write-Host 'OK   stick BCD {default}: testsigning Yes'
    if ($Mode -eq 'EspTest') {
        $td = "$($Usb):\klimt_esptest"
        foreach ($old in $td, "$($Usb):\klimt_verify1", "$($Usb):\klimt_verify2") { if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Recurse -Force } }
        New-Item -ItemType Directory -Path "$td\small" -Force | Out-Null
        Write-Host '     writing random test data to the stick (about 330 MB) ...'
        $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
        $sha = [Security.Cryptography.SHA256]::Create()
        $man = New-Object System.Collections.Generic.List[string]
        $mk = {
            param($rel, [long]$size)
            $path = Join-Path $td $rel
            $fs = [IO.File]::Create($path)
            $sha.Initialize()
            $buf = New-Object byte[] 1048576
            $left = $size
            while ($left -gt 0) {
                $n = [int][Math]::Min($left, $buf.Length)
                $rng.GetBytes($buf)
                $fs.Write($buf, 0, $n)
                [void]$sha.TransformBlock($buf, 0, $n, $null, 0)
                $left -= $n
            }
            [void]$sha.TransformFinalBlock((New-Object byte[] 0), 0, 0)
            $fs.Close()
            $man.Add((([BitConverter]::ToString($sha.Hash) -replace '-', '').ToLower() + '  ' + ($rel -replace '\\', '/')))
        }
        & $mk 'big200.bin' (200MB + 12345)
        & $mk 'big64.bin' (64MB - 777)
        $sz = New-Object Random 20261114
        for ($i = 0; $i -lt 2000; $i++) { & $mk ('small\f{0:D4}.bin' -f $i) ([long]$sz.Next(1, 65536)) }
        [IO.File]::WriteAllLines("$td\manifest.txt", $man.ToArray(), (New-Object System.Text.UTF8Encoding($false)))
        Copy-Item -LiteralPath "$td\manifest.txt" -Destination (Join-Path $here 'esptest_manifest.txt') -Force
        $bad = 0
        foreach ($l in $man) {
            $h, $rel = $l -split '  ', 2
            if ((Get-FileHash -LiteralPath (Join-Path $td ($rel -replace '/', '\')) -Algorithm SHA256).Hash.ToLower() -ne $h) { $bad++ }
        }
        if ($bad) { throw "$bad test files on the stick do not match their own hash right after writing - bad stick?" }
        Write-Host "OK   test data: $($man.Count) files on the stick, SHA-256 manifest verified (copy: $(Join-Path $here 'esptest_manifest.txt'))"
    }
    if ($Mode -eq 'Install') {
        $id = "$($Usb):\klimt_install"
        foreach ($old in "$($Usb):\klimt_esptest", "$($Usb):\klimt_verify1", "$($Usb):\klimt_verify2", "$($Usb):\klimt_allow_format.tag", $id) {
            if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Recurse -Force }
        }
        $src = @('sources\install.wim', 'sources\install.esd') | ForEach-Object { Join-Path $isoRoot $_ } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
        if (!$src) { throw 'the ISO has no sources\install.wim or sources\install.esd' }
        $all2 = (& dism /English /Get-WimInfo /WimFile:$src) -join "`n"
        $inames = @{}
        foreach ($m in [regex]::Matches($all2, 'Index : (\d+)\s+Name : ([^\r\n]+)')) { $inames[[int]$m.Groups[1].Value] = $m.Groups[2].Value.Trim() }
        foreach ($k in ($inames.Keys | Sort-Object)) { Write-Host ("     {0} index {1}: {2}" -f (Split-Path $src -Leaf), $k, $inames[$k]) }
        if ($Index -eq 0) {
            if ($inames.Count -ne 1) { throw "the install image has $($inames.Count) editions - choose one with -Index <n> (list above)" }
            $Index = @($inames.Keys)[0]
        }
        if (!$inames.ContainsKey($Index)) { throw "-Index $Index is not in $src" }
        $iinfo = (& dism /English /Get-WimInfo /WimFile:$src /Index:$Index) -join "`n"
        if ($iinfo -notmatch 'Architecture : ARM64') { throw "install image index $Index is not ARM64" }
        Write-Host "OK   install image: $src index $Index ($($inames[$Index])), ARM64"
        $iw = Join-Path $WorkDir ('klimt_inst_' + [guid]::NewGuid().ToString('N'))
        $imnt = Join-Path $iw 'mnt'
        New-Item -ItemType Directory -Path $imnt -Force | Out-Null
        Write-Host "     exporting the image to $iw (several minutes) ..."
        & dism /English /Export-Image /SourceImageFile:$src /SourceIndex:$Index /DestinationImageFile:"$iw\install.wim" /Compress:max /CheckIntegrity | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "dism export of the install image failed ($LASTEXITCODE)" }
        & dism /English /Mount-Image /ImageFile:"$iw\install.wim" /Index:1 /MountDir:$imnt /ReadOnly | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "dism read-only mount of the install image failed ($LASTEXITCODE)" }
        try {
            foreach ($t in 'ntoskrnl.exe', 'winload.efi', 'hal.dll', 'drivers\storport.sys', 'drivers\disk.sys', 'drivers\partmgr.sys', 'drivers\classpnp.sys', 'Dism.exe', 'config\SYSTEM') {
                if (!(Test-Path -LiteralPath "$imnt\Windows\System32\$t")) { throw "the install image lacks Windows\System32\$t" }
            }
            if (!(Test-Path -LiteralPath "$imnt\Windows\Boot\EFI\bootmgfw.efi")) { throw 'the install image lacks Windows\Boot\EFI\bootmgfw.efi (bcdboot needs it)' }
            Write-Host 'OK   install image has ntoskrnl, winload.efi, hal, storport/disk/partmgr/classpnp, Dism.exe, SYSTEM hive, Boot\EFI\bootmgfw.efi'
        } finally {
            & dism /English /Unmount-Image /MountDir:$imnt /Discard | Out-Null
        }
        New-Item -ItemType Directory -Path $id -Force | Out-Null
        $isize = (Get-Item -LiteralPath "$iw\install.wim").Length
        $sfree = (Get-Volume -DriveLetter $Usb).SizeRemaining
        if ($sfree -lt $isize + 200MB) { throw ("the stick has {0:N0} MB free, the install image needs {1:N0} MB" -f ($sfree / 1MB), ($isize / 1MB)) }
        if ($isize -gt 3900MB) {
            Write-Host ("     image is {0:N0} MB (over the FAT32 file limit) - splitting into .swm parts" -f ($isize / 1MB))
            & dism /English /Split-Image /ImageFile:"$iw\install.wim" /SWMFile:"$id\install.swm" /FileSize:3800 | Out-Null
            if ($LASTEXITCODE -ne 0) { throw "dism split-image failed ($LASTEXITCODE)" }
        } else {
            Write-Host ("     copying the {0:N0} MB image to the stick (SHA256 verification)" -f ($isize / 1MB))
            Copy-PeFile -Source "$iw\install.wim" -Destination "$id\install.wim"
        }
        $dd = Join-Path $id 'drivers'
        New-Item -ItemType Directory -Path "$dd\klimtufs" -Force | Out-Null
        foreach ($n in 'KlimtUfs.sys', 'KlimtUfs.inf', 'KlimtUfs.cat') { Copy-PeFile -Source (Join-Path $Pkg $n) -Destination "$dd\klimtufs\$n" }
        Set-Content -LiteralPath "$dd\klimtufs.sha256" -Value (Get-FileHash (Join-Path $Pkg 'KlimtUfs.sys')).Hash.ToLower() -Encoding ASCII -NoNewline
        $di = 0
        foreach ($d in $Drivers) { $di++; Copy-PeTree -Source $d -Destination "$dd\extra$di" }
        Write-Host "OK   driver packages on the stick: klimtufs$(if ($di) { " + $di extra folder(s)" })"
        $iman = foreach ($f in (Get-ChildItem -LiteralPath $id -File)) { (Get-FileHash -LiteralPath $f.FullName).Hash.ToLower() + '  ' + $f.Name }
        [IO.File]::WriteAllLines("$id\install_manifest.txt", [string[]](@($iman) + @("image $($inames[$Index]) (index $Index of $(Split-Path $src -Leaf))")), (New-Object System.Text.UTF8Encoding($false)))
        Set-Content -LiteralPath "$($Usb):\klimt_allow_install.tag" -Value 'this stick may install Windows once' -Encoding ASCII
        Write-Host "OK   \klimt_install on the stick ($(@(Get-ChildItem -LiteralPath $id -File).Count) files), klimt_allow_install.tag written"
        Remove-Item -LiteralPath $iw -Recurse -Force -ErrorAction SilentlyContinue
    }
    if ($Mode -eq 'Fix') {
        $subj = 'CN=klimt WoA Test 2020'
        $cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subj -and $_.NotBefore -lt (Get-Date '2021-01-01') } | Select-Object -First 1
        if (!$cert) { throw "$subj not found in CurrentUser\My (the certificate that signs KlimtUfs) - run windows\new-test-cert.ps1 once" }
        $catSig = Get-AuthenticodeSignature -LiteralPath (Join-Path $Pkg 'KlimtUfs.cat')
        if ($catSig.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw 'KlimtUfs.cat in the package is not signed by this certificate' }
        $der = $cert.RawData
        $blob = New-Object System.Collections.Generic.List[byte]
        $blob.AddRange([BitConverter]::GetBytes([uint32]32)); $blob.AddRange([BitConverter]::GetBytes([uint32]1)); $blob.AddRange([BitConverter]::GetBytes([uint32]$der.Length)); $blob.AddRange($der)
        $hex = ($blob | ForEach-Object { $_.ToString('x2') }) -join ','
        $tp = $cert.Thumbprint.ToUpperInvariant()
        $fd = "$($Usb):\klimt_fix"
        New-Item -ItemType Directory -Path $fd -Force | Out-Null
        $regText = "Windows Registry Editor Version 5.00`r`n`r`n" +
            "[HKEY_LOCAL_MACHINE\KSW\Microsoft\SystemCertificates\ROOT\Certificates\$tp]`r`n`"Blob`"=hex:$hex`r`n`r`n" +
            "[HKEY_LOCAL_MACHINE\KSW\Microsoft\SystemCertificates\TrustedPublisher\Certificates\$tp]`r`n`"Blob`"=hex:$hex`r`n"
        [IO.File]::WriteAllText("$fd\klimt_cert.reg", $regText, [Text.Encoding]::Unicode)
        [IO.File]::WriteAllText("$fd\klimt_cert_thumb.txt", $tp, [Text.Encoding]::ASCII)
        Write-Host "OK   klimt_fix\klimt_cert.reg on the stick (certificate $tp, $($der.Length) bytes, ROOT + TrustedPublisher)"
        if (Test-Path -LiteralPath "$fd\drivers") { Remove-Item -LiteralPath "$fd\drivers" -Recurse -Force }
        if ($Drivers.Count) {
            $st = (Get-Command signtool.exe -ErrorAction SilentlyContinue | Select-Object -First 1).Source
            if (!$st) {
                foreach ($dr in Get-PSDrive -PSProvider FileSystem) {
                    foreach ($r in 'Program Files\Windows Kits\10\bin', 'Program Files (x86)\Windows Kits\10\bin') {
                        $p = Join-Path $dr.Root $r
                        if (Test-Path -LiteralPath $p) {
                            $f = Get-ChildItem -Path $p -Filter signtool.exe -Recurse -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1
                            if ($f) { $st = $f.FullName; break }
                        }
                    }
                    if ($st) { break }
                }
            }
            if (!$st) { throw 'signtool.exe not found - mount the EWDK ISO (it is searched in <drive>:\Program Files\Windows Kits\10\bin)' }
            if (!$cert.HasPrivateKey) { throw "$subj has no private key in CurrentUser\My - cannot sign the extra drivers" }
            Write-Host "     signtool: $st"
            $di = 0
            foreach ($d in $Drivers) {
                $di++
                $dst = "$fd\drivers\extra$di"
                Copy-PeTree -Source $d -Destination $dst
                $files = @(Get-ChildItem -LiteralPath $dst -Recurse -File | Where-Object { $_.Extension -in '.sys', '.cat' } | Sort-Object { if ($_.Extension -eq '.sys') { 0 } else { 1 } }, FullName)
                if (!@($files | Where-Object { $_.Extension -eq '.cat' }).Count) { throw "-Drivers ${d}: no .cat in the folder" }
                if (!@(Get-ChildItem -LiteralPath $dst -Recurse -File -Filter *.inf).Count) { throw "-Drivers ${d}: no .inf in the folder" }
                foreach ($f in $files) {
                    $sg = Get-AuthenticodeSignature -LiteralPath $f.FullName
                    if ($sg.SignerCertificate -and $sg.SignerCertificate.Thumbprint -eq $cert.Thumbprint) { Write-Host "     $($f.Name): already signed by klimt WoA Test 2020"; continue }
                    $o = & $st sign /fd sha256 /sha1 $cert.Thumbprint /s My $f.FullName 2>&1
                    if ($LASTEXITCODE -ne 0) { $o | ForEach-Object { "   signtool: $_" }; throw "signtool failed on $($f.FullName)" }
                    $sg = Get-AuthenticodeSignature -LiteralPath $f.FullName
                    if ($sg.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw "$($f.FullName) is not signed by klimt WoA Test 2020 after signing" }
                    Write-Host "OK   re-signed $($f.Name) with klimt WoA Test 2020"
                }
                Write-Host "OK   driver folder $d -> \klimt_fix\drivers\extra$di"
            }
        }
        foreach ($t in 'usbc', 'klimt_usbc_remove.tag', 'klimt_hide.tag', 'xhci', 'klimt_xhci_restore.tag', 'cpufreq', 'klimt_cpufreq_remove.tag') { if (Test-Path -LiteralPath "$fd\$t") { Remove-Item -LiteralPath "$fd\$t" -Recurse -Force } }
        if ($UsbC) {
            $ud = "$fd\usbc"
            New-Item -ItemType Directory -Path $ud -Force | Out-Null
            Copy-Item -LiteralPath (Join-Path $UsbC 'KlimtUsbC.sys') -Destination "$ud\KlimtUsbC.sys" -Force
            $sg = Get-AuthenticodeSignature -LiteralPath "$ud\KlimtUsbC.sys"
            if (!$sg.SignerCertificate -or $sg.SignerCertificate.Thumbprint -ne $cert.Thumbprint) {
                $st = (Get-Command signtool.exe -ErrorAction SilentlyContinue | Select-Object -First 1).Source
                if (!$st) {
                    foreach ($dr in Get-PSDrive -PSProvider FileSystem) {
                        foreach ($r in 'Program Files\Windows Kits\10\bin', 'Program Files (x86)\Windows Kits\10\bin') {
                            $p = Join-Path $dr.Root $r
                            if (Test-Path -LiteralPath $p) {
                                $f = Get-ChildItem -Path $p -Filter signtool.exe -Recurse -ErrorAction SilentlyContinue | Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1
                                if ($f) { $st = $f.FullName; break }
                            }
                        }
                        if ($st) { break }
                    }
                }
                if (!$st) { throw 'KlimtUsbC.sys is not signed by klimt WoA Test 2020 and signtool.exe was not found (mount the EWDK ISO)' }
                $o = & $st sign /fd sha256 /sha1 $cert.Thumbprint /s My "$ud\KlimtUsbC.sys" 2>&1
                if ($LASTEXITCODE -ne 0) { $o | ForEach-Object { "   signtool: $_" }; throw 'signtool failed on KlimtUsbC.sys' }
                $sg = Get-AuthenticodeSignature -LiteralPath "$ud\KlimtUsbC.sys"
                if ($sg.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw 'KlimtUsbC.sys is not signed by klimt WoA Test 2020 after signing' }
                Write-Host 'OK   re-signed KlimtUsbC.sys with klimt WoA Test 2020'
            }
            Set-Content -LiteralPath "$ud\usbc_mode.txt" -Value $UsbCMode -Encoding ASCII -NoNewline
            Write-Host ("OK   KlimtUsbC.sys on the stick (sha256 {0}), service Mode {1}" -f (Get-FileHash "$ud\KlimtUsbC.sys").Hash.Substring(0, 16), $UsbCMode)
        }
        if ($CpuFreq) {
            $cd = "$fd\cpufreq"
            New-Item -ItemType Directory -Path $cd -Force | Out-Null
            Copy-Item -LiteralPath (Join-Path $CpuFreq 'KlimtCpuFreq.sys') -Destination "$cd\KlimtCpuFreq.sys" -Force
            $sg = Get-AuthenticodeSignature -LiteralPath "$cd\KlimtCpuFreq.sys"
            if (!$sg.SignerCertificate -or $sg.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw 'KlimtCpuFreq.sys is not signed by klimt WoA Test 2020 - build it with build_klimtcpufreq_v0_1.cmd' }
            Set-Content -LiteralPath "$cd\cpufreq_mode.txt" -Value $CpuFreqMode -Encoding ASCII -NoNewline
            Set-Content -LiteralPath "$cd\cpufreq_min.txt" -Value $CpuFreqMin -Encoding ASCII -NoNewline
            Set-Content -LiteralPath "$cd\cpufreq_max.txt" -Value $CpuFreqMax -Encoding ASCII -NoNewline
            Write-Host ("OK   KlimtCpuFreq.sys on the stick (sha256 {0}), Mode {1}, {2}..{3} MHz" -f (Get-FileHash "$cd\KlimtCpuFreq.sys").Hash.Substring(0, 16), $CpuFreqMode, $CpuFreqMin, $CpuFreqMax)
        }
        if ($RemoveCpuFreq) { Set-Content -LiteralPath "$fd\klimt_cpufreq_remove.tag" -Value 'disable KlimtCpuFreq' -Encoding ASCII; Write-Host 'OK   klimt_cpufreq_remove.tag (KlimtCpuFreq Start=4)' }
        if ($RemoveUsbC) { Set-Content -LiteralPath "$fd\klimt_usbc_remove.tag" -Value 'disable KlimtUsbC' -Encoding ASCII; Write-Host 'OK   klimt_usbc_remove.tag (KlimtUsbC Start=4)' }
        if ($HidePartitions) {
            Set-Content -LiteralPath "$fd\klimt_hide.tag" -Value 'strict' -Encoding ASCII -NoNewline
            Write-Host 'OK   klimt_hide.tag: remove UFS partition letters except C:, keep / give USB stick letters, NoAutoMount 1'
        }
        if ($Xhci) {
            $xd = "$fd\xhci"
            New-Item -ItemType Directory -Path $xd -Force | Out-Null
            foreach ($n in 'KlimtXhci.sys', 'KlimtXhci.inf', 'KlimtXhci.cat') { Copy-Item -LiteralPath (Join-Path $Xhci $n) -Destination "$xd\$n" -Force }
            foreach ($n in 'KlimtXhci.sys', 'KlimtXhci.cat') {
                $sg = Get-AuthenticodeSignature -LiteralPath "$xd\$n"
                if (!$sg.SignerCertificate -or $sg.SignerCertificate.Thumbprint -ne $cert.Thumbprint) { throw "$n in $Xhci is not signed by klimt WoA Test 2020 - rebuild with build_klimtxhci_v0_1.cmd (re-signing the .sys would break the catalog)" }
            }
            if ((Get-Content -LiteralPath "$xd\KlimtXhci.inf" -Raw) -notmatch 'ACPI\\PNP0D10') { throw 'KlimtXhci.inf does not match ACPI\PNP0D10' }
            Set-Content -LiteralPath "$xd\xhci_mode.txt" -Value $XhciMode -Encoding ASCII -NoNewline
            Set-Content -LiteralPath "$xd\xhci_noss.txt" -Value $(if ($XhciNoSs) { 1 } else { 0 }) -Encoding ASCII -NoNewline
            Write-Host "     KlimtXhci NoSsPort = $(if ($XhciNoSs) { 1 } else { 0 })"
            Set-Content -LiteralPath "$xd\xhci_trace.txt" -Value $(if ($XhciTrace) { 1 } else { 0 }) -Encoding ASCII -NoNewline
            Write-Host "     USB boot trace (KlimtUsbTrace autologger) = $(if ($XhciTrace) { 1 } else { 0 })"
            Write-Host ("OK   KlimtXhci package on the stick (sys sha256 {0}), Mode {1}" -f (Get-FileHash "$xd\KlimtXhci.sys").Hash.Substring(0, 16), $XhciMode)
        }
        if ($XhciRestore) { Set-Content -LiteralPath "$fd\klimt_xhci_restore.tag" -Value 'put usbxhci back' -Encoding ASCII; Write-Host 'OK   klimt_xhci_restore.tag (usbxhci back, KlimtXhci Start=4)' }
    }
    if ([IO.File]::Exists("$($Usb):\klimt_pe.tag")) { Clear-PeFileReadOnly -Path "$($Usb):\klimt_pe.tag" }
    Set-Content -LiteralPath "$($Usb):\klimt_pe.tag" -Value 'klimt WinPE results go here' -Encoding ASCII
    foreach ($old in 'pe_*.txt', '*_out.txt', 'pe_*.etl') { Get-ChildItem -Path "$($Usb):\" -Filter $old -File -ErrorAction SilentlyContinue | Remove-Item -Force }
    if ($Mode -eq 'EspTest') {
        Set-Content -LiteralPath "$($Usb):\klimt_allow_format.tag" -Value 'boot 1 may format klimt_esp once' -Encoding ASCII
        Write-Host 'OK   klimt_allow_format.tag written (boot 1 formats klimt_esp once; old result files removed)'
    }
    Write-Host "OK   stick ready: \efi, \boot, \sources\boot.wim, BCD testsigning on, klimt_pe.tag"
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
} catch {
    if ($work -and (Test-Path -LiteralPath $work)) { Write-Warning "Build stopped. Work files retained at: $work" }
    throw
} finally {
    try { Dismount-DiskImage -ImagePath $isoPath -ErrorAction Stop | Out-Null }
    catch { Write-Warning ("Could not dismount ISO {0}: {1}" -f $isoPath, $_.Exception.Message) }
}
Write-Host '=== klimt WinPE stick BUILD OK ==='
