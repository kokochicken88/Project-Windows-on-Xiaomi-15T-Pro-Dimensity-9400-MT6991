// SPDX-License-Identifier: GPL-2.0-only  Copyright (c) 2026 Ko_KO_CHICKEN
// KlimtCpuSwitchAsm v0.2 (2026-11-08, code unchanged from v0.1) - move the running UEFI from the boot core to another core (klimt: X925 cpu7).
//
// KlimtCpuSwitchGo (cpu0): save callee-saved + EL1 context into gKlimtCpuSwCtx, clean it to PoC, PSCI CPU_ON(target,
//   KlimtCpuSwitchEntry), then wait using registers only (never touches the stack again). When the target claims the
//   context (state 0->1) cpu0 writes state=2 and calls PSCI CPU_OFF (if that is refused it parks in WFI forever).
//   On CPU_ON failure it returns -1, on timeout it aborts (CAS 0->3) and returns -2: execution stays on cpu0.
// KlimtCpuSwitchEntry (target, MMU off, EL1, x0 is NOT the context: GenieZone drops PSCI context_id): finds the context
//   with adrp, programs MAIR/TCR/TTBRs, enables the MMU with the saved SCTLR, restores the rest, claims the context with
//   CAS 0->1 (if cpu0 already aborted it powers itself off), waits for state==2 plus ~1 ms, restores SP/DAIF/x19-x30
//   and "returns" 1 from KlimtCpuSwitchGo on the new core.
// Layout must match KLIMT_CPUSW_CTX in KlimtCpuSwitchDxe_v0_2.c.
//
#define CTX_STATE    0x000
#define CTX_X19      0x008
#define CTX_SP       0x068
#define CTX_SPSEL    0x070
#define CTX_DAIF     0x078
#define CTX_SCTLR    0x080
#define CTX_TCR      0x088
#define CTX_TTBR0    0x090
#define CTX_TTBR1    0x098
#define CTX_MAIR     0x0A0
#define CTX_VBAR     0x0A8
#define CTX_CPACR    0x0B0
#define CTX_TPIDR0   0x0B8
#define CTX_TPIDR1   0x0C0
#define CTX_TPIDRRO  0x0C8
#define CTX_SPEL0    0x0D0
#define CTX_CNTKCTL  0x0D8
#define CTX_CTXIDR   0x0E0
#define CTX_ICCSRE   0x0E8
#define CTX_FPCR     0x0F0
#define CTX_FPSR     0x0F8
#define CTX_Q8       0x100
#define CTX_AMAIR    0x180
#define CTX_PSCIERR  0x188
#define CTX_SIZE     0x200

  .text
  .p2align 6
  .global KlimtCpuSwitchGo
  .type   KlimtCpuSwitchGo, %function
