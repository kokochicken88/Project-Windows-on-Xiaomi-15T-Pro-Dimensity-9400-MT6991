/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtAcpiDxe v0.43（2026-12-29）——PPTT 改成第 3 版格式：每個快取各有一個不重複的 Cache ID；每顆核心有自己的 L1I／L1D／L2 節點，
  L2 的「下一層」填 0（私有清單到核心為止），共用的 L3 只掛在封裝上。v0.41／v0.42 從每顆核心的 L2 連到 L3，Windows 仍顯示 96 MB；
  這版在實機上顯示正確。
  ——以下為 v0.42 說明——
  KlimtAcpiDxe v0.42（2026-12-29）——PPTT 快取欄位全部填滿（組數、路數…；L3 與開機核心的由暫存器讀），並加一層叢集節點放 L3。
  v0.41 的表 Windows 沒有採用（仍顯示 96 MB），當時推測是有欄位標成無效（不是，見上）。
  ——以下為 v0.41 說明——
  KlimtAcpiDxe v0.41（2026-12-29）——PPTT 加快取描述：L3 12 MB 由 8 核共用。其餘同 v0.40。
  ——以下為 v0.40 說明——
  KlimtAcpiDxe v0.40（2026-12-27）——多核心：MADT 列全部 8 顆。開機核心排第一並標 Enabled，其餘只標 Online Capable
  （bit 3），由 ApBridgeDxe 逐顆實測、確認副核心進入點拿得到 x0 之後才改成 Enabled 並填 ParkedAddress；沒有人測或測不過
  就維持單核，和以前一樣。順序＝開機核心、X925、X4、A720，cpu3 最後（守信箱的那顆，最後才由 Windows 啟動）。
  加 PPTT：一個實體封裝、8 個核心（沒有它 Windows 會把每顆核心當成一個插槽）。DSDT v0.40：CPU0～CPU7，CPU1 起的 _STA 讀
  旗標頁 +0x10 的位元遮罩（KlimtFlagPage.h，由 Boot Menu 照實測結果寫入）。效率等級改為 A720 0、X4 1、X925 2。
  ——以下為 v0.11 說明——
  KlimtAcpiDxe v0.11（2026-11-28）——DSDT 加 \_SB.GPU0（Mali-G925，_HID KLMT0010，render-only WDDM 驅動 KlimtGpu.sys 用）：
  資源＝Mali 0x48000000/0x480000、GPUEB GPR＋信箱 SRAM 頁 0x4B09F000、信箱暫存器 0x4B170000、MFG_RPC 0x4B800000、
  JOB 中斷 GSIV 638（DT SPI 606，level high）、_CCA 0。_STA 讀一頁 ACPI NVS 旗標（OperationRegion GFLG）：只有
  GMAG＝0x30555047（"GPU0"）才回 0x0F，否則 0（裝置不存在）。旗標頁由本驅動配置、清 0，並以設定表 GUID
  KLIMT_GPU_FLAG_GUID 公布位址；KlimtGpuProbeDxe v0.9 在 G4 自測通過且沒有 \klimt\gpu\nowddm 時才寫入魔數。
  AML 內 OperationRegion 位址的佔位值 0x5A5AF000 在複製 DSDT 後改成旗標頁位址並重算校驗和；配置失敗時改指向
  DSDT 自己的表頭（GMAG 讀到 "DSDT"≠魔數 → GPU0 隱藏）。其餘同 v0.10。
  ——以下為 v0.10 說明——
  KlimtAcpiDxe v0.10（2026-11-08）——CpuBoost 改照原廠 mediatek-cpufreq-hw.ko 的流程（逆向：cpu_init 寫 domain ENABLE(+0x84)=1；
  target_index：FDVFS 魔數 0x0C2C2034==0xABCD0001 → 每核請求 0x0C220400+cpu*4 寫 ceil(kHz/26000)；否則 CSRAM+0x4CC
  (0x0C2C13DC)≠0 → PERF_STATE 寫 kHz；否則才寫索引）。v0.9 的 D2 寫索引被忽略（EN=0、格式也可能不對）。目標 CPU_BOOST_MHZ
  （預設 3730，夾在 LUT[0] 以下），寫入前後印模式判斷值，20 ms／220 ms 各量一次迴圈速率。其餘同 v0.9。
  ——以下為 v0.9 說明——
  KlimtAcpiDxe v0.9（2026-11-07）——配合 KlimtCpuSwitchDxe（UEFI 改在 cpu7＝X925 上執行）：ReadyToBoot 一開頭把 MADT 唯一的
  GICC 改成「目前核心」的 MPIDR（含效率等級）並重算校驗和；調頻改對目前核心所屬的 cpufreq domain（cpu0～3 D0、4～6 D1、
  7 D2），LUT 合理範圍放寬為 1500～4000 MHz（D2 LUT[0]＝3730 MHz）。其餘同 v0.8。
  ——以下為 v0.8 說明——
  KlimtAcpiDxe v0.8（2026-10-24）——UFS0 加 _CID "CC_010901"（v0.7 實機 Code 28：_CLS 不會產生 storufs 要的 ACPI\CC_010901）。
  ——以下為 v0.7 說明——
  KlimtAcpiDxe v0.7（2026-10-24）——DSDT 加 \_SB.UFS0（_HID KLMT0003、_CLS 01/09/01 → ACPI\CC_010901 → Windows storufs.sys；
  MMIO 0x16810000/0x3000、GSIV 352 level high、_CCA 0）。須搭配 KlimtUfsDxe v6.2（EBS 時代做 MTK 裝置重置）。其餘同 v0.6。
  ——以下為 v0.6 說明——
  KlimtAcpiDxe v0.6（2026-10-22）——DSDT 加 \_SB.TCH0（觸控，_HID KLMT0001，資源＝SPI6 0x161D0000/0x100＋GPIO
  0x1002D000/0x1000，無中斷、_CCA 0），供 Windows 觸控驅動 KlimtTouch.sys 使用。其餘同 v0.5（單核、cpu0 2.4 GHz）。
  ——以下為 v0.5 說明——
  KlimtAcpiDxe v0.5（2026-10-21）——放棄多核心、改為單核提頻。
  實機：v0.3（PSCI 7 核）Windows 只有 cpu0；v0.4（parking）BSOD 0x5C；pm7：SMC64／SMC32／SMC64(信箱)／SMC64(0)
  四種 CPU_ON 進入時 x0～x7 全為 0，HVC PSCI_VERSION 回 FFFFFFFF（無 HVC PSCI）→ GenieZone/ATF 下 Windows 無法啟動副核心。
  v0.5：MADT 只列 cpu0（避免 HAL 對 6 顆副核心逐一等逾時），DSDT 回到 v0.2（CPU0＋USB0）；
  ReadyToBoot 時寫 cpufreq-hw D0 PERF_STATE（0x0C2C0FA8）＝0 → cpu0 由 1000 MHz（PERF 14）升到 LUT[0]＝2400 MHz，
  前後以固定迴圈量測速度比並印出（不碰 PMU，避免 EL2 攔截）。MCUPM 負責 PLL／電壓。
  ——以下為 v0.3 說明——
  KlimtAcpiDxe v0.3（2026-10-21）——多核心：MADT 列 cpu0,1,2,4,5,6,7（遮罩 0xF7），DSDT 對應 7 個 ACPI0007。
  cpu3 永遠不列（送幀核心，refresh.S v1.2 另跑 USB 重新插入代理；編譯期 #error 防呆）。
  效率等級依 DT capacity：cpu0～3（714）＝0、cpu7（937）＝1、cpu4～6（1024）＝2。
  ⚠ 已知風險：GenieZone／ATF 的 PSCI CPU_ON 不把 context_id 放進 x0（pm4 實測 7/7 x0=0）。若 Windows 的副核心
  啟動依賴 x0，副核心會起不來 → 開機掛住或藍屏；屆時改走 ACPI parking protocol（v0.3b）。
  ——以下為 v0.2 說明——
  KlimtAcpiDxe v0.2（2026-10-19）——DSDT 加 \_SB.USB0（xHCI），給 Windows To Go 用。

  v0.2：wp1 實機 Windows PE（boot.wim ramdisk）已開到安裝程式語言選擇畫面（ACPI v0.1 被 Windows 接受）；
  Windows To Go 隨身碟 BSOD INACCESSIBLE_BOOT_DEVICE——Windows 看不到 USB 控制器。DSDT v0.2 加 USB0：
  _HID PNP0D10、_CCA 0（DT 無 dma-coherent）、Memory32Fixed 0x16700000／0x1000、Interrupt level high 632（SPI 0x258）。
  需配合 KlimtUsbDxe v4.0（EBS 時保留 VBUS／角色／PHY／中繼器）。

  （以下為 v0.1 說明）
  KlimtAcpiDxe v0.1（2026-10-18）——klimt（Xiaomi 15T Pro／MT6991）最小 ACPI 表，給 Windows on ARM 開機用。

  不經 AcpiTableDxe：ArmVirt 繼承來的 ACPI 鏈（PlatformHasAcpiDtDxe／OVMF AcpiPlatformDxe）靠 QEMU fw_cfg，
  實機沒有 → 本驅動自己在 4 GB 以下的一頁 EfiACPIReclaimMemory 建好全部表、自算校驗和，
  再以 gEfiAcpi20TableGuid 把 RSDP 裝進 EFI 設定表。
  表：RSDP(rev 2) → XSDT → FADT（6.3、HW-Reduced、PSCI 走 SMC、Slate）、MADT（GICC×遮罩、GICD v3、GICR 探索區）、
       GTDT（GSIV 29／30／27／26，無 MMIO 計數器）；FADT.X_DSDT → DSDT（iasl 編譯，\_SB.CPU0）。
  實機依據：GICD 0x0C400000、GICR 0x0C440000 起每核 0x20000（kernel log 實測）、GIC-700（VLPIS＝0 → 版本填 3）；
  timer PPI 13/14/11/10 flags 4（level high）；PSCIv1.1 方法 smc；MPIDR cpuN＝N<<8（DT cpus reg）。
  v0.1 的 MADT 只列 cpu0（KLIMT_ACPI_CPU_MASK 0x01）：pm4 實測 GenieZone／ATF 不傳 PSCI context_id，
  先排除多核變數；cpu3 保留給送幀核心（GOP V9.2），日後開多核也永遠不列。
  ReadyToBoot 時從設定表反查：走 XSDT 每項、重算校驗和、印出 MADT／GTDT 關鍵欄位。
