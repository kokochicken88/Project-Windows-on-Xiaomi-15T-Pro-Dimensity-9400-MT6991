/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtFlagPage.h - one page of ACPI NVS memory through which UEFI tells the DSDT which devices exist.
  KlimtAcpiDxe allocates it and publishes its address as an EFI configuration table with this GUID.
**/
#ifndef KLIMT_FLAG_PAGE_H_
#define KLIMT_FLAG_PAGE_H_

#define KLIMT_FLAG_PAGE_GUID \
  { 0x6b9c3f1e, 0x5d2a, 0x4c7b, { 0x9e, 0x41, 0x2a, 0x7d, 0x0c, 0x53, 0x91, 0xe8 } }

#define KLIMT_FLAG_GPU   0x00       // u32 0x30555047 "GPU0" = \_SB.GPU0 is present (KlimtGpuProbeDxe)
#define KLIMT_FLAG_CPUS  0x10       // u32 bit n = \_SB.CPUn (ACPI processor UID n) is present

#endif // KLIMT_FLAG_PAGE_H_
