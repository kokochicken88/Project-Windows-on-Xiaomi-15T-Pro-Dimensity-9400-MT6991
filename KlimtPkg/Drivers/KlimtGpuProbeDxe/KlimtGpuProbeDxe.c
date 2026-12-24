/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtGpuProbeDxe v0.9 - gpu9 (gate for G5b, the WDDM render-only driver KlimtGpu.sys).
  gpu8 result: the G4 command stream ran (target C0FFEE42 600DF00D 0000D00E after ~70 us, no fault).
  v0.9 = v0.8 plus, after the GPU has been powered off again:
    1. GPR13 (IPI magic) is written back with the value read at the start, so the Windows driver can read it.
       (v0.8 and the vendor flow leave 0 there.)
    2. ACPI gate for \_SB.GPU0 (KlimtAcpiDxe v0.11): the flag page published under KLIMT_GPU_FLAG_GUID gets
       GVER 0x00090000, GRES (bit0 G4 passed, bit1 \klimt\gpu\nowddm found, bit2 no flag page, bit3 GPR13
       restored), GSEQ, and GMAG = 0x30555047 ("GPU0") only when G4 passed and no nowddm file exists on any
       file system. Otherwise GMAG stays 0 and Windows sees no GPU0 device (KlimtGpu.sys never loads).
       Recovery from a bad Windows driver: put an empty file \klimt\gpu\nowddm on the USB stick or the ESP.
  ---- v0.8 description follows ----
  KlimtGpuProbeDxe v0.8 - gpu8 (G4 of the "GPU in Windows" sub-project: first command stream).
  gpu7 result: MCU boots in ~400 us, global interface 3.10.0, 8 CSGs (stride 0xA0), CS0 features 0x0007107F,
  GLB PING acked after ~10 us.
  v0.8 adds G4 on top of v0.7: global configuration (core enable mask, timers, ALLOC_EN/POWEROFF/PROGRESS
  toggles), then CSG0/CS0 are programmed with one queue (ring buffer 4 KB in address space 1, ring input/output
  page and suspend buffer in the MCU address space), CSG0 is started, a 10-instruction command stream is put in
  the ring (MOVE48/MOVE32/STORE_MULTIPLE/WAIT/FLUSH_CACHE2) and the queue doorbell is rung.  The stream writes
  0xC0FFEE42 0x600DF00D (before a cache flush) and 0x0000D00E (after it) into a target page; the CPU reads the
  page back.  Then CSG0 is terminated and everything is shut down as in v0.7.
  Facts used for G4 (offsets and bit positions only, no code copied):
    command stream instruction = 64 bit, opcode in bits 63:56 (MIT-licensed Mesa genxml v13.xml):
      MOVE48 = 1 (imm 47:0, dst 55:48), MOVE32 = 2 (imm 31:0, dst 55:48), WAIT = 3 (wait mask 31:16),
      STORE_MULTIPLE = 21 (offset 15:0, mask 31:16, address register 47:40, first data register 55:48),
      FLUSH_CACHE2 = 36 (L2 mode 3:0, LSC mode 7:4: 1 clean, 3 clean+invalidate; other 11:8; wait mask 31:16;
      flush-id register 47:40; signal scoreboard 51:48).  Loads/stores use scoreboard 0.
    GLB input: +0 req, +4 ack_irq_mask, +8 doorbell_req, +0x10 progress_timer, +0x14 poweroff_timer,
      +0x18 core_en_mask (u64), +0x80 idle_timer; req bit 1 CFG_PROGRESS_TIMER, 2 CFG_ALLOC_EN,
      3 CFG_POWEROFF_TIMER, 7 COUNTER_EN, 8 PING, 10 IDLE_EN; output +0 ack, +8 doorbell_ack.
      Timer value = ceil(us * CNTFRQ / (10^6 << 10)).
    CSG input: +0 req (state 2:0, 0 terminate, 1 start; bit 4 ENDPOINT_CONFIG), +4 ack_irq_mask,
      +8 doorbell_req, +0x20 allow_compute (u64), +0x28 allow_fragment (u64), +0x30 allow_other,
      +0x34 endpoint_req (compute 7:0, fragment 15:8, tiler 19:16, priority 31:28; 32-bit before iface 4.0),
      +0x40 suspend_buf (u64, MCU VA), +0x48 protm_suspend_buf, +0x50 config (address space).
      Output: +0 ack, +8 doorbell_ack, +0x18 status_state.
    CS input: +0 req (state 2:0, bit 8 IDLE_SYNC_WAIT, bit 10 IDLE_EMPTY), +4 config (priority 3:0,
      doorbell 15:8), +0xC ack_irq_mask, +0x10 ringbuf_base (u64, group VA), +0x18 ringbuf_size,
      +0x30 ringbuf_input (u64, MCU VA of {u64 insert; u64 extract}), +0x38 ringbuf_output (u64, MCU VA of
      {u64 extract; u32 active}).  Output: +0 ack, +0x40 status_cmd_ptr, +0x48 status_wait,
      +0x5C status_scoreboards, +0x60 status_blocked_reason, +0x80 fault, +0x84 fatal, +0x88 fault_info,
      +0x90 fatal_info.
    A CSG request is delivered by toggling bit n of GLB doorbell_req and ringing doorbell 0; queue doorbell
      of CSG n = n + 1 (MMIO GPU + 0x80000 + 0x10000 * doorbell).
  ---- v0.7 description follows ----
  KlimtGpuProbeDxe v0.7 - gpu7 (G3 completion of the "GPU in Windows" sub-project).
  gpu6 result: the MCU DID boot (firmware wrote global interface version 3.10.0, JOB_IRQ bit 31 set after
  shutdown), but v0.6 reported "did NOT boot" because its wait loop broke at once on an MMU_IRQ_RAWSTAT bit 16
  that was already set before the MCU was started.
  v0.7: (1) MMU IRQ is logged and cleared after the AS0 update, and only NEW faults (or MCU halt/fatal) end the
  wait; the time the firmware needs to publish its interface is measured; (2) the group/stream interfaces of the
  firmware are listed (CSG0/CS0 control blocks: features, input/output VA, suspend size, stream count/stride);
  (3) first host<->firmware handshake: GLB_REQ bit 8 (PING) is toggled, the global doorbell is rung
  (GPU + 0x80000, doorbell 0) and GLB_ACK bit 8 must follow.
  Facts used for (2)/(3): group control blocks at shared-region offset 0x1000 + n * group_stride, stream control
  blocks at group block + 0x40 + n * stream_stride; group control = features, input VA, output VA, suspend size,
  protected suspend size, stream count, stream stride; stream control = features, input VA, output VA;
  GLB input word 0 = REQ, output word 0 = ACK, output word 4 = halt status; CSF doorbell n at 0x80000 + n * 0x10000.
  Everything else as v0.6 (G2 power on via GPUEB, CSF firmware load, power off at the end).
  gpu5 history: v0.3 froze on an unmapped shared area; v0.5 maps it through the GCD (UC) - kept here.

  The live DT from the phone (G0 collection 2026-11-27) confirms gpueb_mem_addr = 0xFC810000, gpueb_mem_size =
  0x180000, MEM_ID_GPUFREQ = 0x4000 and the mailbox tables below.

  Facts used:
    GPUEB GPR       0x4B09FD00, 32 x 4 B.  GPR10 = low-power state (1 = running).  GPR13 = IPI magic number that
                    GPUEB leaves for the AP; the AP reads it once and then writes 0 to GPR13.
    mailbox SRAM    0x4B09FD80, 160 slots x 4 B.  Pin slots are laid out send pins first, then recv pins, in id
                    order.  Send sizes 4,8,3,6,9,4,6,6,1,4,4,1 (sum 56); recv sizes 4,8,...
                    IPI_ID_GPUFREQ = id 1: send slots 4..11 (0x4B09FD90), recv slots 60..67 (0x4B09FE70),
                    pin bit 1<<1 on both sides.  The payload is written raw (no header).
    mailbox regs    send-status 0x4B170000 (bit set = previous message not yet taken), set 0x4B170004 (write
                    1<<pin to ring GPUEB), clr 0x4B170074 (write 1<<pin to ack a reply), recv-status 0x4B170078.
    gpufreq message 8 words: [0] magic, [1] command, [2] target, [3] pad, [4..7] union.
                    CMD_INIT_SHARED_MEM = 0: [4..5] = 64-bit PA, [6] = size.
                    CMD_POWER_CONTROL   = 6: [4] = 1 on / 0 off.  Reply [4] = return value (>= 0 power count).
    shared memory   GPUEB reserved DRAM 0x0FC810000 (mblock "GPUEB_SHARED"); the first 16 KB is the gpufreq status
                    area handed to GPUEB with CMD_INIT_SHARED_MEM.  Reserved here as EfiReservedMemoryType so
                    neither UEFI nor Windows reuse it.

  Safety:
    - voltage, PLL and power sequencing stay inside GPUEB firmware; this driver never writes a regulator,
      PLL or MFG_RPC register.
    - every precondition is checked first (MFG0 on, GPR10 = 1, magic present, mailbox pin idle, shared memory
      range not used by anybody in UEFI).  Any failure -> stop before sending anything.
    - Mali registers are read only when MFG_RPC PWR_STATUS shows MFG0 and MFG1 on (otherwise the bus hangs).
    - power off again at the end (KLIMT_GPU9_POWER_OFF_AFTER).
  Runs once at ReadyToBoot + 8 s (TPL_CALLBACK). Log lines start with "GPU9".
**/
#include <PiDxe.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/TimerLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>

#define KLIMT_GPU9_POWER_OFF_AFTER  1
#define KLIMT_GPU9_G4               1
#define KLIMT_GPU_FLAG_GUID   { 0x6b9c3f1e, 0x5d2a, 0x4c7b, { 0x9e, 0x41, 0x2a, 0x7d, 0x0c, 0x53, 0x91, 0xe8 } }
#define GPU0_FLAG_MAGIC       0x30555047U       // "GPU0"
#define NOWDDM_PATH           L"\\klimt\\gpu\\nowddm"
STATIC BOOLEAN  mG4Pass = FALSE;

#define GPU_DELAY_100NS      (80ULL * 1000 * 1000)      // RTB + 8 s

#define CKSYS_CLK_CFG_6      0x10000070ULL
#define VLP_CLK_CFG_6        0x1C000070ULL
#define SPM_MFG0_PWR_CON     0x1C004EA8ULL
#define GPUEB_GPR            0x4B09FD00ULL
#define GPUEB_MBOX0          0x4B09FD80ULL
#define GPUEB_MBOX_REG       0x4B170000ULL
#define MBOX_SEND_STA        (GPUEB_MBOX_REG + 0x00)
#define MBOX_SET             (GPUEB_MBOX_REG + 0x04)
#define MBOX_CLR             (GPUEB_MBOX_REG + 0x74)
#define MBOX_RECV_STA        (GPUEB_MBOX_REG + 0x78)
#define MFG_VCORE_AO         0x4B860000ULL
#define MFG_VCORE_DEVAPC     0x4B8B0000ULL
#define MFG_RPC              0x4B800000ULL
#define MFG_TOP              0x48500000ULL
#define MFG_SMMU             0x48600000ULL
#define MALI                 0x48000000ULL

#define GPUFREQ_PIN          1
#define GPUFREQ_SEND_SLOT    4
#define GPUFREQ_RECV_SLOT    60
#define GPUFREQ_MSG_WORDS    8
#define CMD_INIT_SHARED_MEM  0
#define CMD_POWER_CONTROL    6
#define IPI_TIMEOUT_US       500000

#define SHMEM_PA             0x0FC810000ULL
#define SHMEM_SIZE           0x4000U

#define GICD                 0x0C400000ULL
#define GPUEB_INTID          640U                      // DT GIC_SPI 608 + 32

#define C_WHITE   0x00FFFFFF
#define C_CYAN    0x0000FFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED     0x00FF4040

STATIC CONST EFI_GUID         mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL    *mDiag         = NULL;
STATIC EFI_EVENT              mRtbEvent      = NULL;
STATIC EFI_EVENT              mTimerEvent    = NULL;

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[110];
  VA_LIST  Args;

  if (mDiag == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag))) {
      mDiag = NULL;
      return;
    }
  }

  if ((mDiag->Revision < KLIMT_DIAG_PROTOCOL_REVISION) || (mDiag->PrintLine == NULL)) {
    return;
  }

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  mDiag->PrintLine (Color, Buf);
}

