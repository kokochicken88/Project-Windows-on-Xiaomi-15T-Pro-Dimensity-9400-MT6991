/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Ko_KO_CHICKEN */
/*
 * stub5.S -- source of mStub[] in KlimtPkg/Drivers/KlimtPmProbeDxe/KlimtPmProbeDxe.c
 *
 * Entry point given to PSCI CPU_ON for cpu1..cpu7.  Records what the core sees on entry
 * (x0..x7, MPIDR, CNTVCT, CurrentEL, SCTLR) in its mailbox, then turns the core off again.
 * Mailbox: page + 0x800 + core * 0x80
 *   +0x00 u32 magic 0xC0DEBEEF  +0x08 MPIDR  +0x10 CNTVCT  +0x18 CurrentEL  +0x20 SCTLR_EL1
 *   +0x40..+0x78 x0..x7
 *
 * Rebuild / compare:  tools/blobsrc/verify_blobs.sh
 */
        .arch   armv8-a
        .text
        .globl  _start
_start: adr     x9, _start
        mrs     x10, mpidr_el1
        ubfx    x11, x10, #8, #8                /* core number = Aff1 */
        add     x9, x9, #0x800
        add     x9, x9, x11, lsl #7
        stp     x0, x1, [x9, #0x40]
        stp     x2, x3, [x9, #0x50]
        stp     x4, x5, [x9, #0x60]
        stp     x6, x7, [x9, #0x70]
        str     x10, [x9, #8]
        mrs     x2, cntvct_el0
        str     x2, [x9, #0x10]
        mrs     x3, CurrentEL
        str     x3, [x9, #0x18]
        mrs     x5, sctlr_el1
        str     x5, [x9, #0x20]
        mov     w4, #0xbeef
        movk    w4, #0xc0de, lsl #16
        str     w4, [x9]
        dsb     sy
        dc      civac, x9
        add     x12, x9, #0x40
        dc      civac, x12
        dsb     sy
        mov     x0, #0x2                        /* PSCI CPU_OFF 0x84000002 */
        movk    x0, #0x8400, lsl #16
        smc     #0
1:      wfe
        b       1b
