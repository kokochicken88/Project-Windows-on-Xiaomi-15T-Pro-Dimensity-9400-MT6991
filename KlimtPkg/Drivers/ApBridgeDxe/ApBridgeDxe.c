/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  ApBridgeDxe v0.5 (2026-12-29) - secondary cores for Windows on firmware that loses the PSCI context_id.

  The problem
    Windows starts a core with PSCI CPU_ON (x1 = core, x2 = entry, x3 = context). By the PSCI specification the core
    arrives at the entry with x0 = context. Here a hypervisor in EL2 forwards the call and the core arrives with all
    registers 0, so the start code of Windows reads its page tables and registers from address 0. x3 cannot be saved
    by anyone in EL1: it only exists inside the call.

  The idea
    The context is not a secret. It is the physical address of the core's mailbox, and the firmware chooses that address
    in the MADT (GICC.ParkedAddress; Windows uses it for its start structures with PSCI as well). So x0 can be found
    again from the core's own number, MPIDR_EL1. Only somebody has to do it before the start code runs:
      - before the first CPU_ON Windows writes the address of its start page into the mailbox;
      - one core that is not needed yet watches the mailboxes. When the address shows up, it changes the one pointer
        through which the start page jumps, so that starting cores take a detour through ApBridge.S;
      - there x0 is set to the mailbox of the core that is running, then the original start code continues.
    The core needs tens of microseconds to power up, the change is done within a few. The start page is shared by all
    cores, so one change is enough. The watching core then powers off and is started by Windows as the last one.
    No code of the operating system is changed and nothing depends on its version: the pointer is found by following
    the first instructions. If they look different, the entry itself is replaced and given back by each core.

  Prepare() first does all of this for real with a start page of its own, core by core. Only cores that arrive with the
  right x0 are enabled in the MADT.
**/

#include <Uefi.h>
#include <IndustryStandard/Acpi63.h>
#include <Guid/Acpi.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/ApBridge.h>
#include <Protocol/GraphicsOutput.h>
#include "ApBridgeLayout.h"

#ifndef AP_BRIDGE_BASE_HINT
#define AP_BRIDGE_BASE_HINT  0ULL
#endif

#define APB_PAGES             (EFI_SIZE_TO_PAGES (APB_OFF_MAILBOX) + APB_MAX_CORES)
#define APB_OS_TIMEOUT_S      120           // after ExitBootServices: an operating system without mailboxes gets its core back
#define APB_START_TIMEOUT_US  200000
#define APB_OFF_TIMEOUT_US    1000000
//
// Firmware needs time, too: PSCI calls a core OFF while it still executes its last instructions, and power controllers
// have work left after that. Do not flood it with AFFINITY_INFO and give a core a rest before it is started again.
//
#ifndef AP_BRIDGE_POLL_US
#define AP_BRIDGE_POLL_US     5
#endif
#ifndef AP_BRIDGE_REST_US
#define AP_BRIDGE_REST_US     1000
#endif
#define APB_MEASURE_US        500
#define APB_CLOCK_US          5000          // ApBridgeMeasureClock: the same, for an exact value
#define APB_WARMUP_US         30000         // second chance for a core that measured slow: its clock may still be ramping up
#define APB_SETTLE_US         20
#define APB_MIN_FIRST_NS      5000          // self test: smallest acceptable margin of the race

#define PSCI_VERSION          0x84000000ULL
#define PSCI_CPU_ON64         0xC4000003ULL
#define PSCI_AFFINITY_INFO64  0xC4000004ULL
#define PSCI_FEATURES         0x8400000AULL
#define PSCI_OFF              1

#define GICC_ENABLED          BIT0
#define GICC_ONLINE_CAPABLE   BIT3          // ACPI 6.5

extern CONST UINT8  ApBridgeCode[];
extern CONST UINT8  ApBridgeCodeEnd[];
extern CONST UINT8  ApBridgeWatch[];
extern CONST UINT8  ApBridgeProbe[];
extern CONST UINT8  ApBridgeReport[];
extern CONST UINT8  ApBridgeTest[];
extern CONST UINT8  ApBridgeTestEnd[];

STATIC_ASSERT (AP_BRIDGE_CORES == APB_MAX_CORES, "core table size");

STATIC EFI_PHYSICAL_ADDRESS        mBlock  = 0;
STATIC AP_BRIDGE_REPORT            mReport;
STATIC EFI_ACPI_6_3_GIC_STRUCTURE  *mGicc[APB_MAX_CORES];
STATIC EFI_ACPI_DESCRIPTION_HEADER *mMadt  = NULL;
STATIC UINT32                      mBoot   = 0;
STATIC BOOLEAN                     mHvc    = FALSE;
STATIC BOOLEAN                     mWatching = FALSE;      // a watching core is running
STATIC UINT64                      mFreq   = 1;
STATIC UINT64                      mRamLo  = 0;
STATIC UINT64                      mRamHi  = 0;
STATIC UINT64                      mOffered[APB_MAX_CORES];
STATIC UINT32                      mSlowest[APB_MAX_CORES];
STATIC UINT64                      mOffAt[APB_MAX_CORES];    // when it was seen OFF, 0 = not started yet
STATIC CHAR8                       mStage;
STATIC UINT32                      mOffers = 0;            // Prepare() clears the flags of cores it does not enable

// ------------------------------------------------------------------------------------------------------ small helpers

STATIC
UINT64
Psci (
  IN UINT64  Fn,
  IN UINT64  A1,
  IN UINT64  A2,
  IN UINT64  A3
  )
{
  register UINT64  x0 __asm__ ("x0") = Fn;
  register UINT64  x1 __asm__ ("x1") = A1;
  register UINT64  x2 __asm__ ("x2") = A2;
  register UINT64  x3 __asm__ ("x3") = A3;

  if (mHvc) {
    __asm__ volatile ("hvc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) :
                      : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
  } else {
    __asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) :
                      : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
  }

  return x0;
}

STATIC
UINT64
Now (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (V) : : "memory");
  return V;
}

STATIC
UINT64
Ticks (
  IN UINT64  Us
  )
{
  return DivU64x32 (MultU64x64 (mFreq, Us), 1000000);
}

