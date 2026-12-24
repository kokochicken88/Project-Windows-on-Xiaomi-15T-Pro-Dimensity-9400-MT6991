/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtCpuSwitchDxe v0.2 (2026-11-08)
  v0.2: x925a froze at the BDS countdown (BLT#4/#5 progress bar) because UEFI ticks on the VIRTUAL timer
        (ArmGenericTimerVirtCounterLib, PPI 27) and v0.1 only carried CNTP over. Now CNTV and CNTP are both re-armed
        on the new core with their REMAINING time (CNTVOFF may differ per core), a 1 ms timer event is used to check
        that ticks really arrive (100 ms window), and if none do the context is moved back to the original core.
        The result lines stay on screen for KLIMT_CPUSW_HOLD_MS before the console clears them.
  ---- v0.1 notes ----
  KlimtCpuSwitchDxe v0.1 (2026-11-07) - run UEFI (and therefore Windows) on the Cortex-X925 (cpu7, MPIDR 0x700)
  instead of the Cortex-A720 boot core (cpu0).

  Why: GenieZone drops the PSCI context_id, so Windows can only ever use ONE core. That single core should be the
  fastest one. pm4/pm7 and the GOP refresh core (cpu3) proved that PSCI CPU_ON works from EL1; this driver moves the
  whole running UEFI context to cpu7 right after the GIC and timer drivers are up:
    1. on cpu0: measure the clock, snapshot ICC_* (PMR/BPR1/CTLR/IGRPEN1), CNTP_CTL/CVAL and cpu0's GICR SGI/PPI
       frame; raise TPL to HIGH; KlimtCpuSwitchGo() saves the EL1 context and CPU_ONs cpu7 (see the .S file).
    2. on cpu7 (KlimtCpuSwitchGo returns 1): wake cpu7's redistributor, copy the PPI setup (timer = PPI 30),
       restore ICC_* and the timer, restore TPL -> UEFI keeps running on the X925. cpu0 is CPU_OFF'ed
       (or parked in WFI if GenieZone refuses).
    3. KlimtAcpiDxe v0.9 rewrites the single MADT GICC to the current MPIDR at ReadyToBoot.
  If CPU_ON is refused or cpu7 does not show up within 200 ms nothing changes: UEFI stays on cpu0.
  Screen/log: `CPUSW V0.2 ...` lines (KlimtDiag), repeated at ReadyToBoot.
**/

#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/KlimtDiag.h>

#define KLIMT_CPUSW_ENABLE        1
#define KLIMT_CPUSW_TARGET        0x700ULL       // cpu7 = Cortex-X925 (MIDR 0x410FD851), cpufreq domain 2
#define KLIMT_CPUSW_TIMEOUT_MS    200
#define KLIMT_CPUSW_HOLD_MS       6000           // keep the result on screen (the console clears it later)

#define GICR_BASE                 0x0C440000ULL
#define GICR_FRAMES               16
#define GICR_STRIDE               0x20000ULL
#define GICR_TYPER                0x0008
#define GICR_WAKER                0x0014
#define SGI                       0x10000
#define GICR_IGROUPR0             (SGI + 0x0080)
#define GICR_ISENABLER0           (SGI + 0x0100)
#define GICR_ICENABLER0           (SGI + 0x0180)
#define GICR_IPRIORITYR           (SGI + 0x0400)
#define GICR_ICFGR0               (SGI + 0x0C00)
#define GICR_ICFGR1               (SGI + 0x0C04)
#define GICR_IGRPMODR0            (SGI + 0x0D00)
#define GICR_ISPENDR0             (SGI + 0x0200)

#define CPUFREQ_D0                0x0C2C0F20UL
#define CPUFREQ_STRIDE            0x120UL
#define CPUFREQ_ENABLE            0x84
#define CPUFREQ_PERF              0x88
#define CPUFREQ_HW                0x8C

#define C_GREEN                   0x0000FF00
#define C_YELLOW                  0x00FFFF00
#define C_RED                     0x00FF0000
#define C_CYAN                    0x0000FFFF

//
// Must match the CTX_* offsets in KlimtCpuSwitchAsm_v0_1.S.
//
typedef struct {
  UINT64    State;                 // 0x000
  UINT64    X19toX30[12];          // 0x008
  UINT64    Sp;                    // 0x068
  UINT64    SpSel;                 // 0x070
  UINT64    Daif;                  // 0x078
  UINT64    Sctlr;                 // 0x080
  UINT64    Tcr;                   // 0x088
  UINT64    Ttbr0;                 // 0x090
  UINT64    Ttbr1;                 // 0x098
  UINT64    Mair;                  // 0x0A0
  UINT64    Vbar;                  // 0x0A8
  UINT64    Cpacr;                 // 0x0B0
  UINT64    Tpidr0;                // 0x0B8
  UINT64    Tpidr1;                // 0x0C0
  UINT64    TpidrRo;               // 0x0C8
  UINT64    SpEl0;                 // 0x0D0
  UINT64    Cntkctl;               // 0x0D8
  UINT64    Contextidr;            // 0x0E0
  UINT64    IccSre;                // 0x0E8
  UINT64    Fpcr;                  // 0x0F0
  UINT64    Fpsr;                  // 0x0F8
  UINT8     Q8toQ15[128];          // 0x100
  UINT64    Amair;                 // 0x180
  UINT64    PsciErr;               // 0x188
  UINT8     Pad[0x200 - 0x190];
} KLIMT_CPUSW_CTX;

typedef char KlimtCpuSwCtxSizeCheck[(sizeof (KLIMT_CPUSW_CTX) == 0x200) ? 1 : -1];

KLIMT_CPUSW_CTX  gKlimtCpuSwCtx __attribute__ ((aligned (64)));

INT64
KlimtCpuSwitchGo (
  IN VOID    *Ctx,
  IN UINT64  TargetMpidr,
  IN UINT64  EntryPa,
  IN UINT64  TimeoutTicks
  );

VOID
KlimtCpuSwitchEntry (
  VOID
  );

typedef struct {
  UINT64    Pmr, Bpr1, Ctlr, Grpen1;
  UINT64    CntpCtl, CntpCval, CntpCt;
  UINT64    CntvCtl, CntvCval, CntvCt;
  UINT32    Igroupr0, Igrpmodr0, Isenabler0, Icfgr0, Icfgr1;
  UINT32    Ipriority[8];
} KLIMT_GIC_SNAP;

STATIC CONST EFI_GUID     mDiagGuid  = KLIMT_DIAG_PROTOCOL_GUID;
STATIC EFI_EVENT          mRtbEvent  = NULL;
STATIC INT64              mResult    = 0;        // 1 = moved, <0 = stayed (reason), 0 = not attempted
STATIC UINT64             mMpidrFrom = 0;
STATIC UINT64             mMpidrNow  = 0;
STATIC UINT32             mMhzFrom   = 0;
STATIC UINT32             mMhzNow    = 0;
STATIC UINT32             mWakeOk    = 0;
STATIC UINTN              mGicrNow   = 0;

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  KLIMT_DIAG_PROTOCOL  *Diag;
  CHAR8                Line[160];
  VA_LIST              Va;

  if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mDiagGuid, NULL, (VOID **)&Diag)) ||
      (Diag->Revision < KLIMT_DIAG_PROTOCOL_REVISION) || (Diag->PrintLine == NULL))
  {
    return;
  }

  VA_START (Va, Fmt);
  AsciiVSPrint (Line, sizeof (Line), Fmt, Va);
  VA_END (Va);
  Diag->PrintLine (Color, Line);
}