#define R(a)  MmioRead32 ((UINTN)(a))

//
// MTK PWR_CON: bit30 PWR_ACK, bit31 PWR_ACK_2ND (same layout as the SPM domains used elsewhere in KlimtPkg).
//
STATIC
CONST CHAR8 *
PwrStr (
  IN UINT32  V
  )
{
  switch (V >> 30) {
    case 3:  return "ON";
    case 0:  return "off";
    default: return "half";
  }
}

STATIC
VOID
ProbeAlwaysOn (
  OUT UINT32  *Status
  )
{
  UINT32  Cfg6, Id, Pwr0, Pwr1, Pwr2, Pwr37, St, St2, St1, St21, Ro0;
  UINT32  i;

  Log (C_WHITE, "GPU9 > VLP CLK_CFG_6 1C000070 + SPM mfg0 1C004EA8");
  Cfg6 = R (VLP_CLK_CFG_6);
  Log (C_CYAN, "GPU9 VLP CLK_CFG_6=%08x  PDN_MFG_EB(b23)=%u (%a)  cksys 10000070=%08x", Cfg6, (Cfg6 >> 23) & 1,
    ((Cfg6 >> 23) & 1) ? "GPUEB clock OFF" : "GPUEB clock on", R (CKSYS_CLK_CFG_6));
  Log (C_CYAN, "GPU9 SPM mfg0_pwr_con=%08x (%a)", R (SPM_MFG0_PWR_CON), PwrStr (R (SPM_MFG0_PWR_CON)));

  Log (C_WHITE, "GPU9 > MFG_VCORE_AO 4B860000");
  Id = R (MFG_VCORE_AO + 0x128);
  Log (C_CYAN, "GPU9 AO id128=%08x (%a) dummy18=%08x 1C=%08x clk78=%08x", Id,
    (Id == 0x101) ? "MT6991 B0/E2" : (Id == 0) ? "MT6991 A0/E1" : "unknown", R (MFG_VCORE_AO + 0x18),
    R (MFG_VCORE_AO + 0x1C), R (MFG_VCORE_AO + 0x78));
  Log (C_CYAN, "GPU9 AO protect sta88=%08x sodiCC=%08x fastref0C=%08x dreqB4=%08x", R (MFG_VCORE_AO + 0x88),
    R (MFG_VCORE_AO + 0xCC), R (MFG_VCORE_AO + 0x0C), R (MFG_VCORE_AO + 0xB4));
  Log (C_WHITE, "GPU9 > MFG_VCORE_DEVAPC 4B8B0000");
  Log (C_CYAN, "GPU9 DEVAPC vio_mask0=%08x vio_sta0=%08x shft=%08x", R (MFG_VCORE_DEVAPC + 0x000),
    R (MFG_VCORE_DEVAPC + 0x400), R (MFG_VCORE_DEVAPC + 0xF20));

  Log (C_WHITE, "GPU9 > MFG_RPC 4B800000");
  Pwr1  = R (MFG_RPC + 0x500);
  Pwr0  = R (MFG_RPC + 0x504);
  Pwr2  = R (MFG_RPC + 0x508);
  Pwr37 = R (MFG_RPC + 0x594);
  St    = R (MFG_RPC + 0x600);
  St2   = R (MFG_RPC + 0x604);
  St1   = R (MFG_RPC + 0x608);
  St21  = R (MFG_RPC + 0x60C);
  Log (C_CYAN, "GPU9 RPC MFG0=%08x(%a) MFG1=%08x(%a) MFG2=%08x(%a) MFG37=%08x(%a)", Pwr0, PwrStr (Pwr0), Pwr1,
    PwrStr (Pwr1), Pwr2, PwrStr (Pwr2), Pwr37, PwrStr (Pwr37));
  Log (C_CYAN, "GPU9 RPC PWR_STATUS 600=%08x 604=%08x 608=%08x 60C=%08x", St, St2, St1, St21);
  //
  // MFG3..MFG36 (shader stacks / cores): 0x50C..0x590 step 4 except the ones above. Print compactly.
  //
  for (i = 3; i <= 36; i += 6) {
    UINT32  k;
    CHAR8   Line[96];
    UINTN   n;

    n = AsciiSPrint (Line, sizeof (Line), "GPU9 RPC");
    for (k = i; (k < i + 6) && (k <= 36); k++) {
      n += AsciiSPrint (Line + n, sizeof (Line) - n, " %u=%08x", k, R (MFG_RPC + 0x500 + 4 * k));
    }

    Log (C_WHITE, "%a", Line);
  }

  Ro0 = R (MFG_RPC + 0x9A4);
  Log (C_CYAN, "GPU9 GHPM cfg800=%08x ro0=%08x (state=%02x pwr=%u tmo=%u) ro1=%08x ro2=%08x", R (MFG_RPC + 0x800), Ro0,
    Ro0 & 0xFF, (Ro0 >> 16) & 1, (Ro0 >> 18) & 1, R (MFG_RPC + 0x9A8), R (MFG_RPC + 0x9AC));
  Log (C_CYAN, "GPU9 RPC dummy650=%08x 658=%08x slvprot78=%08x prot90=%08x brisket620=%08x", R (MFG_RPC + 0x650),
    R (MFG_RPC + 0x658), R (MFG_RPC + 0x078), R (MFG_RPC + 0x090), R (MFG_RPC + 0x620));
  *Status = St;
}


//
// Print Count words from Base, 6 per line, skipping lines that are all zero; returns non-zero word count.
//
STATIC
UINT32
DumpWords (
  IN CONST CHAR8  *Tag,
  IN UINT64       Base,
  IN UINT32       Count
  )
{
  UINT32  i, k, v[6], Nz;
  BOOLEAN Any;

  Nz = 0;
  for (i = 0; i < Count; i += 6) {
    Any = FALSE;
    for (k = 0; k < 6; k++) {
      v[k] = (i + k < Count) ? R (Base + 4 * (i + k)) : 0;
      if (v[k] != 0) {
        Any = TRUE;
        Nz++;
      }
    }

    if (Any) {
      Log (C_WHITE, "GPU9 %a+%03x %08x %08x %08x %08x %08x %08x", Tag, i * 4, v[0], v[1], v[2], v[3], v[4], v[5]);
    }
  }

  return Nz;
}


#define W(a, v)  MmioWrite32 ((UINTN)(a), (v))

STATIC UINT32  mMagic = 0;
STATIC UINT32  mStepNo = 0;

STATIC
VOID
Step (
  IN CONST CHAR8  *What
  )
{
  mStepNo++;
  Log (C_YELLOW, "GPU9 > step %u %a", mStepNo, What);
  gBS->Stall (30000);
}

STATIC
UINT64
ReadCurrentEl (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (V));
  return (V >> 2) & 3;
}

//
// Stage-1 translation check (never faults): returns PAR_EL1 (bit0 F = 1 -> translation fault).
//
STATIC
UINT64
AtCheck (
  IN UINT64   Va,
  IN BOOLEAN  Write
  )
{
  UINT64  Par;

  if (ReadCurrentEl () == 2) {
    if (Write) {
      __asm__ volatile ("at s1e2w, %0" : : "r" (Va) : "memory");
    } else {
      __asm__ volatile ("at s1e2r, %0" : : "r" (Va) : "memory");
    }
  } else {
    if (Write) {
      __asm__ volatile ("at s1e1w, %0" : : "r" (Va) : "memory");
    } else {
      __asm__ volatile ("at s1e1r, %0" : : "r" (Va) : "memory");
    }
  }

  __asm__ volatile ("isb\n mrs %0, par_el1" : "=r" (Par) : : "memory");
  return Par;
}

STATIC
VOID
LogAt (
  IN CONST CHAR8  *Name,
  IN UINT64       Va
  )
{
  UINT64  R1, Wr;

  R1 = AtCheck (Va, FALSE);
  Wr = AtCheck (Va, TRUE);
  Log (((R1 | Wr) & 1) ? C_RED : C_CYAN, "GPU9 AT %a %lx: R par=%lx (%a) W par=%lx (%a) attr=%02x", Name, Va, R1,
    (R1 & 1) ? "FAULT" : "ok", Wr, (Wr & 1) ? "FAULT" : "ok", (UINT32)((R1 >> 56) & 0xFF));
}

//
// Make the shared area addressable: GCD lookup, add as reserved if absent, set uncached. Returns TRUE if mapped.
//
STATIC
BOOLEAN
MapShmem (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Desc;

  Status = gDS->GetMemorySpaceDescriptor (SHMEM_PA, &Desc);
  if (EFI_ERROR (Status)) {
    Log (C_RED, "GPU9 GCD lookup %lx %r", SHMEM_PA, Status);
    return FALSE;
  }

  Log (C_CYAN, "GPU9 GCD %lx: base %lx len %lx type %u cap %lx attr %lx", SHMEM_PA, Desc.BaseAddress, Desc.Length,
    Desc.GcdMemoryType, Desc.Capabilities, Desc.Attributes);
  if (Desc.GcdMemoryType == EfiGcdMemoryTypeNonExistent) {
    if (Desc.BaseAddress + Desc.Length < SHMEM_PA + SHMEM_SIZE) {
      Log (C_RED, "GPU9 GCD hole too small -> refuse");
      return FALSE;
    }

    Status = gDS->AddMemorySpace (EfiGcdMemoryTypeReserved, SHMEM_PA, SHMEM_SIZE, EFI_MEMORY_UC);
    Log (EFI_ERROR (Status) ? C_RED : C_GREEN, "GPU9 GCD AddMemorySpace(reserved, UC cap) %r", Status);
    if (EFI_ERROR (Status)) {
      return FALSE;
    }
  } else if ((Desc.GcdMemoryType != EfiGcdMemoryTypeReserved) && (Desc.GcdMemoryType != EfiGcdMemoryTypeSystemMemory)) {
    Log (C_RED, "GPU9 GCD type %u unexpected -> refuse", Desc.GcdMemoryType);
    return FALSE;
  } else if ((Desc.Capabilities & EFI_MEMORY_UC) == 0) {
    Status = gDS->SetMemorySpaceCapabilities (SHMEM_PA, SHMEM_SIZE, Desc.Capabilities | EFI_MEMORY_UC);
    Log (EFI_ERROR (Status) ? C_RED : C_CYAN, "GPU9 GCD add UC capability %r", Status);
  }

  Status = gDS->SetMemorySpaceAttributes (SHMEM_PA, SHMEM_SIZE, EFI_MEMORY_UC);
  Log (EFI_ERROR (Status) ? C_RED : C_GREEN, "GPU9 GCD SetMemorySpaceAttributes(UC) %r", Status);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  LogAt ("shmem now", SHMEM_PA);
  LogAt ("shmem+3FFC now", SHMEM_PA + SHMEM_SIZE - 4);
  return ((AtCheck (SHMEM_PA, TRUE) | AtCheck (SHMEM_PA + SHMEM_SIZE - 4, TRUE)) & 1) == 0;
}

STATIC
VOID
CheckGic (
  VOID
  )
{
  UINT32  Reg, Bit, En, Pend;

  Reg  = GPUEB_INTID / 32;
  Bit  = 1U << (GPUEB_INTID % 32);
  En   = R (GICD + 0x100 + 4 * Reg);
  Pend = R (GICD + 0x200 + 4 * Reg);
  Log (C_CYAN, "GPU9 GIC ctlr=%08x INTID %u: isenabler%u=%08x (%a) ispendr=%08x (%a) irouter=%lx", R (GICD),
    GPUEB_INTID, Reg, En, (En & Bit) ? "ENABLED" : "off", Pend, (Pend & Bit) ? "PENDING" : "idle",
    MmioRead64 ((UINTN)(GICD + 0x6000 + 8 * GPUEB_INTID)));
  if ((En & Bit) != 0) {
    Step ("GIC: disable INTID 640 (ICENABLER)");
    W (GICD + 0x180 + 4 * Reg, Bit);
    Log (C_GREEN, "GPU9 GIC INTID %u disabled, isenabler now %08x", GPUEB_INTID, R (GICD + 0x100 + 4 * Reg));
  }
}