/** Counter difference in units of 1 / PerSecond, never negative, saturated to 32 bits. **/
STATIC
UINT32
Span (
  IN UINT64  From,
  IN UINT64  To,
  IN UINT32  PerSecond
  )
{
  UINT64  Whole;
  UINT64  Rest;
  UINT64  V;

  if (To <= From) {
    return 0;
  }

  Whole = DivU64x64Remainder (To - From, mFreq, &Rest);
  if (Whole > 100000) {
    return MAX_UINT32;
  }

  V = MultU64x32 (Whole, PerSecond) + DivU64x64Remainder (MultU64x32 (Rest, PerSecond), mFreq, NULL);
  return (V > MAX_UINT32) ? MAX_UINT32 : (UINT32)V;
}

/** Write UEFI's copy of a range to memory and drop it, so that the next read sees what the other cores wrote. **/
STATIC
VOID
Sync (
  IN UINTN  Address,
  IN UINTN  Length
  )
{
  WriteBackInvalidateDataCacheRange ((VOID *)Address, Length);
  __asm__ volatile ("dsb sy; isb" : : : "memory");
}

STATIC
volatile UINT32 *
Par32 (
  IN UINTN  Offset
  )
{
  return (volatile UINT32 *)(UINTN)(mBlock + APB_OFF_PARAM + Offset);
}

STATIC
volatile UINT64 *
Par64 (
  IN UINTN  Offset
  )
{
  return (volatile UINT64 *)(UINTN)(mBlock + APB_OFF_PARAM + Offset);
}

STATIC
volatile UINT64 *
Record (
  IN UINTN   Part,
  IN UINT32  Core
  )
{
  return (volatile UINT64 *)(UINTN)(mBlock + APB_OFF_RECORD + Part + ((UINTN)Core << R_SHIFT));
}

STATIC
UINTN
Mailbox (
  IN UINT32  Core
  )
{
  return (UINTN)(mBlock + APB_OFF_MAILBOX + ((UINTN)Core << 12));
}

STATIC
UINT64
CodeAddress (
  IN CONST UINT8  *Symbol
  )
{
  return mBlock + (UINTN)(Symbol - ApBridgeCode);
}

STATIC
UINT64
MyAffinity (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, mpidr_el1" : "=r" (V));
  return V & 0xFF00FFFFFFULL;
}

STATIC
UINT64
MyLevel (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, currentel" : "=r" (V));
  return (V >> 2) & 3;
}

STATIC
VOID
Rest (
  IN UINT64  Since,
  IN UINT32  Us
  )
{
  while (Now () - Since < Ticks (Us)) {
  }
}

/** Before a core is started again. **/
STATIC
VOID
BeforeStart (
  IN UINT32  Core
  )
{
  volatile UINT64  *M;

  if (mOffAt[Core] != 0) {
    Rest (mOffAt[Core], AP_BRIDGE_REST_US);
  }

  M                 = (volatile UINT64 *)(UINTN)(Mailbox (Core) + MB_OFF);
  M[MBO_TIME / 8]   = 0;
  M[MBO_ERROR / 8]  = 0;
  M[MBO_TRIES / 8]  = 0;
  Sync ((UINTN)M, 0x40);

  mReport.Core[Core].Starts++;
}

/** A core does not do what it should: write down how far it came. **/
STATIC
VOID
Examine (
  IN UINT32  Core
  )
{
  AP_CORE_REPORT   *C;
  volatile UINT64  *M;

  C = &mReport.Core[Core];
  M = (volatile UINT64 *)(UINTN)(Mailbox (Core) + MB_OFF);
  Sync ((UINTN)M, 0x40);
  C->Stage    = mStage;
  C->OffTries = (UINT32)M[MBO_TRIES / 8];
  C->OffError = (INT32)M[MBO_ERROR / 8];
  C->Affinity = (INT32)Psci (PSCI_AFFINITY_INFO64, C->Mpidr, 0, 0);
}

/** Wait until PSCI calls a core OFF. @return microseconds, MAX_UINT32 = it does not **/
STATIC
UINT32
WaitOff (
  IN UINT32  Core
  )
{
  UINT64  Mpidr = mReport.Core[Core].Mpidr;
  UINT64  T0;
  UINT64  T;

  T0 = Now ();
  do {
    T = Now ();
    if ((INT32)Psci (PSCI_AFFINITY_INFO64, Mpidr, 0, 0) == PSCI_OFF) {
      mOffAt[Core] = Now ();
      return Span (T0, T, 1000000);
    }

    Rest (T, AP_BRIDGE_POLL_US);
  } while (T - T0 < Ticks (APB_OFF_TIMEOUT_US));

  Examine (Core);
  return MAX_UINT32;
}

STATIC
VOID
Fail (
  IN CONST CHAR8  *Text
  )
{
  if (mReport.Text == NULL) {
    mReport.Text = Text;
  }

  DEBUG ((DEBUG_WARN, "ApBridge: %a\n", Text));
}

STATIC
UINT32
ParameterCrc (
  VOID
  )
{
  UINT8  Buffer[P_GO + APB_MAX_CORES * 8];

  CopyMem (Buffer, (CONST VOID *)(UINTN)(mBlock + APB_OFF_PARAM), P_GO);
  CopyMem (Buffer + P_GO, (CONST VOID *)(UINTN)(mBlock + APB_OFF_PARAM + P_TABLE), APB_MAX_CORES * 8);
  return CalculateCrc32 (Buffer, sizeof (Buffer));
}

// --------------------------------------------------------------------------------------------------------------- ACPI

STATIC
BOOLEAN
GoodTable (
  IN CONST EFI_ACPI_DESCRIPTION_HEADER  *H
  )
{
  return (BOOLEAN)((H != NULL) && (H->Length >= sizeof (*H)) && (H->Length < SIZE_1MB) &&
                   (CalculateSum8 ((CONST UINT8 *)H, H->Length) == 0));
}

STATIC
EFI_ACPI_DESCRIPTION_HEADER *
FindTable (
  IN UINT32  Signature
  )
{
  EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER  *Rsdp;
  EFI_ACPI_DESCRIPTION_HEADER                   *Xsdt;
  EFI_ACPI_DESCRIPTION_HEADER                   *H;
  UINTN                                         i;

  Rsdp = NULL;
  for (i = 0; i < gST->NumberOfTableEntries; i++) {
    if (CompareGuid (&gST->ConfigurationTable[i].VendorGuid, &gEfiAcpi20TableGuid)) {
      Rsdp = gST->ConfigurationTable[i].VendorTable;
    }
  }

  if ((Rsdp == NULL) || (Rsdp->XsdtAddress == 0)) {
    return NULL;
  }

  Xsdt = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Rsdp->XsdtAddress;
  if (!GoodTable (Xsdt)) {
    return NULL;
  }

  for (i = sizeof (*Xsdt); i + 8 <= Xsdt->Length; i += 8) {
    H = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)ReadUnaligned64 ((CONST UINT64 *)((UINT8 *)Xsdt + i));
    if ((H != NULL) && (H->Signature == Signature)) {
      return GoodTable (H) ? H : NULL;
    }
  }

  return NULL;
}

