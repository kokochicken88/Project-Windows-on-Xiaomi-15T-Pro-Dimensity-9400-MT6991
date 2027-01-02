// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  KlimtGpu v0.9.1 - WDDM 2.2 render-only display miniport for the Arm Mali-G925 (Immortalis) in the
  MediaTek Dimensity 9400+ (MT6991), Xiaomi 15T Pro "klimt", Windows on ARM (pIMP project, G5b-0).

  What this version does
    * v0.9.1: the GPU uses its caches at last.  Up to v0.9.0 every GPU address space was set up "non-cacheable"
      (memory attribute 0x4C for all eight indexes, page-table walks non-cacheable too), so the 512 KB L2 of the
      Mali was never used: every texture, vertex and tile access that missed the small caches in the shader
      cores went to DRAM, every TLB miss read up to four table levels from DRAM, and the firmware on the GPU's
      own controller ran uncached although its file asks for cached code and data.  Now:
        - memory attribute index 0 = write-back, read/write allocate (0x8F), index 1 = non-cacheable (0x4C).
          Index 1 is used for what the CPU or the interrupt path reads while work runs (rings, fence words,
          firmware interface, suspend buffers) and for memory the user-mode driver marks uncached
          (DriverProtection bit 0 of the GPU-VA mapping: Vulkan events and query availability words).
        - page-table walks are write-back.  Table updates are followed by the L2 flush in KgAsFlush (FLUSH_TLB)
          or by the flush every ring block starts with, so no stale entry is used.
        - firmware sections follow the cache mode in the firmware file; shared ones stay non-cacheable (the
          Mali is not IO-coherent here).
        - the L2 is cleaned whenever a group is stopped and before it is powered off, so that no dirty line is
          written back later into memory Windows has given to somebody else.
      Parameters\GpuCache: bit 0 = work memory, bit 1 = page-table walks, bit 2 = firmware (default 7; 0 = as in
      v0.9.0).  If the runtime does not start with caches it is started once more without them.
      Heat: v0.8.0 slowed the GPU by 3 levels a second from 85 C on and only recovered below 78 C; klimt is at
      82..87 C even with the GPU at its slowest level, so the GPU always ended at the slowest level and stayed
      there.  GPUEB protects the chip itself at 95 C and the device tree's critical point is 118.8 C: now 1 level
      a second slower from 95 C, 3 from 98 C, 8 from 102 C, 1 level faster at 91 C or less, and below 98 C never
      slower than level 40 (572 MHz) because of heat.
    * v0.9.0: the phone's hardware video decoder (VP9, AV1, HEVC, H.264 up to 8K), in the same driver.  The UEFI
      driver KlimtVcpDxe starts the decoder's two cores before Windows and leaves a 128 MB block for them;
      Escape code 5 (klimtvdec_v0_9_1.h) opens a video, takes compressed pictures and hands out finished ones.
      Everything about it is in klimtvdec_nt / _core / KlimtVdecHost; the GPU code is unchanged.  Nothing of
      it runs, and no register is mapped, until a program opens the decoder; the video belongs to the D3DKMT
      device that opened it and is closed with it.  Parameters: VdecMode (DWORD, default 1; 0 = off),
      VdecStep (written by the driver: the step it was at, 0 = finished).
    * v0.8.0: GPU frequency control that works, with the real output frequency read back. v0.7.9 sent its
      DUAL_COMMIT right after power-on, while the GPU is still asleep; GPUEB then answers "ok" and changes
      nothing. Now the level is set after the L2 is up (that is what wakes the GPU), GPUEB's wake-up word
      in SYSRAM is kept in step, and every change is verified in GPUEB's status area. The state GPUEB
      chose by itself is recorded first (Found), so the log shows what the GPU ran at before this version.
      Once a second the driver reads the temperature and slows the GPU down when it is hot, and after 3 s
      without GPU work it uses the slowest level until work arrives (the L2 stays on in Mode 2, so the GPU
      never sleeps by itself). Escape code 4 reads and sets the frequency live (klimtgpu_info "freq"); the
      GPU's busy time is counted, which tells a GPU-bound game from a CPU-bound one. Windows' own GPU
      queries (Task Manager) now get the frequency and temperature. Parameters: GpuFreqLevel (DWORD, 0 =
      fastest; absent = the driver chooses), GpuFreqControl (DWORD, default 1; 0 = only watch, never
      change the clock). v0.7.9's GpuOppLevel is not used any more.
    * v0.7.8: multi-stream submissions.  Minecraft 26.4 (PanVK, 2026-12-19) hung the GPU on every start: the
      TDR snapshot showed the fragment CS blocked in SYNC_WAIT (64-bit, GT) on a seqno of a stream that came
      later in the SAME vkQueueSubmit (PanVK queues a command buffer's streams VT, FRAG, COMP in that order
      and the fragment work may wait for a compute copy of the same command buffer).  With one WDDM context
      per CS, dxgkrnl held the compute packet back (two fragment packets in flight, preemption requested,
      never possible) -> TDR.  A context created with KGCX CsIndex 0x80 (KGCX_CS_MULTI) now takes packets
      whose DMA-buffer private data (KGMS_PRIV, magic 'KGMS') lists up to 24 {CS, size, VA} streams: all of
      them are written to their CS rings and doorbelled at once, so the CSs of one submission always run
      side by side.  The packet's fence is written by the last stream of each CS used and the packet retires
      when every one of those CSs has reached it.  Single-stream contexts behave as before.  The DMA-buffer
      private data size is now 512 bytes.  TdrSnap Pend[i][2] = 0x100 | CS mask for a multi packet.
    * v0.7.7: the TDR snapshot now asks the firmware to refresh the CS status words first (CSG_REQ
      STATUS_UPDATE, bit 5, per started slot + GLB doorbell request, ack waited up to 20 ms; the wait time
      is stored in Slot[s].Cs[0].Pad[0], 0xFFFFFFFF = no ack).  v0.7.6's snapshot of the vkcube hang
      (panvk-win v0.9) had every CS status word 0 because the firmware only writes them on request.  It
      did show that slot 1's fragment CS was stuck inside its 4th submission (ring extract 0x1a8 of 0x200)
      while the vertex/tiler and compute CSs had drained.
    * v0.7.6: TDR snapshot (diagnostics only, no behaviour change).  panvk-win v0.7 on the phone (2026-12-06):
      compute shaders PASS, but the first render pass (vertex/tiler + fragment queues) never finished:
      dxgkrnl timed out (TDR), and the device was removed for the process.  Nothing recorded why.  Now the
      first TDR since boot is photographed before the reset drops the work: per used slot the CSG
      input/output words, per CS the input/output words (state, STATUS_WAIT, blocked reason, wait sync
      pointer/value, current command pointer, fault/fatal), ring insert/extract and fence words, the
      pending queue, the GPU/MCU/AS status registers and the global interface.  Written to the registry
      as REG_BINARY TdrSnap (KG_TDRSNAP, magic 'TSNP') by the 10 s writer; TdrSnapCount counts TDRs.
    * v0.7.5: fix of the CreateAllocation2 refusal found with the v0.7.4 diagnostics (phone, 2026-12-04
      21:05): dxgkrnl called CreateAllocation (OK), then OpenAllocation (Flags.Create) and that failed:
      our DxgkCbGetHandleData call returned NULL. dxgkrnl refuses that call for a WDDM 2 adapter; its
      trace says "WDDM2 driver calls WDDM1.x DDI!". OpenAllocation no longer uses it: CreateAllocation
      records the allocations it just made for the calling thread (KgPendSet), and the OpenAllocation of
      the same create call (Flags.Create, same thread, same order) takes them back (KgPendTake). Opens
      outside a create (shared allocations) are refused (OpenWhy 4) - nothing shares KGAL allocations yet.
    * v0.7.4: diagnostics for the CreateAllocation2 refusal seen on the phone with v0.7.3 (0xC000000D after
      CreateContextVirtual passed; the registry DDI trace only holds the first 128 calls and is written every
      10 s, so it could not show what dxgkrnl called).  Added: a second DDI trace ring with the LAST 128
      calls (Escape code 3 returns it live, the registry gets it as DdiTraceRecent); Open/Close/Destroy-
      Allocation, DestroyContext, Render, Present and Patch are traced too; CreateAllocation and
      OpenAllocation count their calls and record why they refuse (Escape 1: AllocCalls, AllocRefused,
      AllocWhy, OpenCalls, OpenFails, OpenWhy, DestroyAllocCalls).  No behaviour change.
    * v0.7.3: GetNodeMetadata now reports GpuMmuSupported = TRUE. Without it dxgkrnl refuses every
      D3DKMTCreateContextVirtual with STATUS_INVALID_PARAMETER before calling the driver (v0.7.2 on the
      phone: runtime UP, kmtest CreateContextVirtual 0xC000000D, no CreateContext in the DDI trace).
    * v0.7.2: the Mode 2 runtime start hung at RunStep 3 (v0.7.1 on the phone: Phase 4 forever, system
      fine): KgRunStart read the firmware file (ZwOpenFile/ZwReadFile) while holding RunLock, a
      FAST_MUTEX = APC_LEVEL, where a synchronous read never completes.  The thread now does every
      PASSIVE-only step (firmware file -> cached copy, MmGetPhysicalMemoryRanges check) in KgRunPrep
      before it takes RunLock; KgRunStart only uses the cached results.
    * v0.7.1: boot guard no longer counts a clean restart/shutdown as a crash (Windows writes
      Control\Windows\ShutdownTime on every clean shutdown; a guard start older than that time is not a
      trip).  An unclean start is kept as Prev* values (phase, uptime, result, run step) before anything
      is overwritten; Phase/UptimeSec breadcrumbs are flushed while the hardware comes up.  The GPU
      identification read by the self-test / runtime is kept as Hw* values (never cleared), so
      klimtgpu_info shows it in every mode.
    * v0.7: first real GPU execution path (G6).  Parameters\Mode 2 = "run": after the v0.6 self-test the
      GPU stays powered, the CSF MCU stays booted and work submitted by dxgkrnl (SubmitCommandVirtual) runs
      on the Mali as a command stream: one CSG/CS per GPU address space (7 slots, AS 1..7, LRU reuse), the
      dxgkrnl page tables are now written in the Mali AArch64 format (UPDATE_PAGE_TABLE, CPU_VIRTUAL) and
      used directly as the AS translation tables, FLUSH_TLB is a real AS lock/flush/unlock.  Per
      submission a 128-byte block in the slot's kernel ring: cache flush, CALL the DMA buffer (GPU VA +
      length), wait, cache flush, SYNC_SET64 of the fence into a driver page, ERROR_BARRIER.  Fences retire
      strictly in submission order from the ISR (CSG SYNC_UPDATE) or a 4 ms poll.  dxgkrnl manages a
      47-bit VA (root level 8 bits); root entry 511 holds the driver's ring/fence region (VA
      0xFF8000000000).  Aperture segment and GpuMmu caps now say "not cache coherent" (the GPU is
      IO-non-coherent here).  CreateAllocation accepts a KGAL private-data block (kmtest / PanVK), Escape
      returns runtime diagnostics, kmtest_klimtgpu_v0_7.exe exercises the whole path from user mode.
      Mode 0 / 1 behave exactly as in v0.6 (all completion in software).
    * v0.6: v0.5 + GraphicsDrivers\DisableAutoAcpiPostDeivce started on 26100/26300 (task manager lists the
      GPU).  This version runs the hardware self-test (Mode 1, set by the install script) for the first time
      in Windows, and answers DXGKQAITYPE_NODEPERFDATA (24), ADAPTERPERFDATA (25) and ADAPTERPERFDATA_CAPS
      (26) with the WDK layouts (#pragma pack(1): 44, 53 and 28 bytes; input 4 bytes, node ordinal |
      physical adapter index << 16 for 24, the physical adapter index for 25/26).  There is no clock,
      voltage or temperature source yet, so those fields are 0 (what dxgkrnl itself holds for a driver that
      does not answer); PowerStateOverride reports whether the self-test has the GPU powered.  Self-test
      safety change: the GPUEB shared status area (0xFC810000, set up by UEFI this boot) is only used when
      Windows does not own that range as RAM and it holds the gpufreq magic; otherwise the test stops with
      Result 27 and touches nothing (v0.1..v0.5 would have cleared it and re-sent INIT_SHARED_MEM).
    * v0.5: v0.2..v0.4 were all refused by dxgkrnl 26100 with STATUS_REVISION_MISMATCH after the
      DRIVERCAPS / PHYSICALADAPTERCAPS / 64BITONLYCAPS queries.  The only structural difference left
      between this driver and Triton (WDDM 2.2, proven on 26100 ARM64) was the DDI table: Triton fills
      the display DDIs, this driver left them NULL.  Microsoft documents a second render-only form,
      "implement all the DDIs for a full WDDM driver but report NumVidPnSources = 0 and
      NumVidPnTargets = 0"; v0.5 uses that form (inert display DDIs, still zero sources and children).
      HighestAcceptableAddress is -1 like every known-good driver.  New diagnostics: DdiTrace
      (REG_BINARY, the first 128 DDI calls as {code, NTSTATUS} pairs, code = ddi << 16 | argument,
      e.g. 0x0001xxxx = QueryAdapterInfo type xxxx) so the next status shows exactly where dxgkrnl
      stopped.
    * v0.4: v0.3 was still refused with STATUS_REVISION_MISMATCH.  Windows requires the Direct3D UMD's
      file version to equal the INF DriverVer (Device.Graphics.AdapterBase.DriverVersion, documented by
      the Triton project); the stub UMD had no version resource at all.  The UMD and this driver now
      carry VERSIONINFO 0.4.0.0 = DriverVer, the D3D9 slot of UserModeDriverName is the "no driver"
      token <>, and DXGKQAITYPE_64BITONLYCAPS (47, the one query v0.3 refused) is answered.
    * v0.3: dxgkrnl 26100 rejected the WDDM 1.3 adapter at AddAdapter with STATUS_REVISION_MISMATCH
      (v0.2, after the UMD-name fix), so the driver now registers DXGKDDI_INTERFACE_VERSION_WDDM2_2 with
      the WDDM 2.0 GpuMmu memory model.  The GPU page tables are bookkeeping only (CPU_VIRTUAL update
      mode, explicit invalidation; nothing walks them yet): VidMm owns them, the driver accepts every
      paging operation and answers every GpuMmu query (dxgkrnl aborts adapter start on any refusal).
      Added DDIs: CreateProcess/DestroyProcess, SubmitCommandVirtual, SetRootPageTable,
      GetRootPageTableSize, SetStablePowerState; DMA buffers now in the aperture segment
      (DmaBufferSegmentSet 1 -- 0 is a known 0x3B on 26100).  Monitored-fence signals in paging buffers
      are written at build time through a small GPU-VA shadow of the leaf PTE updates.
    * Registers as a WDDM RENDER-ONLY adapter: zero video present sources, zero children (v0.1..v0.4:
      display-only DDIs NULL; v0.5: present but inert, see above).  The panel stays on the Microsoft
      Basic Display Driver.
    * One node (3D), one aperture segment (CPU invisible, not cache coherent), paging buffers and DMA
      buffers in system memory.  v0.2: dxgkrnl 26100 refuses a render adapter without a UMD name
      ("UMD name is missing and device is not compute only" -> StartAdapter_AddAdapterFailed, Code 43),
      so the INF now registers KlimtGpuUmd.dll, a stub whose OpenAdapter* entry points all fail:
      D3D never gets a device on this adapter, normally nothing is ever submitted.
    * Every submission (paging or render) is retired at once in software: the fence is reported as
      DMA_COMPLETED from inside DxgkCbSynchronizeExecution, a preemption request is acknowledged at once
      with the true completed watermark, a TDR reset declares everything submitted as completed.  No
      submission DDI ever returns an error (an error there is a defined 0x119 bugcheck).
    * After StartDevice a system thread runs the G2..G4 self-test proven in UEFI (gpu8): GPUEB IPI power
      on, Mali CSF firmware load (klimtgpu_csffw.bin next to the .sys), MCU boot, GLB ping, GLB config,
      CSG0/CS0 start, a command stream that writes C0FFEE42 600DF00D D00E, plus: the JOB interrupt is
      unmasked for the run (counted by the ISR), and a second stream writes to a page above 4 GB whose
      32-bit alias page is owned too (detects address truncation without touching foreign memory).
      Then everything is shut down and the GPU is powered off again.  Results go to
      HKLM\SYSTEM\CurrentControlSet\Services\KlimtGpu\Parameters.
    * Boot guard: GuardRunning is set at StartDevice and cleared after 60 s of running or a clean
      StopDevice; three starts in a row that never cleared it -> StartDevice fails (Code 10), so a crash
      loop cannot keep the machine down; any unclean previous start also turns the self-test off for good
      (Mode written back as 0, SelfTestAborted = 1), so a self-test crash can happen once.  v0.3: a
      StopDevice within 15 s of StartDevice (= dxgkrnl aborted the adapter start) sets the service
      Start = 4 and StartAborts/DisabledByAbort, so an aborted start costs at most one bad boot.  Parameters\Mode: 0 = adapter only (no hardware access),
      1 = adapter + self-test (default).  UEFI side gate: \klimt\gpu\nowddm hides the ACPI device.

  References: UEFI KlimtGpuProbeDxe v0.2..v0.9; command-stream encodings from Mesa's genxml v13.xml (MIT); Mali
  registers and the firmware interface as in the Linux panthor driver (GPL-2.0 OR MIT); GPUEB mailbox and gpufreq
  messages as in MediaTek's gpueb / gpufreq drivers (GPL-2.0); WDDM behaviour from the Microsoft documentation
  and from the virtio-win viogpu3d and Triton drivers (BSD-3-Clause).  See NOTICE.md.
*/

#ifndef DXGKDDI_INTERFACE_VERSION
#define DXGKDDI_INTERFACE_VERSION 0x700A            // DXGKDDI_INTERFACE_VERSION_WDDM2_2
#endif

#include <ntddk.h>
#include <dispmprt.h>
#include "klimtgpu_freq_v0_9_1.h"

#pragma warning(disable:4201)                       // nameless struct/union (WDK headers)

#define KG_VERSION          0x00000910              // 0.9.1
#define KG_TAG              0x4B6C4770UL        // 'pGlK' in pool dumps

// ---------------------------------------------------------------- hardware facts (see UEFI gpu2..gpu9)
#define PA_MALI             0x48000000ULL
#define SZ_MALI             0x00480000UL
#define PA_GPUEB_PAGE       0x4B09F000ULL           // GPR at +0xD00, mailbox SRAM at +0xD80
#define PA_MBOX_REG         0x4B170000ULL
#define PA_MFG_RPC          0x4B800000ULL
#define PA_SHMEM            0xFC810000ULL           // GPUEB gpufreq status area (reserved, set up by UEFI)
#define SZ_SHMEM            0x4000UL
#define GSIV_JOB            638UL

#define GPR(n)              (0xD00 + 4 * (n))       // offsets inside the GPUEB page
#define MBOX_SLOT(n)        (0xD80 + 4 * (n))
#define MBOX_SEND_STA       0x00
#define MBOX_SET            0x04
#define MBOX_CLR            0x74
#define MBOX_RECV_STA       0x78
#define GPUFREQ_PIN         1
#define GPUFREQ_SEND_SLOT   4
#define GPUFREQ_RECV_SLOT   60
#define GPUFREQ_WORDS       8
#define CMD_INIT_SHARED_MEM 0
#define CMD_FREQ_BY_LEVEL   1                        // word 2 = domain, word 4 = level -> reply word 4 = kHz
#define CMD_POWER_CONTROL   6
#define CMD_DUAL_COMMIT     9                        // word 4 = GPU (top) level, word 5 = stack level -> 0 ok, < 0 error
#define DOMAIN_GPU          1
#define DOMAIN_STACK        2
#define KG_IPI_FAILED       0x80000000UL             // our own value: GPUEB did not answer
#define GPUEB_MAGIC_DEFAULT 0x02812969UL            // value seen on every boot so far (fallback only)
#define SHMEM_GPUFREQ_MAGIC 0xBABADADAUL

// GPUEB status area (PA_SHMEM), byte offsets of the 4-byte fields used here
#define SS_LEVEL_GPU        0x04
#define SS_LEVEL_STACK      0x08
#define SS_NUM_GPU          0x0C
#define SS_NUM_STACK        0x10
#define SS_POWER_COUNT      0x1C
#define SS_ACTIVE_COUNT     0x2C
#define SS_TEMP_C           0x30                     // -274 = no reading
#define SS_SET_GPU          0x44                     // kHz asked for
#define SS_SET_STACK        0x48
#define SS_OUT_GPU          0x4C                     // kHz the clock really puts out (26000 = parked, asleep)
#define SS_OUT_STACK        0x50
#define SS_VOLT_GPU         0x5C                     // mV x 100
#define SS_VOLT_STACK       0x60
#define SS_POWER_GPU        0x7C                     // mW, GPUEB's estimate for the level in use
#define SS_POWER_STACK      0x80
#define SS_CEILING          0xB4
#define SS_FLOOR            0xB8
#define SS_CEILING_BY       0xBC
#define SS_DVFS_STATE       0xD4                     // 0 = commits work; bit 1 power off, bit 5 asleep

// SYSRAM words shared with GPUEB (klimt's device tree: gpu-fdvfs@13f800, therm-intf@114000)
#define PA_SYS_FDVFS        0x0013F000ULL
#define SYS_WAKE_LEVEL      0x908                    // (GPU level << 8) | stack level, applied at every wake-up
#define PA_SYS_THERM        0x00114000ULL            // read only
#define SYS_THERM_TRIP      0x104                    // GPUEB's own over-heat target, milli-degrees C
#define SYS_THERM_LEVEL     0x18C                    // level GPUEB's own over-heat control allows

// Level the driver chooses by itself: 25 = 962 MHz at 0.640 V, about 6 W when fully busy (scaled with f * V^2
// from GPUEB's own 16.4 W for level 0 = 1612 MHz at 0.795 V; this phone has no fan).  Without a temperature
// reading 33 = 754 MHz.  If the GPU already ran faster than that before the driver touched it, that is kept.
#define KG_LEVEL_AUTO       25
#define KG_LEVEL_NO_TEMP    33
// Heat (v0.9.1, see the top of the file): checked once a second.
#define KG_TEMP_COOL        91                       // at or below: back up, 1 level
#define KG_TEMP_HOT         95                       // 1 level slower
#define KG_TEMP_VERY_HOT    98                       // 3 levels slower, and slower than KG_LEVEL_HEAT is allowed
#define KG_TEMP_CRITICAL    102                      // 8 levels slower
#define KG_LEVEL_HEAT       40                       // 572 MHz: slowest level heat alone may cause below 98 C
#define KG_IDLE_TICKS       3                        // seconds without GPU work before the slowest level is used

#define RPC_MFG0_PWR_CON    0x504
#define RPC_PWR_STATUS      0x600

#define G_GPU_ID            0x000
#define G_IRQ_RAW           0x020
#define G_IRQ_CLR           0x024
#define G_IRQ_MASK          0x028
#define G_IRQ_STATUS        0x02C
#define G_COMMAND           0x030
#define G_STATUS            0x034
#define G_FAULTSTATUS       0x03C
#define G_L2_CONFIG         0x048
#define G_CYCLE_COUNT       0x090                    // 64 bit, counts only while enabled
#define G_CMD_CYCLES_ON     0x103
#define G_CMD_CYCLES_OFF    0x003
#define G_SHADER_PRESENT_LO 0x100
#define G_SHADER_PRESENT_HI 0x104
#define G_L2_READY          0x160
#define G_L2_PWRON          0x1A0
#define G_L2_PWROFF         0x1E0
#define G_ASN_HASH(n)       (0x2C0 + 4 * (n))
#define G_COHERENCY_ENABLE  0x304
#define G_MCU_CONTROL       0x700
#define G_MCU_STATUS        0x704
#define J_IRQ_RAW           0x1000
#define J_IRQ_CLR           0x1004
#define J_IRQ_MASK          0x1008
#define J_IRQ_STATUS        0x100C
#define M_IRQ_RAW           0x2000
#define M_IRQ_CLR           0x2004
#define M_IRQ_MASK          0x2008
#define M_IRQ_STATUS        0x200C
#define AS_BASE(n)          (0x2400 + 0x40 * (n))
#define AS_TRANSTAB         0x00
#define AS_MEMATTR          0x08
#define AS_COMMAND          0x18
#define AS_FAULTSTATUS      0x1C
#define AS_FAULTADDRESS     0x20
#define AS_STATUS           0x28
#define AS_TRANSCFG         0x30
#define AS_CMD_UPDATE       1
#define AS_TRANSCFG_ON      (6U | (7U << 6) | (1U << 24) | (1U << 30))
#define AS_TRANSCFG_OFF     1U
#define AS_TRANSCFG_WB      (6U | (7U << 6) | (2U << 24) | (1U << 30))   // v0.9.1: page-table walks write-back
#define MEMATTR_NC          0x4C4C4C4CUL
#define MEMATTR_WB0         0x4C4C4C8FUL           // v0.9.1: index 0 write-back (allocate on read and write), 1..3 NC
#define PTE_NC              (1ULL << 2)            // attribute index 1
#define KGC_WORK            1UL                    // Parameters\GpuCache bits
#define KGC_WALK            2UL
#define KGC_FIRMWARE        4UL
#define KGC_ALL             7UL
#define KG_PROT_UNCACHED    1ULL                   // DriverProtection bit 0 of a GPU-VA mapping
#define DOORBELL(n)         (0x80000 + 0x10000 * (n))

#define FW_MAGIC            0xC3F13A6EUL
#define FW_MAX_SIZE         (4UL * 1024 * 1024)
#define FW_MAX_SECTIONS     16
#define PT_POOL_PAGES       32
#define SHARED_VA           0x04000000UL

#define G4_IFACE_VA         0x05000000ULL           // MCU (AS0): ring input page + ring output page
#define G4_SUSP_VA          0x05100000ULL           // MCU (AS0): CSG0 suspend buffer
#define G4_SUSP_PAGES       8
#define G4_RING_VA          0x10000000ULL           // group (AS1)
#define G4_TGT_VA           0x10010000ULL
#define G4_HIGH_VA          0x10020000ULL           // group (AS1): page above 4 GB (high test)
#define G4_RING_SIZE        0x1000UL
#define G4_MAGIC0           0xC0FFEE42UL
#define G4_MAGIC1           0x600DF00DUL
#define G4_MAGIC2           0x0000D00EUL
#define G4_HIGH_MAGIC       0x48494748UL            // "HGIH"
#define G4_FILL             0x11111111UL
#define G4_LOW_FILL         0x22222222UL
#define G4_HIGH_FILL        0x33333333UL
#define CSI(op, data)       (((ULONG64)(op) << 56) | (ULONG64)(data))

#define BITN(n)             (1UL << (n))

// Self-test result codes (registry "Result")
#define KR_NOT_RUN          0
#define KR_OK               1
#define KR_SKIPPED_MODE0    2
#define KR_MAP_FAIL         10
#define KR_GPUEB_NOT_READY  11
#define KR_IPI_FAIL         12
#define KR_POWER_FAIL       13
#define KR_GPU_ID           14
#define KR_FW_FILE          15
#define KR_FW_PARSE         16
#define KR_NO_MEMORY        17
#define KR_RESET            18
#define KR_L2               19
#define KR_AS               20
#define KR_MCU_BOOT         21
#define KR_GLB              22
#define KR_CSG_START        23
#define KR_STREAM           24
#define KR_RESOURCES        25
#define KR_STOPPED          26
#define KR_SHMEM            27
#define KR_RUN_OK           30          // Mode 2: runtime up
#define KR_RUN_FAILED       31          // Mode 2: runtime bring-up failed (RunFail = step)

// ---------------------------------------------------------------- types
typedef struct _KG_MEM {
    PVOID            Va;
    PHYSICAL_ADDRESS Pa;
    SIZE_T           Size;
} KG_MEM;

typedef struct _KG_SECTION {
    ULONG   Flags;
    ULONG   VaStart;
    ULONG   VaEnd;
    KG_MEM  Mem;
} KG_SECTION;

typedef struct _KG_DIAG {
    ULONG Result;
    ULONG Step;
    ULONG StepStatus;
    ULONG GpuId;
    ULONG ShaderLo;
    ULONG MfgStatusOn;
    ULONG MagicSource;          // 1 = GPR13, 2 = registry/default
    ULONG Magic;
    ULONG ShmemWord0;
    ULONG InitShm;              // 0 skipped (already set up by UEFI), 1 sent
    ULONG PowerOnRet;
    ULONG PowerOffRet;
    ULONG FwSize;
    ULONG FwSections;
    ULONG PtPages;
    ULONG McuBootUs;
    ULONG IfaceVersion;
    ULONG PingUs;
    ULONG GlbCfgUs;
    ULONG CsgStartUs;
    ULONG StreamUs;
    ULONG Target0;
    ULONG Target1;
    ULONG Target2;
    ULONG CsFault;
    ULONG CsFatal;
    ULONG MmuIrqRaw;
    ULONG As1FaultStatus;
    ULONG JobIrqs;              // ISR count during the run
    ULONG JobIrqLast;
    ULONG HighTest;             // 0 not run, 1 ok, 2 alias (address truncated), 3 no write, 4 no page pair, 5 fault
    ULONG HighPaLo;
    ULONG HighPaHi;
    ULONG HighWord;
    ULONG AliasWord;
    ULONG TerminateUs;
} KG_DIAG;

// GPU-VA -> PA shadow of small leaf PTE updates, used only to land monitored-fence writes
#define KG_SHADOW_N 64
typedef struct _KG_SHADOW {
    HANDLE   Process;
    ULONG64  VaPage;
    ULONG64  PaPage;
} KG_SHADOW;

typedef struct _KG_PROCESS {
    HANDLE   hDxgkProcess;
} KG_PROCESS, *PKG_PROCESS;

#define KG_TRACE_N 128

// ---- v0.7 runtime
#define KG_SLOTS            7
#define KG_CS_PER_SLOT      3          // PanVK: 0 vertex/tiler, 1 fragment, 2 compute (= panthor queues)
#define KG_PEND_N           1024
#define KG_ROOTS_N          128

typedef struct _KG_SLOT {
    BOOLEAN  Used;             // bound to (RootPa, GroupKey) (CSG may be started)
    BOOLEAN  Started;
    ULONG64  RootPa;
    ULONG    GroupKey;         // from the context private data (0 = none)
    PVOID    RootVa;
    ULONG64  Insert[KG_CS_PER_SLOT];    // ring insert offsets (bytes, monotonic)
    ULONG    LastFence[KG_CS_PER_SLOT]; // newest fence placed on each CS
    ULONG64  LastUse;
    PVOID    CgIn, CgOut;
    PVOID    CsIn[KG_CS_PER_SLOT], CsOut[KG_CS_PER_SLOT];
    KG_MEM   Ring[KG_CS_PER_SLOT];
    ULONG    Submitted, Faults, Fatal;
} KG_SLOT;

// v0.7.6: first TDR snapshot (registry TdrSnap)
#define KG_TDRSNAP_MAGIC    0x504E5354UL           // 'TSNP'
typedef struct _KG_TDRSNAP_CS {
    ULONG Insert, ExtractOut, InsertIn, LastFence, Sync, Pad[3];
    ULONG In[16];              // CS input words 0x00..0x3C
    ULONG Out[56];             // CS output words 0x00..0xDC
} KG_TDRSNAP_CS;
typedef struct _KG_TDRSNAP_SLOT {
    ULONG Used, Started, GroupKey, Submitted;
    ULONG CgIn[24];            // CSG input words 0x00..0x5C
    ULONG CgOut[16];           // CSG output words 0x00..0x3C
    KG_TDRSNAP_CS Cs[3];
} KG_TDRSNAP_SLOT;
typedef struct _KG_TDRSNAP {
    ULONG Magic, Version, Size, Which;   // Which: 1 ResetFromTimeout, 2 ResetEngine
    ULONG Resets, UptimeSec, LastSubmitted, LastCompleted;
    ULONG PendHead, PendTail, PreemptPending, PreemptFence;
    ULONG Pend[16][3];         // oldest 16 pending: fence, slot, cs
    ULONG Gpu[24];             // see KgTdrSnap
    ULONG As[8][4];            // AS0..7: status, faultstatus, faultaddr lo, hi
    ULONG GIn[16], GOut[16];
    KG_TDRSNAP_SLOT Slot[7];
} KG_TDRSNAP;

typedef struct _KG_PEND {
    ULONG Fence;
    ULONG Slot;                // KG_SLOT_NONE = CPU-only work
    ULONG Cs;                  // v0.7.8: 0x100 | CsMask for a multi-stream packet
    ULONG CsMask;              // v0.7.8: CSs whose fence word must reach Fence
} KG_PEND;

// Context private data (UMD -> KMD, CreateContextVirtual): which CS of the group, and the group.
#define KGCX_MAGIC          0x58434B47UL           // 'GKCX'
typedef struct _KGCX_PRIV {
    ULONG Magic;
    ULONG CsIndex;             // 0..2
    ULONG GroupKey;            // contexts with the same key (and root) share one CSG
    ULONG Reserved;
} KGCX_PRIV;
#define KGCX_CS_MULTI       0x80UL                 // v0.7.8: context takes multi-stream packets

// v0.7.8: DMA-buffer private data of a multi-stream packet (D3DKMT_SUBMITCOMMAND.pPrivateDriverData)
#define KGMS_MAGIC          0x534D474BUL           // 'KGMS'
#define KGMS_MAX            24
typedef struct _KGMS_ENTRY {
    ULONG   Cs;                // 0..2
    ULONG   Size;              // bytes, multiple of 8
    ULONG64 Va;                // stream GPU VA
} KGMS_ENTRY;
typedef struct _KGMS_PRIV {
    ULONG      Magic;
    ULONG      Count;          // 1..KGMS_MAX, executed per CS in list order
    KGMS_ENTRY E[KGMS_MAX];
} KGMS_PRIV;
C_ASSERT(sizeof(KGMS_PRIV) == 8 + 16 * KGMS_MAX);
#define KG_DMA_PRIV_SIZE    512
C_ASSERT(sizeof(KGMS_PRIV) <= KG_DMA_PRIV_SIZE);

typedef struct _KG_ROOT {
    ULONG64 Pa;
    PVOID   Va;
} KG_ROOT;

// Allocation private data (UMD -> KMD, CreateAllocation).  v0.7: one plain linear buffer per allocation.
#define KGAL_MAGIC          0x4C41474BUL           // 'KGAL'
#define KGAL_F_CPU_VISIBLE  0x1
#define KGAL_F_READ_ONLY    0x2                    // GPU read only (shader code, command buffers may be RO)
typedef struct _KGAL_PRIV {
    ULONG   Magic;
    ULONG   Flags;
    ULONG64 Size;
} KGAL_PRIV;

typedef struct _KG_ALLOC {
    ULONG   Magic;
    ULONG   Flags;
    ULONG64 Size;
} KG_ALLOC, *PKG_ALLOC;

// v0.7.5: the allocations one CreateAllocation call made, kept for the OpenAllocation (Flags.Create) that
// dxgkrnl issues right after it on the same thread (DxgkCbGetHandleData is refused for WDDM 2 drivers)
#define KG_PENDOPEN_N       8
#define KG_PENDOPEN_ALLOCS  32
typedef struct _KG_PENDOPEN {
    PKTHREAD Thread;           // NULL = free
    ULONG    Count;
    PKG_ALLOC K[KG_PENDOPEN_ALLOCS];
} KG_PENDOPEN;

// Escape code 2 (UMD -> KMD): GPU identification registers, captured when the runtime came up (raw
// Mali GPU_CONTROL values; the Windows PanVK layer turns them into drm_panthor_gpu_info / csif_info).
typedef struct _KG_ESC_GPUINFO {
    ULONG   Magic;             // KGES
    ULONG   Code;              // 2
    ULONG   Valid;             // 1 = captured (runtime came up at least once)
    ULONG   GpuId, GpuRevId, CsfId, L2Features, CoreFeatures, TilerFeatures, MemFeatures, MmuFeatures;
    ULONG   AsPresent, ThreadMaxThreads, ThreadMaxWorkgroupSize, ThreadMaxBarrierSize, ThreadFeatures;
    ULONG   TextureFeatures[4];
    ULONG   CoherencyFeatures;
    ULONG   GpuFeaturesLo, GpuFeaturesHi;
    ULONG   ShaderPresentLo, ShaderPresentHi, TilerPresentLo, TilerPresentHi, L2PresentLo, L2PresentHi;
    ULONG   CsgCount;          // firmware group_num
    ULONG   CsPerCsg;          // firmware stream_num of group 0
    ULONG   CsFeatures;        // stream 0 features (work regs, scoreboards)
    ULONG   SlotsUsable;       // KG_SLOTS
    ULONG   CsUsable;          // KG_CS_PER_SLOT
    ULONG   VaBits;
    ULONG64 TimestampFreq;     // CNTFRQ (the Mali timestamp is the system counter)
    ULONG64 Timestamp;         // GPU_TIMESTAMP now (0 when the runtime is down)
    ULONG64 KernelVaBase;      // 0xFF8000000000: dxgkrnl VA ends below it
} KG_ESC_GPUINFO;

// Escape (UMD/kmtest -> KMD): in = {Magic, Code}; out = KG_ESC_DIAG
#define KGES_MAGIC          0x5345474BUL           // 'KGES'
typedef struct _KG_ESC_DIAG {
    ULONG Magic;
    ULONG Code;                // 1 = diagnostics
    ULONG Version;
    ULONG Mode;
    ULONG Run;
    ULONG RunStep;
    ULONG RunFail;
    ULONG LastSubmitted;
    ULONG LastCompleted;
    ULONG PendDepth;
    ULONG SlotStarts;
    ULONG SlotFail;
    ULONG NoSlot;
    ULONG RootUnknown;
    ULONG RootInstalls;
    ULONG TlbFlushes;
    ULONG IrqJob;
    ULONG Completions;
    ULONG MmuFaults;
    ULONG FaultAs;
    ULONG FaultStatus;
    ULONG FaultAddrLo;
    ULONG FaultAddrHi;
    ULONG CsFault;
    ULONG CsFaultInfo;
    ULONG CsFatal;
    ULONG CsFatalInfo;
    ULONG RingFull;
    ULONG GpuSubmits;
    ULONG PteWrites;
    ULONG RootSetCount;
    ULONG LastRootLo;
    ULONG LastRootHi;
    ULONG LastRootSeg;
    ULONG SlotFence[KG_SLOTS];
    ULONG Allocs;
    ULONG VaBits;
    ULONG TilerOom;
    ULONG AllocCalls;          // v0.7.4
    ULONG AllocRefused;
    ULONG AllocWhy;
    ULONG OpenCalls;
    ULONG OpenFails;
    ULONG OpenWhy;
    ULONG DestroyAllocCalls;
    ULONG TraceN;
    ULONG ThreadBeats;
    ULONG ThreadWhere;
    ULONG UptimeSec;           // now (KeQueryInterruptTime - StartDevice)
} KG_ESC_DIAG;