//
// Check that [SHMEM_PA, SHMEM_PA + SHMEM_SIZE) is free for us: either not described in the UEFI memory map
// (outside UEFI's RAM) or already reserved, or conventional memory that we then allocate as reserved.
// Anything else (boot services / loader / runtime data, MMIO) -> refuse.
//
STATIC
BOOLEAN
ReserveShmem (
  VOID
  )
{
  EFI_STATUS             Status;
  UINTN                  MapSize, MapKey, DescSize, n;
  UINT32                 DescVer;
  EFI_MEMORY_DESCRIPTOR  *Map, *D;
  UINT64                 End;
  UINT32                 Type;
  BOOLEAN                Found, Whole;
  EFI_PHYSICAL_ADDRESS   Pa;

  MapSize = 0;
  Map     = NULL;
  Status  = gBS->GetMemoryMap (&MapSize, NULL, &MapKey, &DescSize, &DescVer);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    Log (C_RED, "GPU9 GetMemoryMap size query %r", Status);
    return FALSE;
  }

  MapSize += 8 * DescSize;
  Map      = AllocatePool (MapSize);
  if (Map == NULL) {
    return FALSE;
  }

  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVer);
  if (EFI_ERROR (Status)) {
    Log (C_RED, "GPU9 GetMemoryMap %r", Status);
    FreePool (Map);
    return FALSE;
  }

  Found = FALSE;
  Whole = FALSE;
  Type  = 0;
  for (n = 0; n < MapSize / DescSize; n++) {
    D   = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + n * DescSize);
    End = D->PhysicalStart + EFI_PAGES_TO_SIZE (D->NumberOfPages);
    if ((SHMEM_PA < End) && (SHMEM_PA + SHMEM_SIZE > D->PhysicalStart)) {
      if (Found && (D->Type != Type)) {
        Log (C_RED, "GPU9 shmem range spans several memory types -> refuse");
        FreePool (Map);
        return FALSE;
      }

      Found = TRUE;
      Type  = D->Type;
      Whole = (D->PhysicalStart <= SHMEM_PA) && (End >= SHMEM_PA + SHMEM_SIZE);
      Log (C_CYAN, "GPU9 shmem desc %lx..%lx type %u attr %lx", D->PhysicalStart, End, D->Type, D->Attribute);
    }
  }

  FreePool (Map);
  if (!Found) {
    Log (C_CYAN, "GPU9 shmem %lx not in UEFI memory map (outside UEFI RAM) -> use as is", SHMEM_PA);
    return TRUE;
  }

  if (Type == EfiReservedMemoryType) {
    Log (C_CYAN, "GPU9 shmem already reserved -> use as is");
    return TRUE;
  }

  if ((Type == EfiConventionalMemory) && Whole) {
    Pa     = SHMEM_PA;
    Status = gBS->AllocatePages (AllocateAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (SHMEM_SIZE), &Pa);
    Log (EFI_ERROR (Status) ? C_RED : C_GREEN, "GPU9 shmem AllocatePages(reserved) %r", Status);
    return !EFI_ERROR (Status);
  }

  Log (C_RED, "GPU9 shmem in use (type %u) -> refuse", Type);
  return FALSE;
}

//
// One gpufreq request/reply round trip over GPUEB mailbox pin 1 (polling). Returns TRUE when the reply came.
//
STATIC
BOOLEAN
GpufreqIpi (
  IN  CONST CHAR8  *Name,
  IN  UINT32       *Msg,
  OUT UINT32       *Reply
  )
{
  UINT32   i, t, Bit, SendSta, RecvSta, Stage;
  EFI_TPL  OldTpl;

  Bit = 1U << GPUFREQ_PIN;
  for (t = 0; (R (MBOX_SEND_STA) & Bit) != 0; t += 10) {
    if (t >= IPI_TIMEOUT_US) {
      Log (C_RED, "GPU9 %a: send pin busy (send_sta=%08x) -> not sent", Name, R (MBOX_SEND_STA));
      return FALSE;
    }

    gBS->Stall (10);
  }

  if ((R (MBOX_RECV_STA) & Bit) != 0) {
    Log (C_YELLOW, "GPU9 %a: stale reply bit set (recv_sta=%08x) -> clearing first", Name, R (MBOX_RECV_STA));
    Step ("mbox CLR (stale reply)");
    W (MBOX_CLR, Bit);
  }

  Msg[0] = mMagic;
  Step ("mbox slot 4..11 write (GPUEB SRAM 4B09FD90)");
  for (i = 0; i < GPUFREQ_MSG_WORDS; i++) {
    W (GPUEB_MBOX0 + 4 * (GPUFREQ_SEND_SLOT + i), Msg[i]);
  }

  Log (C_CYAN, "GPU9 %a: slots written, readback %08x %08x %08x %08x %08x", Name, R (GPUEB_MBOX0 + 4 * 4),
    R (GPUEB_MBOX0 + 4 * 5), R (GPUEB_MBOX0 + 4 * 6), R (GPUEB_MBOX0 + 4 * 8), R (GPUEB_MBOX0 + 4 * 9));
  Log (C_WHITE, "GPU9 %a: cmd=%u w2=%08x w4=%08x w5=%08x w6=%08x", Name, Msg[1], Msg[2], Msg[4], Msg[5], Msg[6]);
  Step ("mbox SET 4B170004 = 2 (ring GPUEB), reply poll at TPL_HIGH");

  //
  // Ring + poll with CPU interrupts masked; nothing is logged in between.
  //
  OldTpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  MemoryFence ();
  W (MBOX_SET, Bit);
  Stage = 0;
  for (t = 0; t < IPI_TIMEOUT_US; t += 10) {
    if ((R (MBOX_RECV_STA) & Bit) != 0) {
      Stage = 1;
      break;
    }

    MicroSecondDelay (10);
  }

  SendSta = R (MBOX_SEND_STA);
  RecvSta = R (MBOX_RECV_STA);
  if (Stage == 1) {
    for (i = 0; i < GPUFREQ_MSG_WORDS; i++) {
      Reply[i] = R (GPUEB_MBOX0 + 4 * (GPUFREQ_RECV_SLOT + i));
    }

    W (MBOX_CLR, Bit);
  }

  gBS->RestoreTPL (OldTpl);

  if (Stage == 0) {
    Log (C_RED, "GPU9 %a: NO reply in %u ms (send_sta=%08x recv_sta=%08x)", Name, IPI_TIMEOUT_US / 1000, SendSta,
      RecvSta);
    return FALSE;
  }

  Log (C_GREEN, "GPU9 %a reply %uus: %08x %08x %08x %08x %08x %08x %08x %08x", Name, t, Reply[0], Reply[1], Reply[2],
    Reply[3], Reply[4], Reply[5], Reply[6], Reply[7]);
  Log (C_CYAN, "GPU9 %a: after clr send_sta=%08x recv_sta=%08x", Name, R (MBOX_SEND_STA), R (MBOX_RECV_STA));
  return TRUE;
}

STATIC
UINT32
PowerControl (
  IN UINT32  On
  )
{
  UINT32  Msg[GPUFREQ_MSG_WORDS], Reply[GPUFREQ_MSG_WORDS];

  ZeroMem (Msg, sizeof (Msg));
  Msg[1] = CMD_POWER_CONTROL;
  Msg[4] = On;
  if (!GpufreqIpi (On ? "PWR_ON" : "PWR_OFF", Msg, Reply)) {
    return 0x80000000;
  }

  Log (((INT32)Reply[4] >= 0) ? C_GREEN : C_RED, "GPU9 POWER_CONTROL(%u) return=%d", On, (INT32)Reply[4]);
  return Reply[4];
}

STATIC
VOID
DumpShmem (
  IN CONST CHAR8  *When
  )
{
  InvalidateDataCacheRange ((VOID *)(UINTN)SHMEM_PA, SHMEM_SIZE);
  Log (C_WHITE, "GPU9 > shmem %lx (%a)", SHMEM_PA, When);
  Log (C_CYAN, "GPU9 shmem non-zero words %u of %u", DumpWords ("shm ", SHMEM_PA, 48), 48);
}

STATIC
UINT32
RpcStatus (
  IN CONST CHAR8  *When
  )
{
  UINT32  St;

  St = R (MFG_RPC + 0x600);
  Log (C_CYAN, "GPU9 RPC %a: STATUS=%08x MFG0=%08x(%a) MFG1=%08x(%a) MFG2=%08x(%a) ro0=%08x", When, St,
    R (MFG_RPC + 0x504), PwrStr (R (MFG_RPC + 0x504)), R (MFG_RPC + 0x500), PwrStr (R (MFG_RPC + 0x500)),
    R (MFG_RPC + 0x508), PwrStr (R (MFG_RPC + 0x508)), R (MFG_RPC + 0x9A4));
  return St;
}

STATIC
VOID
ProbeGpuSide (
  VOID
  )
{
  UINT32  Id;

  Log (C_WHITE, "GPU9 > MFG_TOP_CFG 48500000");
  Log (C_CYAN, "GPU9 TOP cg=%08x qch=%08x ulv80=%08x 84=%08x dcmB24=%08x ptrk=%08x", R (MFG_TOP + 0x000),
    R (MFG_TOP + 0x0B4), R (MFG_TOP + 0x080), R (MFG_TOP + 0x084), R (MFG_TOP + 0xB24), R (MFG_TOP + 0xFE0));

  Log (C_WHITE, "GPU9 > MFG_SMMU 48600000");
  Log (C_CYAN, "GPU9 SMMU idr0=%08x cr0=%08x ack=%08x gbpa=%08x strtab=%08x", R (MFG_SMMU + 0x00),
    R (MFG_SMMU + 0x20), R (MFG_SMMU + 0x24), R (MFG_SMMU + 0x44), R (MFG_SMMU + 0x80));

  Log (C_WHITE, "GPU9 > Mali GPU_CONTROL 48000000");
  Id = R (MALI + 0x000);
  Log (C_GREEN, "GPU9 GPU_ID=%08x (arch %u.%u.%u prod %x ver %u.%u stat %x)", Id, (Id >> 28) & 0xF, (Id >> 24) & 0xF,
    (Id >> 20) & 0xF, (Id >> 16) & 0xF, (Id >> 12) & 0xF, (Id >> 4) & 0xFF, Id & 0xF);
  Log (C_CYAN, "GPU9 feat L2=%08x core=%08x tiler=%08x mem=%08x mmu=%08x as=%08x csf=%08x", R (MALI + 0x004),
    R (MALI + 0x008), R (MALI + 0x00C), R (MALI + 0x010), R (MALI + 0x014), R (MALI + 0x018), R (MALI + 0x01C));
  Log (C_CYAN, "GPU9 present shader=%08x%08x tiler=%08x l2=%08x", R (MALI + 0x104), R (MALI + 0x100), R (MALI + 0x110),
    R (MALI + 0x120));
  Log (C_CYAN, "GPU9 ready shader=%08x%08x tiler=%08x l2=%08x", R (MALI + 0x144), R (MALI + 0x140), R (MALI + 0x150),
    R (MALI + 0x160));
  Log (C_CYAN, "GPU9 irq raw=%08x mask=%08x stat=%08x gpu_status=%08x fault=%08x", R (MALI + 0x020), R (MALI + 0x028),
    R (MALI + 0x02C), R (MALI + 0x034), R (MALI + 0x03C));
  Log (C_CYAN, "GPU9 MCU control=%08x status=%08x  thread_max=%08x coherency=%08x", R (MALI + 0x700), R (MALI + 0x704),
    R (MALI + 0x0A0), R (MALI + 0x300));
}