**/

#include <Uefi.h>
#include <IndustryStandard/Acpi63.h>
#include <IndustryStandard/Acpi64.h>                // PPTT 第 3 版
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/Acpi.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>
#include <KlimtFlagPage.h>

#define KLIMT_CPUS            8
#define GICC_ONLINE_CAPABLE   BIT3        // v0.40：ApBridgeDxe 的約定（ACPI 6.5 的 Online Capable）——測過才能用
#define KLIMT_CPU_BOOST       1           // v0.5：1＝ReadyToBoot 時把 cpufreq-hw D0（cpu0～3）調到 OPP 0
#define CPUFREQ_D0_BASE       0x0C2C0F20UL
#define CPUFREQ_DOM_STRIDE    0x120UL     // v0.9：D1＝+0x120、D2＝+0x240
#define CPUFREQ_PERF_STATE    0x88        // OS 寫 OPP 索引（0＝最高頻）
#define CPUFREQ_HW_STATE      0x8C
#define CPUFREQ_LUT           0x00        // [11:0]＝MHz
#define CPU_BOOST_OPP         0           // D0 LUT[0]＝2400 MHz（PM1 實測；原為 PERF=14＝1000 MHz）
#define CPU_BOOST_MHZ         3730        // v0.10：目標頻率（夾在該 domain LUT[0] 以下；X925 LUT[0]＝3730）
#define CPUFREQ_ENABLE        0x84        // v0.10：原廠 cpu_init 寫 1
#define CPUHVFS_FREQ_MODE     0x0C2C13DCUL  // CSRAM 0x0C2C0F10 + 0x4CC：≠0 → PERF_STATE 寫 kHz
#define CPUHVFS_FDVFS_MAGIC   0x0C2C2034UL  // fdvfs 第 3 段 reg：==0xABCD0001 → 走 FDVFS
#define FDVFS_MAGIC_VALUE     0xABCD0001U
#define FDVFS_REQ_BASE        0x0C220400UL  // fdvfs 第 1 段 reg：每核 4 B，寫 ceil(kHz/26000)
#define CSRAM_SYS_SIG         0x0011BC00UL  // csram-sysram：==0x55AA55AA 且 +0x9C≠0 → 原廠印 "cpufreq hardware enable"
#define KLIMT_GICD_BASE       0x0C400000ULL
#define KLIMT_GICR_BASE       0x0C440000ULL
#define KLIMT_GICR_STRIDE     0x20000ULL
#define KLIMT_GICR_LEN        (8 * 0x20000)
#define KLIMT_TIMER_GSIV_SEC  29          // PPI 13
#define KLIMT_TIMER_GSIV_NS   30          // PPI 14
#define KLIMT_TIMER_GSIV_VIRT 27          // PPI 11
#define KLIMT_TIMER_GSIV_HYP  26          // PPI 10
#define KLIMT_TIMER_FLAGS     0           // level、active high（DT flags 4）

#define C_WHITE   0x00FFFFFF
#define C_CYAN    0x0000FFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED                 0x00FF0000  // v0.9

#define OFF_RSDP  0x000
#define OFF_XSDT  0x040
#define OFF_FADT  0x100
#define OFF_MADT  0x300
#define OFF_GTDT  0x600
#define OFF_DSDT  0x780
#define OFF_PPTT  0xB00      // v0.41：加了快取，搬到 DSDT 後面

// v0.11：GPU0 旗標頁（ACPI NVS）與 DSDT 內 OperationRegion 位址佔位值
#define GPU_FLAG_PLACEHOLDER  0x5A5AF000U
STATIC EFI_GUID              mGpuFlagGuid = KLIMT_FLAG_PAGE_GUID;
STATIC EFI_PHYSICAL_ADDRESS  mGpuFlag     = 0;
STATIC EFI_STATUS            mGpuFlagSts  = EFI_NOT_STARTED;
STATIC UINT32                mGpuPatchOff = 0;