// v0.7.4: Escape code 3 = the last KG_TRACE_N DDI calls, oldest first (entry = {ddi << 16 | arg, NTSTATUS})
typedef struct _KG_ESC_TRACE {
    ULONG Magic;
    ULONG Code;                // 3
    ULONG TraceN;              // calls traced since the adapter started
    ULONG Count;               // entries below
    ULONG Entry[KG_TRACE_N * 2];
} KG_ESC_TRACE;

typedef struct _KG_ADAPTER {
    PDEVICE_OBJECT      Pdo;
    DXGKRNL_INTERFACE   Dxgk;
    DXGK_START_INFO     StartInfo;
    BOOLEAN             Started;

    // resources from ACPI \_SB.GPU0
    ULONG               ResMask;               // bit0 Mali, bit1 GPUEB page, bit2 mbox, bit3 RPC, bit4 IRQ
    ULONG               IrqVector;

    // mappings (self-test thread only)
    volatile UCHAR     *Mali;
    volatile UCHAR     *Gpueb;
    volatile UCHAR     *Mbox;
    volatile UCHAR     *Rpc;
    volatile UCHAR     *Shmem;
    volatile UCHAR     *SysFdvfs;              // v0.8.0: SYSRAM page with GPUEB's wake-up level (may be NULL)
    volatile UCHAR     *SysTherm;              // v0.8.0: SYSRAM page with GPUEB's thermal words, read only (may be NULL)

    // ISR side
    volatile LONG       GpuPowered;            // MMIO in the ISR only while 1
    volatile LONG       IsrCount;
    volatile LONG       IsrJob;
    volatile LONG       IsrLastJob;
    volatile LONG       IsrStorm;

    // fences (changed only inside DxgkCbSynchronizeExecution)
    ULONG               LastSubmitted;
    ULONG               LastCompleted;
    volatile LONG       Submits;
    volatile LONG       PagingSubmits;
    volatile LONG       Preempts;
    volatile LONG       Resets;
    volatile LONG       PagingBuilds;
    volatile LONG       Dpcs;
    volatile LONG       Contexts;
    volatile LONG       Processes;
    ULONG64             StartTime;                  // KeQueryInterruptTime at StartDevice (100 ns)
    volatile LONG       VirtSubmits;
    volatile LONG       MultiSubmits;               // v0.7.8: multi-stream packets put on the GPU
    volatile LONG       MultiRefused;               // v0.7.8: multi packets with bad private data (no GPU work)
    volatile LONG       FenceSignals;
    volatile LONG       FenceSignalMiss;
    volatile LONG       PteUpdates;
    volatile LONG       QaiUnknown;
    ULONG               QaiLastUnknown;
    volatile LONG       PerfQueries;               // QAI 24/25/26 answered (not traced)
    volatile LONG       TraceN;                     // DDI call trace (v0.5): first KG_TRACE_N calls
    ULONG               Trace[KG_TRACE_N * 2];
    ULONG               TraceR[KG_TRACE_N * 2];     // v0.7.4: ring with the last KG_TRACE_N calls
    volatile LONG       AllocCalls;                 // v0.7.4: CreateAllocation / OpenAllocation diagnostics
    volatile LONG       AllocRefused;
    ULONG               AllocWhy;                   // 1 args, 2 private data, 3 no memory
    volatile LONG       OpenCalls;
    volatile LONG       OpenFails;
    ULONG               OpenWhy;                    // 1 args, 2 nothing pending (v0.7.4: GetHandleData NULL), 3 not KGAL, 4 not a create open, 5 count mismatch
    volatile LONG       DestroyAllocCalls;
    volatile LONG       ThreadBeats;                // v0.7.4: worker thread loop passes (v0.8.0: 1 s each)
    volatile LONG       ThreadWhere;                // v0.7.4: 10 wait, 11 prep, 12 lock, 13 stop, 14 up, 15 diag
    KSPIN_LOCK          PendLock;                   // v0.7.5: CreateAllocation -> OpenAllocation(Create)
    KG_PENDOPEN         PendOpen[KG_PENDOPEN_N];
    ULONG               PendOpenNext;
    KSPIN_LOCK          ShadowLock;
    KG_SHADOW           Shadow[KG_SHADOW_N];
    ULONG               ShadowNext;
    volatile LONG       SyncFails;
    BOOLEAN             IrqUsable;

    // self-test thread
    PKTHREAD            Thread;
    KEVENT              StopEvent;
    volatile LONG       ThreadDone;

    // firmware / GPU memory (self-test thread only)
    KG_SECTION          Sec[FW_MAX_SECTIONS];
    ULONG               SecCount;
    KG_MEM              PtPool;
    ULONG               PtUsed;
    ULONG64             PtRoot0;               // PA
    ULONG64             PtRoot1;               // PA
    KG_MEM              Ring;
    KG_MEM              Tgt;
    KG_MEM              Iface;
    KG_MEM              Susp;
    KG_MEM              High;
    KG_MEM              Alias;
    BOOLEAN             HighReady;
    ULONG               Magic;

    // v0.7 runtime (Mode 2).  RunLock (PASSIVE) serialises slot binding, TLB flushes and start/stop;
    // the pending queue and fence state change only inside DxgkCbSynchronizeExecution or the ISR.
    FAST_MUTEX          RunLock;
    KEVENT              WorkEvent;            // thread: restart / power requests
    volatile LONG       RunRestart;           // TDR or D0: restart the runtime
    volatile LONG       RunPowerDown;         // D3 requested
    BOOLEAN             Run;                  // runtime up (CSGs may be bound)
    BOOLEAN             RunPowered;
    ULONG               RunStep, RunFail, RunPowerRet, RunPowerOffRet;
    PULONG              Gi;
    PVOID               GIn, GOut;
    KG_MEM              KPt[3];
    KG_MEM              RunSync;
    KG_MEM              RunIface;
    KG_MEM              RunSusp;
    KG_SLOT             Slot[KG_SLOTS];
    ULONG64             SlotClock;
    KG_PEND             Pend[KG_PEND_N];
    ULONG               PendHead, PendTail;
    BOOLEAN             PreemptPending;
    BOOLEAN             RunNotified;
    ULONG               PreemptFence;
    KSPIN_LOCK          RootLock;
    KG_ROOT             Roots[KG_ROOTS_N];
    ULONG               RootNext;
    KTIMER              PollTimer;
    KDPC                PollDpc;
    BOOLEAN             PollArmed;
    ULONG               VaBits;               // 47 (default) or 48 (Parameters\VaBits48 = 1)
    ULONG               ApertureCoherent;     // Parameters\ApertureCoherent (default 0)
    ULONG               CacheWant;            // v0.9.1: Parameters\GpuCache (KGC_*)
    ULONG               CacheUse;             // what the running runtime uses
    ULONG               CacheFail;            // RunFail of a start that only worked without caches (0 = none)
    volatile LONG       NcPtes;               // page-table entries written as uncached for the user-mode driver
    volatile LONG       RunSlotStarts, RunSlotFail, RunNoSlot, RunRootUnknown, RunRootInstalls, RunTlbFlushes;
    volatile LONG       RunIrqJob, RunCompletions, RunMmuFaults, RunRingFull, RunGpuSubmits, PteWrites;
    volatile LONG       RootSets, Allocs, RunStarts, RunTilerOom, RunCleanFails;
    ULONG               RunFaultAs, RunFaultStatus, RunFaultAddrLo, RunFaultAddrHi;
    ULONG               RunCsFault, RunCsFaultInfo, RunCsFatal, RunCsFatalInfo;
    ULONG64             LastRootPa;
    ULONG               LastRootSeg;
    KG_ESC_GPUINFO      GpuInfo;              // captured by KgRunStart
    ULONG               Phase;                // v0.7.1 breadcrumb (KgPhase)
    PUCHAR              RunFw;                // v0.7.2: firmware file, read once at PASSIVE (KgRunPrep)
    ULONG               RunFwSize;
    BOOLEAN             RunShmemIsRam;        // v0.7.2: KgRangeIsRam(PA_SHMEM) result from KgRunPrep
    ULONG               KRegAddr;             // first kernel CS register (124 for 128 work registers)
    KG_TDRSNAP          Snap;                 // v0.7.6: first TDR since boot
    volatile LONG       SnapCount;

    // v0.8.0 GPU frequency control: changed only with RunLock held
    BOOLEAN             FreqParamsRead;
    BOOLEAN             FreqFoundValid;
    BOOLEAN             FreqDead;             // GPUEB stopped answering: never ask again in this run
    ULONG               FreqControl;          // Parameters\GpuFreqControl
    ULONG               FreqUser;             // level set by the user (KGF_NONE = the driver chooses)
    ULONG               FreqNumG, FreqNumS;   // number of levels (0 = not usable)
    ULONG               FreqWant, FreqCur;    // wanted / last requested (Cur > Want while cooling down)
    ULONG               FreqStatus;           // KGF_* of the last change
    ULONG               FreqMaxKHz;           // stack frequency of level 0
    ULONG               FreqFirst;            // level found on the very first start (registry), KGF_NONE = none yet
    ULONG               FreqHot;              // levels taken off because of heat
    ULONG               FreqIdleTicks, FreqLastSubmits;
    KEVENT              FreqEvent;            // work arrived on an idle GPU: raise the clock now
    ULONG               FreqCommits, FreqCommitErrors, FreqLastRet, FreqCoolSteps;
    LONG                FreqMaxTemp;
    ULONG               FreqFoundCyc, FreqAfterCyc, FreqTrip, FreqTripLevel;
    KG_FREQ_LIVE        FreqFound;
    KG_FREQ_LIVE        FreqLive;             // refreshed once a second and by Escape 4
    // GPU busy time (work queued on the GPU), QPC ticks; changed only at DIRQL like the pending queue
    ULONG64             BusySince, BusyTotal;

    KG_DIAG             D;
    ULONG               Mode;
    ULONG               GuardTripsAtStart;
} KG_ADAPTER, *PKG_ADAPTER;

typedef struct _KG_DEVICE {
    PKG_ADAPTER Adapter;
    HANDLE      hRtDevice;
} KG_DEVICE, *PKG_DEVICE;

typedef struct _KG_CONTEXT {
    PKG_DEVICE  Device;
    UINT        NodeOrdinal;
    ULONG64     RootPa;        // v0.7: SetRootPageTable (0 = none yet)
    BOOLEAN     System;        // the paging (system) context
    ULONG       CsIndex;       // v0.7: KGCX private data (default 0)
    ULONG       GroupKey;
    BOOLEAN     Multi;         // v0.7.8: KGCX_CS_MULTI
} KG_CONTEXT, *PKG_CONTEXT;

typedef struct _KG_SYNC {
    PKG_ADAPTER A;
    ULONG       Kind;          // 0 barrier (the only kind left in v0.7)
} KG_SYNC;

// Private data handed to a future user-mode driver (DXGKQAITYPE_UMDRIVERPRIVATE).
typedef struct _KG_UMD_INFO {
    ULONG Magic;               // 'KLGP'
    ULONG Version;
    ULONG GpuId;
    ULONG ShaderPresentLo;
    ULONG SelfTestResult;
    ULONG RunState;            // v0.7: 1 = Mode 2 runtime up (GPU work executes)
    ULONG VaBits;              // v0.7: GPU VA bits dxgkrnl manages (47)
    ULONG Flags;               // v0.7: bit0 KGAL allocations accepted, bit1 Escape diagnostics
} KG_UMD_INFO;

typedef NTSTATUS (NTAPI *PFN_IO_GET_DRIVER_DIRECTORY)(PDRIVER_OBJECT, ULONG, ULONG, PHANDLE);

// QAI 24/25/26 outputs (newer than the 16299 headers).  Layout from the WDK d3dkmdt.h member lists, which
// declares them under #pragma pack(1); sizes 0x2C / 0x35 / 0x1C are what dxgkrnl passes.
#pragma pack(push, 1)
typedef struct _KG_NODE_PERFDATA {
    ULONGLONG Frequency;                // Hz
    ULONGLONG MaxFrequency;
    ULONGLONG MaxFrequencyOC;
    ULONG     Voltage;                  // mV
    ULONG     VoltageMax;
    ULONG     VoltageMaxOC;
    ULONGLONG MaxTransitionLatency;
} KG_NODE_PERFDATA;

typedef struct _KG_ADAPTER_PERFDATA {
    ULONGLONG MemoryFrequency;          // Hz
    ULONGLONG MaxMemoryFrequency;
    ULONGLONG MaxMemoryFrequencyOC;
    ULONGLONG MemoryBandwidth;          // bytes transferred
    ULONGLONG PCIEBandwidth;
    ULONG     FanRPM;
    ULONG     Power;                    // tenths of a percent
    ULONG     Temperature;              // tenths of a degree C
    UCHAR     PowerStateOverride;       // 1 = the GPU is powered on
} KG_ADAPTER_PERFDATA;

typedef struct _KG_ADAPTER_PERFDATACAPS {
    ULONGLONG MaxMemoryBandwidth;
    ULONGLONG MaxPCIEBandwidth;
    ULONG     MaxFanRPM;
    ULONG     TemperatureMax;
    ULONG     TemperatureWarning;
} KG_ADAPTER_PERFDATACAPS;
#pragma pack(pop)

C_ASSERT(sizeof(KG_NODE_PERFDATA) == 0x2C);
C_ASSERT(sizeof(KG_ADAPTER_PERFDATA) == 0x35);
C_ASSERT(sizeof(KG_ADAPTER_PERFDATACAPS) == 0x1C);

// ---------------------------------------------------------------- globals
static UNICODE_STRING   gRegPath;                   // ...\Services\KlimtGpu
static WCHAR            gRegPathBuf[256];
static PDRIVER_OBJECT   gDriverObject;
static ULONG            gApertureCoherent;          // v0.7: aperture segment CacheCoherent (default 0)

// ---------------------------------------------------------------- small helpers
#define KG_ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))

static __forceinline ULONG Rd(volatile UCHAR *Base, ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Off));
}

static __forceinline VOID Wr(volatile UCHAR *Base, ULONG Off, ULONG Val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Off), Val);
}

#define MR(off)        Rd(A->Mali, (off))
#define MW(off, v)     Wr(A->Mali, (off), (v))

static __forceinline ULONG M32(PVOID Base, ULONG Off)
{
    return *(volatile ULONG *)((PUCHAR)Base + Off);
}

static __forceinline VOID M32W(PVOID Base, ULONG Off, ULONG Val)
{
    *(volatile ULONG *)((PUCHAR)Base + Off) = Val;
}

static __forceinline VOID M64W(PVOID Base, ULONG Off, ULONG64 Val)
{
    *(volatile ULONG64 *)((PUCHAR)Base + Off) = Val;
}

static VOID KgSleepMs(ULONG Ms)
{
    LARGE_INTEGER T;

    T.QuadPart = -(LONGLONG)Ms * 10000;
    KeDelayExecutionThread(KernelMode, FALSE, &T);
}

static BOOLEAN KgStopRequested(PKG_ADAPTER A)
{
    return (KeReadStateEvent(&A->StopEvent) != 0);
}

// Poll (Base+Off & Mask) == Want for up to TimeoutUs (10 us steps). Returns waited us or 0xFFFFFFFF.
static ULONG KgPoll(volatile UCHAR *Base, ULONG Off, ULONG Mask, ULONG Want, ULONG TimeoutUs)
{
    ULONG t;

    for (t = 0; t <= TimeoutUs; t += 10) {
        if ((Rd(Base, Off) & Mask) == Want) {
            return t;
        }
        KeStallExecutionProcessor(10);
    }
    return 0xFFFFFFFF;
}

// ---------------------------------------------------------------- registry (PASSIVE only)
static NTSTATUS KgOpenParams(PHANDLE Key)
{
    OBJECT_ATTRIBUTES Oa;
    UNICODE_STRING    Path;
    WCHAR             Buf[300];
    NTSTATUS          St;
    ULONG             Disp;

    if (gRegPath.Length == 0 || gRegPath.Length > sizeof(Buf) - 40) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(Buf, sizeof(Buf));
    RtlCopyMemory(Buf, gRegPath.Buffer, gRegPath.Length);
    RtlCopyMemory((PUCHAR)Buf + gRegPath.Length, L"\\Parameters", sizeof(L"\\Parameters"));
    RtlInitUnicodeString(&Path, Buf);
    InitializeObjectAttributes(&Oa, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    St = ZwCreateKey(Key, KEY_READ | KEY_WRITE, &Oa, 0, NULL, REG_OPTION_NON_VOLATILE, &Disp);
    return St;
}

static VOID KgRegSet(HANDLE Key, PCWSTR Name, ULONG Val)
{
    UNICODE_STRING N;

    RtlInitUnicodeString(&N, Name);
    (VOID)ZwSetValueKey(Key, &N, 0, REG_DWORD, &Val, sizeof(Val));
}

// v0.5 DDI trace: callable at any IRQL (non-paged adapter object, one interlocked op)
enum {
    KT_START = 1, KT_QAI, KT_STOP, KT_CREATEDEVICE, KT_CREATECONTEXT, KT_CREATEPROCESS, KT_DESTROYPROCESS,
    KT_NODEMETA, KT_CALIBRATE, KT_ROOTSIZE, KT_SETROOT, KT_PAGING, KT_SUBMIT, KT_SUBMITVIRT, KT_CREATEALLOC,
    KT_DESCRIBEALLOC, KT_STDALLOC, KT_ESCAPE, KT_CHILDREL, KT_CHILDSTATUS, KT_DEVDESC, KT_POWER,
    KT_STABLEPOWER, KT_CONTROLINT, KT_GETSCANLINE, KT_SETSRCADDR, KT_ISSUPPORTEDVIDPN, KT_RECOMMENDVIDPN,
    KT_ENUMCOFUNC, KT_SRCVISIBILITY, KT_COMMITVIDPN, KT_UPDATEPATH, KT_MONITORMODES, KT_VIDPNHWCAPS,
    KT_POINTERPOS, KT_POINTERSHAPE, KT_SYSDISPENABLE, KT_SYSDISPWRITE, KT_RELEASEPOST, KT_PREEMPT,
    KT_RESETTIMEOUT, KT_DESTROYDEVICE,
    KT_OPENALLOC, KT_CLOSEALLOC, KT_DESTROYALLOC, KT_DESTROYCONTEXT, KT_RENDER, KT_PRESENT, KT_PATCH   // v0.7.4
};

static VOID KgTrace(PKG_ADAPTER A, ULONG Ddi, ULONG Arg, NTSTATUS St)
{
    LONG N;

    if (A == NULL) {
        return;
    }
    N = InterlockedIncrement(&A->TraceN) - 1;
    if (N >= 0 && N < KG_TRACE_N) {
        A->Trace[N * 2]     = (Ddi << 16) | (Arg & 0xFFFF);
        A->Trace[N * 2 + 1] = (ULONG)St;
    }
    if (N >= 0) {                                    // v0.7.4: ring of the last KG_TRACE_N calls
        ULONG R = (ULONG)N % KG_TRACE_N;

        A->TraceR[R * 2]     = (Ddi << 16) | (Arg & 0xFFFF);
        A->TraceR[R * 2 + 1] = (ULONG)St;
    }
}

// v0.7.4: copies the ring in call order (oldest first); returns the number of entries copied
static ULONG KgTraceRecent(PKG_ADAPTER A, ULONG *Out)
{
    LONG  N = A->TraceN;
    ULONG Cnt, First, i;

    if (N <= 0) {
        return 0;
    }
    Cnt   = ((ULONG)N > KG_TRACE_N) ? KG_TRACE_N : (ULONG)N;
    First = (ULONG)N - Cnt;
    for (i = 0; i < Cnt; i++) {
        ULONG R = (First + i) % KG_TRACE_N;

        Out[i * 2]     = A->TraceR[R * 2];
        Out[i * 2 + 1] = A->TraceR[R * 2 + 1];
    }
    return Cnt;
}

static VOID KgWriteTrace(PKG_ADAPTER A, HANDLE Key)     // PASSIVE_LEVEL
{
    UNICODE_STRING N;
    LONG           Cnt = A->TraceN;

    if (Cnt > KG_TRACE_N) {
        Cnt = KG_TRACE_N;
    }
    KgRegSet(Key, L"DdiTraceCount", (ULONG)A->TraceN);
    if (Cnt > 0) {
        RtlInitUnicodeString(&N, L"DdiTrace");
        (VOID)ZwSetValueKey(Key, &N, 0, REG_BINARY, A->Trace, (ULONG)Cnt * 2 * sizeof(ULONG));
    }
    {
        ULONG *Tmp = (ULONG *)ExAllocatePool2(POOL_FLAG_NON_PAGED, KG_TRACE_N * 2 * sizeof(ULONG), KG_TAG);

        if (Tmp != NULL) {
            ULONG R = KgTraceRecent(A, Tmp);

            if (R > 0) {
                RtlInitUnicodeString(&N, L"DdiTraceRecent");
                (VOID)ZwSetValueKey(Key, &N, 0, REG_BINARY, Tmp, R * 2 * sizeof(ULONG));
            }
            ExFreePoolWithTag(Tmp, KG_TAG);
        }
    }
}

static ULONG KgRegGet(HANDLE Key, PCWSTR Name, ULONG Default)
{
    UNICODE_STRING N;
    UCHAR          Buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buf;
    ULONG          Len;
    ULONG          V;

    RtlInitUnicodeString(&N, Name);
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &N, KeyValuePartialInformation, Info, sizeof(Buf), &Len))) {
        return Default;
    }
    if (Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG)) {
        return Default;
    }
    RtlCopyMemory(&V, Info->Data, sizeof(V));
    return V;
}

static VOID KgRegSetQ(HANDLE Key, PCWSTR Name, ULONG64 Val)
{
    UNICODE_STRING N;

    RtlInitUnicodeString(&N, Name);
    (VOID)ZwSetValueKey(Key, &N, 0, REG_QWORD, &Val, sizeof(Val));
}

// REG_QWORD or an 8-byte REG_BINARY (ShutdownTime is stored as REG_BINARY)
static ULONG64 KgRegGetQ(HANDLE Key, PCWSTR Name, ULONG64 Default)
{
    UNICODE_STRING N;
    UCHAR          Buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buf;
    ULONG          Len;
    ULONG64        V;

    RtlInitUnicodeString(&N, Name);
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &N, KeyValuePartialInformation, Info, sizeof(Buf), &Len))) {
        return Default;
    }
    if ((Info->Type != REG_QWORD && Info->Type != REG_BINARY) || Info->DataLength != sizeof(ULONG64)) {
        return Default;
    }
    RtlCopyMemory(&V, Info->Data, sizeof(V));
    return V;
}

// v0.7.1: FILETIME of the last clean shutdown/restart (written by Windows itself; 0 = unknown)
static ULONG64 KgLastCleanShutdown(VOID)
{
    OBJECT_ATTRIBUTES Oa;
    UNICODE_STRING    Path;
    HANDLE            Key;
    ULONG64           T = 0;

    RtlInitUnicodeString(&Path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Windows");
    InitializeObjectAttributes(&Oa, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&Key, KEY_READ, &Oa))) {
        T = KgRegGetQ(Key, L"ShutdownTime", 0);
        ZwClose(Key);
    }
    return T;
}

// v0.7.1: copy the previous start's diagnostics to Prev* before this start overwrites them
static VOID KgSnapshotPrev(HANDLE Key)
{
    static const PCWSTR Names[] = {
        L"Phase", L"UptimeSec", L"ModeUsed", L"Result", L"Step", L"StepStatus", L"RunActive", L"RunStep",
        L"RunFail", L"RunStarts", L"RunGpuSubmits", L"RunCompletions", L"RunIrqJob", L"RunMmuFaults",
        L"RunFaultStatus", L"RunCsFault", L"RunCsFatal", L"RunTilerOom", L"RunRingFull", L"TdrResets",
        L"JobIrqs", L"IsrCount", L"IsrStorm", L"McuBootUs", L"Target2", L"Submits", L"VirtSubmits",
    };
    WCHAR  Buf[48];
    SIZE_T i, n;

    for (i = 0; i < sizeof(Names) / sizeof(Names[0]); i++) {
        RtlCopyMemory(Buf, L"Prev", 4 * sizeof(WCHAR));
        for (n = 0; Names[i][n] != 0 && n < 40; n++) {
            Buf[4 + n] = Names[i][n];
        }
        Buf[4 + n] = 0;
        KgRegSet(Key, Buf, KgRegGet(Key, Names[i], 0));
    }
}

// v0.7.1: phase breadcrumb, flushed (PASSIVE only, never under RunLock).
// 1 thread up, 2 self-test running, 3 self-test done, 4 runtime starting, 5 runtime up, 6 runtime failed,
// 7 self-test failed (no runtime), 8 adapter only (Mode 0), 9 stopped cleanly
static VOID KgPhase(PKG_ADAPTER A, ULONG Phase)
{
    HANDLE Key;

    A->Phase = Phase;
    if (NT_SUCCESS(KgOpenParams(&Key))) {
        KgRegSet(Key, L"Phase", Phase);
        KgRegSet(Key, L"UptimeSec", (ULONG)((KeQueryInterruptTime() - A->StartTime) / 10000000ULL));
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);
    }
}

// Sets Services\KlimtGpu\Start (the service key itself, not Parameters)
static VOID KgSetServiceStart(ULONG Start)
{
    OBJECT_ATTRIBUTES Oa;
    HANDLE            Key;

    if (gRegPath.Length == 0) {
        return;
    }
    InitializeObjectAttributes(&Oa, &gRegPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&Key, KEY_READ | KEY_WRITE, &Oa))) {
        KgRegSet(Key, L"Start", Start);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);
    }
}

// v0.8.0: GPU frequency values (plain copies of 32-bit words, no lock needed for a log)
static VOID KgFreqWriteDiag(PKG_ADAPTER A, HANDLE Key)
{
    const KG_FREQ_LIVE *F = &A->FreqFound, *L = &A->FreqLive;

    KgRegSet(Key, L"FreqControl", A->FreqControl);
    KgRegSet(Key, L"FreqStatus", A->FreqStatus);
    KgRegSet(Key, L"FreqAuto", (A->FreqUser == KGF_NONE) ? 1 : 0);
    KgRegSet(Key, L"FreqWant", A->FreqWant);
    KgRegSet(Key, L"FreqCur", A->FreqCur);
    KgRegSet(Key, L"FreqLevels", A->FreqNumS);
    KgRegSet(Key, L"FreqMaxKHz", A->FreqMaxKHz);
    KgRegSet(Key, L"FreqCommits", A->FreqCommits);
    KgRegSet(Key, L"FreqCommitErrors", A->FreqCommitErrors);
    KgRegSet(Key, L"FreqLastRet", A->FreqLastRet);
    KgRegSet(Key, L"FreqCoolSteps", A->FreqCoolSteps);
    KgRegSet(Key, L"FreqHot", A->FreqHot);
    KgRegSet(Key, L"FreqIdle", (A->FreqIdleTicks >= KG_IDLE_TICKS) ? 1 : 0);
    KgRegSet(Key, L"FreqMaxTempC", (ULONG)A->FreqMaxTemp);
    KgRegSet(Key, L"FreqThermTrip", A->FreqTrip);
    KgRegSet(Key, L"FreqThermLevel", A->FreqTripLevel);
    if (A->FreqFoundValid) {
        KgRegSet(Key, L"FreqFoundWord", F->WakeWord);
        KgRegSet(Key, L"FreqFoundLevel", F->OppStack);
        KgRegSet(Key, L"FreqFoundSetKHz", F->SetStackKHz);
        KgRegSet(Key, L"FreqFoundOutKHz", F->OutStackKHz);
        KgRegSet(Key, L"FreqFoundOutGpuKHz", F->OutGpuKHz);
        KgRegSet(Key, L"FreqFoundVolt", F->VStack);
        KgRegSet(Key, L"FreqFoundTempC", (ULONG)F->TempC);
        KgRegSet(Key, L"FreqFoundActive", F->ActiveCount);
        KgRegSet(Key, L"FreqFoundState", F->DvfsState);
        KgRegSet(Key, L"FreqFoundCycKHz", A->FreqFoundCyc);
        KgRegSet(Key, L"FreqAfterCycKHz", A->FreqAfterCyc);
        if (F->ActiveCount != 0 && F->DvfsState == 0 && KgRegGet(Key, L"FreqFirstValid", 0) == 0) {
            // kept for good: what the GPU ran at before any v0.8.0 change
            KgRegSet(Key, L"FreqFirstWord", F->WakeWord);
            KgRegSet(Key, L"FreqFirstLevel", F->OppStack);
            KgRegSet(Key, L"FreqFirstOutKHz", F->OutStackKHz);
            KgRegSet(Key, L"FreqFirstValid", 1);
        }
    }
    KgRegSet(Key, L"FreqLevel", L->OppStack);
    KgRegSet(Key, L"FreqSetKHz", L->SetStackKHz);
    KgRegSet(Key, L"FreqOutKHz", L->OutStackKHz);
    KgRegSet(Key, L"FreqOutGpuKHz", L->OutGpuKHz);
    KgRegSet(Key, L"FreqVolt", L->VStack);
    KgRegSet(Key, L"FreqTempC", (ULONG)L->TempC);
    KgRegSet(Key, L"FreqActive", L->ActiveCount);
    KgRegSet(Key, L"FreqState", L->DvfsState);
    KgRegSet(Key, L"FreqCeiling", L->Ceiling);
    KgRegSet(Key, L"FreqCeilingBy", L->CeilingBy);
    KgRegSet(Key, L"FreqWakeWord", L->WakeWord);
}

static VOID KgWriteDiag(PKG_ADAPTER A, BOOLEAN Flush)
{
    HANDLE  Key;
    KG_DIAG *D = &A->D;

    if (!NT_SUCCESS(KgOpenParams(&Key))) {
        return;
    }
    KgRegSet(Key, L"Version", KG_VERSION);
    KgRegSet(Key, L"ModeUsed", A->Mode);
    KgRegSet(Key, L"ResMask", A->ResMask);
    KgRegSet(Key, L"Result", D->Result);
    KgRegSet(Key, L"Step", D->Step);
    KgRegSet(Key, L"StepStatus", D->StepStatus);
    KgRegSet(Key, L"GpuId", D->GpuId);
    KgRegSet(Key, L"ShaderPresent", D->ShaderLo);
    KgRegSet(Key, L"MfgStatusOn", D->MfgStatusOn);
    KgRegSet(Key, L"MagicSource", D->MagicSource);
    KgRegSet(Key, L"Magic", D->Magic);
    KgRegSet(Key, L"ShmemWord0", D->ShmemWord0);
    KgRegSet(Key, L"InitShm", D->InitShm);
    KgRegSet(Key, L"PowerOnRet", D->PowerOnRet);
    KgRegSet(Key, L"PowerOffRet", D->PowerOffRet);
    KgRegSet(Key, L"FwSize", D->FwSize);
    KgRegSet(Key, L"FwSections", D->FwSections);
    KgRegSet(Key, L"PtPages", D->PtPages);
    KgRegSet(Key, L"McuBootUs", D->McuBootUs);
    KgRegSet(Key, L"IfaceVersion", D->IfaceVersion);
    KgRegSet(Key, L"PingUs", D->PingUs);
    KgRegSet(Key, L"GlbCfgUs", D->GlbCfgUs);
    KgRegSet(Key, L"CsgStartUs", D->CsgStartUs);
    KgRegSet(Key, L"StreamUs", D->StreamUs);
    KgRegSet(Key, L"Target0", D->Target0);
    KgRegSet(Key, L"Target1", D->Target1);
    KgRegSet(Key, L"Target2", D->Target2);
    KgRegSet(Key, L"CsFault", D->CsFault);
    KgRegSet(Key, L"CsFatal", D->CsFatal);
    KgRegSet(Key, L"MmuIrqRaw", D->MmuIrqRaw);
    KgRegSet(Key, L"As1FaultStatus", D->As1FaultStatus);
    KgRegSet(Key, L"JobIrqs", D->JobIrqs);
    KgRegSet(Key, L"JobIrqLast", D->JobIrqLast);
    KgRegSet(Key, L"HighTest", D->HighTest);
    KgRegSet(Key, L"HighPaLo", D->HighPaLo);
    KgRegSet(Key, L"HighPaHi", D->HighPaHi);
    KgRegSet(Key, L"HighWord", D->HighWord);
    KgRegSet(Key, L"AliasWord", D->AliasWord);
    KgRegSet(Key, L"TerminateUs", D->TerminateUs);
    KgRegSet(Key, L"IsrCount", (ULONG)A->IsrCount);
    KgRegSet(Key, L"IsrStorm", (ULONG)A->IsrStorm);
    KgRegSet(Key, L"Submits", (ULONG)A->Submits);
    KgRegSet(Key, L"PagingSubmits", (ULONG)A->PagingSubmits);
    KgRegSet(Key, L"Preempts", (ULONG)A->Preempts);
    KgRegSet(Key, L"TdrResets", (ULONG)A->Resets);
    KgRegSet(Key, L"PagingBuilds", (ULONG)A->PagingBuilds);
    KgRegSet(Key, L"Dpcs", (ULONG)A->Dpcs);
    KgRegSet(Key, L"Contexts", (ULONG)A->Contexts);
    KgRegSet(Key, L"SyncFails", (ULONG)A->SyncFails);
    KgRegSet(Key, L"Processes", (ULONG)A->Processes);
    KgRegSet(Key, L"VirtSubmits", (ULONG)A->VirtSubmits);
    KgRegSet(Key, L"MultiSubmits", (ULONG)A->MultiSubmits);
    KgRegSet(Key, L"MultiRefused", (ULONG)A->MultiRefused);
    KgRegSet(Key, L"FenceSignals", (ULONG)A->FenceSignals);
    KgRegSet(Key, L"FenceSignalMiss", (ULONG)A->FenceSignalMiss);
    KgRegSet(Key, L"PteUpdates", (ULONG)A->PteUpdates);
    KgRegSet(Key, L"QaiUnknown", (ULONG)A->QaiUnknown);
    KgRegSet(Key, L"QaiLastUnknown", A->QaiLastUnknown);
    KgRegSet(Key, L"PerfQueries", (ULONG)A->PerfQueries);
    KgRegSet(Key, L"IrqUsable", A->IrqUsable ? 1 : 0);
    KgRegSet(Key, L"LastFence", A->LastCompleted);
    KgRegSet(Key, L"LastSubmitted", A->LastSubmitted);
    KgRegSet(Key, L"RunActive", A->Run ? 1 : 0);
    KgRegSet(Key, L"RunStep", A->RunStep);
    KgRegSet(Key, L"RunFail", A->RunFail);
    KgRegSet(Key, L"RunStarts", (ULONG)A->RunStarts);
    KgRegSet(Key, L"RunPowerRet", A->RunPowerRet);
    KgRegSet(Key, L"RunSlotStarts", (ULONG)A->RunSlotStarts);
    KgRegSet(Key, L"RunSlotFail", (ULONG)A->RunSlotFail);
    KgRegSet(Key, L"RunNoSlot", (ULONG)A->RunNoSlot);
    KgRegSet(Key, L"RunRootUnknown", (ULONG)A->RunRootUnknown);
    KgRegSet(Key, L"RunRootInstalls", (ULONG)A->RunRootInstalls);
    KgRegSet(Key, L"RunTlbFlushes", (ULONG)A->RunTlbFlushes);
    KgRegSet(Key, L"RunIrqJob", (ULONG)A->RunIrqJob);
    KgRegSet(Key, L"RunCompletions", (ULONG)A->RunCompletions);
    KgRegSet(Key, L"RunGpuSubmits", (ULONG)A->RunGpuSubmits);
    KgRegSet(Key, L"RunRingFull", (ULONG)A->RunRingFull);
    KgRegSet(Key, L"RunMmuFaults", (ULONG)A->RunMmuFaults);
    KgRegSet(Key, L"RunTilerOom", (ULONG)A->RunTilerOom);
    KgRegSet(Key, L"GpuCacheUsed", A->CacheUse);
    KgRegSet(Key, L"GpuCacheFail", A->CacheFail);
    KgRegSet(Key, L"NcPtes", (ULONG)A->NcPtes);
    KgRegSet(Key, L"RunCleanFails", (ULONG)A->RunCleanFails);
    KgRegSet(Key, L"RunFaultAs", A->RunFaultAs);
    KgRegSet(Key, L"RunFaultStatus", A->RunFaultStatus);
    KgRegSet(Key, L"RunFaultAddrLo", A->RunFaultAddrLo);
    KgRegSet(Key, L"RunFaultAddrHi", A->RunFaultAddrHi);
    KgRegSet(Key, L"RunCsFault", A->RunCsFault);
    KgRegSet(Key, L"RunCsFaultInfo", A->RunCsFaultInfo);
    KgRegSet(Key, L"RunCsFatal", A->RunCsFatal);
    KgRegSet(Key, L"RunCsFatalInfo", A->RunCsFatalInfo);
    KgFreqWriteDiag(A, Key);
    KgRegSet(Key, L"PteWrites", (ULONG)A->PteWrites);
    KgRegSet(Key, L"RootSets", (ULONG)A->RootSets);
    KgRegSet(Key, L"LastRootLo", (ULONG)(A->LastRootPa & 0xFFFFFFFF));
    KgRegSet(Key, L"LastRootHi", (ULONG)(A->LastRootPa >> 32));
    KgRegSet(Key, L"LastRootSeg", A->LastRootSeg);
    KgRegSet(Key, L"Allocs", (ULONG)A->Allocs);
    KgRegSet(Key, L"VaBits", A->VaBits);
    KgRegSet(Key, L"Phase", A->Phase);
    if (A->Started) {
        KgRegSet(Key, L"UptimeSec", (ULONG)((KeQueryInterruptTime() - A->StartTime) / 10000000ULL));
    }
    // v0.7.1: hardware identification, kept across boots (only written when read from the GPU)
    if (D->GpuId != 0) {
        KgRegSet(Key, L"HwGpuId", D->GpuId);
        KgRegSet(Key, L"HwShaderPresentLo", D->ShaderLo);
        KgRegSet(Key, L"HwIfaceVersion", D->IfaceVersion);
        KgRegSet(Key, L"HwFwSize", D->FwSize);
    }
    if (A->GpuInfo.Valid) {
        KG_ESC_GPUINFO *G = &A->GpuInfo;
        KgRegSet(Key, L"HwGpuId", G->GpuId);
        KgRegSet(Key, L"HwGpuRevId", G->GpuRevId);
        KgRegSet(Key, L"HwCsfId", G->CsfId);
        KgRegSet(Key, L"HwL2Features", G->L2Features);
        KgRegSet(Key, L"HwCoreFeatures", G->CoreFeatures);
        KgRegSet(Key, L"HwTilerFeatures", G->TilerFeatures);
        KgRegSet(Key, L"HwMemFeatures", G->MemFeatures);
        KgRegSet(Key, L"HwMmuFeatures", G->MmuFeatures);
        KgRegSet(Key, L"HwAsPresent", G->AsPresent);
        KgRegSet(Key, L"HwThreadMaxThreads", G->ThreadMaxThreads);
        KgRegSet(Key, L"HwThreadMaxWorkgroup", G->ThreadMaxWorkgroupSize);
        KgRegSet(Key, L"HwThreadFeatures", G->ThreadFeatures);
        KgRegSet(Key, L"HwTextureFeatures0", G->TextureFeatures[0]);
        KgRegSet(Key, L"HwCoherencyFeatures", G->CoherencyFeatures);
        KgRegSet(Key, L"HwGpuFeaturesLo", G->GpuFeaturesLo);
        KgRegSet(Key, L"HwShaderPresentLo", G->ShaderPresentLo);
        KgRegSet(Key, L"HwShaderPresentHi", G->ShaderPresentHi);
        KgRegSet(Key, L"HwTilerPresentLo", G->TilerPresentLo);
        KgRegSet(Key, L"HwL2PresentLo", G->L2PresentLo);
        KgRegSet(Key, L"HwCsgCount", G->CsgCount);
        KgRegSet(Key, L"HwCsPerCsg", G->CsPerCsg);
        KgRegSet(Key, L"HwCsFeatures", G->CsFeatures);
        KgRegSetQ(Key, L"HwTimestampFreq", G->TimestampFreq);
    }
    KgWriteTrace(A, Key);
    KgRegSet(Key, L"TdrSnapCount", (ULONG)A->SnapCount);
    if (A->Snap.Magic == KG_TDRSNAP_MAGIC) {
        UNICODE_STRING SnapName;
        RtlInitUnicodeString(&SnapName, L"TdrSnap");
        (VOID)ZwSetValueKey(Key, &SnapName, 0, REG_BINARY, &A->Snap, sizeof(A->Snap));
    }
    if (Flush) {
        (VOID)ZwFlushKey(Key);
    }
    ZwClose(Key);
}