//
// ============================== G3: CSF firmware load + MCU boot ==============================
//
// Facts used (register offsets / binary layout / field encodings only; no vendor code copied):
//   GPU_CONTROL (MALI + ...): GPU_IRQ_RAWSTAT 0x20, CLEAR 0x24, MASK 0x28; GPU_COMMAND 0x30 (soft reset = 0x101);
//     GPU_STATUS 0x34; L2_CONFIG 0x48 (bit 24 = ASN hash enable); L2_READY 0x160; L2_PWRTRANS 0x220;
//     L2_PWRON 0x1A0; L2_PWROFF 0x1E0; COHERENCY_ENABLE 0x304 (31 = none); ASN_HASH[n] 0x2C0 + 4n;
//     MCU_CONTROL 0x700 (0 disable, 1 enable, 2 auto); MCU_STATUS 0x704 (0 disabled, 1 enabled, 2 halt, 3 fatal);
//     GPU_IRQ bit 0 fault, bit 8 reset completed, bit 19 MCU status changed.
//   JOB_CONTROL: JOB_IRQ_RAWSTAT 0x1000, CLEAR 0x1004, MASK 0x1008; bit 31 = global interface (firmware booted).
//   MMU: MMU_IRQ_RAWSTAT 0x2000, CLEAR 0x2004; address space n at 0x2400 + 0x40*n: TRANSTAB 0x00/0x04,
//     MEMATTR 0x08/0x0C, COMMAND 0x18 (1 = update), FAULTSTATUS 0x1C, FAULTADDRESS 0x20/0x24, STATUS 0x28
//     (bit 0 = command active), TRANSCFG 0x30/0x34 (bits 3:0 address mode 6 = AArch64 4 KB, 1 = unmapped;
//     bits 10:6 = 55 - VA bits; bits 25:24 page-walk memattr 1 = non-cacheable; bit 30 read-allocate).
//     MEMATTR: 8 one-byte attributes; 0x4C = inner+outer non-cacheable, explicit allocation hints off.
//     The MCU uses address space 0.
//   Page tables: AArch64 stage-1 4 KB granule, 4 levels for 48-bit VA (MMU_FEATURES 0x2830 -> VA 48, PA 40).
//     Table descriptor = PA | 3; page = PA | 3 | AttrIndx<<2 | AP[1]<<6 | AP[2](read-only)<<7 | SH<<8 | AF<<10 |
//     XN (bits 53, 54).
//   Firmware image (mali_csffw.bin, from the phone's /vendor/firmware): header = magic 0xC3F13A6E, minor u8,
//     major u8, pad u16, version hash u32, pad u32, header size u32 (20 bytes); entries follow until "header size":
//     entry word = type[7:0] | size[15:8] | updatable b30 | optional b31. Type 0 = memory section:
//     flags, VA start, VA end, data start, data end (+ name). Section flags: b0 read, b1 write, b2 exec,
//     b4:3 cache mode, b5 protected (not loaded here), b30 shared, b31 zero-fill. Data is copied to VA start,
//     the rest of the section is zero.
//   Global interface (shared section, VA 0x04000000): word 0 version (0 until the firmware has booted),
//     1 features, 2 input VA, 3 output VA, 4 group count, 5 group stride.
//
#define KLIMT_GPU9_G3            1
#define FW_PATH                  L"\\klimt\\gpu\\mali_csffw.bin"
#define FW_MAGIC                 0xC3F13A6EU
#define FW_MAX_SECTIONS          16
#define PT_POOL_PAGES            24
#define MCU_BOOT_TIMEOUT_US      500000

#define G_IRQ_RAW                (MALI + 0x020)
#define G_IRQ_CLR                (MALI + 0x024)
#define G_IRQ_MASK               (MALI + 0x028)
#define G_COMMAND                (MALI + 0x030)
#define G_STATUS                 (MALI + 0x034)
#define G_FAULTSTATUS            (MALI + 0x03C)
#define G_L2_CONFIG              (MALI + 0x048)
#define G_L2_READY               (MALI + 0x160)
#define G_L2_PWRON               (MALI + 0x1A0)
#define G_L2_PWROFF              (MALI + 0x1E0)
#define G_L2_PWRTRANS            (MALI + 0x220)
#define G_ASN_HASH(n)            (MALI + 0x2C0 + 4 * (n))
#define G_COHERENCY_ENABLE       (MALI + 0x304)
#define G_MCU_CONTROL            (MALI + 0x700)
#define G_MCU_STATUS             (MALI + 0x704)
#define J_IRQ_RAW                (MALI + 0x1000)
#define J_IRQ_CLR                (MALI + 0x1004)
#define J_IRQ_MASK               (MALI + 0x1008)
#define M_IRQ_RAW                (MALI + 0x2000)
#define M_IRQ_CLR                (MALI + 0x2004)
#define M_IRQ_MASK               (MALI + 0x2008)
#define AS0                      (MALI + 0x2400)

typedef struct {
  UINT32  Flags;
  UINT32  VaStart;
  UINT32  VaEnd;
  UINT32  DataStart;
  UINT32  DataEnd;
  UINT8   *Cpu;          // CPU pointer (= PA, identity mapped)
  UINTN   Pages;
} FW_SECTION;

STATIC FW_SECTION  mSec[FW_MAX_SECTIONS];
STATIC UINTN       mSecCount = 0;
STATIC UINT64      *mPtPool  = NULL;
STATIC UINTN       mPtUsed   = 0;
STATIC UINT64      *mPtRoot  = NULL;

STATIC VOID FreeG4Memory (VOID);
STATIC BOOLEAN PrepareG4 (VOID);
STATIC BOOLEAN mG4Ok = FALSE;
STATIC UINT64      *mPtRoot1 = NULL;
#define AS1                      (MALI + 0x2440)

STATIC
BOOLEAN
WaitMask32 (
  IN UINT64  Addr,
  IN UINT32  Mask,
  IN UINT32  Want,
  IN UINT32  TimeoutUs
  )
{
  UINT32  t;

  for (t = 0; t < TimeoutUs; t += 10) {
    if ((R (Addr) & Mask) == Want) {
      return TRUE;
    }

    MicroSecondDelay (10);
  }

  return (R (Addr) & Mask) == Want;
}

//
// Read \klimt\gpu\mali_csffw.bin from the first file system that has it (UFS ESP or USB stick).
//
STATIC
EFI_STATUS
LoadFwFile (
  OUT UINT8  **Buf,
  OUT UINTN  *Size
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Hs;
  UINTN                            Hn, i, InfoSize, Rd;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root, *F;
  EFI_FILE_INFO                    *Info;

  *Buf  = NULL;
  *Size = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Hn, &Hs);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = EFI_NOT_FOUND;
  for (i = 0; i < Hn; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (Hs[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }

    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }

    if (EFI_ERROR (Root->Open (Root, &F, FW_PATH, EFI_FILE_MODE_READ, 0))) {
      Root->Close (Root);
      continue;
    }

    InfoSize = SIZE_OF_EFI_FILE_INFO + 256;
    Info     = AllocateZeroPool (InfoSize);
    if ((Info != NULL) && !EFI_ERROR (F->GetInfo (F, &gEfiFileInfoGuid, &InfoSize, Info)) &&
        (Info->FileSize >= 1024) && (Info->FileSize <= 4 * 1024 * 1024))
    {
      *Size = (UINTN)Info->FileSize;
      *Buf  = AllocatePool (*Size);
      Rd    = *Size;
      if ((*Buf != NULL) && !EFI_ERROR (F->Read (F, &Rd, *Buf)) && (Rd == *Size)) {
        Status = EFI_SUCCESS;
        Log (C_GREEN, "GPU9 G3 fw file %s: %u B from volume %u of %u", FW_PATH, (UINT32)*Size, (UINT32)i, (UINT32)Hn);
      } else if (*Buf != NULL) {
        FreePool (*Buf);
        *Buf = NULL;
      }
    }

    if (Info != NULL) {
      FreePool (Info);
    }

    F->Close (F);
    Root->Close (Root);
    if (!EFI_ERROR (Status)) {
      break;
    }
  }

  FreePool (Hs);
  return Status;
}

STATIC
UINT64 *
PtNew (
  VOID
  )
{
  UINT64  *P;

  if (mPtUsed >= PT_POOL_PAGES) {
    return NULL;
  }

  P = (UINT64 *)((UINT8 *)mPtPool + mPtUsed * EFI_PAGE_SIZE);
  mPtUsed++;
  ZeroMem (P, EFI_PAGE_SIZE);
  return P;
}

STATIC
BOOLEAN
PtMapIn (
  IN UINT64  *Root,
  IN UINT64  Va,
  IN UINT64  Pa,
  IN UINT32  SecFlags
  )
{
  UINT64  *T;
  UINT64  *N;
  UINTN   Lvl, Idx;
  UINT64  Pte;

  if (Root == NULL) {
    return FALSE;
  }

  T = Root;
  for (Lvl = 0; Lvl < 3; Lvl++) {
    Idx = (UINTN)((Va >> (39 - 9 * Lvl)) & 0x1FF);
    if ((T[Idx] & 3) == 0) {
      N = PtNew ();
      if (N == NULL) {
        return FALSE;
      }

      T[Idx] = (UINT64)(UINTN)N | 3;
    }

    T = (UINT64 *)(UINTN)(T[Idx] & 0x0000FFFFFFFFF000ULL);
  }

  Idx = (UINTN)((Va >> 12) & 0x1FF);
  Pte = (Pa & 0x0000FFFFFFFFF000ULL) | 3 | (0ULL << 2) | (1ULL << 6) | (3ULL << 8) | (1ULL << 10);
  if ((SecFlags & BIT1) == 0) {
    Pte |= (1ULL << 7);                                   // read-only
  }

  if ((SecFlags & BIT2) == 0) {
    Pte |= (3ULL << 53);                                  // not executable
  }

  T[Idx] = Pte;
  return TRUE;
}

STATIC
BOOLEAN
PtMap (
  IN UINT64  Va,
  IN UINT64  Pa,
  IN UINT32  SecFlags
  )
{
  return PtMapIn (mPtRoot, Va, Pa, SecFlags);
}

STATIC
VOID
FreeG3Memory (
  VOID
  )
{
  UINTN  i;

  for (i = 0; i < mSecCount; i++) {
    if (mSec[i].Cpu != NULL) {
      FreePages (mSec[i].Cpu, mSec[i].Pages);
      mSec[i].Cpu = NULL;
    }
  }

  mSecCount = 0;
  FreeG4Memory ();
  if (mPtPool != NULL) {
    FreePages (mPtPool, PT_POOL_PAGES);
    mPtPool = NULL;
  }

  mPtUsed = 0;
  mPtRoot = NULL;
}

//
// Parse the image, allocate + fill every non-protected section, build AS0 page tables.
//
STATIC
BOOLEAN
PrepareFw (
  IN UINT8  *Fw,
  IN UINTN  FwSize
  )
{
  UINT32  Hdr, Type, Sz, Off, HdrSize, *W;
  UINT32  Va;
  UINTN   Bytes, i;

  if ((FwSize < 20) || (*(UINT32 *)Fw != FW_MAGIC)) {
    Log (C_RED, "GPU9 G3 fw magic %08x != %08x", (FwSize >= 4) ? *(UINT32 *)Fw : 0, FW_MAGIC);
    return FALSE;
  }

  HdrSize = *(UINT32 *)(Fw + 16);
  Log (C_CYAN, "GPU9 G3 fw v%u.%u hash %08x entries-size %u", Fw[5], Fw[4], *(UINT32 *)(Fw + 8), HdrSize);
  if ((HdrSize > FwSize) || (HdrSize < 24)) {
    Log (C_RED, "GPU9 G3 fw header size bad");
    return FALSE;
  }

  mPtPool = AllocatePages (PT_POOL_PAGES);
  if (mPtPool == NULL) {
    return FALSE;
  }

  mPtUsed = 0;
  mPtRoot = PtNew ();

  for (Off = 20; Off + 4 <= HdrSize; Off += Sz) {
    Hdr  = *(UINT32 *)(Fw + Off);
    Type = Hdr & 0xFF;
    Sz   = (Hdr >> 8) & 0xFF;
    if ((Sz < 4) || (Off + Sz > HdrSize)) {
      Log (C_RED, "GPU9 G3 fw entry @%x size %u bad", Off, Sz);
      return FALSE;
    }

    if (Type != 0) {
      continue;                                           // config / trace / metadata entries: not needed to boot
    }

    if ((Sz < 24) || (mSecCount >= FW_MAX_SECTIONS)) {
      Log (C_RED, "GPU9 G3 fw section entry @%x bad (size %u, count %u)", Off, Sz, (UINT32)mSecCount);
      return FALSE;
    }

    W = (UINT32 *)(Fw + Off + 4);
    if ((W[0] & BIT5) != 0) {
      Log (C_WHITE, "GPU9 G3 sec VA %08x-%08x flags %08x protected -> skipped", W[1], W[2], W[0]);
      continue;
    }

    if ((W[1] & 0xFFF) || (W[2] & 0xFFF) || (W[2] <= W[1]) || (W[4] < W[3]) || (W[4] > FwSize) ||
        (W[4] - W[3] > W[2] - W[1]))
    {
      Log (C_RED, "GPU9 G3 sec VA %08x-%08x data %x-%x inconsistent", W[1], W[2], W[3], W[4]);
      return FALSE;
    }

    mSec[mSecCount].Flags     = W[0];
    mSec[mSecCount].VaStart   = W[1];
    mSec[mSecCount].VaEnd     = W[2];
    mSec[mSecCount].DataStart = W[3];
    mSec[mSecCount].DataEnd   = W[4];
    Bytes                     = W[2] - W[1];
    mSec[mSecCount].Pages     = EFI_SIZE_TO_PAGES (Bytes);
    mSec[mSecCount].Cpu       = AllocatePages (mSec[mSecCount].Pages);
    if (mSec[mSecCount].Cpu == NULL) {
      Log (C_RED, "GPU9 G3 sec alloc %u pages failed", (UINT32)mSec[mSecCount].Pages);
      return FALSE;
    }

    ZeroMem (mSec[mSecCount].Cpu, Bytes);
    CopyMem (mSec[mSecCount].Cpu, Fw + W[3], W[4] - W[3]);
    for (Va = W[1]; Va < W[2]; Va += EFI_PAGE_SIZE) {
      if (!PtMap (Va, (UINT64)(UINTN)mSec[mSecCount].Cpu + (Va - W[1]), W[0])) {
        Log (C_RED, "GPU9 G3 page-table pool exhausted at VA %08x", Va);
        mSecCount++;
        return FALSE;
      }
    }

    Log (C_CYAN, "GPU9 G3 sec VA %08x-%08x flags %08x data %5x B -> PA %lx", W[1], W[2], W[0], W[4] - W[3],
      (UINT64)(UINTN)mSec[mSecCount].Cpu);
    mSecCount++;
  }

  for (i = 0; i < mSecCount; i++) {
    WriteBackInvalidateDataCacheRange (mSec[i].Cpu, mSec[i].Pages * EFI_PAGE_SIZE);
  }

  WriteBackInvalidateDataCacheRange (mPtPool, PT_POOL_PAGES * EFI_PAGE_SIZE);
  Log (C_GREEN, "GPU9 G3 %u sections loaded, %u page-table pages, root %lx", (UINT32)mSecCount, (UINT32)mPtUsed,
    (UINT64)(UINTN)mPtRoot);
  return (mSecCount > 0);
}