STATIC CONST UINT8  mDsdtAml[] = {   // source: tools/blobsrc/Dsdt_v0_40.asl；iasl 產物（839 B，OEM rev 0x28）
  0x44, 0x53, 0x44, 0x54, 0x47, 0x03, 0x00, 0x00, 0x02, 0xE9, 0x4B, 0x4C,
  0x49, 0x4D, 0x54, 0x20, 0x4D, 0x54, 0x36, 0x39, 0x39, 0x31, 0x20, 0x20,
  0x28, 0x00, 0x00, 0x00, 0x49, 0x4E, 0x54, 0x4C, 0x28, 0x06, 0x23, 0x20,
  0x10, 0x42, 0x32, 0x5F, 0x53, 0x42, 0x5F, 0x5B, 0x80, 0x47, 0x46, 0x4C,
  0x47, 0x00, 0x0C, 0x00, 0xF0, 0x5A, 0x5A, 0x0A, 0x20, 0x5B, 0x81, 0x1F,
  0x47, 0x46, 0x4C, 0x47, 0x03, 0x47, 0x4D, 0x41, 0x47, 0x20, 0x47, 0x56,
  0x45, 0x52, 0x20, 0x47, 0x52, 0x45, 0x53, 0x20, 0x47, 0x53, 0x45, 0x51,
  0x20, 0x43, 0x4D, 0x53, 0x4B, 0x20, 0x14, 0x17, 0x43, 0x53, 0x54, 0x41,
  0x01, 0xA0, 0x0E, 0x7B, 0x7A, 0x43, 0x4D, 0x53, 0x4B, 0x68, 0x00, 0x01,
  0x00, 0xA4, 0x0A, 0x0F, 0xA4, 0x00, 0x5B, 0x82, 0x24, 0x43, 0x50, 0x55,
  0x30, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x41, 0x43, 0x50, 0x49, 0x30,
  0x30, 0x30, 0x37, 0x00, 0x08, 0x5F, 0x55, 0x49, 0x44, 0x00, 0x14, 0x09,
  0x5F, 0x53, 0x54, 0x41, 0x00, 0xA4, 0x0A, 0x0F, 0x5B, 0x82, 0x27, 0x43,
  0x50, 0x55, 0x31, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x41, 0x43, 0x50,
  0x49, 0x30, 0x30, 0x30, 0x37, 0x00, 0x08, 0x5F, 0x55, 0x49, 0x44, 0x01,
  0x14, 0x0C, 0x5F, 0x53, 0x54, 0x41, 0x00, 0xA4, 0x43, 0x53, 0x54, 0x41,
  0x01, 0x5B, 0x82, 0x29, 0x43, 0x50, 0x55, 0x32, 0x08, 0x5F, 0x48, 0x49,
  0x44, 0x0D, 0x41, 0x43, 0x50, 0x49, 0x30, 0x30, 0x30, 0x37, 0x00, 0x08,
  0x5F, 0x55, 0x49, 0x44, 0x0A, 0x02, 0x14, 0x0D, 0x5F, 0x53, 0x54, 0x41,
  0x00, 0xA4, 0x43, 0x53, 0x54, 0x41, 0x0A, 0x02, 0x5B, 0x82, 0x29, 0x43,
  0x50, 0x55, 0x33, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x41, 0x43, 0x50,
  0x49, 0x30, 0x30, 0x30, 0x37, 0x00, 0x08, 0x5F, 0x55, 0x49, 0x44, 0x0A,
  0x03, 0x14, 0x0D, 0x5F, 0x53, 0x54, 0x41, 0x00, 0xA4, 0x43, 0x53, 0x54,
  0x41, 0x0A, 0x03, 0x5B, 0x82, 0x29, 0x43, 0x50, 0x55, 0x34, 0x08, 0x5F,
  0x48, 0x49, 0x44, 0x0D, 0x41, 0x43, 0x50, 0x49, 0x30, 0x30, 0x30, 0x37,
  0x00, 0x08, 0x5F, 0x55, 0x49, 0x44, 0x0A, 0x04, 0x14, 0x0D, 0x5F, 0x53,
  0x54, 0x41, 0x00, 0xA4, 0x43, 0x53, 0x54, 0x41, 0x0A, 0x04, 0x5B, 0x82,
  0x29, 0x43, 0x50, 0x55, 0x35, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x41,
  0x43, 0x50, 0x49, 0x30, 0x30, 0x30, 0x37, 0x00, 0x08, 0x5F, 0x55, 0x49,
  0x44, 0x0A, 0x05, 0x14, 0x0D, 0x5F, 0x53, 0x54, 0x41, 0x00, 0xA4, 0x43,
  0x53, 0x54, 0x41, 0x0A, 0x05, 0x5B, 0x82, 0x29, 0x43, 0x50, 0x55, 0x36,
  0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x41, 0x43, 0x50, 0x49, 0x30, 0x30,
  0x30, 0x37, 0x00, 0x08, 0x5F, 0x55, 0x49, 0x44, 0x0A, 0x06, 0x14, 0x0D,
  0x5F, 0x53, 0x54, 0x41, 0x00, 0xA4, 0x43, 0x53, 0x54, 0x41, 0x0A, 0x06,
  0x5B, 0x82, 0x29, 0x43, 0x50, 0x55, 0x37, 0x08, 0x5F, 0x48, 0x49, 0x44,
  0x0D, 0x41, 0x43, 0x50, 0x49, 0x30, 0x30, 0x30, 0x37, 0x00, 0x08, 0x5F,
  0x55, 0x49, 0x44, 0x0A, 0x07, 0x14, 0x0D, 0x5F, 0x53, 0x54, 0x41, 0x00,
  0xA4, 0x43, 0x53, 0x54, 0x41, 0x0A, 0x07, 0x5B, 0x82, 0x4A, 0x04, 0x55,
  0x53, 0x42, 0x30, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x50, 0x4E, 0x50,
  0x30, 0x44, 0x31, 0x30, 0x00, 0x08, 0x5F, 0x55, 0x49, 0x44, 0x00, 0x08,
  0x5F, 0x43, 0x43, 0x41, 0x00, 0x14, 0x09, 0x5F, 0x53, 0x54, 0x41, 0x00,
  0xA4, 0x0A, 0x0F, 0x08, 0x5F, 0x43, 0x52, 0x53, 0x11, 0x1A, 0x0A, 0x17,
  0x86, 0x09, 0x00, 0x01, 0x00, 0x00, 0x70, 0x16, 0x00, 0x10, 0x00, 0x00,
  0x89, 0x06, 0x00, 0x01, 0x01, 0x78, 0x02, 0x00, 0x00, 0x79, 0x00, 0x5B,
  0x82, 0x47, 0x06, 0x55, 0x46, 0x53, 0x30, 0x08, 0x5F, 0x48, 0x49, 0x44,
  0x0D, 0x4B, 0x4C, 0x4D, 0x54, 0x30, 0x30, 0x30, 0x33, 0x00, 0x08, 0x5F,
  0x55, 0x49, 0x44, 0x00, 0x08, 0x5F, 0x43, 0x49, 0x44, 0x0D, 0x43, 0x43,
  0x5F, 0x30, 0x31, 0x30, 0x39, 0x30, 0x31, 0x00, 0x08, 0x5F, 0x43, 0x4C,
  0x53, 0x12, 0x06, 0x03, 0x01, 0x0A, 0x09, 0x01, 0x08, 0x5F, 0x43, 0x43,
  0x41, 0x00, 0x14, 0x09, 0x5F, 0x53, 0x54, 0x41, 0x00, 0xA4, 0x0A, 0x0F,
  0x08, 0x5F, 0x43, 0x52, 0x53, 0x11, 0x1A, 0x0A, 0x17, 0x86, 0x09, 0x00,
  0x01, 0x00, 0x00, 0x81, 0x16, 0x00, 0x30, 0x00, 0x00, 0x89, 0x06, 0x00,
  0x01, 0x01, 0x60, 0x01, 0x00, 0x00, 0x79, 0x00, 0x5B, 0x82, 0x4E, 0x04,
  0x54, 0x43, 0x48, 0x30, 0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x4B, 0x4C,
  0x4D, 0x54, 0x30, 0x30, 0x30, 0x31, 0x00, 0x08, 0x5F, 0x55, 0x49, 0x44,
  0x00, 0x08, 0x5F, 0x43, 0x43, 0x41, 0x00, 0x14, 0x09, 0x5F, 0x53, 0x54,
  0x41, 0x00, 0xA4, 0x0A, 0x0F, 0x08, 0x5F, 0x43, 0x52, 0x53, 0x11, 0x1D,
  0x0A, 0x1A, 0x86, 0x09, 0x00, 0x01, 0x00, 0x00, 0x1D, 0x16, 0x00, 0x01,
  0x00, 0x00, 0x86, 0x09, 0x00, 0x01, 0x00, 0xD0, 0x02, 0x10, 0x00, 0x10,
  0x00, 0x00, 0x79, 0x00, 0x5B, 0x82, 0x4D, 0x07, 0x47, 0x50, 0x55, 0x30,
  0x08, 0x5F, 0x48, 0x49, 0x44, 0x0D, 0x4B, 0x4C, 0x4D, 0x54, 0x30, 0x30,
  0x31, 0x30, 0x00, 0x08, 0x5F, 0x55, 0x49, 0x44, 0x00, 0x08, 0x5F, 0x43,
  0x43, 0x41, 0x00, 0x14, 0x17, 0x5F, 0x53, 0x54, 0x41, 0x00, 0xA0, 0x0E,
  0x93, 0x47, 0x4D, 0x41, 0x47, 0x0C, 0x47, 0x50, 0x55, 0x30, 0xA4, 0x0A,
  0x0F, 0xA4, 0x00, 0x08, 0x5F, 0x43, 0x52, 0x53, 0x11, 0x3E, 0x0A, 0x3B,
  0x86, 0x09, 0x00, 0x01, 0x00, 0x00, 0x00, 0x48, 0x00, 0x00, 0x48, 0x00,
  0x86, 0x09, 0x00, 0x01, 0x00, 0xF0, 0x09, 0x4B, 0x00, 0x10, 0x00, 0x00,
  0x86, 0x09, 0x00, 0x01, 0x00, 0x00, 0x17, 0x4B, 0x00, 0x10, 0x00, 0x00,
  0x86, 0x09, 0x00, 0x01, 0x00, 0x00, 0x80, 0x4B, 0x00, 0x10, 0x00, 0x00,
  0x89, 0x06, 0x00, 0x01, 0x01, 0x7E, 0x02, 0x00, 0x00, 0x79, 0x00,
};

