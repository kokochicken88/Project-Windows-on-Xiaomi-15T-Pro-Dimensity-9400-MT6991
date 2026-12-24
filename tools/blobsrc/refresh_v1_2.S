/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Ko_KO_CHICKEN */
/*
 * refresh.S v1.2 -- source of mCrBlob[] in KlimtPkg/Drivers/KlimtGopDxe/KlimtGopDxe.c
 *
 * Position independent code for cpu3, started with PSCI CPU_ON (MMU off, x0 is not a
 * usable context, so the page address is taken with adr).  It keeps sending frames to the
 * command mode panel after ExitBootServices, and carries the USB "replug" agent.
 * Fallback path only: normally the GCE trigger loop sends the frames.
 *
 * The code sits at the start of a 4 KB page, the parameter block at page + 0x800:
 *   +0x18 u64 frames sent        +0x20 u64 DSI busy timeouts  +0x28 u64 last CNTVCT
 *   +0x30 u32 state (1 running, 2 stopped)
 *   +0x34 u32 agent state        +0x38 u32 agent frame counter
 *   +0x40 u32 control (0 = stop) +0x48 u64 CNTVCT ticks per frame
 *   +0x50 u64[4] mmsys mutex bases (0 = unused)               +0x70 u64 DSI base
 *   +0x80 u32 agent armed        +0x88 u64 address of xHCI USBCMD
 *   +0x90 u64 PMIF base          +0x98 u32 PMIF ACC word      +0x9C u32 PMIF WDATA word
 *   +0xA0 u32 frames to wait after RS=1                       +0xA4 u32 state timeout (frames)
 * The first cache line is written only by cpu3, the rest only by the boot core.
 *
 * Rebuild / compare:  tools/blobsrc/verify_blobs.sh
 */
        .arch   armv8-a
        .text
        .globl  _start
_start: adr     x20, _start
        add     x21, x20, #0x800
        mov     w0, #1
        str     w0, [x21, #0x30]                /* state = running */
        dsb     sy
        dc      civac, x21
        dsb     sy
        mrs     x22, cntvct_el0                 /* x22 = time of the next frame */

frame:  ldr     w0, [x21, #0x40]
        cbz     w0, stop
        ldr     x1, [x21, #0x48]
        add     x22, x22, x1
1:      mrs     x2, cntvct_el0
        cmp     x2, x22
        b.lo    1b
        sub     x3, x2, x22
        cmp     x3, x1
        b.lo    2f
        mov     x22, x2                         /* more than one period late: resync */

        /* enable every live mutex (MOD0 | MOD1 != 0) */
2:      add     x6, x21, #0x50
        mov     x4, #0
3:      ldr     x5, [x6, x4, lsl #3]
        cbz     x5, 6f
        mov     x7, #0
4:      add     x8, x5, x7, lsl #5
        ldr     w9, [x8, #0x34]
        ldr     w10, [x8, #0x38]
        orr     w9, w9, w10
        cbz     w9, 5f
        mov     w11, #1
        str     w11, [x8, #0x20]
5:      add     x7, x7, #1
        cmp     x7, #5
        b.lo    4b
6:      add     x4, x4, #1
        cmp     x4, #4
        b.lo    3b

        /* wait until DSI is idle (INTSTA bit 31), then send one frame */
        ldr     x12, [x21, #0x70]
        mov     w13, #0x200000
7:      ldr     w14, [x12, #0xc]
        tbz     w14, #31, 8f
        subs    w13, w13, #1
        b.ne    7b
        ldr     x15, [x21, #0x20]
        add     x15, x15, #1
        str     x15, [x21, #0x20]               /* busy timeout: skip this frame */
        b       9f
8:      dsb     sy
        mov     w16, #0x3909                    /* DCS 0x2C write_memory_start, long packet */
        movk    w16, #0x2c, lsl #16
        str     w16, [x12, #0x400]
        mov     w16, #0x8001
        str     w16, [x12, #0x44]
        str     wzr, [x12]
        mov     w16, #1
        str     w16, [x12]
        ldr     x15, [x21, #0x18]
        add     x15, x15, #1
        str     x15, [x21, #0x18]
9:      str     x2, [x21, #0x28]

        /* USB replug agent: 0 armed, 1 wait RS=0, 2 wait RS=1, 3 delay, 4 done, 5 timed out, 6 PMIF error */
        ldr     w0, [x21, #0x80]
        cbz     w0, flush
        ldr     w3, [x21, #0x34]
        cmp     w3, #4
        b.hs    flush
        ldr     w4, [x21, #0x38]
        add     w4, w4, #1
        ldr     x5, [x21, #0x88]
        ldr     w6, [x5]                        /* USBCMD */
        cbnz    w3, 10f
        mov     w3, #1
        mov     w4, #0
        b       save
10:     cmp     w3, #1
        b.ne    11f
        tbnz    w6, #0, tmo
        mov     w3, #2
        mov     w4, #0
        b       save
11:     cmp     w3, #2
        b.ne    12f
        tbz     w6, #0, tmo
        mov     w3, #3
        mov     w4, #0
        b       save
12:     ldr     w7, [x21, #0xa0]
        cmp     w4, w7
        b.lo    save
        mov     w3, #4
        b       vbus
tmo:    ldr     w7, [x21, #0xa4]
        cmp     w4, w7
        b.lo    save
        mov     w3, #5

        /* write the saved OTG_EN value back through PMIF SWINF2 (VBUS on again) */
vbus:   ldr     x8, [x21, #0x90]
        mov     w9, #0x100000
13:     ldr     w10, [x8, #0x8a8]
        tst     w10, #0xe
        b.eq    14f
        subs    w9, w9, #1
        b.ne    13b
        mov     w3, #6
        b       save
14:     ldr     w11, [x21, #0x9c]
        str     w11, [x8, #0x884]
        ldr     w11, [x21, #0x98]
        str     w11, [x8, #0x880]
        dsb     sy
        mov     w9, #0x100000
15:     ldr     w10, [x8, #0x8a8]
        tst     w10, #0xe
        b.eq    save
        subs    w9, w9, #1
        b.ne    15b
        mov     w3, #6
save:   str     w3, [x21, #0x34]
        str     w4, [x21, #0x38]
flush:  dsb     sy
        dc      civac, x21
        dsb     sy
        b       frame

stop:   mov     w0, #2
        str     w0, [x21, #0x30]                /* state = stopped */
        dsb     sy
        dc      civac, x21
        dsb     sy
        mov     x0, #0x2                        /* PSCI CPU_OFF 0x84000002 */
        movk    x0, #0x8400, lsl #16
        smc     #0
16:     wfe
        b       16b
