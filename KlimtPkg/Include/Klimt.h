/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  Klimt.h — 小米 15T Pro / klimt / MT6991 平台常數

  單一事實來源。.dsc 的 PCD、memory map、之後的 ACPI 表全部引用這裡。

  每一項都標了來源與可信度:
    [實測]  從裝置直接讀到的(iomem / DT / expdb / debugfs)
    [推導]  由實測值算出來、且有交叉驗證的
    [待證]  合理但尚未在硬體上確認 —— 用之前要先驗
**/

#ifndef KLIMT_H_
#define KLIMT_H_

// =====================================================================
//  DRAM 與載入位址
// =====================================================================

// [實測] expdb 的 LK log:
//   mblock-R[0].start: 0x80000000, size: 0x7c80000 map:0 name:mb_kernel
//   mblock_alloc_range: start 0x80000000, sz 0x07C80000,
//                       lower_bound 0x0, limit 0x87C80000, align 0x10000
// LK 把 boot.img 裡的 kernel 解壓縮到這一區。
#define KLIMT_KERNEL_REGION_BASE   0x80000000ULL
#define KLIMT_KERNEL_REGION_SIZE   0x07C80000ULL   // 124 MiB

// [待證] UEFI FD 的載入位址。合理推定等於 mb_kernel 基底,
//        但「LK 是否恰好跳到區域起點」尚未實測。
//        M0 payload 的 `adr x20, _head` 會給出真值 —— 拿到後回來核對。
#define KLIMT_FD_BASE              KLIMT_KERNEL_REGION_BASE

// [實測] expdb: Total DRAM = 0x300000000 (12 GiB),自 0x80000000 起
#define KLIMT_DRAM_BASE            0x80000000ULL
#define KLIMT_DRAM_SIZE            0x300000000ULL
#define KLIMT_DRAM_END             (KLIMT_DRAM_BASE + KLIMT_DRAM_SIZE)  // 0x380000000

// =====================================================================
//  絕對不可觸碰的區域(踩到會被 GenieZone 的 stage-2 打掉)
// =====================================================================
// [實測] 來自 expdb mblock 表與 kernel log 的 reserved-memory

#define KLIMT_BL31_BASE            0x88800000ULL
#define KLIMT_BL31_SIZE            0x00200000ULL   // 2 MiB

#define KLIMT_TEE_BASE             0xF0600000ULL
#define KLIMT_TEE_SIZE             0x0C000000ULL   // 192 MiB,止於 0xFC5FFFFF

#define KLIMT_MKP_BASE             0x37DA00000ULL  // security_pkvm_mkp
#define KLIMT_GZ_BASE              0x37DE00000ULL  // GenieZone 本體,32 MiB
#define KLIMT_GZLOG_BASE           0x37FE00000ULL
#define KLIMT_SECURE_ZONE_START    0x37D000000ULL  // 保守:此位址以上一律不映射

// =====================================================================
//  其他保留區(可映射,但不該拿來配置)
// =====================================================================
// [實測] expdb mblock 表

#define KLIMT_DTB_BASE             0x87C80000ULL   // mb_dtb,0x400000
#define KLIMT_AEE_KINFO_BASE       0x88080000ULL
#define KLIMT_MINIRDUMP_BASE       0x88090000ULL
#define KLIMT_PL_DRAMBUF_BASE      0x88500000ULL
#define KLIMT_PL_BOOTTAG_BASE      0x88600000ULL
#define KLIMT_BL33_BASE            0x90700000ULL   // LK 自己,0x12000000
#define KLIMT_RAMDISK_BASE         0xA6F00000ULL   // 0x4000000
                                                   // 交叉驗證:DT linux,initrd-start 相同
#define KLIMT_PSTORE_BASE          0xAEC00000ULL   // ramoops,0x410000
#define KLIMT_PSTORE_SIZE          0x00410000ULL
#define KLIMT_BL2EXT_BASE          0xB8000000ULL   // system_bl2-ext,0x2000000
#define KLIMT_AEE_LK_BASE          0xBE000000ULL   // 0x800000
#define KLIMT_ATF_LOG_BASE         0xBFC00000ULL   // 0x200000
#define KLIMT_EMI_MBIST_BASE       0xBFFF0000ULL   // 0x10000
#define KLIMT_LOG_STORE_BASE       0x37FFB0000ULL  // 0x40000