// INT64 KlimtCpuSwitchGo (VOID *Ctx, UINT64 TargetMpidr, UINT64 EntryPa, UINT64 TimeoutTicks)
KlimtCpuSwitchGo:
  stp   x19, x20, [x0, #CTX_X19 + 0x00]
  stp   x21, x22, [x0, #CTX_X19 + 0x10]
  stp   x23, x24, [x0, #CTX_X19 + 0x20]
  stp   x25, x26, [x0, #CTX_X19 + 0x30]
  stp   x27, x28, [x0, #CTX_X19 + 0x40]
  stp   x29, x30, [x0, #CTX_X19 + 0x50]
  mov   x9, sp
  str   x9, [x0, #CTX_SP]
  mrs   x9, spsel
  str   x9, [x0, #CTX_SPSEL]
  mrs   x9, daif
  str   x9, [x0, #CTX_DAIF]
  mrs   x9, sctlr_el1
  str   x9, [x0, #CTX_SCTLR]
  mrs   x9, tcr_el1
  str   x9, [x0, #CTX_TCR]
  mrs   x9, ttbr0_el1
  str   x9, [x0, #CTX_TTBR0]
  mrs   x9, ttbr1_el1
  str   x9, [x0, #CTX_TTBR1]
  mrs   x9, mair_el1
  str   x9, [x0, #CTX_MAIR]
  mrs   x9, amair_el1
  str   x9, [x0, #CTX_AMAIR]
  mrs   x9, vbar_el1
  str   x9, [x0, #CTX_VBAR]
  mrs   x9, cpacr_el1
  str   x9, [x0, #CTX_CPACR]
  mrs   x10, tpidr_el0
  str   x10, [x0, #CTX_TPIDR0]
  mrs   x10, tpidr_el1
  str   x10, [x0, #CTX_TPIDR1]
  mrs   x10, tpidrro_el0
  str   x10, [x0, #CTX_TPIDRRO]
  mrs   x10, sp_el0
  str   x10, [x0, #CTX_SPEL0]
  mrs   x10, cntkctl_el1
  str   x10, [x0, #CTX_CNTKCTL]
  mrs   x10, contextidr_el1
  str   x10, [x0, #CTX_CTXIDR]
  mrs   x10, S3_0_C12_C12_5            // ICC_SRE_EL1
  str   x10, [x0, #CTX_ICCSRE]
  ubfx  x9, x9, #20, #2                // CPACR_EL1.FPEN
  cmp   x9, #3
  b.ne  1f
  mrs   x10, fpcr
  str   x10, [x0, #CTX_FPCR]
  mrs   x10, fpsr
  str   x10, [x0, #CTX_FPSR]
  stp   q8,  q9,  [x0, #CTX_Q8 + 0x00]
  stp   q10, q11, [x0, #CTX_Q8 + 0x20]
  stp   q12, q13, [x0, #CTX_Q8 + 0x40]
  stp   q14, q15, [x0, #CTX_Q8 + 0x60]
1:
  str   xzr, [x0, #CTX_STATE]
  str   xzr, [x0, #CTX_PSCIERR]
  // the target starts with MMU/caches off: push the context and the entry code out to PoC
  mov   x9, x0
  add   x10, x0, #CTX_SIZE
2:
  dc    civac, x9
  add   x9, x9, #64
  cmp   x9, x10
  b.lo  2b
  mov   x9, x2
  add   x10, x2, #0x400
3:
  dc    civac, x9
  add   x9, x9, #64
  cmp   x9, x10
  b.lo  3b
  dsb   sy
  isb
  mov   x19, x0                         // ctx
  mov   x20, x3                         // timeout (counter ticks)
  movz  x0, #0x0003
  movk  x0, #0xC400, lsl #16            // PSCI CPU_ON (SMC64), x1 = target, x2 = entry
  mov   x3, #0
  smc   #0
  cbnz  x0, 8f
  isb
  mrs   x21, cntpct_el0
  add   x21, x21, x20
4:
  ldar  x9, [x19]
  cmp   x9, #1
  b.eq  6f
  isb
  mrs   x10, cntpct_el0
  cmp   x10, x21
  b.lo  4b
5:                                      // timeout: abort with CAS 0 -> 3 unless the target claimed meanwhile
  ldaxr x9, [x19]
  cbnz  x9, 51f
  mov   x10, #3
  stlxr w11, x10, [x19]
  cbnz  w11, 5b
  mov   x9, x19
  ldp   x21, x22, [x9, #CTX_X19 + 0x10]
  ldp   x19, x20, [x9, #CTX_X19 + 0x00]
  mov   x0, #-2
  ret
51:
  clrex
  cmp   x9, #1
  b.eq  6f
  mov   x9, x19
  ldp   x21, x22, [x9, #CTX_X19 + 0x10]
  ldp   x19, x20, [x9, #CTX_X19 + 0x00]
  mov   x0, #-3
  ret
6:                                      // target is running our context: leave
  mov   x9, #2
  stlr  x9, [x19]
  dsb   sy
  movz  x0, #0x0002
  movk  x0, #0x8400, lsl #16            // PSCI CPU_OFF
  smc   #0
7:
  wfi
  b     7b
8:                                      // CPU_ON refused: stay here
  str   x0, [x19, #CTX_PSCIERR]
  mov   x9, x19
  ldp   x21, x22, [x9, #CTX_X19 + 0x10]
  ldp   x19, x20, [x9, #CTX_X19 + 0x00]
  mov   x0, #-1
  ret
  .size KlimtCpuSwitchGo, . - KlimtCpuSwitchGo

  .p2align 6
  .global KlimtCpuSwitchEntry
  .type   KlimtCpuSwitchEntry, %function
KlimtCpuSwitchEntry:
  adrp  x19, gKlimtCpuSwCtx
  add   x19, x19, :lo12:gKlimtCpuSwCtx
  ic    iallu
  tlbi  vmalle1
  dsb   nsh
  isb
  ldr   x9, [x19, #CTX_MAIR]
  msr   mair_el1, x9
  ldr   x9, [x19, #CTX_AMAIR]
  msr   amair_el1, x9
  ldr   x9, [x19, #CTX_TCR]
  msr   tcr_el1, x9
  ldr   x9, [x19, #CTX_TTBR0]
  msr   ttbr0_el1, x9
  ldr   x9, [x19, #CTX_TTBR1]
  msr   ttbr1_el1, x9
  isb
  tlbi  vmalle1
  dsb   nsh
  isb
  ldr   x9, [x19, #CTX_SCTLR]
  msr   sctlr_el1, x9                   // MMU + caches on (identity map: PC and x19 stay valid)
  isb
  ldr   x9, [x19, #CTX_CPACR]
  msr   cpacr_el1, x9
  isb
  ldr   x10, [x19, #CTX_VBAR]
  msr   vbar_el1, x10
  ldr   x10, [x19, #CTX_TPIDR0]
  msr   tpidr_el0, x10
  ldr   x10, [x19, #CTX_TPIDR1]
  msr   tpidr_el1, x10
  ldr   x10, [x19, #CTX_TPIDRRO]
  msr   tpidrro_el0, x10
  ldr   x10, [x19, #CTX_SPEL0]
  msr   sp_el0, x10
  ldr   x10, [x19, #CTX_CNTKCTL]
  msr   cntkctl_el1, x10
  ldr   x10, [x19, #CTX_CTXIDR]
  msr   contextidr_el1, x10
  ldr   x10, [x19, #CTX_ICCSRE]
  msr   S3_0_C12_C12_5, x10             // ICC_SRE_EL1 (system-register GIC interface, as on cpu0)
  isb
  ubfx  x9, x9, #20, #2
  cmp   x9, #3
  b.ne  1f
  ldr   x10, [x19, #CTX_FPCR]
  msr   fpcr, x10
  ldr   x10, [x19, #CTX_FPSR]
  msr   fpsr, x10
  ldp   q8,  q9,  [x19, #CTX_Q8 + 0x00]
  ldp   q10, q11, [x19, #CTX_Q8 + 0x20]
  ldp   q12, q13, [x19, #CTX_Q8 + 0x40]
  ldp   q14, q15, [x19, #CTX_Q8 + 0x60]
1:
  ldaxr x9, [x19]                       // claim: CAS 0 -> 1 (cpu0 may have aborted with 3)
  cbnz  x9, 9f
  mov   x10, #1
  stlxr w11, x10, [x19]
  cbnz  w11, 1b
2:
  ldar  x9, [x19]                       // wait until cpu0 is on its way out
  cmp   x9, #2
  b.ne  2b
  isb
  mrs   x9, cntpct_el0
  mrs   x10, cntfrq_el0
  lsr   x10, x10, #10                   // ~1 ms
  add   x10, x9, x10
3:
  isb
  mrs   x9, cntpct_el0
  cmp   x9, x10
  b.lo  3b
  ldr   x9, [x19, #CTX_SPSEL]
  msr   spsel, x9
  ldr   x9, [x19, #CTX_SP]
  mov   sp, x9
  ldr   x9, [x19, #CTX_DAIF]
  msr   daif, x9
  mov   x9, x19
  ldp   x19, x20, [x9, #CTX_X19 + 0x00]
  ldp   x21, x22, [x9, #CTX_X19 + 0x10]
  ldp   x23, x24, [x9, #CTX_X19 + 0x20]
  ldp   x25, x26, [x9, #CTX_X19 + 0x30]
  ldp   x27, x28, [x9, #CTX_X19 + 0x40]
  ldp   x29, x30, [x9, #CTX_X19 + 0x50]
  mov   x0, #1
  ret
9:                                      // cpu0 aborted: switch myself off again
  clrex
  movz  x0, #0x0002
  movk  x0, #0x8400, lsl #16
  smc   #0
10:
  wfi
  b     10b
  .size KlimtCpuSwitchEntry, . - KlimtCpuSwitchEntry
