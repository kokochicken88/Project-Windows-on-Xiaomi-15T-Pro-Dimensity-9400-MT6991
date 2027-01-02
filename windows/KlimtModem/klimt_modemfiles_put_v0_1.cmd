@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Copyright (c) 2026-2027 Ko_KO_CHICKEN
rem klimt_modemfiles_put_v0_1.cmd - run ON THE PHONE in Windows: copies fs to \klimt\md\fs on the EFI system partition.
setlocal EnableExtensions
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
  exit /b
)
set "SRC=%~dp0fs"
if not exist "%SRC%\nvdata_md\NVRAM\NVD_IMEI\NV01_000" (
  echo ERROR: the folder fs is missing or not complete next to this file
  goto :bad
)
reg query HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs >nul 2>&1
if errorlevel 1 (
  echo ERROR: this is not the phone - nothing was written
  goto :bad
)
set "L="
for %%d in (S T U V W X Y) do if not defined L if not exist %%d:\ set "L=%%d:"
if not defined L goto :bad
mountvol %L% /S
if errorlevel 1 (
  echo ERROR: cannot open the EFI system partition
  goto :bad
)
robocopy "%SRC%" "%L%\klimt\md\fs" /E /R:1 /W:1 /NFL /NDL /NJH /NP
if errorlevel 8 (
  echo ERROR: copying failed
  mountvol %L% /D
  goto :bad
)
powershell -NoProfile -ExecutionPolicy Bypass -Command "$s='%SRC%'; $n=0; $b=0; Get-ChildItem -LiteralPath $s -Recurse -File -Force | ForEach-Object { $n++; $t='%L%\klimt\md\fs'+$_.FullName.Substring($s.Length); if (!(Test-Path -LiteralPath $t) -or (Get-FileHash -LiteralPath $t).Hash -ne (Get-FileHash -LiteralPath $_.FullName).Hash) { $b++ } }; Write-Host ('{0} files checked, {1} different' -f $n, $b); exit [int]($b -ne 0 -or $n -eq 0)"
set "RC=%errorlevel%"
mountvol %L% /D
if not "%RC%"=="0" goto :bad
echo.
echo MODEMFILES: INSTALLED. Restart the phone; UEFI now starts the modem.
echo Delete this folder when 4G works: it holds your IMEI.
pause
exit /b 0
:bad
echo MODEMFILES: FAILED
pause
exit /b 1
