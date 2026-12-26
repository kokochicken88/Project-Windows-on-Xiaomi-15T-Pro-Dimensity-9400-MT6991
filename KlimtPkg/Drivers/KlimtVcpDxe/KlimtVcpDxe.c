/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtVcpDxe v0.1 - starts the video decoder's two cores for Windows (pIMP video decode, step V3).

  The phone's secure firmware only accepts the calls that start the VCP and the MMUP from EL1, and only while UEFI still
  runs there.  So this driver does it in its ReadyToBoot callback, at a higher priority (TPL_NOTIFY) than every other
  ReadyToBoot callback of the tree, and then leaves both cores running:
    1. reserve 128 MB (type "reserved": Windows leaves it alone), shared between the cores and the CPU
    2. switch on the secure half of the multimedia address unit, start MMUP and VCP          (same steps as the test build vcp13)
    3. switch on the bandwidth hardware, tell the VCP the bandwidth rules
    4. give the decoder's power and clocks back: idle it uses nothing, KlimtGpu.sys switches it on when a video starts
    5. write down for Windows what was done (VH_HANDOFF at pool + 0x300000, the text log behind it)
  All of it takes about 0.2 s.  Nothing is decoded here and no file is read or written.
  When something fails Windows starts as always; KlimtGpu.sys then reports "no video decoder" with the number of the step.
**/

#include <PiDxe.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/PrintLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/Cpu.h>
#include <Protocol/KlimtDiag.h>

#define SPM_VCP_PWR           0x1C004E60ULL
#define MMSMMU                0x30800000ULL
#define SMC_VCP_CONTROL       0xC200052CULL
#define SMC_MM_ADDRESS_UNIT   0xC2000514ULL              // argument 1: 0x800 | unit << 8 (0 = multimedia) | command
#define TEXT_SIZE             0x40000U
#define REPORT_100NS          (15ULL * 1000 * 1000)      // the lines for the screen and the log file, 1.5 s later

STATIC UINT32  VhRd (UINT64 A);
STATIC VOID    VhWr (UINT64 A, UINT32 V);
STATIC UINT8   *VhPtr (UINT64 Pa);
STATIC UINT64  VhAlloc (UINT64 Len, BOOLEAN VcpVisible);
STATIC UINT64  VhUs (VOID);
STATIC VOID    VhDelay (UINT32 Us);
STATIC UINT64  VhSmc (UINT32 Op, UINT32 Arg);
STATIC UINT64  VhMap (UINT32 Cmd, UINT64 *Out);
STATIC BOOLEAN VhPlaceFirmware (VOID);
STATIC VOID    VhSync (VOID);
STATIC VOID    VhSave (VOID);
STATIC VOID EFIAPI  VhLog (UINT32 Color, CONST CHAR8 *Fmt, ...);
STATIC VOID    VhStep (UINT32 N, CONST CHAR8 *Desc);

#pragma GCC diagnostic ignored "-Wunused-function"          // the two headers also hold the decoding part
#include "KlimtVcpGuard.h"
#include "KlimtVdecHost.h"

STATIC CONST EFI_GUID         mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC EFI_EVENT              mRtbEvent      = NULL;
STATIC EFI_EVENT              mReport        = NULL;
STATIC CHAR8                  *mText         = NULL;       // complete log
STATIC UINT32                 mTextLen       = 0;
STATIC UINT64                 mTimerHz       = 0;
STATIC UINT64                 mPool          = 0;          // 0 = not allocated
STATIC UINT32                 mStatus        = 0;          // 0 = both cores run for Windows
STATIC UINT32                 mTookUs        = 0;
STATIC UINT32                 mStep          = 0;
STATIC BOOLEAN                mCoresOn       = FALSE;
STATIC CHAR8                  mLines[8][158];              // for the screen
STATIC UINT32                 mColor[8];
STATIC UINT32                 mLineN         = 0;

// ------------------------------------------------------------------------------------------------ platform functions