STATIC
UINT8 *
SecCpu (
  IN UINT32  Va
  )
{
  UINTN  i;

  for (i = 0; i < mSecCount; i++) {
    if ((Va >= mSec[i].VaStart) && (Va < mSec[i].VaEnd)) {
      return mSec[i].Cpu + (Va - mSec[i].VaStart);
    }
  }

  return NULL;
}

STATIC
BOOLEAN
AsCommand (
  IN UINT32  As,
  IN UINT32  Cmd
  )
{
  UINT64  B;

  B = AS0 + 0x40 * As;
  if (!WaitMask32 (B + 0x28, 1, 0, 10000)) {
    Log (C_RED, "GPU9 AS%u busy before cmd %u (status %08x)", As, Cmd, R (B + 0x28));
    return FALSE;
  }

  W (B + 0x18, Cmd);
  if (!WaitMask32 (B + 0x28, 1, 0, 10000)) {
    Log (C_RED, "GPU9 AS%u cmd %u did not finish (status %08x)", As, Cmd, R (B + 0x28));
    return FALSE;
  }

  return TRUE;
}

#define As0Command(c)  AsCommand (0, (c))

STATIC
VOID
LogGpuState (
  IN CONST CHAR8  *When
  )
{
  Log (C_CYAN, "GPU9 G3 %a: gpu_irq %08x st %08x fault %08x mcu %u/%u job %08x mmu %08x", When, R (G_IRQ_RAW),
    R (G_STATUS), R (G_FAULTSTATUS), R (G_MCU_CONTROL), R (G_MCU_STATUS), R (J_IRQ_RAW), R (M_IRQ_RAW));
  Log (C_CYAN, "GPU9 G3 %a: AS0 st %08x fst %08x fa %08x%08x l2 rdy %08x tr %08x cfg %08x", When, R (AS0 + 0x28),
    R (AS0 + 0x1C), R (AS0 + 0x24), R (AS0 + 0x20), R (G_L2_READY), R (G_L2_PWRTRANS), R (G_L2_CONFIG));
}

//
// List the CSG0 / CS0 control blocks the firmware published.
//
STATIC
VOID
G3Ifaces (
  IN UINT32  *Gi
  )
{
  UINT32  *Cg, *Cs, n;

  InvalidateDataCacheRange (Gi, 0x2000);
  n = Gi[4];
  Log (C_CYAN, "GPU9 G3 GLB control: perfcnt_size %08x instr_features %08x groups %u", Gi[6], Gi[7], n);
  if ((n == 0) || (n > 32) || (Gi[5] < 0x20) || (Gi[5] > 0x1000)) {
    Log (C_YELLOW, "GPU9 G3 group count/stride implausible -> not listed");
    return;
  }

  Cg = (UINT32 *)((UINT8 *)Gi + 0x1000);
  Log (C_CYAN, "GPU9 G3 CSG0: features %08x in %08x out %08x suspend %x protm %x streams %u stride %x", Cg[0], Cg[1],
    Cg[2], Cg[3], Cg[4], Cg[5], Cg[6]);
  if ((Cg[5] == 0) || (Cg[5] > 32) || (Cg[6] < 0xC)) {
    return;
  }

  Cs = (UINT32 *)((UINT8 *)Cg + 0x40);
  Log (C_CYAN, "GPU9 G3 CS0: features %08x (work regs %u, scoreboards %u, %a%a%a) in %08x out %08x", Cs[0],
    (Cs[0] & 0xFF) + 1, (Cs[0] >> 8) & 0xFF, (Cs[0] & BIT16) ? "C" : "-", (Cs[0] & BIT17) ? "F" : "-",
    (Cs[0] & BIT18) ? "T" : "-", Cs[1], Cs[2]);
  Cg = (UINT32 *)((UINT8 *)Gi + 0x1000 + Gi[5] * (n - 1));
  Log (C_CYAN, "GPU9 G3 CSG%u: features %08x in %08x out %08x streams %u", n - 1, Cg[0], Cg[1], Cg[2], Cg[5]);
}

//
// GLB PING: toggle REQ bit 8, ring doorbell 0, wait for ACK bit 8 to match.
//
STATIC
VOID
G3Ping (
  IN UINT32  *Gi
  )
{
  UINT32  *In, *Out, Req, Ack0, t;

  In  = (UINT32 *)SecCpu (Gi[2]);
  Out = (UINT32 *)SecCpu (Gi[3]);
  if ((In == NULL) || (Out == NULL)) {
    Log (C_RED, "GPU9 G3 PING: GLB in/out VA not inside a loaded section");
    return;
  }

  InvalidateDataCacheRange (In, 64);
  InvalidateDataCacheRange (Out, 64);
  Ack0 = Out[0];
  Req  = (In[0] & ~BIT8) | ((Ack0 & BIT8) ^ BIT8);
  Log (C_CYAN, "GPU9 G3 PING: req %08x ack %08x halt %08x -> new req %08x", In[0], Ack0, Out[4], Req);
  if ((AtCheck (MALI + 0x80000, TRUE) & 1) != 0) {
    Log (C_RED, "GPU9 G3 PING: doorbell page 48080000 not mapped for the CPU -> skipped");
    return;
  }

  Step ("G3 GLB PING (REQ bit 8 + doorbell 0)");
  W (J_IRQ_CLR, 0xFFFFFFFF);
  In[0] = Req;
  WriteBackInvalidateDataCacheRange (In, 64);
  W (MALI + 0x80000, 1);
  for (t = 0; t < 100000; t += 10) {
    InvalidateDataCacheRange (Out, 64);
    if (((Out[0] ^ Req) & BIT8) == 0) {
      break;
    }

    MicroSecondDelay (10);
  }

  InvalidateDataCacheRange (Out, 64);
  Log ((((Out[0] ^ Req) & BIT8) == 0) ? C_GREEN : C_RED, "GPU9 G3 PING %a after ~%u us: ack %08x job_irq %08x",
    (((Out[0] ^ Req) & BIT8) == 0) ? "ACKED - firmware answers" : "NO ACK", t, Out[0], R (J_IRQ_RAW));
}


//
// ============================== G4: first command stream ==============================
//
#define G4_IFACE_VA     0x05000000U          // MCU (AS0): ring input page, +0x1000 ring output page
#define G4_SUSP_VA      0x05100000U          // MCU (AS0): CSG0 suspend buffer
#define G4_SUSP_PAGES   8                    // 32 KB >= suspend size 0x6C40 reported by the firmware
#define G4_RING_VA      0x10000000ULL        // group (AS1): ring buffer
#define G4_TGT_VA       0x10010000ULL        // group (AS1): target page
#define G4_RING_SIZE    0x1000U
#define G4_MAGIC0       0xC0FFEE42U
#define G4_MAGIC1       0x600DF00DU
#define G4_MAGIC2       0x0000D00EU
#define G4_FILL         0x11111111U
#define G4_RUN_US       200000
#define CS_DOORBELL(n)  (MALI + 0x80000 + 0x10000ULL * (n))
#define CSI(op, data)   (((UINT64)(op) << 56) | (UINT64)(data))

STATIC UINT8  *mG4Ring  = NULL;
STATIC UINT8  *mG4Tgt   = NULL;
STATIC UINT8  *mG4Iface = NULL;
STATIC UINT8  *mG4Susp  = NULL;

STATIC
VOID
FreeG4Memory (
  VOID
  )
{
  if (mG4Ring != NULL) {
    FreePages (mG4Ring, 1);
    mG4Ring = NULL;
  }

  if (mG4Tgt != NULL) {
    FreePages (mG4Tgt, 1);
    mG4Tgt = NULL;
  }

  if (mG4Iface != NULL) {
    FreePages (mG4Iface, 2);
    mG4Iface = NULL;
  }

  if (mG4Susp != NULL) {
    FreePages (mG4Susp, G4_SUSP_PAGES);
    mG4Susp = NULL;
  }

  mPtRoot1 = NULL;                          // lives in mPtPool
  mG4Ok    = FALSE;
}

//
// Runs after PrepareFw (page-table pool exists, AS0 tables built, MCU not started yet).
//
STATIC
BOOLEAN
PrepareG4 (
  VOID
  )
{
  UINT32  i, *T;
  BOOLEAN Ok;

  mG4Ring  = AllocatePages (1);
  mG4Tgt   = AllocatePages (1);
  mG4Iface = AllocatePages (2);
  mG4Susp  = AllocatePages (G4_SUSP_PAGES);
  if ((mG4Ring == NULL) || (mG4Tgt == NULL) || (mG4Iface == NULL) || (mG4Susp == NULL)) {
    Log (C_RED, "GPU9 G4 page allocation failed");
    return FALSE;
  }

  ZeroMem (mG4Ring, EFI_PAGE_SIZE);
  ZeroMem (mG4Iface, 2 * EFI_PAGE_SIZE);
  ZeroMem (mG4Susp, G4_SUSP_PAGES * EFI_PAGE_SIZE);
  T = (UINT32 *)mG4Tgt;
  for (i = 0; i < EFI_PAGE_SIZE / 4; i++) {
    T[i] = G4_FILL;
  }

  Ok = TRUE;
  Ok = Ok && PtMap (G4_IFACE_VA, (UINT64)(UINTN)mG4Iface, BIT0 | BIT1);
  Ok = Ok && PtMap (G4_IFACE_VA + EFI_PAGE_SIZE, (UINT64)(UINTN)mG4Iface + EFI_PAGE_SIZE, BIT0 | BIT1);
  for (i = 0; Ok && (i < G4_SUSP_PAGES); i++) {
    Ok = PtMap (G4_SUSP_VA + i * EFI_PAGE_SIZE, (UINT64)(UINTN)mG4Susp + i * EFI_PAGE_SIZE, BIT0 | BIT1);
  }

  mPtRoot1 = Ok ? PtNew () : NULL;
  Ok = Ok && (mPtRoot1 != NULL);
  Ok = Ok && PtMapIn (mPtRoot1, G4_RING_VA, (UINT64)(UINTN)mG4Ring, BIT0 | BIT1);
  Ok = Ok && PtMapIn (mPtRoot1, G4_TGT_VA, (UINT64)(UINTN)mG4Tgt, BIT0 | BIT1);
  if (!Ok) {
    Log (C_RED, "GPU9 G4 page-table pool exhausted (%u of %u used)", (UINT32)mPtUsed, PT_POOL_PAGES);
    return FALSE;
  }

  WriteBackInvalidateDataCacheRange (mG4Ring, EFI_PAGE_SIZE);
  WriteBackInvalidateDataCacheRange (mG4Tgt, EFI_PAGE_SIZE);
  WriteBackInvalidateDataCacheRange (mG4Iface, 2 * EFI_PAGE_SIZE);
  WriteBackInvalidateDataCacheRange (mG4Susp, G4_SUSP_PAGES * EFI_PAGE_SIZE);
  WriteBackInvalidateDataCacheRange (mPtPool, PT_POOL_PAGES * EFI_PAGE_SIZE);
  Log (C_CYAN, "GPU9 G4 ring %lx tgt %lx iface %lx susp %lx  AS1 root %lx  pt pages %u/%u",
    (UINT64)(UINTN)mG4Ring, (UINT64)(UINTN)mG4Tgt, (UINT64)(UINTN)mG4Iface, (UINT64)(UINTN)mG4Susp,
    (UINT64)(UINTN)mPtRoot1, (UINT32)mPtUsed, PT_POOL_PAGES);
  Log (C_CYAN, "GPU9 G4 VA: MCU iface %08x susp %08x | group ring %lx tgt %lx", G4_IFACE_VA, G4_SUSP_VA,
    G4_RING_VA, G4_TGT_VA);
  return TRUE;
}

