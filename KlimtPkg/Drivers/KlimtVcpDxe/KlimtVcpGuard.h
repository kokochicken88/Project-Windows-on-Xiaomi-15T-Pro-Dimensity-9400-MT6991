/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtVcpGuard v0.14 - register accesses that survive being refused (pIMP video decode).

  On this chip an access that the protection unit (DEVAPC) refuses comes back to the CPU as an SError, an asynchronous
  exception that EDK2 answers with "print one line and stop for ever" (an early test build froze the phone like that).  Here every
  register access runs with SError masked and is followed by DSB + ESB; ESB moves a pending SError into DISR_EL1.  So the
  driver knows the exact address, logs it and goes on.
  Second line of defence, two exception handlers: a load that aborts synchronously is skipped, and an SError that arrives
  later than the ESB (or is handed on by EL2 / EL3) is counted instead of stopping the phone.

  The including file provides:
    VOID VgReport (CONST VG_BAD *B);                 called once per refused 4 KB page and direction
    VOID VgFirst (UINT64 Addr, BOOLEAN Write);       called before the first access to every 4 KB page: if that access
                                                     hangs the bus, this address is the last thing on the screen
**/
#ifndef KLIMT_VCP_GUARD_H_
#define KLIMT_VCP_GUARD_H_

#define VG_MAX_BAD        24
#define VG_STORM          200                    // this many late SErrors: keep SError masked from then on
#define VG_PSTATE_A       0x100
#define VG_KIND_ESB       1
#define VG_KIND_SYNC      2
#define VG_KIND_LATE      3
#define VG_VIO_VCP        0x31AD5000ULL          // violation record of that unit
#define VG_VIO_INFRA      0x14401000ULL          // the same for the main bus

typedef struct {
  UINT64    Addr;
  UINT32    Val;
  UINT32    Syndrome;
  UINT32    Count;
  UINT16    Step;
  UINT8     Write;
  UINT8     Kind;
} VG_BAD;

STATIC VOID  VgReport (CONST VG_BAD *B);
STATIC VOID  VgFirst (UINT64 Addr, BOOLEAN Write);

#define VG_MAX_SEEN       192
STATIC UINT32                 mVgSeen[VG_MAX_SEEN];    // page number * 2 + write
STATIC UINT32                 mVgSeens     = 0;
STATIC UINT32                 mVgSeenLast  = 0;

STATIC EFI_CPU_ARCH_PROTOCOL  *mVgCpu = NULL;
STATIC VG_BAD                 mVgBad[VG_MAX_BAD];
STATIC UINT32                 mVgBads      = 0;
STATIC UINT16                 mVgStep      = 0;
STATIC BOOLEAN                mVgRas       = FALSE;
STATIC BOOLEAN                mVgHaveSErr  = FALSE;
STATIC BOOLEAN                mVgHaveSync  = FALSE;
STATIC volatile UINT32        mVgLate      = 0;
STATIC volatile UINT64        mVgLateEsr   = 0;
STATIC volatile UINT64        mVgLateElr   = 0;
STATIC volatile UINT32        mVgSyncs     = 0;
STATIC UINT32                 mVgLateOwn   = 0;        // late ones that were matched to one of our accesses
STATIC volatile UINT64        mVgSyncEsr   = 0;
STATIC UINT32                 mVgStray     = 0;        // errors that belong to no register access of ours
STATIC UINT64                 mVgStraySyn  = 0;
STATIC UINT64                 mVgOut[3];                // x1..x3 of the last call to the secure firmware

// VG-ASM-BEGIN
//
// UINT64 VgLoad32 (UINTN Addr);  VOID VgStore32 (UINTN Addr, UINT32 Val);
// VgLoadInsn and VgStoreInsn are the only two instructions whose synchronous abort is skipped.
//
__asm__ (
  "  .text\n"
  "  .balign 4\n"
  "  .globl VgLoad32\n"
  "  .hidden VgLoad32\n"
  "  .type VgLoad32, %function\n"
  "VgLoad32:\n"
  "  .globl VgLoadInsn\n"
  "  .hidden VgLoadInsn\n"
  "VgLoadInsn:\n"
  "  ldr  w0, [x0]\n"
  "  ret\n"
  "  .size VgLoad32, . - VgLoad32\n"
  "  .globl VgStore32\n"
  "  .hidden VgStore32\n"
  "  .type VgStore32, %function\n"
  "VgStore32:\n"
  "  .globl VgStoreInsn\n"
  "  .hidden VgStoreInsn\n"
  "VgStoreInsn:\n"
  "  str  w1, [x0]\n"
  "  ret\n"
  "  .size VgStore32, . - VgStore32\n"
  );

extern UINT64  VgLoad32 (UINTN Addr);
extern VOID    VgStore32 (UINTN Addr, UINT32 Val);
extern CHAR8   VgLoadInsn[];
extern CHAR8   VgStoreInsn[];

STATIC
UINT64
VgMask (
  VOID
  )
{
  UINT64  Daif;

  __asm__ volatile ("mrs %0, daif\n msr daifset, #4\n isb" : "=r" (Daif) : : "memory");
  return Daif;
}