STATIC_ASSERT (sizeof (mDsdtAml) <= OFF_PPTT - OFF_DSDT, "DSDT overlaps the PPTT");

STATIC_ASSERT (OFF_MADT + sizeof (EFI_ACPI_6_3_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER) +
               KLIMT_CPUS * sizeof (EFI_ACPI_6_3_GIC_STRUCTURE) + sizeof (EFI_ACPI_6_3_GIC_DISTRIBUTOR_STRUCTURE) +
               sizeof (EFI_ACPI_6_3_GICR_STRUCTURE) <= OFF_GTDT, "MADT overlaps the GTDT");
STATIC_ASSERT (OFF_GTDT + sizeof (EFI_ACPI_6_3_GENERIC_TIMER_DESCRIPTION_TABLE) <= OFF_DSDT, "GTDT overlaps the DSDT");

#pragma pack(1)
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER  Header;
  UINT64                       Entry[4];
} KLIMT_XSDT;
#pragma pack()

STATIC CONST EFI_GUID         mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL    *mDiag         = NULL;
STATIC EFI_EVENT              mRtbEvent      = NULL;
STATIC EFI_PHYSICAL_ADDRESS   mTables        = 0;
STATIC EFI_STATUS             mInstallStatus = EFI_NOT_STARTED;

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[96];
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

STATIC
UINT8
Sum8 (
  IN CONST VOID  *P,
  IN UINTN       Len
  )
{
  CONST UINT8  *b;
  UINT8        s;

  b = (CONST UINT8 *)P;
  s = 0;
  while (Len-- != 0) {
    s = (UINT8)(s + *b++);
  }

  return s;
}

STATIC
VOID
InitHeader (
  OUT EFI_ACPI_DESCRIPTION_HEADER  *H,
  IN  UINT32                       Signature,
  IN  UINT32                       Length,
  IN  UINT8                        Revision
  )
{
  H->Signature       = Signature;
  H->Length          = Length;
  H->Revision        = Revision;
  H->Checksum        = 0;
  CopyMem (H->OemId, "KLIMT ", 6);
  H->OemTableId      = SIGNATURE_64 ('M', 'T', '6', '9', '9', '1', ' ', ' ');
  H->OemRevision     = 1;
  H->CreatorId       = SIGNATURE_32 ('K', 'L', 'M', 'T');
  H->CreatorRevision = 1;
}

STATIC
VOID
FinishHeader (
  IN OUT EFI_ACPI_DESCRIPTION_HEADER  *H
  )
{
  H->Checksum = 0;
  H->Checksum = (UINT8)(0x100 - Sum8 (H, H->Length));
}

/**
  v0.11：把 DSDT 內唯一的 DWordConst 0x5A5AF000（0x0C 00 F0 5A 5A）改成旗標頁位址並重算校驗和。
  沒有旗標頁時改指向 DSDT 表頭本身（讀到 "DSDT"，不等於魔數 → GPU0 的 _STA 回 0）。
**/
STATIC
VOID
PatchGpuFlagAddress (
  IN OUT UINT8   *Dsdt,
  IN     UINT32  Len
  )
{
  UINT32  i;
  UINT32  Hit;
  UINT32  Count;
  UINT32  Addr;

  Hit   = 0;
  Count = 0;
  for (i = 0; i + 5 <= Len; i++) {
    if ((Dsdt[i] == 0x0C) && (Dsdt[i + 1] == 0x00) && (Dsdt[i + 2] == 0xF0) && (Dsdt[i + 3] == 0x5A) &&
        (Dsdt[i + 4] == 0x5A)) {
      Hit = i;
      Count++;
    }
  }

  if (Count != 1) {
    mGpuPatchOff = 0xFFFFFFFF;                           // 不改；SelfCheck 會報 FAIL
    return;
  }

  if ((mGpuFlag != 0) && (mGpuFlag <= 0xFFFFF000ULL)) {
    Addr = (UINT32)mGpuFlag;
  } else {
    Addr = (UINT32)(UINTN)Dsdt;                          // 表頭 "DSDT"：GPU0 隱藏
  }

  CopyMem (&Dsdt[Hit + 1], &Addr, sizeof (Addr));
  mGpuPatchOff = Hit;
  ((EFI_ACPI_DESCRIPTION_HEADER *)Dsdt)->Checksum = 0;
  ((EFI_ACPI_DESCRIPTION_HEADER *)Dsdt)->Checksum = (UINT8)(0x100 - Sum8 (Dsdt, Len));
}

/**
  v0.40：MADT。開機核心第一（ACPI 規定），其餘照 mCpuOrder；ACPI processor UID＝在表裡的順序。
  開機核心以外標 Online Capable、不標 Enabled：ApBridgeDxe 測過才會啟用，沒人測就是單核。
**/
STATIC CONST UINT8  mCpuOrder[KLIMT_CPUS] = { 7, 4, 5, 6, 0, 1, 2, 3 };     // X925、X4、X4、X4、A720……；守信箱的 cpu3 最後

STATIC
UINT32
BuildMadt (
  IN UINT8   *Base,
  IN UINT32  BootCpu
  )
{
  EFI_ACPI_6_3_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER  *Madt;
  EFI_ACPI_6_3_GIC_STRUCTURE                           *Gicc;
  EFI_ACPI_6_3_GIC_DISTRIBUTOR_STRUCTURE               *Gicd;
  EFI_ACPI_6_3_GICR_STRUCTURE                          *Gicr;
  UINT8                                                *p;
  UINT32                                               Cpu;
  UINT32                                               i;
  UINT32                                               n;

  Madt = (EFI_ACPI_6_3_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER *)(Base + OFF_MADT);
  SetMem (Madt, OFF_GTDT - OFF_MADT, 0);
  p = (UINT8 *)(Madt + 1);
  n = 0;
  for (i = 0; i <= KLIMT_CPUS; i++) {
    Cpu = (i == 0) ? BootCpu : mCpuOrder[i - 1];
    if ((i != 0) && (Cpu == BootCpu)) {
      continue;
    }

    Gicc                                = (EFI_ACPI_6_3_GIC_STRUCTURE *)p;
    Gicc->Type                          = 0x0B;                          // GICC
    Gicc->Length                        = sizeof (*Gicc);
    Gicc->CPUInterfaceNumber            = 0;                             // GICv3、沒有 GICv2 相容模式：規格要求 0
    Gicc->AcpiProcessorUid              = n;
    Gicc->Flags                         = (n == 0) ? EFI_ACPI_6_3_GIC_ENABLED : GICC_ONLINE_CAPABLE;
    Gicc->GICRBaseAddress               = 0;                             // 由 GICR 探索區提供
    Gicc->MPIDR                         = (UINT64)Cpu << 8;
    Gicc->ProcessorPowerEfficiencyClass = (Cpu <= 3) ? 0 : ((Cpu == 7) ? 2 : 1);   // A720、X4、X925
    p                                  += sizeof (*Gicc);
    n++;
  }

  Gicd                      = (EFI_ACPI_6_3_GIC_DISTRIBUTOR_STRUCTURE *)p;
  Gicd->Type                = 0x0C;                                      // GICD
  Gicd->Length              = sizeof (*Gicd);
  Gicd->PhysicalBaseAddress = KLIMT_GICD_BASE;
  Gicd->GicVersion          = 3;
  p                        += sizeof (*Gicd);
  Gicr                            = (EFI_ACPI_6_3_GICR_STRUCTURE *)p;
  Gicr->Type                      = 0x0E;                                // GICR
  Gicr->Length                    = sizeof (*Gicr);
  Gicr->DiscoveryRangeBaseAddress = KLIMT_GICR_BASE;
  Gicr->DiscoveryRangeLength      = KLIMT_GICR_LEN;
  p                              += sizeof (*Gicr);
  InitHeader (&Madt->Header, SIGNATURE_32 ('A', 'P', 'I', 'C'), (UINT32)(p - (UINT8 *)Madt),
              EFI_ACPI_6_3_MULTIPLE_APIC_DESCRIPTION_TABLE_REVISION);
  FinishHeader (&Madt->Header);
  return n;
}