STATIC
UINT64
ReadMpidr (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, mpidr_el1" : "=r" (V));
  return V;
}

STATIC
UINT64
ReadCnt (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("isb; mrs %0, cntpct_el0" : "=r" (V) : : "memory");
  return V;
}

STATIC
UINT64
ReadFrq (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (V));
  return V;
}

/**
  Approximate core clock: a chain of dependent ADDs retires one per cycle on A720 and X925.
**/
STATIC
UINT32
MeasureMhz (
  VOID
  )
{
  UINT64  Frq;
  UINT64  T0;
  UINT64  T1;
  UINT64  End;
  UINT64  N;
  UINT64  X;

  Frq = ReadFrq ();
  if (Frq == 0) {
    return 0;
  }

  X   = 0;
  N   = 0;
  T0  = ReadCnt ();
  End = T0 + Frq / 50;                 // 20 ms
  do {
    __asm__ volatile (".rept 200\n\tadd %0, %0, #1\n\t.endr" : "+r" (X));
    N += 200;
    T1 = ReadCnt ();
  } while (T1 < End);

  return (UINT32)DivU64x64Remainder (MultU64x64 (N, Frq), MultU64x32 (T1 - T0, 1000000), NULL);
}

/**
  Redistributor (RD_base) of the core with the given MPIDR: walk the GICR frames and match GICR_TYPER[63:32].
**/
STATIC
UINTN
GicrFor (
  IN UINT64  Mpidr
  )
{
  UINT64  Want;
  UINT64  Typer;
  UINTN   Base;
  UINTN   i;

  Want = (Mpidr & 0xFFFFFF) | ((Mpidr >> 8) & 0xFF000000);   // Aff3:Aff2:Aff1:Aff0
  for (i = 0; i < GICR_FRAMES; i++) {
    Base  = (UINTN)(GICR_BASE + i * GICR_STRIDE);
    Typer = MmioRead64 (Base + GICR_TYPER);
    if ((Typer >> 32) == Want) {
      return Base;
    }

    if ((Typer & BIT4) != 0) {        // GICR_TYPER.Last
      break;
    }
  }

  return 0;
}