STATIC
VOID
VgUnmask (
  IN UINT64  Daif
  )
{
  __asm__ volatile ("msr daif, %0\n isb" : : "r" (Daif) : "memory");
}

/** Completes the access before it.  Returns the syndrome of the SError it caused (bit 31 set), else 0. **/
STATIC
UINT64
VgTake (
  VOID
  )
{
  UINT64  D;

  D = 0;
  __asm__ volatile ("dsb sy\n hint #16\n isb" : : : "memory");                   // DSB, ESB
  if (mVgRas) {
    __asm__ volatile ("mrs %0, s3_0_c12_c1_1" : "=r" (D));                       // DISR_EL1
    if (D != 0) {
      __asm__ volatile ("msr s3_0_c12_c1_1, xzr\n isb" : : : "memory");
    }
  }

  return D;
}

STATIC
BOOLEAN
VgCpuHasRas (
  VOID
  )
{
  UINT64  P;

  __asm__ volatile ("mrs %0, id_aa64pfr0_el1" : "=r" (P));
  return (BOOLEAN)(((P >> 28) & 0xF) != 0);
}

STATIC
UINT32
VgEl (
  VOID
  )
{
  UINT64  E;

  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (E));
  return (UINT32)((E >> 2) & 3);
}

STATIC
UINT64
VgSmc (
  IN UINT64  A0,
  IN UINT64  A1,
  IN UINT64  A2,
  IN UINT64  A3,
  IN UINT64  A4,
  IN UINT64  A5,
  IN UINT64  A6
  )
{
  register UINT64  x0 __asm__ ("x0") = A0;
  register UINT64  x1 __asm__ ("x1") = A1;
  register UINT64  x2 __asm__ ("x2") = A2;
  register UINT64  x3 __asm__ ("x3") = A3;
  register UINT64  x4 __asm__ ("x4") = A4;
  register UINT64  x5 __asm__ ("x5") = A5;
  register UINT64  x6 __asm__ ("x6") = A6;
  register UINT64  x7 __asm__ ("x7") = 0;

  __asm__ volatile ("dsb sy\n smc #0"
                    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3), "+r" (x4), "+r" (x5), "+r" (x6), "+r" (x7)
                    :
                    : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
  mVgOut[0] = x1;
  mVgOut[1] = x2;
  mVgOut[2] = x3;
  return x0;
}

// VG-ASM-END

STATIC
VOID
EFIAPI
VgOnSError (
  IN CONST EFI_EXCEPTION_TYPE  Type,
  IN CONST EFI_SYSTEM_CONTEXT  Ctx
  )
{
  mVgLate++;
  mVgLateEsr = Ctx.SystemContextAArch64->ESR;
  mVgLateElr = Ctx.SystemContextAArch64->ELR;
  if (mVgLate > VG_STORM) {
    Ctx.SystemContextAArch64->SPSR |= VG_PSTATE_A;
  }
}

STATIC
VOID
EFIAPI
VgOnSync (
  IN CONST EFI_EXCEPTION_TYPE  Type,
  IN CONST EFI_SYSTEM_CONTEXT  Ctx
  )
{
  EFI_SYSTEM_CONTEXT_AARCH64  *C;

  C = Ctx.SystemContextAArch64;
  if ((C->ELR == (UINT64)(UINTN)VgLoadInsn) || (C->ELR == (UINT64)(UINTN)VgStoreInsn)) {
    mVgSyncs++;
    mVgSyncEsr = C->ESR;
    C->X0      = 0;
    C->ELR    += 4;
    return;
  }

  //
  // Not our access.  Hand the vector back: the instruction faults again and EDK2 reports it as usual.
  //
  (VOID)mVgCpu->RegisterInterruptHandler (mVgCpu, EXCEPT_AARCH64_SYNCHRONOUS_EXCEPTIONS, NULL);
  mVgHaveSync = FALSE;
}

/** Installs the guard.  Works without the handlers too (then only ESB protects). **/
STATIC
VOID
VgInit (
  VOID
  )
{
  mVgRas = VgCpuHasRas ();
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&mVgCpu))) {
    mVgCpu = NULL;
    return;
  }

  if (!mVgHaveSErr) {
    mVgHaveSErr = (BOOLEAN)!EFI_ERROR (mVgCpu->RegisterInterruptHandler (mVgCpu, EXCEPT_AARCH64_SERROR, VgOnSError));
  }

  if (!mVgHaveSync) {
    mVgHaveSync = (BOOLEAN)!EFI_ERROR (mVgCpu->RegisterInterruptHandler (mVgCpu, EXCEPT_AARCH64_SYNCHRONOUS_EXCEPTIONS,
                                                 VgOnSync));
  }
}

STATIC
VOID
VgExit (
  VOID
  )
{
  if (mVgHaveSync) {
    (VOID)mVgCpu->RegisterInterruptHandler (mVgCpu, EXCEPT_AARCH64_SYNCHRONOUS_EXCEPTIONS, NULL);
    mVgHaveSync = FALSE;
  }

  if (mVgHaveSErr) {
    (VOID)mVgCpu->RegisterInterruptHandler (mVgCpu, EXCEPT_AARCH64_SERROR, NULL);
    mVgHaveSErr = FALSE;
  }
}