STATIC UINT32 VhRd (UINT64 A) { return VgRd32 (A); }
STATIC VOID   VhWr (UINT64 A, UINT32 V) { VgWr32 (A, V); }
STATIC UINT8  *VhPtr (UINT64 Pa) { return (UINT8 *)(UINTN)Pa; }
STATIC VOID   VhSync (VOID) { __asm__ volatile ("dsb sy\n isb" : : : "memory"); }
STATIC VOID   VhDelay (UINT32 Us) { gBS->Stall (Us); }

STATIC
UINT64
VhUs (
  VOID
  )
{
  UINT64  T;

  if (mTimerHz == 0) {
    __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (mTimerHz));
    if (mTimerHz == 0) {
      mTimerHz = 13000000;
    }
  }

  __asm__ volatile ("isb\n mrs %0, cntvct_el0" : "=r" (T));
  return (T / mTimerHz) * 1000000 + (T % mTimerHz) * 1000000 / mTimerHz;
}

STATIC
UINT64
VhSmc (
  IN UINT32  Op,
  IN UINT32  Arg
  )
{
  UINT64  R;

  R = VgSmc (SMC_VCP_CONTROL, Op, Arg, 0, 0, 0, 0);
  if ((Op == VH_OP_VCP_REL) && (R == 0)) {
    mCoresOn = TRUE;
  }

  return R;
}

STATIC
UINT64
VhMap (
  IN  UINT32  Cmd,
  OUT UINT64  *Out OPTIONAL
  )
{
  UINT64  R;

  R = VgSmc (SMC_MM_ADDRESS_UNIT, 0x800 | Cmd, 0, 0, 0, 0, 0);
  if (Out != NULL) {
    CopyMem (Out, mVgOut, sizeof (mVgOut));
  }

  return R;
}


/** Everything goes into the text for Windows; red lines are also kept for the screen (printed later, see OnReport). **/
STATIC
VOID
EFIAPI
VhLog (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[400];
  VA_LIST  Args;
  UINT64   T;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  if ((mText != NULL) && (mTextLen + 460 < TEXT_SIZE)) {
    T         = VhUs ();
    mTextLen += (UINT32)AsciiSPrint (mText + mTextLen, 460, "[%5u.%06u] %a%a\r\n", (UINT32)(T / 1000000), (UINT32)(T % 1000000),
                  (Color == VH_RED) ? "!! " : (Color == VH_GREEN) ? "OK " : "", Buf);
  }

  if ((Color == VH_RED) && (mLineN < ARRAY_SIZE (mLines) - 1)) {
    AsciiSPrint (mLines[mLineN], sizeof (mLines[0]), "VCP1 %a", Buf);
    mColor[mLineN++] = Color;
  }
}

STATIC VOID VhSave (VOID) { }

STATIC
VOID
VhStep (
  IN UINT32       N,
  IN CONST CHAR8  *Desc
  )
{
  mStep   = N;
  mVgStep = (UINT16)N;
  VhLog (VH_CYAN, "--- step %u: %a", N, Desc);
}

/** Called by the guard once per refused page and direction. **/
STATIC
VOID
VgReport (
  IN CONST VG_BAD  *B
  )
{
  VhLog (VH_RED, "register %a of %08lx refused (value %08x, syndrome %08x, step %u)", (B->Write != 0) ? "write" : "read", B->Addr,
    B->Val, B->Syndrome, B->Step);
}

STATIC VOID VgFirst (IN UINT64 Addr, IN BOOLEAN Write) { }

