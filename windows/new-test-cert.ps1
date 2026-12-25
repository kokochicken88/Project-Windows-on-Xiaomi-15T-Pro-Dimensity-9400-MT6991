# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Ko_KO_CHICKEN
#
# new-test-cert.ps1 - creates the self-signed test certificate every build script in this repository signs with:
#   CN=klimt WoA Test 2020, valid 2020-01-01 to 2045-01-01, private key in CurrentUser\My on this PC.
# It starts in 2020 because the phone has no working clock in Windows yet: Windows starts in 2024, and a
# certificate made today would be "not yet valid" there.
#
# Run once on the PC you build on:
#   powershell -ExecutionPolicy Bypass -File new-test-cert.ps1
#
# Keep the private key to yourself. A phone that trusts this certificate loads every driver signed with it.
$ErrorActionPreference = 'Stop'
$subj = 'CN=klimt WoA Test 2020'
$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subj -and $_.HasPrivateKey -and $_.NotBefore -lt (Get-Date '2021-01-01') } | Select-Object -First 1
if ($cert) {
    Write-Host "OK   already there: $($cert.Subject)  $($cert.Thumbprint)"
    exit 0
}
$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subj -CertStoreLocation Cert:\CurrentUser\My -HashAlgorithm SHA256 -NotBefore (Get-Date '2020-01-01') -NotAfter (Get-Date '2045-01-01')
Write-Host "OK   created: $($cert.Subject)  $($cert.Thumbprint)"