/**
  PPTT（ACPI 6.4，第 3 版）：一個實體封裝，底下 8 個核心（UID 0～7，順序同 MADT）。
  ACPI 規定 Arm 的表要填滿所有快取欄位；清單只列擁有者自己的快取，共用的快取由共用者的上層節點擁有。所以：
  核心擁有 L1D、L1I（兩者的下一層都是自己的 L2），L2 的下一層是 0；L3 只由封裝擁有，全表一份。每個快取一個不重複的 ID。
  大小：L1 64+64 KB，L2 A720 512 KB、X4 1 MB、X925 2 MB，L3 12 MB。L1 4 路、L2 8 路是這幾種核心公開的規格；
  開機核心那一型與 L3 的路數直接讀 CCSIDR_EL1，讀到的大小不符時才用這裡的值。
**/
#define CORE_TYPES  3

#pragma pack(1)
typedef struct {
  EFI_ACPI_6_4_PPTT_STRUCTURE_PROCESSOR    Node;
  UINT32                                   Cache[2];             // L1D、L1I；L2 由它們的「下一層」連到
  EFI_ACPI_6_4_PPTT_STRUCTURE_CACHE        L1D;
  EFI_ACPI_6_4_PPTT_STRUCTURE_CACHE        L1I;
  EFI_ACPI_6_4_PPTT_STRUCTURE_CACHE        L2;
} KLIMT_PPTT_CORE;

typedef struct {
  EFI_ACPI_6_4_PROCESSOR_PROPERTIES_TOPOLOGY_TABLE_HEADER    Header;
  EFI_ACPI_6_4_PPTT_STRUCTURE_PROCESSOR                      Package;
  UINT32                                                     PackageCache;   // L3
  EFI_ACPI_6_4_PPTT_STRUCTURE_CACHE                          L3;
  KLIMT_PPTT_CORE                                            Core[KLIMT_CPUS];
} KLIMT_PPTT;
#pragma pack()

STATIC_ASSERT (OFF_PPTT + sizeof (KLIMT_PPTT) <= EFI_PAGE_SIZE, "PPTT does not fit the ACPI page");

/** Ways of a cache of the running core (level 1..3); 0 if it does not have the expected size. **/
STATIC
UINT32
CacheWays (
  IN UINT32   Level,
  IN BOOLEAN  Instruction,
  IN UINT32   Size
  )
{
  UINT64  Clidr;
  UINT64  Mmfr2;
  UINT64  Id;
  UINT64  Type;
  UINT32  Ways;
  UINT32  Sets;
  UINT32  Line;

  __asm__ volatile ("mrs %0, clidr_el1; mrs %1, id_aa64mmfr2_el1" : "=r" (Clidr), "=r" (Mmfr2));
  Type = (Clidr >> (3 * (Level - 1))) & 7;                               // 1 I、2 D、3 I＋D、4 unified
  if ((Type == 0) || ((Type == 4) && Instruction) || ((Type == 1) && !Instruction) || ((Type == 2) && Instruction)) {
    return 0;
  }

  __asm__ volatile ("msr csselr_el1, %1; isb; mrs %0, ccsidr_el1" : "=r" (Id) : "r" ((UINT64)(((Level - 1) << 1) | (Instruction ? 1 : 0))));
  Line = 16u << (Id & 7);
  if (((Mmfr2 >> 20) & 0xF) != 0) {                                      // FEAT_CCIDX
    Ways = (UINT32)((Id >> 3) & 0x1FFFFF) + 1;
    Sets = (UINT32)((Id >> 32) & 0xFFFFFF) + 1;
  } else {
    Ways = (UINT32)((Id >> 3) & 0x3FF) + 1;
    Sets = (UINT32)((Id >> 13) & 0x7FFF) + 1;
  }

  return ((Line == 64) && (Ways <= 255) && ((UINT64)Ways * Sets * Line == Size)) ? Ways : 0;
}

STATIC
VOID
PpttCache (
  OUT EFI_ACPI_6_4_PPTT_STRUCTURE_CACHE  *Cache,
  IN  UINT32                             Size,
  IN  UINT32                             Ways,
  IN  UINT8                              Type,
  IN  UINT32                             Next,
  IN  UINT32                             Id
  )
{
  Cache->Type                       = EFI_ACPI_6_4_PPTT_TYPE_CACHE;
  Cache->Length                     = sizeof (*Cache);
  Cache->Flags.SizePropertyValid    = 1;
  Cache->Flags.NumberOfSetsValid    = 1;
  Cache->Flags.AssociativityValid   = 1;
  Cache->Flags.AllocationTypeValid  = 1;
  Cache->Flags.CacheTypeValid       = 1;
  Cache->Flags.WritePolicyValid     = 1;
  Cache->Flags.LineSizeValid        = 1;
  Cache->Flags.CacheIdValid         = 1;
  Cache->NextLevelOfCache           = Next;
  Cache->Size                       = Size;
  Cache->NumberOfSets               = Size / 64 / Ways;
  Cache->Associativity              = (UINT8)Ways;
  Cache->Attributes.AllocationType  = (Type == EFI_ACPI_6_4_CACHE_ATTRIBUTES_CACHE_TYPE_INSTRUCTION) ?
                                      EFI_ACPI_6_4_CACHE_ATTRIBUTES_ALLOCATION_READ :
                                      EFI_ACPI_6_4_CACHE_ATTRIBUTES_ALLOCATION_READ_WRITE;
  Cache->Attributes.CacheType       = Type;
  Cache->Attributes.WritePolicy     = EFI_ACPI_6_4_CACHE_ATTRIBUTES_WRITE_POLICY_WRITE_BACK;
  Cache->LineSize                   = 64;
  Cache->CacheId                    = Id;
}