/** Was this page refused before (same direction)?  Then it is not touched again. **/
STATIC
BOOLEAN
VgRefused (
  IN UINT64   Addr,
  IN BOOLEAN  Write
  )
{
  UINT32  i;

  for (i = 0; i < mVgBads; i++) {
    if (((mVgBad[i].Addr ^ Addr) < 0x1000) && (mVgBad[i].Write == (UINT8)Write)) {
      mVgBad[i].Count++;
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
VgNote (
  IN UINT64   Addr,
  IN UINT32   Val,
  IN BOOLEAN  Write,
  IN UINT64   Syndrome,
  IN UINT8    Kind
  )
{
  VG_BAD  *B;

  if (mVgBads >= VG_MAX_BAD) {
    return;
  }

  B           = &mVgBad[mVgBads++];
  B->Addr     = Addr;
  B->Val      = Val;
  B->Syndrome = (UINT32)Syndrome;
  B->Count    = 1;
  B->Step     = mVgStep;
  B->Write    = (UINT8)Write;
  B->Kind     = Kind;
  VgReport (B);
}

STATIC
VOID
VgStray (
  IN UINT64  Syndrome
  )
{
  mVgStray++;
  mVgStraySyn = Syndrome;
}

STATIC
VOID
VgTouch (
  IN UINT64   Addr,
  IN BOOLEAN  Write
  )
{
  UINT32  i, Key;

  Key = (UINT32)(Addr >> 12) * 2 + (Write ? 1 : 0);
  if (Key == mVgSeenLast) {
    return;
  }

  mVgSeenLast = Key;
  for (i = 0; i < mVgSeens; i++) {
    if (mVgSeen[i] == Key) {
      return;
    }
  }

  if (mVgSeens < VG_MAX_SEEN) {
    mVgSeen[mVgSeens++] = Key;
    VgFirst (Addr, Write);
  }
}

/** One guarded read or write.  Returns 0 = went through, else VG_KIND_*. **/
STATIC
UINT8
VgOnce (
  IN     UINT64   Addr,
  IN     BOOLEAN  Write,
  IN OUT UINT32   *Val,
  OUT    UINT64   *Syndrome
  )
{
  UINT64  Daif, S, V;
  UINT32  Late, Syncs;
  UINT8   Kind;

  Late  = mVgLate;
  Syncs = mVgSyncs;
  Daif  = VgMask ();
  S     = VgTake ();                                         // what is pending now is not the fault of this access
  if (S != 0) {
    VgStray (S);
  }

  if (Write) {
    VgStore32 ((UINTN)Addr, *Val);
  } else {
    V    = VgLoad32 ((UINTN)Addr);
    *Val = (UINT32)V;
  }

  S = VgTake ();
  VgUnmask (Daif);
  Kind      = 0;
  *Syndrome = 0;
  if (S != 0) {
    Kind      = VG_KIND_ESB;
    *Syndrome = S;
  } else if (mVgSyncs != Syncs) {
    Kind      = VG_KIND_SYNC;
    *Syndrome = mVgSyncEsr;
  } else if (mVgLate != Late) {
    Kind        = VG_KIND_LATE;
    *Syndrome   = mVgLateEsr;
    mVgLateOwn += mVgLate - Late;
  }

  return Kind;
}

STATIC
UINT32
VgRd32 (
  IN UINT64  Addr
  )
{
  UINT32  V;
  UINT64  S;
  UINT8   Kind;

  if ((mVgBads != 0) && VgRefused (Addr, FALSE)) {
    return 0;
  }

  VgTouch (Addr, FALSE);
  V    = 0;
  Kind = VgOnce (Addr, FALSE, &V, &S);
  if (Kind != 0) {
    Kind = VgOnce (Addr, FALSE, &V, &S);                     // once more: only an error that repeats is a refusal
    if (Kind == 0) {
      VgStray (0);
    } else {
      VgNote (Addr, V, FALSE, S, Kind);
      return 0;
    }
  }

  return V;
}

STATIC
VOID
VgWr32 (
  IN UINT64  Addr,
  IN UINT32  Val
  )
{
  UINT64  S;
  UINT8   Kind;

  if ((mVgBads != 0) && VgRefused (Addr, TRUE)) {
    return;
  }

  VgTouch (Addr, TRUE);
  Kind = VgOnce (Addr, TRUE, &Val, &S);
  if (Kind != 0) {
    Kind = VgOnce (Addr, TRUE, &Val, &S);
    if (Kind == 0) {
      VgStray (0);
    } else {
      VgNote (Addr, Val, TRUE, S, Kind);
    }
  }
}

/** Anything pending from before (memory writes, other drivers)?  Returns the syndrome, 0 = clean. **/
STATIC
UINT64
VgCheck (
  VOID
  )
{
  UINT64  Daif, S;

  Daif = VgMask ();
  S    = VgTake ();
  VgUnmask (Daif);
  return S;
}

#endif