// =====================================================================
//  中斷控制器 GICv3
// =====================================================================
// [實測] /proc/iomem:
//   0c400000-0c43ffff : GICD
//   0c440000-0c63ffff : GICR

#define KLIMT_GICD_BASE            0x0C400000ULL
#define KLIMT_GICD_SIZE            0x00040000ULL
#define KLIMT_GICR_BASE            0x0C440000ULL
#define KLIMT_GICR_SIZE            0x00200000ULL

// 註:GICR 區長 0x200000,8 核。若每核 128 KiB 只需 0x100000,
//     所以 stride 可能是 0x40000(GICv4 含 VLPI 四個 frame)或保留 16 槽。
//     ArmGicDxe 與 ACPI MADT 都是給 base+length 後自行走訪,不需要這個數字,
//     但之後寫 MADT 若要逐核列出 GICR,得先確認。

// [實測] kernel log:960 SPI + 224 Extended SPI
#define KLIMT_GIC_NUM_SPI          960
#define KLIMT_GIC_NUM_ESPI         224

// =====================================================================
//  架構計時器
// =====================================================================
// [實測] kernel log: `cp15 timer(s) running at 13.00MHz (virt)`
#define KLIMT_TIMER_FREQ_HZ        13000000

// ⚠ 關鍵風險:Linux 用的是 **virtual timer (CNTV)**。
//   EDK2 的 ArmArchTimerLib 在 EL1 預設走 physical timer (CNTP)。
//   我們在 GenieZone 底下的 EL1,CNTP 不一定可用。
//   TimerDxe 起不來的話,第一個要查的就是這裡。

// =====================================================================
//  PSCI
// =====================================================================
// [實測] /proc/device-tree/psci/method = "smc"(非 hvc)
//   -> ArmPkg 要走 SMC conduit;ACPI FADT 的 PSCI_USE_HVC flag 必須是 0
#define KLIMT_PSCI_CONDUIT_SMC     1

// =====================================================================
//  UART0
// =====================================================================
// [實測] DTS serial@16000000:
//   compatible mediatek,mt6577-uart
//   reg <0x16000000 0x1000>
//   interrupts <0 0x137 4 0>   -> SPI 311
// [實測] iomem 顯示視窗 0x20 = 8 個 16550 暫存器 × 4 byte -> reg-shift 2
// [實測] kernel log base_baud 1625000 -> 時脈 1625000 × 16 = 26 MHz

#define KLIMT_UART0_BASE           0x16000000ULL
#define KLIMT_UART0_SIZE           0x00001000ULL
#define KLIMT_UART0_CLK_HZ         26000000
#define KLIMT_UART0_REG_STRIDE     4
#define KLIMT_UART0_SPI            311
#define KLIMT_UART0_GSIV           (KLIMT_UART0_SPI + 32)   // 343

// [實測] pinctrl-mt6991.ko 的 pin 表:
//   UTXD0 = GPIO160 mode 1、URXD0 = GPIO161 mode 1
//   而 pins.txt 顯示這兩支現在就是 mode 1 且 Linux 從未 claim
//   -> LK 已經 mux 好,payload 不需要自己設 pinmux
#define KLIMT_UART0_TX_GPIO        160
#define KLIMT_UART0_RX_GPIO        161

// ⚠ GPIO160/161 實體上通到哪還沒驗(候選:Type-C SBU1/SBU2、板上測試點)

// =====================================================================
//  顯示
// =====================================================================
// [實測] chosen/atag,videolfb-fb_base_l = 0xFC990000、-vramSize = 0x3660000
// [實測] /sys/class/drm/card0-DSI-1/modes = 1280x2772
// [推導] stride = 1280 × 4 = 5120;0x3660000 ÷ 5120 = 11136 行 ÷ 4 buffer
//        = 每 buffer 2784 行(2772 對齊到 16),每 buffer 0xD98000
//        0xFC990000 + 0x3660000 = 0xFFFF0000 = 保留區尾端,完全閉合