STATIC
VOID
BuildPptt (
  IN UINT8   *Base,
  IN UINT32  BootCpu
  )
{
  STATIC CONST UINT32  L2Size[CORE_TYPES] = { SIZE_512KB, SIZE_1MB, SIZE_2MB };         // A720、X4、X925
  UINT32               Ways[CORE_TYPES][3];                                             // L1D、L1I、L2
  KLIMT_PPTT           *Pptt;
  KLIMT_PPTT_CORE      *Core;
  UINT32               Cpu;
  UINT32               Type;
  UINT32               Offset;
  UINT32               L3Ways;
  UINT32               i;
  UINT32               n;

  for (i = 0; i < CORE_TYPES; i++) {
    Ways[i][0] = 4;
    Ways[i][1] = 4;
    Ways[i][2] = 8;
  }

  Type = (BootCpu <= 3) ? 0 : ((BootCpu <= 6) ? 1 : 2);
  n    = CacheWays (1, FALSE, SIZE_64KB);
  Ways[Type][0] = (n != 0) ? n : Ways[Type][0];
  n    = CacheWays (1, TRUE, SIZE_64KB);
  Ways[Type][1] = (n != 0) ? n : Ways[Type][1];
  n    = CacheWays (2, FALSE, L2Size[Type]);
  Ways[Type][2] = (n != 0) ? n : Ways[Type][2];
  L3Ways = CacheWays (3, FALSE, SIZE_8MB + SIZE_4MB);
  L3Ways = (L3Ways != 0) ? L3Ways : 12;

  Pptt = (KLIMT_PPTT *)(Base + OFF_PPTT);
  ZeroMem (Pptt, sizeof (*Pptt));
  Pptt->Package.Type                     = EFI_ACPI_6_4_PPTT_TYPE_PROCESSOR;
  Pptt->Package.Length                   = sizeof (Pptt->Package) + sizeof (Pptt->PackageCache);
  Pptt->Package.Flags.PhysicalPackage    = 1;
  Pptt->Package.NumberOfPrivateResources = 1;
  Pptt->PackageCache                     = OFFSET_OF (KLIMT_PPTT, L3);
  PpttCache (&Pptt->L3, SIZE_8MB + SIZE_4MB, L3Ways, EFI_ACPI_6_4_CACHE_ATTRIBUTES_CACHE_TYPE_UNIFIED, 0, 1);

  n = 0;
  for (i = 0; i <= KLIMT_CPUS; i++) {                                    // 同 BuildMadt 的順序
    Cpu = (i == 0) ? BootCpu : mCpuOrder[i - 1];
    if ((i != 0) && (Cpu == BootCpu)) {
      continue;
    }

    Type                                = (Cpu <= 3) ? 0 : ((Cpu <= 6) ? 1 : 2);
    Core                                = &Pptt->Core[n];
    Offset                              = (UINT32)((UINTN)Core - (UINTN)Pptt);
    Core->Node.Type                     = EFI_ACPI_6_4_PPTT_TYPE_PROCESSOR;
    Core->Node.Length                   = sizeof (Core->Node) + sizeof (Core->Cache);
    Core->Node.Flags.AcpiProcessorIdValid = 1;
    Core->Node.Flags.NodeIsALeaf        = 1;
    Core->Node.Parent                   = OFFSET_OF (KLIMT_PPTT, Package);
    Core->Node.AcpiProcessorId          = n;
    Core->Node.NumberOfPrivateResources = ARRAY_SIZE (Core->Cache);
    Core->Cache[0]                      = Offset + OFFSET_OF (KLIMT_PPTT_CORE, L1D);
    Core->Cache[1]                      = Offset + OFFSET_OF (KLIMT_PPTT_CORE, L1I);
    PpttCache (&Core->L1D, SIZE_64KB, Ways[Type][0], EFI_ACPI_6_4_CACHE_ATTRIBUTES_CACHE_TYPE_DATA,
               Offset + OFFSET_OF (KLIMT_PPTT_CORE, L2), 0x10 * (n + 1) + 1);
    PpttCache (&Core->L1I, SIZE_64KB, Ways[Type][1], EFI_ACPI_6_4_CACHE_ATTRIBUTES_CACHE_TYPE_INSTRUCTION,
               Offset + OFFSET_OF (KLIMT_PPTT_CORE, L2), 0x10 * (n + 1) + 2);
    PpttCache (&Core->L2, L2Size[Type], Ways[Type][2], EFI_ACPI_6_4_CACHE_ATTRIBUTES_CACHE_TYPE_UNIFIED, 0,
               0x10 * (n + 1) + 3);
    n++;
  }

  InitHeader (&Pptt->Header.Header, SIGNATURE_32 ('P', 'P', 'T', 'T'), sizeof (*Pptt),
              EFI_ACPI_6_4_PROCESSOR_PROPERTIES_TOPOLOGY_TABLE_REVISION);
  FinishHeader (&Pptt->Header.Header);
}

STATIC
UINT32
CurrentAff1 (
  VOID
  )
{
  UINT64  Mpidr;

  __asm__ volatile ("mrs %0, mpidr_el1" : "=r" (Mpidr));
  return (UINT32)((Mpidr >> 8) & 0xFF);
}

/**
  在 Base 開始的一頁裡建好所有表。回傳 MADT 中 GICC 的數量。
**/
STATIC
UINT32
BuildTables (
  IN UINT8  *Base
  )
{
  EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER          *Rsdp;
  KLIMT_XSDT                                            *Xsdt;
  EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE             *Fadt;
  EFI_ACPI_6_3_GENERIC_TIMER_DESCRIPTION_TABLE          *Gtdt;
  UINT8                                                 *Dsdt;
  UINT32                                                n;

  SetMem (Base, EFI_PAGE_SIZE, 0);
  Rsdp = (EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER *)(Base + OFF_RSDP);
  Xsdt = (KLIMT_XSDT *)(Base + OFF_XSDT);
  Fadt = (EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE *)(Base + OFF_FADT);
  Gtdt = (EFI_ACPI_6_3_GENERIC_TIMER_DESCRIPTION_TABLE *)(Base + OFF_GTDT);
  Dsdt = Base + OFF_DSDT;

  // DSDT：iasl 產物，已含正確校驗和
  CopyMem (Dsdt, mDsdtAml, sizeof (mDsdtAml));
  PatchGpuFlagAddress (Dsdt, (UINT32)sizeof (mDsdtAml));

  // FADT
  InitHeader (&Fadt->Header, SIGNATURE_32 ('F', 'A', 'C', 'P'), sizeof (*Fadt), EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE_REVISION);
  Fadt->PreferredPmProfile = EFI_ACPI_6_3_PM_PROFILE_TABLET;
  Fadt->Flags              = EFI_ACPI_6_3_HW_REDUCED_ACPI;
  Fadt->ArmBootArch        = EFI_ACPI_6_3_ARM_PSCI_COMPLIANT;            // PSCI_USE_HVC＝0 → SMC
  Fadt->MinorVersion       = EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE_MINOR_REVISION;
  Fadt->XDsdt              = (UINT64)(UINTN)Dsdt;
  FinishHeader (&Fadt->Header);

  n = BuildMadt (Base, CurrentAff1 ());
  BuildPptt (Base, CurrentAff1 ());

  // GTDT
  InitHeader (&Gtdt->Header, SIGNATURE_32 ('G', 'T', 'D', 'T'), sizeof (*Gtdt), EFI_ACPI_6_3_GENERIC_TIMER_DESCRIPTION_TABLE_REVISION);
  Gtdt->CntControlBasePhysicalAddress = MAX_UINT64;
  Gtdt->SecurePL1TimerGSIV            = KLIMT_TIMER_GSIV_SEC;
  Gtdt->SecurePL1TimerFlags           = KLIMT_TIMER_FLAGS;
  Gtdt->NonSecurePL1TimerGSIV         = KLIMT_TIMER_GSIV_NS;
  Gtdt->NonSecurePL1TimerFlags        = KLIMT_TIMER_FLAGS;
  Gtdt->VirtualTimerGSIV              = KLIMT_TIMER_GSIV_VIRT;
  Gtdt->VirtualTimerFlags             = KLIMT_TIMER_FLAGS;
  Gtdt->NonSecurePL2TimerGSIV         = KLIMT_TIMER_GSIV_HYP;
  Gtdt->NonSecurePL2TimerFlags        = KLIMT_TIMER_FLAGS;
  Gtdt->CntReadBasePhysicalAddress    = MAX_UINT64;
  FinishHeader (&Gtdt->Header);

  // XSDT
  InitHeader (&Xsdt->Header, SIGNATURE_32 ('X', 'S', 'D', 'T'), sizeof (*Xsdt), EFI_ACPI_6_3_EXTENDED_SYSTEM_DESCRIPTION_TABLE_REVISION);
  Xsdt->Entry[0] = (UINT64)(UINTN)Fadt;
  Xsdt->Entry[1] = (UINT64)(UINTN)(Base + OFF_MADT);
  Xsdt->Entry[2] = (UINT64)(UINTN)Gtdt;
  Xsdt->Entry[3] = (UINT64)(UINTN)(Base + OFF_PPTT);
  FinishHeader (&Xsdt->Header);

  // RSDP（rev 2）：前 20 bytes 一個校驗和，全部 36 bytes 再一個
  Rsdp->Signature = EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER_SIGNATURE;
  CopyMem (Rsdp->OemId, "KLIMT ", 6);
  Rsdp->Revision         = EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER_REVISION;
  Rsdp->RsdtAddress      = 0;
  Rsdp->Length           = sizeof (*Rsdp);
  Rsdp->XsdtAddress      = (UINT64)(UINTN)Xsdt;
  Rsdp->Checksum         = 0;
  Rsdp->ExtendedChecksum = 0;
  Rsdp->Checksum         = (UINT8)(0x100 - Sum8 (Rsdp, 20));
  Rsdp->ExtendedChecksum = (UINT8)(0x100 - Sum8 (Rsdp, sizeof (*Rsdp)));
  return n;
}

