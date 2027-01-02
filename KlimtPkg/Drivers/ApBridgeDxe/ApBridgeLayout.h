/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  ApBridgeLayout.h - the block of ACPI NVS memory shared by UEFI, the watching core and the starting cores.
  Only #defines: used by ApBridge.S and ApBridgeDxe.c.

  Who writes a cache line is fixed. UEFI (caches on) cleans its lines to memory; the cores run with the MMU off, so
  their accesses go straight to memory. No line has two writers at the same time.
**/
#ifndef AP_BRIDGE_LAYOUT_H_
#define AP_BRIDGE_LAYOUT_H_

#define APB_MAX_CORES        32
#define APB_OFF_CODE         0x0000        // code, exception vectors at +0x1000
#define APB_OFF_VECTORS      0x1000
#define APB_OFF_PARAM        0x2000
#define APB_OFF_RECORD       0x3000
#define APB_OFF_TEST         0x4000        // stand-in for the operating system's start page (self test)
#define APB_OFF_MAILBOX      0x5000        // one 4 KiB page per core, in MADT order

// ---- parameter page, written by UEFI
#define P_MAGIC              0x000         // u32
#define P_COUNT              0x004         // u32 cores in P_TABLE
#define P_SELF               0x008         // u32 index of the watching core
#define P_BOOT               0x00C         // u32 index of the boot core
#define P_FLAGS              0x010         // u32
#define P_RAM_LO             0x018         // u64 start pages must be inside [lo, hi)
#define P_RAM_HI             0x020         // u64
#define P_TIMEOUT            0x028         // u64 ticks after P_GO until the watching core gives up
#define P_SETTLE             0x030         // u64 ticks to stay away from a core that just got its instructions back
#define P_MEASURE            0x038         // u64 ticks for the clock measurement
// second line: orders to the running watching core
#define P_GO                 0x040         // u32 1 = boot services are gone, the operating system runs
#define P_STOP               0x044         // u32 1 = stop watching and power off
#define P_OTHERS             0x048         // u32 cores that the operating system starts before the watching core
#define P_CRC                0x04C         // u32 CRC-32 of P_MAGIC..P_MEASURE and the table (for the next boot)
#define P_FREQ               0x050         // u64 counter frequency
#define P_T_ARM              0x058         // u64 counter when the block was armed for the operating system
#define P_T_EBS              0x060         // u64 counter at ExitBootServices, 0 = not reached
#define P_WARMUP             0x068         // u64 ticks to keep a core busy before its clock is measured
#define P_EXPECT             0x070         // u32 secondary cores that are offered to the operating system
#define P_METER              0x074         // u32 1 = measure the clock with the cycle counter (only for MeasureClock)
#define P_POLL               0x078         // u64 ticks between two questions to PSCI
#define P_TABLE              0x200         // APB_MAX_CORES x u64 affinity (MPIDR & 0xFF00FFFFFF)

// ---- written by the watching core (offsets in the parameter page)
#define W_BASE               0x080         // 16 x u64, the last one is the check word
#define W_STATE              0x080         // u32 APB_STATE_*
#define W_HOW                0x084         // u32 APB_HOW_*
#define W_POLLS              0x088         // u64
#define W_T_START            0x090         // u64
#define W_T_SEEN             0x098         // u64 first mailbox write seen
#define W_T_DONE             0x0A0         // u64 start page redirected
#define W_T_END              0x0A8         // u64 before powering off
#define W_MAILBOX            0x0B0         // u64
#define W_ENTRY              0x0B8         // u64 entry address found in the mailbox
#define W_SLOT               0x0C0         // u64 address of the pointer that was replaced
#define W_TARGET             0x0C8         // u64 its original value
#define W_INSN               0x0D0         // 4 x u32 first instructions at the entry
#define W_REG                0x0E0         // u32 register used by the jump
#define W_REJECT             0x0E4         // u32 mailbox values that were no RAM address
#define W_ESR                0x0E8         // u64
#define W_ELR                0x0F0         // u64
#define W_CHECK              0x0F8         // u64 APB_CHECK ^ the 15 words before