STATIC
VOID
SnapGic (
  OUT KLIMT_GIC_SNAP  *S,
  IN  UINTN           Rd
  )
{
  UINTN  i;

  __asm__ volatile ("mrs %0, S3_0_C4_C6_0"   : "=r" (S->Pmr));       // ICC_PMR_EL1
  __asm__ volatile ("mrs %0, S3_0_C12_C12_3" : "=r" (S->Bpr1));      // ICC_BPR1_EL1
  __asm__ volatile ("mrs %0, S3_0_C12_C12_4" : "=r" (S->Ctlr));      // ICC_CTLR_EL1
  __asm__ volatile ("mrs %0, S3_0_C12_C12_7" : "=r" (S->Grpen1));    // ICC_IGRPEN1_EL1
  __asm__ volatile ("mrs %0, cntp_ctl_el0"   : "=r" (S->CntpCtl));
  __asm__ volatile ("mrs %0, cntp_cval_el0"  : "=r" (S->CntpCval));
  __asm__ volatile ("isb; mrs %0, cntpct_el0" : "=r" (S->CntpCt));
  __asm__ volatile ("mrs %0, cntv_ctl_el0"   : "=r" (S->CntvCtl));      // v0.2: UEFI ticks on CNTV (PPI 27)
  __asm__ volatile ("mrs %0, cntv_cval_el0"  : "=r" (S->CntvCval));
  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (S->CntvCt));
  S->Igroupr0   = MmioRead32 (Rd + GICR_IGROUPR0);
  S->Igrpmodr0  = MmioRead32 (Rd + GICR_IGRPMODR0);
  S->Isenabler0 = MmioRead32 (Rd + GICR_ISENABLER0);
  S->Icfgr0     = MmioRead32 (Rd + GICR_ICFGR0);
  S->Icfgr1     = MmioRead32 (Rd + GICR_ICFGR1);
  for (i = 0; i < 8; i++) {
    S->Ipriority[i] = MmioRead32 (Rd + GICR_IPRIORITYR + 4 * i);
  }
}

/**
  On the new core with interrupts masked: wake its redistributor, copy the SGI/PPI setup, restore ICC_* and timer.
**/
STATIC
BOOLEAN
RestoreGic (
  IN CONST KLIMT_GIC_SNAP  *S,
  IN UINTN                 Rd
  )
{
  UINT32  Waker;
  UINTN   t;
  UINTN   i;

  Waker = MmioRead32 (Rd + GICR_WAKER);
  MmioWrite32 (Rd + GICR_WAKER, Waker & ~(UINT32)BIT1);           // ProcessorSleep = 0
  for (t = 0; t < 10000; t++) {
    if ((MmioRead32 (Rd + GICR_WAKER) & BIT2) == 0) {              // ChildrenAsleep = 0
      break;
    }

    MicroSecondDelay (1);
  }

  MmioWrite32 (Rd + GICR_ICENABLER0, 0xFFFFFFFF);
  MmioWrite32 (Rd + GICR_IGROUPR0, S->Igroupr0);
  MmioWrite32 (Rd + GICR_IGRPMODR0, S->Igrpmodr0);
  for (i = 0; i < 8; i++) {
    MmioWrite32 (Rd + GICR_IPRIORITYR + 4 * i, S->Ipriority[i]);
  }

  MmioWrite32 (Rd + GICR_ICFGR1, S->Icfgr1);
  MmioWrite32 (Rd + GICR_ISENABLER0, S->Isenabler0);

  __asm__ volatile ("msr S3_0_C4_C6_0, %0"   : : "r" (S->Pmr));
  __asm__ volatile ("msr S3_0_C12_C12_3, %0" : : "r" (S->Bpr1));
  __asm__ volatile ("msr S3_0_C12_C12_4, %0" : : "r" (S->Ctlr));
  __asm__ volatile ("msr S3_0_C12_C12_7, %0" : : "r" (S->Grpen1));
  __asm__ volatile ("isb");
  {
    UINT64  Now;
    INT64   Left;

    __asm__ volatile ("isb; mrs %0, cntpct_el0" : "=r" (Now));       // v0.2: re-arm with the remaining time
    Left = (INT64)(S->CntpCval - S->CntpCt);
    __asm__ volatile ("msr cntp_cval_el0, %0" : : "r" (Now + (UINT64)((Left > 0) ? Left : 1)));
    __asm__ volatile ("msr cntp_ctl_el0, %0"  : : "r" (S->CntpCtl & 1));
    __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (Now));
    Left = (INT64)(S->CntvCval - S->CntvCt);
    __asm__ volatile ("msr cntv_cval_el0, %0" : : "r" (Now + (UINT64)((Left > 0) ? Left : 1)));
    __asm__ volatile ("msr cntv_ctl_el0, %0"  : : "r" (S->CntvCtl & 1));
    __asm__ volatile ("isb");
  }
  return (BOOLEAN)(t < 10000);
}