STATIC
BOOLEAN
IsOffered (
  IN EFI_ACPI_6_3_GIC_STRUCTURE  *G
  )
{
  UINT64  Mpidr;
  UINT32  i;

  Mpidr = ReadUnaligned64 (&G->MPIDR) & 0xFF00FFFFFFULL;
  for (i = 0; i < mOffers; i++) {
    if (mOffered[i] == Mpidr) {
      return TRUE;
    }
  }

  if (((ReadUnaligned32 (&G->Flags) & (GICC_ENABLED | GICC_ONLINE_CAPABLE)) == 0) || (mOffers == APB_MAX_CORES)) {
    return FALSE;
  }

  mOffered[mOffers++] = Mpidr;
  return TRUE;
}

/**
  Read FADT and MADT, fill mReport.Core[] with the cores that the platform offers.
**/
STATIC
EFI_STATUS
ReadTables (
  VOID
  )
{
  EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE  *Fadt;
  EFI_ACPI_6_3_GIC_STRUCTURE                 *G;
  UINT8                                      *p;
  UINT8                                      *End;
  UINT32                                     n;
  UINT32                                     i;
  BOOLEAN                                    Found;

  Fadt = (EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE *)FindTable (EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE_SIGNATURE);
  mMadt = FindTable (EFI_ACPI_6_3_MULTIPLE_APIC_DESCRIPTION_TABLE_SIGNATURE);
  if ((Fadt == NULL) || (mMadt == NULL) ||
      (Fadt->Header.Length < OFFSET_OF (EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE, MinorVersion)))
  {
    Fail ("no valid FADT and MADT");
    return EFI_NOT_FOUND;
  }

  if ((Fadt->ArmBootArch & EFI_ACPI_6_3_ARM_PSCI_COMPLIANT) == 0) {
    Fail ("the FADT does not offer PSCI");
    return EFI_UNSUPPORTED;
  }

  mHvc  = (BOOLEAN)((Fadt->ArmBootArch & EFI_ACPI_6_3_ARM_PSCI_USE_HVC) != 0);
  n     = 0;
  Found = FALSE;
  p     = (UINT8 *)mMadt + sizeof (EFI_ACPI_6_3_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER);
  End   = (UINT8 *)mMadt + mMadt->Length;
  while ((p + 2 <= End) && (p[1] >= 2) && (p + p[1] <= End)) {
    G  = (EFI_ACPI_6_3_GIC_STRUCTURE *)p;
    p += p[1];
    if ((G->Type != EFI_ACPI_6_3_GIC) || (G->Length < OFFSET_OF (EFI_ACPI_6_3_GIC_STRUCTURE, MPIDR) + 8) ||
        !IsOffered (G) || (n == APB_MAX_CORES))
    {
      continue;
    }

    ZeroMem (&mReport.Core[n], sizeof (mReport.Core[n]));
    mSlowest[n]             = 0;
    mGicc[n]                = G;
    mReport.Core[n].Mpidr   = ReadUnaligned64 (&G->MPIDR) & 0xFF00FFFFFFULL;
    mReport.Core[n].Uid     = ReadUnaligned32 (&G->AcpiProcessorUid);
    mReport.Core[n].Status  = ApCoreLeftOut;
    if (mReport.Core[n].Mpidr == MyAffinity ()) {
      Found                  = TRUE;
      mBoot                  = n;
      mReport.Core[n].Status = ApCoreBoot;
    }

    for (i = 0; i < n; i++) {
      if (mReport.Core[i].Mpidr == mReport.Core[n].Mpidr) {
        Fail ("the MADT lists a core twice");
        return EFI_COMPROMISED_DATA;
      }
    }

    n++;
  }

  mReport.Cores = n;
  if (!Found) {
    Fail ("the boot core is not in the MADT");
    return EFI_COMPROMISED_DATA;
  }

  return EFI_SUCCESS;
}

/** Write the result into the MADT: cores that are ApCoreGood are enabled, everything else is off. **/
STATIC
VOID
WriteMadt (
  VOID
  )
{
  UINT32  i;
  UINT32  Flags;

  mReport.ForOs = 0;
  for (i = 0; i < mReport.Cores; i++) {
    Flags = ReadUnaligned32 (&mGicc[i]->Flags) & ~(UINT32)(GICC_ENABLED | GICC_ONLINE_CAPABLE);
    if ((mReport.Core[i].Status == ApCoreGood) || (i == mBoot)) {
      Flags |= GICC_ENABLED;
      mReport.ForOs++;
    }

    WriteUnaligned32 (&mGicc[i]->Flags, Flags);
    WriteUnaligned32 (&mGicc[i]->ParkingProtocolVersion, 0);              // it stays PSCI
    WriteUnaligned64 (&mGicc[i]->ParkedAddress, (mReport.Mode == ApModeBridge) ? Mailbox (i) : 0);
  }

  mMadt->Checksum = 0;
  mMadt->Checksum = CalculateCheckSum8 ((CONST UINT8 *)mMadt, mMadt->Length);
  Sync ((UINTN)mMadt, mMadt->Length);
}

// --------------------------------------------------------------------------------------------------------- self test