// ---- marks on the screen, written by UEFI
#define P_MARK               0x100         // u64 address of the first mark in the frame buffer, 0 = none
#define P_MARK_LINE          0x108         // u32 bytes per line
#define P_MARK_STEP          0x10C         // u32 bytes from one mark to the next

// ---- hook fallback; H_ARMED: watching core sets, passing core clears
#define H_ARMED              0x140         // u32
#define H_PASSED             0x144         // u32
#define H_TIME               0x148         // u64 last pass
#define H_SAVE               0x180         // 2 x u64 original instructions
#define H_ENTRY              0x190         // u64

#define APB_WAIT_SHIFT       3             // a starting core waits at most 1/8 s for the watching core
#define APB_MAGIC            0x31425041    // "APB1"
#define APB_CHECK            0x5AC3        // start value of W_CHECK

#define APB_FLAG_HVC_BIT     0             // PSCI conduit is HVC (FADT)
#define APB_FLAG_HOOK_BIT    1             // the fallback may be used
#define APB_FLAG_HVC         (1 << APB_FLAG_HVC_BIT)
#define APB_FLAG_HOOK        (1 << APB_FLAG_HOOK_BIT)

#define APB_STATE_NONE       0
#define APB_STATE_WATCHING   1
#define APB_STATE_DONE       2             // start page redirected, core powered off
#define APB_STATE_HOOKING    3             // fallback in use
#define APB_STATE_TIMEOUT    4             // nobody started a core
#define APB_STATE_STOPPED    5
#define APB_STATE_UNKNOWN    6             // start code not understood and no fallback allowed
#define APB_STATE_FAULT      7

#define APB_HOW_NONE         0
#define APB_HOW_POINTER      1             // the pointer used by the entry jump was replaced (8 bytes of data)
#define APB_HOW_HOOK         2             // the first 16 bytes of the entry were replaced, each core restores them

// ---- record page: 64 bytes per core
#define R_PASS               0x000         // written when a core comes through the bridge
#define R_REPORT             0x800         // written by the self test
#define R_SHIFT              6
#define RP_COUNT             0x00          // u64
#define RP_TIME              0x08          // u64
#define RP_MAILBOX           0x10          // u64 x0 given to the operating system
#define RP_CHECK             0x18          // u64 APB_CHECK ^ the three words before
#define RR_X0                0x00          // u64 x0 as it arrived
#define RR_MPIDR             0x08          // u64 written last, never 0
#define RR_MIDR              0x10          // u64
#define RR_TIME              0x18          // u64
#define RR_EL                0x20          // u64 CurrentEL | PMCR_EL0 << 32
#define RR_SCTLR             0x28          // u64
#define RR_ADDS              0x30          // u64 dependent additions...
#define RR_TICKS             0x38          // u64 ...in this many counter ticks

// ---- marks: 16 x 16 pixels, 32 bits each. Colours that look the same in RGB and BGR.
#define APB_MARK_PIXELS      16
#define APB_MARK_GOOD        0x0000FF00    // green
#define APB_MARK_FALLBACK    0x00FFFFFF    // white
#define APB_MARK_BAD         0x00FF00FF    // magenta

// ---- offsets in the mailbox that Windows and the parking protocol use
#define MB_ID                0x000         // u32 processor id
#define MB_ENTRY             0x008         // u64 physical entry address
#define MB_OFF               0xF80         // ours, far behind what an operating system puts into its mailbox:
#define MBO_TIME             0x00          // u64 last CPU_OFF: time...
#define MBO_ERROR            0x08          // u64 ...result (it only returns when it failed)...
#define MBO_TRIES            0x10          // u64 ...number of calls

#endif // AP_BRIDGE_LAYOUT_H_