static VOID KgStep(PKG_ADAPTER A, ULONG Step)
{
    A->D.Step = Step;
}

// ---------------------------------------------------------------- memory (PASSIVE only)
// Physically contiguous, write-combined (= normal non-cacheable on ARM64: the GPU is not coherent and
// its MMU uses non-cacheable attributes), below Highest.
static BOOLEAN KgAlloc(KG_MEM *M, SIZE_T Size, ULONG64 Lowest, ULONG64 Highest)
{
    PHYSICAL_ADDRESS Lo, Hi, Bd;

    RtlZeroMemory(M, sizeof(*M));
    Lo.QuadPart = (LONGLONG)Lowest;
    Hi.QuadPart = (LONGLONG)Highest;
    Bd.QuadPart = 0;
    M->Va = MmAllocateContiguousMemorySpecifyCache(Size, Lo, Hi, Bd, MmWriteCombined);
    if (M->Va == NULL) {
        return FALSE;
    }
    M->Size = Size;
    M->Pa   = MmGetPhysicalAddress(M->Va);
    RtlZeroMemory(M->Va, Size);
    return TRUE;
}

static VOID KgFree(KG_MEM *M)
{
    if (M->Va != NULL) {
        MmFreeContiguousMemorySpecifyCache(M->Va, M->Size, MmWriteCombined);
    }
    RtlZeroMemory(M, sizeof(*M));
}

static VOID KgFreeGpuMemory(PKG_ADAPTER A)
{
    ULONG i;

    for (i = 0; i < A->SecCount; i++) {
        KgFree(&A->Sec[i].Mem);
    }
    A->SecCount = 0;
    KgFree(&A->PtPool);
    A->PtUsed  = 0;
    A->PtRoot0 = 0;
    A->PtRoot1 = 0;
    KgFree(&A->Ring);
    KgFree(&A->Tgt);
    KgFree(&A->Iface);
    KgFree(&A->Susp);
    KgFree(&A->High);
    KgFree(&A->Alias);
    A->HighReady = FALSE;
}

// ---------------------------------------------------------------- Mali page tables (AArch64 4 KB, 4 levels)
static ULONG64 KgPtNew(PKG_ADAPTER A)
{
    ULONG64 Pa;

    if (A->PtUsed >= PT_POOL_PAGES) {
        return 0;
    }
    Pa = (ULONG64)A->PtPool.Pa.QuadPart + (ULONG64)A->PtUsed * PAGE_SIZE;
    RtlZeroMemory((PUCHAR)A->PtPool.Va + (SIZE_T)A->PtUsed * PAGE_SIZE, PAGE_SIZE);
    A->PtUsed++;
    return Pa;
}

static ULONG64 *KgPtVa(PKG_ADAPTER A, ULONG64 Pa)
{
    ULONG64 Base = (ULONG64)A->PtPool.Pa.QuadPart;

    if (Pa < Base || Pa >= Base + (ULONG64)PT_POOL_PAGES * PAGE_SIZE) {
        return NULL;
    }
    return (ULONG64 *)((PUCHAR)A->PtPool.Va + (SIZE_T)(Pa - Base));
}

// SecFlags: bit1 = writable, bit2 = executable, bits 4:3 = 1 cached (firmware section flag layout).  Every
// other cache mode is non-cacheable here: mode 3 (cached, IO-coherent) needs a coherent bus.  The self-test
// runs with all attribute indexes non-cacheable, so the index does not matter there.
static BOOLEAN KgPtMap(PKG_ADAPTER A, ULONG64 RootPa, ULONG64 Va, ULONG64 Pa, ULONG SecFlags)
{
    ULONG64 *T;
    ULONG64  N, Pte;
    ULONG    Lvl, Idx;

    T = KgPtVa(A, RootPa);
    if (T == NULL) {
        return FALSE;
    }
    for (Lvl = 0; Lvl < 3; Lvl++) {
        Idx = (ULONG)((Va >> (39 - 9 * Lvl)) & 0x1FF);
        if ((T[Idx] & 3) == 0) {
            N = KgPtNew(A);
            if (N == 0) {
                return FALSE;
            }
            T[Idx] = N | 3;
        }
        T = KgPtVa(A, T[Idx] & 0x0000FFFFFFFFF000ULL);
        if (T == NULL) {
            return FALSE;
        }
    }
    Idx = (ULONG)((Va >> 12) & 0x1FF);
    Pte = (Pa & 0x0000FFFFFFFFF000ULL) | 3 | (1ULL << 6) | (3ULL << 8) | (1ULL << 10);
    if (((SecFlags >> 3) & 3) != 1 || (SecFlags & BITN(30)) != 0) {
        Pte |= PTE_NC;                               // v0.9.1
    }
    if ((SecFlags & BITN(1)) == 0) {
        Pte |= (1ULL << 7);                          // read only
    }
    if ((SecFlags & BITN(2)) == 0) {
        Pte |= (3ULL << 53);                         // not executable
    }
    T[Idx] = Pte;
    return TRUE;
}

static PVOID KgSecCpu(PKG_ADAPTER A, ULONG Va)
{
    ULONG i;

    for (i = 0; i < A->SecCount; i++) {
        if (Va >= A->Sec[i].VaStart && Va < A->Sec[i].VaEnd) {
            return (PUCHAR)A->Sec[i].Mem.Va + (Va - A->Sec[i].VaStart);
        }
    }
    return NULL;
}

// ---------------------------------------------------------------- firmware file
static NTSTATUS KgReadFirmware(PUCHAR *Buf, ULONG *Size)
{
    static const WCHAR         FileName[] = L"klimtgpu_csffw.bin";
    static const WCHAR         Fallback[] = L"\\SystemRoot\\System32\\drivers\\klimtgpu_csffw.bin";
    UNICODE_STRING             Name, RoutineName;
    OBJECT_ATTRIBUTES          Oa;
    IO_STATUS_BLOCK            Io;
    HANDLE                     Dir = NULL, File = NULL;
    FILE_STANDARD_INFORMATION  Info;
    PFN_IO_GET_DRIVER_DIRECTORY GetDir;
    NTSTATUS                   St;
    PUCHAR                     P;
    LARGE_INTEGER              Off;

    *Buf  = NULL;
    *Size = 0;

    RtlInitUnicodeString(&RoutineName, L"IoGetDriverDirectory");
    GetDir = (PFN_IO_GET_DRIVER_DIRECTORY)(ULONG_PTR)MmGetSystemRoutineAddress(&RoutineName);
    St = STATUS_NOT_FOUND;
    if (GetDir != NULL && gDriverObject != NULL) {
        St = GetDir(gDriverObject, 0 /* DriverDirectoryImage */, 0, &Dir);
        if (NT_SUCCESS(St)) {
            RtlInitUnicodeString(&Name, FileName);
            InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, Dir, NULL);
            St = ZwOpenFile(&File, GENERIC_READ | SYNCHRONIZE, &Oa, &Io, FILE_SHARE_READ,
                            FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
            ZwClose(Dir);
        }
    }
    if (!NT_SUCCESS(St)) {
        RtlInitUnicodeString(&Name, Fallback);
        InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        St = ZwOpenFile(&File, GENERIC_READ | SYNCHRONIZE, &Oa, &Io, FILE_SHARE_READ,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
        if (!NT_SUCCESS(St)) {
            return St;
        }
    }

    St = ZwQueryInformationFile(File, &Io, &Info, sizeof(Info), FileStandardInformation);
    if (!NT_SUCCESS(St)) {
        ZwClose(File);
        return St;
    }
    if (Info.EndOfFile.QuadPart < 1024 || Info.EndOfFile.QuadPart > (LONGLONG)FW_MAX_SIZE) {
        ZwClose(File);
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    P = (PUCHAR)ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)Info.EndOfFile.QuadPart, KG_TAG);
    if (P == NULL) {
        ZwClose(File);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Off.QuadPart = 0;
    St = ZwReadFile(File, NULL, NULL, NULL, &Io, P, (ULONG)Info.EndOfFile.QuadPart, &Off, NULL);
    ZwClose(File);
    if (!NT_SUCCESS(St) || Io.Information != (ULONG_PTR)Info.EndOfFile.QuadPart) {
        ExFreePoolWithTag(P, KG_TAG);
        return NT_SUCCESS(St) ? STATUS_END_OF_FILE : St;
    }
    *Buf  = P;
    *Size = (ULONG)Info.EndOfFile.QuadPart;
    return STATUS_SUCCESS;
}

// Parse the CSF image, allocate + fill every non-protected section, build the AS0 tables.
static BOOLEAN KgPrepareFirmware(PKG_ADAPTER A, PUCHAR Fw, ULONG FwSize)
{
    ULONG Off, Hdr, Type, Sz, HdrSize, Va;
    ULONG W0, W1, W2, W3, W4;
    KG_SECTION *S;

    if (FwSize < 24 || *(ULONG UNALIGNED *)Fw != FW_MAGIC) {
        return FALSE;
    }
    HdrSize = *(ULONG UNALIGNED *)(Fw + 16);
    if (HdrSize > FwSize || HdrSize < 24) {
        return FALSE;
    }
    if (!KgAlloc(&A->PtPool, (SIZE_T)PT_POOL_PAGES * PAGE_SIZE, 0, 0xFFFFFFFFULL)) {
        return FALSE;
    }
    A->PtUsed  = 0;
    A->PtRoot0 = KgPtNew(A);

    for (Off = 20; Off + 4 <= HdrSize; Off += Sz) {
        Hdr  = *(ULONG UNALIGNED *)(Fw + Off);
        Type = Hdr & 0xFF;
        Sz   = (Hdr >> 8) & 0xFF;
        if (Sz < 4 || Off + Sz > HdrSize) {
            return FALSE;
        }
        if (Type != 0) {
            continue;                               // config / trace / metadata entries
        }
        if (Sz < 24 || A->SecCount >= FW_MAX_SECTIONS) {
            return FALSE;
        }
        W0 = *(ULONG UNALIGNED *)(Fw + Off + 4);
        W1 = *(ULONG UNALIGNED *)(Fw + Off + 8);
        W2 = *(ULONG UNALIGNED *)(Fw + Off + 12);
        W3 = *(ULONG UNALIGNED *)(Fw + Off + 16);
        W4 = *(ULONG UNALIGNED *)(Fw + Off + 20);
        if ((W0 & BITN(5)) != 0) {
            continue;                               // protected section: not loaded
        }
        if ((W1 & 0xFFF) || (W2 & 0xFFF) || W2 <= W1 || W4 < W3 || W4 > FwSize || (W4 - W3) > (W2 - W1) ||
            (W2 - W1) > FW_MAX_SIZE) {
            return FALSE;
        }
        S = &A->Sec[A->SecCount];
        S->Flags   = W0;
        S->VaStart = W1;
        S->VaEnd   = W2;
        if (!KgAlloc(&S->Mem, (SIZE_T)(W2 - W1), 0, 0xFFFFFFFFULL)) {
            return FALSE;
        }
        A->SecCount++;
        RtlCopyMemory(S->Mem.Va, Fw + W3, W4 - W3);
        for (Va = W1; Va < W2; Va += PAGE_SIZE) {
            if (!KgPtMap(A, A->PtRoot0, Va, (ULONG64)S->Mem.Pa.QuadPart + (Va - W1), W0)) {
                return FALSE;
            }
        }
    }
    A->D.FwSections = A->SecCount;
    return (A->SecCount > 0 && KgSecCpu(A, SHARED_VA) != NULL);
}

// Ring buffer, target pages, queue interface, suspend buffer; extra AS0 mappings; AS1 tables.
static BOOLEAN KgPrepareG4(PKG_ADAPTER A)
{
    ULONG   i, Try;
    KG_MEM  Cand[8];
    ULONG64 HighPa, LowPa;

    if (!KgAlloc(&A->Ring, PAGE_SIZE, 0, 0xFFFFFFFFULL) || !KgAlloc(&A->Tgt, PAGE_SIZE, 0, 0xFFFFFFFFULL) ||
        !KgAlloc(&A->Iface, 2 * PAGE_SIZE, 0, 0xFFFFFFFFULL) ||
        !KgAlloc(&A->Susp, (SIZE_T)G4_SUSP_PAGES * PAGE_SIZE, 0, 0xFFFFFFFFULL)) {
        return FALSE;
    }
    for (i = 0; i < PAGE_SIZE / 4; i++) {
        M32W(A->Tgt.Va, i * 4, G4_FILL);
    }
    if (!KgPtMap(A, A->PtRoot0, G4_IFACE_VA, (ULONG64)A->Iface.Pa.QuadPart, BITN(1)) ||
        !KgPtMap(A, A->PtRoot0, G4_IFACE_VA + PAGE_SIZE, (ULONG64)A->Iface.Pa.QuadPart + PAGE_SIZE, BITN(1))) {
        return FALSE;
    }
    for (i = 0; i < G4_SUSP_PAGES; i++) {
        if (!KgPtMap(A, A->PtRoot0, G4_SUSP_VA + (ULONG64)i * PAGE_SIZE,
                     (ULONG64)A->Susp.Pa.QuadPart + (ULONG64)i * PAGE_SIZE, BITN(1))) {
            return FALSE;
        }
    }
    A->PtRoot1 = KgPtNew(A);
    if (A->PtRoot1 == 0 ||
        !KgPtMap(A, A->PtRoot1, G4_RING_VA, (ULONG64)A->Ring.Pa.QuadPart, BITN(1)) ||
        !KgPtMap(A, A->PtRoot1, G4_TGT_VA, (ULONG64)A->Tgt.Pa.QuadPart, BITN(1))) {
        return FALSE;
    }

    // High page test: a page H in [6 GB, 8 GB) whose 32-bit alias L = H - 4 GB (in [2 GB, 4 GB), RAM on
    // klimt) is ours as well.  A GPU that drops address bit 32 writes into our own page L; any truncation
    // at bit 33 or above leaves H unchanged.  (v0.1..v0.5 used [4 GB, 16 GB): there a 33-bit truncation
    // could have hit a page that is not ours, and its top-down candidates aliased below RAM.)
    RtlZeroMemory(Cand, sizeof(Cand));
    A->HighReady = FALSE;
    for (Try = 0; Try < KG_ARRAYSIZE(Cand) && !A->HighReady; Try++) {
        if (!KgAlloc(&Cand[Try], PAGE_SIZE, 0x180000000ULL, 0x1FFFFFFFFULL)) {
            break;
        }
        HighPa = (ULONG64)Cand[Try].Pa.QuadPart;
        LowPa  = HighPa & 0xFFFFFFFFULL;
        if (KgAlloc(&A->Alias, PAGE_SIZE, LowPa, LowPa + PAGE_SIZE - 1)) {
            if ((ULONG64)A->Alias.Pa.QuadPart == LowPa) {
                A->High        = Cand[Try];
                RtlZeroMemory(&Cand[Try], sizeof(Cand[Try]));
                A->HighReady   = TRUE;
            } else {
                KgFree(&A->Alias);
            }
        }
    }
    for (Try = 0; Try < KG_ARRAYSIZE(Cand); Try++) {
        KgFree(&Cand[Try]);
    }
    if (A->HighReady) {
        for (i = 0; i < PAGE_SIZE / 4; i++) {
            M32W(A->High.Va, i * 4, G4_HIGH_FILL);
            M32W(A->Alias.Va, i * 4, G4_LOW_FILL);
        }
        A->D.HighPaLo = (ULONG)(A->High.Pa.QuadPart & 0xFFFFFFFF);
        A->D.HighPaHi = (ULONG)((ULONG64)A->High.Pa.QuadPart >> 32);
        if (!KgPtMap(A, A->PtRoot1, G4_HIGH_VA, (ULONG64)A->High.Pa.QuadPart, BITN(1))) {
            return FALSE;
        }
    } else {
        A->D.HighTest = 4;
    }
    A->D.PtPages = A->PtUsed;
    return TRUE;
}

// ---------------------------------------------------------------- GPUEB gpufreq IPI (polling, PASSIVE)
static BOOLEAN KgIpi(PKG_ADAPTER A, ULONG *Msg, ULONG *Reply)
{
    ULONG Bit = BITN(GPUFREQ_PIN), i, t;

    if (KgPoll(A->Mbox, MBOX_SEND_STA, Bit, 0, 500000) == 0xFFFFFFFF) {
        return FALSE;
    }
    if ((Rd(A->Mbox, MBOX_RECV_STA) & Bit) != 0) {
        Wr(A->Mbox, MBOX_CLR, Bit);                  // stale reply
    }
    Msg[0] = A->Magic;
    for (i = 0; i < GPUFREQ_WORDS; i++) {
        Wr(A->Gpueb, MBOX_SLOT(GPUFREQ_SEND_SLOT + i), Msg[i]);
    }
    Wr(A->Mbox, MBOX_SET, Bit);
    t = KgPoll(A->Mbox, MBOX_RECV_STA, Bit, Bit, 500000);
    if (t == 0xFFFFFFFF) {
        return FALSE;
    }
    for (i = 0; i < GPUFREQ_WORDS; i++) {
        Reply[i] = Rd(A->Gpueb, MBOX_SLOT(GPUFREQ_RECV_SLOT + i));
    }
    Wr(A->Mbox, MBOX_CLR, Bit);
    return TRUE;
}

static ULONG KgPowerControl(PKG_ADAPTER A, ULONG On)
{
    ULONG Msg[GPUFREQ_WORDS], Reply[GPUFREQ_WORDS];

    RtlZeroMemory(Msg, sizeof(Msg));
    RtlZeroMemory(Reply, sizeof(Reply));
    Msg[1] = CMD_POWER_CONTROL;
    Msg[4] = On;
    if (!KgIpi(A, Msg, Reply)) {
        return 0x80000000;
    }
    return Reply[4];
}

// Reply word 4 of DUAL_COMMIT: 0 = ok (also when GPUEB ignored it because the GPU was asleep!), negative =
// refused, KG_IPI_FAILED = no answer.  GPUEB programs PLL and voltage itself.
static ULONG KgGpufreqCommit(PKG_ADAPTER A, ULONG GpuLevel, ULONG StackLevel)
{
    ULONG Msg[GPUFREQ_WORDS], Reply[GPUFREQ_WORDS];

    RtlZeroMemory(Msg, sizeof(Msg));
    RtlZeroMemory(Reply, sizeof(Reply));
    Msg[1] = CMD_DUAL_COMMIT;
    Msg[4] = GpuLevel;
    Msg[5] = StackLevel;
    if (!KgIpi(A, Msg, Reply)) {
        return KG_IPI_FAILED;
    }
    return Reply[4];
}

// kHz of one level (0 = unknown).  Reads GPUEB's table, changes nothing.
static ULONG KgGpufreqAsk(PKG_ADAPTER A, ULONG Domain, ULONG Level)
{
    ULONG Msg[GPUFREQ_WORDS], Reply[GPUFREQ_WORDS];

    RtlZeroMemory(Msg, sizeof(Msg));
    RtlZeroMemory(Reply, sizeof(Reply));
    Msg[1] = CMD_FREQ_BY_LEVEL;
    Msg[2] = Domain;
    Msg[4] = Level;
    if (!KgIpi(A, Msg, Reply)) {
        A->FreqDead = TRUE;
        return 0;
    }
    return Reply[4];
}

// ================================================================ v0.8.0: GPU frequency control
// [KGFREQ-BEGIN]  (this part is also compiled on a PC and run against a model of GPUEB)
// How GPUEB, the GPU's power controller, behaves on klimt:
//   * After POWER_CONTROL(1) the GPU is still asleep: clock parked at 26 MHz, DvfsState bit 5 set.  In that
//     state DUAL_COMMIT answers 0 = "ok" and changes nothing, so the answer alone proves nothing.
//   * Switching the GPU's L2 on makes GPUEB wake the GPU, and GPUEB then commits the level it finds in the
//     SYSRAM word SYS_WAKE_LEVEL (Android's governor keeps that word up to date; nobody did in Windows).
//   * This driver keeps the L2 on while the runtime is up, so the GPU stays awake and commits work; GPUEB
//     refreshes the real output frequency and the temperature in its status area all the time.  Because it
//     stays awake, the driver itself goes down to the slowest level when there is no GPU work.
static VOID KgFreqRead(PKG_ADAPTER A, KG_FREQ_LIVE *L)
{
    L->OppGpu      = Rd(A->Shmem, SS_LEVEL_GPU);
    L->OppStack    = Rd(A->Shmem, SS_LEVEL_STACK);
    L->SetGpuKHz   = Rd(A->Shmem, SS_SET_GPU);
    L->SetStackKHz = Rd(A->Shmem, SS_SET_STACK);
    L->OutGpuKHz   = Rd(A->Shmem, SS_OUT_GPU);
    L->OutStackKHz = Rd(A->Shmem, SS_OUT_STACK);
    L->VGpu        = Rd(A->Shmem, SS_VOLT_GPU);
    L->VStack      = Rd(A->Shmem, SS_VOLT_STACK);
    L->PwrGpuMw    = Rd(A->Shmem, SS_POWER_GPU);
    L->PwrStackMw  = Rd(A->Shmem, SS_POWER_STACK);
    L->TempC       = (LONG)Rd(A->Shmem, SS_TEMP_C);
    L->PowerCount  = Rd(A->Shmem, SS_POWER_COUNT);
    L->ActiveCount = Rd(A->Shmem, SS_ACTIVE_COUNT);
    L->DvfsState   = Rd(A->Shmem, SS_DVFS_STATE);
    L->Ceiling     = Rd(A->Shmem, SS_CEILING);
    L->Floor       = Rd(A->Shmem, SS_FLOOR);
    L->CeilingBy   = Rd(A->Shmem, SS_CEILING_BY);
    L->WakeWord    = (A->SysFdvfs != NULL) ? Rd(A->SysFdvfs, SYS_WAKE_LEVEL) : KGF_NONE;
}

static BOOLEAN KgTempOk(LONG T)
{
    return (T > -40 && T < 150) ? TRUE : FALSE;
}

static BOOLEAN KgFreqAwake(const KG_FREQ_LIVE *L)
{
    return ((LONG)L->ActiveCount > 0 && L->DvfsState == 0) ? TRUE : FALSE;
}

// GPUEB publishes the real output a little later than the level: wait until both agree (at most about 0.1 s).
static VOID KgFreqSettle(PKG_ADAPTER A, KG_FREQ_LIVE *L)
{
    ULONG i, D;

    for (i = 0; i < 8; i++) {
        KgSleepMs(10);
        KgFreqRead(A, L);
        D = (L->OutStackKHz > L->SetStackKHz) ? L->OutStackKHz - L->SetStackKHz : L->SetStackKHz - L->OutStackKHz;
        if (!KgFreqAwake(L) || D <= L->SetStackKHz / 10) {
            break;
        }
    }
}

// Counts GPU clock cycles against the performance counter for a few ms.  An idle GPU may gate its clock,
// so this can read low when nothing runs; it can never read high.  RunLock held, GPU powered.
static ULONG KgFreqCycles(PKG_ADAPTER A)
{
    LARGE_INTEGER F, T0, T1;
    ULONG64       C[2];
    ULONG         i, Hi, Lo;

    MW(G_COMMAND, G_CMD_CYCLES_ON);
    KgSleepMs(1);
    T0.QuadPart = 0;
    T1.QuadPart = 0;
    for (i = 0; i < 2; i++) {
        do {
            Hi = MR(G_CYCLE_COUNT + 4);
            Lo = MR(G_CYCLE_COUNT);
        } while (Hi != MR(G_CYCLE_COUNT + 4));
        C[i] = ((ULONG64)Hi << 32) | Lo;
        if (i == 0) {
            T0 = KeQueryPerformanceCounter(&F);
            KgSleepMs(5);
        } else {
            T1 = KeQueryPerformanceCounter(&F);
        }
    }
    MW(G_COMMAND, G_CMD_CYCLES_OFF);
    if (T1.QuadPart <= T0.QuadPart || C[1] <= C[0] || F.QuadPart <= 0) {
        return 0;
    }
    return (ULONG)((C[1] - C[0]) * (ULONG64)F.QuadPart / (ULONG64)(T1.QuadPart - T0.QuadPart) / 1000);
}

// Uses one level from now on and checks that it really is in use.  RunLock held, GPU powered.
static ULONG KgFreqApply(PKG_ADAPTER A, ULONG Level)
{
    ULONG Gl, Sl, Ret;

    if (A->FreqControl == 0) {
        return KGF_OFF;
    }
    if (A->FreqNumG == 0 || A->FreqNumS == 0) {
        return KGF_BAD_ARG;
    }
    if (A->FreqDead) {
        return KGF_NO_ANSWER;
    }
    Sl = (Level < A->FreqNumS) ? Level : A->FreqNumS - 1;
    Gl = (Level < A->FreqNumG) ? Level : A->FreqNumG - 1;
    if (A->SysFdvfs != NULL) {
        Wr(A->SysFdvfs, SYS_WAKE_LEVEL, (Gl << 8) | Sl);  // the level of any later wake-up
    }
    Ret = KgGpufreqCommit(A, Gl, Sl);
    A->FreqCommits++;
    A->FreqLastRet = Ret;
    if (Ret == KG_IPI_FAILED) {
        A->FreqCommitErrors++;
        A->FreqDead = TRUE;
        return KGF_NO_ANSWER;
    }
    if (Ret != 0) {
        A->FreqCommitErrors++;
        return KGF_REFUSED;
    }
    A->FreqCur = Sl;
    return (Rd(A->Shmem, SS_LEVEL_STACK) == Sl) ? KGF_OK : KGF_NOT_REACHED;   // GPUEB's own limit, or asleep
}

// Level the driver uses when the user did not choose one.  Never slower than the phone ran before this
// version: that is the level found on the very first start (FreqFirst, kept in the registry) - not the one
// found today, because the SYSRAM word survives a restart and would only show our own last level.
static ULONG KgFreqAutoLevel(PKG_ADAPTER A)
{
    ULONG L = KgTempOk(A->FreqLive.TempC) ? KG_LEVEL_AUTO : KG_LEVEL_NO_TEMP;

    if (A->FreqFirst != KGF_NONE && A->FreqFirst < L) {
        L = A->FreqFirst;
    }
    return L;
}

// Level to use right now: the slowest one while the GPU has nothing to do, else the wanted one plus the
// levels taken off because of heat.
static ULONG KgFreqTarget(PKG_ADAPTER A)
{
    ULONG T = A->FreqWant + A->FreqHot;

    if (A->FreqIdleTicks >= KG_IDLE_TICKS || T >= A->FreqNumS) {
        T = A->FreqNumS - 1;
    }
    return T;
}

// Called once per runtime start, right after the L2 came up (= GPUEB has woken the GPU), before the MCU
// starts.  Nothing here can fail the start.
static VOID KgFreqBringUp(PKG_ADAPTER A)
{
    KG_FREQ_LIVE *L = &A->FreqLive;
    ULONG         t;

    A->FreqDead = FALSE;
    A->FreqNumG = Rd(A->Shmem, SS_NUM_GPU);
    A->FreqNumS = Rd(A->Shmem, SS_NUM_STACK);
    if (A->FreqNumG == 0 || A->FreqNumG > 255 || A->FreqNumS == 0 || A->FreqNumS > 255) {
        A->FreqNumG = 0;                                  // not the status area we know: only watch
        A->FreqNumS = 0;
    }
    for (t = 0; t < 50; t++) {
        KgFreqRead(A, L);
        if (KgFreqAwake(L)) {
            break;
        }
        KgSleepMs(1);
    }
    KgFreqSettle(A, L);
    if (A->SysTherm != NULL) {
        A->FreqTrip      = Rd(A->SysTherm, SYS_THERM_TRIP);
        A->FreqTripLevel = Rd(A->SysTherm, SYS_THERM_LEVEL);
    }
    if (!A->FreqFoundValid) {
        A->FreqFound      = *L;                           // what the GPU ran at without this code
        A->FreqFoundCyc   = KgFreqCycles(A);
        A->FreqFoundValid = TRUE;
        if (A->FreqFirst == KGF_NONE && KgFreqAwake(L)) {
            A->FreqFirst = L->OppStack;
        }
    }
    if (A->FreqNumS != 0) {
        A->FreqMaxKHz = KgGpufreqAsk(A, DOMAIN_STACK, 0);
    }
    A->FreqCur       = L->OppStack;
    A->FreqHot       = 0;
    A->FreqIdleTicks = 0;
    A->FreqWant      = (A->FreqUser != KGF_NONE) ? A->FreqUser : KgFreqAutoLevel(A);
    if (A->FreqNumS != 0 && A->FreqWant >= A->FreqNumS) {
        A->FreqWant = A->FreqNumS - 1;
    }
    if (KgFreqAwake(L)) {
        A->FreqStatus = KgFreqApply(A, A->FreqWant);
    } else {
        A->FreqStatus = KGF_NOT_REACHED;                  // still asleep: a commit would be ignored
    }
    KgFreqSettle(A, L);
    A->FreqAfterCyc = KgFreqCycles(A);
}

// From the worker thread (PASSIVE_LEVEL): once a second, and at once when work arrives on an idle GPU.
static VOID KgFreqTick(PKG_ADAPTER A)
{
    KG_FREQ_LIVE *L = &A->FreqLive;
    ULONG         New, Submits, Max;

    if (A->Mode < 2) {
        return;
    }
    ExAcquireFastMutex(&A->RunLock);
    if (A->Run && A->Shmem != NULL) {
        KgFreqRead(A, L);
        if (KgTempOk(L->TempC)) {
            if (L->TempC > A->FreqMaxTemp) {
                A->FreqMaxTemp = L->TempC;
            }
            if (A->FreqUser == KGF_NONE) {
                A->FreqWant = KgFreqAutoLevel(A);         // the first readings may come later than the start
            }
            Max = (A->FreqNumS > A->FreqWant) ? A->FreqNumS - 1 - A->FreqWant : 0;    // down to the slowest level
            if (L->TempC >= KG_TEMP_HOT) {
                A->FreqHot += (L->TempC >= KG_TEMP_CRITICAL) ? 8 : (L->TempC >= KG_TEMP_VERY_HOT) ? 3 : 1;
                A->FreqCoolSteps++;
            } else if (L->TempC <= KG_TEMP_COOL && A->FreqHot != 0) {
                A->FreqHot--;
            }
            if (L->TempC < KG_TEMP_VERY_HOT) {            // below 98 C heat alone never goes under level 40
                ULONG Lim = (KG_LEVEL_HEAT > A->FreqWant) ? KG_LEVEL_HEAT - A->FreqWant : 0;

                Max = (Max < Lim) ? Max : Lim;
            }
            if (A->FreqHot > Max) {
                A->FreqHot = Max;
            }
        }
        Submits = (ULONG)A->RunGpuSubmits;
        if (Submits != A->FreqLastSubmits || A->PendHead != A->PendTail) {
            A->FreqIdleTicks = 0;
        } else if (A->FreqIdleTicks < KG_IDLE_TICKS) {
            A->FreqIdleTicks++;
        }
        A->FreqLastSubmits = Submits;
        if (A->FreqControl != 0 && A->FreqNumS != 0 && !A->FreqDead && KgFreqAwake(L)) {
            New = KgFreqTarget(A);
            if (New != A->FreqCur) {
                A->FreqStatus = KgFreqApply(A, New);
                KgFreqRead(A, L);
            }
        }
    }
    ExReleaseFastMutex(&A->RunLock);
}

// Escape code 4 (PASSIVE_LEVEL).  F is dxgkrnl's kernel copy of the caller's buffer.
static VOID KgFreqEscape(PKG_ADAPTER A, KG_ESC_FREQ *F)
{
    ULONG Op = F->Op, Arg = F->Arg;

    RtlZeroMemory(F, sizeof(*F));
    F->Magic   = KGES_MAGIC;
    F->Code    = KGF_CODE;
    F->Op      = Op;
    F->Arg     = Arg;
    F->Version = KG_VERSION;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        F->Status = KGF_BUSY;
        return;
    }
    ExAcquireFastMutex(&A->RunLock);
    F->Run = A->Run ? 1 : 0;
    if (!A->Run || A->Shmem == NULL) {
        F->Status = KGF_DOWN;
    } else {
        switch (Op) {
        case KGF_OP_READ:
            F->AskGpuKHz   = KGF_CACHE_VALID | A->CacheUse;     // v0.9.1, see klimtgpu_freq
            F->AskStackKHz = (ULONG)A->RunTilerOom;
            break;
        case KGF_OP_SET:
        case KGF_OP_AUTO:
            KgFreqRead(A, &A->FreqLive);
            if (A->FreqControl == 0) {
                F->Status = KGF_OFF;
            } else if (Op == KGF_OP_SET && Arg >= A->FreqNumS) {
                F->Status = KGF_BAD_ARG;
            } else {
                A->FreqUser      = (Op == KGF_OP_SET) ? Arg : KGF_NONE;
                A->FreqWant      = (Op == KGF_OP_SET) ? Arg : KgFreqAutoLevel(A);
                A->FreqIdleTicks = 0;                     // show it at once, also on an idle GPU
                F->Status        = KgFreqAwake(&A->FreqLive) ? KgFreqApply(A, KgFreqTarget(A)) : KGF_NOT_REACHED;
                A->FreqStatus    = F->Status;
            }
            break;
        case KGF_OP_ASK:
            if (Arg >= A->FreqNumS || Arg >= A->FreqNumG) {
                F->Status = KGF_BAD_ARG;
            } else if (A->FreqDead) {
                F->Status = KGF_NO_ANSWER;
            } else {
                F->AskGpuKHz   = KgGpufreqAsk(A, DOMAIN_GPU, Arg);
                F->AskStackKHz = A->FreqDead ? 0 : KgGpufreqAsk(A, DOMAIN_STACK, Arg);
                F->Status      = A->FreqDead ? KGF_NO_ANSWER : KGF_OK;
            }
            break;
        case KGF_OP_MEASURE:
            F->CycNowKHz = KgFreqCycles(A);
            break;
        default:
            F->Status = KGF_BAD_ARG;
            break;
        }
        KgFreqRead(A, &A->FreqLive);
        if (KgTempOk(A->FreqLive.TempC) && A->FreqLive.TempC > A->FreqMaxTemp) {
            A->FreqMaxTemp = A->FreqLive.TempC;
        }
        if (A->SysTherm != NULL) {
            A->FreqTrip      = Rd(A->SysTherm, SYS_THERM_TRIP);
            A->FreqTripLevel = Rd(A->SysTherm, SYS_THERM_LEVEL);
        }
    }
    F->Control         = A->FreqControl;
    F->Auto            = (A->FreqUser == KGF_NONE) ? 1 : 0;
    F->NumGpu          = A->FreqNumG;
    F->NumStack        = A->FreqNumS;
    F->Want            = A->FreqWant;
    F->Cur             = A->FreqCur;
    F->MaxStackKHz     = A->FreqMaxKHz;
    F->Commits         = A->FreqCommits;
    F->CommitErrors    = A->FreqCommitErrors;
    F->LastCommitRet   = A->FreqLastRet;
    F->CoolSteps       = A->FreqCoolSteps;
    F->MaxTempC        = A->FreqMaxTemp;
    F->FoundValid      = A->FreqFoundValid ? 1 : 0;
    F->FoundWord       = A->FreqFound.WakeWord;
    F->FoundCycKHz     = A->FreqFoundCyc;
    F->AfterCycKHz     = A->FreqAfterCyc;
    F->ThermTrip       = A->FreqTrip;
    F->ThermLimitLevel = A->FreqTripLevel;
    F->GpuSubmits      = (ULONG)A->RunGpuSubmits;
    F->Completions     = (ULONG)A->RunCompletions;
    F->Idle            = (A->FreqIdleTicks >= KG_IDLE_TICKS) ? 1 : 0;
    F->Hot             = A->FreqHot;
    F->Found           = A->FreqFound;
    F->Live            = A->FreqLive;
    ExReleaseFastMutex(&A->RunLock);
}
// [KGFREQ-END]

// ---------------------------------------------------------------- ISR synchronisation helpers
static BOOLEAN KgSyncRoutine(PVOID Ctx);

static NTSTATUS KgSync(PKG_ADAPTER A, KG_SYNC *S)
{
    BOOLEAN  Ret = FALSE;
    NTSTATUS St;

    S->A = A;
    St = A->Dxgk.DxgkCbSynchronizeExecution(A->Dxgk.DeviceHandle, KgSyncRoutine, S, 0, &Ret);
    if (!NT_SUCCESS(St)) {
        InterlockedIncrement(&A->SyncFails);
    }
    return St;
}