STATIC volatile UINT32  mTicks = 0;

STATIC
VOID
EFIAPI
OnTick (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mTicks++;
}

/**
  v0.2: do timer interrupts reach this core? 1 ms periodic event, counted for 100 ms (polling the counter).
**/
STATIC
UINT32
TickTest (
  VOID
  )
{
  EFI_EVENT  Ev;
  UINT64     End;

  mTicks = 0;
  if (EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnTick, NULL, &Ev))) {
    return 0xFFFF;
  }

  (VOID)gBS->SetTimer (Ev, TimerPeriodic, 10000);
  End = ReadCnt () + ReadFrq () / 10;
  while (ReadCnt () < End) {
  }

  (VOID)gBS->SetTimer (Ev, TimerCancel, 0);
  gBS->CloseEvent (Ev);
  return mTicks;
}

STATIC
VOID
LogIrqDiag (
  IN UINTN  Rd
  )
{
  UINT64  Vctl;
  UINT64  Hppir;

  __asm__ volatile ("mrs %0, cntv_ctl_el0"   : "=r" (Vctl));
  __asm__ volatile ("mrs %0, S3_0_C12_C12_2" : "=r" (Hppir));        // ICC_HPPIR1_EL1
  Log (C_CYAN, "CPUSW IRQ CNTV ctl=%lx GICR en=%08x pend=%08x grp=%08x waker=%x HPPIR=%lx", Vctl,
       MmioRead32 (Rd + GICR_ISENABLER0), MmioRead32 (Rd + GICR_ISPENDR0), MmioRead32 (Rd + GICR_IGROUPR0),
       MmioRead32 (Rd + GICR_WAKER), Hppir);
}

/**
  Move the running context to Target (affinity value, e.g. 0x700); on success re-create GIC/timer state there.
  Returns the KlimtCpuSwitchGo result (1 = now running on Target).
**/
STATIC
INT64
MoveTo (
  IN  UINT64  Target,
  IN  UINTN   RdFrom,
  IN  UINTN   RdTo,
  OUT UINT32  *WakeOk
  )
{
  KLIMT_GIC_SNAP  Snap;
  EFI_TPL         OldTpl;
  INT64           R;

  OldTpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  SnapGic (&Snap, RdFrom);
  R = KlimtCpuSwitchGo (&gKlimtCpuSwCtx, Target, (UINT64)(UINTN)KlimtCpuSwitchEntry,
                        DivU64x32 (MultU64x32 (ReadFrq (), KLIMT_CPUSW_TIMEOUT_MS), 1000));
  if (R == 1) {
    *WakeOk = RestoreGic (&Snap, RdTo) ? 1 : 0;
  }

  gBS->RestoreTPL (OldTpl);
  return R;
}