STATIC
BOOLEAN
MapWc (
  IN UINT64   Pa,
  IN UINT64   Len,
  IN BOOLEAN  Wc
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Desc;

  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)Pa, (UINTN)Len);
  Status = gDS->SetMemorySpaceAttributes (Pa, Len, Wc ? EFI_MEMORY_WC : EFI_MEMORY_WB);
  if ((Status == EFI_UNSUPPORTED) && !EFI_ERROR (gDS->GetMemorySpaceDescriptor (Pa, &Desc))) {
    (VOID)gDS->SetMemorySpaceCapabilities (Pa, Len, Desc.Capabilities | EFI_MEMORY_WC | EFI_MEMORY_WB);     // was not announced for this range
    Status = gDS->SetMemorySpaceAttributes (Pa, Len, Wc ? EFI_MEMORY_WC : EFI_MEMORY_WB);
  }

  if (EFI_ERROR (Status)) {
    VhLog (VH_RED, "memory type change at %lx failed: %r", Pa, Status);
    return FALSE;
  }

  if (Wc) {
    InvalidateDataCacheRange ((VOID *)(UINTN)Pa, (UINTN)Len);
  }

  return TRUE;
}

/** No decoder instance is opened here, so the firmware never asks for memory. **/
STATIC UINT64  VhAlloc (IN UINT64 Len, IN BOOLEAN VcpVisible) { return 0; }

/** The second attempt of VhBoot works without the copies at the plain address (vcp10 showed that they are not used). **/
STATIC BOOLEAN VhPlaceFirmware (VOID) { return FALSE; }

STATIC
BOOLEAN
Reserve (
  VOID
  )
{
  EFI_PHYSICAL_ADDRESS  Pa;

  for (Pa = VH_POOL_FIRST; Pa <= VH_POOL_LAST; Pa += 0x01000000ULL) {
    if (!EFI_ERROR (gBS->AllocatePages (AllocateAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (VH_POOL_SIZE), &Pa))) {
      mPool = Pa;
      break;
    }
  }

  if (mPool == 0) {
    VhLog (VH_RED, "no free 128 MB block for the shared data at %lx..", VH_POOL_FIRST);
    return FALSE;
  }

  if (!MapWc (mPool, VH_POOL_SIZE, TRUE)) {
    gBS->FreePages (mPool, EFI_SIZE_TO_PAGES (VH_POOL_SIZE));
    mPool = 0;
    return FALSE;
  }

  ZeroMem ((VOID *)(UINTN)(mPool + VH_HO_OFS), 0x1000);       // an old block of the boot before must not be believed
  mVh.Area = mPool;
  VhLog (VH_GREEN, "reserved: shared data %lx (%u MB)", mPool, VH_POOL_SIZE >> 20);
  return TRUE;
}

/** 0 = the cores can be started. **/
STATIC
UINT32
Survey (
  VOID
  )
{
  UINT32  Pwr, Cr0, Gbpa;

  Pwr = VhRd (SPM_VCP_PWR);
  if ((Pwr >> 30) != 3) {
    VhLog (VH_RED, "the VCP has no power (%08x)", Pwr);
    return 92;
  }

  Cr0  = VhRd (MMSMMU + 0x20);
  Gbpa = VhRd (MMSMMU + 0x44);
  if (((Cr0 & 1) != 0) || ((Gbpa & (1U << 20)) != 0)) {
    VhLog (VH_RED, "the multimedia address unit is in use (cr0 %x, gbpa %x)", Cr0, Gbpa);
    return 92;
  }

  if ((VhRd (VH_SRAM) != 0x0001A0B5) || (VhRd (VH_SRAM + 0x2D000) != 0x0001A0B5)) {
    VhLog (VH_RED, "no loader in the VCP's memory (%08x %08x)", VhRd (VH_SRAM), VhRd (VH_SRAM + 0x2D000));
    return 93;
  }

  return 0;
}