// On:  the GPU masks are still 0 here, so the line cannot be asserted yet; a plain store is enough.
// Off: called after every mask was cleared; the synchronised no-op guarantees that an ISR that already
//      passed the GpuPowered check has left before the GPU loses power and the registers are unmapped.
static BOOLEAN KgSetPowered(PKG_ADAPTER A, BOOLEAN On)
{
    KG_SYNC S;

    if (On) {
        InterlockedExchange(&A->GpuPowered, 1);
        RtlZeroMemory(&S, sizeof(S));
        S.Kind = 0;
        return NT_SUCCESS(KgSync(A, &S));            // TRUE = the interrupt is connected
    }
    InterlockedExchange(&A->GpuPowered, 0);
    RtlZeroMemory(&S, sizeof(S));
    S.Kind = 0;
    (VOID)KgSync(A, &S);
    return TRUE;
}

static BOOLEAN KgAsCommand(PKG_ADAPTER A, ULONG As, ULONG Cmd)
{
    ULONG B = AS_BASE(As);

    if (KgPoll(A->Mali, B + AS_STATUS, 1, 0, 10000) == 0xFFFFFFFF) {
        return FALSE;
    }
    MW(B + AS_COMMAND, Cmd);
    return (KgPoll(A->Mali, B + AS_STATUS, 1, 0, 10000) != 0xFFFFFFFF);
}

static ULONG KgWaitAck(PVOID In, PVOID Out, ULONG Off, ULONG Mask, ULONG TimeoutUs)
{
    ULONG t;

    for (t = 0; t <= TimeoutUs; t += 10) {
        if (((M32(In, Off) ^ M32(Out, Off)) & Mask) == 0) {
            return t;
        }
        KeStallExecutionProcessor(10);
    }
    return 0xFFFFFFFF;
}

static ULONG KgToggle(ULONG Cur, ULONG Ack, ULONG Mask)
{
    return (Cur & ~Mask) | ((Ack & Mask) ^ Mask);
}

static ULONG KgTimer(ULONG64 Freq, ULONG Us)
{
    ULONG64 D = 1000000ULL << 10;

    return (ULONG)((((ULONG64)Us * Freq) + D - 1) / D) & 0x7FFFFFFF;
}

static ULONG64 KgCntFrq(VOID)
{
#if defined(_M_ARM64) && !defined(__clang__) && defined(ARM64_SYSREG)
    return (ULONG64)_ReadStatusReg(ARM64_SYSREG(3, 3, 14, 0, 0));      // CNTFRQ_EL0
#elif !defined(__clang__)
    return 13000000ULL;                                                 // klimt CNTFRQ (UEFI log)
#else
    ULONG64 V;
    __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (V));
    return V;
#endif
}