STATIC
VOID
LogDomain (
  IN UINT64  Mpidr
  )
{
  UINT32  Aff1;
  UINT32  Dom;
  UINTN   B;
  UINT32  Perf;

  Aff1 = (UINT32)((Mpidr >> 8) & 0xFF);
  Dom  = (Aff1 <= 3) ? 0 : ((Aff1 <= 6) ? 1 : 2);
  B    = CPUFREQ_D0 + Dom * CPUFREQ_STRIDE;
  Perf = MmioRead32 (B + CPUFREQ_PERF);
  Log (C_CYAN, "CPUSW D%u EN=%08x PERF=%u(%u MHz) HW=%x", Dom, MmioRead32 (B + CPUFREQ_ENABLE), Perf,
       (Perf < 32) ? (MmioRead32 (B + 4 * Perf) & 0xFFF) : 0, MmioRead32 (B + CPUFREQ_HW));
}

STATIC
VOID
LogResult (
  IN CONST CHAR8  *When
  )
{
  if (mResult == 1) {
    Log (C_GREEN, "CPUSW V0.2 %a: on cpu MPIDR %lx (from %lx) ~%u MHz (was ~%u) GICR %lx wake=%u", When, mMpidrNow,
         mMpidrFrom, mMhzNow, mMhzFrom, (UINT64)mGicrNow, mWakeOk);
  } else {
    Log ((mResult == 0) ? C_YELLOW : C_RED, "CPUSW V0.2 %a: stayed on MPIDR %lx (result %ld psci %lx) ~%u MHz", When,
         mMpidrNow, mResult, gKlimtCpuSwCtx.PsciErr, mMhzFrom);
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
  gBS->CloseEvent (Event);
  mMpidrNow = ReadMpidr ();
  LogResult ("RTB");
  LogDomain (mMpidrNow);
}

EFI_STATUS
EFIAPI
KlimtCpuSwitchDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINTN           RdFrom;
  UINTN           RdTo;
  INT64           R;

  mMpidrFrom = ReadMpidr ();
  mMpidrNow  = mMpidrFrom;
  mMhzFrom   = MeasureMhz ();
  (VOID)gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtbEvent);

#if KLIMT_CPUSW_ENABLE
  if ((mMpidrFrom & 0xFFFFFF) == KLIMT_CPUSW_TARGET) {
    mResult = 1;
    return EFI_SUCCESS;
  }

  RdFrom = GicrFor (mMpidrFrom);
  RdTo   = GicrFor (KLIMT_CPUSW_TARGET | (mMpidrFrom & 0xFF000000));
  if ((RdFrom == 0) || (RdTo == 0)) {
    mResult = -4;
    Log (C_RED, "CPUSW V0.2 no GICR frame (from %lx to %lx) -> stay", (UINT64)RdFrom, (UINT64)RdTo);
    return EFI_SUCCESS;
  }

  Log (C_CYAN, "CPUSW V0.2 cpu %lx ~%u MHz ticks=%u -> moving to %lx (GICR %lx)", mMpidrFrom, mMhzFrom, TickTest (),
       KLIMT_CPUSW_TARGET, (UINT64)RdTo);
  LogDomain (KLIMT_CPUSW_TARGET);

  R = MoveTo (KLIMT_CPUSW_TARGET, RdFrom, RdTo, &mWakeOk);
  mResult   = R;
  mMpidrNow = ReadMpidr ();
  if (R == 1) {
    UINT32  Ticks;

    mGicrNow = RdTo;
    mMhzNow  = MeasureMhz ();
    Ticks    = TickTest ();
    LogIrqDiag (RdTo);
    if ((Ticks == 0) || (Ticks == 0xFFFF)) {
      UINT32  W2 = 0;
      INT64   Back;

      Log (C_RED, "CPUSW V0.2 no timer ticks on %lx (%u) -> moving back to %lx", mMpidrNow, Ticks, mMpidrFrom);
      Back      = MoveTo (mMpidrFrom & 0xFFFFFF, RdTo, RdFrom, &W2);
      mMpidrNow = ReadMpidr ();
      mResult   = (Back == 1) ? -5 : -6;
      Log ((Back == 1) ? C_YELLOW : C_RED, "CPUSW V0.2 back on %lx (result %ld) ticks=%u", mMpidrNow, Back, TickTest ());
    } else {
      Log (C_GREEN, "CPUSW V0.2 ticks on new core: %u in 100 ms", Ticks);
    }
  }

  LogResult ("entry");
  LogDomain (mMpidrNow);
  if (KLIMT_CPUSW_HOLD_MS != 0) {
    gBS->Stall (KLIMT_CPUSW_HOLD_MS * 1000);
  }

#endif
  return EFI_SUCCESS;
}
