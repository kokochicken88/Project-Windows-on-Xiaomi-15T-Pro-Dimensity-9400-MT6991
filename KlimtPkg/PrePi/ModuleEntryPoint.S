//
//  Copyright (c) 2011-2026, ARM Limited. All rights reserved.
//  Copyright (c) 2015-2016, Linaro Limited. All rights reserved.
//
//  SPDX-License-Identifier: BSD-2-Clause-Patent
//
//

#include <AsmMacroLib.h>

ASM_FUNC(_ModuleEntryPoint)
  //
  // If we are booting from RAM using the Linux kernel boot protocol, x0 will
  // point to the DTB image in memory. Otherwise, use the default value defined
  // by the platform.
  //
  cbnz  x0, 0f
  LDR_LIT(x0, PcdGet64 (PcdDeviceTreeInitialBaseAddress))

0:mov   x28, x0             // preserve DTB pointer
  mov   x27, x1             // preserve base of image pointer

  // The TPIDR_EL0 register is used to store the HobList pointer.
  // The register value is unknown at reset, so clear the register
  // to prevent early callers of GetHobList(), i.e. before the HOB list
  // has been setup in PrePiMain() from getting an invalid value.
  msr   tpidr_el0, xzr

  // Enable Floating Point. This needs to be done before entering C code, which
  // may use FP/SIMD registers.
  bl    ArmEnableVFP

  bl    ASM_PFX(DiscoverDramFromDt)

  //
  // ===== klimt 診斷探針(可移動)=====
  // 停用 MTK 看門狗。執行到這裡 -> 手機卡住不重啟;沒到 -> 反覆重啟。
  // 要縮小範圍時整塊剪下,貼到想測試的位置即可。
  // 用 x16/x17(IP0/IP1),此處 x20/x27/x28 都還沒被寫入,安全。
  //
//  movz  x16, #0x1c01, lsl #16     // WDT base 0x1C010000
//  movz  w17, #0x2200, lsl #16     // MODE key,EN=0 -> 停用
//  str   w17, [x16]
//  movz  w17, #0x1971              // RESTART key,餵一次
//  str   w17, [x16, #8]
//  movz  w17, #0x2200, lsl #16
//  str   w17, [x16]
  // ===== 探針結束 =====
  // Get ID of this CPU in Multicore system
  bl    ASM_PFX(ArmReadMpidr)
  // Keep a copy of the MpId register value
  mov   x20, x0

// Check if we can install the stack at the top of the System Memory or if we need
// to install the stacks at the bottom of the Firmware Device (case the FD is located
// at the top of the DRAM)
_SetupStackPosition:
  // Compute Top of System Memory
  LDR_LIT(x1, PcdGet64 (PcdSystemMemoryBase))
  LDR_LIT(x2, PcdGet64 (PcdSystemMemorySize))
  //
  // klimt: 把系統記憶體上限夾到 LK 的 mb_kernel 區(0x80000000 + 124 MiB)。
  // FDT 回報 12 GiB,照那個算的話 UEFI 區域會落在 0x37C000000..0x380000000,
  // 而 GenieZone 就在 0x37DE00000 —— 一寫入就是 stage-2 abort,整個 VM 被收掉。
  //
  MOV32 (x3, 0x07C80000)
  cmp   x2, x3
  csel  x2, x2, x3, lo      // x2 = min(x2, 0x07C80000)
  sub   x2, x2, #1
  add   x1, x1, x2      // x1 = SystemMemoryTop = PcdSystemMemoryBase + PcdSystemMemorySize

  // Calculate Top of the Firmware Device
  LDR_LIT(x2, PcdGet64 (PcdFdBaseAddress))
  MOV32 (w3, FixedPcdGet32 (PcdFdSize) - 1)
  add   x3, x3, x2      // x3 = FdTop = PcdFdBaseAddress + PcdFdSize

  // UEFI Memory Size (stacks are allocated in this region)
  MOV32 (x4, FixedPcdGet32(PcdSystemMemoryUefiRegionSize))

  //
  // Reserve the memory for the UEFI region (contain stacks on its top)
  //

  // Calculate how much space there is between the top of the Firmware and the Top of the System Memory
  subs  x0, x1, x3   // x0 = SystemMemoryTop - FdTop
  b.mi  _SetupStack  // Jump if negative (FdTop > SystemMemoryTop). Case when the PrePi is in XIP memory outside of the DRAM
  cmp   x0, x4
  b.ge  _SetupStack

  // Case the top of stacks is the FdBaseAddress
  mov   x1, x2

_SetupStack:
  // x1 contains the top of the stack (and the UEFI Memory)

  // Because the 'push' instruction is equivalent to 'stmdb' (decrement before), we need to increment
  // one to the top of the stack. We check if incrementing one does not overflow (case of DRAM at the
  // top of the memory space)
  adds  x21, x1, #1
  b.cs  _SetupOverflowStack

_SetupAlignedStack:
  mov   x1, x21
  b     _GetBaseUefiMemory

_SetupOverflowStack:
  // Case memory at the top of the address space. Ensure the top of the stack is EFI_PAGE_SIZE
  // aligned (4KB)
  and   x1, x1, ~EFI_PAGE_MASK