// ---------------------------------------------------------------- G3/G4 on a booted MCU
static ULONG KgRunStreams(PKG_ADAPTER A)
{
    PULONG   Gi = (PULONG)KgSecCpu(A, SHARED_VA);
    PVOID    GIn, GOut, CgIn, CgOut, CsIn, CsOut;
    PUCHAR   CgCtl, CsCtl;
    ULONG64  Cores, Freq, *Ring;
    ULONG    Ncores, i, t, n, Mask, Req, Result;

    if (Gi == NULL) {
        return KR_MCU_BOOT;
    }
    CgCtl = (PUCHAR)Gi + 0x1000;
    CsCtl = CgCtl + 0x40;
    GIn   = KgSecCpu(A, Gi[2]);
    GOut  = KgSecCpu(A, Gi[3]);
    CgIn  = KgSecCpu(A, M32(CgCtl, 4));
    CgOut = KgSecCpu(A, M32(CgCtl, 8));
    CsIn  = KgSecCpu(A, M32(CsCtl, 4));
    CsOut = KgSecCpu(A, M32(CsCtl, 8));
    if (GIn == NULL || GOut == NULL || CgIn == NULL || CgOut == NULL || CsIn == NULL || CsOut == NULL) {
        return KR_GLB;
    }
    if (M32(CgCtl, 12) > G4_SUSP_PAGES * PAGE_SIZE || M32(CgCtl, 20) == 0) {
        return KR_GLB;
    }

    // PING
    KgStep(A, 40);
    Req = KgToggle(M32(GIn, 0), M32(GOut, 0), BITN(8));
    M32W(GIn, 0, Req);
    MW(DOORBELL(0), 1);
    t = KgWaitAck(GIn, GOut, 0, BITN(8), 100000);
    A->D.PingUs = t;
    if (t == 0xFFFFFFFF) {
        return KR_GLB;
    }

    // A) global configuration
    KgStep(A, 41);
    Cores  = ((ULONG64)MR(G_SHADER_PRESENT_HI) << 32) | MR(G_SHADER_PRESENT_LO);
    Ncores = 0;
    for (i = 0; i < 64; i++) {
        Ncores += (ULONG)((Cores >> i) & 1);
    }
    Freq = KgCntFrq();
    if (Cores == 0 || Freq == 0) {
        return KR_GLB;
    }
    M64W(GIn, 0x18, Cores);
    M32W(GIn, 0x10, 2560000);
    M32W(GIn, 0x14, KgTimer(Freq, 10000));
    M32W(GIn, 0x80, KgTimer(Freq, 800));
    M32W(GIn, 0x04, BITN(1) | BITN(2) | BITN(3) | BITN(8) | BITN(10) | BITN(26));
    Mask = BITN(1) | BITN(2) | BITN(3);
    Req  = KgToggle(M32(GIn, 0) | BITN(7) | BITN(10), M32(GOut, 0), Mask);
    M32W(GIn, 0, Req);
    MW(DOORBELL(0), 1);
    t = KgWaitAck(GIn, GOut, 0, Mask, 100000);
    A->D.GlbCfgUs = t;
    if (t == 0xFFFFFFFF) {
        return KR_GLB;
    }

    // B) CS0 + CSG0
    KgStep(A, 42);
    M64W(A->Iface.Va, 0, 0);
    M64W(A->Iface.Va, 8, 0);
    M64W(CsIn, 0x10, G4_RING_VA);
    M32W(CsIn, 0x18, G4_RING_SIZE);
    M64W(CsIn, 0x30, G4_IFACE_VA);
    M64W(CsIn, 0x38, G4_IFACE_VA + PAGE_SIZE);
    M32W(CsIn, 0x04, 1 | (1U << 8));                 // priority 1, doorbell 1
    M32W(CsIn, 0x0C, 0xFFFFFFFF);
    M32W(CsIn, 0x00, (M32(CsIn, 0) & ~(7U | BITN(8) | BITN(10))) | 1 | BITN(8) | BITN(10));
    M64W(CgIn, 0x20, Cores);
    M64W(CgIn, 0x28, Cores);
    M32W(CgIn, 0x30, 1);
    M32W(CgIn, 0x34, (Ncores & 0xFF) | ((Ncores & 0xFF) << 8) | (1U << 16) | (1U << 28));
    M64W(CgIn, 0x40, G4_SUSP_VA);
    M64W(CgIn, 0x48, 0);
    M32W(CgIn, 0x50, 1);                              // address space 1
    M32W(CgIn, 0x04, 0xFFFFFFFF);
    M32W(CgIn, 0x08, KgToggle(M32(CgIn, 8), M32(CgOut, 8), BITN(0)));
    M32W(CgIn, 0x00, (KgToggle(M32(CgIn, 0), M32(CgOut, 0), BITN(4)) & ~7U) | 1);

    // C) CSG0 START
    KgStep(A, 43);
    M32W(GIn, 0x08, KgToggle(M32(GIn, 8), M32(GOut, 8), BITN(0)));
    MW(DOORBELL(0), 1);
    t = KgWaitAck(CgIn, CgOut, 0, 7U | BITN(4), 100000);
    A->D.CsgStartUs = t;
    if (t == 0xFFFFFFFF) {
        Result = KR_CSG_START;
        goto Terminate;
    }
    (VOID)KgWaitAck(CsIn, CsOut, 0, 7U, 20000);

    // D) stream 1 (+ JOB interrupt unmasked for CSG0 and the global interface)
    KgStep(A, 44);
    Ring = (ULONG64 *)A->Ring.Va;
    n = 0;
    Ring[n++] = CSI(1, (0ULL << 48) | (G4_TGT_VA & 0xFFFFFFFFFFFFULL));
    Ring[n++] = CSI(2, (2ULL << 48) | G4_MAGIC0);
    Ring[n++] = CSI(2, (3ULL << 48) | G4_MAGIC1);
    Ring[n++] = CSI(2, (4ULL << 48) | 0);
    Ring[n++] = CSI(21, (2ULL << 48) | (0ULL << 40) | (3ULL << 16) | 0);
    Ring[n++] = CSI(3, 1ULL << 16);
    Ring[n++] = CSI(36, 1 | (1U << 4) | (4ULL << 40) | (0ULL << 48));
    Ring[n++] = CSI(3, 1ULL << 16);
    Ring[n++] = CSI(2, (5ULL << 48) | G4_MAGIC2);
    Ring[n++] = CSI(21, (5ULL << 48) | (0ULL << 40) | (1ULL << 16) | 8);
    Ring[n++] = CSI(3, 1ULL << 16);
    A->IsrJob = 0;
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    if (A->IrqUsable) {
        MW(J_IRQ_MASK, BITN(0) | BITN(31));          // only when the ISR is known to be connected
    }
    M64W(A->Iface.Va, 0, (ULONG64)n * 8);
    MW(DOORBELL(1), 1);
    Result = KR_STREAM;
    for (t = 0; t < 200000; t += 10) {
        if (M32(A->Tgt.Va, 8) == G4_MAGIC2) {
            Result = KR_OK;
            break;
        }
        if ((M32(CsOut, 0x80) | M32(CsOut, 0x84)) != 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    A->D.StreamUs = t;
    KeStallExecutionProcessor(200);                  // let the CSG interrupt arrive
    MW(J_IRQ_MASK, 0);
    A->D.JobIrqs    = (ULONG)A->IsrJob;
    A->D.JobIrqLast = (ULONG)A->IsrLastJob;
    A->D.Target0 = M32(A->Tgt.Va, 0);
    A->D.Target1 = M32(A->Tgt.Va, 4);
    A->D.Target2 = M32(A->Tgt.Va, 8);
    A->D.CsFault = M32(CsOut, 0x80);
    A->D.CsFatal = M32(CsOut, 0x84);
    if (Result == KR_OK && (A->D.Target0 != G4_MAGIC0 || A->D.Target1 != G4_MAGIC1)) {
        Result = KR_STREAM;
    }

    // E) stream 2: page above 4 GB
    if (Result == KR_OK && A->HighReady) {
        KgStep(A, 45);
        Ring[n++] = CSI(1, (0ULL << 48) | (G4_HIGH_VA & 0xFFFFFFFFFFFFULL));
        Ring[n++] = CSI(2, (2ULL << 48) | G4_HIGH_MAGIC);
        Ring[n++] = CSI(21, (2ULL << 48) | (0ULL << 40) | (1ULL << 16) | 0);
        Ring[n++] = CSI(3, 1ULL << 16);
        Ring[n++] = CSI(36, 1 | (1U << 4) | (4ULL << 40) | (0ULL << 48));
        Ring[n++] = CSI(3, 1ULL << 16);
        M64W(A->Iface.Va, 0, (ULONG64)n * 8);
        MW(DOORBELL(1), 1);
        A->D.HighTest = 3;
        for (t = 0; t < 200000; t += 10) {
            if (M32(A->High.Va, 0) == G4_HIGH_MAGIC || M32(A->Alias.Va, 0) == G4_HIGH_MAGIC) {
                break;
            }
            if ((M32(CsOut, 0x80) | M32(CsOut, 0x84)) != 0 || MR(M_IRQ_RAW) != 0) {
                A->D.HighTest = 5;
                break;
            }
            KeStallExecutionProcessor(10);
        }
        A->D.HighWord  = M32(A->High.Va, 0);
        A->D.AliasWord = M32(A->Alias.Va, 0);
        if (A->D.HighWord == G4_HIGH_MAGIC && A->D.AliasWord == G4_LOW_FILL) {
            A->D.HighTest = 1;
        } else if (A->D.AliasWord == G4_HIGH_MAGIC) {
            A->D.HighTest = 2;
        }
    }

Terminate:
    A->D.MmuIrqRaw      = MR(M_IRQ_RAW);
    A->D.As1FaultStatus = MR(AS_BASE(1) + AS_FAULTSTATUS);
    KgStep(A, 46);
    M32W(CgIn, 0, M32(CgIn, 0) & ~7U);
    M32W(GIn, 0x08, KgToggle(M32(GIn, 8), M32(GOut, 8), BITN(0)));
    MW(DOORBELL(0), 1);
    A->D.TerminateUs = KgWaitAck(CgIn, CgOut, 0, 7U, 100000);
    return Result;
}

// TRUE when any byte of [Pa, Pa + Size) is RAM managed by Windows (then it must never be mapped as I/O
// space or written).  PASSIVE_LEVEL.  Fails safe: no range list = treated as RAM.
static BOOLEAN KgRangeIsRam(ULONG64 Pa, ULONG64 Size)
{
    PPHYSICAL_MEMORY_RANGE R;
    BOOLEAN                Hit = FALSE;
    ULONG                  i;
    ULONG64                S, E;

    R = MmGetPhysicalMemoryRanges();
    if (R == NULL) {
        return TRUE;
    }
    for (i = 0; R[i].BaseAddress.QuadPart != 0 || R[i].NumberOfBytes.QuadPart != 0; i++) {
        S = (ULONG64)R[i].BaseAddress.QuadPart;
        E = S + (ULONG64)R[i].NumberOfBytes.QuadPart;
        if (Pa < E && Pa + Size > S) {
            Hit = TRUE;
            break;
        }
    }
    ExFreePool(R);
    return Hit;
}

// ---------------------------------------------------------------- full self-test (system thread)
static ULONG KgSelfTest(PKG_ADAPTER A)
{
    PHYSICAL_ADDRESS Pa;
    PUCHAR  Fw = NULL;
    ULONG   FwSize = 0, Ret, St, t, Result;
    BOOLEAN PoweredByUs = FALSE;
    HANDLE  Key;
    PULONG  Gi;

    // 1. map (all page aligned)
    KgStep(A, 1);
    if ((A->ResMask & 0xF) != 0xF) {
        return KR_RESOURCES;
    }
    Pa.QuadPart = (LONGLONG)PA_MALI;
    A->Mali  = (volatile UCHAR *)MmMapIoSpaceEx(Pa, SZ_MALI, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_GPUEB_PAGE;
    A->Gpueb = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_MBOX_REG;
    A->Mbox  = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_MFG_RPC;
    A->Rpc   = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (KgRangeIsRam(PA_SHMEM, SZ_SHMEM)) {
        A->D.StepStatus = 0x5348;                    // 'SH': Windows owns the shared area as RAM
        return KR_SHMEM;
    }
    Pa.QuadPart = (LONGLONG)PA_SHMEM;
    A->Shmem = (volatile UCHAR *)MmMapIoSpaceEx(Pa, SZ_SHMEM, PAGE_READWRITE | PAGE_NOCACHE);
    if (A->Mali == NULL || A->Gpueb == NULL || A->Mbox == NULL || A->Rpc == NULL || A->Shmem == NULL) {
        return KR_MAP_FAIL;
    }

    // 2. preconditions: MFG0 on, GPUEB running, send pin idle, GPU itself still off
    KgStep(A, 2);
    if ((Rd(A->Rpc, RPC_MFG0_PWR_CON) >> 30) != 3 || Rd(A->Gpueb, GPR(10)) != 1 ||
        (Rd(A->Mbox, MBOX_SEND_STA) & BITN(GPUFREQ_PIN)) != 0) {
        A->D.StepStatus = Rd(A->Gpueb, GPR(10));
        return KR_GPUEB_NOT_READY;
    }
    A->Magic = Rd(A->Gpueb, GPR(13));
    A->D.MagicSource = 1;
    if (A->Magic == 0) {
        A->Magic = GPUEB_MAGIC_DEFAULT;
        A->D.MagicSource = 2;
        if (NT_SUCCESS(KgOpenParams(&Key))) {
            A->Magic = KgRegGet(Key, L"GpuebMagic", GPUEB_MAGIC_DEFAULT);
            ZwClose(Key);
        }
    }
    A->D.Magic = A->Magic;

    // 3. firmware first (no GPU power needed for this)
    KgStep(A, 3);
    for (t = 0; t < 30; t++) {
        if (NT_SUCCESS(KgReadFirmware(&Fw, &FwSize))) {
            break;
        }
        if (KgStopRequested(A)) {
            return KR_STOPPED;
        }
        KgSleepMs(2000);                             // file system may not be up yet
    }
    if (Fw == NULL) {
        return KR_FW_FILE;
    }
    A->D.FwSize = FwSize;
    KgStep(A, 4);
    if (!KgPrepareFirmware(A, Fw, FwSize)) {
        ExFreePoolWithTag(Fw, KG_TAG);
        KgFreeGpuMemory(A);
        return KR_FW_PARSE;
    }
    ExFreePoolWithTag(Fw, KG_TAG);
    if (!KgPrepareG4(A)) {
        KgFreeGpuMemory(A);
        return KR_NO_MEMORY;
    }

    // 4. gpufreq shared status area: UEFI handed it to GPUEB this boot (INIT_SHARED_MEM, GPUEB then writes
    //    the gpufreq magic into word 0).  Read only; never cleared or re-initialised from Windows.
    KgStep(A, 5);
    A->D.ShmemWord0 = Rd(A->Shmem, 0);
    A->D.InitShm    = 0;
    if (A->D.ShmemWord0 != SHMEM_GPUFREQ_MAGIC) {
        KgFreeGpuMemory(A);
        return KR_SHMEM;
    }

    // 5. power on
    KgStep(A, 6);
    Ret = KgPowerControl(A, 1);
    A->D.PowerOnRet = Ret;
    if ((LONG)Ret > 0) {
        PoweredByUs = TRUE;
    }
    KgSleepMs(2);
    St = Rd(A->Rpc, RPC_PWR_STATUS);
    A->D.MfgStatusOn = St;
    if ((St & 3) != 3) {
        Result = KR_POWER_FAIL;
        goto PowerOff;
    }

    // 6. GPU side (only now is the Mali block powered)
    KgStep(A, 7);
    A->D.GpuId    = MR(G_GPU_ID);
    A->D.ShaderLo = MR(G_SHADER_PRESENT_LO);
    if ((A->D.GpuId >> 16) != 0xD830) {
        Result = KR_GPU_ID;
        goto PowerOff;
    }
    MW(G_IRQ_MASK, 0);
    MW(J_IRQ_MASK, 0);
    MW(M_IRQ_MASK, 0);
    MW(G_IRQ_CLR, 0xFFFFFFFF);
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    MW(M_IRQ_CLR, 0xFFFFFFFF);
    A->IrqUsable = KgSetPowered(A, TRUE);

    KgStep(A, 8);
    MW(G_COMMAND, 0x101);                            // soft reset
    if (KgPoll(A->Mali, G_IRQ_RAW, BITN(8), BITN(8), 100000) == 0xFFFFFFFF) {
        Result = KR_RESET;
        goto Down;
    }
    MW(G_IRQ_CLR, 0xFFFFFFFF);
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    MW(M_IRQ_CLR, 0xFFFFFFFF);

    KgStep(A, 9);
    MW(G_COHERENCY_ENABLE, 31);
    MW(G_ASN_HASH(0), 0xB);
    MW(G_ASN_HASH(1), 0xE);
    MW(G_ASN_HASH(2), 0x0);
    MW(G_L2_CONFIG, MR(G_L2_CONFIG) | BITN(24));
    MW(G_L2_PWRON, 1);
    MW(G_L2_PWRON + 4, 0);
    if (KgPoll(A->Mali, G_L2_READY, 1, 1, 100000) == 0xFFFFFFFF) {
        Result = KR_L2;
        goto Down;
    }

    KgStep(A, 10);
    MW(AS_BASE(0) + AS_TRANSTAB, (ULONG)(A->PtRoot0 & 0xFFFFFFFF));
    MW(AS_BASE(0) + AS_TRANSTAB + 4, (ULONG)(A->PtRoot0 >> 32));
    MW(AS_BASE(0) + AS_MEMATTR, MEMATTR_NC);
    MW(AS_BASE(0) + AS_MEMATTR + 4, MEMATTR_NC);
    MW(AS_BASE(0) + AS_TRANSCFG, AS_TRANSCFG_ON);
    MW(AS_BASE(0) + AS_TRANSCFG + 4, 0);
    MW(AS_BASE(1) + AS_TRANSTAB, (ULONG)(A->PtRoot1 & 0xFFFFFFFF));
    MW(AS_BASE(1) + AS_TRANSTAB + 4, (ULONG)(A->PtRoot1 >> 32));
    MW(AS_BASE(1) + AS_MEMATTR, MEMATTR_NC);
    MW(AS_BASE(1) + AS_MEMATTR + 4, MEMATTR_NC);
    MW(AS_BASE(1) + AS_TRANSCFG, AS_TRANSCFG_ON);
    MW(AS_BASE(1) + AS_TRANSCFG + 4, 0);
    if (!KgAsCommand(A, 0, AS_CMD_UPDATE) || !KgAsCommand(A, 1, AS_CMD_UPDATE)) {
        Result = KR_AS;
        goto Down;
    }
    MW(M_IRQ_CLR, 0xFFFFFFFF);                       // bit 16+n = AS n command done (not a fault)
    MW(G_IRQ_CLR, 0xFFFFFFFF);

    // 7. MCU boot
    KgStep(A, 11);
    Gi = (PULONG)KgSecCpu(A, SHARED_VA);
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    MW(G_MCU_CONTROL, 2);
    Result = KR_MCU_BOOT;
    for (t = 0; t < 500000; t += 100) {
        if ((MR(J_IRQ_RAW) & BITN(31)) != 0 && Gi != NULL && M32(Gi, 0) != 0) {
            Result = KR_OK;
            break;
        }
        if (MR(G_MCU_STATUS) >= 2 || MR(M_IRQ_RAW) != 0 || (MR(G_IRQ_RAW) & BITN(0)) != 0) {
            break;
        }
        KeStallExecutionProcessor(100);
    }
    A->D.McuBootUs    = t;
    A->D.IfaceVersion = (Gi != NULL) ? M32(Gi, 0) : 0;
    if (Result == KR_OK) {
        Result = KgRunStreams(A);
    }

Down:
    KgStep(A, 50);
    MW(J_IRQ_MASK, 0);
    MW(G_IRQ_MASK, 0);
    MW(M_IRQ_MASK, 0);
    MW(G_MCU_CONTROL, 0);
    (VOID)KgPoll(A->Mali, G_MCU_STATUS, 0xFFFFFFFF, 0, 100000);
    MW(AS_BASE(0) + AS_TRANSCFG, AS_TRANSCFG_OFF);
    MW(AS_BASE(0) + AS_TRANSCFG + 4, 0);
    (VOID)KgAsCommand(A, 0, AS_CMD_UPDATE);
    MW(AS_BASE(1) + AS_TRANSCFG, AS_TRANSCFG_OFF);
    MW(AS_BASE(1) + AS_TRANSCFG + 4, 0);
    (VOID)KgAsCommand(A, 1, AS_CMD_UPDATE);
    MW(G_L2_PWROFF, 1);
    MW(G_L2_PWROFF + 4, 0);
    (VOID)KgPoll(A->Mali, G_L2_READY, 1, 0, 100000);
    MW(G_IRQ_CLR, 0xFFFFFFFF);
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    MW(M_IRQ_CLR, 0xFFFFFFFF);
    KgSetPowered(A, FALSE);

PowerOff:
    KgStep(A, 51);
    if (PoweredByUs) {
        A->D.PowerOffRet = KgPowerControl(A, 0);
        KgSleepMs(2);
    }
    KgFreeGpuMemory(A);                              // only after power-off: nothing can use the pages now
    return Result;
}

#include "klimtvdec_nt_v0_9_1.h"                        // v0.9.0: hardware video decoder

static VOID KgUnmapAll(PKG_ADAPTER A)
{
    if (A->Mali != NULL)  { MmUnmapIoSpace((PVOID)A->Mali, SZ_MALI);    A->Mali = NULL; }
    if (A->Gpueb != NULL) { MmUnmapIoSpace((PVOID)A->Gpueb, PAGE_SIZE); A->Gpueb = NULL; }
    if (A->Mbox != NULL)  { MmUnmapIoSpace((PVOID)A->Mbox, PAGE_SIZE);  A->Mbox = NULL; }
    if (A->Rpc != NULL)   { MmUnmapIoSpace((PVOID)A->Rpc, PAGE_SIZE);   A->Rpc = NULL; }
    if (A->Shmem != NULL) { MmUnmapIoSpace((PVOID)A->Shmem, SZ_SHMEM);  A->Shmem = NULL; }
    if (A->SysFdvfs != NULL) { MmUnmapIoSpace((PVOID)A->SysFdvfs, PAGE_SIZE); A->SysFdvfs = NULL; }
    if (A->SysTherm != NULL) { MmUnmapIoSpace((PVOID)A->SysTherm, PAGE_SIZE); A->SysTherm = NULL; }
}

// ================================================================ v0.7: GPU runtime (Mode 2)
// The GPU stays powered, the MCU stays booted, and work dxgkrnl submits on a context runs as a real CSF
// command stream.  Design:
//   * One CSG with 3 CS per (GPU address space, group key) ("slot" s = 0..6 -> CSG s, AS s+1, doorbell
//     s+1 shared by its CS 0..2).  A context picks its CS and group with KGCX private data (PanVK: CS 0
//     vertex/tiler, 1 fragment, 2 compute = the panthor queue layout); without it: CS 0, group 0.  The
//     AS root is the root page table dxgkrnl gives the context (SetRootPageTable); dxgkrnl's tables are
//     written in the Mali AArch64 4 KB format by BuildPagingBuffer (UPDATE_PAGE_TABLE, CPU_VIRTUAL).
//   * dxgkrnl manages a 47-bit VA (root level 8 index bits = entries 0..255).  Root entry 511 belongs to
//     the driver: VA 0xFF80_0000_0000 + ... holds the per-slot ring buffers and the fence words, through
//     three driver-owned tables shared by every root.
//   * A submission appends 16 instructions (one 128-byte block) to its CS ring: flush caches, CALL the
//     DMA buffer (GPU VA, length), WAIT all scoreboards, flush caches, SYNC_SET64 the CS's fence word to
//     the submission fence (system scope -> CSG SYNC_UPDATE interrupt), ERROR_BARRIER.  Registers 124..127
//     are the kernel's (the work registers above the 124 that a user-mode driver may keep).
//   * Completion: in the ISR (CSG interrupt) and from a 4 ms poll timer, fences are retired strictly in
//     submission order: a pending entry is done when its CS fence word has reached it (or at once for
//     CPU-only work).  DMA_COMPLETED is reported for the newest done fence.  TILER_OOM is answered with
//     "no new chunk" (the user-mode exception handler then does incremental rendering).
#define KG_SLOT_NONE        0xFFFFFFFFUL
#define KVA_BASE            0xFF8000000000ULL           // root index 511 (48-bit VA)
#define KVA_ROOT_INDEX      511
#define KVA_RING(s, c)      (KVA_BASE + 0x10000ULL * ((s) * KG_CS_PER_SLOT + (c)))   // 21 x 64 KB
#define KVA_SYNC            (KVA_BASE + 0x1C0000ULL)        // fence of (s, c): + 16 * (s * 3 + c)
#define SYNC_WORD(A, s, c)  (((volatile ULONG64 *)(A)->RunSync.Va)[2 * ((s) * KG_CS_PER_SLOT + (c))])
#define RUN_RING_SIZE       0x10000UL                   // 64 KB = 512 submissions per CS
C_ASSERT(KG_SLOTS * KG_CS_PER_SLOT * (RUN_RING_SIZE / PAGE_SIZE) <= 448);   // rings below the fence page
#define RUN_IFACE_VA(s, c)  (0x05000000ULL + 0x2000ULL * ((s) * KG_CS_PER_SLOT + (c)))   // AS0: in, out page
#define RUN_IFACE_CPU(A, s, c) ((PUCHAR)(A)->RunIface.Va + 0x2000 * ((s) * KG_CS_PER_SLOT + (c)))
#define RUN_SUSP_VA(s)      (0x05100000ULL + 0x8000ULL * (s))   // AS0: CSG suspend buffer (8 pages)
#define RUN_SUSP_PAGES      8
#define KREG_ADDR           (A->KRegAddr)   // cs_reg_count - 4 (the unpreserved kernel registers)
#define KREG_VAL            (A->KRegAddr + 2)
#define CSG_SYNC_UPDATE     BITN(28)
#define CSG_IDLE            BITN(29)
#define CSG_PROGRESS_EVT    BITN(31)
#define CS_TILER_OOM        BITN(26)
#define CS_FATAL            BITN(30)
#define CS_FAULT            BITN(31)
#define AS_CMD_LOCK         2
#define AS_CMD_UNLOCK       3
#define AS_LOCKADDR         0x10
#define G_IRQ_CLEAN_DONE    BITN(17)
#define GPU_FLUSH_CACHES(l2, lsc, oth)  (4UL | (((l2) | ((lsc) << 4) | ((oth) << 8)) << 8))

static ULONG64 KgMaliPte(const DXGK_PTE *P, BOOLEAN Leaf, BOOLEAN Uncached)
{
    ULONG64 Pa = (ULONG64)P->PageAddress << 12;
    ULONG64 V;

    if (!P->Valid || P->Zero || P->LargePage) {
        return 0;
    }
    Pa &= 0x000000FFFFFFF000ULL;                         // 40-bit output address
    if (!Leaf) {
        return Pa | 3;                                   // table descriptor
    }
    V = Pa | 3 | (1ULL << 6) | (3ULL << 8) | (1ULL << 10);  // page, AP[1], SH inner, AF
    if (Uncached) {
        V |= PTE_NC;                                     // v0.9.1; else index 0: cached if KGC_WORK is on
    }
    if (P->ReadOnly) {
        V |= (1ULL << 7);
    }
    if (P->NoExecute) {
        V |= (3ULL << 53);
    }
    return V;
}

// Clean CPU data caches for a range dxgkrnl mapped (the GPU walks tables and reads memory non-coherently).
// PASSIVE/APC/DISPATCH; does nothing for an invalid address.
static VOID KgCleanCpu(PVOID Va, ULONG Len)
{
    PMDL Mdl;

    if (Va == NULL || Len == 0 || !MmIsAddressValid(Va)) {
        return;
    }
    Mdl = IoAllocateMdl(Va, Len, FALSE, FALSE, NULL);
    if (Mdl == NULL) {
        return;
    }
    MmBuildMdlForNonPagedPool(Mdl);
    KeFlushIoBuffers(Mdl, FALSE, TRUE);                  // write to device: clean to PoC
    IoFreeMdl(Mdl);
}

// ---- root page-table registry: physical address -> CPU address (from UPDATE_PAGE_TABLE, level 3)
static VOID KgRootRecord(PKG_ADAPTER A, ULONG64 Pa, PVOID Va)
{
    KIRQL Old;
    ULONG i, Free = KG_ROOTS_N;

    KeAcquireSpinLock(&A->RootLock, &Old);
    for (i = 0; i < KG_ROOTS_N; i++) {
        if (A->Roots[i].Pa == Pa) {
            A->Roots[i].Va = Va;
            KeReleaseSpinLock(&A->RootLock, Old);
            return;
        }
        if (A->Roots[i].Pa == 0 && Free == KG_ROOTS_N) {
            Free = i;
        }
    }
    if (Free == KG_ROOTS_N) {
        Free = A->RootNext++ % KG_ROOTS_N;               // oldest is overwritten
    }
    A->Roots[Free].Pa = Pa;
    A->Roots[Free].Va = Va;
    KeReleaseSpinLock(&A->RootLock, Old);
}

static PVOID KgRootFind(PKG_ADAPTER A, ULONG64 Pa)
{
    KIRQL Old;
    ULONG i;
    PVOID Va = NULL;

    KeAcquireSpinLock(&A->RootLock, &Old);
    for (i = 0; i < KG_ROOTS_N; i++) {
        if (A->Roots[i].Pa == Pa) {
            Va = A->Roots[i].Va;
            break;
        }
    }
    KeReleaseSpinLock(&A->RootLock, Old);
    return Va;
}

// Root entry 511 -> the driver's kernel tables; with the 47-bit VA, entries 256..510 are cleared too.
// (VaBits48 = 1 fallback: dxgkrnl owns 0..511 and entry 511 is simply taken over - only for diagnosis.)
// The CPU address recorded for a root must still map that root's page (dxgkrnl owns the mapping).
static BOOLEAN KgRootVaValid(PVOID Va, ULONG64 Pa)
{
    PHYSICAL_ADDRESS P;

    if (Va == NULL || !MmIsAddressValid(Va)) {
        return FALSE;
    }
    P = MmGetPhysicalAddress(Va);
    return ((ULONG64)P.QuadPart == Pa) ? TRUE : FALSE;
}

static BOOLEAN KgInstallKernelEntry(PKG_ADAPTER A, PVOID RootVa, ULONG64 ExpectPa)
{
    volatile ULONG64 *R = (volatile ULONG64 *)RootVa;
    ULONG64 Want;
    ULONG   i;

    if (R == NULL || A->KPt[0].Va == NULL || !KgRootVaValid(RootVa, ExpectPa)) {
        return FALSE;
    }
    Want = (ULONG64)A->KPt[0].Pa.QuadPart | 3;
    if (R[KVA_ROOT_INDEX] == Want) {
        return TRUE;
    }
    if (A->VaBits == 47) {
        for (i = 256; i < KVA_ROOT_INDEX; i++) {      // outside dxgkrnl's 47-bit VA: never its entries
            R[i] = 0;
        }
    }
    R[KVA_ROOT_INDEX] = Want;
    KgCleanCpu(RootVa, PAGE_SIZE);
    InterlockedIncrement(&A->RunRootInstalls);
    return TRUE;
}

// ---- Mali MMU helpers (GPU powered, Run == TRUE)
// Cleans and invalidates the GPU's L2 and shader-core load/store caches; waits until it is done (10 ms at most).
static VOID KgCleanGpuL2(PKG_ADAPTER A)
{
    MW(G_IRQ_CLR, G_IRQ_CLEAN_DONE);
    MW(G_COMMAND, GPU_FLUSH_CACHES(3, 3, 0));
    if (KgPoll(A->Mali, G_IRQ_RAW, G_IRQ_CLEAN_DONE, G_IRQ_CLEAN_DONE, 10000) == 0xFFFFFFFF) {
        InterlockedIncrement(&A->RunCleanFails);
    }
    MW(G_IRQ_CLR, G_IRQ_CLEAN_DONE);
}

static BOOLEAN KgAsSetup(PKG_ADAPTER A, ULONG As, ULONG64 Root)
{
    ULONG B = AS_BASE(As);

    if (Root != 0 && As != 0) {
        KgCleanGpuL2(A);                                 // v0.9.1: no old line of these page-table pages
    }
    MW(B + AS_TRANSTAB, (ULONG)(Root & 0xFFFFFFFF));
    MW(B + AS_TRANSTAB + 4, (ULONG)(Root >> 32));
    MW(B + AS_MEMATTR, (A->CacheUse & ((As == 0) ? KGC_FIRMWARE : KGC_WORK)) ? MEMATTR_WB0 : MEMATTR_NC);
    MW(B + AS_MEMATTR + 4, MEMATTR_NC);
    MW(B + AS_TRANSCFG, (Root == 0) ? AS_TRANSCFG_OFF : (A->CacheUse & KGC_WALK) ? AS_TRANSCFG_WB : AS_TRANSCFG_ON);
    MW(B + AS_TRANSCFG + 4, 0);
    return KgAsCommand(A, As, AS_CMD_UPDATE);
}

// TLB + GPU cache invalidation for the whole address space of one AS (LOCK all, flush caches, UNLOCK).
static VOID KgAsFlush(PKG_ADAPTER A, ULONG As)
{
    ULONG B = AS_BASE(As);

    MW(B + AS_LOCKADDR, 47);                             // region width 2^(47+1) at VA 0 = everything
    MW(B + AS_LOCKADDR + 4, 0);
    (VOID)KgAsCommand(A, As, AS_CMD_LOCK);
    KgCleanGpuL2(A);
    (VOID)KgAsCommand(A, As, AS_CMD_UNLOCK);
    InterlockedIncrement(&A->RunTlbFlushes);
}

// ---- driver VA region (shared by every root through entry 511)
static BOOLEAN KgKernelRegionBuild(PKG_ADAPTER A)
{
    ULONG64 *L2, *L1, *L0;
    ULONG    s, p, c;

    for (s = 0; s < 3; s++) {
        if (!KgAlloc(&A->KPt[s], PAGE_SIZE, 0, 0xFFFFFFFFFFULL)) {
            return FALSE;
        }
    }
    if (!KgAlloc(&A->RunSync, PAGE_SIZE, 0, 0xFFFFFFFFFFULL)) {
        return FALSE;
    }
    L2 = (ULONG64 *)A->KPt[0].Va;
    L1 = (ULONG64 *)A->KPt[1].Va;
    L0 = (ULONG64 *)A->KPt[2].Va;
    L2[0] = (ULONG64)A->KPt[1].Pa.QuadPart | 3;          // VA bits 38:30 = 0
    L1[0] = (ULONG64)A->KPt[2].Pa.QuadPart | 3;          // VA bits 29:21 = 0
    for (s = 0; s < KG_SLOTS; s++) {
        for (c = 0; c < KG_CS_PER_SLOT; c++) {
            KG_MEM *Rg = &A->Slot[s].Ring[c];
            ULONG   Base = (s * KG_CS_PER_SLOT + c) * (RUN_RING_SIZE / PAGE_SIZE);

            if (!KgAlloc(Rg, RUN_RING_SIZE, 0, 0xFFFFFFFFFFULL)) {
                return FALSE;
            }
            for (p = 0; p < RUN_RING_SIZE / PAGE_SIZE; p++) {   // ring pages: read only, executable
                L0[Base + p] = (((ULONG64)Rg->Pa.QuadPart + (ULONG64)p * PAGE_SIZE) & 0xFFFFFFFFF000ULL) |
                               3 | (1ULL << 6) | (3ULL << 8) | (1ULL << 10) | PTE_NC;
            }
        }
    }
    L0[448] = ((ULONG64)A->RunSync.Pa.QuadPart & 0xFFFFFFFFF000ULL) | 3 | (1ULL << 6) | (3ULL << 8) |
              (1ULL << 10) | (3ULL << 53) | PTE_NC;      // fence words: read/write, never executed
    return TRUE;
}

static VOID KgRunFreeMemory(PKG_ADAPTER A)
{
    ULONG s;

    for (s = 0; s < 3; s++) {
        KgFree(&A->KPt[s]);
    }
    KgFree(&A->RunSync);
    KgFree(&A->RunIface);
    KgFree(&A->RunSusp);
    for (s = 0; s < KG_SLOTS * KG_CS_PER_SLOT; s++) {
        KgFree(&A->Slot[s / KG_CS_PER_SLOT].Ring[s % KG_CS_PER_SLOT]);
    }
}

// ---- completion (DIRQL, inside DxgkCbSynchronizeExecution or the ISR)
static VOID KgRetire(PKG_ADAPTER A)
{
    DXGKARGCB_NOTIFY_INTERRUPT_DATA N;
    BOOLEAN Advanced = FALSE;
    ULONG   Last = A->LastCompleted;

    while (A->PendHead != A->PendTail) {
        KG_PEND *E = &A->Pend[A->PendHead % KG_PEND_N];

        if (E->Slot != KG_SLOT_NONE) {
            ULONG c;
            BOOLEAN Busy = (A->RunSync.Va == NULL);

            for (c = 0; !Busy && c < KG_CS_PER_SLOT; c++) {             // v0.7.8: every CS of the packet
                if ((E->CsMask & BITN(c)) && (LONG)((ULONG)SYNC_WORD(A, E->Slot, c) - E->Fence) < 0) {
                    Busy = TRUE;
                }
            }
            if (Busy) {
                break;                                   // still on the GPU: later fences wait too
            }
        }
        Last = E->Fence;
        Advanced = TRUE;
        A->PendHead++;
    }
    if (Advanced && (LONG)(Last - A->LastCompleted) > 0) {
        A->LastCompleted = Last;
        RtlZeroMemory(&N, sizeof(N));
        N.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
        N.DmaCompleted.SubmissionFenceId = Last;
        N.DmaCompleted.NodeOrdinal       = 0;
        N.DmaCompleted.EngineOrdinal     = 0;
        A->Dxgk.DxgkCbNotifyInterrupt(A->Dxgk.DeviceHandle, &N);
        A->RunNotified = TRUE;
        A->RunCompletions++;
    }
    if (A->PendHead == A->PendTail && A->BusySince != 0) {   // v0.8.0: the GPU ran out of work
        A->BusyTotal += (ULONG64)KeQueryPerformanceCounter(NULL).QuadPart - A->BusySince;
        A->BusySince = 0;
    }
    if (A->PreemptPending && A->PendHead == A->PendTail) {
        A->PreemptPending = FALSE;
        RtlZeroMemory(&N, sizeof(N));
        N.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
        N.DmaPreempted.PreemptionFenceId    = A->PreemptFence;
        N.DmaPreempted.LastCompletedFenceId = A->LastCompleted;
        N.DmaPreempted.NodeOrdinal          = 0;
        N.DmaPreempted.EngineOrdinal        = 0;
        A->Dxgk.DxgkCbNotifyInterrupt(A->Dxgk.DeviceHandle, &N);
        A->RunNotified = TRUE;
    }
}

// CSG s interrupt work: acknowledge events and CS interrupts, then ring the CSG doorbell (DIRQL).
static VOID KgCsgIrq(PKG_ADAPTER A, ULONG s)
{
    KG_SLOT *S = &A->Slot[s];
    ULONG    Req, Ack, CsReq, CsAck, Evt, c, Db = 0;

    if (!S->Started || S->CgIn == NULL) {
        return;
    }
    Req   = M32(S->CgIn, 0);
    Ack   = M32(S->CgOut, 0);
    Evt = (Req ^ Ack) & (CSG_SYNC_UPDATE | CSG_IDLE | CSG_PROGRESS_EVT);
    if (Evt != 0) {
        M32W(S->CgIn, 0, (Req & ~Evt) | (Ack & Evt));
    }
    CsReq = M32(S->CgOut, 0x0C);                          // cs_irq_req
    if (((CsReq ^ M32(S->CgIn, 0x0C)) & ((1UL << KG_CS_PER_SLOT) - 1)) != 0) {
        for (c = 0; c < KG_CS_PER_SLOT; c++) {
            if (S->CsIn[c] == NULL) {
                continue;
            }
            CsAck = M32(S->CsOut[c], 0);
            Req   = M32(S->CsIn[c], 0);
            Evt   = (Req ^ CsAck) & (CS_FATAL | CS_FAULT | CS_TILER_OOM);
            if (Evt == 0) {
                continue;
            }
            if (Evt & CS_TILER_OOM) {
                // No kernel-managed heap growth: answer "no new chunk" (heap_start = heap_end = 0), which
                // makes the firmware run the user-mode OOM exception handler (incremental rendering).
                M64W(S->CsIn[c], 0x20, 0);
                M64W(S->CsIn[c], 0x28, 0);
                InterlockedIncrement(&A->RunTilerOom);
                Db |= BITN(c);
            }
            if (Evt & CS_FAULT) {
                S->Faults++;
                A->RunCsFault = M32(S->CsOut[c], 0x80) | (s << 24) | (c << 28);
                A->RunCsFaultInfo = M32(S->CsOut[c], 0x88);
            }
            if (Evt & CS_FATAL) {
                S->Fatal++;
                A->RunCsFatal = M32(S->CsOut[c], 0x84) | (s << 24) | (c << 28);
                A->RunCsFatalInfo = M32(S->CsOut[c], 0x90);
            }
            M32W(S->CsIn[c], 0, (Req & ~Evt) | (CsAck & Evt));
            if (Evt & CS_FAULT) {
                Db |= BITN(c);                            // a fault is resumable: CS doorbell
            }
        }
        M32W(S->CgIn, 0x0C, CsReq);                       // cs_irq_ack = cs_irq_req
    }
    if (Db != 0) {
        M32W(S->CgIn, 0x08, KgToggle(M32(S->CgIn, 0x08), M32(S->CgOut, 0x08), Db));
    }
    M32W(A->GIn, 0x08, KgToggle(M32(A->GIn, 0x08), M32(A->GOut, 0x08), BITN(s)));
    MW(DOORBELL(0), 1);
}

// Called from the ISR when Run is TRUE.  Returns TRUE when the interrupt was ours.
static BOOLEAN KgRunIsr(PKG_ADAPTER A)
{
    ULONG Job, Mmu, Gpu, s, i;

    Job = Rd(A->Mali, J_IRQ_STATUS);
    Mmu = Rd(A->Mali, M_IRQ_STATUS);
    Gpu = Rd(A->Mali, G_IRQ_STATUS);
    if ((Job | Mmu | Gpu) == 0) {
        return FALSE;
    }
    if (Job != 0) {
        Wr(A->Mali, J_IRQ_CLR, Job);
        A->RunIrqJob++;
        for (s = 0; s < KG_SLOTS; s++) {
            if (Job & BITN(s)) {
                KgCsgIrq(A, s);
            }
        }
    }
    if (Mmu != 0) {
        Wr(A->Mali, M_IRQ_CLR, Mmu);
        for (i = 0; i < 8; i++) {
            if (Mmu & BITN(i)) {
                A->RunMmuFaults++;
                A->RunFaultAs     = i;
                A->RunFaultStatus = Rd(A->Mali, AS_BASE(i) + AS_FAULTSTATUS);
                A->RunFaultAddrLo = Rd(A->Mali, AS_BASE(i) + AS_FAULTADDRESS);
                A->RunFaultAddrHi = Rd(A->Mali, AS_BASE(i) + AS_FAULTADDRESS + 4);
            }
        }
    }
    if (Gpu != 0) {
        Wr(A->Mali, G_IRQ_CLR, Gpu);
    }
    KgRetire(A);
    if (A->RunNotified) {
        A->RunNotified = FALSE;
        A->Dxgk.DxgkCbQueueDpc(A->Dxgk.DeviceHandle);
    }
    return TRUE;
}

// ---- synchronised operations (run at DIRQL through DxgkCbSynchronizeExecution)
typedef struct _KG_RUNSYNC {
    PKG_ADAPTER A;
    ULONG       Op;            // 1 enqueue (+ submit to a slot when Slot != NONE), 2 poll, 3 preempt, 4 drop all,
                               // 5 read the busy time (v0.8.0)
    ULONG64     Busy;          // Op 5 result, QPC ticks
    ULONG       Fence;
    ULONG       Slot;
    ULONG       Cs;
    ULONG64     DmaVa;
    ULONG       DmaSize;
    ULONG       Result;        // 0 ok, 1 queue full, 2 ring full
    ULONG       Count;         // v0.7.8: >0 = multi-stream packet, entries in Ent
    KGMS_ENTRY  Ent[KGMS_MAX];
} KG_RUNSYNC;

// v0.7.8: one 128-byte block (flush, CALL stream, wait, flush, fence) on CS c of slot Slot.  WriteFence =
// FALSE leaves the fence word alone (an earlier stream of a multi packet on the same CS).  The caller
// checked the ring space; the doorbell is rung by the caller.
static VOID KgRingWrite(PKG_ADAPTER A, ULONG Slot, ULONG c, ULONG64 DmaVa, ULONG DmaSize, ULONG Fence,
                        BOOLEAN WriteFence)
{
    KG_SLOT  *S = &A->Slot[Slot];
    ULONG64  *Ring = (ULONG64 *)S->Ring[c].Va;
    ULONG64   Ins = S->Insert[c];
    ULONG64   I[16];
    ULONG     n = 0, k;

    // FLUSH_CACHE2: flags 0x233 = L2 clean+invalidate, LSC clean+invalidate, other invalidate; the
    // register (r126 = 0) is the flush id (0 = unconditional); completion on scoreboard 0.
    I[n++] = CSI(2, ((ULONG64)KREG_VAL << 48) | 0);                                    // MOVE32 r126 = 0
    I[n++] = CSI(36, ((ULONG64)KREG_VAL << 40) | 0x233);                               // FLUSH_CACHE2
    I[n++] = CSI(3, 1ULL << 16);                                                       // WAIT sb0
    I[n++] = CSI(1, ((ULONG64)KREG_ADDR << 48) | (DmaVa & 0xFFFFFFFFFFFFULL));         // MOVE48 r124 = DMA VA
    I[n++] = CSI(2, ((ULONG64)KREG_VAL << 48) | DmaSize);                              // MOVE32 r126 = length
    I[n++] = CSI(32, ((ULONG64)KREG_ADDR << 40) | ((ULONG64)KREG_VAL << 32));          // CALL r124, r126
    I[n++] = CSI(3, 0xFFFFULL << 16);                                                  // WAIT all
    I[n++] = CSI(2, ((ULONG64)KREG_VAL << 48) | 0);                                    // MOVE32 r126 = 0
    I[n++] = CSI(36, ((ULONG64)KREG_VAL << 40) | 0x233);                               // FLUSH_CACHE2 (results)
    I[n++] = CSI(3, 0xFFFFULL << 16);                                                  // WAIT all
    if (WriteFence) {
        I[n++] = CSI(1, ((ULONG64)KREG_ADDR << 48) |
                        ((KVA_SYNC + 16ULL * (Slot * KG_CS_PER_SLOT + c)) & 0xFFFFFFFFFFFFULL));
        I[n++] = CSI(1, ((ULONG64)KREG_VAL << 48) | Fence);                            // r126:r127 = fence
        I[n++] = CSI(52, ((ULONG64)KREG_ADDR << 40) | ((ULONG64)KREG_VAL << 32) | 1);  // SYNC_SET64, system
    }
    I[n++] = CSI(47, 0);                                                               // ERROR_BARRIER
    while (n < 16) {
        I[n++] = 0;                                                                    // NOP
    }
    for (k = 0; k < 16; k++) {
        Ring[((Ins / 8) + k) % (RUN_RING_SIZE / 8)] = I[k];
    }
    KeMemoryBarrier();                                                                 // ring before insert
    S->Insert[c] = Ins + sizeof(I);
    if (WriteFence) {
        S->LastFence[c] = Fence;
    }
    *(volatile ULONG64 *)RUN_IFACE_CPU(A, Slot, c) = S->Insert[c];                     // input.insert
    S->Submitted++;
    InterlockedIncrement(&A->RunGpuSubmits);
}

// ring space left on CS c of slot Slot (bytes)
static ULONG64 KgRingFree(PKG_ADAPTER A, ULONG Slot, ULONG c)
{
    ULONG64 Ext = *(volatile ULONG64 *)(RUN_IFACE_CPU(A, Slot, c) + PAGE_SIZE);   // output.extract

    return RUN_RING_SIZE - (A->Slot[Slot].Insert[c] - Ext);
}

static VOID KgRingSubmit(PKG_ADAPTER A, KG_RUNSYNC *R)
{
    if (R->Count == 0) {
        if (KgRingFree(A, R->Slot, R->Cs) < 128) {
            R->Result = 2;
            return;
        }
        KgRingWrite(A, R->Slot, R->Cs, R->DmaVa, R->DmaSize, R->Fence, TRUE);
    } else {
        // v0.7.8: multi-stream packet: every CS must have room for all of its blocks before any is written
        ULONG Need[KG_CS_PER_SLOT] = { 0 }, Last[KG_CS_PER_SLOT], i, c;

        for (i = 0; i < R->Count; i++) {
            Need[R->Ent[i].Cs] += 128;
            Last[R->Ent[i].Cs] = i;
        }
        for (c = 0; c < KG_CS_PER_SLOT; c++) {
            if (Need[c] != 0 && KgRingFree(A, R->Slot, c) < Need[c]) {
                R->Result = 2;
                return;
            }
        }
        for (i = 0; i < R->Count; i++) {
            c = R->Ent[i].Cs;
            KgRingWrite(A, R->Slot, c, R->Ent[i].Va, R->Ent[i].Size, R->Fence, (BOOLEAN)(Last[c] == i));
        }
    }
    KeMemoryBarrier();
    MW(DOORBELL(R->Slot + 1), 1);                                                      // all CSs at once
    R->Result = 0;
}

static BOOLEAN KgRunSyncRoutine(PVOID Ctx)
{
    KG_RUNSYNC  *R = (KG_RUNSYNC *)Ctx;
    PKG_ADAPTER  A = R->A;
    KG_PEND     *E;

    switch (R->Op) {
    case 1:
        if (A->PendTail - A->PendHead >= KG_PEND_N) {
            R->Result = 1;                                // cannot happen with dxgkrnl's queue depths
            R->Slot = KG_SLOT_NONE;
        } else if (R->Slot != KG_SLOT_NONE) {
            KgRingSubmit(A, R);
            if (R->Result != 0) {
                InterlockedIncrement(&A->RunRingFull);
                R->Slot = KG_SLOT_NONE;                   // not on the GPU: retire with the queue
            }
        }
        if ((LONG)(R->Fence - A->LastSubmitted) > 0) {
            A->LastSubmitted = R->Fence;
        }
        if (A->PendTail - A->PendHead < KG_PEND_N) {
            E = &A->Pend[A->PendTail % KG_PEND_N];
            E->Fence = R->Fence;
            E->Slot  = R->Slot;
            E->Cs    = R->Cs;
            E->CsMask = BITN(R->Cs);
            if (R->Count != 0 && R->Slot != KG_SLOT_NONE) {   // v0.7.8
                ULONG i, M = 0;

                for (i = 0; i < R->Count; i++) {
                    M |= BITN(R->Ent[i].Cs);
                }
                E->CsMask = M;
                E->Cs     = 0x100 | M;
            }
            A->PendTail++;
            if (R->Slot != KG_SLOT_NONE && A->BusySince == 0) {   // v0.8.0
                A->BusySince = (ULONG64)KeQueryPerformanceCounter(NULL).QuadPart;
            }
        }
        break;
    case 3:
        A->PreemptPending = TRUE;
        A->PreemptFence   = R->Fence;
        break;
    case 4:                                               // reset: everything submitted counts as done
        A->PendHead = A->PendTail;
        A->LastCompleted = A->LastSubmitted;
        break;
    case 5:
        R->Busy = A->BusyTotal;
        if (A->BusySince != 0) {
            R->Busy += (ULONG64)KeQueryPerformanceCounter(NULL).QuadPart - A->BusySince;
        }
        break;
    default:
        break;
    }
    KgRetire(A);
    if (A->RunNotified) {
        A->RunNotified = FALSE;
        A->Dxgk.DxgkCbQueueDpc(A->Dxgk.DeviceHandle);
    }
    return TRUE;
}

static VOID KgRunSync(PKG_ADAPTER A, KG_RUNSYNC *R)
{
    BOOLEAN Ret;

    R->A = A;
    if (!NT_SUCCESS(A->Dxgk.DxgkCbSynchronizeExecution(A->Dxgk.DeviceHandle, KgRunSyncRoutine, R, 0, &Ret))) {
        InterlockedIncrement(&A->SyncFails);
    }
}

static VOID KgPollDpc(PKDPC Dpc, PVOID Ctx, PVOID A1, PVOID A2)
{
    PKG_ADAPTER A = (PKG_ADAPTER)Ctx;
    KG_RUNSYNC  R;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(A1);
    UNREFERENCED_PARAMETER(A2);
    if (A->PendHead == A->PendTail && !A->PreemptPending) {
        return;
    }
    RtlZeroMemory(&R, sizeof(R));
    R.Op = 2;
    KgRunSync(A, &R);
}

// ---- slot management (PASSIVE, RunLock held, Run == TRUE)
static VOID KgSlotStop(PKG_ADAPTER A, ULONG s)
{
    KG_SLOT *S = &A->Slot[s];

    if (S->Started && A->Run && S->CgIn != NULL) {
        M32W(S->CgIn, 0, M32(S->CgIn, 0) & ~7U);          // CSG TERMINATE
        M32W(A->GIn, 0x08, KgToggle(M32(A->GIn, 0x08), M32(A->GOut, 0x08), BITN(s)));
        MW(DOORBELL(0), 1);
        (VOID)KgWaitAck(S->CgIn, S->CgOut, 0, 7U, 100000);
        KgCleanGpuL2(A);                                  // v0.9.1: its memory may belong to somebody else soon
        (VOID)KgAsSetup(A, s + 1, 0);
    }
    S->Started  = FALSE;
    S->Used     = FALSE;
    S->RootPa   = 0;
    S->RootVa   = NULL;
    S->GroupKey = 0;
}

static BOOLEAN KgSlotStart(PKG_ADAPTER A, ULONG s, ULONG64 Root, ULONG GroupKey, PVOID RootVa)
{
    KG_SLOT *S = &A->Slot[s];
    PUCHAR   CgCtl, CsCtl;
    ULONG64  Cores;
    ULONG    Ncores = 0, i, t, c, CsMask = 0;

    CgCtl = (PUCHAR)A->Gi + 0x1000 + A->Gi[5] * s;
    S->CgIn  = KgSecCpu(A, M32(CgCtl, 4));
    S->CgOut = KgSecCpu(A, M32(CgCtl, 8));
    if (S->CgIn == NULL || S->CgOut == NULL || M32(CgCtl, 12) > RUN_SUSP_PAGES * PAGE_SIZE ||
        M32(CgCtl, 20) < KG_CS_PER_SLOT || M32(CgCtl, 24) < 0x0C || M32(CgCtl, 24) > 0x400) {
        InterlockedIncrement(&A->RunSlotFail);
        return FALSE;
    }
    for (c = 0; c < KG_CS_PER_SLOT; c++) {
        CsCtl = CgCtl + 0x40 + M32(CgCtl, 24) * c;        // stream control: + 0x40 + c * stream_stride
        S->CsIn[c]  = KgSecCpu(A, M32(CsCtl, 4));
        S->CsOut[c] = KgSecCpu(A, M32(CsCtl, 8));
        if (S->CsIn[c] == NULL || S->CsOut[c] == NULL) {
            InterlockedIncrement(&A->RunSlotFail);
            return FALSE;
        }
    }
    if (!KgAsSetup(A, s + 1, Root)) {
        InterlockedIncrement(&A->RunSlotFail);
        return FALSE;
    }
    Cores = ((ULONG64)MR(G_SHADER_PRESENT_HI) << 32) | MR(G_SHADER_PRESENT_LO);
    for (i = 0; i < 64; i++) {
        Ncores += (ULONG)((Cores >> i) & 1);
    }
    for (c = 0; c < KG_CS_PER_SLOT; c++) {
        RtlZeroMemory(RUN_IFACE_CPU(A, s, c), 2 * PAGE_SIZE);
        RtlZeroMemory(S->Ring[c].Va, RUN_RING_SIZE);
        S->Insert[c]    = 0;
        S->LastFence[c] = A->LastSubmitted;
        SYNC_WORD(A, s, c) = A->LastSubmitted;            // nothing of this CS is pending
        KeMemoryBarrier();
        M64W(S->CsIn[c], 0x10, KVA_RING(s, c));
        M32W(S->CsIn[c], 0x18, RUN_RING_SIZE);
        M64W(S->CsIn[c], 0x30, RUN_IFACE_VA(s, c));
        M64W(S->CsIn[c], 0x38, RUN_IFACE_VA(s, c) + PAGE_SIZE);
        M32W(S->CsIn[c], 0x04, 1 | ((s + 1) << 8));       // priority 1, doorbell s+1 (shared by the group)
        M32W(S->CsIn[c], 0x0C, 0xFFFFFFFF);
        M32W(S->CsIn[c], 0x00, (M32(S->CsIn[c], 0) & ~(7U | BITN(8) | BITN(10))) | 1 | BITN(8) | BITN(10));
        CsMask |= BITN(c);
    }
    M64W(S->CgIn, 0x20, Cores);
    M64W(S->CgIn, 0x28, Cores);
    M32W(S->CgIn, 0x30, 1);
    M32W(S->CgIn, 0x34, (Ncores & 0xFF) | ((Ncores & 0xFF) << 8) | (1U << 16) | (1U << 28));
    M64W(S->CgIn, 0x40, RUN_SUSP_VA(s));
    M64W(S->CgIn, 0x48, 0);
    M32W(S->CgIn, 0x50, s + 1);                           // address space s+1
    M32W(S->CgIn, 0x04, 0xFFFFFFFF);
    M32W(S->CgIn, 0x08, KgToggle(M32(S->CgIn, 0x08), M32(S->CgOut, 0x08), CsMask));
    M32W(S->CgIn, 0x00, (KgToggle(M32(S->CgIn, 0), M32(S->CgOut, 0), BITN(4)) & ~7U) | 1);
    M32W(A->GIn, 0x08, KgToggle(M32(A->GIn, 0x08), M32(A->GOut, 0x08), BITN(s)));
    MW(DOORBELL(0), 1);
    S->Started = TRUE;                                    // from here KgSlotStop terminates on failure
    t = KgWaitAck(S->CgIn, S->CgOut, 0, 7U | BITN(4), 100000);
    if (t == 0xFFFFFFFF) {
        InterlockedIncrement(&A->RunSlotFail);
        return FALSE;
    }
    for (c = 0; c < KG_CS_PER_SLOT; c++) {
        (VOID)KgWaitAck(S->CsIn[c], S->CsOut[c], 0, 7U, 20000);
    }
    S->Used     = TRUE;
    S->RootPa   = Root;
    S->GroupKey = GroupKey;
    S->RootVa   = RootVa;
    InterlockedIncrement(&A->RunSlotStarts);
    return TRUE;
}

// TRUE when everything placed on the slot has retired.
static BOOLEAN KgSlotIdle(PKG_ADAPTER A, ULONG s)
{
    ULONG c;

    for (c = 0; c < KG_CS_PER_SLOT; c++) {
        if ((LONG)((ULONG)SYNC_WORD(A, s, c) - A->Slot[s].LastFence[c]) < 0) {
            return FALSE;
        }
    }
    return TRUE;
}

// Slot for (root, group): the one already running it, else a free one, else the least recently used idle
// one (stopped and rebound).  Also re-checks root entry 511 (dxgkrnl may have rewritten the root page).
// PASSIVE, RunLock held.
static ULONG KgSlotFor(PKG_ADAPTER A, ULONG64 Root, ULONG GroupKey)
{
    ULONG   s, Pick = KG_SLOT_NONE;
    ULONG64 Oldest = ~0ULL;
    PVOID   RootVa;

    if (!A->Run || Root == 0) {
        return KG_SLOT_NONE;
    }
    A->SlotClock++;
    for (s = 0; s < KG_SLOTS; s++) {
        if (A->Slot[s].Used && A->Slot[s].RootPa == Root && A->Slot[s].GroupKey == GroupKey) {
            if (!KgRootVaValid(A->Slot[s].RootVa, Root)) {
                A->Slot[s].RootVa = KgRootFind(A, Root);  // dxgkrnl remapped the table: look it up again
            }
            if (KgRootVaValid(A->Slot[s].RootVa, Root) &&
                ((volatile ULONG64 *)A->Slot[s].RootVa)[KVA_ROOT_INDEX] != ((ULONG64)A->KPt[0].Pa.QuadPart | 3)) {
                (VOID)KgInstallKernelEntry(A, A->Slot[s].RootVa, Root);
                KgAsFlush(A, s + 1);
            }
            A->Slot[s].LastUse = A->SlotClock;
            return s;
        }
    }
    for (s = 0; s < KG_SLOTS; s++) {
        if (!A->Slot[s].Used) {
            Pick = s;
            break;
        }
        if (A->Slot[s].LastUse < Oldest && KgSlotIdle(A, s)) {
            Oldest = A->Slot[s].LastUse;
            Pick = s;
        }
    }
    if (Pick == KG_SLOT_NONE) {
        InterlockedIncrement(&A->RunNoSlot);
        return KG_SLOT_NONE;
    }
    RootVa = KgRootFind(A, Root);
    if (RootVa == NULL || !KgInstallKernelEntry(A, RootVa, Root)) {
        InterlockedIncrement(&A->RunRootUnknown);
        return KG_SLOT_NONE;
    }
    if (A->Slot[Pick].Used || A->Slot[Pick].Started) {
        KgSlotStop(A, Pick);
    }
    if (!KgSlotStart(A, Pick, Root, GroupKey, RootVa)) {
        KgSlotStop(A, Pick);
        return KG_SLOT_NONE;
    }
    A->Slot[Pick].LastUse = A->SlotClock;
    return Pick;
}

// ---- bring-up / shutdown of the runtime (PASSIVE, system thread, RunLock held)
static VOID KgPollArm(PKG_ADAPTER A, BOOLEAN On)
{
    LARGE_INTEGER Due;

    if (On && !A->PollArmed) {
        Due.QuadPart = -40000;                            // 4 ms
        KeSetTimerEx(&A->PollTimer, Due, 4, &A->PollDpc);
        A->PollArmed = TRUE;
    } else if (!On && A->PollArmed) {
        KeCancelTimer(&A->PollTimer);
        KeFlushQueuedDpcs();
        A->PollArmed = FALSE;
    }
}

static VOID KgCaptureGpuInfo(PKG_ADAPTER A, ULONG64 Freq)
{
    KG_ESC_GPUINFO *G = &A->GpuInfo;
    PUCHAR          CgCtl = (PUCHAR)A->Gi + 0x1000;
    ULONG           i;

    G->Magic = KGES_MAGIC;
    G->Code  = 2;
    G->GpuId = MR(0x000);
    G->GpuRevId = MR(0x280);
    G->CsfId = MR(0x01C);
    G->L2Features = MR(0x004);
    G->CoreFeatures = MR(0x008);
    G->TilerFeatures = MR(0x00C);
    G->MemFeatures = MR(0x010);
    G->MmuFeatures = MR(0x014);
    G->AsPresent = MR(0x018);
    G->ThreadMaxThreads = MR(0x0A0);
    G->ThreadMaxWorkgroupSize = MR(0x0A4);
    G->ThreadMaxBarrierSize = MR(0x0A8);
    G->ThreadFeatures = MR(0x0AC);
    for (i = 0; i < 4; i++) {
        G->TextureFeatures[i] = MR(0x0B0 + 4 * i);
    }
    G->CoherencyFeatures = MR(0x300);
    G->GpuFeaturesLo = MR(0x060);
    G->GpuFeaturesHi = MR(0x064);
    G->ShaderPresentLo = MR(0x100);
    G->ShaderPresentHi = MR(0x104);
    G->TilerPresentLo = MR(0x110);
    G->TilerPresentHi = MR(0x114);
    G->L2PresentLo = MR(0x120);
    G->L2PresentHi = MR(0x124);
    G->CsgCount = A->Gi[4];
    G->CsPerCsg = M32(CgCtl, 20);
    G->CsFeatures = M32(CgCtl + 0x40, 0);
    A->KRegAddr = ((G->CsFeatures & 0xFF) + 1 >= 16) ? ((G->CsFeatures & 0xFF) + 1 - 4) : 124;
    G->SlotsUsable = KG_SLOTS;
    G->CsUsable = KG_CS_PER_SLOT;
    G->VaBits = A->VaBits;
    G->TimestampFreq = Freq;
    G->KernelVaBase = KVA_BASE;
    G->Valid = 1;
}

static ULONG KgRunStart(PKG_ADAPTER A)
{
    PHYSICAL_ADDRESS Pa;
    PUCHAR  Fw = NULL;
    ULONG   FwSize = 0, Ret, t, i, s;
    ULONG64 Cores, Freq;
    ULONG   Mask, Req;

    // Runs with RunLock held (FAST_MUTEX = APC_LEVEL): no file / registry I/O here; KgRunPrep did it.
    A->RunStep = 1;
    if ((A->ResMask & 0xF) != 0xF) {
        return KR_RESOURCES;
    }
    if (A->RunShmemIsRam) {
        return KR_SHMEM;
    }
    Pa.QuadPart = (LONGLONG)PA_MALI;
    A->Mali  = (volatile UCHAR *)MmMapIoSpaceEx(Pa, SZ_MALI, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_GPUEB_PAGE;
    A->Gpueb = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_MBOX_REG;
    A->Mbox  = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_MFG_RPC;
    A->Rpc   = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_SHMEM;
    A->Shmem = (volatile UCHAR *)MmMapIoSpaceEx(Pa, SZ_SHMEM, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_SYS_FDVFS;                 // v0.8.0: optional, the runtime works without them
    A->SysFdvfs = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_SYS_THERM;
    A->SysTherm = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    if (A->Mali == NULL || A->Gpueb == NULL || A->Mbox == NULL || A->Rpc == NULL || A->Shmem == NULL) {
        return KR_MAP_FAIL;
    }
    A->RunStep = 2;
    if ((Rd(A->Rpc, RPC_MFG0_PWR_CON) >> 30) != 3 || Rd(A->Gpueb, GPR(10)) != 1 ||
        (Rd(A->Mbox, MBOX_SEND_STA) & BITN(GPUFREQ_PIN)) != 0 || Rd(A->Shmem, 0) != SHMEM_GPUFREQ_MAGIC) {
        return KR_GPUEB_NOT_READY;
    }
    A->Magic = Rd(A->Gpueb, GPR(13));
    if (A->Magic == 0) {
        A->Magic = (A->D.Magic != 0) ? A->D.Magic : GPUEB_MAGIC_DEFAULT;   // what the self-test used
    }
    A->RunStep = 3;
    Fw     = A->RunFw;
    FwSize = A->RunFwSize;
    if (Fw == NULL) {
        return KR_FW_FILE;
    }
    if (!KgPrepareFirmware(A, Fw, FwSize)) {
        return KR_FW_PARSE;
    }
    A->RunStep = 4;
    if (!KgAlloc(&A->RunIface, (SIZE_T)KG_SLOTS * KG_CS_PER_SLOT * 2 * PAGE_SIZE, 0, 0xFFFFFFFFULL) ||
        !KgAlloc(&A->RunSusp, (SIZE_T)KG_SLOTS * RUN_SUSP_PAGES * PAGE_SIZE, 0, 0xFFFFFFFFULL) ||
        !KgKernelRegionBuild(A)) {
        return KR_NO_MEMORY;
    }
    for (s = 0; s < KG_SLOTS; s++) {
        for (i = 0; i < KG_CS_PER_SLOT * 2; i++) {
            if (!KgPtMap(A, A->PtRoot0, RUN_IFACE_VA(s, 0) + (ULONG64)i * PAGE_SIZE,
                         (ULONG64)A->RunIface.Pa.QuadPart + ((ULONG64)s * KG_CS_PER_SLOT * 2 + i) * PAGE_SIZE,
                         BITN(1))) {
                return KR_NO_MEMORY;
            }
        }
        for (i = 0; i < RUN_SUSP_PAGES; i++) {
            if (!KgPtMap(A, A->PtRoot0, RUN_SUSP_VA(s) + (ULONG64)i * PAGE_SIZE,
                         (ULONG64)A->RunSusp.Pa.QuadPart + ((ULONG64)s * RUN_SUSP_PAGES + i) * PAGE_SIZE, BITN(1))) {
                return KR_NO_MEMORY;
            }
        }
    }

    A->RunStep = 6;
    Ret = KgPowerControl(A, 1);
    A->RunPowerRet = Ret;
    if ((LONG)Ret <= 0) {
        return KR_POWER_FAIL;
    }
    A->RunPowered = TRUE;
    KgSleepMs(2);
    A->RunStep = 7;
    if ((Rd(A->Rpc, RPC_PWR_STATUS) & 3) != 3 || (MR(G_GPU_ID) >> 16) != 0xD830) {
        return KR_GPU_ID;
    }
    MW(G_IRQ_MASK, 0);
    MW(J_IRQ_MASK, 0);
    MW(M_IRQ_MASK, 0);
    MW(G_IRQ_CLR, 0xFFFFFFFF);
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    MW(M_IRQ_CLR, 0xFFFFFFFF);
    A->IrqUsable = KgSetPowered(A, TRUE);
    if (!A->IrqUsable) {
        return KR_RESOURCES;
    }

    A->RunStep = 8;
    MW(G_COMMAND, 0x101);                                 // soft reset
    if (KgPoll(A->Mali, G_IRQ_RAW, BITN(8), BITN(8), 100000) == 0xFFFFFFFF) {
        return KR_RESET;
    }
    MW(G_IRQ_CLR, 0xFFFFFFFF);
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    MW(M_IRQ_CLR, 0xFFFFFFFF);
    A->RunStep = 9;
    MW(G_COHERENCY_ENABLE, 31);                           // no coherency (proven by the self-test)
    MW(G_ASN_HASH(0), 0xB);
    MW(G_ASN_HASH(1), 0xE);
    MW(G_ASN_HASH(2), 0x0);
    MW(G_L2_CONFIG, MR(G_L2_CONFIG) | BITN(24));
    MW(G_L2_PWRON, 1);
    MW(G_L2_PWRON + 4, 0);
    if (KgPoll(A->Mali, G_L2_READY, 1, 1, 100000) == 0xFFFFFFFF) {
        return KR_L2;
    }
    KgFreqBringUp(A);                                     // v0.8.0: the L2 is up = GPUEB has woken the GPU
    A->RunStep = 10;
    if (!KgAsSetup(A, 0, A->PtRoot0)) {
        return KR_AS;
    }
    MW(M_IRQ_CLR, 0xFFFFFFFF);
    MW(G_IRQ_CLR, 0xFFFFFFFF);
    A->RunStep = 11;
    A->Gi = (PULONG)KgSecCpu(A, SHARED_VA);
    if (A->Gi == NULL) {
        return KR_MCU_BOOT;
    }
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    MW(G_MCU_CONTROL, 2);
    for (t = 0; t < 500000; t += 100) {
        if ((MR(J_IRQ_RAW) & BITN(31)) != 0 && M32(A->Gi, 0) != 0) {
            break;
        }
        if (MR(G_MCU_STATUS) >= 2 || MR(M_IRQ_RAW) != 0 || (MR(G_IRQ_RAW) & BITN(0)) != 0) {
            return KR_MCU_BOOT;
        }
        KeStallExecutionProcessor(100);
    }
    // group_num >= 7, group stride sane
    if (t >= 500000 || A->Gi[4] < KG_SLOTS || A->Gi[5] < 0x60 || A->Gi[5] > 0x1000) {
        return KR_MCU_BOOT;
    }
    A->GIn  = KgSecCpu(A, A->Gi[2]);
    A->GOut = KgSecCpu(A, A->Gi[3]);
    if (A->GIn == NULL || A->GOut == NULL) {
        return KR_GLB;
    }
    A->RunStep = 12;
    Cores = ((ULONG64)MR(G_SHADER_PRESENT_HI) << 32) | MR(G_SHADER_PRESENT_LO);
    Freq  = KgCntFrq();
    KgCaptureGpuInfo(A, Freq);
    if (Cores == 0 || Freq == 0) {
        return KR_GLB;
    }
    M64W(A->GIn, 0x18, Cores);
    M32W(A->GIn, 0x10, 2560000);
    M32W(A->GIn, 0x14, KgTimer(Freq, 10000));
    M32W(A->GIn, 0x80, KgTimer(Freq, 800));
    M32W(A->GIn, 0x04, 0);                                // no global interrupts in run mode
    Mask = BITN(1) | BITN(2) | BITN(3);
    Req  = KgToggle(M32(A->GIn, 0) | BITN(7) | BITN(10), M32(A->GOut, 0), Mask);
    M32W(A->GIn, 0, Req);
    MW(DOORBELL(0), 1);
    if (KgWaitAck(A->GIn, A->GOut, 0, Mask, 100000) == 0xFFFFFFFF) {
        return KR_GLB;
    }
    A->RunStep = 13;
    A->Run = TRUE;                                        // before the masks: the ISR must take the run path
    MW(J_IRQ_CLR, 0xFFFFFFFF);
    MW(M_IRQ_CLR, 0xFFFFFFFF);
    MW(J_IRQ_MASK, (1UL << KG_SLOTS) - 1);                // CSG 0..6
    MW(M_IRQ_MASK, 0xFF);                                 // AS 0..7 faults
    KgPollArm(A, TRUE);
    InterlockedIncrement(&A->RunStarts);
    return KR_OK;
}

// Stops the runtime: CSGs terminated, MCU off, address spaces off, L2 off, GPU power off, memory freed.
// Safe after any stage of a failed KgRunStart.  Everything still pending is retired (reported done).
// PASSIVE, RunLock held.
static VOID KgRunStop(PKG_ADAPTER A)
{
    ULONG s;
    KG_RUNSYNC R;

    KgPollArm(A, FALSE);
    if (A->Run) {
        for (s = 0; s < KG_SLOTS; s++) {
            if (A->Slot[s].Started || A->Slot[s].Used) {
                KgSlotStop(A, s);
            }
        }
    }
    A->Run = FALSE;
    if (A->RunPowered && A->Mali != NULL && A->GpuPowered) {
        MW(J_IRQ_MASK, 0);
        MW(G_IRQ_MASK, 0);
        MW(M_IRQ_MASK, 0);
        MW(G_MCU_CONTROL, 0);
        (VOID)KgPoll(A->Mali, G_MCU_STATUS, 0xFFFFFFFF, 0, 100000);
        if ((MR(G_L2_READY) & 1) != 0) {
            KgCleanGpuL2(A);                              // v0.9.1: nothing dirty may survive in the L2
        }
        for (s = 0; s <= KG_SLOTS; s++) {
            MW(AS_BASE(s) + AS_TRANSCFG, AS_TRANSCFG_OFF);
            MW(AS_BASE(s) + AS_TRANSCFG + 4, 0);
            (VOID)KgAsCommand(A, s, AS_CMD_UPDATE);
        }
        MW(G_L2_PWROFF, 1);
        MW(G_L2_PWROFF + 4, 0);
        (VOID)KgPoll(A->Mali, G_L2_READY, 1, 0, 100000);
        MW(G_IRQ_CLR, 0xFFFFFFFF);
        MW(J_IRQ_CLR, 0xFFFFFFFF);
        MW(M_IRQ_CLR, 0xFFFFFFFF);
    }
    if (A->GpuPowered) {
        KgSetPowered(A, FALSE);                           // also waits out a running ISR
    }
    RtlZeroMemory(&R, sizeof(R));
    R.Op = 4;                                             // nothing will execute any more
    KgRunSync(A, &R);
    if (A->RunPowered && A->Mbox != NULL) {
        A->RunPowerOffRet = KgPowerControl(A, 0);
        KgSleepMs(2);
    }
    A->RunPowered = FALSE;
    A->Gi   = NULL;
    A->GIn  = NULL;
    A->GOut = NULL;
    for (s = 0; s < KG_SLOTS; s++) {
        A->Slot[s].CgIn = A->Slot[s].CgOut = NULL;
        RtlZeroMemory(A->Slot[s].CsIn, sizeof(A->Slot[s].CsIn));
        RtlZeroMemory(A->Slot[s].CsOut, sizeof(A->Slot[s].CsOut));
        A->Slot[s].Started = FALSE;
        A->Slot[s].Used = FALSE;
        A->Slot[s].RootPa = 0;
        A->Slot[s].RootVa = NULL;
    }
    KgRunFreeMemory(A);
    KgFreeGpuMemory(A);
    KgUnmapAll(A);
}

// Mode 2: bring the runtime up (RunLock held by the caller).  Result -> A->RunFail (0 = up).
static VOID KgRunUp(PKG_ADAPTER A)
{
    ULONG R;

    A->CacheUse  = A->CacheWant;
    A->CacheFail = 0;
    R = KgRunStart(A);
    if (R != KR_OK && A->CacheUse != 0 && A->RunStep >= 10) {   // v0.9.1: address spaces, firmware, interface
        A->CacheFail = (R << 8) | (A->RunStep & 0xFF);
        KgRunStop(A);
        A->CacheUse = 0;
        R = KgRunStart(A);
    }
    if (R != KR_OK) {
        A->RunFail = (R << 8) | (A->RunStep & 0xFF);
        KgRunStop(A);
        A->D.Result = KR_RUN_FAILED;
    } else {
        A->RunFail = 0;
        A->D.Result = KR_RUN_OK;
    }
}

// v0.7.2: PASSIVE_LEVEL part of a runtime start, done by the thread BEFORE it takes RunLock.  The firmware
// file is read once and kept (paged pool is fine under a FAST_MUTEX); freed when the thread ends.
static VOID KgRunPrep(PKG_ADAPTER A)
{
    if (A->RunFw == NULL) {
        PUCHAR Fw = NULL;
        ULONG  FwSize = 0;
        if (NT_SUCCESS(KgReadFirmware(&Fw, &FwSize))) {
            A->RunFw     = Fw;
            A->RunFwSize = FwSize;
        }
    }
    A->RunShmemIsRam = KgRangeIsRam(PA_SHMEM, SZ_SHMEM);
    if (!A->FreqParamsRead) {                             // v0.8.0: once per start, a live change must survive a TDR
        HANDLE Pk;

        A->FreqControl = 1;
        A->CacheWant   = KGC_ALL;
        A->FreqUser    = KGF_NONE;
        A->FreqMaxTemp = KGF_TEMP_BAD;
        A->FreqFirst   = KGF_NONE;
        if (NT_SUCCESS(KgOpenParams(&Pk))) {
            if (KgRegGet(Pk, L"FreqFirstValid", 0) != 0) {
                A->FreqFirst = KgRegGet(Pk, L"FreqFirstLevel", KGF_NONE);
            }
            A->FreqControl = (KgRegGet(Pk, L"GpuFreqControl", 1) != 0) ? 1 : 0;
            A->FreqUser    = KgRegGet(Pk, L"GpuFreqLevel", KGF_NONE);
            A->CacheWant   = KgRegGet(Pk, L"GpuCache", KGC_ALL) & KGC_ALL;
            ZwClose(Pk);
        }
        A->FreqParamsRead = TRUE;
    }
}

static VOID KgThread(PVOID Ctx)
{
    PKG_ADAPTER   A = (PKG_ADAPTER)Ctx;
    HANDLE        Key;
    ULONG         Sec;
    LARGE_INTEGER T;
    PVOID         Objs[3];
    NTSTATUS      W;
    ULONG64       LastDiag;

    // Let StartDevice finish and dxgkrnl connect the interrupt before the hardware is touched.
    T.QuadPart = -5LL * 1000 * 1000 * 10;
    if (KeWaitForSingleObject(&A->StopEvent, Executive, KernelMode, FALSE, &T) == STATUS_SUCCESS) {
        A->D.Result = KR_STOPPED;
        KgWriteDiag(A, TRUE);
        InterlockedExchange(&A->ThreadDone, 1);
        PsTerminateSystemThread(STATUS_SUCCESS);
    }
    KgPhase(A, 1);
    if (A->Mode >= 1) {
        A->D.Result = KR_NOT_RUN;
        KgWriteDiag(A, TRUE);
        KgPhase(A, 2);
        A->D.Result = KgSelfTest(A);
        KgUnmapAll(A);
        KgWriteDiag(A, TRUE);                            // self-test result on disk before anything else
        KgPhase(A, 3);
        if (A->Mode >= 2) {
            if (A->D.Result == KR_OK && A->D.Target2 == G4_MAGIC2) {
                KgPhase(A, 4);
                KgRunPrep(A);
                ExAcquireFastMutex(&A->RunLock);
                KgRunUp(A);
                ExReleaseFastMutex(&A->RunLock);
                KgWriteDiag(A, TRUE);
                KgPhase(A, (A->D.Result == KR_RUN_OK) ? 5 : 6);
            } else {
                A->RunFail = 0xFF;                       // self-test failed: the runtime is not started
                KgPhase(A, 7);
            }
        }
    } else {
        A->D.Result = KR_SKIPPED_MODE0;
        KgPhase(A, 8);
    }
    KgWriteDiag(A, TRUE);

    // Keep the counters fresh (10 s); clear the boot guard after 60 s of uptime; serve restart and power
    // requests from the reset / power DDIs.  v0.8.0: wakes up once a second to watch the GPU temperature.
    Objs[0] = &A->StopEvent;
    Objs[1] = &A->WorkEvent;
    Objs[2] = &A->FreqEvent;                              // v0.8.0 (3 = THREAD_WAIT_OBJECTS, no wait blocks needed)
    Sec = 0;
    LastDiag = KeQueryInterruptTime();
    for (;;) {
        T.QuadPart = -1LL * 1000 * 1000 * 10;
        InterlockedExchange(&A->ThreadWhere, 10);
        W = KeWaitForMultipleObjects(3, Objs, WaitAny, Executive, KernelMode, FALSE, &T, NULL);
        InterlockedIncrement(&A->ThreadBeats);
        if (W == STATUS_WAIT_0) {
            break;
        }
        if (W == STATUS_WAIT_1 && A->Mode >= 2) {
            InterlockedExchange(&A->ThreadWhere, 11);
            KgRunPrep(A);
            ExAcquireFastMutex(&A->RunLock);
            InterlockedExchange(&A->ThreadWhere, 12);
            if (InterlockedExchange(&A->RunPowerDown, 0) != 0) {
                InterlockedExchange(&A->ThreadWhere, 13);
                KgRunStop(A);
                A->RunFail = 0;
                InterlockedExchange(&A->RunRestart, 0);
            } else if (InterlockedExchange(&A->RunRestart, 0) != 0) {
                InterlockedExchange(&A->ThreadWhere, 13);
                KgRunStop(A);
                InterlockedExchange(&A->ThreadWhere, 14);
                KgRunUp(A);
            }
            ExReleaseFastMutex(&A->RunLock);
            InterlockedExchange(&A->ThreadWhere, 15);
            KgWriteDiag(A, FALSE);
        }
        KgFreqTick(A);                                    // v0.8.0
        if (KeQueryInterruptTime() - LastDiag < 10ULL * 10000000ULL) {
            continue;
        }
        LastDiag = KeQueryInterruptTime();
        Sec += 10;
        InterlockedExchange(&A->ThreadWhere, 15);
        if (Sec == 60 && NT_SUCCESS(KgOpenParams(&Key))) {
            KgRegSet(Key, L"GuardRunning", 0);
            KgRegSet(Key, L"GuardTrips", 0);
            (VOID)ZwFlushKey(Key);
            ZwClose(Key);
        }
        KgWriteDiag(A, (Sec <= 120) ? TRUE : FALSE);   // v0.7.1: uptime breadcrumb flushed for 2 min
    }
    ExAcquireFastMutex(&A->RunLock);
    KgRunStop(A);
    ExReleaseFastMutex(&A->RunLock);
    if (A->RunFw != NULL) {
        ExFreePoolWithTag(A->RunFw, KG_TAG);
        A->RunFw = NULL;
        A->RunFwSize = 0;
    }
    KgWriteDiag(A, TRUE);
    InterlockedExchange(&A->ThreadDone, 1);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID KgStopThread(PKG_ADAPTER A)
{
    if (A->Thread != NULL) {
        KeSetEvent(&A->StopEvent, IO_NO_INCREMENT, FALSE);
        (VOID)KeWaitForSingleObject(A->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(A->Thread);
        A->Thread = NULL;
    }
}

// ================================================================ DDIs: PnP / power
static NTSTATUS APIENTRY KgAddDevice(IN_CONST_PDEVICE_OBJECT PhysicalDeviceObject, OUT_PPVOID MiniportDeviceContext)
{
    PKG_ADAPTER A;

    if (PhysicalDeviceObject == NULL || MiniportDeviceContext == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    A = (PKG_ADAPTER)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KG_ADAPTER), KG_TAG);
    if (A == NULL) {
        return STATUS_NO_MEMORY;
    }
    A->Pdo = (PDEVICE_OBJECT)PhysicalDeviceObject;
    KeInitializeEvent(&A->StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&A->WorkEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&A->FreqEvent, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&A->ShadowLock);
    KeInitializeSpinLock(&A->PendLock);
    KeInitializeSpinLock(&A->RootLock);
    ExInitializeFastMutex(&A->RunLock);
    KeInitializeTimerEx(&A->PollTimer, NotificationTimer);
    KeInitializeDpc(&A->PollDpc, KgPollDpc, A);
    A->VaBits = 47;
    KvInit();
    *MiniportDeviceContext = A;
    return STATUS_SUCCESS;
}

static VOID KgScanResources(PKG_ADAPTER A, PCM_RESOURCE_LIST List)
{
    ULONG i, j;
    PCM_FULL_RESOURCE_DESCRIPTOR Full;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR P;

    A->ResMask = 0;
    if (List == NULL) {
        return;
    }
    Full = List->List;
    for (i = 0; i < List->Count; i++) {
        for (j = 0; j < Full->PartialResourceList.Count; j++) {
            P = &Full->PartialResourceList.PartialDescriptors[j];
            if (P->Type == CmResourceTypeMemory) {
                ULONG64 S = (ULONG64)P->u.Memory.Start.QuadPart;
                ULONG   L = P->u.Memory.Length;
                if (S == PA_MALI && L >= SZ_MALI)            A->ResMask |= BITN(0);
                if (S == PA_GPUEB_PAGE && L >= PAGE_SIZE)    A->ResMask |= BITN(1);
                if (S == PA_MBOX_REG && L >= PAGE_SIZE)      A->ResMask |= BITN(2);
                if (S == PA_MFG_RPC && L >= PAGE_SIZE)       A->ResMask |= BITN(3);
            } else if (P->Type == CmResourceTypeInterrupt) {
                A->ResMask |= BITN(4);
                A->IrqVector = P->u.Interrupt.Vector;
            }
        }
        Full = (PCM_FULL_RESOURCE_DESCRIPTOR)&Full->PartialResourceList.PartialDescriptors[Full->PartialResourceList.Count];
    }
}

static NTSTATUS APIENTRY KgStartDevice(IN_CONST_PVOID MiniportDeviceContext, IN_PDXGK_START_INFO DxgkStartInfo,
                                       IN_PDXGKRNL_INTERFACE DxgkInterface, OUT_PULONG NumberOfVideoPresentSources,
                                       OUT_PULONG NumberOfChildren)
{
    PKG_ADAPTER      A = (PKG_ADAPTER)MiniportDeviceContext;
    DXGK_DEVICE_INFO Info;
    NTSTATUS         St;
    HANDLE           Key, Th;
    ULONG            Running, Trips;
    OBJECT_ATTRIBUTES Oa;

    if (A == NULL || DxgkStartInfo == NULL || DxgkInterface == NULL || NumberOfVideoPresentSources == NULL ||
        NumberOfChildren == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    A->StartInfo = *DxgkStartInfo;
    A->Dxgk      = *DxgkInterface;
    A->TraceN    = 0;
    KgTrace(A, KT_START, 0, STATUS_SUCCESS);
    *NumberOfVideoPresentSources = 0;              // render only
    *NumberOfChildren            = 0;

    // Boot guard + mode
    A->Mode = 1;
    A->VaBits = 47;
    A->ApertureCoherent = 0;
    if (NT_SUCCESS(KgOpenParams(&Key))) {
        A->Mode = KgRegGet(Key, L"Mode", 1);
        A->VaBits = (KgRegGet(Key, L"VaBits48", 0) != 0) ? 48 : 47;
        A->ApertureCoherent = (KgRegGet(Key, L"ApertureCoherent", 0) != 0) ? 1 : 0;
        Running = KgRegGet(Key, L"GuardRunning", 0);
        Trips   = KgRegGet(Key, L"GuardTrips", 0);
        if (Running != 0) {
            // v0.7.1: the previous start never reached 60 s / StopDevice.  Keep its diagnostics, then
            // decide: Windows wrote ShutdownTime after that start = it was a clean restart/shutdown
            // (dxgkrnl does not call StopDevice at shutdown), not a crash.
            ULONG64 GuardT = KgRegGetQ(Key, L"GuardStartTime", 0);
            ULONG64 ShutT  = KgLastCleanShutdown();
            KgSnapshotPrev(Key);
            KgRegSetQ(Key, L"PrevGuardStartTime", GuardT);
            KgRegSetQ(Key, L"PrevShutdownTime", ShutT);
            if (GuardT != 0 && ShutT > GuardT) {
                KgRegSet(Key, L"PrevEnd", 1);             // 1 = clean restart/shutdown
                KgRegSet(Key, L"CleanRestarts", KgRegGet(Key, L"CleanRestarts", 0) + 1);
                Running = 0;
            } else {
                KgRegSet(Key, L"PrevEnd", 2);             // 2 = unclean (crash, hang, forced power-off)
                Trips++;
            }
        }
        {
            LARGE_INTEGER Now;
            KeQuerySystemTimePrecise(&Now);
            KgRegSetQ(Key, L"GuardStartTime", (ULONG64)Now.QuadPart);
        }
        A->GuardTripsAtStart = Trips;
        if (Trips != 0 && A->Mode != 0) {
            // The last start did not reach 60 s (crash, hang or a fast power-off): never run the
            // hardware self-test again on its own. Mode is written back as 0; set it to 1 by hand.
            A->Mode = 0;
            KgRegSet(Key, L"Mode", 0);
            KgRegSet(Key, L"SelfTestAborted", 1);
        }
        KgRegSet(Key, L"GuardTrips", Trips);
        KgRegSet(Key, L"GuardRunning", (Trips >= 3) ? 0 : 1);
        KgRegSet(Key, L"Version", KG_VERSION);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);
        gApertureCoherent = A->ApertureCoherent;
        if (Trips >= 3) {
            return STATUS_UNSUCCESSFUL;             // three unclean starts in a row: stay off (Code 10)
        }
    }

    RtlZeroMemory(&Info, sizeof(Info));
    St = A->Dxgk.DxgkCbGetDeviceInformation(A->Dxgk.DeviceHandle, &Info);
    if (NT_SUCCESS(St)) {
        KgScanResources(A, Info.TranslatedResourceList);
    }
    if ((A->ResMask & BITN(4)) == 0) {
        // Without a connected interrupt DxgkCbSynchronizeExecution fails, fences could never be reported
        // and every submission would end in a TDR: refuse to start instead (Code 10).
        if (NT_SUCCESS(KgOpenParams(&Key))) {
            KgRegSet(Key, L"GuardRunning", 0);
            KgRegSet(Key, L"ResMask", A->ResMask);
            ZwClose(Key);
        }
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    A->LastSubmitted = 0;
    A->LastCompleted = 0;
    A->PendHead      = 0;
    A->PendTail      = 0;
    A->PreemptPending = FALSE;
    A->Started       = TRUE;
    A->StartTime     = KeQueryInterruptTime();
    KeClearEvent(&A->StopEvent);
    A->ThreadDone = 0;
    A->FreqParamsRead = FALSE;                      // v0.8.0: read the parameters again on every start
    A->FreqFoundValid = FALSE;

    InitializeObjectAttributes(&Oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    St = PsCreateSystemThread(&Th, THREAD_ALL_ACCESS, &Oa, NULL, NULL, KgThread, A);
    if (NT_SUCCESS(St)) {
        St = ObReferenceObjectByHandle(Th, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&A->Thread, NULL);
        ZwClose(Th);
        if (!NT_SUCCESS(St)) {
            A->Thread = NULL;
        }
    }
    return STATUS_SUCCESS;                          // the adapter itself never depends on the self-test
}

static NTSTATUS APIENTRY KgStopDevice(IN_CONST_PVOID MiniportDeviceContext)
{
    PKG_ADAPTER A = (PKG_ADAPTER)MiniportDeviceContext;
    HANDLE      Key;
    BOOLEAN     Aborted;

    if (A == NULL) {
        return STATUS_SUCCESS;
    }
    KgTrace(A, KT_STOP, 0, STATUS_SUCCESS);
    KvShutdown();                                   // v0.9.0
    KgStopThread(A);
    // A stop within 15 s of StartDevice means dxgkrnl aborted the adapter start (v0.1 black screen,
    // v0.2 boot hang).  One such abort disables the service for the next boot (Start = 4) so a failing
    // adapter start can cost at most one bad boot; install/mode scripts set Start back to 3.
    Aborted = (A->Started && KeQueryInterruptTime() - A->StartTime < 15ULL * 10000000ULL) ? TRUE : FALSE;
    A->Started = FALSE;
    if (NT_SUCCESS(KgOpenParams(&Key))) {
        KgRegSet(Key, L"GuardRunning", 0);
        KgRegSet(Key, L"GuardTrips", 0);
        KgRegSet(Key, L"Phase", 9);
        if (Aborted) {
            KgRegSet(Key, L"StartAborts", KgRegGet(Key, L"StartAborts", 0) + 1);
            KgRegSet(Key, L"DisabledByAbort", 1);
        }
        KgRegSet(Key, L"QaiUnknown", (ULONG)A->QaiUnknown);
        KgRegSet(Key, L"QaiLastUnknown", A->QaiLastUnknown);
        KgWriteTrace(A, Key);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);
    }
    if (Aborted) {
        KgSetServiceStart(4);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgRemoveDevice(IN_CONST_PVOID MiniportDeviceContext)
{
    PKG_ADAPTER A = (PKG_ADAPTER)MiniportDeviceContext;

    if (A != NULL) {
        KvShutdown();
        KgStopThread(A);
        ExFreePoolWithTag(A, KG_TAG);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgDispatchIoRequest(IN_CONST_PVOID MiniportDeviceContext, IN_ULONG VidPnSourceId,
                                             IN_PVIDEO_REQUEST_PACKET VideoRequestPacket)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(VidPnSourceId);
    UNREFERENCED_PARAMETER(VideoRequestPacket);
    return STATUS_NOT_SUPPORTED;
}

// Runs at device IRQL. Touches the GPU only while the self-test has it powered.
static BOOLEAN APIENTRY KgInterruptRoutine(IN_CONST_PVOID MiniportDeviceContext, IN_ULONG MessageNumber)
{
    PKG_ADAPTER A = (PKG_ADAPTER)MiniportDeviceContext;
    ULONG       Job, Gpu, Mmu;

    UNREFERENCED_PARAMETER(MessageNumber);
    if (A == NULL || A->GpuPowered == 0 || A->Mali == NULL) {
        return FALSE;
    }
    if (A->Run) {
        if (KgRunIsr(A)) {
            A->IsrCount++;
            return TRUE;
        }
        return FALSE;
    }
    Job = Rd(A->Mali, J_IRQ_STATUS);
    Gpu = Rd(A->Mali, G_IRQ_STATUS);
    Mmu = Rd(A->Mali, M_IRQ_STATUS);
    if ((Job | Gpu | Mmu) == 0) {
        return FALSE;
    }
    if (Job != 0) { Wr(A->Mali, J_IRQ_CLR, Job); A->IsrJob++; A->IsrLastJob = (LONG)Job; }
    if (Gpu != 0) { Wr(A->Mali, G_IRQ_CLR, Gpu); }
    if (Mmu != 0) { Wr(A->Mali, M_IRQ_CLR, Mmu); }
    A->IsrCount++;
    if (A->IsrCount > 100000) {                      // never expected: shut every source off
        Wr(A->Mali, J_IRQ_MASK, 0);
        Wr(A->Mali, G_IRQ_MASK, 0);
        Wr(A->Mali, M_IRQ_MASK, 0);
        A->IsrStorm = 1;
    }
    return TRUE;
}

static VOID APIENTRY KgDpcRoutine(IN_CONST_PVOID MiniportDeviceContext)
{
    PKG_ADAPTER A = (PKG_ADAPTER)MiniportDeviceContext;

    if (A == NULL) {
        return;
    }
    InterlockedIncrement(&A->Dpcs);
    A->Dxgk.DxgkCbNotifyDpc(A->Dxgk.DeviceHandle);
}

static NTSTATUS APIENTRY KgQueryChildRelations(IN_CONST_PVOID MiniportDeviceContext,
                                               INOUT_PDXGK_CHILD_DESCRIPTOR ChildRelations,
                                               IN_ULONG ChildRelationsSize)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    if (ChildRelations != NULL && ChildRelationsSize != 0) {
        RtlZeroMemory(ChildRelations, ChildRelationsSize);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgQueryChildStatus(IN_CONST_PVOID MiniportDeviceContext, INOUT_PDXGK_CHILD_STATUS ChildStatus,
                                            IN_BOOLEAN NonDestructiveOnly)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(ChildStatus);
    UNREFERENCED_PARAMETER(NonDestructiveOnly);
    return STATUS_INVALID_PARAMETER;                // there are no children
}

static NTSTATUS APIENTRY KgQueryDeviceDescriptor(IN_CONST_PVOID MiniportDeviceContext, IN_ULONG ChildUid,
                                                 INOUT_PDXGK_DEVICE_DESCRIPTOR DeviceDescriptor)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(ChildUid);
    UNREFERENCED_PARAMETER(DeviceDescriptor);
    return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
}

// Mode 2: adapter D3 -> the runtime is stopped (GPU powered off) before returning; D0 -> restarted by the
// thread.  Modes 0/1: the GPU is only powered inside the self-test.
static NTSTATUS APIENTRY KgSetPowerState(IN_CONST_PVOID MiniportDeviceContext, IN_ULONG DeviceUid,
                                         IN_DEVICE_POWER_STATE DevicePowerState, IN_POWER_ACTION ActionType)
{
    PKG_ADAPTER A = (PKG_ADAPTER)MiniportDeviceContext;

    UNREFERENCED_PARAMETER(ActionType);
    if (A == NULL || DeviceUid != DISPLAY_ADAPTER_HW_ID || A->Mode < 2 || A->Thread == NULL ||
        KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return STATUS_SUCCESS;
    }
    if (DevicePowerState > PowerDeviceD0) {
        ExAcquireFastMutex(&A->RunLock);
        KgRunStop(A);
        ExReleaseFastMutex(&A->RunLock);
    } else if (DevicePowerState == PowerDeviceD0 && !A->Run && A->RunFail == 0 && A->D.Result == KR_RUN_OK) {
        InterlockedExchange(&A->RunRestart, 1);
        KeSetEvent(&A->WorkEvent, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

static VOID APIENTRY KgResetDevice(IN_CONST_PVOID MiniportDeviceContext)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext); // called at bugcheck time: touch nothing
}

static VOID APIENTRY KgUnload(VOID)
{
}

// ================================================================ DDIs: adapter info
#define KG_APERTURE_BASE  0xC0000000LL
#define KG_APERTURE_SIZE  ((SIZE_T)1024 * 1024 * 1024)

// v0.7: CacheCoherent follows Parameters\ApertureCoherent (default 0): the Mali is not IO-coherent here,
// so CPU mappings of aperture allocations must be write-combined, which VidMm does for a non-coherent
// segment.  v0.6 reported 1 (nothing executed then).  gApertureCoherent: see the globals.

static VOID KgFillAperture3(DXGK_SEGMENTDESCRIPTOR3 *D)
{
    D->BaseAddress.QuadPart = KG_APERTURE_BASE;
    D->Size                 = KG_APERTURE_SIZE;
    D->CommitLimit          = KG_APERTURE_SIZE;
    D->Flags.Aperture       = 1;
    D->Flags.CpuVisible     = 0;
    D->Flags.CacheCoherent  = gApertureCoherent;
}

static NTSTATUS KgQueryAdapterInfoImpl(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_QUERYADAPTERINFO pQAI)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;

    if (A == NULL || pQAI == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if ((ULONG)pQAI->Type == 47) {                  // DXGKQAITYPE_64BITONLYCAPS (newer than the 16299 headers)
        // DXGK_64_BIT_ONLY_CAPS { UINT SupportsOnly64Bit : 1; ... }: answered all zero (not 64-bit only),
        // as Triton does on 26100; 32-bit apps simply find no WOW UMD and fall back.
        if (pQAI->pOutputData == NULL || pQAI->OutputDataSize < sizeof(UINT)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        RtlZeroMemory(pQAI->pOutputData, pQAI->OutputDataSize);
        return STATUS_SUCCESS;
    }
    if ((ULONG)pQAI->Type == 24 || (ULONG)pQAI->Type == 25 || (ULONG)pQAI->Type == 26) {
        // 24 NODEPERFDATA: in = node ordinal | physical adapter index << 16;  25/26: in = physical adapter
        // index.  One node (ordinal 0) on one physical adapter (index 0).  dxgkrnl asks at most every
        // 450 ms per node and keeps its own copy in between.
        ULONG  In, Need;

        if (pQAI->pInputData == NULL || pQAI->InputDataSize < sizeof(ULONG)) {
            return STATUS_INVALID_PARAMETER;
        }
        In = *(const ULONG UNALIGNED *)pQAI->pInputData;
        if ((ULONG)pQAI->Type == 24) {
            if ((In & 0xFFFF) != 0 || (In >> 16) != 0) {
                return STATUS_INVALID_PARAMETER;
            }
            Need = sizeof(KG_NODE_PERFDATA);
        } else {
            if (In != 0) {
                return STATUS_INVALID_PARAMETER;
            }
            Need = ((ULONG)pQAI->Type == 25) ? sizeof(KG_ADAPTER_PERFDATA) : sizeof(KG_ADAPTER_PERFDATACAPS);
        }
        if (pQAI->pOutputData == NULL || pQAI->OutputDataSize < Need) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        RtlZeroMemory(pQAI->pOutputData, Need);
        if ((ULONG)pQAI->Type == 24 && A->Run) {                       // v0.8.0: at most one second old
            KG_NODE_PERFDATA *N = (KG_NODE_PERFDATA *)pQAI->pOutputData;

            N->Frequency      = (ULONGLONG)A->FreqLive.OutStackKHz * 1000;
            N->MaxFrequency   = (ULONGLONG)A->FreqMaxKHz * 1000;
            N->MaxFrequencyOC = N->MaxFrequency;
            N->Voltage        = A->FreqLive.VStack / 100;
        }
        if ((ULONG)pQAI->Type == 25) {
            KG_ADAPTER_PERFDATA *P = (KG_ADAPTER_PERFDATA *)pQAI->pOutputData;

            P->PowerStateOverride = (A->GpuPowered != 0) ? 1 : 0;
            if (A->Run && KgTempOk(A->FreqLive.TempC) && A->FreqLive.TempC > 0) {
                P->Temperature = (ULONG)A->FreqLive.TempC * 10;
            }
        }
        InterlockedIncrement(&A->PerfQueries);
        return STATUS_SUCCESS;
    }
    switch (pQAI->Type) {
    case DXGKQAITYPE_DRIVERCAPS: {
        DXGK_DRIVERCAPS *C = (DXGK_DRIVERCAPS *)pQAI->pOutputData;

        // The buffer is sized by dxgkrnl for the registered interface version: never compare against a
        // compile-time sizeof (a known Code 43); only fields present since WDDM 1.3 are written.
        if (C == NULL || pQAI->OutputDataSize < FIELD_OFFSET(DXGK_DRIVERCAPS, SupportSurpriseRemovalInHibernation) + 1) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        RtlZeroMemory(C, pQAI->OutputDataSize);
        C->HighestAcceptableAddress.QuadPart = -1LL;   // v0.5: as every known-good driver (a low value fails the load)
        C->InterruptMessageNumber            = 0;
        C->SchedulingCaps.MultiEngineAware   = 1;
        C->SchedulingCaps.PreemptionAware    = 1;
        C->GpuEngineTopology.NbAsymetricProcessingNodes = 1;
        C->WDDMVersion                       = DXGKDDI_WDDMv2_2;
        C->MaxQueuedFlipOnVSync              = 1;
        C->MemoryManagementCaps.VirtualAddressingSupported = 1;   // WDDM 2.0 GpuMmu model
        C->MemoryManagementCaps.GpuMmuSupported            = 1;
        C->PreemptionCaps.GraphicsPreemptionGranularity = D3DKMDT_GRAPHICS_PREEMPTION_NONE;
        C->PreemptionCaps.ComputePreemptionGranularity  = D3DKMDT_COMPUTE_PREEMPTION_NONE;
        C->FlipCaps.FlipOnVSyncMmIo          = 1;
        C->SupportNonVGA                     = FALSE;
        C->SupportSmoothRotation             = FALSE;
        C->SupportPerEngineTDR               = FALSE;
        C->SupportDirectFlip                 = FALSE;
        C->SupportMultiPlaneOverlay          = FALSE;
        C->SupportRuntimePowerManagement     = FALSE;
        C->SupportSurpriseRemovalInHibernation = FALSE;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_QUERYSEGMENT3: {
        DXGK_QUERYSEGMENTOUT3 *Q = (DXGK_QUERYSEGMENTOUT3 *)pQAI->pOutputData;

        if (Q == NULL || pQAI->OutputDataSize < sizeof(DXGK_QUERYSEGMENTOUT3)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Q->pSegmentDescriptor == NULL) {
            Q->NbSegment = 1;                        // first call: count only
            return STATUS_SUCCESS;
        }
        RtlZeroMemory(&Q->pSegmentDescriptor[0], sizeof(DXGK_SEGMENTDESCRIPTOR3));
        Q->NbSegment                   = 1;
        Q->PagingBufferSegmentId       = 0;          // paging buffers in system memory (aperture = 0x7E)
        Q->PagingBufferSize            = 16 * PAGE_SIZE;
        Q->PagingBufferPrivateDataSize = 0;
        KgFillAperture3(&Q->pSegmentDescriptor[0]);
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_QUERYSEGMENT4: {
        DXGK_QUERYSEGMENTOUT4 *Q = (DXGK_QUERYSEGMENTOUT4 *)pQAI->pOutputData;
        DXGK_SEGMENTDESCRIPTOR4 *D;

        if (Q == NULL || pQAI->OutputDataSize < sizeof(DXGK_QUERYSEGMENTOUT4)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (Q->NbSegment == 0 || Q->pSegmentDescriptor == NULL) {
            Q->NbSegment = 1;                        // first call: count only, touch nothing else
            return STATUS_SUCCESS;
        }
        // dxgkrnl owns the element stride of the descriptor array: never write past it
        if (Q->SegmentDescriptorStride < sizeof(DXGK_SEGMENTDESCRIPTOR4)) {
            return STATUS_INVALID_PARAMETER;
        }
        Q->NbSegment                   = 1;
        Q->PagingBufferSegmentId       = 0;
        Q->PagingBufferSize            = 16 * PAGE_SIZE;
        Q->PagingBufferPrivateDataSize = 0;
        RtlZeroMemory(Q->pSegmentDescriptor, Q->SegmentDescriptorStride);
        D = (DXGK_SEGMENTDESCRIPTOR4 *)Q->pSegmentDescriptor;
        D->BaseAddress.QuadPart = KG_APERTURE_BASE;
        D->Size                 = KG_APERTURE_SIZE;
        D->CommitLimit          = KG_APERTURE_SIZE;
        D->Flags.Aperture       = 1;
        D->Flags.CpuVisible     = 0;
        D->Flags.CacheCoherent  = gApertureCoherent;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_GPUMMUCAPS: {
        DXGK_GPUMMUCAPS *G = (DXGK_GPUMMUCAPS *)pQAI->pOutputData;

        if (G == NULL || pQAI->OutputDataSize < sizeof(DXGK_GPUMMUCAPS)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        RtlZeroMemory(G, sizeof(*G));
        // Mali AArch64 4 KB tables: 4 levels x 9 bits, 4 KB tables of 512 8-byte entries in system memory,
        // written by the CPU (UPDATE_PAGE_TABLE).  v0.7: dxgkrnl gets a 47-bit VA (root level 8 bits):
        // root entry 511 is the driver's (ring buffers, fences).  No coherent memory, and no "zero" PTE
        // bit (dxgkrnl then backs zero pages with a real zeroed page).
        G->ExplicitPageTableInvalidation = 1;
        G->CacheCoherentMemorySupported  = A->ApertureCoherent;
        G->ZeroInPteSupported            = 0;
        G->PageTableUpdateMode           = DXGK_PAGETABLEUPDATE_CPU_VIRTUAL;
        G->VirtualAddressBitCount        = A->VaBits;
        G->PageTableLevelCount           = 4;
        G->LeafPageTableSizeFor64KPagesInBytes = 0;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_PAGETABLELEVELDESC: {
        DXGK_QUERYPAGETABLELEVELDESCIN *In = (DXGK_QUERYPAGETABLELEVELDESCIN *)pQAI->pInputData;
        DXGK_PAGE_TABLE_LEVEL_DESC     *L  = (DXGK_PAGE_TABLE_LEVEL_DESC *)pQAI->pOutputData;

        if (In == NULL || L == NULL || pQAI->InputDataSize < sizeof(*In) || pQAI->OutputDataSize < sizeof(*L)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (In->LevelIndex >= 4) {
            return STATUS_INVALID_PARAMETER;
        }
        RtlZeroMemory(L, sizeof(*L));
        // level 0 = leaf (4 KB pages) .. level 3 = root (VA bits 47:39)
        L->PageTableIndexBitCount          = (In->LevelIndex == 3) ? (A->VaBits - 39) : 9;
        L->PageTableSegmentId              = 0;      // system memory
        L->PagingProcessPageTableSegmentId = 0;
        L->PageTableSizeInBytes            = PAGE_SIZE;
        L->PageTableAlignmentInBytes       = PAGE_SIZE;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_PHYSICALADAPTERCAPS: {
        DXGK_PHYSICALADAPTERCAPS *P = (DXGK_PHYSICALADAPTERCAPS *)pQAI->pOutputData;

        // sized for the registered version: require only the 2.0 fields, zero what was given
        if (P == NULL || pQAI->InputDataSize < sizeof(DXGK_QUERYPHYSICALADAPTERCAPSIN) ||
            pQAI->OutputDataSize < FIELD_OFFSET(DXGK_PHYSICALADAPTERCAPS, Flags) + sizeof(DXGK_PHYSICALADAPTERFLAGS)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        RtlZeroMemory(P, pQAI->OutputDataSize);
        P->NumExecutionNodes         = 1;
        P->PagingNodeIndex           = 0;
        P->DxgkPhysicalAdapterHandle = A->Dxgk.DeviceHandle;   // must be dxgkrnl's own handle
        P->Flags.GpuMmuSupported     = 1;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_HISTORYBUFFERPRECISION: {
        DXGKARG_HISTORYBUFFERPRECISION *H = (DXGKARG_HISTORYBUFFERPRECISION *)pQAI->pOutputData;

        if (H == NULL || pQAI->OutputDataSize < sizeof(*H)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        RtlZeroMemory(H, sizeof(*H));
        H->PrecisionBits = 64;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION: {
        if (pQAI->pOutputData == NULL || pQAI->OutputDataSize < sizeof(UINT)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        RtlZeroMemory(pQAI->pOutputData, pQAI->OutputDataSize);   // no display extension caps
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_UMDRIVERPRIVATE: {
        KG_UMD_INFO *U = (KG_UMD_INFO *)pQAI->pOutputData;

        if (U == NULL || pQAI->OutputDataSize < sizeof(KG_UMD_INFO)) {
            return STATUS_BUFFER_TOO_SMALL;
        }
        RtlZeroMemory(U, sizeof(*U));
        U->Magic           = 0x504C474BUL;     // "KGLP"
        U->Version         = KG_VERSION;
        U->GpuId           = A->D.GpuId;
        U->ShaderPresentLo = A->D.ShaderLo;
        U->SelfTestResult  = A->D.Result;
        U->RunState        = A->Run ? 1 : 0;
        U->VaBits          = A->VaBits;
        U->Flags           = 3;
        return STATUS_SUCCESS;
    }
    default:
        InterlockedIncrement(&A->QaiUnknown);       // recorded so a refused query is visible
        A->QaiLastUnknown = (ULONG)pQAI->Type;
        return STATUS_NOT_SUPPORTED;
    }
}

// ================================================================ DDIs: devices, contexts, allocations
static NTSTATUS APIENTRY KgCreateDevice(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_CREATEDEVICE pCreateDevice)
{
    PKG_DEVICE D;

    if (hAdapter == NULL || pCreateDevice == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    D = (PKG_DEVICE)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KG_DEVICE), KG_TAG);
    if (D == NULL) {
        return STATUS_NO_MEMORY;
    }
    D->Adapter   = (PKG_ADAPTER)hAdapter;
    D->hRtDevice = pCreateDevice->hDevice;
    pCreateDevice->hDevice = D;                     // pInfo (union with Flags) is left alone
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgDestroyDevice(IN_CONST_HANDLE hDevice)
{
    if (hDevice != NULL) {
        KvDeviceGone((PVOID)hDevice);               // v0.9.0: closes the video this device has opened
        ExFreePoolWithTag((PVOID)hDevice, KG_TAG);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgCreateContext(IN_CONST_HANDLE hDevice, INOUT_PDXGKARG_CREATECONTEXT pCreateContext)
{
    PKG_DEVICE  D = (PKG_DEVICE)hDevice;
    PKG_CONTEXT C;

    if (D == NULL || pCreateContext == NULL || pCreateContext->NodeOrdinal != 0) {
        return STATUS_INVALID_PARAMETER;
    }
    C = (PKG_CONTEXT)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KG_CONTEXT), KG_TAG);
    if (C == NULL) {
        return STATUS_NO_MEMORY;
    }
    C->Device      = D;
    C->NodeOrdinal = pCreateContext->NodeOrdinal;
    C->RootPa      = 0;
    C->System      = pCreateContext->Flags.SystemContext ? TRUE : FALSE;
    C->CsIndex     = 0;
    C->GroupKey    = 0;
    C->Multi       = FALSE;
    if (pCreateContext->pPrivateDriverData != NULL && pCreateContext->PrivateDriverDataSize >= sizeof(KGCX_PRIV)) {
        const KGCX_PRIV *X = (const KGCX_PRIV *)pCreateContext->pPrivateDriverData;

        if (X->Magic == KGCX_MAGIC && X->CsIndex < KG_CS_PER_SLOT) {
            C->CsIndex  = X->CsIndex;
            C->GroupKey = X->GroupKey;
        } else if (X->Magic == KGCX_MAGIC && X->CsIndex == KGCX_CS_MULTI) {
            C->Multi    = TRUE;
            C->GroupKey = X->GroupKey;
        }
    }
    pCreateContext->hContext                             = C;
    pCreateContext->ContextInfo.DmaBufferSize            = 64 * 1024;
    pCreateContext->ContextInfo.DmaBufferSegmentSet      = 0x1;         // aperture segment 1 (0 = 0x3B on 26100)
    pCreateContext->ContextInfo.DmaBufferPrivateDataSize = KG_DMA_PRIV_SIZE;   // v0.7.8 (was 64)
    pCreateContext->ContextInfo.AllocationListSize       = DXGK_ALLOCATION_LIST_SIZE_GDICONTEXT;
    pCreateContext->ContextInfo.PatchLocationListSize    = DXGK_ALLOCATION_LIST_SIZE_GDICONTEXT;
    InterlockedIncrement(&D->Adapter->Contexts);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgDestroyContext(IN_CONST_HANDLE hContext)
{
    if (hContext != NULL) {
        ExFreePoolWithTag((PVOID)hContext, KG_TAG);
    }
    return STATUS_SUCCESS;
}

// v0.7.5: CreateAllocation -> OpenAllocation(Create) hand-over, keyed by the calling thread
static VOID KgPendSet(PKG_ADAPTER A, PKG_ALLOC *K, ULONG Count)
{
    PKTHREAD Me = KeGetCurrentThread();
    KIRQL    Old;
    ULONG    i, Slot = KG_PENDOPEN_N;

    KeAcquireSpinLock(&A->PendLock, &Old);
    for (i = 0; i < KG_PENDOPEN_N; i++) {
        if (A->PendOpen[i].Thread == Me) {
            Slot = i;
            break;
        }
    }
    if (Slot == KG_PENDOPEN_N && Count == 0) {       // nothing of this thread to clear
        KeReleaseSpinLock(&A->PendLock, Old);
        return;
    }
    if (Slot == KG_PENDOPEN_N) {
        for (i = 0; i < KG_PENDOPEN_N; i++) {
            if (A->PendOpen[i].Thread == NULL) {
                Slot = i;
                break;
            }
        }
    }
    if (Slot == KG_PENDOPEN_N) {                     // all busy: replace the oldest
        Slot = A->PendOpenNext % KG_PENDOPEN_N;
        A->PendOpenNext++;
    }
    if (Count == 0) {
        A->PendOpen[Slot].Thread = NULL;
        A->PendOpen[Slot].Count  = 0;
    } else {
        if (Count > KG_PENDOPEN_ALLOCS) {
            Count = KG_PENDOPEN_ALLOCS;
        }
        A->PendOpen[Slot].Thread = Me;
        A->PendOpen[Slot].Count  = Count;
        for (i = 0; i < Count; i++) {
            A->PendOpen[Slot].K[i] = K[i];
        }
    }
    KeReleaseSpinLock(&A->PendLock, Old);
}

// copies (and frees) the calling thread's pending record; returns its count (0 = none)
static ULONG KgPendTake(PKG_ADAPTER A, PKG_ALLOC *K)
{
    PKTHREAD Me = KeGetCurrentThread();
    KIRQL    Old;
    ULONG    i, j, Count = 0;

    KeAcquireSpinLock(&A->PendLock, &Old);
    for (i = 0; i < KG_PENDOPEN_N; i++) {
        if (A->PendOpen[i].Thread == Me) {
            Count = A->PendOpen[i].Count;
            for (j = 0; j < Count; j++) {
                K[j] = A->PendOpen[i].K[j];
            }
            A->PendOpen[i].Thread = NULL;
            A->PendOpen[i].Count  = 0;
            break;
        }
    }
    KeReleaseSpinLock(&A->PendLock, Old);
    return Count;
}

// v0.7: allocations described by a KGAL_PRIV block (kmtest, PanVK): one linear buffer each, placed in the
// aperture segment (system pages, GPU VA through the page tables), CPU visible when asked for.  Anything
// else is refused (returned to the caller: never a scheduler path).
static NTSTATUS APIENTRY KgCreateAllocation(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_CREATEALLOCATION pCreateAllocation)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    UINT        i, j;

    if (A == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    InterlockedIncrement(&A->AllocCalls);
    KgPendSet(A, NULL, 0);                           // v0.7.5: nothing stale for this thread
    if (pCreateAllocation == NULL || pCreateAllocation->NumAllocations == 0 ||
        pCreateAllocation->pAllocationInfo == NULL) {
        A->AllocWhy = 1;
        InterlockedIncrement(&A->AllocRefused);
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < pCreateAllocation->NumAllocations; i++) {
        DXGK_ALLOCATIONINFO *I = &pCreateAllocation->pAllocationInfo[i];
        const KGAL_PRIV     *P = (const KGAL_PRIV *)I->pPrivateDriverData;
        PKG_ALLOC            K;

        if (P == NULL || I->PrivateDriverDataSize < sizeof(KGAL_PRIV) || P->Magic != KGAL_MAGIC ||
            P->Size == 0 || P->Size > (1ULL << 32)) {
            for (j = 0; j < i; j++) {
                ExFreePoolWithTag(pCreateAllocation->pAllocationInfo[j].hAllocation, KG_TAG);
                pCreateAllocation->pAllocationInfo[j].hAllocation = NULL;
            }
            A->AllocWhy = 2;
            InterlockedIncrement(&A->AllocRefused);
            return STATUS_INVALID_PARAMETER;
        }
        K = (PKG_ALLOC)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KG_ALLOC), KG_TAG);
        if (K == NULL) {
            for (j = 0; j < i; j++) {
                ExFreePoolWithTag(pCreateAllocation->pAllocationInfo[j].hAllocation, KG_TAG);
                pCreateAllocation->pAllocationInfo[j].hAllocation = NULL;
            }
            A->AllocWhy = 3;
            InterlockedIncrement(&A->AllocRefused);
            return STATUS_NO_MEMORY;
        }
        K->Magic = KGAL_MAGIC;
        K->Flags = P->Flags;
        K->Size  = (P->Size + PAGE_SIZE - 1) & ~(ULONG64)(PAGE_SIZE - 1);
        I->Alignment                = PAGE_SIZE;
        I->Size                     = (SIZE_T)K->Size;
        I->PitchAlignedSize         = 0;
        I->HintedBank.Value         = 0;
        I->PreferredSegment.Value   = 0;
        I->SupportedReadSegmentSet  = 1;              // segment 1 = the aperture
        I->SupportedWriteSegmentSet = 1;
        I->EvictionSegmentSet       = 0;
        I->PhysicalAdapterIndex     = 0;
        I->hAllocation              = K;
        I->FlagsWddm2.Value         = 0;
        I->FlagsWddm2.CpuVisible    = (P->Flags & KGAL_F_CPU_VISIBLE) ? 1 : 0;
        I->pAllocationUsageHint     = NULL;
        I->AllocationPriority       = D3DDDI_ALLOCATIONPRIORITY_NORMAL;
        InterlockedIncrement(&A->Allocs);
    }
    {
        PKG_ALLOC Made[KG_PENDOPEN_ALLOCS];
        ULONG     n = (pCreateAllocation->NumAllocations > KG_PENDOPEN_ALLOCS) ? KG_PENDOPEN_ALLOCS
                                                                             : pCreateAllocation->NumAllocations;

        for (i = 0; i < n; i++) {
            Made[i] = (PKG_ALLOC)pCreateAllocation->pAllocationInfo[i].hAllocation;
        }
        KgPendSet(A, Made, n);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgDestroyAllocation(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_DESTROYALLOCATION pDestroyAllocation)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    UINT        i;

    if (A != NULL) {
        InterlockedIncrement(&A->DestroyAllocCalls);
    }
    if (pDestroyAllocation == NULL || pDestroyAllocation->pAllocationList == NULL) {
        return STATUS_SUCCESS;
    }
    for (i = 0; i < pDestroyAllocation->NumAllocations; i++) {
        PKG_ALLOC K = (PKG_ALLOC)pDestroyAllocation->pAllocationList[i];

        if (K != NULL && K->Magic == KGAL_MAGIC) {
            K->Magic = 0;
            ExFreePoolWithTag(K, KG_TAG);
            if (A != NULL) {
                InterlockedDecrement(&A->Allocs);
            }
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgDescribeAllocation(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_DESCRIBEALLOCATION pDescribeAllocation)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pDescribeAllocation);
    return STATUS_NOT_SUPPORTED;                     // no primaries / shared surfaces yet
}

static NTSTATUS APIENTRY KgGetStandardAllocationDriverData(IN_CONST_HANDLE hAdapter,
                                                           INOUT_PDXGKARG_GETSTANDARDALLOCATIONDRIVERDATA pData)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pData);
    return STATUS_NOT_SUPPORTED;
}

// Called for every allocation a device uses (also its own): the device-specific handle is the allocation.
// v0.7.5: the allocations come from the CreateAllocation call just before (KgPendTake), not from
// DxgkCbGetHandleData (refused for WDDM 2 drivers: "WDDM2 driver calls WDDM1.x DDI!").
static NTSTATUS APIENTRY KgOpenAllocation(IN_CONST_HANDLE hDevice, IN_CONST_PDXGKARG_OPENALLOCATION pOpenAllocation)
{
    PKG_DEVICE D = (PKG_DEVICE)hDevice;
    PKG_ALLOC  Made[KG_PENDOPEN_ALLOCS];
    ULONG      Count;
    UINT       i;

    if (D == NULL || D->Adapter == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    InterlockedIncrement(&D->Adapter->OpenCalls);
    if (pOpenAllocation == NULL || pOpenAllocation->pOpenAllocation == NULL) {
        D->Adapter->OpenWhy = 1;
        InterlockedIncrement(&D->Adapter->OpenFails);
        return STATUS_INVALID_PARAMETER;
    }
    if (!pOpenAllocation->Flags.Create) {
        D->Adapter->OpenWhy = 4;                     // open of an existing (shared) allocation: not supported
        InterlockedIncrement(&D->Adapter->OpenFails);
        return STATUS_NOT_SUPPORTED;
    }
    Count = KgPendTake(D->Adapter, Made);
    if (Count == 0 || pOpenAllocation->NumAllocations != Count) {
        D->Adapter->OpenWhy = (Count == 0) ? 2 : 5;  // 2 nothing pending, 5 count mismatch
        InterlockedIncrement(&D->Adapter->OpenFails);
        return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < Count; i++) {
        if (Made[i] == NULL || Made[i]->Magic != KGAL_MAGIC) {
            D->Adapter->OpenWhy = 3;
            InterlockedIncrement(&D->Adapter->OpenFails);
            return STATUS_INVALID_PARAMETER;
        }
    }
    for (i = 0; i < Count; i++) {
        pOpenAllocation->pOpenAllocation[i].hDeviceSpecificAllocation = Made[i];
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgCloseAllocation(IN_CONST_HANDLE hDevice, IN_CONST_PDXGKARG_CLOSEALLOCATION pCloseAllocation)
{
    UNREFERENCED_PARAMETER(hDevice);
    UNREFERENCED_PARAMETER(pCloseAllocation);
    return STATUS_SUCCESS;
}

// ================================================================ DDIs: scheduling (never fail, never page)
// v0.7: only the barrier remains (KgSetPowered); fences go through KgRunSyncRoutine.
static BOOLEAN KgSyncRoutine(PVOID Ctx)
{
    UNREFERENCED_PARAMETER(Ctx);
    return TRUE;
}

static NTSTATUS APIENTRY KgPatch(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_PATCH pPatch)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pPatch);
    return STATUS_SUCCESS;
}

// Paging and legacy (physical DMA buffer) submissions: all paging work was done by the CPU at build time,
// so the fence is queued as CPU-only and retires in order behind anything still on the GPU.
static NTSTATUS APIENTRY KgSubmitCommand(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SUBMITCOMMAND pSubmitCommand)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    KG_RUNSYNC  R;

    if (A == NULL || pSubmitCommand == NULL) {
        return STATUS_SUCCESS;
    }
    InterlockedIncrement(&A->Submits);
    if (pSubmitCommand->Flags.Paging) {
        InterlockedIncrement(&A->PagingSubmits);
    }
    RtlZeroMemory(&R, sizeof(R));
    R.Op    = 1;
    R.Fence = pSubmitCommand->SubmissionFenceId;
    R.Slot  = KG_SLOT_NONE;
    KgRunSync(A, &R);
    return STATUS_SUCCESS;
}

// Preemption: nothing can be taken off the GPU midway; the request is answered (DMA_PREEMPTED with the
// true completed fence) as soon as the queue has drained.
static NTSTATUS APIENTRY KgPreemptCommand(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_PREEMPTCOMMAND pPreemptCommand)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    KG_RUNSYNC  R;

    if (A == NULL || pPreemptCommand == NULL) {
        return STATUS_SUCCESS;
    }
    InterlockedIncrement(&A->Preempts);
    RtlZeroMemory(&R, sizeof(R));
    R.Op    = 3;
    R.Fence = pPreemptCommand->PreemptionFenceId;
    KgRunSync(A, &R);
    return STATUS_SUCCESS;
}

// GPU-VA shadow (leaf PTE updates of at most 16 entries, the size that maps fence storage).
static VOID KgShadowSet(PKG_ADAPTER A, HANDLE Proc, ULONG64 VaPage, ULONG64 PaPage, BOOLEAN Insert)
{
    KIRQL Old;
    ULONG i;

    KeAcquireSpinLock(&A->ShadowLock, &Old);
    for (i = 0; i < KG_SHADOW_N; i++) {
        if (A->Shadow[i].VaPage == VaPage && A->Shadow[i].Process == Proc && A->Shadow[i].PaPage != 0) {
            A->Shadow[i].PaPage = 0;                 // remove (or replace below)
        }
    }
    if (Insert) {
        i = A->ShadowNext++ % KG_SHADOW_N;
        A->Shadow[i].Process = Proc;
        A->Shadow[i].VaPage  = VaPage;
        A->Shadow[i].PaPage  = PaPage;
    }
    KeReleaseSpinLock(&A->ShadowLock, Old);
}

static ULONG64 KgShadowFind(PKG_ADAPTER A, ULONG64 VaPage)
{
    KIRQL   Old;
    ULONG   i;
    ULONG64 Pa = 0;

    KeAcquireSpinLock(&A->ShadowLock, &Old);
    for (i = 0; i < KG_SHADOW_N; i++) {
        if (A->Shadow[i].VaPage == VaPage && A->Shadow[i].PaPage != 0) {
            Pa = A->Shadow[i].PaPage;
            break;
        }
    }
    KeReleaseSpinLock(&A->ShadowLock, Old);
    return Pa;
}

// v0.7: UPDATE_PAGE_TABLE writes Mali AArch64 descriptors straight into dxgkrnl's tables (CPU_VIRTUAL)
// and cleans them to memory (the GPU walks them non-coherently); level-3 (root) tables are recorded
// (PA -> CPU address) so a slot can install the driver's entry 511.  FLUSH_TLB is a real AS flush for
// the slot running that root.  All other paging work is done by the CPU or is a no-op (aperture segment
// only: no transfers).  Every operation succeeds (a refusal makes VidMm treat the paging operation as
// fatal).  A monitored-fence signal is written now, at build time: paging work is complete at build.
static VOID KgWritePtes(PKG_ADAPTER A, const DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *U)
{
    volatile ULONG64 *T;
    ULONG             i, Lim;
    BOOLEAN           Nc = (U->PageTableLevel == 0 && (U->DriverProtection & KG_PROT_UNCACHED) != 0) ? TRUE : FALSE;

    if (U->UpdateMode != DXGK_PAGETABLEUPDATE_CPU_VIRTUAL || U->PageTableAddress.CpuVirtual == NULL ||
        U->pPageTableEntries == NULL || U->Flags.Use64KBPages || U->PageTableLevel > 3) {
        return;
    }
    Lim = (U->PageTableLevel == 3) ? (1UL << (A->VaBits - 39)) : 512;
    if (U->StartIndex >= Lim || U->NumPageTableEntries > Lim - U->StartIndex) {
        return;
    }
    T = (volatile ULONG64 *)U->PageTableAddress.CpuVirtual;
    for (i = 0; i < U->NumPageTableEntries; i++) {
        const DXGK_PTE *P = &U->pPageTableEntries[U->Flags.Repeat ? 0 : i];

        T[U->StartIndex + i] = KgMaliPte(P, (U->PageTableLevel == 0) ? TRUE : FALSE, Nc);
    }
    if (Nc) {
        InterlockedAdd(&A->NcPtes, (LONG)U->NumPageTableEntries);
    }
    KgCleanCpu((PVOID)&T[U->StartIndex], U->NumPageTableEntries * 8);
    InterlockedAdd(&A->PteWrites, (LONG)U->NumPageTableEntries);
    if (U->PageTableLevel == 3) {
        PHYSICAL_ADDRESS Pa = MmGetPhysicalAddress(U->PageTableAddress.CpuVirtual);

        if (Pa.QuadPart != 0) {
            KgRootRecord(A, (ULONG64)Pa.QuadPart & ~(ULONG64)(PAGE_SIZE - 1), U->PageTableAddress.CpuVirtual);
        }
    }
}

static NTSTATUS APIENTRY KgBuildPagingBuffer(IN_CONST_HANDLE hAdapter, IN_PDXGKARG_BUILDPAGINGBUFFER pBuildPagingBuffer)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    DXGKARG_BUILDPAGINGBUFFER *B = pBuildPagingBuffer;

    if (A == NULL || B == NULL) {
        return STATUS_SUCCESS;
    }
    InterlockedIncrement(&A->PagingBuilds);
    switch (B->Operation) {
    case DXGK_OPERATION_UPDATE_PAGE_TABLE: {
        const DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *U = &B->UpdatePageTable;
        ULONG i;

        InterlockedIncrement(&A->PteUpdates);
        KgWritePtes(A, U);
        if (U->PageTableLevel == 0 && U->pPageTableEntries != NULL && U->NumPageTableEntries != 0 &&
            !U->Flags.Use64KBPages) {
            ULONG64 VaBase = (ULONG64)U->FirstPteVirtualAddress & ~(ULONG64)(PAGE_SIZE - 1);
            BOOLEAN Small  = (U->NumPageTableEntries <= 16) ? TRUE : FALSE;

            for (i = 0; i < U->NumPageTableEntries; i++) {
                const DXGK_PTE *P = &U->pPageTableEntries[U->Flags.Repeat ? 0 : i];   // Repeat: one entry
                ULONG64 Va = VaBase + ((ULONG64)i << PAGE_SHIFT);
                BOOLEAN Ins = (Small && P->Valid && !P->Zero && !P->LargePage && P->Segment == 0) ? TRUE : FALSE;

                if (!Small && i >= 16) {
                    // large updates only remove stale bindings, and only for the first pages
                    break;
                }
                KgShadowSet(A, U->hProcess, Va, Ins ? ((ULONG64)P->PageAddress << PAGE_SHIFT) : 0, Ins);
            }
        }
        return STATUS_SUCCESS;
    }
    case DXGK_OPERATION_SIGNAL_MONITORED_FENCE: {
        ULONG64 Va  = (ULONG64)B->SignalMonitoredFence.MonitoredFenceGpuVa;
        ULONG64 Pa  = KgShadowFind(A, Va & ~(ULONG64)(PAGE_SIZE - 1));
        ULONG   Off = (ULONG)(Va & (PAGE_SIZE - 1));

        InterlockedIncrement(&A->FenceSignals);
        if (Pa != 0 && Off + sizeof(UINT64) <= PAGE_SIZE && KeGetCurrentIrql() == PASSIVE_LEVEL) {
            PHYSICAL_ADDRESS Phys;
            volatile UINT64 *M;

            Phys.QuadPart = (LONGLONG)Pa;
            M = (volatile UINT64 *)MmMapIoSpaceEx(Phys, PAGE_SIZE, PAGE_READWRITE);
            if (M != NULL) {
                M[Off / sizeof(UINT64)] = B->SignalMonitoredFence.MonitoredFenceValue;
                KeMemoryBarrier();
                MmUnmapIoSpace((PVOID)M, PAGE_SIZE);
                return STATUS_SUCCESS;
            }
        }
        InterlockedIncrement(&A->FenceSignalMiss);
        return STATUS_SUCCESS;
    }
    case DXGK_OPERATION_FLUSH_TLB: {
        ULONG64 Root = (ULONG64)B->FlushTlb.RootPageTableAddress.SegmentOffset;
        ULONG   s;

        if (A->Mode >= 2 && KeGetCurrentIrql() == PASSIVE_LEVEL) {
            ExAcquireFastMutex(&A->RunLock);
            if (A->Run) {
                for (s = 0; s < KG_SLOTS; s++) {
                    if (A->Slot[s].Started && A->Slot[s].RootPa == Root) {
                        KgAsFlush(A, s + 1);
                    }
                }
            }
            ExReleaseFastMutex(&A->RunLock);
        }
        return STATUS_SUCCESS;
    }
    default:
        return STATUS_SUCCESS;                       // map/unmap/fill/discard/transfer/...: no-op
    }
}

// v0.7.6: photograph the GPU state at the first TDR (before the reset drops the work).  Reads only:
// MMIO status registers and the CPU views of the firmware interface / ring / fence memory.
static VOID KgTdrSnap(PKG_ADAPTER A, ULONG Which)
{
    KG_TDRSNAP *P = &A->Snap;
    ULONG       i, s, c;
    static const USHORT GpuRegs[24] = {
        G_GPU_ID, G_IRQ_RAW, G_IRQ_STATUS, G_STATUS, G_FAULTSTATUS, 0x040, 0x044, G_MCU_CONTROL,
        G_MCU_STATUS, J_IRQ_RAW, J_IRQ_STATUS, M_IRQ_RAW, M_IRQ_STATUS, 0x140, 0x144, 0x150,
        0x154, G_L2_READY, 0x164, 0x200, 0x204, 0x210, 0x214, 0x220 };

    if (InterlockedIncrement(&A->SnapCount) != 1) {
        return;                                          // keep the first one (root cause)
    }
    RtlZeroMemory(P, sizeof(*P));
    P->Version = KG_VERSION;
    P->Size = sizeof(*P);
    P->Which = Which;
    P->Resets = (ULONG)A->Resets;
    {
        LARGE_INTEGER T;
        KeQueryTickCount(&T);
        P->UptimeSec = (ULONG)((T.QuadPart * KeQueryTimeIncrement()) / 10000000ULL);
    }
    P->LastSubmitted = A->LastSubmitted;
    P->LastCompleted = A->LastCompleted;
    P->PendHead = A->PendHead;
    P->PendTail = A->PendTail;
    P->PreemptPending = A->PreemptPending;
    P->PreemptFence = A->PreemptFence;
    for (i = 0; i < 16 && A->PendHead + i != A->PendTail; i++) {
        KG_PEND *E = &A->Pend[(A->PendHead + i) % KG_PEND_N];
        P->Pend[i][0] = E->Fence;
        P->Pend[i][1] = E->Slot;
        P->Pend[i][2] = E->Cs;
    }
    if (A->Mali != NULL && A->Run) {
        for (i = 0; i < 24; i++) {
            P->Gpu[i] = MR(GpuRegs[i]);
        }
        for (i = 0; i < 8; i++) {
            P->As[i][0] = MR(AS_BASE(i) + AS_STATUS);
            P->As[i][1] = MR(AS_BASE(i) + AS_FAULTSTATUS);
            P->As[i][2] = MR(AS_BASE(i) + AS_FAULTADDRESS);
            P->As[i][3] = MR(AS_BASE(i) + AS_FAULTADDRESS + 4);
        }
    }
    if (A->Run && A->GIn != NULL && A->GOut != NULL) {
        for (i = 0; i < 16; i++) {
            P->GIn[i] = M32(A->GIn, 4 * i);
            P->GOut[i] = M32(A->GOut, 4 * i);
        }
    }
    // v0.7.7: refresh the CS status words (STATUS_WAIT, BLOCKED_REASON, WAIT_SYNC_*, CMD_PTR) first
    if (A->Run && A->GIn != NULL && A->GOut != NULL) {
        ULONG Mask = 0;
        for (s = 0; s < KG_SLOTS && s < 7; s++) {
            KG_SLOT *S = &A->Slot[s];
            if (S->Started && S->CgIn != NULL && S->CgOut != NULL) {
                M32W(S->CgIn, 0, KgToggle(M32(S->CgIn, 0), M32(S->CgOut, 0), BITN(5)));
                Mask |= BITN(s);
            }
        }
        if (Mask != 0) {
            M32W(A->GIn, 0x08, KgToggle(M32(A->GIn, 0x08), M32(A->GOut, 0x08), Mask));
            MW(DOORBELL(0), 1);
            for (s = 0; s < KG_SLOTS && s < 7; s++) {
                if (Mask & BITN(s)) {
                    P->Slot[s].Cs[0].Pad[0] = KgWaitAck(A->Slot[s].CgIn, A->Slot[s].CgOut, 0, BITN(5), 20000);
                    P->Slot[s].Cs[0].Pad[1] = 1;
                }
            }
        }
    }
    for (s = 0; s < KG_SLOTS && s < 7; s++) {
        KG_SLOT *S = &A->Slot[s];
        KG_TDRSNAP_SLOT *Q = &P->Slot[s];

        Q->Used = S->Used;
        Q->Started = S->Started;
        Q->GroupKey = S->GroupKey;
        Q->Submitted = S->Submitted;
        if (!A->Run || !S->Started || S->CgIn == NULL || S->CgOut == NULL) {
            continue;
        }
        for (i = 0; i < 24; i++) {
            Q->CgIn[i] = M32(S->CgIn, 4 * i);
        }
        for (i = 0; i < 16; i++) {
            Q->CgOut[i] = M32(S->CgOut, 4 * i);
        }
        for (c = 0; c < KG_CS_PER_SLOT && c < 3; c++) {
            KG_TDRSNAP_CS *X = &Q->Cs[c];

            X->Insert = (ULONG)S->Insert[c];
            X->LastFence = S->LastFence[c];
            if (A->RunIface.Va != NULL) {
                X->InsertIn = (ULONG)*(volatile ULONG64 *)RUN_IFACE_CPU(A, s, c);
                X->ExtractOut = (ULONG)*(volatile ULONG64 *)(RUN_IFACE_CPU(A, s, c) + PAGE_SIZE);
            }
            if (A->RunSync.Va != NULL) {
                X->Sync = (ULONG)SYNC_WORD(A, s, c);
            }
            if (S->CsIn[c] != NULL && S->CsOut[c] != NULL) {
                for (i = 0; i < 16; i++) {
                    X->In[i] = M32(S->CsIn[c], 4 * i);
                }
                for (i = 0; i < 56; i++) {
                    X->Out[i] = M32(S->CsOut[c], 4 * i);
                }
            }
        }
    }
    KeMemoryBarrier();
    P->Magic = KG_TDRSNAP_MAGIC;
}

// TDR: everything submitted counts as done (aborted); in Mode 2 the thread then restarts the runtime
// (soft reset, MCU reboot, slots rebound on the next submission).  Until then submissions are CPU-only.
static NTSTATUS APIENTRY KgResetFromTimeout(IN_CONST_HANDLE hAdapter)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    KG_RUNSYNC  R;

    if (A == NULL) {
        return STATUS_SUCCESS;
    }
    InterlockedIncrement(&A->Resets);
    KgTdrSnap(A, 1);
    RtlZeroMemory(&R, sizeof(R));
    R.Op = 4;
    KgRunSync(A, &R);
    if (A->Mode >= 2 && A->Thread != NULL && A->D.Result == KR_RUN_OK) {
        InterlockedExchange(&A->RunRestart, 1);
        KeSetEvent(&A->WorkEvent, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgRestartFromTimeout(IN_CONST_HANDLE hAdapter)
{
    UNREFERENCED_PARAMETER(hAdapter);
    return STATUS_SUCCESS;
}

// Escape {KGES, 1}: runtime diagnostics (kmtest, PanVK debug).
static NTSTATUS APIENTRY KgEscape(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_ESCAPE pEscape)
{
    PKG_ADAPTER  A = (PKG_ADAPTER)hAdapter;
    KG_ESC_DIAG *E;
    ULONG        s;

    if (A == NULL || pEscape == NULL || pEscape->pPrivateDriverData == NULL ||
        pEscape->PrivateDriverDataSize < 8) {
        return STATUS_INVALID_PARAMETER;
    }
    E = (KG_ESC_DIAG *)pEscape->pPrivateDriverData;
    if (E->Magic == KGES_MAGIC && E->Code == 2 && pEscape->PrivateDriverDataSize >= sizeof(KG_ESC_GPUINFO)) {
        KG_ESC_GPUINFO *G = (KG_ESC_GPUINFO *)pEscape->pPrivateDriverData;

        *G = A->GpuInfo;
        G->Magic = KGES_MAGIC;
        G->Code  = 2;
        G->VaBits = A->VaBits;
        G->Timestamp = 0;
        if (A->Run && A->Mali != NULL && KeGetCurrentIrql() == PASSIVE_LEVEL) {
            ExAcquireFastMutex(&A->RunLock);
            if (A->Run) {
                ULONG Hi, Lo, Hi2;

                do {
                    Hi  = MR(0x09C);
                    Lo  = MR(0x098);
                    Hi2 = MR(0x09C);
                } while (Hi != Hi2);
                G->Timestamp = ((ULONG64)Hi << 32) | Lo;
            }
            ExReleaseFastMutex(&A->RunLock);
        }
        return STATUS_SUCCESS;
    }
    if (E->Magic == KGES_MAGIC && E->Code == 3 && pEscape->PrivateDriverDataSize >= sizeof(KG_ESC_TRACE)) {
        KG_ESC_TRACE *T = (KG_ESC_TRACE *)pEscape->pPrivateDriverData;

        T->TraceN = (ULONG)A->TraceN;
        T->Count  = KgTraceRecent(A, T->Entry);
        return STATUS_SUCCESS;
    }
    if (E->Magic == KGES_MAGIC && E->Code == KGF_CODE && pEscape->PrivateDriverDataSize >= sizeof(KG_ESC_FREQ)) {
        KG_ESC_FREQ  *F = (KG_ESC_FREQ *)pEscape->pPrivateDriverData;         // v0.8.0
        KG_RUNSYNC    R;
        LARGE_INTEGER Freq;

        KgFreqEscape(A, F);
        RtlZeroMemory(&R, sizeof(R));
        R.Op = 5;
        KgRunSync(A, &R);
        F->BusyQpc = R.Busy;
        F->QpcNow  = (ULONG64)KeQueryPerformanceCounter(&Freq).QuadPart;
        F->QpcFreq = (ULONG64)Freq.QuadPart;
        return STATUS_SUCCESS;
    }
    if (E->Magic == KGES_MAGIC && E->Code == KV_CODE && pEscape->PrivateDriverDataSize >= sizeof(KV_ESC)) {
        KV_ESC *V = (KV_ESC *)pEscape->pPrivateDriverData;                    // v0.9.0: video decoder

        if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
            return STATUS_INVALID_DEVICE_STATE;
        }
        V->Version = KG_VERSION;
        KvCall(V, (PVOID)pEscape->hDevice);
        return STATUS_SUCCESS;
    }
    if (E->Magic != KGES_MAGIC || E->Code != 1 || pEscape->PrivateDriverDataSize < sizeof(KG_ESC_DIAG)) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(E, sizeof(*E));
    E->Magic         = KGES_MAGIC;
    E->Code          = 1;
    E->Version       = KG_VERSION;
    E->Mode          = A->Mode;
    E->Run           = A->Run ? 1 : 0;
    E->RunStep       = A->RunStep;
    E->RunFail       = A->RunFail;
    E->LastSubmitted = A->LastSubmitted;
    E->LastCompleted = A->LastCompleted;
    E->PendDepth     = A->PendTail - A->PendHead;
    E->SlotStarts    = (ULONG)A->RunSlotStarts;
    E->SlotFail      = (ULONG)A->RunSlotFail;
    E->NoSlot        = (ULONG)A->RunNoSlot;
    E->RootUnknown   = (ULONG)A->RunRootUnknown;
    E->RootInstalls  = (ULONG)A->RunRootInstalls;
    E->TlbFlushes    = (ULONG)A->RunTlbFlushes;
    E->IrqJob        = (ULONG)A->RunIrqJob;
    E->Completions   = (ULONG)A->RunCompletions;
    E->MmuFaults     = (ULONG)A->RunMmuFaults;
    E->FaultAs       = A->RunFaultAs;
    E->FaultStatus   = A->RunFaultStatus;
    E->FaultAddrLo   = A->RunFaultAddrLo;
    E->FaultAddrHi   = A->RunFaultAddrHi;
    E->CsFault       = A->RunCsFault;
    E->CsFaultInfo   = A->RunCsFaultInfo;
    E->CsFatal       = A->RunCsFatal;
    E->CsFatalInfo   = A->RunCsFatalInfo;
    E->RingFull      = (ULONG)A->RunRingFull;
    E->GpuSubmits    = (ULONG)A->RunGpuSubmits;
    E->PteWrites     = (ULONG)A->PteWrites;
    E->RootSetCount  = (ULONG)A->RootSets;
    E->LastRootLo    = (ULONG)(A->LastRootPa & 0xFFFFFFFF);
    E->LastRootHi    = (ULONG)(A->LastRootPa >> 32);
    E->LastRootSeg   = A->LastRootSeg;
    for (s = 0; s < KG_SLOTS; s++) {
        E->SlotFence[s] = (A->Run && A->RunSync.Va != NULL && A->Slot[s].Used) ? (ULONG)SYNC_WORD(A, s, 0) : 0;
    }
    E->Allocs        = (ULONG)A->Allocs;
    E->VaBits        = A->VaBits;
    E->TilerOom      = (ULONG)A->RunTilerOom;
    E->AllocCalls        = (ULONG)A->AllocCalls;
    E->AllocRefused      = (ULONG)A->AllocRefused;
    E->AllocWhy          = A->AllocWhy;
    E->OpenCalls         = (ULONG)A->OpenCalls;
    E->OpenFails         = (ULONG)A->OpenFails;
    E->OpenWhy           = A->OpenWhy;
    E->DestroyAllocCalls = (ULONG)A->DestroyAllocCalls;
    E->TraceN            = (ULONG)A->TraceN;
    E->ThreadBeats       = (ULONG)A->ThreadBeats;
    E->ThreadWhere       = (ULONG)A->ThreadWhere;
    E->UptimeSec         = A->Started ? (ULONG)((KeQueryInterruptTime() - A->StartTime) / 10000000ULL) : 0;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgCollectDbgInfo(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_COLLECTDBGINFO pCollectDbgInfo)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pCollectDbgInfo);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgQueryCurrentFence(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_QUERYCURRENTFENCE pCurrentFence)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;

    if (A == NULL || pCurrentFence == NULL) {
        return STATUS_SUCCESS;
    }
    pCurrentFence->CurrentFence = A->LastCompleted;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgRender(IN_CONST_HANDLE hContext, INOUT_PDXGKARG_RENDER pRender)
{
    UNREFERENCED_PARAMETER(hContext);
    UNREFERENCED_PARAMETER(pRender);
    return STATUS_SUCCESS;                          // empty DMA buffer (no user-mode driver yet)
}

static NTSTATUS APIENTRY KgPresent(IN_CONST_HANDLE hContext, INOUT_PDXGKARG_PRESENT pPresent)
{
    UNREFERENCED_PARAMETER(hContext);
    UNREFERENCED_PARAMETER(pPresent);
    return STATUS_SUCCESS;                          // empty DMA buffer
}

static NTSTATUS APIENTRY KgQueryEngineStatus(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_QUERYENGINESTATUS pQueryEngineStatus)
{
    UNREFERENCED_PARAMETER(hAdapter);
    if (pQueryEngineStatus != NULL) {
        pQueryEngineStatus->EngineStatus.Value      = 0;
        pQueryEngineStatus->EngineStatus.Responsive = 1;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgResetEngine(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_RESETENGINE pResetEngine)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    KG_RUNSYNC  R;

    if (A == NULL || pResetEngine == NULL) {
        return STATUS_SUCCESS;
    }
    InterlockedIncrement(&A->Resets);
    KgTdrSnap(A, 2);
    RtlZeroMemory(&R, sizeof(R));
    R.Op = 4;
    KgRunSync(A, &R);
    pResetEngine->LastAbortedFenceId = A->LastCompleted;
    if (A->Mode >= 2 && A->Thread != NULL && A->D.Result == KR_RUN_OK) {
        InterlockedExchange(&A->RunRestart, 1);
        KeSetEvent(&A->WorkEvent, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgCancelCommand(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_CANCELCOMMAND pCancelCommand)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(pCancelCommand);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgGetNodeMetadata(IN_CONST_HANDLE hAdapter, UINT NodeOrdinal,
                                           OUT_PDXGKARG_GETNODEMETADATA pGetNodeMetadata)
{
    static const WCHAR Name[] = L"Mali-G925 3D";

    UNREFERENCED_PARAMETER(hAdapter);
    if (pGetNodeMetadata == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(pGetNodeMetadata, sizeof(*pGetNodeMetadata));   // dxgkrnl appends FriendlyName as a string
    if ((NodeOrdinal & 0xFFFF) != 0) {
        return STATUS_INVALID_PARAMETER;
    }
    pGetNodeMetadata->EngineType = DXGK_ENGINE_TYPE_3D;
    RtlCopyMemory(pGetNodeMetadata->FriendlyName, Name, sizeof(Name));
    pGetNodeMetadata->GpuMmuSupported = TRUE;      // v0.7.3: required for CreateContextVirtual (GPU VA contexts)
    pGetNodeMetadata->IoMmuSupported  = FALSE;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgCalibrateGpuClock(IN_CONST_HANDLE hAdapter, IN UINT32 NodeOrdinal, IN UINT32 EngineOrdinal,
                                             OUT_PDXGKARG_CALIBRATEGPUCLOCK pClockCalibration)
{
    LARGE_INTEGER F, C;

    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(NodeOrdinal);
    UNREFERENCED_PARAMETER(EngineOrdinal);
    if (pClockCalibration == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    C = KeQueryPerformanceCounter(&F);
    pClockCalibration->GpuFrequency    = (ULONGLONG)F.QuadPart;   // fences are CPU side: GPU clock == QPC
    pClockCalibration->GpuClockCounter = (ULONGLONG)C.QuadPart;
    pClockCalibration->CpuClockCounter = (ULONGLONG)C.QuadPart;
    return STATUS_SUCCESS;
}

// ================================================================ WDDM 2.0 GpuMmu DDIs
static NTSTATUS APIENTRY KgCreateProcess(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_CREATEPROCESS pArgs)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    PKG_PROCESS P;

    if (A == NULL || pArgs == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    P = (PKG_PROCESS)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KG_PROCESS), KG_TAG);
    if (P == NULL) {
        return STATUS_NO_MEMORY;
    }
    P->hDxgkProcess    = pArgs->hDxgkProcess;
    pArgs->hKmdProcess = (HANDLE)P;
    InterlockedIncrement(&A->Processes);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgDestroyProcess(IN_CONST_HANDLE hAdapter, IN HANDLE hKmdProcess)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    ULONG       i;
    KIRQL       Old;

    if (A != NULL && hKmdProcess != NULL) {
        KeAcquireSpinLock(&A->ShadowLock, &Old);      // drop the process' shadow bindings
        for (i = 0; i < KG_SHADOW_N; i++) {
            if (A->Shadow[i].Process == hKmdProcess) {
                A->Shadow[i].PaPage = 0;
            }
        }
        KeReleaseSpinLock(&A->ShadowLock, Old);
        InterlockedDecrement(&A->Processes);
    }
    if (hKmdProcess != NULL) {
        ExFreePoolWithTag(hKmdProcess, KG_TAG);
    }
    return STATUS_SUCCESS;
}

// Waits (up to 2 s, 1 ms steps) until the slot's ring has room for one block; a ring that stays full is
// left to KgRingSubmit (the submission then retires without GPU work and RunRingFull counts it).
static VOID KgRingWaitSpace(PKG_ADAPTER A, ULONG s, ULONG c, ULONG Need)
{
    ULONG         t;
    LARGE_INTEGER D;

    D.QuadPart = -10000;
    for (t = 0; t < 2000; t++) {
        ULONG64 Ext = *(volatile ULONG64 *)(RUN_IFACE_CPU(A, s, c) + PAGE_SIZE);

        if (A->Slot[s].Insert[c] - Ext + Need <= RUN_RING_SIZE) {
            return;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &D);
    }
}

// PASSIVE_LEVEL (d3dkmddi.h); never fails.  Mode 2 with the runtime up: the DMA buffer (a GPU VA in the
// context's address space) is executed by the slot bound to the context's root page table.  Otherwise
// (or for an empty / null-rendering submission) the fence retires in order without GPU work.
static NTSTATUS APIENTRY KgSubmitCommandVirtual(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SUBMITCOMMANDVIRTUAL pArgs)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    PKG_CONTEXT C;
    KG_RUNSYNC  R;
    BOOLEAN     Locked = FALSE;

    if (A == NULL || pArgs == NULL) {
        return STATUS_SUCCESS;
    }
    InterlockedIncrement(&A->VirtSubmits);
    C = (PKG_CONTEXT)pArgs->hContext;
    RtlZeroMemory(&R, sizeof(R));
    R.Op      = 1;
    R.Fence   = pArgs->SubmissionFenceId;
    R.Slot    = KG_SLOT_NONE;
    R.DmaVa   = (ULONG64)pArgs->DmaBufferVirtualAddress;
    R.DmaSize = pArgs->DmaBufferSize;
    if (A->Run && C != NULL && !C->System && C->RootPa != 0 && R.DmaVa != 0 && R.DmaSize >= 8 &&
        (R.DmaSize & 7) == 0 && R.DmaVa < (1ULL << A->VaBits) && !pArgs->Flags.NullRendering &&
        KeGetCurrentIrql() == PASSIVE_LEVEL) {
        BOOLEAN Ok = TRUE;

        if (C->Multi) {                                  // v0.7.8: multi-stream packet
            const KGMS_PRIV *M = (const KGMS_PRIV *)pArgs->pDmaBufferPrivateData;
            ULONG            i;

            Ok = FALSE;
            // DmaBufferUmdPrivateDataSize 0 is accepted (not every dxgkrnl build fills it); the magic and
            // the count are checked either way
            if (M != NULL && pArgs->DmaBufferPrivateDataSize >= 8 && M->Magic == KGMS_MAGIC &&
                M->Count >= 1 && M->Count <= KGMS_MAX &&
                (pArgs->DmaBufferUmdPrivateDataSize == 0 || pArgs->DmaBufferUmdPrivateDataSize >= 8 + 16 * M->Count) &&
                pArgs->DmaBufferPrivateDataSize >= 8 + 16 * M->Count) {
                Ok = TRUE;
                for (i = 0; i < M->Count; i++) {
                    KGMS_ENTRY E = M->E[i];

                    if (E.Cs >= KG_CS_PER_SLOT || E.Size < 8 || (E.Size & 7) != 0 || E.Va == 0 ||
                        E.Va >= (1ULL << A->VaBits)) {
                        Ok = FALSE;
                        break;
                    }
                    R.Ent[i] = E;
                }
                if (Ok) {
                    R.Count = M->Count;
                }
            }
            if (!Ok) {
                InterlockedIncrement(&A->MultiRefused);
            }
        }
        if (Ok) {
            ExAcquireFastMutex(&A->RunLock);
            Locked = TRUE;
            R.Slot = KgSlotFor(A, C->RootPa, C->GroupKey);
            R.Cs   = C->CsIndex;
            if (R.Slot != KG_SLOT_NONE) {
                if (R.Count == 0) {
                    KgRingWaitSpace(A, R.Slot, R.Cs, 128);
                } else {
                    ULONG Need[KG_CS_PER_SLOT] = { 0 }, i, c;

                    for (i = 0; i < R.Count; i++) {
                        Need[R.Ent[i].Cs] += 128;
                    }
                    for (c = 0; c < KG_CS_PER_SLOT; c++) {
                        if (Need[c] != 0) {
                            KgRingWaitSpace(A, R.Slot, c, Need[c]);
                        }
                    }
                    InterlockedIncrement(&A->MultiSubmits);
                }
            }
        }
    }
    KgRunSync(A, &R);
    if (Locked) {
        ExReleaseFastMutex(&A->RunLock);
    }
    if (R.Slot != KG_SLOT_NONE && A->FreqIdleTicks >= KG_IDLE_TICKS) {
        KeSetEvent(&A->FreqEvent, IO_NO_INCREMENT, FALSE);    // v0.8.0: idle clock -> full clock now
    }
    return STATUS_SUCCESS;
}

// Address.SegmentId 0 = system memory: SegmentOffset is the root table's physical address.
static VOID APIENTRY KgSetRootPageTable(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SETROOTPAGETABLE pArgs)
{
    PKG_ADAPTER A = (PKG_ADAPTER)hAdapter;
    PKG_CONTEXT C;

    if (A == NULL || pArgs == NULL || pArgs->hContext == NULL) {
        return;
    }
    C = (PKG_CONTEXT)pArgs->hContext;
    InterlockedIncrement(&A->RootSets);
    A->LastRootPa  = (ULONG64)pArgs->Address.SegmentOffset;
    A->LastRootSeg = pArgs->Address.SegmentId;
    C->RootPa = (pArgs->Address.SegmentId == 0) ? ((ULONG64)pArgs->Address.SegmentOffset & ~(ULONG64)(PAGE_SIZE - 1)) : 0;
}

// only called for 2-level configurations (we report 4); must still be registered and consistent
static SIZE_T APIENTRY KgGetRootPageTableSize(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_GETROOTPAGETABLESIZE pArgs)
{
    SIZE_T Size;

    UNREFERENCED_PARAMETER(hAdapter);
    if (pArgs == NULL) {
        return PAGE_SIZE;
    }
    Size = ((SIZE_T)pArgs->NumberOfPte * 8 + PAGE_SIZE - 1) & ~((SIZE_T)PAGE_SIZE - 1);
    if (Size == 0) {
        Size = PAGE_SIZE;
    }
    pArgs->NumberOfPte = (UINT)(Size / 8);
    return Size;
}

static VOID APIENTRY KgSetStablePowerState(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SETSTABLEPOWERSTATE pArgs)
{
    UNREFERENCED_PARAMETER(hAdapter);               // no clocks to pin
    UNREFERENCED_PARAMETER(pArgs);
}

// ================================================================ v0.5: traced entry points
// Thin wrappers: call the implementation, record {ddi, argument, NTSTATUS} in the DDI trace.
static NTSTATUS APIENTRY KgQueryAdapterInfo(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_QUERYADAPTERINFO pQAI)
{
    NTSTATUS St = KgQueryAdapterInfoImpl(hAdapter, pQAI);
    ULONG    Type = (pQAI != NULL) ? (ULONG)pQAI->Type : 0xFFFF;

    // the periodic performance polls (about once a second) would fill the trace: counted, traced only
    // when refused
    if ((Type != 24 && Type != 25) || !NT_SUCCESS(St)) {
        KgTrace((PKG_ADAPTER)hAdapter, KT_QAI, Type, St);
    }
    return St;
}

static NTSTATUS APIENTRY KgTCreateDevice(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_CREATEDEVICE pCreateDevice)
{
    NTSTATUS St = KgCreateDevice(hAdapter, pCreateDevice);

    KgTrace((PKG_ADAPTER)hAdapter, KT_CREATEDEVICE, (pCreateDevice != NULL) ? pCreateDevice->Flags.Value : 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTDestroyDevice(IN_CONST_HANDLE hDevice)
{
    PKG_ADAPTER A = (hDevice != NULL) ? ((PKG_DEVICE)hDevice)->Adapter : NULL;
    NTSTATUS    St = KgDestroyDevice(hDevice);

    KgTrace(A, KT_DESTROYDEVICE, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTCreateContext(IN_CONST_HANDLE hDevice, INOUT_PDXGKARG_CREATECONTEXT pCreateContext)
{
    PKG_ADAPTER A = (hDevice != NULL) ? ((PKG_DEVICE)hDevice)->Adapter : NULL;
    NTSTATUS    St = KgCreateContext(hDevice, pCreateContext);

    KgTrace(A, KT_CREATECONTEXT, (pCreateContext != NULL) ? pCreateContext->Flags.Value : 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTCreateProcess(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_CREATEPROCESS pArgs)
{
    NTSTATUS St = KgCreateProcess(hAdapter, pArgs);

    KgTrace((PKG_ADAPTER)hAdapter, KT_CREATEPROCESS, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTDestroyProcess(IN_CONST_HANDLE hAdapter, IN HANDLE hKmdProcess)
{
    NTSTATUS St = KgDestroyProcess(hAdapter, hKmdProcess);

    KgTrace((PKG_ADAPTER)hAdapter, KT_DESTROYPROCESS, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTGetNodeMetadata(IN_CONST_HANDLE hAdapter, UINT NodeOrdinal,
                                            OUT_PDXGKARG_GETNODEMETADATA pGetNodeMetadata)
{
    NTSTATUS St = KgGetNodeMetadata(hAdapter, NodeOrdinal, pGetNodeMetadata);

    KgTrace((PKG_ADAPTER)hAdapter, KT_NODEMETA, NodeOrdinal, St);
    return St;
}

static NTSTATUS APIENTRY KgTCalibrateGpuClock(IN_CONST_HANDLE hAdapter, IN UINT32 NodeOrdinal, IN UINT32 EngineOrdinal,
                                              OUT_PDXGKARG_CALIBRATEGPUCLOCK pClockCalibration)
{
    NTSTATUS St = KgCalibrateGpuClock(hAdapter, NodeOrdinal, EngineOrdinal, pClockCalibration);

    KgTrace((PKG_ADAPTER)hAdapter, KT_CALIBRATE, NodeOrdinal, St);
    return St;
}

static SIZE_T APIENTRY KgTGetRootPageTableSize(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_GETROOTPAGETABLESIZE pArgs)
{
    SIZE_T Size = KgGetRootPageTableSize(hAdapter, pArgs);

    KgTrace((PKG_ADAPTER)hAdapter, KT_ROOTSIZE, (ULONG)(Size >> 12), STATUS_SUCCESS);
    return Size;
}

static VOID APIENTRY KgTSetRootPageTable(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SETROOTPAGETABLE pArgs)
{
    KgSetRootPageTable(hAdapter, pArgs);
    KgTrace((PKG_ADAPTER)hAdapter, KT_SETROOT, 0, STATUS_SUCCESS);
}

static VOID APIENTRY KgTSetStablePowerState(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SETSTABLEPOWERSTATE pArgs)
{
    KgSetStablePowerState(hAdapter, pArgs);
    KgTrace((PKG_ADAPTER)hAdapter, KT_STABLEPOWER, 0, STATUS_SUCCESS);
}

static NTSTATUS APIENTRY KgTBuildPagingBuffer(IN_CONST_HANDLE hAdapter, IN_PDXGKARG_BUILDPAGINGBUFFER pBuildPagingBuffer)
{
    NTSTATUS St = KgBuildPagingBuffer(hAdapter, pBuildPagingBuffer);

    KgTrace((PKG_ADAPTER)hAdapter, KT_PAGING, (pBuildPagingBuffer != NULL) ? (ULONG)pBuildPagingBuffer->Operation : 0xFFFF, St);
    return St;
}

static NTSTATUS APIENTRY KgTSubmitCommand(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SUBMITCOMMAND pSubmitCommand)
{
    NTSTATUS St = KgSubmitCommand(hAdapter, pSubmitCommand);

    KgTrace((PKG_ADAPTER)hAdapter, KT_SUBMIT, (pSubmitCommand != NULL) ? pSubmitCommand->NodeOrdinal : 0xFFFF, St);
    return St;
}

static NTSTATUS APIENTRY KgTSubmitCommandVirtual(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SUBMITCOMMANDVIRTUAL pArgs)
{
    NTSTATUS St = KgSubmitCommandVirtual(hAdapter, pArgs);

    KgTrace((PKG_ADAPTER)hAdapter, KT_SUBMITVIRT, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTPreemptCommand(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_PREEMPTCOMMAND pPreemptCommand)
{
    NTSTATUS St = KgPreemptCommand(hAdapter, pPreemptCommand);

    KgTrace((PKG_ADAPTER)hAdapter, KT_PREEMPT, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTResetFromTimeout(IN_CONST_HANDLE hAdapter)
{
    NTSTATUS St = KgResetFromTimeout(hAdapter);

    KgTrace((PKG_ADAPTER)hAdapter, KT_RESETTIMEOUT, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTCreateAllocation(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_CREATEALLOCATION pCreateAllocation)
{
    NTSTATUS St = KgCreateAllocation(hAdapter, pCreateAllocation);

    KgTrace((PKG_ADAPTER)hAdapter, KT_CREATEALLOC, (pCreateAllocation != NULL) ? pCreateAllocation->NumAllocations : 0, St);
    return St;
}

// v0.7.4: more traced entry points (device / context handles lead to the adapter)
static PKG_ADAPTER KgDevAdapter(IN_CONST_HANDLE hDevice)
{
    return (hDevice != NULL) ? ((PKG_DEVICE)hDevice)->Adapter : NULL;
}

static PKG_ADAPTER KgCtxAdapter(IN_CONST_HANDLE hContext)
{
    PKG_CONTEXT C = (PKG_CONTEXT)hContext;

    return (C != NULL && C->Device != NULL) ? C->Device->Adapter : NULL;
}

static NTSTATUS APIENTRY KgTDestroyAllocation(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_DESTROYALLOCATION pDestroyAllocation)
{
    NTSTATUS St = KgDestroyAllocation(hAdapter, pDestroyAllocation);

    KgTrace((PKG_ADAPTER)hAdapter, KT_DESTROYALLOC, (pDestroyAllocation != NULL) ? pDestroyAllocation->NumAllocations : 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTPatch(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_PATCH pPatch)
{
    NTSTATUS St = KgPatch(hAdapter, pPatch);

    KgTrace((PKG_ADAPTER)hAdapter, KT_PATCH, 0, St);
    return St;
}

// arg = NumAllocations | Flags.Create << 15
static NTSTATUS APIENTRY KgTOpenAllocation(IN_CONST_HANDLE hDevice, IN_CONST_PDXGKARG_OPENALLOCATION pOpenAllocation)
{
    NTSTATUS St = KgOpenAllocation(hDevice, pOpenAllocation);
    ULONG    Arg = 0;

    if (pOpenAllocation != NULL) {
        Arg = (pOpenAllocation->NumAllocations & 0x7FFF) | (pOpenAllocation->Flags.Create ? 0x8000u : 0u);
    }
    KgTrace(KgDevAdapter(hDevice), KT_OPENALLOC, Arg, St);
    return St;
}

static NTSTATUS APIENTRY KgTCloseAllocation(IN_CONST_HANDLE hDevice, IN_CONST_PDXGKARG_CLOSEALLOCATION pCloseAllocation)
{
    NTSTATUS St = KgCloseAllocation(hDevice, pCloseAllocation);

    KgTrace(KgDevAdapter(hDevice), KT_CLOSEALLOC, (pCloseAllocation != NULL) ? pCloseAllocation->NumAllocations : 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTRender(IN_CONST_HANDLE hContext, INOUT_PDXGKARG_RENDER pRender)
{
    NTSTATUS St = KgRender(hContext, pRender);

    KgTrace(KgCtxAdapter(hContext), KT_RENDER, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTPresent(IN_CONST_HANDLE hContext, INOUT_PDXGKARG_PRESENT pPresent)
{
    NTSTATUS St = KgPresent(hContext, pPresent);

    KgTrace(KgCtxAdapter(hContext), KT_PRESENT, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTDestroyContext(IN_CONST_HANDLE hContext)
{
    PKG_ADAPTER A = KgCtxAdapter(hContext);           // read before the context is freed
    NTSTATUS    St = KgDestroyContext(hContext);

    KgTrace(A, KT_DESTROYCONTEXT, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTDescribeAllocation(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_DESCRIBEALLOCATION pDescribeAllocation)
{
    NTSTATUS St = KgDescribeAllocation(hAdapter, pDescribeAllocation);

    KgTrace((PKG_ADAPTER)hAdapter, KT_DESCRIBEALLOC, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTGetStandardAllocationDriverData(IN_CONST_HANDLE hAdapter,
                                                            INOUT_PDXGKARG_GETSTANDARDALLOCATIONDRIVERDATA pData)
{
    NTSTATUS St = KgGetStandardAllocationDriverData(hAdapter, pData);

    KgTrace((PKG_ADAPTER)hAdapter, KT_STDALLOC, (pData != NULL) ? (ULONG)pData->StandardAllocationType : 0xFFFF, St);
    return St;
}

static NTSTATUS APIENTRY KgTEscape(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_ESCAPE pEscape)
{
    NTSTATUS St = KgEscape(hAdapter, pEscape);

    if (pEscape != NULL && pEscape->pPrivateDriverData != NULL && pEscape->PrivateDriverDataSize >= sizeof(KV_ESC) &&
        ((KV_ESC *)pEscape->pPrivateDriverData)->Code == KV_CODE) {
        return St;                                  // hundreds per second during a video: not in the trace
    }
    KgTrace((PKG_ADAPTER)hAdapter, KT_ESCAPE, (pEscape != NULL) ? pEscape->PrivateDriverDataSize : 0, St);
    return St;
}

static NTSTATUS APIENTRY KgTQueryChildRelations(IN_CONST_PVOID MiniportDeviceContext,
                                                INOUT_PDXGK_CHILD_DESCRIPTOR ChildRelations,
                                                IN_ULONG ChildRelationsSize)
{
    NTSTATUS St = KgQueryChildRelations(MiniportDeviceContext, ChildRelations, ChildRelationsSize);

    KgTrace((PKG_ADAPTER)MiniportDeviceContext, KT_CHILDREL, ChildRelationsSize, St);
    return St;
}

static NTSTATUS APIENTRY KgTQueryChildStatus(IN_CONST_PVOID MiniportDeviceContext, INOUT_PDXGK_CHILD_STATUS ChildStatus,
                                             IN_BOOLEAN NonDestructiveOnly)
{
    NTSTATUS St = KgQueryChildStatus(MiniportDeviceContext, ChildStatus, NonDestructiveOnly);

    KgTrace((PKG_ADAPTER)MiniportDeviceContext, KT_CHILDSTATUS, (ChildStatus != NULL) ? (ULONG)ChildStatus->Type : 0xFFFF, St);
    return St;
}

static NTSTATUS APIENTRY KgTQueryDeviceDescriptor(IN_CONST_PVOID MiniportDeviceContext, IN_ULONG ChildUid,
                                                  INOUT_PDXGK_DEVICE_DESCRIPTOR DeviceDescriptor)
{
    NTSTATUS St = KgQueryDeviceDescriptor(MiniportDeviceContext, ChildUid, DeviceDescriptor);

    KgTrace((PKG_ADAPTER)MiniportDeviceContext, KT_DEVDESC, ChildUid, St);
    return St;
}

static NTSTATUS APIENTRY KgTSetPowerState(IN_CONST_PVOID MiniportDeviceContext, IN_ULONG DeviceUid,
                                          IN_DEVICE_POWER_STATE DevicePowerState, IN_POWER_ACTION ActionType)
{
    NTSTATUS St = KgSetPowerState(MiniportDeviceContext, DeviceUid, DevicePowerState, ActionType);

    KgTrace((PKG_ADAPTER)MiniportDeviceContext, KT_POWER, ((DeviceUid & 0xFF) << 8) | ((ULONG)DevicePowerState & 0xFF), St);
    return St;
}

// ================================================================ v0.5: inert display DDIs
// Render-only in Microsoft's second documented form: the full table is present, but StartDevice
// reports zero video present sources and zero children, so no VidPn path, source or target ever
// exists.  These entry points therefore have nothing to drive; each one answers the empty
// topology consistently and touches no hardware.  All are non-paged and IRQL-agnostic.
static NTSTATUS APIENTRY KgIsSupportedVidPn(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_ISSUPPORTEDVIDPN pIsSupportedVidPn)
{
    NTSTATUS St = STATUS_INVALID_PARAMETER;

    if (pIsSupportedVidPn != NULL) {
        pIsSupportedVidPn->IsVidPnSupported = TRUE;   // the only VidPn possible here is the empty one
        St = STATUS_SUCCESS;
    }
    KgTrace((PKG_ADAPTER)hAdapter, KT_ISSUPPORTEDVIDPN, 0, St);
    return St;
}

static NTSTATUS APIENTRY KgRecommendFunctionalVidPn(IN_CONST_HANDLE hAdapter,
                                                    IN_CONST_PDXGKARG_RECOMMENDFUNCTIONALVIDPN_CONST pRecommendFunctionalVidPn)
{
    UNREFERENCED_PARAMETER(pRecommendFunctionalVidPn);
    KgTrace((PKG_ADAPTER)hAdapter, KT_RECOMMENDVIDPN, 0, STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN);
    return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

static NTSTATUS APIENTRY KgEnumVidPnCofuncModality(IN_CONST_HANDLE hAdapter,
                                                   IN_CONST_PDXGKARG_ENUMVIDPNCOFUNCMODALITY_CONST pEnumCofuncModality)
{
    UNREFERENCED_PARAMETER(pEnumCofuncModality);    // no paths: nothing to enumerate
    KgTrace((PKG_ADAPTER)hAdapter, KT_ENUMCOFUNC, 0, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgSetVidPnSourceVisibility(IN_CONST_HANDLE hAdapter,
                                                    IN_CONST_PDXGKARG_SETVIDPNSOURCEVISIBILITY pSetVidPnSourceVisibility)
{
    KgTrace((PKG_ADAPTER)hAdapter, KT_SRCVISIBILITY,
            (pSetVidPnSourceVisibility != NULL) ? pSetVidPnSourceVisibility->VidPnSourceId : 0xFFFF, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgCommitVidPn(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_COMMITVIDPN_CONST pCommitVidPn)
{
    UNREFERENCED_PARAMETER(pCommitVidPn);           // the empty VidPn: nothing to program
    KgTrace((PKG_ADAPTER)hAdapter, KT_COMMITVIDPN, 0, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgUpdateActiveVidPnPresentPath(IN_CONST_HANDLE hAdapter,
                                                        IN_CONST_PDXGKARG_UPDATEACTIVEVIDPNPRESENTPATH_CONST pUpdate)
{
    UNREFERENCED_PARAMETER(pUpdate);
    KgTrace((PKG_ADAPTER)hAdapter, KT_UPDATEPATH, 0, STATUS_INVALID_PARAMETER);
    return STATUS_INVALID_PARAMETER;                // there is no path to update
}

static NTSTATUS APIENTRY KgRecommendMonitorModes(IN_CONST_HANDLE hAdapter,
                                                 IN_CONST_PDXGKARG_RECOMMENDMONITORMODES_CONST pRecommendMonitorModes)
{
    UNREFERENCED_PARAMETER(pRecommendMonitorModes);
    KgTrace((PKG_ADAPTER)hAdapter, KT_MONITORMODES, 0, STATUS_SUCCESS);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY KgQueryVidPnHWCapability(IN_CONST_HANDLE i_hAdapter,
                                                  INOUT_PDXGKARG_QUERYVIDPNHWCAPABILITY io_pVidPnHWCaps)
{
    UNREFERENCED_PARAMETER(io_pVidPnHWCaps);
    KgTrace((PKG_ADAPTER)i_hAdapter, KT_VIDPNHWCAPS, 0, STATUS_INVALID_PARAMETER);
    return STATUS_INVALID_PARAMETER;                // no source/target pair exists
}

static NTSTATUS APIENTRY KgSetVidPnSourceAddress(IN_CONST_HANDLE hAdapter,
                                                 IN_CONST_PDXGKARG_SETVIDPNSOURCEADDRESS pSetVidPnSourceAddress)
{
    KgTrace((PKG_ADAPTER)hAdapter, KT_SETSRCADDR,
            (pSetVidPnSourceAddress != NULL) ? pSetVidPnSourceAddress->VidPnSourceId : 0xFFFF, STATUS_INVALID_PARAMETER);
    return STATUS_INVALID_PARAMETER;                // no source exists
}

static NTSTATUS APIENTRY KgControlInterrupt(IN_CONST_HANDLE hAdapter, IN_CONST_DXGK_INTERRUPT_TYPE InterruptType,
                                           IN_BOOLEAN EnableInterrupt)
{
    NTSTATUS St;

    // No source exists, so a vsync interrupt never fires; enabling/disabling it is accepted as a no-op.
    St = (InterruptType == DXGK_INTERRUPT_CRTC_VSYNC) ? STATUS_SUCCESS : STATUS_NOT_IMPLEMENTED;
    KgTrace((PKG_ADAPTER)hAdapter, KT_CONTROLINT, ((ULONG)InterruptType << 1) | (EnableInterrupt ? 1u : 0u), St);
    return St;
}

static NTSTATUS APIENTRY KgGetScanLine(IN_CONST_HANDLE hAdapter, INOUT_PDXGKARG_GETSCANLINE pGetScanLine)
{
    KgTrace((PKG_ADAPTER)hAdapter, KT_GETSCANLINE,
            (pGetScanLine != NULL) ? pGetScanLine->VidPnTargetId : 0xFFFF, STATUS_INVALID_PARAMETER);
    return STATUS_INVALID_PARAMETER;                // no target exists
}

static NTSTATUS APIENTRY KgSetPointerPosition(IN_CONST_HANDLE hAdapter,
                                              IN_CONST_PDXGKARG_SETPOINTERPOSITION pSetPointerPosition)
{
    UNREFERENCED_PARAMETER(pSetPointerPosition);
    KgTrace((PKG_ADAPTER)hAdapter, KT_POINTERPOS, 0, STATUS_NOT_SUPPORTED);
    return STATUS_NOT_SUPPORTED;                    // no hardware pointer (MaxPointerWidth 0)
}

static NTSTATUS APIENTRY KgSetPointerShape(IN_CONST_HANDLE hAdapter, IN_CONST_PDXGKARG_SETPOINTERSHAPE pSetPointerShape)
{
    UNREFERENCED_PARAMETER(pSetPointerShape);
    KgTrace((PKG_ADAPTER)hAdapter, KT_POINTERSHAPE, 0, STATUS_NOT_SUPPORTED);
    return STATUS_NOT_SUPPORTED;
}

// Bugcheck-time display: the panel belongs to the Basic Display Driver, never to this adapter.
static NTSTATUS APIENTRY KgSystemDisplayEnable(_In_ PVOID MiniportDeviceContext, _In_ D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
                                               _In_ PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS Flags, _Out_ UINT *Width,
                                               _Out_ UINT *Height, _Out_ D3DDDIFORMAT *ColorFormat)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);  // may run at bugcheck time: no trace, no locks
    UNREFERENCED_PARAMETER(TargetId);
    UNREFERENCED_PARAMETER(Flags);
    if (Width != NULL) {
        *Width = 0;
    }
    if (Height != NULL) {
        *Height = 0;
    }
    if (ColorFormat != NULL) {
        *ColorFormat = D3DDDIFMT_UNKNOWN;
    }
    return STATUS_NOT_SUPPORTED;
}

static VOID APIENTRY KgSystemDisplayWrite(_In_ PVOID MiniportDeviceContext, _In_ PVOID Source, _In_ UINT SourceWidth,
                                          _In_ UINT SourceHeight, _In_ UINT SourceStride, _In_ UINT PositionX,
                                          _In_ UINT PositionY)
{
    UNREFERENCED_PARAMETER(MiniportDeviceContext);
    UNREFERENCED_PARAMETER(Source);
    UNREFERENCED_PARAMETER(SourceWidth);
    UNREFERENCED_PARAMETER(SourceHeight);
    UNREFERENCED_PARAMETER(SourceStride);
    UNREFERENCED_PARAMETER(PositionX);
    UNREFERENCED_PARAMETER(PositionY);
}

static NTSTATUS APIENTRY KgStopDeviceAndReleasePostDisplayOwnership(_In_ PVOID MiniportDeviceContext,
                                                                    _In_ D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
                                                                    _Out_ PDXGK_DISPLAY_INFORMATION DisplayInfo)
{
    // Not the POST device (SupportNonVGA stays FALSE, the boot framebuffer is not in our resources).
    if (DisplayInfo != NULL) {
        RtlZeroMemory(DisplayInfo, sizeof(*DisplayInfo));
    }
    KgTrace((PKG_ADAPTER)MiniportDeviceContext, KT_RELEASEPOST, TargetId, STATUS_NOT_SUPPORTED);
    return STATUS_NOT_SUPPORTED;
}

// ================================================================ DriverEntry
DRIVER_INITIALIZE DriverEntry;

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    DRIVER_INITIALIZATION_DATA Init;

    gDriverObject = DriverObject;
    gRegPath.Buffer        = gRegPathBuf;
    gRegPath.MaximumLength = sizeof(gRegPathBuf);
    gRegPath.Length        = 0;
    if (RegistryPath != NULL && RegistryPath->Length < sizeof(gRegPathBuf)) {
        RtlCopyUnicodeString(&gRegPath, RegistryPath);
    }

    RtlZeroMemory(&Init, sizeof(Init));
    Init.Version = DXGKDDI_INTERFACE_VERSION_WDDM2_2;   // 2.3+ would require MPO3 DDIs (0xD1 if NULL)

    Init.DxgkDdiAddDevice                      = KgAddDevice;
    Init.DxgkDdiStartDevice                    = KgStartDevice;
    Init.DxgkDdiStopDevice                     = KgStopDevice;
    Init.DxgkDdiRemoveDevice                   = KgRemoveDevice;
    Init.DxgkDdiDispatchIoRequest              = KgDispatchIoRequest;
    Init.DxgkDdiInterruptRoutine               = KgInterruptRoutine;
    Init.DxgkDdiDpcRoutine                     = KgDpcRoutine;
    Init.DxgkDdiQueryChildRelations            = KgTQueryChildRelations;
    Init.DxgkDdiQueryChildStatus               = KgTQueryChildStatus;
    Init.DxgkDdiQueryDeviceDescriptor          = KgTQueryDeviceDescriptor;
    Init.DxgkDdiSetPowerState                  = KgTSetPowerState;
    Init.DxgkDdiResetDevice                    = KgResetDevice;
    Init.DxgkDdiUnload                         = KgUnload;
    Init.DxgkDdiQueryAdapterInfo               = KgQueryAdapterInfo;
    Init.DxgkDdiCreateDevice                   = KgTCreateDevice;
    Init.DxgkDdiCreateAllocation               = KgTCreateAllocation;
    Init.DxgkDdiDestroyAllocation              = KgTDestroyAllocation;
    Init.DxgkDdiDescribeAllocation             = KgTDescribeAllocation;
    Init.DxgkDdiGetStandardAllocationDriverData = KgTGetStandardAllocationDriverData;
    Init.DxgkDdiPatch                          = KgTPatch;
    Init.DxgkDdiSubmitCommand                  = KgTSubmitCommand;
    Init.DxgkDdiPreemptCommand                 = KgTPreemptCommand;
    Init.DxgkDdiBuildPagingBuffer              = KgTBuildPagingBuffer;
    Init.DxgkDdiResetFromTimeout               = KgTResetFromTimeout;
    Init.DxgkDdiRestartFromTimeout             = KgRestartFromTimeout;
    Init.DxgkDdiEscape                         = KgTEscape;
    Init.DxgkDdiCollectDbgInfo                 = KgCollectDbgInfo;
    Init.DxgkDdiQueryCurrentFence              = KgQueryCurrentFence;
    Init.DxgkDdiDestroyDevice                  = KgTDestroyDevice;
    Init.DxgkDdiOpenAllocation                 = KgTOpenAllocation;
    Init.DxgkDdiCloseAllocation                = KgTCloseAllocation;
    Init.DxgkDdiRender                         = KgTRender;
    Init.DxgkDdiPresent                        = KgTPresent;
    Init.DxgkDdiCreateContext                  = KgTCreateContext;
    Init.DxgkDdiDestroyContext                 = KgTDestroyContext;
    Init.DxgkDdiQueryEngineStatus              = KgQueryEngineStatus;
    Init.DxgkDdiResetEngine                    = KgResetEngine;
    Init.DxgkDdiCancelCommand                  = KgCancelCommand;
    Init.DxgkDdiGetNodeMetadata                = KgTGetNodeMetadata;
    Init.DxgkDdiCalibrateGpuClock              = KgTCalibrateGpuClock;
    // WDDM 2.0 GpuMmu set; dxgkrnl 26100 refuses AddAdapter for 2.x without CalibrateGpuClock and
    // SetStablePowerState
    Init.DxgkDdiSetStablePowerState            = KgTSetStablePowerState;
    Init.DxgkDdiCreateProcess                  = KgTCreateProcess;
    Init.DxgkDdiDestroyProcess                 = KgTDestroyProcess;
    Init.DxgkDdiSubmitCommandVirtual           = KgTSubmitCommandVirtual;
    Init.DxgkDdiSetRootPageTable               = KgTSetRootPageTable;
    Init.DxgkDdiGetRootPageTableSize           = KgTGetRootPageTableSize;
    // v0.5: the display DDIs are present (inert) - render-only in the "full table, zero VidPn sources
    // and targets" form, the DDI-table shape of the drivers known to start on dxgkrnl 26100.
    // Swizzling ranges stay NULL (removed from WDDM 2; NumberOfSwizzlingRanges 0).
    Init.DxgkDdiIsSupportedVidPn               = KgIsSupportedVidPn;
    Init.DxgkDdiRecommendFunctionalVidPn       = KgRecommendFunctionalVidPn;
    Init.DxgkDdiEnumVidPnCofuncModality        = KgEnumVidPnCofuncModality;
    Init.DxgkDdiSetVidPnSourceVisibility       = KgSetVidPnSourceVisibility;
    Init.DxgkDdiCommitVidPn                    = KgCommitVidPn;
    Init.DxgkDdiUpdateActiveVidPnPresentPath   = KgUpdateActiveVidPnPresentPath;
    Init.DxgkDdiRecommendMonitorModes          = KgRecommendMonitorModes;
    Init.DxgkDdiQueryVidPnHWCapability         = KgQueryVidPnHWCapability;
    Init.DxgkDdiSetVidPnSourceAddress          = KgSetVidPnSourceAddress;
    Init.DxgkDdiControlInterrupt               = KgControlInterrupt;
    Init.DxgkDdiGetScanLine                    = KgGetScanLine;
    Init.DxgkDdiSetPointerPosition             = KgSetPointerPosition;
    Init.DxgkDdiSetPointerShape                = KgSetPointerShape;
    Init.DxgkDdiSystemDisplayEnable            = KgSystemDisplayEnable;
    Init.DxgkDdiSystemDisplayWrite             = KgSystemDisplayWrite;
    Init.DxgkDdiStopDeviceAndReleasePostDisplayOwnership = KgStopDeviceAndReleasePostDisplayOwnership;

    return DxgkInitialize(DriverObject, RegistryPath, &Init);
}