STATIC
VOID
HandOver (
  VOID
  )
{
  VH_HANDOFF  *H;
  UINT32      n;

  n = MIN (mTextLen, VH_HO_TEXT_MAX);
  CopyMem ((VOID *)(UINTN)(mPool + VH_HO_TEXT), mText, n);
  H = (VH_HANDOFF *)(UINTN)(mPool + VH_HO_OFS);
  ZeroMem (H, sizeof (*H));
  H->Magic     = VH_HO_MAGIC;
  H->Version   = VH_HO_VERSION;
  H->Size      = sizeof (*H);
  H->Status    = mStatus;
  H->Pool      = mPool;
  H->PoolSize  = VH_POOL_SIZE;
  H->Area      = mVh.Area;
  H->Flags     = (mVh.BwOn ? VH_HO_F_BW : 0) | (mVh.RulesOn ? VH_HO_F_RULES : 0) | (mVh.PwrHeld ? VH_HO_F_HELD : 0);
  H->ReadyMask = mVh.ReadyMask;
  H->LogPos    = mVh.LogPos;
  H->SupBits   = mVh.SupBits;
  H->PwrBits   = mVh.PwrBits;
  H->ClkBits   = mVh.ClkBits;
  H->El        = VgEl ();
  H->Us        = mTookUs;
  H->Refused   = mVgBads;
  H->TextLen   = n;
  AsciiStrCpyS (H->Tag, sizeof (H->Tag), "VcpDxe 0.1");
  H->Sum = 0;
  H->Sum = 0 - VhHandoffSum (H);
  VhSync ();
}

/** The lines for the screen and the log file, at normal priority. **/
STATIC
VOID
EFIAPI
OnReport (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  KLIMT_DIAG_PROTOCOL  *Diag;
  UINT32               i;

  gBS->CloseEvent (Event);
  if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&Diag)) ||
      (Diag->Revision < KLIMT_DIAG_PROTOCOL_REVISION) || (Diag->PrintLine == NULL))
  {
    return;
  }

  for (i = 0; i < mLineN; i++) {
    Diag->PrintLine (mColor[i], mLines[i]);
  }
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT64  T0;

  gBS->CloseEvent (Event);
  T0    = VhUs ();
  mText = AllocatePool (TEXT_SIZE);
  VgInit ();
  VhLog (VH_WHITE, "KlimtVcpDxe V0.1: start the video decoder's cores for Windows, EL%u, guard %a%a", VgEl (), mVgHaveSErr ? "+" : "-",
    mVgHaveSync ? "+" : "-");
  if (!Reserve ()) {
    mStatus = 94;
  } else if (VgEl () != 1) {
    VhLog (VH_RED, "UEFI already runs at EL%u, the secure firmware refuses VCP control from there", VgEl ());
    mStatus = 90;
  } else {
    mStatus = Survey ();
    if ((mStatus == 0) && !VhBoot (NULL, 0)) {
      mStatus = ((mVh.ReadyMask & 1) == 0) ? 95 : 96;
      VhLog (VH_RED, "the firmware did not start (ready mask %x)", mVh.ReadyMask);
      VhCores ();
      VhFwLog ();
    }

    if ((mStatus == 0) && !mVh.RulesOn) {
      VhLog (VH_YELLOW, "the VCP did not take the bandwidth rules: 8K will be slow");
    }

    if ((mStatus == 0) && mVh.PwrHeld) {
      VhReleasePower (0);
      if (mVh.PwrBits != 0) {
        VhLog (VH_YELLOW, "decoder power not given back completely");
      }
    }
  }

  if ((mStatus == 0) && (mVgBads != 0)) {
    mStatus = 97;                                            // Windows has no guard: a refused register would stop it
  }

  mTookUs = (UINT32)(VhUs () - T0);
  VhLog ((mStatus == 0) ? VH_GREEN : VH_RED, "KlimtVcpDxe result %u after %u ms (0 = both cores run)", mStatus, mTookUs / 1000);
  if (mPool != 0) {
    HandOver ();
  }

  VgExit ();
  if (mStatus == 0) {
    AsciiSPrint (mLines[mLineN], sizeof (mLines[0]), "VCP1 DRV V0.1: video decoder cores run for Windows, %u ms, shared data %lx",
      mTookUs / 1000, mPool);
    mColor[mLineN++] = VH_GREEN;
  }

  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReport, NULL, &mReport))) {
    gBS->SetTimer (mReport, TimerRelative, REPORT_100NS);
  }
}

EFI_STATUS
EFIAPI
KlimtVcpDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtbEvent);
}