/**
  從 EFI 設定表反查我們裝的 ACPI，逐表驗證並印出。
**/
STATIC
VOID
SelfCheck (
  VOID
  )
{
  EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER         *Rsdp;
  EFI_ACPI_DESCRIPTION_HEADER                          *Xsdt;
  EFI_ACPI_DESCRIPTION_HEADER                          *T;
  EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE            *Fadt;
  EFI_ACPI_6_3_GENERIC_TIMER_DESCRIPTION_TABLE         *Gtdt;
  EFI_ACPI_DESCRIPTION_HEADER                          *Dsdt;
  UINT8                                                *p;
  UINT8                                                *End;
  UINTN                                                i;
  UINTN                                                Count;
  UINT32                                               Gicc;
  UINT32                                               Bad;
  UINT64                                               Addr;
  CHAR8                                                Sig[5];

  Rsdp = NULL;
  for (i = 0; i < gST->NumberOfTableEntries; i++) {
    if (CompareGuid (&gST->ConfigurationTable[i].VendorGuid, &gEfiAcpi20TableGuid)) {
      Rsdp = (EFI_ACPI_6_3_ROOT_SYSTEM_DESCRIPTION_POINTER *)gST->ConfigurationTable[i].VendorTable;
    }
  }

  if (Rsdp == NULL) {
    Log (C_YELLOW, "ACPI v0.43 no RSDP in config table (install %r)", mInstallStatus);
    return;
  }

  Bad = 0;
  if ((Sum8 (Rsdp, 20) != 0) || (Sum8 (Rsdp, sizeof (*Rsdp)) != 0)) {
    Bad++;
  }

  Xsdt  = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Rsdp->XsdtAddress;
  Count = (Xsdt->Length - sizeof (*Xsdt)) / 8;
  if (Sum8 (Xsdt, Xsdt->Length) != 0) {
    Bad++;
  }

  Log (C_CYAN, "ACPI v0.43 RSDP@%p rev=%u XSDT@%lx n=%u (own=%lx)", Rsdp, Rsdp->Revision, Rsdp->XsdtAddress, (UINT32)Count, mTables);
  for (i = 0; i < Count; i++) {
    CopyMem (&Addr, (UINT8 *)Xsdt + sizeof (*Xsdt) + i * 8, 8);
    T = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Addr;
    CopyMem (Sig, &T->Signature, 4);
    Sig[4] = 0;
    if (Sum8 (T, T->Length) != 0) {
      Bad++;
    }

    Log ((Sum8 (T, T->Length) == 0) ? C_GREEN : C_YELLOW, "ACPI %a @%lx len=%u rev=%u sum=%a", Sig, Addr, T->Length, T->Revision,
         (Sum8 (T, T->Length) == 0) ? "ok" : "BAD");
    if (T->Signature == SIGNATURE_32 ('F', 'A', 'C', 'P')) {
      Fadt = (EFI_ACPI_6_3_FIXED_ACPI_DESCRIPTION_TABLE *)T;
      Dsdt = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Fadt->XDsdt;
      if (Sum8 (Dsdt, Dsdt->Length) != 0) {
        Bad++;
      }

      Log (C_GREEN, "ACPI FACP flags=%x arm=%x minor=%u pm=%u DSDT@%lx len=%u sum=%a", Fadt->Flags, Fadt->ArmBootArch,
           Fadt->MinorVersion, Fadt->PreferredPmProfile, Fadt->XDsdt, Dsdt->Length, (Sum8 (Dsdt, Dsdt->Length) == 0) ? "ok" : "BAD");
    } else if (T->Signature == SIGNATURE_32 ('A', 'P', 'I', 'C')) {
      Gicc = 0;
      p    = (UINT8 *)T + sizeof (EFI_ACPI_6_3_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER);
      End  = (UINT8 *)T + T->Length;
      while ((p + 2 <= End) && (p[1] >= 2) && (p + p[1] <= End)) {
        if (p[0] == 0x0B) {
          Gicc++;
          Log (C_GREEN, "ACPI GICC uid=%u mpidr=%lx flags=%x", ((EFI_ACPI_6_3_GIC_STRUCTURE *)p)->AcpiProcessorUid,
               ((EFI_ACPI_6_3_GIC_STRUCTURE *)p)->MPIDR, ((EFI_ACPI_6_3_GIC_STRUCTURE *)p)->Flags);
        } else if (p[0] == 0x0C) {
          Log (C_GREEN, "ACPI GICD base=%lx ver=%u", ((EFI_ACPI_6_3_GIC_DISTRIBUTOR_STRUCTURE *)p)->PhysicalBaseAddress,
               ((EFI_ACPI_6_3_GIC_DISTRIBUTOR_STRUCTURE *)p)->GicVersion);
        } else if (p[0] == 0x0E) {
          Log (C_GREEN, "ACPI GICR base=%lx len=%x", ((EFI_ACPI_6_3_GICR_STRUCTURE *)p)->DiscoveryRangeBaseAddress,
               ((EFI_ACPI_6_3_GICR_STRUCTURE *)p)->DiscoveryRangeLength);
        }

        p += p[1];
      }
    } else if (T->Signature == SIGNATURE_32 ('G', 'T', 'D', 'T')) {
      Gtdt = (EFI_ACPI_6_3_GENERIC_TIMER_DESCRIPTION_TABLE *)T;
      Log (C_GREEN, "ACPI GTDT gsiv sec=%u ns=%u virt=%u hyp=%u flags=%x", Gtdt->SecurePL1TimerGSIV, Gtdt->NonSecurePL1TimerGSIV,
           Gtdt->VirtualTimerGSIV, Gtdt->NonSecurePL2TimerGSIV, Gtdt->NonSecurePL1TimerFlags);
    }
  }

  if (mGpuPatchOff == 0xFFFFFFFF) {
    Bad++;
  }

  Log ((mGpuFlag != 0) ? C_CYAN : C_YELLOW, "ACPI v0.43 GPU0 flag page %lx (%r) aml patch @%x, GMAG %08x (GPU0 %a until KlimtGpuProbeDxe sets it)",
    mGpuFlag, mGpuFlagSts, mGpuPatchOff, (mGpuFlag != 0) ? *(volatile UINT32 *)(UINTN)mGpuFlag : 0, "hidden");
  Log ((Bad == 0) ? C_GREEN : C_YELLOW, "ACPI v0.43 self-check %a (bad=%u)", (Bad == 0) ? "PASS" : "FAIL", Bad);
}