/** Lowest and highest RAM address, from the memory map. **/
STATIC
EFI_STATUS
FindRam (
  VOID
  )
{
  EFI_MEMORY_DESCRIPTOR  *Map;
  EFI_MEMORY_DESCRIPTOR  *D;
  UINTN                  Size;
  UINTN                  Key;
  UINTN                  DSize;
  UINT32                 Version;
  UINTN                  i;
  UINT64                 End;
  EFI_STATUS             Status;

  Size   = 0;
  Map    = NULL;
  Status = gBS->GetMemoryMap (&Size, NULL, &Key, &DSize, &Version);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR;
  }

  Size  += 8 * DSize;
  Status = gBS->AllocatePool (EfiBootServicesData, Size, (VOID **)&Map);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->GetMemoryMap (&Size, Map, &Key, &DSize, &Version);
  if (!EFI_ERROR (Status)) {
    mRamLo = MAX_UINT64;
    mRamHi = 0;
    for (i = 0; i + DSize <= Size; i += DSize) {
      D = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + i);
      if ((D->Type == EfiReservedMemoryType) || (D->Type == EfiMemoryMappedIO) || (D->Type == EfiMemoryMappedIOPortSpace) ||
          ((D->Attribute & EFI_MEMORY_WB) == 0))
      {
        continue;
      }

      End    = D->PhysicalStart + EFI_PAGES_TO_SIZE ((UINTN)D->NumberOfPages);
      mRamLo = MIN (mRamLo, D->PhysicalStart);
      mRamHi = MAX (mRamHi, End);
    }

    mRamLo = MIN (mRamLo, mBlock);                    // the start page of the self test is in the block
    mRamHi = MAX (mRamHi, mBlock + EFI_PAGES_TO_SIZE (APB_PAGES));
    mReport.RamLo = mRamLo;
    mReport.RamHi = mRamHi;
  }

  gBS->FreePool (Map);
  return Status;
}

/** Fresh parameter, record, test and mailbox pages. Call only while no other core uses the block. **/
STATIC
VOID
ResetBlock (
  IN UINT32  Self,
  IN UINT32  Others,
  IN UINT32  Flags
  )
{
  UINT32  i;

  ZeroMem ((VOID *)(UINTN)mBlock, 16);                // ApBridgeTarget and ApBridgeExit: not redirected yet
  ZeroMem ((VOID *)(UINTN)(mBlock + APB_OFF_PARAM), EFI_PAGES_TO_SIZE (APB_PAGES) - APB_OFF_PARAM);
  *Par32 (P_MAGIC)   = APB_MAGIC;
  *Par32 (P_COUNT)   = mReport.Cores;
  *Par32 (P_SELF)    = Self;
  *Par32 (P_BOOT)    = mBoot;
  *Par32 (P_FLAGS)   = Flags | (mHvc ? APB_FLAG_HVC : 0);
  *Par32 (P_OTHERS)  = Others;
  *Par64 (P_RAM_LO)  = mRamLo;
  *Par64 (P_RAM_HI)  = mRamHi;
  *Par64 (P_TIMEOUT) = MultU64x32 (mFreq, APB_OS_TIMEOUT_S);
  *Par64 (P_SETTLE)  = Ticks (APB_SETTLE_US);
  *Par64 (P_MEASURE) = Ticks (APB_MEASURE_US);
  *Par64 (P_FREQ)    = mFreq;
  *Par64 (P_POLL)    = Ticks (AP_BRIDGE_POLL_US);
  for (i = 0; i < mReport.Cores; i++) {
    *Par64 (P_TABLE + i * 8) = mReport.Core[i].Mpidr;
  }

  *Par32 (P_CRC) = ParameterCrc ();
  Sync ((UINTN)mBlock, EFI_PAGES_TO_SIZE (APB_PAGES));
}

/**
  CPU_ON and wait until the core has left its report and powered off again.
  @return  0 = fine, else the reason; *Arrived = its time stamp.
**/
STATIC
AP_CORE_STATUS
StartAndWait (
  IN  UINT32  Core,
  IN  UINT64  Entry,
  IN  UINT64  Context,
  OUT UINT64  *Called,
  OUT UINT64  *Arrived
  )
{
  AP_CORE_REPORT   *C;
  volatile UINT64  *R;
  INT32            Error;
  UINT32           Us;

  C        = &mReport.Core[Core];
  R        = Record (R_REPORT, Core);
  *Arrived = 0;
  R[RR_MPIDR / 8] = 0;
  R[RR_X0 / 8]    = 0;
  Sync ((UINTN)R, 1 << R_SHIFT);
  C->Arrived = FALSE;
  BeforeStart (Core);
  *Called = Now ();
  Error   = (INT32)Psci (PSCI_CPU_ON64, C->Mpidr, Entry, Context);
  if (Error != 0) {
    C->Psci  = Error;
    C->Stage = mStage;
    return ApCoreNoStart;
  }

  do {
    Sync ((UINTN)R, 1 << R_SHIFT);
    if (R[RR_MPIDR / 8] != 0) {
      *Arrived = R[RR_TIME / 8];
      C->Arrived = TRUE;
      Us       = WaitOff (Core);
      C->OffUs = Us;
      mSlowest[Core] = MAX (mSlowest[Core], Us);
      return (Us == MAX_UINT32) ? ApCoreNotOffAgain : ApCoreGood;
    }
  } while (Now () - *Called < Ticks (APB_START_TIMEOUT_US));

  Examine (Core);
  return (WaitOff (Core) == MAX_UINT32) ? ApCoreNotOffAgain : ApCoreNoStart;
}

/** Start every core once without the bridge: does it start, is the context kept, how fast is it? **/
STATIC
VOID
ProbeCores (
  IN UINT32  MinMhz
  )
{
  UINT32           i;
  UINT32           Try;
  UINT64           Context;
  UINT64           Called;
  UINT64           Arrived;
  AP_CORE_REPORT   *C;
  volatile UINT64  *R;
  AP_CORE_STATUS   Result;

  Result = ApCoreNoStart;
  for (i = 0; i < mReport.Cores; i++) {
    C = &mReport.Core[i];
    if (i == mBoot) {
      continue;
    }

    if ((INT32)Psci (PSCI_AFFINITY_INFO64, C->Mpidr, 0, 0) != PSCI_OFF) {
      C->Status = ApCoreNotOff;
      Fail ("a core is used by something else");
      continue;
    }

    Context = Mailbox (i);
    for (Try = 0; Try < 2; Try++) {
      *Par64 (P_WARMUP) = (Try == 0) ? 0 : Ticks (APB_WARMUP_US);
      Sync ((UINTN)Par32 (P_GO), 0x40);
      Result = StartAndWait (i, CodeAddress (ApBridgeProbe), Context, &Called, &Arrived);
      if (Result != ApCoreGood) {
        break;
      }

      R               = Record (R_REPORT, i);
      C->Midr         = (UINT32)R[RR_MIDR / 8];
      C->PmuCounters  = (UINT32)(R[RR_EL / 8] >> 43) & 0x1F;
      C->StartUs      = (Try == 0) ? Span (Called, Arrived, 1000000) : C->StartUs;
      C->KeepsContext = (BOOLEAN)(R[RR_X0 / 8] == Context);
      if (R[RR_TICKS / 8] != 0) {
        C->Mhz = (UINT32)DivU64x32 (DivU64x64Remainder (MultU64x64 (R[RR_ADDS / 8], mFreq), R[RR_TICKS / 8], NULL), 1000000);
      }

      if (C->Mhz >= MinMhz) {
        break;
      }
    }

    if (Result != ApCoreGood) {
      C->Status = Result;
      Fail ("a core does not start or does not power off");
      continue;
    }

    if (C->Mhz < MinMhz) {
      C->Status = ApCoreSlow;
      Fail ("a core runs too slowly");
      continue;
    }

    C->Status = ApCoreGood;                          // so far
  }
}

