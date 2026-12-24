/* SPDX-License-Identifier: GPL-2.0-only AND BSD-2-Clause-Patent */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /* Copyright (c) 2014-2017, Linaro Limited. All rights reserved. */ /** @file
  KlimtMemInfoLib.c — 小米 15T Pro / klimt / MT6991 的記憶體佈局

  取代 ArmVirtPkg/Library/QemuVirtMemInfoLib。

  介面來自 ArmVirtPkg/Include/Library/ArmVirtMemInfoLib.h:
      VOID EFIAPI ArmVirtGetMemoryMap (OUT ARM_MEMORY_REGION_DESCRIPTOR **);
  另需一個 CONSTRUCTOR 建立 gArmVirtSystemMemorySizeGuid 的 HOB,
  行為與 QemuVirtMemInfoLibConstructor 相同。

  ------------------------------------------------------------------
  設計原則
  ------------------------------------------------------------------
  1. QEMU 版只映射 0x08000000 起 128 MB 當 MMIO,那涵蓋 GIC 但**沒有**
     UART(0x16000000)、UFS(0x16810000)、顯示(0x32000000)。
     這裡改成整個 0..0x80000000 都當 Device 映射。
     只是建立映射而已,映射到未實作位址是無害的。

  2. **安全區完全不映射**。GenieZone 佔住 EL2 並套用 stage-2;
     誤觸 gz(0x37DE00000)、tee(0xF0600000)、BL31(0x88800000)
     會被靜默打掉、毫無訊息。留成破洞的話,誤觸至少會變成
     我們自己的 stage-1 translation fault。

  3. DRAM 只映射 0x80000000..0x88800000 —— 也就是 LK 的 mb_kernel
     (0x80000000 + 124 MB)加上緊鄰的 mb_dtb / aee / pl-* 保留區,
     止於 BL31 之前。UEFI 分配到的每一 byte 都落在 LK 本來就劃給
     kernel 的地盤內。對 M1/M2(跑到 UEFI Shell)綽綽有餘;
     之後要放 WinPE RAMDisk 再往上加 0x100000000 以上那一大塊。

  所有數值的來源與可信度標註見 Klimt.h。
**/

#include <Uefi.h>
#include <Pi/PiMultiPhase.h>
#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>

#include <Klimt.h>

#define MAX_VIRTUAL_MEMORY_MAP_DESCRIPTORS  8

/**
  建立 gArmVirtSystemMemorySizeGuid HOB,供後續階段取得系統記憶體大小。
  與 QemuVirtMemInfoLibConstructor 行為一致。

  @return  永遠回傳 RETURN_SUCCESS
**/
RETURN_STATUS
EFIAPI
KlimtMemInfoLibConstructor (
  VOID
  )
{
  UINT64         Size;
  VOID           *Hob;
  RETURN_STATUS  Status;

  //
  // klimt:把系統記憶體夾在 LK 的 mb_kernel(0x80000000 + 124 MiB)之內。
  //
  // PrePi 的 FindMemnode 會從 MTK 的 FDT 讀出 12 GiB 寫進這兩個 PCD。
  // 若照著用,ArmVirtMemoryInitPeiLib 會建出涵蓋
  // 0x80000000..0x380000000 的 resource descriptor HOB,DXE Core 於是
  // 認為那整片都可配置 —— 但我們的頁表只映射到 0x88800000,而且
  // GenieZone 就在 0x37DE00000。DXE Core 習慣從高位址往下配,
  // 第一次配置就會落在沒映射(或屬於 GZ)的位置,靜默死掉。
  //
  // 時序上來得及:本建構子由 PrePi.c 第 60 行的
  // ProcessLibraryConstructorList() 呼叫,而 MemoryPeim 在第 63 行。
  //
  // PcdSystemMemorySize 是 PcdsPatchableInModule(每個模組一份副本),
  // 但 ArmVirtMemoryInitPeiLib 與本 lib 都連進同一個 PrePi 模組,
  // 所以這裡改得到它稍後讀的那一份。
  //
  // 註:ModuleEntryPoint.S 裡也有一段夾值,那個只夾了計算堆疊位置用的
  // 暫存器,並沒有寫回 PCD 儲存空間 —— 兩處都需要。
  //
  Status = PcdSet64S (PcdSystemMemoryBase, KLIMT_DRAM_BASE);
  ASSERT_RETURN_ERROR (Status);

  Status = PcdSet64S (PcdSystemMemorySize, KLIMT_KERNEL_REGION_SIZE);
  ASSERT_RETURN_ERROR (Status);

  Size = PcdGet64 (PcdSystemMemorySize);
  Hob  = BuildGuidDataHob (&gArmVirtSystemMemorySizeGuid, &Size, sizeof Size);
  ASSERT (Hob != NULL);

  return RETURN_SUCCESS;
}