_GetBaseUefiMemory:
  // Calculate the Base of the UEFI Memory
  sub   x21, x1, x4

_GetStackBase:
  // r1 = The top of the Mpcore Stacks
  mov   sp, x1

  // Stack for the primary core = PrimaryCoreStack
  MOV32 (x2, FixedPcdGet32(PcdCPUCorePrimaryStackSize))
  sub   x22, x1, x2

  mov   x0, x20
  mov   x1, x21
  mov   x2, x22

  // Set the frame pointer to NULL so any backtraces terminate here
  mov   x29, xzr

  // Jump to PrePiCore C code
  //    x0 = MpId
  //    x1 = UefiMemoryBase
  //    x2 = StacksBase
  bl    ASM_PFX(CEntryPoint)

_NeverReturn:
  b _NeverReturn

// VOID
// DiscoverDramFromDt (
//   VOID   *DeviceTreeBaseAddress,   // passed by loader in x0, preserved in x28
//   VOID   *ImageBase                // passed by FDF trampoline in x1, preserved in x27
//   );
ASM_PFX(DiscoverDramFromDt):
  mov   x29, x30            // preserve LR

  //
  // The base of the runtime image has been preserved in x27. Check whether
  // the expected magic number can be found in the header.
  //
  LDR_LIT_TMP(w8, .LArm64LinuxMagic, x8)
  ldr   w9, [x27, #0x38]
  cmp   w8, w9
  bne   .Lout

  //
  //
  // OK, so far so good. We have confirmed that we likely have a DTB and are
  // booting via the arm64 Linux boot protocol. Update the base-of-image PCD
  // to the actual relocated value, and add the shift of PcdFdBaseAddress to
  // PcdFvBaseAddress as well
  //
  adr   x8, PcdGet64 (PcdFdBaseAddress)
  adr   x9, PcdGet64 (PcdFvBaseAddress)
  ldr   x6, [x8]
  ldr   x7, [x9]
  sub   x7, x7, x6
  add   x7, x7, x27
  str   x27, [x8]
  str   x7, [x9]

  //
  // The runtime address may be different from the link time address so fix
  // up the PE/COFF relocations. Since we are calling a C function, use the
  // window at the beginning of the FD image as a temp stack.
  //
  mov   x0, x7
  adr   x1, PeCoffLoaderImageReadFromMemory

  //
  // klimt 修正 1:暫時堆疊
  //
  // 上游是 mov sp, x7,而 x7 = (PcdFvBaseAddress - PcdFdBaseAddress) + x27。
  // 兩個 PCD 若在連結期都是 0,x7 就等於 x27 = FD 的執行期基底。
  // LK 把我們載到 0x80000000,正好是 DRAM 最起點 —— 堆疊往下長會落到
  // 0x7FFFFFF8,那已經是 MMIO 空間,RelocatePeCoffImage 第一條 stp 就爆。
  // QEMU 的 -kernel 會照 text_offset 載到 0x40080000,底下還有合法 DRAM,
  // 所以上游從來沒撞過這個。
  //
  // 改成指向 FD 之後 4 MiB(0x80400000)。FD 只有 3 MiB,往下還有 1 MiB
  // 餘裕才會碰到 FD 尾端,而且整段都在 LK 的 mb_kernel(0x80000000+124MiB)內。
  // 注意不能動 x7 本身:它還要存進 PcdFvBaseAddress,也是下面那個 bl 的第一個參數。
  //
  add   x10, x27, #0x400, lsl #12   // x10 = x27 + 0x400000
  mov   sp, x10

  bl    RelocatePeCoffImage

  //
  // Discover the memory size and offset from the DTB, and record in the
  // respective PCDs. This will also return false if a corrupt DTB is
  // encountered.
  //
  mov   x0, x28
  adr   x1, PcdGet64 (PcdSystemMemoryBase)
  adr   x2, PcdGet64 (PcdSystemMemorySize)
  bl    FindMemnode
  cbz   x0, .Lout

  //
  // klimt 修正 2:不複製 DTB
  //
  // 上游會把 DTB 複製到 FD 開頭 0x40 之後的「空窗」(大小由 .fdf 決定)。
  // MTK 的裝置樹遠比 QEMU 那份極簡的 virt DT 龐大(klimt 的 /proc/device-tree
  // 有一萬七千多個節點檔),很可能塞不下而直接覆蓋掉後面的 FV,
  // 那會在毫無徵兆的情況下把整個韌體毀掉。
  //
  // 不複製也安全:PcdSystemMemorySize 已被夾在 mb_kernel 之內
  //(0x80000000..0x87C80000),而 LK 的 mb_dtb 就在 0x87C80000,
  // 剛好落在 UEFI 配置範圍之外,不會被覆蓋;同時它仍在
  // KlimtMemInfoLib 映射的 0x80000000..0x88800000 區間內,讀得到。
  // 所以直接把 PCD 指向 LK 給的那一份即可。
  //
  adr   x8, PcdGet64 (PcdDeviceTreeInitialBaseAddress)
  str   x28, [x8]

.Lout:
  ret    x29

.LArm64LinuxMagic:
  .byte   0x41, 0x52, 0x4d, 0x64
