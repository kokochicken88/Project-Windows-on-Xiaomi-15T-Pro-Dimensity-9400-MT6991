/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  ApBridge.h - protocol of ApBridgeDxe.

  For platforms where firmware below UEFI (for example a hypervisor that owns EL2) starts secondary cores through PSCI
  CPU_ON but loses the context_id: the core arrives with x0 = 0. Linux does not care, Windows does: its start code
  takes everything it needs from the structure x0 points to.

  How to use it on another platform:
    1. ACPI: FADT says PSCI compliant. The MADT has one GICC per core, the boot core first. A GICC that is Enabled
       (bit 0) is tested and stays enabled if it works; one that is only Online Capable (bit 3) is enabled if it works.
       ParkedAddress and the parking protocol version stay 0, ApBridgeDxe fills in what is needed.
    2. Call Prepare() once before the operating system's boot loader is started. It tests every core for real, changes
       the MADT in place and leaves one core watching. Until then nothing is started or changed.
    3. Look at GetReport() for what happened. Whatever fails, the worst result is a MADT with the boot core only.
  The driver knows nothing about the SoC. Nothing of the operating system is modified except 8 bytes of data in the
  page through which it starts its cores, and no operating system version is recognised or needed.
**/
#ifndef AP_BRIDGE_PROTOCOL_H_
#define AP_BRIDGE_PROTOCOL_H_

#define AP_BRIDGE_PROTOCOL_GUID \
  { 0x9b0e7a53, 0x41d6, 0x4c1f, { 0x8a, 0x27, 0xd5, 0x3c, 0x60, 0x1b, 0xf4, 0x92 } }

#define AP_BRIDGE_PROTOCOL_REVISION  0x00010001
#define AP_BRIDGE_CORES              32

#define AP_BRIDGE_FLAG_MARKS         0x1    // see Prepare()
#define AP_BRIDGE_FLAG_NO_FALLBACK   0x2

typedef struct _AP_BRIDGE_PROTOCOL AP_BRIDGE_PROTOCOL;

typedef enum {
  ApCoreBoot,             // the core UEFI runs on
  ApCoreGood,             // given to the operating system
  ApCoreLeftOut,          // works, but MaxCores was reached
  ApCoreNotOff,           // something else uses it
  ApCoreNoStart,          // CPU_ON refused, or the core never reported
  ApCoreNotOffAgain,      // started, but did not power off
  ApCoreSlow,             // below MinMhz
  ApCoreBridgeFailed      // started, but not with the right x0
} AP_CORE_STATUS;

typedef struct {
  UINT64            Mpidr;          // affinity, as in the MADT
  UINT32            Midr;
  UINT32            PmuCounters;    // PMCR_EL0.N, not filled in for the core that runs UEFI
  UINT32            Uid;            // ACPI processor UID
  AP_CORE_STATUS    Status;
  INT32             Psci;           // last PSCI error, 0 = none
  UINT32            StartUs;        // CPU_ON until its first instruction
  UINT32            OffUs;          // report written until PSCI calls it OFF
  UINT32            Mhz;            // measured with a chain of dependent additions, 0 = not measured
  BOOLEAN           KeepsContext;   // x0 arrived without help
  CHAR8             Stage;          // where it failed: P first test, B bridge, F fallback, W watching, 0 = it did not
  UINT32            Starts;         // how often it was started
  BOOLEAN           Arrived;        // the last start reached our code
  UINT32            OffTries;       // CPU_OFF calls at the last failure, 0 = it never got there
  INT32             OffError;       // CPU_OFF came back with this, 0 = it did not come back
  INT32             Affinity;       // AFFINITY_INFO at that moment: 0 on, 1 off, 2 being started
} AP_CORE_REPORT;

typedef enum {
  ApModeOff,              // boot core only
  ApModeNative,           // the firmware passes the context correctly: cores enabled, no bridge needed
  ApModeBridge            // cores enabled, one core is watching
} AP_BRIDGE_MODE;

typedef struct {          // what the bridge did the last time an operating system was started, if the memory survived
  BOOLEAN    Valid;
  UINT32     State;       // APB_STATE_* in ApBridgeLayout.h: 1 still watching, 2 done, 3 fallback, 4 timeout, ...
  UINT32     How;         // 1 = pointer replaced, 2 = fallback
  BOOLEAN    LeftUefi;    // ExitBootServices was reached
  UINT32     Expected;    // secondary cores offered to the operating system
  UINT32     Passed;      // secondary cores that came through the bridge
  UINT32     SeenMs;      // ExitBootServices until the first mailbox was written
  UINT32     PatchNs;     // mailbox seen until the start page was redirected
  UINT32     FirstNs;     // start page redirected until the first core came through
  UINT32     LastMs;      // ExitBootServices until the last core came through
  UINT32     Asked;       // bit i: the system wrote a start address into the mailbox of core i (MADT order, 0 = boot core)
  UINT32     Came;        // bit i: core i came through
  UINT32     CameUs[AP_BRIDGE_CORES];  // start page redirected until core i came through
  UINT64     Entry;       // start address found in the mailbox
  UINT32     Insn[4];     // the first instructions there
} AP_BRIDGE_LAST_RUN;