/**
  回傳建立 UEFI 頁表所需的區域描述陣列。

  @param[out] VirtualMemoryMap  以全零項結尾的描述陣列。
**/
VOID
EFIAPI
ArmVirtGetMemoryMap (
  OUT ARM_MEMORY_REGION_DESCRIPTOR  **VirtualMemoryMap
  )
{
  ARM_MEMORY_REGION_DESCRIPTOR  *Map;
  UINTN                         Index;

  ASSERT (VirtualMemoryMap != NULL);

  Map = AllocatePages (
          EFI_SIZE_TO_PAGES (
            sizeof (ARM_MEMORY_REGION_DESCRIPTOR) *
            MAX_VIRTUAL_MEMORY_MAP_DESCRIPTORS
            )
          );
  if (Map == NULL) {
    DEBUG ((DEBUG_ERROR, "%a: 無法配置 memory map\n", __func__));
    return;
  }

  Index = 0;

  //
  // ---- 全部 SoC MMIO:0x00000000 .. 0x80000000 ----
  // GIC 0x0C400000、pinctrl 0x1002D000、UART 0x16000000、
  // xHCI 0x16700000、UFS 0x16810000、WDT 0x1C010000、
  // 顯示子系統 0x32000000 起,全部涵蓋。
  //
  Map[Index].PhysicalBase = 0x00000000ULL;
  Map[Index].VirtualBase  = 0x00000000ULL;
  Map[Index].Length       = KLIMT_DRAM_BASE;            // 0x80000000
  Map[Index].Attributes   = ARM_MEMORY_REGION_ATTRIBUTE_DEVICE;
  Index++;

  //
  // ---- DRAM:0x80000000 .. 0x88800000 ----
  // 含 mb_kernel(UEFI FD 就在 0x80000000)、mb_dtb(LK 傳給我們的
  // device tree 在 0x87C80000)、aee_debug_kinfo、minirdump、
  // pl-drambuf、pl-boottag。止於 BL31 保留區之前。
  //
  Map[Index].PhysicalBase = KLIMT_DRAM_BASE;
  Map[Index].VirtualBase  = KLIMT_DRAM_BASE;
  Map[Index].Length       = KLIMT_BL31_BASE - KLIMT_DRAM_BASE;   // 0x08800000
  Map[Index].Attributes   = ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK;
  Index++;

  //
  // 破洞:BL31 0x88800000、tee 0xF0600000、gz 0x37DE00000 等等
  //       一律不映射。
  //

  //
  // ---- Framebuffer:0xFC990000 .. 0xFFFF0000 ----
  // 之後 SimpleFbDxe 的 GOP 直接寫這裡,所以走 uncached,
  // 不要讓內容卡在 cache 中。
  // 注意:面板是 DSC command mode,寫入不會自動上螢幕,
  //       還需要 DSI trigger。這塊映射先備著。
  //
  Map[Index].PhysicalBase = KLIMT_FB_BASE;
  Map[Index].VirtualBase  = KLIMT_FB_BASE;
  Map[Index].Length       = KLIMT_FB_SIZE;
  Map[Index].Attributes   = ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED;
  Index++;

  // 結尾標記
  ZeroMem (&Map[Index], sizeof (ARM_MEMORY_REGION_DESCRIPTOR));
  Index++;

  ASSERT (Index <= MAX_VIRTUAL_MEMORY_MAP_DESCRIPTORS);

  *VirtualMemoryMap = Map;
}