/** Build the stand-in for the operating system's start page. Returns the entry address. **/
STATIC
UINT64
MakeTestPage (
  IN BOOLEAN  Fallback
  )
{
  UINT8  *P;

  P = (UINT8 *)(UINTN)(mBlock + APB_OFF_TEST);
  CopyMem (P, ApBridgeTest, (UINTN)(ApBridgeTestEnd - ApBridgeTest));
  *(UINT64 *)(P + 0x20) = (UINTN)P + 0x30;
  *(UINT64 *)(P + 0x40) = CodeAddress (ApBridgeReport);
  Sync ((UINTN)P, EFI_PAGE_SIZE);
  return (UINTN)P + (Fallback ? 0x30 : 0x10);
}

/** Tell the watching core to leave and wait until it is off. mWatching stays TRUE if it does not. **/
STATIC
EFI_STATUS
StopWatcher (
  VOID
  )
{
  if (!mWatching) {
    return EFI_SUCCESS;
  }

  *Par32 (P_STOP) = 1;
  Sync ((UINTN)Par32 (P_GO), 0x40);
  if (WaitOff (mReport.Watcher) == MAX_UINT32) {
    return EFI_TIMEOUT;
  }

  mWatching = FALSE;
  return EFI_SUCCESS;
}

/** Start the watching core and wait until it watches. **/
STATIC
EFI_STATUS
StartWatcher (
  IN UINT32  Self
  )
{
  UINT64  T0;
  INT32   Error;

  mReport.Watcher = Self;
  BeforeStart (Self);
  Error           = (INT32)Psci (PSCI_CPU_ON64, mReport.Core[Self].Mpidr, CodeAddress (ApBridgeWatch), 0);
  if (Error != 0) {
    mReport.Core[Self].Psci   = Error;
    mReport.Core[Self].Stage  = 'W';
    mReport.Core[Self].Status = ApCoreNoStart;         // the caller can choose another one
    return EFI_DEVICE_ERROR;
  }

  mWatching = TRUE;                                    // from here on the core may be in our code, even if it is late
  T0        = Now ();
  do {
    Sync ((UINTN)Par32 (W_BASE), 0x80);
    if (*Par32 (W_STATE) == APB_STATE_WATCHING) {
      return EFI_SUCCESS;
    }
  } while (Now () - T0 < Ticks (APB_START_TIMEOUT_US));

  if (!EFI_ERROR (StopWatcher ())) {
    mReport.Core[Self].Status = ApCoreNoStart;
  }

  return EFI_TIMEOUT;
}

/**
  The whole hand-over with our own start page, in the order in which an operating system does it. Cores that do not
  arrive with their mailbox in x0 are marked ApCoreBridgeFailed.
**/
STATIC
EFI_STATUS
BridgeTest (
  IN UINT32   Self,
  IN UINT32   Others,
  IN BOOLEAN  Fallback
  )
{
  UINT32           i;
  UINT32           k;
  UINT32           Good;
  UINT64           Entry;
  UINT64           Written;
  UINT64           Called;
  UINT64           Arrived;
  UINT64           PassTime;
  volatile UINT64  *M;
  AP_CORE_STATUS   Result;
  EFI_STATUS       Status;
  BOOLEAN          First;

  ResetBlock (Self, Others, Fallback ? APB_FLAG_HOOK : 0);
  mStage = Fallback ? 'F' : 'B';
  Entry  = MakeTestPage (Fallback);
  Status = StartWatcher (Self);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  First = TRUE;
  Good  = 0;
  for (k = 0; k <= mReport.Cores; k++) {
    i = (k == mReport.Cores) ? Self : k;                      // the watching core comes last, as in the MADT
    if ((mReport.Core[i].Status != ApCoreGood) || ((k != mReport.Cores) && (i == Self))) {
      continue;
    }

    if (i == Self) {
      if (WaitOff (Self) == MAX_UINT32) { // it leaves by itself when its work is done
        (VOID)StopWatcher ();
        mReport.Core[Self].Status = ApCoreNotOffAgain;
        return EFI_TIMEOUT;
      }

      mWatching = FALSE;
    }

    M       = (volatile UINT64 *)Mailbox (i);
    Written = Now ();
    M[MB_ENTRY / 8] = Entry;
    Sync ((UINTN)M, 0x40);
    Result = StartAndWait (i, Entry, (UINTN)M, &Called, &Arrived);
    if ((Result == ApCoreGood) && (Record (R_REPORT, i)[RR_X0 / 8] != (UINTN)M)) {
      Result = ApCoreBridgeFailed;
    }

    if (Result != ApCoreGood) {
      if (!Fallback || (Result == ApCoreNotOffAgain)) {
        mReport.Core[i].Status = Result;
      }

      Status = EFI_DEVICE_ERROR;
    } else {
      Good++;
    }

    if (First && !Fallback) {
      Sync ((UINTN)Record (R_PASS, i), 1 << R_SHIFT);
      PassTime = Record (R_PASS, i)[RP_TIME / 8];             // not Arrived: ApBridgeWait lies between them
      Sync ((UINTN)Par32 (W_BASE), 0x80);
      mReport.SpottedNs = Span (Written, *Par64 (W_T_SEEN), 1000000000);
      mReport.PatchNs   = Span (*Par64 (W_T_SEEN), *Par64 (W_T_DONE), 1000000000);
      mReport.FirstNs   = (*Par64 (W_T_DONE) == 0) ? 0 : Span (*Par64 (W_T_DONE), PassTime, 1000000000);
    }

    First = FALSE;
  }

  if (mWatching && EFI_ERROR (StopWatcher ())) {
    return EFI_TIMEOUT;
  }

  Sync ((UINTN)Par32 (W_BASE), 0x80);
  if ((*Par32 (W_STATE) != APB_STATE_DONE) || (*Par32 (W_HOW) != (UINT32)(Fallback ? APB_HOW_HOOK : APB_HOW_POINTER))) {
    return EFI_DEVICE_ERROR;
  }

  return (Good == 0) ? EFI_DEVICE_ERROR : Status;
}