typedef struct {
  EFI_STATUS            Status;       // of the last Prepare()
  CONST CHAR8           *Text;        // one line: result or first reason for ApModeOff
  AP_BRIDGE_MODE        Mode;
  UINT32                Cores;        // entries in Core[]
  UINT32                ForOs;        // enabled in the MADT, boot core included
  UINT32                Watcher;      // index of the watching core
  UINT32                SpottedNs;    // self test: mailbox written until seen
  UINT32                PatchNs;      // self test: seen until redirected
  UINT32                FirstNs;      // self test: redirected until the first core arrived (the margin of the race)
  UINT32                FreeUs;       // self test: redirected until the watching core was OFF
  BOOLEAN               Fallback;     // self test of the fallback passed: it may be used
  UINT32                TestMs;       // duration of the self test
  EFI_PHYSICAL_ADDRESS  Block;        // the bridge's memory (ACPI NVS)
  UINT64                RamLo;        // start pages are accepted in this range
  UINT64                RamHi;
  CONST CHAR8           *Why;         // the last reason for ApModeOff, Text is the first trouble
  AP_BRIDGE_LAST_RUN    Last;
  AP_CORE_REPORT        Core[AP_BRIDGE_CORES];
} AP_BRIDGE_REPORT;

/**
  Test the cores and make them ready for the operating system. Can be called again (for example after the boot loader
  came back). Takes about 50 us to 15 ms per core and start, depending on how fast the platform powers up a core.

  @param MaxCores  0 = all, 1 = boot core only (nothing is started), n = boot core and n - 1 others in MADT order.
  @param MinMhz    cores that measure slower are not given to the operating system. 0 = do not check.
  @param Flags     AP_BRIDGE_FLAG_MARKS: show what happens while the operating system starts its cores, as small squares
                   in the upper left part of the screen. The first one is the watching core: green = start page
                   redirected, white = fallback, magenta = start code not understood. Then a green one for every core
                   that came through, in MADT order. No square at all: no start address was written into a mailbox.
                   AP_BRIDGE_FLAG_NO_FALLBACK: neither test nor use the fallback for unknown start code.
  @retval EFI_SUCCESS  the MADT is consistent with what the cores can do, see GetReport() for the mode.
  @retval other        no usable MADT, or the memory for the bridge is missing. The MADT was not touched.
**/
typedef
EFI_STATUS
(EFIAPI *AP_BRIDGE_PREPARE)(
  IN AP_BRIDGE_PROTOCOL  *This,
  IN UINT32              MaxCores,
  IN UINT32              MinMhz,
  IN UINT32              Flags
  );

/** The result of the last Prepare(), and before that what is known about the last run. At TPL_NOTIFY or below. **/
typedef
CONST AP_BRIDGE_REPORT *
(EFIAPI *AP_BRIDGE_GET_REPORT)(
  IN AP_BRIDGE_PROTOCOL  *This
  );

/**
  Start one core that is off, keep it busy for WarmupUs (100 ms at most), measure its clock with its cycle counter and
  power it off again. Afterwards no core is prepared for the operating system: call Prepare() again before starting one.

  @param Mpidr     the affinity as in the MADT
  @param Mhz       its clock
  @retval EFI_NOT_FOUND     not in the MADT, or it is the core that runs UEFI
  @retval EFI_NOT_READY     the core is not off
  @retval EFI_DEVICE_ERROR  it did not start, or did not measure anything
**/
typedef
EFI_STATUS
(EFIAPI *AP_BRIDGE_MEASURE_CLOCK)(
  IN  AP_BRIDGE_PROTOCOL  *This,
  IN  UINT64              Mpidr,
  IN  UINT32              WarmupUs,
  OUT UINT32              *Mhz
  );

struct _AP_BRIDGE_PROTOCOL {
  UINT32                  Revision;
  AP_BRIDGE_PREPARE       Prepare;
  AP_BRIDGE_GET_REPORT    GetReport;
  AP_BRIDGE_MEASURE_CLOCK MeasureClock;  // revision 1.1
};

#endif // AP_BRIDGE_PROTOCOL_H_