#define KLIMT_FB_BASE              0xFC990000ULL
#define KLIMT_FB_SIZE              0x03660000ULL
#define KLIMT_FB_WIDTH             1280
#define KLIMT_FB_HEIGHT            2772
#define KLIMT_FB_BYTES_PER_PIXEL   4
#define KLIMT_FB_STRIDE            (KLIMT_FB_WIDTH * KLIMT_FB_BYTES_PER_PIXEL)  // 5120
#define KLIMT_FB_BUFFER_STRIDE     0x00D98000ULL   // 5120 × 2784

// ⚠ pixel format 仍未定(BGRA / RGBA / XRGB)。四條色帶測試因為面板不刷新而無結果。
// ⚠⚠ 面板是 DSC command mode:寫 framebuffer **不會**更新畫面,必須下 DSI trigger。
//     所以 GOP 目前是「有輸出但看不到」。M2 卡在這裡。

#define KLIMT_DSI0_BASE            0x32490000ULL   // [實測] iomem / DTS
#define KLIMT_DSI0_SPI             450             // DTS interrupts <0 0x1c2 4>
#define KLIMT_DSI0_GSIV            (KLIMT_DSI0_SPI + 32)    // 482
#define KLIMT_DISPSYS_CFG_BASE     0x32000000ULL

// =====================================================================
//  儲存與 USB
// =====================================================================
// [實測] iomem / DTS
#define KLIMT_UFSHCI_BASE          0x16810000ULL
#define KLIMT_UFSPHY_BASE          0x16800000ULL
#define KLIMT_XHCI0_BASE           0x16700000ULL

// ⚠ UFS 出廠是 MCQ 模式(8 queues、depth 64、gear 4)。
//   Windows 內建的 storufs 大機率不認 MCQ,UEFI 這邊要留在 legacy single-queue。

// =====================================================================
//  雜項
// =====================================================================
#define KLIMT_PINCTRL_BASE         0x1002D000ULL   // [實測] DTS /soc/pinctrl@1002d000
#define KLIMT_WDT_BASE             0x1C010000ULL   // [實測] DTS watchdog@1c010000
#define KLIMT_WDT_MODE_OFFSET      0x00
#define KLIMT_WDT_RESTART_OFFSET   0x08
#define KLIMT_WDT_SWRST_OFFSET     0x14
#define KLIMT_WDT_MODE_KEY         0x22000000      // 寫入此值(EN=0)即停用
#define KLIMT_WDT_RESTART_KEY      0x1971
#define KLIMT_WDT_SWRST_KEY        0x1209          // 立即熱重置,DRAM 保留

// =====================================================================
//  CPU 拓撲 —— 之後寫 MADT / PPTT 用
// =====================================================================
// [實測] klimt-live.dts 的 cpus 節點,reg 欄位即 MPIDR
//   cpu@0   reg 0x000  capacity 0x2CA   A720  小
//   cpu@1   reg 0x100  capacity 0x2CA   A720  小
//   cpu@2   reg 0x200  capacity 0x2CA   A720  小
//   cpu@3   reg 0x300  capacity 0x2CA   A720  小
//   cpu@100 reg 0x400  capacity 0x400   X4    中
//   cpu@101 reg 0x500  capacity 0x400   X4    中
//   cpu@102 reg 0x600  capacity 0x400   X4    中
//   cpu@200 reg 0x700  capacity 0x3A9   X925  大
// 注意 1:節點名稱與 MPIDR 不一致,要用 reg 欄位,別照節點名。
// 注意 2:X925 的 capacity(0x3A9)比 X4(0x400)低,是熱設計結果,不是筆誤。
#define KLIMT_NUM_CORES            8

// =====================================================================
//  boot.img 打包格式(已在硬體上驗證可開機)
// =====================================================================
// kernel 必須是 LZ4 **legacy** 格式(magic 0x184C2102,`lz4 -9 -l`),
// 不能是原始 arm64 Image —— LK 會先解壓縮。
// 標頭用 packboot.py 產生的 boot header v4 即可,不需要 AVB footer。
// FD 本身必須帶合法的 arm64 Linux kernel image header
// (offset 0 是 `b`,offset 0x38 是 "ARM\x64")。

#endif // KLIMT_H_