STATIC
VOID
Wb (
  IN VOID   *P,
  IN UINTN  Len
  )
{
  WriteBackInvalidateDataCacheRange (P, Len);
}

STATIC
VOID
Inv (
  IN VOID   *P,
  IN UINTN  Len
  )
{
  InvalidateDataCacheRange (P, Len);
}

#define U64AT(p, off)  (*(volatile UINT64 *)((UINT8 *)(p) + (off)))
#define U32AT(p, off)  (*(volatile UINT32 *)((UINT8 *)(p) + (off)))

//
// Wait until ((*In ^ *Out) & Mask) == 0 (firmware acknowledged every toggled / written request bit).
// Returns the time waited in us, or 0xFFFFFFFF on timeout.
//
STATIC
UINT32
WaitAck (
  IN UINT32  *In,
  IN UINT32  *Out,
  IN UINT32  Mask,
  IN UINT32  TimeoutUs
  )
{
  UINT32  t;

  for (t = 0; t <= TimeoutUs; t += 10) {
    Inv (Out, 64);
    if (((*In ^ *Out) & Mask) == 0) {
      return t;
    }

    MicroSecondDelay (10);
  }

  return 0xFFFFFFFF;
}

STATIC
UINT32
Toggle (
  IN UINT32  Cur,
  IN UINT32  Ack,
  IN UINT32  Mask
  )
{
  return (Cur & ~Mask) | ((Ack & Mask) ^ Mask);
}

STATIC
UINT32
TimerVal (
  IN UINT64  Freq,
  IN UINT32  Us
  )
{
  UINT64  D;

  D = 1000000ULL << 10;
  return (UINT32)(((UINT64)Us * Freq + D - 1) / D) & 0x7FFFFFFF;
}

STATIC
VOID
LogG4State (
  IN CONST CHAR8  *When,
  IN UINT32       *CgOut,
  IN UINT32       *CsOut
  )
{
  UINT64  *RingIn, *RingOut;

  RingIn  = (UINT64 *)mG4Iface;
  RingOut = (UINT64 *)(mG4Iface + EFI_PAGE_SIZE);
  Inv (CgOut, 64);
  Inv (CsOut, 0xA0);
  Inv (mG4Iface, 2 * EFI_PAGE_SIZE);
  Log (C_CYAN, "GPU9 G4 %a: CSG ack %08x dbell_ack %08x cs_irq_req %08x ep_cur %08x state %08x", When, CgOut[0],
    CgOut[2], CgOut[3], CgOut[4], CgOut[6]);
  Log (C_CYAN, "GPU9 G4 %a: CS ack %08x cmd_ptr %lx wait %08x sb %08x blocked %08x", When, CsOut[0],
    U64AT (CsOut, 0x40), CsOut[0x48 / 4], CsOut[0x5C / 4], CsOut[0x60 / 4]);
  Log (((CsOut[0x80 / 4] | CsOut[0x84 / 4]) != 0) ? C_RED : C_CYAN,
    "GPU9 G4 %a: CS fault %08x info %lx fatal %08x info %lx", When, CsOut[0x80 / 4], U64AT (CsOut, 0x88),
    CsOut[0x84 / 4], U64AT (CsOut, 0x90));
  Log (C_CYAN, "GPU9 G4 %a: ring insert %lx extract(in) %lx extract(out) %lx active %08x", When, RingIn[0], RingIn[1],
    RingOut[0], (UINT32)RingOut[1]);
  Log (C_CYAN, "GPU9 G4 %a: job_irq %08x mmu_irq %08x gpu_irq %08x AS1 st %08x fst %08x fa %08x%08x mcu %u", When,
    R (J_IRQ_RAW), R (M_IRQ_RAW), R (G_IRQ_RAW), R (AS1 + 0x28), R (AS1 + 0x1C), R (AS1 + 0x24), R (AS1 + 0x20),
    R (G_MCU_STATUS));
}

//
// G4: global config -> CS0/CSG0 program -> CSG0 start -> ring -> doorbell -> read back -> CSG0 terminate.
//
STATIC
VOID
RunG4 (
  IN UINT32  *Gi
  )
{
  UINT32  *GIn, *GOut, *CgCtl, *CsCtl, *CgIn, *CgOut, *CsIn, *CsOut, *Tgt;
  UINT32  Req, Mask, t, n, Ncores, i;
  UINT64  Cores, Freq, *Ring, *RingIn;
  BOOLEAN UserDb, Done;

  Log (C_WHITE, "GPU9 G4 start (first command stream on CSG0/CS0, AS1)");
  InvalidateDataCacheRange (Gi, 0x2000);
  CgCtl = (UINT32 *)((UINT8 *)Gi + 0x1000);
  CsCtl = (UINT32 *)((UINT8 *)CgCtl + 0x40);
  GIn   = (UINT32 *)SecCpu (Gi[2]);
  GOut  = (UINT32 *)SecCpu (Gi[3]);
  CgIn  = (UINT32 *)SecCpu (CgCtl[1]);
  CgOut = (UINT32 *)SecCpu (CgCtl[2]);
  CsIn  = (UINT32 *)SecCpu (CsCtl[1]);
  CsOut = (UINT32 *)SecCpu (CsCtl[2]);
  if ((GIn == NULL) || (GOut == NULL) || (CgIn == NULL) || (CgOut == NULL) || (CsIn == NULL) || (CsOut == NULL)) {
    Log (C_RED, "GPU9 G4 STOP: an interface VA is outside the loaded sections");
    return;
  }

  if ((CgCtl[3] > G4_SUSP_PAGES * EFI_PAGE_SIZE) || (CgCtl[5] == 0)) {
    Log (C_RED, "GPU9 G4 STOP: CSG0 suspend size %x > %x or no streams", CgCtl[3], G4_SUSP_PAGES * EFI_PAGE_SIZE);
    return;
  }

  Cores  = ((UINT64)R (MALI + 0x104) << 32) | R (MALI + 0x100);
  Ncores = 0;
  for (i = 0; i < 64; i++) {
    Ncores += (UINT32)((Cores >> i) & 1);
  }

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (Freq));
  Log (C_CYAN, "GPU9 G4 shader_present %lx (%u cores) CNTFRQ %lu", Cores, Ncores, Freq);
  if ((Cores == 0) || (Freq == 0)) {
    Log (C_RED, "GPU9 G4 STOP: no shader cores / no timer frequency");
    return;
  }

  //
  // A) global configuration.
  //
  Step ("G4 A: GLB config (cores, timers, IDLE_EN/COUNTER_EN, toggle ALLOC/POWEROFF/PROGRESS)");
  Inv (GIn, 0x100);
  Inv (GOut, 64);
  U64AT (GIn, 0x18) = Cores;
  GIn[0x10 / 4]     = 2560000;                              // progress timeout (5*500*1M cycles >> 10)
  GIn[0x14 / 4]     = TimerVal (Freq, 10000);               // power-off hysteresis 10 ms
  GIn[0x80 / 4]     = TimerVal (Freq, 800);                 // idle hysteresis 800 us
  GIn[1]            = BIT1 | BIT2 | BIT3 | BIT8 | BIT10 | BIT26;
  Mask              = BIT1 | BIT2 | BIT3;
  Req               = Toggle (GIn[0] | BIT7 | BIT10, GOut[0], Mask);
  GIn[0]            = Req;
  Wb (GIn, 0x100);
  Log (C_CYAN, "GPU9 G4 GLB in: req %08x (ack %08x) poweroff %u idle %u progress %u", Req, GOut[0], GIn[0x14 / 4],
    GIn[0x80 / 4], GIn[0x10 / 4]);
  W (MALI + 0x80000, 1);
  t = WaitAck (GIn, GOut, Mask, 100000);
  Log ((t != 0xFFFFFFFF) ? C_GREEN : C_RED, "GPU9 G4 GLB config %a (%u us): ack %08x", (t != 0xFFFFFFFF) ? "ACKED" :
    "NOT acked", t, GOut[0]);
  if (t == 0xFFFFFFFF) {
    return;
  }

  //
  // B) queue CS0 + group CSG0.
  //
  Step ("G4 B: program CS0 (ring) + CSG0 (AS1, endpoints, suspend buffer)");
  RingIn  = (UINT64 *)mG4Iface;
  RingIn[0] = 0;
  RingIn[1] = 0;
  Wb (mG4Iface, 2 * EFI_PAGE_SIZE);
  Inv (CsIn, 0x40);
  Inv (CgIn, 0x60);
  Inv (CgOut, 64);
  Inv (CsOut, 64);
  U64AT (CsIn, 0x10) = G4_RING_VA;
  CsIn[0x18 / 4]     = G4_RING_SIZE;
  U64AT (CsIn, 0x30) = G4_IFACE_VA;
  U64AT (CsIn, 0x38) = G4_IFACE_VA + EFI_PAGE_SIZE;
  CsIn[1]            = 1 | (1U << 8);                       // priority 1, doorbell 1
  CsIn[3]            = 0xFFFFFFFF;
  CsIn[0]            = (CsIn[0] & ~(7U | BIT8 | BIT10)) | 1 | BIT8 | BIT10;
  Wb (CsIn, 0x40);

  U64AT (CgIn, 0x20) = Cores;
  U64AT (CgIn, 0x28) = Cores;
  CgIn[0x30 / 4]     = 1;                                   // tiler mask
  CgIn[0x34 / 4]     = (Ncores & 0xFF) | ((Ncores & 0xFF) << 8) | (1U << 16) | (1U << 28);
  U64AT (CgIn, 0x40) = G4_SUSP_VA;
  U64AT (CgIn, 0x48) = 0;
  CgIn[0x50 / 4]     = 1;                                   // address space 1
  CgIn[1]            = 0xFFFFFFFF;
  CgIn[2]            = Toggle (CgIn[2], CgOut[2], BIT0);    // queue 0 has work
  CgIn[0]            = (Toggle (CgIn[0], CgOut[0], BIT4) & ~7U) | 1;   // START + ENDPOINT_CONFIG
  Wb (CgIn, 0x60);
  Log (C_CYAN, "GPU9 G4 CS0 in: req %08x cfg %08x ring %lx/%x in %lx out %lx", CsIn[0], CsIn[1], U64AT (CsIn, 0x10),
    CsIn[0x18 / 4], U64AT (CsIn, 0x30), U64AT (CsIn, 0x38));
  Log (C_CYAN, "GPU9 G4 CSG0 in: req %08x ep %08x allow %lx/%lx/%x susp %lx cfg %u dbreq %08x", CgIn[0],
    CgIn[0x34 / 4], U64AT (CgIn, 0x20), U64AT (CgIn, 0x28), CgIn[0x30 / 4], U64AT (CgIn, 0x40), CgIn[0x50 / 4],
    CgIn[2]);

  Step ("G4 C: CSG0 START (GLB doorbell_req bit 0 + doorbell 0)");
  Inv (GOut, 64);
  GIn[2] = Toggle (GIn[2], GOut[2], BIT0);
  Wb (GIn, 64);
  W (MALI + 0x80000, 1);
  t = WaitAck (CgIn, CgOut, 7U | BIT4, 100000);
  LogG4State ("after start", CgOut, CsOut);
  Log ((t != 0xFFFFFFFF) ? C_GREEN : C_RED, "GPU9 G4 CSG0 START %a (%u us)", (t != 0xFFFFFFFF) ? "ACKED" : "NOT acked",
    t);
  if (t == 0xFFFFFFFF) {
    goto Terminate;
  }

  t = WaitAck (CsIn, CsOut, 7U, 20000);
  Log ((t != 0xFFFFFFFF) ? C_GREEN : C_YELLOW, "GPU9 G4 CS0 state %a (%u us): ack %08x", (t != 0xFFFFFFFF) ?
    "START acked" : "not acked yet", t, CsOut[0]);

  //
  // D) the command stream.
  //
  Ring    = (UINT64 *)mG4Ring;
  n       = 0;
  Ring[n++] = CSI (1, (0ULL << 48) | (G4_TGT_VA & 0xFFFFFFFFFFFFULL));     // MOVE48 r0:r1 = target
  Ring[n++] = CSI (2, (2ULL << 48) | G4_MAGIC0);                           // MOVE32 r2
  Ring[n++] = CSI (2, (3ULL << 48) | G4_MAGIC1);                           // MOVE32 r3
  Ring[n++] = CSI (2, (4ULL << 48) | 0);                                   // MOVE32 r4 = 0 (flush id)
  Ring[n++] = CSI (21, (2ULL << 48) | (0ULL << 40) | (3ULL << 16) | 0);    // STORE_MULTIPLE r2,r3 -> [r0+0]
  Ring[n++] = CSI (3, 1ULL << 16);                                         // WAIT sb0
  Ring[n++] = CSI (36, 1 | (1U << 4) | (0U << 8) | (4ULL << 40) | (0ULL << 48));  // FLUSH_CACHE2 clean/clean
  Ring[n++] = CSI (3, 1ULL << 16);                                         // WAIT sb0
  Ring[n++] = CSI (2, (5ULL << 48) | G4_MAGIC2);                           // MOVE32 r5
  Ring[n++] = CSI (21, (5ULL << 48) | (0ULL << 40) | (1ULL << 16) | 8);    // STORE_MULTIPLE r5 -> [r0+8]
  Ring[n++] = CSI (3, 1ULL << 16);                                         // WAIT sb0
  Wb (mG4Ring, EFI_PAGE_SIZE);
  Log (C_CYAN, "GPU9 G4 ring: %u instr  %016lx %016lx %016lx %016lx", n, Ring[0], Ring[1], Ring[4], Ring[6]);

  UserDb = ((AtCheck (CS_DOORBELL (1), TRUE) & 1) == 0);
  Step (UserDb ? "G4 D: insert pointer + queue doorbell 1 (48090000)" :
    "G4 D: insert pointer + CSG doorbell_req (queue doorbell page not mapped for the CPU)");
  W (J_IRQ_CLR, 0xFFFFFFFF);
  RingIn[0] = n * 8;
  Wb (mG4Iface, EFI_PAGE_SIZE);
  MemoryFence ();
  if (UserDb) {
    W (CS_DOORBELL (1), 1);
  } else {
    Inv (CgOut, 64);
    CgIn[2] = Toggle (CgIn[2], CgOut[2], BIT0);
    Wb (CgIn, 64);
    Inv (GOut, 64);
    GIn[2] = Toggle (GIn[2], GOut[2], BIT0);
    Wb (GIn, 64);
    W (MALI + 0x80000, 1);
  }

  Tgt  = (UINT32 *)mG4Tgt;
  Done = FALSE;
  for (t = 0; t < G4_RUN_US; t += 10) {
    Inv (mG4Tgt, 64);
    if (Tgt[2] == G4_MAGIC2) {
      Done = TRUE;
      break;
    }

    Inv (CsOut, 0xA0);
    if ((CsOut[0x80 / 4] | CsOut[0x84 / 4]) != 0) {
      break;
    }

    MicroSecondDelay (10);
  }

  Inv (mG4Tgt, 64);
  LogG4State ("after run", CgOut, CsOut);
  Log (C_CYAN, "GPU9 G4 target %lx: %08x %08x %08x %08x (fill %08x)", G4_TGT_VA, Tgt[0], Tgt[1], Tgt[2], Tgt[3],
    G4_FILL);
  if (Done && (Tgt[0] == G4_MAGIC0) && (Tgt[1] == G4_MAGIC1)) {
    mG4Pass = TRUE;
    Log (C_GREEN, "GPU9 G4 RESULT: COMMAND STREAM EXECUTED - GPU wrote C0FFEE42 600DF00D D00E (~%u us)", t);
  } else if (Tgt[0] == G4_MAGIC0) {
    Log (C_YELLOW, "GPU9 G4 RESULT: partial - first store landed, stream did not finish (%u us)", t);
  } else {
    Log (C_RED, "GPU9 G4 RESULT: target unchanged - stream did not run (%u us)", t);
  }