/** Keep MaxCores cores; choose the watching core: the last one that is kept, or one that is not needed at all. **/
STATIC
UINT32
Choose (
  IN  UINT32  MaxCores,
  OUT UINT32  *Self,
  OUT UINT32  *Others
  )
{
  UINT32  i;
  UINT32  Kept;
  UINT32  Last;
  UINT32  Spare;

  Kept  = 1;
  Last  = mBoot;
  Spare = mBoot;
  for (i = 0; i < mReport.Cores; i++) {
    if (mReport.Core[i].Status != ApCoreGood) {
      continue;
    }

    if ((MaxCores != 0) && (Kept >= MaxCores)) {
      mReport.Core[i].Status = ApCoreLeftOut;
      Spare                  = i;
      continue;
    }

    Kept++;
    Last = i;
  }

  *Self   = (Spare != mBoot) ? Spare : Last;
  *Others = (Spare != mBoot) ? Kept - 1 : Kept - 2;
  return Kept;
}

STATIC
VOID
SingleCore (
  IN CONST CHAR8  *Text
  )
{
  UINT32  i;

  if (Text != NULL) {
    mReport.Why = Text;
    Fail (Text);
  }

  for (i = 0; i < mReport.Cores; i++) {
    if (mReport.Core[i].Status == ApCoreGood) {
      mReport.Core[i].Status = ApCoreLeftOut;
    }
  }

  mReport.Mode = ApModeOff;
  WriteMadt ();
}

/** Where the marks go: 16 pixel squares in a row, away from the corner. Needs a frame buffer with 32 bit pixels. **/
STATIC
VOID
SetMarks (
  VOID
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL          *Gop;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  *Info;
  UINT64                                At;
  UINT32                                X;
  UINT32                                Y;

  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) || (Gop->Mode == NULL) ||
      (Gop->Mode->Info == NULL) || (Gop->Mode->FrameBufferBase == 0))
  {
    return;
  }

  Info = Gop->Mode->Info;
  X    = (Info->HorizontalResolution / 6) & ~3U;
  Y    = Info->VerticalResolution / 20;
  At   = (UINT64)Y * Info->PixelsPerScanLine * 4 + X * 4;
  if (((Info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor) &&
       (Info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor)) ||
      (X + 2 * APB_MARK_PIXELS * mReport.Cores > Info->HorizontalResolution) ||
      (At + (UINT64)APB_MARK_PIXELS * Info->PixelsPerScanLine * 4 > Gop->Mode->FrameBufferSize))
  {
    return;
  }

  *Par64 (P_MARK)      = Gop->Mode->FrameBufferBase + At;
  *Par32 (P_MARK_LINE) = Info->PixelsPerScanLine * 4;
  *Par32 (P_MARK_STEP) = 2 * APB_MARK_PIXELS * 4;
}

STATIC
VOID
PrepareLocked (
  IN UINT32  MaxCores,
  IN UINT32  MinMhz,
  IN UINT32  Options
  )
{
  UINT32      i;
  UINT32      Self;
  UINT32      Others;
  UINT32      Kept;
  UINT32      Round;
  BOOLEAN     Native;
  EFI_STATUS  Status;

  if (MaxCores == 1) {
    SingleCore ("one core was asked for");
    return;
  }

  if (((Psci (PSCI_VERSION, 0, 0, 0) & 0xFFFFFFFF) >= 0x80000000ULL) ||
      ((INT32)Psci (PSCI_AFFINITY_INFO64, MyAffinity (), 0, 0) != 0))
  {
    SingleCore ("no PSCI");
    return;
  }

  CopyMem ((VOID *)(UINTN)mBlock, ApBridgeCode, (UINTN)(ApBridgeCodeEnd - ApBridgeCode));
  ResetBlock (mBoot, 0, 0);
  mStage = 'P';
  InvalidateInstructionCacheRange ((VOID *)(UINTN)mBlock, APB_OFF_PARAM);
  ProbeCores (MinMhz);

  Native = TRUE;
  for (i = 0; i < mReport.Cores; i++) {
    if ((mReport.Core[i].Status == ApCoreGood) && !mReport.Core[i].KeepsContext) {
      Native = FALSE;
    }
  }

  Kept = Choose (MaxCores, &Self, &Others);
  if (Kept < 2) {
    SingleCore ("no other core works");
    return;
  }

  if (Native) {
    mReport.Mode = ApModeNative;
    WriteMadt ();
    return;
  }

  if (MyLevel () != 1) {
    SingleCore ("the bridge needs UEFI in EL1");
    return;
  }

  //
  // Test the real thing. When a core fails, take it out and test again with the others: the order has changed.
  //
  Status = EFI_DEVICE_ERROR;
  for (Round = 0; (Round < 3) && EFI_ERROR (Status); Round++) {
    if ((Kept < 2) || (Others == 0)) {
      SingleCore ("the bridge needs a second working core");
      return;
    }

    Status = BridgeTest (Self, Others, FALSE);
    if (mWatching) {
      SingleCore ("the watching core does not stop");
      return;
    }

    if (EFI_ERROR (Status)) {
      Fail ("a core did not come through the bridge");
      Kept = Choose (MaxCores, &Self, &Others);
    }
  }

  if (EFI_ERROR (Status)) {
    SingleCore ("the bridge does not work here");
    return;
  }

  if (mReport.FirstNs < APB_MIN_FIRST_NS) {
    SingleCore ("cores start too fast for the bridge");
    return;
  }

  // The operating system starts the watching core after all the others. By then PSCI has to call it OFF, or CPU_ON
  // fails. ApBridgeWait holds the others until then, but not for ever.
  //
  Sync ((UINTN)Par32 (W_BASE), 0x80);
  mReport.FreeUs = Span (*Par64 (W_T_DONE), *Par64 (W_T_END), 1000000) + mSlowest[Self];
  if ((mReport.Core[Self].Status == ApCoreGood) && (mReport.FreeUs > ((1000000 >> APB_WAIT_SHIFT) / 2))) {
    mReport.Core[Self].Status = ApCoreLeftOut;
    Kept--;
    Fail ("the watching core powers off too slowly");
  }

  mReport.Fallback = (BOOLEAN)(((Options & AP_BRIDGE_FLAG_NO_FALLBACK) == 0) &&
                               !EFI_ERROR (BridgeTest (Self, Others, TRUE)));
  if (mWatching || (mReport.Core[Self].Status == ApCoreNotOffAgain)) {
    SingleCore ("the watching core does not stop");
    return;
  }

  //
  // For the operating system.
  //
  ResetBlock (Self, Others, mReport.Fallback ? APB_FLAG_HOOK : 0);
  if ((Options & AP_BRIDGE_FLAG_MARKS) != 0) {
    SetMarks ();
    Sync ((UINTN)Par64 (P_MARK), 0x40);
  }

  mStage            = 'W';
  *Par32 (P_EXPECT) = Kept - 1;
  *Par64 (P_T_ARM)  = Now ();
  Sync ((UINTN)Par32 (P_GO), 0x40);
  if (EFI_ERROR (StartWatcher (Self))) {
    SingleCore ("the watching core did not start again");
    return;
  }

  mReport.Mode = ApModeBridge;
  WriteMadt ();
  DEBUG ((DEBUG_INFO, "ApBridge: %u cores, core %u watches\n", Kept, Self));
}

