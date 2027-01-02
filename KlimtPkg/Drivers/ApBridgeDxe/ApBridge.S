/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */
//
// ApBridge.S - everything here is copied to a 4 KiB aligned block of ACPI NVS memory and runs there with the MMU off:
// position independent, no stack, no absolute addresses.
//
//   ApBridgeWatch      one core that nobody else uses waits here for the operating system to write a start address into
//                      a mailbox (MADT GICC.ParkedAddress), redirects the start page once and powers itself off
//   ApBridgeEnter      every starting core comes through here: x0 = its mailbox, found by MPIDR, then on to the
//                      original code with the register that the original jump used
//   ApBridgeHookEnter  the same for the fallback
//   ApBridgeProbe      self test: what does a core look like when PSCI CPU_ON starts it, and how fast is it
//   ApBridgeTest       self test: start page with the same kind of entry jump as the one Windows builds
//
#include "ApBridgeLayout.h"

  .text
  .p2align 6

  .global ApBridgeCode
ApBridgeCode:

// Filled in by the watching core before it redirects the start page.
ApBridgeTarget:
  .quad 0                               // where the original jump went
ApBridgeExit:
  .quad 0                               // the piece of ApBridgeTails that uses the same register
  .p2align 6

// -------------------------------------------------------------------------------------------------------------------
// Which core am I?  in: -   out: x0 = affinity, x2 = parameter page, x4 = index, x6 = mailbox (0 = not in the table)
// uses x1, x3, x5
// -------------------------------------------------------------------------------------------------------------------
ApBridgeLookup:
  adr   x2, ApBridgeCode
  add   x6, x2, #APB_OFF_MAILBOX
  add   x2, x2, #APB_OFF_PARAM
  mrs   x0, mpidr_el1
  mov   x1, #0x00ffffff
  movk  x1, #0x00ff, lsl #32            // Aff3, Aff2, Aff1, Aff0
  and   x0, x0, x1
  ldr   w3, [x2, #P_COUNT]
  add   x5, x2, #P_TABLE
  mov   x4, #0
1:
  cmp   x4, x3
  b.hs  2f
  ldr   x1, [x5], #8
  cmp   x1, x0
  b.eq  3f
  add   x4, x4, #1
  b     1b
2:
  mov   x6, #0
  ret
3:
  add   x6, x6, x4, lsl #12
  ret

// Note that this core came through.  in: x2, x4, x6 from ApBridgeLookup.  out: x3 = how often.  uses x5, x7, x8
ApBridgeCount:
  add   x7, x2, #(APB_OFF_RECORD - APB_OFF_PARAM)
  add   x7, x7, x4, lsl #R_SHIFT        // + R_PASS
  isb
  mrs   x5, cntvct_el0
  ldr   x3, [x7, #RP_COUNT]
  add   x3, x3, #1
  mov   x8, #APB_CHECK
  eor   x8, x8, x3
  eor   x8, x8, x5
  eor   x8, x8, x6
  stp   x3, x5, [x7, #RP_COUNT]
  stp   x6, x8, [x7, #RP_MAILBOX]
  dsb   sy
  ret

// -------------------------------------------------------------------------------------------------------------------
// A starting core, sent here by the redirected pointer. Only x0 is defined at this point (PSCI) and it is wrong.
// -------------------------------------------------------------------------------------------------------------------
  .p2align 6
  .global ApBridgeEnter
ApBridgeEnter:
  bl    ApBridgeLookup
  cbz   x6, ApBridgeOff                 // no core of ours: better off than running with a bad x0
  ldr   x17, ApBridgeExit
  cbz   x17, ApBridgeOff
  bl    ApBridgeCount
  mov   x0, x4
  mov   w1, #APB_MARK_GOOD
  bl    ApBridgeMark
  mov   x19, x6
  bl    ApBridgeWait
  ldr   x17, ApBridgeExit
  mov   x0, x19
  mov   x19, #0
  mov   x1, #0
  mov   x2, #0
  mov   x3, #0
  mov   x4, #0
  mov   x5, #0
  mov   x6, #0
  mov   x7, #0
  mov   x8, #0
  mov   x30, #0
  br    x17

ApBridgeTails:                          // 8 bytes per register
  .irp  n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
  ldr   x\n, ApBridgeTarget
  br    x\n
  .endr

// Fallback: the entry itself was replaced. Give the instructions back, then run them.
  .global ApBridgeHookEnter
ApBridgeHookEnter:
  bl    ApBridgeLookup
  cbz   x6, ApBridgeOff
  bl    ApBridgeCount
  mov   x0, x4
  mov   w1, #APB_MARK_GOOD
  bl    ApBridgeMark                    // before the time stamp: afterwards every microsecond counts
  ldr   x16, [x2, #H_ENTRY]
  ldp   x8, x9, [x2, #H_SAVE]
  stp   x8, x9, [x16]
  dsb   sy
  ic    iallu
  dsb   sy
  isb
  mrs   x5, cntvct_el0
  str   x5, [x2, #H_TIME]
  ldr   w7, [x2, #H_PASSED]
  cmp   x3, #1                          // x3 from ApBridgeCount: every core counts once
  cinc  w7, w7, eq
  str   w7, [x2, #H_PASSED]
  dsb   sy
  str   wzr, [x2, #H_ARMED]
  dsb   sy
  mov   x0, x6                          // no ApBridgeWait here: the entry is replaced again in a moment
  mov   x1, #0
  mov   x2, #0
  mov   x3, #0
  mov   x4, #0
  mov   x5, #0
  mov   x6, #0
  mov   x7, #0
  mov   x8, #0
  mov   x9, #0
  mov   x30, #0
  br    x16

// -------------------------------------------------------------------------------------------------------------------
// The operating system starts the watching core after the others, and CPU_ON fails as long as PSCI does not call it OFF.
// So nobody goes on before that. The watching core is on its way out already, this takes a millisecond at most.
// in: x2, x4 as from ApBridgeLookup, x3 = pass number of this core (only the first one waits).  keeps x2 and x19
// -------------------------------------------------------------------------------------------------------------------
ApBridgeWait:
  cmp   x3, #1
  b.ne  9f
  ldr   w1, [x2, #P_SELF]
  cmp   x1, x4
  b.eq  9f                              // that is me
  add   x5, x2, #(APB_OFF_RECORD - APB_OFF_PARAM)
  add   x5, x5, x1, lsl #R_SHIFT
  ldr   x5, [x5, #RP_COUNT]
  cbnz  x5, 9f                          // it runs the operating system already
  add   x5, x2, #P_TABLE
  ldr   x21, [x5, x1, lsl #3]
  mov   x20, x2
  mov   x22, x30
  isb
  mrs   x23, cntvct_el0
  ldr   x5, [x2, #P_FREQ]
  add   x23, x23, x5, lsr #APB_WAIT_SHIFT
1:
  mov   w0, #0x0004
  movk  w0, #0xc400, lsl #16            // PSCI AFFINITY_INFO
  mov   x1, x21
  mov   x2, #0
  mov   x3, #0
  ldr   w4, [x20, #P_FLAGS]
  tbnz  w4, #APB_FLAG_HVC_BIT, 2f
  smc   #0
  b     3f
2:
  hvc   #0
3:
  cmp   w0, #1                          // OFF
  b.eq  5f
  isb
  mrs   x4, cntvct_el0
  cmp   x4, x23
  b.hs  5f                              // do not hang here
  ldr   x5, [x20, #P_POLL]
  add   x5, x5, x4
4:
  yield
  isb
  mrs   x4, cntvct_el0
  cmp   x4, x5
  b.lo  4b
  b     1b
5:
  mov   x2, x20
  mov   x30, x22
  .irp  n, 9,10,11,12,13,14,15,20,21,22,23
  mov   x\n, #0
  .endr
9:
  ret

// One mark on the screen, for the eye when an operating system stops before it can say why.
// in: x0 = position, w1 = colour, x2 = parameter page.  uses x0, x1, x5, x7, x8
ApBridgeMark:
  ldr   x5, [x2, #P_MARK]
  cbz   x5, 2f
  ldr   x7, [x2, #P_MARK_LINE]          // P_MARK_LINE | P_MARK_STEP << 32
  lsr   x8, x7, #32
  mov   w7, w7
  madd  x0, x0, x8, x5
  orr   x1, x1, x1, lsl #32
  mov   w8, #APB_MARK_PIXELS
1:
  sub   w5, w8, #(APB_MARK_PIXELS / 4 + 1)
  cmp   w5, #(APB_MARK_PIXELS / 2)
  csel  x5, x1, xzr, lo                 // black above and below: visible on every background
  stp   x5, x5, [x0]
  stp   x5, x5, [x0, #16]
  stp   x5, x5, [x0, #32]
  stp   x5, x5, [x0, #48]
  add   x0, x0, x7
  subs  w8, w8, #1
  b.ne  1b
  dsb   sy
2:
  ret

// Power this core off. Never returns.
  .global ApBridgeOff
ApBridgeOff:
  bl    ApBridgeLookup
  mov   x19, x2
  mov   x20, x6                         // 0 = this core is not in the table
  mov   x21, #0
1:
  add   x21, x21, #1
  cbz   x20, 2f
  add   x9, x20, #MB_OFF
  mrs   x10, cntvct_el0
  str   x10, [x9, #MBO_TIME]
  str   x21, [x9, #MBO_TRIES]
2:
  ldr   w4, [x19, #P_FLAGS]
  dsb   sy
  mov   w0, #0x0002
  movk  w0, #0x8400, lsl #16            // PSCI CPU_OFF
  mov   x1, #0
  mov   x2, #0
  mov   x3, #0
  tbnz  w4, #APB_FLAG_HVC_BIT, 3f
  smc   #0
  b     4f
3:
  hvc   #0
4:
  cbz   x20, 5f                         // still here: refused. Write down why and try again in a millisecond.
  add   x9, x20, #MB_OFF
  str   x0, [x9, #MBO_ERROR]
5:
  ldr   x10, [x19, #P_FREQ]
  lsr   x10, x10, #10
  isb
  mrs   x9, cntvct_el0
  add   x10, x10, x9
6:
  yield
  isb
  mrs   x9, cntvct_el0
  cmp   x9, x10
  b.lo  6b
  cmp   x21, #2000                      // two seconds are enough: do not heat the phone for ever
  b.lo  1b
7:
  wfi
  b     7b

// -------------------------------------------------------------------------------------------------------------------
// Self test. ApBridgeProbe is a CPU_ON entry; ApBridgeReport: x10 = x0 as it arrived, x11 = measure the clock.
// -------------------------------------------------------------------------------------------------------------------
  .p2align 6
  .global ApBridgeProbe
ApBridgeProbe:
  mov   x10, x0
  mov   x11, #1

  .global ApBridgeReport
ApBridgeReport:
  isb
  mrs   x12, cntvct_el0
  bl    ApBridgeLookup
  cbz   x6, ApBridgeOff
  add   x7, x2, #(APB_OFF_RECORD - APB_OFF_PARAM)
  add   x7, x7, #R_REPORT
  add   x7, x7, x4, lsl #R_SHIFT
  mrs   x5, midr_el1
  mrs   x8, currentel
  str   x10, [x7, #RR_X0]
  stp   x5, x12, [x7, #RR_MIDR]
  mov   x13, #0
  mov   x14, #0
  cmp   x8, #0x4                        // EL1?
  mrs   x9, sctlr_el1
  stp   x8, x9, [x7, #RR_EL]
  b.ne  2f
  cbz   x11, 2f
  mrs   x5, pmcr_el0                    // its number of event counters differs between core types
  orr   x8, x8, x5, lsl #32
  str   x8, [x7, #RR_EL]
  ic    iallu
  dsb   nsh
  isb
  orr   x5, x9, #(1 << 12)              // instruction cache on, else this measures the memory
  msr   sctlr_el1, x5
  isb
  ldr   w17, [x2, #P_METER]
  cbz   w17, 5f
  msr   pmccfiltr_el0, xzr              // count in EL1
  mov   x5, #(1 << 31)
  msr   pmcntenset_el0, x5
  mrs   x5, pmcr_el0
  orr   x5, x5, #(1 << 0)               // E
  orr   x5, x5, #(1 << 6)               // LC: 64 bits
  bic   x5, x5, #(1 << 3)               // D: every cycle, not every 64th
  msr   pmcr_el0, x5
  isb
5:
  ldr   x15, [x2, #P_WARMUP]            // first round: let the clock settle, second round: count
  ldr   x16, [x2, #P_MEASURE]
1:
  cbz   w17, 6f
  isb
  mrs   x18, pmccntr_el0
6:
  mov   x13, #0
  mrs   x5, cntvct_el0
  add   x15, x15, x5
3:
  .rept 128
  add   x13, x13, #1                    // each one needs the result of the one before: one per cycle
  .endr
  mrs   x14, cntvct_el0
  cmp   x14, x15
  b.lo  3b
  cbz   x16, 4f
  mov   x15, x16
  mov   x16, #0
  b     1b
4:
  sub   x14, x14, x5
  cbz   w17, 7f
  isb
  mrs   x5, pmccntr_el0
  subs  x5, x5, x18
  csel  x13, x5, x13, ne                // a counter that stands still: keep the additions
7:
  msr   sctlr_el1, x9
  isb
2:
  stp   x13, x14, [x7, #RR_ADDS]
  dsb   sy
  mrs   x5, mpidr_el1
  str   x5, [x7, #RR_MPIDR]             // last: tells UEFI that the record is complete
  b     ApBridgeOff

// Copied to offset 0 of the test page. UEFI fills in the three addresses.
  .p2align 6
  .global ApBridgeTest
ApBridgeTest:
  .quad 0                               // +00
  .quad 0                               // +08
  adr   x1, 1f                          // +10 entry of the first test: load a pointer, jump
  ldr   x1, [x1]
  br    x1
  .long 0
1:
  .quad 0                               // +20 physical address of +30
  .quad 0                               // +28
  mov   x10, x0                         // +30 entry of the second test (fallback)
  mov   x11, #0
  ldr   x9, 2f
  br    x9
2:
  .quad 0                               // +40 physical address of ApBridgeReport
  .global ApBridgeTestEnd
ApBridgeTestEnd:

// -------------------------------------------------------------------------------------------------------------------
// The watching core.
//   x19 block        x20 parameter page   x21 deadline (0 = none)   x22 polls     x23 mailboxes already handled
//   w24 cores        w25 APB_HOW_*        x26 time of first sight   x27/x28 RAM   x29 cores through (fallback)
// -------------------------------------------------------------------------------------------------------------------
  .macro CASE mask, value, target
  mov   w9, #((\mask) & 0xffff)
  movk  w9, #(((\mask) >> 16) & 0xffff), lsl #16
  mov   w10, #((\value) & 0xffff)
  movk  w10, #(((\value) >> 16) & 0xffff), lsl #16
  and   w9, w8, w9
  cmp   w9, w10
  b.eq  \target
  .endm

  .p2align 6
  .global ApBridgeWatch
ApBridgeWatch:
  msr   daifset, #0xf
  adr   x19, ApBridgeCode
  add   x20, x19, #APB_OFF_PARAM
  add   x0, x19, #APB_OFF_VECTORS
  msr   vbar_el1, x0
  ic    iallu                           // this code was cleaned to memory: run it from the instruction cache
  dsb   nsh
  isb
  mrs   x0, sctlr_el1
  orr   x0, x0, #(1 << 12)
  msr   sctlr_el1, x0
  isb
  ldr   w24, [x20, #P_COUNT]
  ldp   x27, x28, [x20, #P_RAM_LO]
  ldr   w1, [x20, #P_BOOT]
  mov   x23, #1
  lsl   x23, x23, x1                    // the boot core's own mailbox is of no interest
  mov   x21, #0
  mov   x22, #0
  mov   w25, #APB_HOW_NONE
  mrs   x0, cntvct_el0
  str   x0, [x20, #W_T_START]
  mov   w0, #APB_STATE_WATCHING
  str   w0, [x20, #W_STATE]
  dsb   sy

.Lpoll:
  add   x22, x22, #1
  add   x4, x19, #APB_OFF_MAILBOX
  add   x4, x4, #MB_ENTRY
  //
  // An operating system has to bring its mailbox to memory before CPU_ON, because the new core reads it with the MMU
  // off. In case one leaves that to us, push the lines out now and then; not every time, it disturbs the other cores.
  //
  tst   x22, #7
  b.ne  2f
  mov   x1, x4
  mov   w5, w24
1:
  dc    civac, x1
  add   x1, x1, #0x1000
  subs  w5, w5, #1
  b.ne  1b
  dsb   sy
2:
  mov   x6, #0
.Lscan:
  ldr   x5, [x4]
  cbz   x5, .Lscan_next
  lsr   x7, x23, x6
  tbnz  x7, #0, .Lscan_next
  tst   x5, #3
  b.ne  .Lreject
  cmp   x5, x27
  b.lo  .Lreject
  cmp   x5, x28
  b.lo  .Lseen
.Lreject:
  ldr   w7, [x20, #W_REJECT]
  add   w7, w7, #1
  str   w7, [x20, #W_REJECT]
.Lscan_next:
  add   x4, x4, #0x1000
  add   x6, x6, #1
  cmp   x6, x24
  b.lo  .Lscan

  cmp   w25, #APB_HOW_HOOK
  b.ne  .Lorders
  //
  // Fallback: a core that came through has given the entry its instructions back. Replace them again as soon as it is
  // out of there, so that the next core finds them replaced however soon it comes. After the last one: leave.
  //
  ldr   x8, [x20, #H_ARMED]             // H_ARMED | H_PASSED << 32
  cbnz  w8, .Lorders
  lsr   x29, x8, #32
  bl    .Lsettle
  bl    .Larm
  ldr   w10, [x20, #P_OTHERS]
  cmp   w29, w10
  b.lo  .Lorders
  mov   w0, #APB_STATE_DONE
  b     .Lleave

.Lorders:
  ldr   x0, [x20, #P_GO]                // P_GO | P_STOP << 32
  tbnz  x0, #32, 6f
  cbz   w0, 5f
  mrs   x1, cntvct_el0
  cbnz  x21, 4f
  ldr   x2, [x20, #P_TIMEOUT]
  add   x21, x1, x2
4:
  cmp   x1, x21
  b.hs  7f
5:
  yield                                 // no WFE: it is a matter of microseconds when the time comes
  b     .Lpoll
6:
  mov   w0, #APB_STATE_STOPPED
  b     .Lleave
7:
  mov   w0, #APB_STATE_TIMEOUT
  b     .Lleave

// ---- a start address appeared: x4 = its place in the mailbox, x5 = the address, x6 = index
.Lseen:
  mov   x7, #1
  lsl   x7, x7, x6
  orr   x23, x23, x7
  cbz   w25, 1f
  ldr   w7, [x20, #P_SELF]              // fallback in use, nothing to do for another core
  cmp   w7, w6
  b.ne  .Lscan_next
  ldr   w8, [x20, #H_ARMED]             // this core itself is wanted, earlier than expected
  cbnz  w8, 2f
  bl    .Lsettle
  bl    .Larm
2:
  mov   w0, #APB_STATE_DONE
  b     .Lleave
1:
  isb
  mrs   x26, cntvct_el0
  dc    civac, x5
  add   x7, x5, #64
  dc    civac, x7
  dsb   sy
  //
  // Follow the entry code up to its first jump. Known shape: take the address of a word in this page, load it, jump
  // to it. w12 = register that holds a known address x14, w13 = register that was loaded from the known place x15.
  //
  mov   x7, x5
  mov   w12, #32
  mov   w13, #32
  mov   x14, #0
  mov   x15, #0
  mov   w16, #12
.Ldecode:
  ldr   w8, [x7]
  CASE  0xFFC00000, 0xF9400000, .Lldr            // ldr  xt, [xn, #imm]
  CASE  0xFF000000, 0x58000000, .Lldr_literal    // ldr  xt, label
  CASE  0xFFFFFC1F, 0xD61F0000, .Lbr             // br   xn
  CASE  0x9F000000, 0x10000000, .Ladr            // adr  xd, label
  CASE  0x9F000000, 0x90000000, .Ladrp           // adrp xd, label
  CASE  0xFF800000, 0x91000000, .Ladd            // add  xd, xn, #imm{, lsl #12}
  CASE  0xFFFFF01F, 0xD503201F, .Lnext           // nop, bti, ...
  CASE  0xFFFFF01F, 0xD503301F, .Lnext           // isb, dsb, dmb
  CASE  0xFFF8F01F, 0xD500401F, .Lnext           // msr daifset/daifclr/spsel, #imm
  b     .Lunknown
.Ladr:
  sbfx  x14, x8, #5, #19
  ubfx  x9, x8, #29, #2
  orr   x14, x9, x14, lsl #2
  add   x14, x14, x7
  b     .Lset_address
.Ladrp:
  sbfx  x14, x8, #5, #19
  ubfx  x9, x8, #29, #2
  orr   x14, x9, x14, lsl #2
  and   x9, x7, #~0xfff
  add   x14, x9, x14, lsl #12
  b     .Lset_address
.Ladd:
  ubfx  w9, w8, #5, #5
  cmp   w9, w12
  b.ne  .Lunknown
  ubfx  x10, x8, #10, #12
  tbz   w8, #22, 1f
  lsl   x10, x10, #12
1:
  add   x14, x14, x10
.Lset_address:
  and   w12, w8, #0x1f
  cmp   w12, w13
  b.ne  .Lnext
  mov   w13, #32
  b     .Lnext
.Lldr:
  ubfx  w9, w8, #5, #5
  cmp   w9, w12
  b.ne  .Lunknown
  ubfx  x10, x8, #10, #12
  add   x15, x14, x10, lsl #3
  b     .Lset_loaded
.Lldr_literal:
  sbfx  x10, x8, #5, #19
  add   x15, x7, x10, lsl #2
.Lset_loaded:
  and   w13, w8, #0x1f
  cmp   w13, w12
  b.ne  .Lnext
  mov   w12, #32
.Lnext:
  add   x7, x7, #4
  subs  w16, w16, #1
  b.ne  .Ldecode
  b     .Lunknown
.Lbr:
  ubfx  w9, w8, #5, #5
  cmp   w9, w13
  b.ne  .Lunknown
  cmp   w13, #31
  b.hs  .Lunknown
  //
  // x15 = the word that holds the jump target. It has to be in the start page and has to point into RAM.
  //
  tst   x15, #7
  b.ne  .Lunknown
  eor   x9, x15, x5
  lsr   x9, x9, #12
  cbnz  x9, .Lunknown
  dc    civac, x15                      // no old copy may stay in the caches of the boot core
  dsb   sy
  ldr   x16, [x15]
  adr   x9, ApBridgeEnter
  cmp   x16, x9
  b.eq  .Lagain
  tst   x16, #3
  b.ne  .Lunknown
  cmp   x16, x27
  b.lo  .Lunknown
  cmp   x16, x28
  b.hs  .Lunknown
  adr   x9, ApBridgeTails
  add   x9, x9, w13, uxtw #3
  adr   x10, ApBridgeTarget
  stp   x16, x9, [x10]                  // ApBridgeTarget, ApBridgeExit
  dsb   sy
  adr   x9, ApBridgeEnter
  mov   w11, #8
1:
  str   x9, [x15]                       // the one change: 8 bytes of data in the start page
  dsb   sy
  dc    civac, x15                      // a copy that got into a cache in between must not come back later
  dsb   sy
  ldr   x10, [x15]
  cmp   x10, x9
  b.eq  2f
  subs  w11, w11, #1
  b.ne  1b
  b     .Lgive_up
2:
  isb
  mrs   x17, cntvct_el0
  mov   w25, #APB_HOW_POINTER
  str   x15, [x20, #W_SLOT]
  str   x16, [x20, #W_TARGET]
  str   w13, [x20, #W_REG]
  bl    .Lnote
  mov   w0, #APB_STATE_DONE
  b     .Lleave

// ---- redirected already: the operating system came back from hibernation and restored its start page and, as ACPI NVS
//      memory, this block. The cores will find their way.
.Lagain:
  ldr   x16, ApBridgeTarget
  cbz   x16, .Lgive_up                  // it did not restore this block
  mov   x17, x26
  mov   w25, #APB_HOW_POINTER
  bl    .Lnote
  mov   w0, #APB_STATE_DONE
  b     .Lleave

// ---- entry code of another shape: replace its first 16 bytes, if UEFI allows it
.Lunknown:
  ldr   w9, [x20, #P_FLAGS]
  tbz   w9, #APB_FLAG_HOOK_BIT, .Lgive_up
  tst   x5, #7
  b.ne  .Lgive_up
  ldp   x8, x9, [x5]
  str   x5, [x20, #H_ENTRY]
  stp   x8, x9, [x20, #H_SAVE]
  str   wzr, [x20, #H_PASSED]
  bl    .Larm
  isb
  mrs   x17, cntvct_el0
  mov   w25, #APB_HOW_HOOK
  bl    .Lnote
  mov   w0, #APB_STATE_HOOKING
  str   w0, [x20, #W_STATE]
  dsb   sy
  ldr   w7, [x20, #P_SELF]
  cmp   w7, w6
  b.ne  .Lscan_next
  mov   w0, #APB_STATE_DONE             // it is this core that is wanted
  b     .Lleave
.Lgive_up:
  mov   x17, #0
  bl    .Lnote
  mov   w0, #APB_STATE_UNKNOWN
  b     .Lleave

// Write down what was found, mark number 0 shows it.  uses x0, x1, x2, x5, x7, x8, x9
.Lnote:
  str   w25, [x20, #W_HOW]
  stp   x26, x17, [x20, #W_T_SEEN]      // W_T_SEEN, W_T_DONE
  sub   x7, x4, #MB_ENTRY
  stp   x7, x5, [x20, #W_MAILBOX]       // W_MAILBOX, W_ENTRY
  cmp   w25, #APB_HOW_HOOK
  b.eq  1f
  ldr   w8, [x5]
  ldr   w9, [x5, #4]
  stp   w8, w9, [x20, #W_INSN]
  ldr   w8, [x5, #8]
  ldr   w9, [x5, #12]
  stp   w8, w9, [x20, #(W_INSN + 8)]
  mov   w1, #APB_MARK_GOOD
  cbnz  w25, 2f
  mov   w1, #(APB_MARK_BAD & 0xffff)
  movk  w1, #(APB_MARK_BAD >> 16), lsl #16
  b     2f
1:
  ldp   x8, x9, [x20, #H_SAVE]
  stp   x8, x9, [x20, #W_INSN]
  mov   w1, #APB_MARK_FALLBACK
2:
  mov   x0, #0
  mov   x2, x20
  b     ApBridgeMark                    // returns to the caller

// Replace the first 16 bytes of the entry.  uses x8..x11
.Larm:
  mov   w8, #0x0050
  movk  w8, #0x5800, lsl #16            // ldr x16, .+8
  mov   w9, #0x0200
  movk  w9, #0xd61f, lsl #16            // br  x16
  orr   x8, x8, x9, lsl #32
  adr   x9, ApBridgeHookEnter
  ldr   x10, [x20, #H_ENTRY]
  add   x11, x10, #8
  dc    civac, x10
  dc    civac, x11
  dsb   sy
  mov   w11, #1
  str   w11, [x20, #H_ARMED]
  dsb   sy
  str   x9, [x10, #8]                   // the address first, then both instructions in one write
  dsb   sy
  str   x8, [x10]
  dsb   sy
  ic    ialluis
  dsb   ish
  isb
  ret

// Wait until the core that came through last is out of the first instructions.  uses x8, x9
.Lsettle:
  ldr   x8, [x20, #H_TIME]
  ldr   x9, [x20, #P_SETTLE]
  add   x8, x8, x9
1:
  isb
  mrs   x9, cntvct_el0
  cmp   x9, x8
  b.lo  1b
  ret

// w0 = final state: seal the record and power off.
.Lleave:
  str   w0, [x20, #W_STATE]
  isb
  mrs   x1, cntvct_el0
  str   x1, [x20, #W_T_END]
  str   x22, [x20, #W_POLLS]
  dsb   sy
  add   x1, x20, #W_BASE
  mov   x2, #APB_CHECK
  mov   w3, #15
1:
  ldr   x4, [x1], #8
  eor   x2, x2, x4
  subs  w3, w3, #1
  b.ne  1b
  str   x2, [x1]                        // W_CHECK
  dsb   sy
  b     ApBridgeOff

ApBridgeFault:                          // x0 = vector number
  adr   x19, ApBridgeCode
  add   x20, x19, #APB_OFF_PARAM
  mrs   x1, esr_el1
  orr   x1, x1, x0, lsl #56
  mrs   x2, elr_el1
  sub   x2, x2, x19                     // offset in this file
  stp   x1, x2, [x20, #W_ESR]           // W_ESR, W_ELR
  mov   w0, #APB_STATE_FAULT
  b     .Lleave

  .org  ApBridgeCode + APB_OFF_VECTORS
  .irp  n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
  .p2align 7
  mov   x0, #\n
  b     ApBridgeFault
  .endr
  .p2align 7

  .global ApBridgeCodeEnd
ApBridgeCodeEnd:
  .size ApBridgeCode, . - ApBridgeCode