Terminate:
  Step ("G4 E: CSG0 TERMINATE");
  Inv (CgOut, 64);
  CgIn[0] = CgIn[0] & ~7U;
  Wb (CgIn, 64);
  Inv (GOut, 64);
  GIn[2] = Toggle (GIn[2], GOut[2], BIT0);
  Wb (GIn, 64);
  W (MALI + 0x80000, 1);
  t = WaitAck (CgIn, CgOut, 7U, 100000);
  Log ((t != 0xFFFFFFFF) ? C_GREEN : C_YELLOW, "GPU9 G4 CSG0 TERMINATE %a (%u us): ack %08x", (t != 0xFFFFFFFF) ?
    "acked" : "NOT acked", t, CgOut[0]);
}

//
// G3: everything after "GPU powered by GPUEB" up to "MCU booted, global interface version readable".
// Always leaves the MCU disabled, AS0 unmapped and L2 off before returning (GPU power-off follows in the caller).
//
STATIC
VOID
RunG3 (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT8       *Fw;
  UINTN       FwSize;
  UINT32      t, Ver, *Gi, *Out, Booted;
  UINT8       *P;

  Log (C_WHITE, "GPU9 G3 start (CSF firmware + MCU boot)");
  Status = LoadFwFile (&Fw, &FwSize);
  if (EFI_ERROR (Status)) {
    Log (C_RED, "GPU9 G3 STOP: %s not found on any file system (%r) - copy mali_csffw.bin there", FW_PATH, Status);
    return;
  }

  Step ("G3 parse firmware, allocate sections, build page tables");
  if (!PrepareFw (Fw, FwSize)) {
    Log (C_RED, "GPU9 G3 STOP: firmware preparation failed");
    FreePool (Fw);
    FreeG3Memory ();
    return;
  }

  FreePool (Fw);
  if (KLIMT_GPU9_G4) {
    Step ("G4 allocate ring / target / queue iface / suspend buffer, map AS0 + AS1");
    mG4Ok = PrepareG4 ();
    Log (mG4Ok ? C_GREEN : C_RED, "GPU9 G4 memory %a", mG4Ok ? "ready" : "NOT ready -> G4 will be skipped");
  }

  //
  // Soft reset -> coherency none -> ASN hash -> L2 on.
  //
  Step ("G3 GPU soft reset (GPU_COMMAND 0x101)");
  W (G_IRQ_MASK, 0);
  W (J_IRQ_MASK, 0);
  W (M_IRQ_MASK, 0);
  W (G_IRQ_CLR, 0xFFFFFFFF);
  W (G_COMMAND, 0x101);
  if (!WaitMask32 (G_IRQ_RAW, BIT8, BIT8, 100000)) {
    Log (C_RED, "GPU9 G3 STOP: soft reset not completed (irq raw %08x)", R (G_IRQ_RAW));
    LogGpuState ("reset");
    FreeG3Memory ();
    return;
  }

  W (G_IRQ_CLR, 0xFFFFFFFF);
  W (J_IRQ_CLR, 0xFFFFFFFF);
  W (M_IRQ_CLR, 0xFFFFFFFF);
  Log (C_GREEN, "GPU9 G3 soft reset done, GPU_ID %08x", R (MALI));

  Step ("G3 coherency none, ASN hash b/e/0, L2 power on");
  W (G_COHERENCY_ENABLE, 31);
  W (G_ASN_HASH (0), 0xB);
  W (G_ASN_HASH (1), 0xE);
  W (G_ASN_HASH (2), 0x0);
  W (G_L2_CONFIG, R (G_L2_CONFIG) | BIT24);
  Log (C_CYAN, "GPU9 G3 L2_CONFIG %08x ASN %08x %08x %08x coherency %08x", R (G_L2_CONFIG), R (G_ASN_HASH (0)),
    R (G_ASN_HASH (1)), R (G_ASN_HASH (2)), R (G_COHERENCY_ENABLE));
  W (G_L2_PWRON, 1);
  W (G_L2_PWRON + 4, 0);
  if (!WaitMask32 (G_L2_READY, 1, 1, 100000)) {
    Log (C_RED, "GPU9 G3 L2 did not come up");
    LogGpuState ("l2");
    goto Down;
  }

  Log (C_GREEN, "GPU9 G3 L2 ready %08x", R (G_L2_READY));

  //
  // AS0 = MCU address space.
  //
  Step ("G3 AS0 page tables (TRANSTAB/MEMATTR/TRANSCFG + UPDATE)");
  W (AS0 + 0x00, (UINT32)(UINTN)mPtRoot);
  W (AS0 + 0x04, (UINT32)((UINT64)(UINTN)mPtRoot >> 32));
  W (AS0 + 0x08, 0x4C4C4C4C);
  W (AS0 + 0x0C, 0x4C4C4C4C);
  W (AS0 + 0x30, 6 | (7U << 6) | (1U << 24) | BIT30);
  W (AS0 + 0x34, 0);
  if (!As0Command (1)) {
    LogGpuState ("as0");
    goto Down;
  }

  Log (C_GREEN, "GPU9 G3 AS0 active: transtab %08x%08x memattr %08x transcfg %08x", R (AS0 + 0x04), R (AS0 + 0x00),
    R (AS0 + 0x08), R (AS0 + 0x30));
  Log (C_CYAN, "GPU9 G3 after AS0 update: mmu_irq %08x gpu_irq %08x AS0 fst %08x -> clearing", R (M_IRQ_RAW),
    R (G_IRQ_RAW), R (AS0 + 0x1C));
  W (M_IRQ_CLR, 0xFFFFFFFF);
  W (G_IRQ_CLR, 0xFFFFFFFF);
  Log (C_CYAN, "GPU9 G3 after clear: mmu_irq %08x gpu_irq %08x", R (M_IRQ_RAW), R (G_IRQ_RAW));
  if (mG4Ok) {
    Step ("G4 AS1 page tables (group address space) + UPDATE");
    W (AS1 + 0x00, (UINT32)(UINTN)mPtRoot1);
    W (AS1 + 0x04, (UINT32)((UINT64)(UINTN)mPtRoot1 >> 32));
    W (AS1 + 0x08, 0x4C4C4C4C);
    W (AS1 + 0x0C, 0x4C4C4C4C);
    W (AS1 + 0x30, 6 | (7U << 6) | (1U << 24) | BIT30);
    W (AS1 + 0x34, 0);
    if (AsCommand (1, 1)) {
      Log (C_GREEN, "GPU9 G4 AS1 active: transtab %08x%08x transcfg %08x mmu_irq %08x fst %08x -> clearing",
        R (AS1 + 0x04), R (AS1 + 0x00), R (AS1 + 0x30), R (M_IRQ_RAW), R (AS1 + 0x1C));
    } else {
      mG4Ok = FALSE;
    }

    W (M_IRQ_CLR, 0xFFFFFFFF);
    W (G_IRQ_CLR, 0xFFFFFFFF);
  }

  //
  // Start the MCU and wait for the firmware to publish its global interface.
  //
  Step ("G3 MCU_CONTROL = 2 (auto), wait for firmware");
  W (J_IRQ_CLR, 0xFFFFFFFF);
  W (G_MCU_CONTROL, 2);
  Booted = 0;
  Gi     = (UINT32 *)SecCpu (0x04000000);
  for (t = 0; t < MCU_BOOT_TIMEOUT_US; t += 100) {
    if ((R (J_IRQ_RAW) & BIT31) != 0) {
      Booted |= 1;
    }

    if (Gi != NULL) {
      InvalidateDataCacheRange (Gi, 64);
      if (Gi[0] != 0) {
        Booted |= 2;
      }
    }

    if ((Booted == 3) || (R (G_MCU_STATUS) >= 2) || ((R (M_IRQ_RAW) | (R (G_IRQ_RAW) & BIT0)) != 0)) {
      break;                        // MMU/GPU faults here are new: both were cleared just before MCU start
    }

    MicroSecondDelay (100);
  }

  LogGpuState ("after MCU start");
  if (Gi != NULL) {
    InvalidateDataCacheRange (Gi, 64);
    Ver = Gi[0];
    Log ((Ver != 0) ? C_GREEN : C_RED, "GPU9 G3 GLB iface version %u.%u.%u (%08x) features %08x", Ver >> 24,
      (Ver >> 16) & 0xFF, Ver & 0xFFFF, Ver, Gi[1]);
    Log (C_CYAN, "GPU9 G3 GLB iface in %08x out %08x groups %u stride %x", Gi[2], Gi[3], Gi[4], Gi[5]);
    Out = (UINT32 *)SecCpu (Gi[3]);
    P   = SecCpu (Gi[2]);
    if ((Out != NULL) && (P != NULL)) {
      InvalidateDataCacheRange (Out, 64);
      InvalidateDataCacheRange (P, 64);
      Log (C_CYAN, "GPU9 G3 GLB out: %08x %08x %08x %08x %08x %08x  in: %08x %08x", Out[0], Out[1], Out[2], Out[3],
        Out[4], Out[5], ((UINT32 *)P)[0], ((UINT32 *)P)[1]);
    }
  }

  Log ((Booted == 3) ? C_GREEN : C_RED, "GPU9 G3 RESULT: %a", (Booted == 3) ? "MCU BOOTED - firmware is running" :
    (Booted ? "partial" : "MCU did NOT boot"));
  Log (C_CYAN, "GPU9 G3 (job irq global %u, iface version %u, ~%u us, MCU status %u)", Booted & 1, (Booted >> 1) & 1, t,
    R (G_MCU_STATUS));
  if ((Booted & 2) != 0) {
    G3Ifaces (Gi);
    G3Ping (Gi);
    if (mG4Ok) {
      RunG4 (Gi);
    } else {
      Log (C_YELLOW, "GPU9 G4 skipped (memory / AS1 not ready)");
    }
  }

Down:
  Step ("G3 shut down: MCU disable, AS0 unmapped, L2 off");
  W (G_MCU_CONTROL, 0);
  if (!WaitMask32 (G_MCU_STATUS, 0xFFFFFFFF, 0, 100000)) {
    Log (C_YELLOW, "GPU9 G3 MCU status still %u after disable", R (G_MCU_STATUS));
  }

  W (AS0 + 0x30, 1);
  W (AS0 + 0x34, 0);
  (VOID)As0Command (1);
  W (AS1 + 0x30, 1);
  W (AS1 + 0x34, 0);
  (VOID)AsCommand (1, 1);
  W (G_L2_PWROFF, 1);
  W (G_L2_PWROFF + 4, 0);
  (VOID)WaitMask32 (G_L2_READY, 1, 0, 100000);
  LogGpuState ("after shutdown");
  // memory is freed by the caller after the GPU has been powered off
}