#if KLIMT_CPU_BOOST
//
// v0.5：固定迴圈速度（約 5 ms 內跑幾輪；純相對值，用來比較調頻前後）。
//
STATIC
UINT64
CpuLoopRate (
  VOID
  )
{
#if defined (MDE_CPU_AARCH64)
  UINT64  Frq;
  UINT64  T;
  UINT64  End;
  UINT64  N;
  UINTN   i;

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (Frq));
  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (T) : : "memory");
  End = T + Frq / 200;
  N   = 0;
  do {
    for (i = 0; i < 1000; i++) {
      __asm__ volatile ("" ::: "memory");
    }

    N += 1000;
    __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (T) : : "memory");
  } while (T < End);

  return N;
#else
  return 1;
#endif
}

STATIC
VOID
CpuBoost (
  VOID
  )
{
  UINT32       Aff1;
  UINT32       Dom;
  UINTN        Base;
  UINT32       Perf0, Perf1, Hw0, Hw1, En0, En1;
  UINT32       Lut0, Target, Idx, Val, Mhz;
  UINT32       FreqMode, Magic, Sig, Sig9c;
  UINT64       R0, R1, R2;
  UINT32       Pct1, Pct2;
  CONST CHAR8  *Method;

  Aff1  = CurrentAff1 ();
  Dom   = (Aff1 <= 3) ? 0 : ((Aff1 <= 6) ? 1 : 2);           // 目前核心所屬 domain
  Base  = CPUFREQ_D0_BASE + Dom * CPUFREQ_DOM_STRIDE;
  Perf0 = MmioRead32 (Base + CPUFREQ_PERF_STATE);
  Hw0   = MmioRead32 (Base + CPUFREQ_HW_STATE);
  En0   = MmioRead32 (Base + CPUFREQ_ENABLE);
  Lut0  = MmioRead32 (Base + CPUFREQ_LUT) & 0xFFF;
  if ((Lut0 < 1500) || (Lut0 > 4000)) {                     // LUT 不合理 → 不動（MCUPM 未就緒或位址不對）
    Log (C_YELLOW, "ACPI CPU D%u boost skipped: LUT[0]=%u MHz (PERF=%u HW=%x EN=%x)", Dom, Lut0, Perf0, Hw0, En0);
    return;
  }

  Target = (CPU_BOOST_MHZ < Lut0) ? CPU_BOOST_MHZ : Lut0;
  for (Idx = 0; Idx < 31; Idx++) {                          // LUT 由高到低：第一個 ≤ 目標的索引
    Mhz = MmioRead32 (Base + CPUFREQ_LUT + 4 * Idx) & 0xFFF;
    if ((Mhz == 0) || (Mhz <= Target)) {
      break;
    }
  }

  FreqMode = MmioRead32 (CPUHVFS_FREQ_MODE);
  Magic    = MmioRead32 (CPUHVFS_FDVFS_MAGIC);
  Sig      = MmioRead32 (CSRAM_SYS_SIG);
  Sig9c    = MmioRead32 (CSRAM_SYS_SIG + 0x9C);
  Log (C_CYAN, "ACPI CPU D%u mode: fdvfs=%08x freq=%x sys=%08x/%x EN=%x PERF=%x HW=%x", Dom, Magic, FreqMode, Sig,
       Sig9c, En0, Perf0, Hw0);

  R0 = CpuLoopRate ();
  MmioWrite32 (Base + CPUFREQ_ENABLE, 1);                   // 原廠 mtk_cpufreq_hw_cpu_init
  if (Magic == FDVFS_MAGIC_VALUE) {
    Val    = (Target * 1000 + 25999) / 26000;               // 原廠 cpufreq_fdvfs_switch：26 MHz 為單位、無條件進位
    Method = "FDVFS";
    MmioWrite32 (FDVFS_REQ_BASE + 4 * Aff1, Val);
  } else if (FreqMode != 0) {
    Val    = Target * 1000;                                 // 頻率模式：kHz
    Method = "kHz";
    MmioWrite32 (Base + CPUFREQ_PERF_STATE, Val);
  } else {
    Val    = Idx;                                           // 索引模式
    Method = "IDX";
    MmioWrite32 (Base + CPUFREQ_PERF_STATE, Val);
  }

  gBS->Stall (20000);
  R1 = CpuLoopRate ();
  gBS->Stall (200000);
  R2    = CpuLoopRate ();
  Perf1 = MmioRead32 (Base + CPUFREQ_PERF_STATE);
  Hw1   = MmioRead32 (Base + CPUFREQ_HW_STATE);
  En1   = MmioRead32 (Base + CPUFREQ_ENABLE);
  Pct1  = (R0 != 0) ? (UINT32)((R1 * 100) / R0) : 0;
  Pct2  = (R0 != 0) ? (UINT32)((R2 * 100) / R0) : 0;
  Log ((Pct2 >= 150) ? C_GREEN : C_YELLOW, "ACPI CPU D%u %a %u MHz (val %u) EN %x->%x PERF %x->%x HW %x->%x loop %lu->%lu->%lu = %u%%/%u%%",
       Dom, Method, Target, Val, En0, En1, Perf0, Perf1, Hw0, Hw1, R0, R1, R2, Pct1, Pct2);
}
#endif

/**
  v0.40：KlimtCpuSwitchDxe 把 UEFI 搬到別的核心後，Windows 的開機核心就是「目前核心」——以它為第一顆重建 MADT
  （位址不變，XSDT 不用改）。
**/
STATIC
VOID
RebuildForBootCpu (
  VOID
  )
{
  UINT32  Boot;

  if (mTables == 0) {
    return;
  }

  Boot = CurrentAff1 ();
  if (Boot >= KLIMT_CPUS) {
    Log (C_RED, "ACPI MADT: unexpected boot core %x", Boot);
    return;
  }

  (VOID)BuildMadt ((UINT8 *)(UINTN)mTables, Boot);
  BuildPptt ((UINT8 *)(UINTN)mTables, Boot);
  Log (C_GREEN, "ACPI MADT rebuilt: boot cpu%u, %u others wait for the core test", Boot, KLIMT_CPUS - 1);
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
  RebuildForBootCpu ();                                    // v0.40：先改 MADT，自我檢查才會印到新值
  SelfCheck ();
#if KLIMT_CPU_BOOST
  CpuBoost ();                                             // v0.10：照原廠流程把目前核心調到 CPU_BOOST_MHZ
#endif
}

EFI_STATUS
EFIAPI
KlimtAcpiDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  mGpuFlag    = 0xFFFFF000;                                // v0.11：旗標頁，4 GB 以下（DSDT 用 DWord 位址）
  mGpuFlagSts = gBS->AllocatePages (AllocateMaxAddress, EfiACPIMemoryNVS, 1, &mGpuFlag);
  if (EFI_ERROR (mGpuFlagSts)) {
    mGpuFlag = 0;
  } else {
    SetMem ((VOID *)(UINTN)mGpuFlag, EFI_PAGE_SIZE, 0);
    *(UINT32 *)(UINTN)(mGpuFlag + KLIMT_FLAG_CPUS) = 1;    // v0.40：只有 CPU0，其餘由 Boot Menu 照實測結果加
    mGpuFlagSts = gBS->InstallConfigurationTable (&mGpuFlagGuid, (VOID *)(UINTN)mGpuFlag);
    if (EFI_ERROR (mGpuFlagSts)) {
      gBS->FreePages (mGpuFlag, 1);
      mGpuFlag = 0;
    }
  }

  mTables = 0xFFFFFFFF;                                    // 4 GB 以下
  Status  = gBS->AllocatePages (AllocateMaxAddress, EfiACPIReclaimMemory, 1, &mTables);
  if (EFI_ERROR (Status)) {
    mTables        = 0;
    mInstallStatus = Status;
  } else {
    (VOID)BuildTables ((UINT8 *)(UINTN)mTables);
    mInstallStatus = gBS->InstallConfigurationTable (&gEfiAcpi20TableGuid, (VOID *)(UINTN)(mTables + OFF_RSDP));
  }

  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtbEvent);
}