/** The block has not been touched yet: is there a record of the last run in it? **/
STATIC
VOID
ReadLastRun (
  VOID
  )
{
  AP_BRIDGE_LAST_RUN  *L;
  volatile UINT64     *R;
  UINT64              Check;
  UINT64              Ebs;
  UINT64              Freq;
  UINT64              First;
  UINT64              Last;
  UINT32              Count;
  UINT32              i;

  L     = &mReport.Last;
  Count = *Par32 (P_COUNT);
  if ((*Par32 (P_MAGIC) != APB_MAGIC) || (Count < 2) || (Count > APB_MAX_CORES) || (*Par64 (P_T_ARM) == 0) ||
      (*Par32 (P_CRC) != ParameterCrc ()))
  {
    return;
  }

  Freq        = mFreq;
  mFreq       = *Par64 (P_FREQ);
  if (mFreq != Freq) {
    mFreq = Freq;
    return;
  }

  Ebs         = *Par64 (P_T_EBS);
  L->LeftUefi = (BOOLEAN)(Ebs != 0);
  L->Expected = *Par32 (P_EXPECT);
  L->State    = *Par32 (W_STATE);
  if (L->State != APB_STATE_WATCHING) {
    Check = APB_CHECK;
    for (i = 0; i < 16; i++) {
      Check ^= *Par64 (W_BASE + i * 8);
    }

    if (Check != 0) {
      if (L->State != APB_STATE_HOOKING) {
        return;                                       // the memory did not survive
      }
    }

    L->How     = *Par32 (W_HOW);
    L->Entry   = *Par64 (W_ENTRY);
    L->SeenMs  = Span (Ebs, *Par64 (W_T_SEEN), 1000);
    L->PatchNs = Span (*Par64 (W_T_SEEN), *Par64 (W_T_DONE), 1000000000);
    for (i = 0; i < 4; i++) {
      L->Insn[i] = *Par32 (W_INSN + i * 4);
    }
  }

  First = MAX_UINT64;
  Last  = 0;
  for (i = 0; i < Count; i++) {
    if (*(volatile UINT64 *)(Mailbox (i) + MB_ENTRY) != 0) {
      L->Asked |= 1U << i;
      if (L->Entry == 0) {
        L->Entry = *(volatile UINT64 *)(Mailbox (i) + MB_ENTRY);  // the watching core did not take it: what was it?
      }
    }

    R = Record (R_PASS, i);
    if ((R[0] != 0) && ((R[0] ^ R[1] ^ R[2] ^ R[3]) == APB_CHECK)) {
      L->Passed++;
      L->Came     |= 1U << i;
      L->CameUs[i] = Span (*Par64 (W_T_DONE), R[1], 1000000);
      First        = MIN (First, R[1]);
      Last         = MAX (Last, R[1]);
    }
  }

  if (L->Passed != 0) {
    L->FirstNs = Span (*Par64 (W_T_DONE), First, 1000000000);
    L->LastMs  = Span (Ebs, Last, 1000);
  }

  L->Valid = TRUE;
}

/**
  Get the memory for the bridge and read what the last run left there.

  ACPI NVS: the operating system never uses it and saves and restores it when it hibernates. It has to, because the
  redirected start page is restored as well and leads here. For the same reason the address should be the same on every
  boot (AP_BRIDGE_BASE_HINT). A platform may add that piece of RAM later than this driver starts, so if it is not there
  yet, the first caller of the protocol tries again; only then any other place will do.
**/
STATIC
BOOLEAN
GetMemory (
  IN BOOLEAN  Anywhere
  )
{
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  Address;

  if (mBlock != 0) {
    return TRUE;
  }

  Status  = EFI_NOT_FOUND;
  Address = AP_BRIDGE_BASE_HINT;
  if (Address != 0) {
    Status = gBS->AllocatePages (AllocateAddress, EfiACPIMemoryNVS, APB_PAGES, &Address);
  }

  if (EFI_ERROR (Status) && Anywhere) {
    Address = 0xFFFFFFFF;                             // below 4 GB: every parser of the MADT can handle that
    Status  = gBS->AllocatePages (AllocateMaxAddress, EfiACPIMemoryNVS, APB_PAGES, &Address);
  }

  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  mBlock        = Address;
  mReport.Block = Address;
  Sync ((UINTN)mBlock, EFI_PAGES_TO_SIZE (APB_PAGES));
  ReadLastRun ();
  ZeroMem ((VOID *)(UINTN)mBlock, EFI_PAGES_TO_SIZE (APB_PAGES));
  Sync ((UINTN)mBlock, EFI_PAGES_TO_SIZE (APB_PAGES));
  return TRUE;
}