STATIC
VOID
RunGpu3 (
  VOID
  )
{
  UINT32  St, Gpr10, Ret, i;
  UINT32  Msg[GPUFREQ_MSG_WORDS], Reply[GPUFREQ_MSG_WORDS];

  //
  // Step 0: snapshot (read only).
  //
  St = 0;
  ProbeAlwaysOn (&St);
  Log (C_WHITE, "GPU9 > GPUEB GPR 4B09FD00");
  DumpWords ("gpr ", GPUEB_GPR, 32);
  Log (C_CYAN, "GPU9 mbox send=%08x set=%08x clr=%08x recv=%08x", R (MBOX_SEND_STA), R (MBOX_SET), R (MBOX_CLR),
    R (MBOX_RECV_STA));

  //
  // Step 1: preconditions.
  //
  if ((R (MFG_RPC + 0x504) >> 30) != 3) {
    Log (C_RED, "GPU9 STOP: MFG0 PWR_CON %08x not ON", R (MFG_RPC + 0x504));
    return;
  }

  Gpr10 = R (GPUEB_GPR + 10 * 4);
  if (Gpr10 != 1) {
    Log (C_RED, "GPU9 STOP: GPR10 lp_state=%08x (GPUEB not running)", Gpr10);
    return;
  }

  mMagic = R (GPUEB_GPR + 13 * 4);
  if (mMagic == 0) {
    Log (C_RED, "GPU9 STOP: GPR13 magic is 0 (already taken or GPUEB not ready)");
    return;
  }

  Log (C_GREEN, "GPU9 GPUEB running, magic(GPR13)=%08x", mMagic);
  if ((R (MBOX_SEND_STA) & (1U << GPUFREQ_PIN)) != 0) {
    Log (C_RED, "GPU9 STOP: gpufreq send pin busy");
    return;
  }

  //
  // Diagnostics that cannot fault.
  //
  Log (C_CYAN, "GPU9 CurrentEL=%lu", ReadCurrentEl ());
  LogAt ("shmem", SHMEM_PA);
  LogAt ("shmem+3FFC", SHMEM_PA + SHMEM_SIZE - 4);
  LogAt ("gpr13", GPUEB_GPR + 13 * 4);
  LogAt ("mboxslot", GPUEB_MBOX0 + 4 * GPUFREQ_SEND_SLOT);
  LogAt ("mboxset", MBOX_SET);
  CheckGic ();

  if (!ReserveShmem ()) {
    Log (C_RED, "GPU9 STOP: shared memory not available");
    return;
  }

  if (!MapShmem ()) {
    Log (C_RED, "GPU9 STOP: shared area could not be mapped");
    return;
  }

  Step ("shmem read word 0 (FC810000)");
  Log (C_CYAN, "GPU9 shmem[0]=%08x [1]=%08x [FFF]=%08x", R (SHMEM_PA), R (SHMEM_PA + 4), R (SHMEM_PA + SHMEM_SIZE - 4));
  Step ("shmem write/read-back word 0");
  W (SHMEM_PA, 0x5A5A0001);
  Log (C_CYAN, "GPU9 shmem[0] after write=%08x", R (SHMEM_PA));
  Step ("shmem clear 16 KB (32-bit writes)");
  for (i = 0; i < SHMEM_SIZE / 4; i++) {
    W (SHMEM_PA + 4 * i, 0);
  }

  Step ("shmem cache clean+invalidate");
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)SHMEM_PA, SHMEM_SIZE);
  Step ("GPR13 write 0 (4B09FD34)");
  W (GPUEB_GPR + 13 * 4, 0);        // the AP consumes the magic (same as the vendor flow)
  Log (C_CYAN, "GPU9 GPR13 now %08x", R (GPUEB_GPR + 13 * 4));

  //
  // Step 2: hand the status area to GPUEB.
  //
  ZeroMem (Msg, sizeof (Msg));
  Msg[1] = CMD_INIT_SHARED_MEM;
  Msg[4] = (UINT32)SHMEM_PA;
  Msg[5] = (UINT32)(SHMEM_PA >> 32);
  Msg[6] = SHMEM_SIZE;
  if (!GpufreqIpi ("INIT_SHM", Msg, Reply)) {
    Log (C_RED, "GPU9 STOP: GPUEB did not answer INIT_SHARED_MEM");
    return;
  }

  gBS->Stall (1000);
  DumpShmem ("after INIT_SHARED_MEM");

  //
  // Step 3: power the GPU on.
  //
  RpcStatus ("pre-ON");
  Ret = PowerControl (1);
  gBS->Stall (2000);
  St = RpcStatus ("ON");
  DumpShmem ("after POWER ON");

  if ((St & 0x3) == 0x3) {
    Log (C_GREEN, "GPU9 MFG0+MFG1 on -> reading GPU side");
    ProbeGpuSide ();
    if (KLIMT_GPU9_G3) {
      RunG3 ();
    }
  } else {
    Log (C_YELLOW, "GPU9 MFG0/MFG1 not both on (status %08x, ret %08x) -> GPU side NOT touched", St, Ret);
  }

  //
  // Step 4: back to how the bootloader left it.
  //
  if (KLIMT_GPU9_POWER_OFF_AFTER && ((INT32)Ret > 0)) {
    PowerControl (0);
    gBS->Stall (2000);
    RpcStatus ("OFF");
  }

  FreeG3Memory ();                  // after power-off: nothing in the GPU can still use these pages
}

//
// TRUE when Path exists on any file system (UFS ESP or USB stick).
//
STATIC
BOOLEAN
FileExistsAnywhere (
  IN CONST CHAR16  *Path
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Hs;
  UINTN                            Hn, i;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root, *F;
  BOOLEAN                          Found;

  Found  = FALSE;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Hn, &Hs);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  for (i = 0; (i < Hn) && !Found; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (Hs[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }

    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }

    if (!EFI_ERROR (Root->Open (Root, &F, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0))) {
      F->Close (F);
      Found = TRUE;
      Log (C_YELLOW, "GPU9 gate: %s found on volume %u of %u", Path, (UINT32)i, (UINT32)Hn);
    }

    Root->Close (Root);
  }

  FreePool (Hs);
  return Found;
}

//
// After the probe: give the magic back and open or keep closed the ACPI gate for \_SB.GPU0.
//
STATIC
VOID
GpuHandOver (
  VOID
  )
{
  STATIC EFI_GUID   FlagGuid = KLIMT_GPU_FLAG_GUID;
  volatile UINT32   *Flag;
  UINT32            Res, Now;
  BOOLEAN           NoWddm;
  UINTN             i;

  Res = mG4Pass ? BIT0 : 0;
  if (mMagic != 0) {
    Now = R (GPUEB_GPR + 13 * 4);
    if (Now == 0) {
      W (GPUEB_GPR + 13 * 4, mMagic);
      Now = R (GPUEB_GPR + 13 * 4);
      if (Now == mMagic) {
        Res |= BIT3;
      }
    }

    Log ((Now == mMagic) ? C_GREEN : C_YELLOW, "GPU9 GPR13 for Windows: %08x (magic %08x)", Now, mMagic);
  }

  NoWddm = FileExistsAnywhere (NOWDDM_PATH);
  if (NoWddm) {
    Res |= BIT1;
  }

  Flag = NULL;
  for (i = 0; i < gST->NumberOfTableEntries; i++) {
    if (CompareGuid (&gST->ConfigurationTable[i].VendorGuid, &FlagGuid)) {
      Flag = (volatile UINT32 *)gST->ConfigurationTable[i].VendorTable;
    }
  }

  if (Flag == NULL) {
    Res |= BIT2;
    Log (C_YELLOW, "GPU9 gate: no GPU0 flag page (KlimtAcpiDxe v0.11 not in the image) -> Windows GPU0 stays absent");
    return;
  }

  Flag[0] = 0;
  MemoryFence ();
  Flag[1] = 0x00090000;
  Flag[2] = Res;
  Flag[3] = Flag[3] + 1;
  MemoryFence ();
  if (mG4Pass && !NoWddm) {
    Flag[0] = GPU0_FLAG_MAGIC;
  }

  MemoryFence ();
  Log ((Flag[0] == GPU0_FLAG_MAGIC) ? C_GREEN : C_YELLOW,
    "GPU9 gate: flag page %p GMAG %08x GRES %08x GSEQ %u -> Windows GPU0 %a", Flag, Flag[0], Flag[2], Flag[3],
    (Flag[0] == GPU0_FLAG_MAGIC) ? "PRESENT (KlimtGpu.sys may load)" :
    (NoWddm ? "ABSENT (nowddm file)" : "ABSENT (G4 self-test did not pass)"));
}

STATIC
VOID
EFIAPI
OnProbeTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  mTimerEvent = NULL;
  Log (C_WHITE, "GPU9 DRV V0.9 start (G2 power on + G3 MCU boot + G4 self-test, then GPR13 hand-back + ACPI GPU0 gate)");
  RunGpu3 ();
  GpuHandOver ();
  Log (C_GREEN, "GPU9 done");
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
  mRtbEvent = NULL;
  if (EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnProbeTimer, NULL, &mTimerEvent))) {
    return;
  }

  if (EFI_ERROR (gBS->SetTimer (mTimerEvent, TimerRelative, GPU_DELAY_100NS))) {
    gBS->CloseEvent (mTimerEvent);
    mTimerEvent = NULL;
  }
}

EFI_STATUS
EFIAPI
KlimtGpuProbeDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtbEvent);
}