STATIC
EFI_STATUS
EFIAPI
ApBridgePrepare (
  IN AP_BRIDGE_PROTOCOL  *This,
  IN UINT32              MaxCores,
  IN UINT32              MinMhz,
  IN UINT32              Flags
  )
{
  EFI_TPL     OldTpl;
  EFI_STATUS  Status;
  UINT64      T0;

  if (!GetMemory (TRUE)) {
    mReport.Text   = "no memory for the bridge";
    mReport.Status = EFI_OUT_OF_RESOURCES;
    return mReport.Status;
  }

  mReport.Text      = NULL;
  mReport.Why       = NULL;
  mReport.ForOs     = 1;
  mReport.SpottedNs = 0;
  mReport.PatchNs   = 0;
  mReport.FirstNs   = 0;
  mReport.FreeUs    = 0;
  mReport.Fallback  = FALSE;
  Status            = FindRam ();
  if (EFI_ERROR (Status)) {
    Fail ("no memory map");
    mReport.Status = Status;
    return Status;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);                // nobody else may start or stop cores meanwhile
  T0     = Now ();
  if (EFI_ERROR (StopWatcher ())) {
    SingleCore ("the watching core does not stop");   // its orders are to leave: nobody would help the other cores
    gBS->RestoreTPL (OldTpl);
    mReport.Status = EFI_TIMEOUT;
    return EFI_TIMEOUT;
  }

  mReport.Mode = ApModeOff;
  Status       = ReadTables ();
  if (!EFI_ERROR (Status)) {
    PrepareLocked (MaxCores, MinMhz, Flags);
    if (mReport.Text == NULL) {
      mReport.Text = (mReport.Mode == ApModeNative) ? "the firmware keeps the context, no bridge needed" : "all cores ready";
    }
  }

  mReport.TestMs = Span (T0, Now (), 1000);
  gBS->RestoreTPL (OldTpl);
  mReport.Status = Status;
  return Status;
}

/**
  The clock of one core, see ApBridge.h. Like the self test: start it, let it measure itself, wait until it is off.
**/
STATIC
EFI_STATUS
EFIAPI
ApBridgeMeasureClock (
  IN  AP_BRIDGE_PROTOCOL  *This,
  IN  UINT64              Mpidr,
  IN  UINT32              WarmupUs,
  OUT UINT32              *Mhz
  )
{
  EFI_TPL           OldTpl;
  EFI_STATUS        Status;
  UINT32            i;
  UINT64            Called;
  UINT64            Arrived;
  volatile UINT64   *R;

  if ((Mhz == NULL) || (WarmupUs > APB_START_TIMEOUT_US / 2)) {
    return EFI_INVALID_PARAMETER;
  }

  *Mhz = 0;
  if (!GetMemory (TRUE)) {
    return EFI_OUT_OF_RESOURCES;
  }

  mReport.Text = NULL;
  mReport.Why  = NULL;
  Status       = FindRam ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  Status = StopWatcher ();
  if (!EFI_ERROR (Status)) {
    mReport.Mode = ApModeOff;
    Status       = ReadTables ();
  }

  if (EFI_ERROR (Status)) {
    gBS->RestoreTPL (OldTpl);
    return Status;
  }

  SingleCore (NULL);                                  // the cores have to be prepared again after this
  for (i = 0; (i < mReport.Cores) && (mReport.Core[i].Mpidr != Mpidr); i++) {
  }

  if ((i == mReport.Cores) || (i == mBoot)) {
    Status = EFI_NOT_FOUND;
  } else if (((Psci (PSCI_VERSION, 0, 0, 0) & 0xFFFFFFFF) >= 0x80000000ULL) ||
             ((INT32)Psci (PSCI_AFFINITY_INFO64, Mpidr, 0, 0) != PSCI_OFF))
  {
    Status = EFI_NOT_READY;
  } else {
    CopyMem ((VOID *)(UINTN)mBlock, ApBridgeCode, (UINTN)(ApBridgeCodeEnd - ApBridgeCode));
    ResetBlock (mBoot, 0, 0);
    InvalidateInstructionCacheRange ((VOID *)(UINTN)mBlock, APB_OFF_PARAM);
    mStage             = 'M';
    *Par32 (P_METER)   = 1;
    *Par64 (P_WARMUP)  = Ticks (WarmupUs);
    *Par64 (P_MEASURE) = Ticks (APB_CLOCK_US);
    Sync ((UINTN)mBlock + APB_OFF_PARAM, 0x80);
    Status = EFI_DEVICE_ERROR;
    if (StartAndWait (i, CodeAddress (ApBridgeProbe), 0, &Called, &Arrived) == ApCoreGood) {
      R = Record (R_REPORT, i);
      if (R[RR_TICKS / 8] != 0) {
        *Mhz   = (UINT32)DivU64x32 (DivU64x64Remainder (MultU64x64 (R[RR_ADDS / 8], mFreq), R[RR_TICKS / 8], NULL), 1000000);
        Status = EFI_SUCCESS;
      }
    }
  }

  mReport.Text = "not prepared";
  gBS->RestoreTPL (OldTpl);
  return Status;
}

STATIC
CONST AP_BRIDGE_REPORT *
EFIAPI
ApBridgeGetReport (
  IN AP_BRIDGE_PROTOCOL  *This
  )
{
  (VOID)GetMemory (TRUE);
  return &mReport;
}

STATIC AP_BRIDGE_PROTOCOL  mProtocol = {
  AP_BRIDGE_PROTOCOL_REVISION,
  ApBridgePrepare,
  ApBridgeGetReport,
  ApBridgeMeasureClock
};

// ------------------------------------------------------------------------------------------------- entry, hand-over

STATIC
VOID
EFIAPI
OnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (!mWatching) {
    return;
  }

  *Par64 (P_T_EBS) = Now ();
  *Par32 (P_GO)    = 1;                               // from now on the watching core has a time limit
  Sync ((UINTN)Par32 (P_GO), 0x40);
}

EFI_STATUS
EFIAPI
ApBridgeDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS       Status;
  EFI_EVENT        Event;
  STATIC EFI_GUID  Guid = AP_BRIDGE_PROTOCOL_GUID;

  ASSERT ((UINTN)(ApBridgeCodeEnd - ApBridgeCode) <= APB_OFF_PARAM);
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (mFreq));
  if (mFreq == 0) {
    return EFI_UNSUPPORTED;
  }

  (VOID)GetMemory (FALSE);
  mReport.Text  = "not prepared";
  mReport.ForOs = 1;
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnExitBootServices, NULL, &gEfiEventExitBootServicesGuid,
                               &Event);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return gBS->InstallMultipleProtocolInterfaces (&ImageHandle, &Guid, &mProtocol, NULL);
}
