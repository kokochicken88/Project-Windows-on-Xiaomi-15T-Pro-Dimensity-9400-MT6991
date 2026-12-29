/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtPmProbeDxe v0.9（2026-12-27）：映像裡有 ApBridgeDxe 時跳過 PM2／PM4——副核心由它測、由它守，不能有第二個驅動去喚醒。
  其餘同 v0.8。
  ——以下為 v0.8 說明——
  KlimtPmProbeDxe v0.8（2026-11-08）：PM4 跳過「UEFI 目前所在的核心」。KlimtCpuSwitchDxe 把開機核心搬到 cpu7（X925）後，
  PM4 仍對 cpu7 呼叫 CPU_ON（對自己），x925b 實機就停在 `PM4 cpu7 via=SMC64(0) ctx=0 ...`（推定 GenieZone 把 cpu7 導進 PM4
  小程式後 CPU_OFF，整機沒有核心在跑 UEFI）。其餘同 v0.7。
  ——以下為 v0.7 說明——
  KlimtPmProbeDxe v0.7（pm7，2026-10-21）：找出能保留 PSCI context_id 的 CPU_ON 呼叫方式。
  背景：acpi3（PSCI，7 核 MADT）實機 Windows 只有 cpu0 起來；acpi4（parking protocol）→ BSOD 0x5C
  HAL_INITIALIZATION_FAILED（Windows ARM64 不接受 parking）→ 必須讓 PSCI CPU_ON 正確傳 context。
  pm4 只測過 SMC64、只記 x0（=0）。v0.7 每顆副核心測一種呼叫並給獨特 context，stub5 一進入就存 x0～x7：
    cpu1 SMC64 ctx 0x1111222233334441（重現）、cpu2 SMC32 ctx 0x5A5A0002、cpu4 SMC64 ctx＝信箱位址、
    cpu7 SMC64 ctx 0、最後才 HVC：先 HVC PSCI_VERSION 探路（合理才續），cpu5 HVC64 ctx 0x1111222233334445、
    cpu6 HVC32 ctx 0x5A5A0006。每步先印標記（HVC 若在 GenieZone 例外卡住也知道停在哪）。
  頁面改 AllocateMaxAddress 4 GB 以下（SMC32 只能傳 32 位元入口／context）。
  ——以下為 v0.6 說明——
  KlimtPmProbeDxe v0.6（2026-10-20）——加 PM3：xHCI 中斷線實測（ReadyToBoot 後約 25 秒）。

  v0.6：Windows PE 診斷（pediag v2）：ACPI USB0 有列舉、USBXHCI 在、xHCI 根集線器 ROOT_HUB30 有建立，但沒有任何 USB 裝置
  （連 VID_0000 失敗紀錄都沒有）→ 疑 Windows 收不到 xHCI 中斷（UEFI 的 xHCI 驅動一直是輪詢，這條線從未驗證）。
  PM3：記 xHCI 能力暫存器與每個 PORTSC；讀 GIC 對 INTID 632（DT SPI 0x258）的 enable／pending／觸發設定／群組／路由；
  拍全部 SPI（32～991）的 GICD_ISPENDR 快照 → 開 USBCMD.INTE＋IMAN.IE → 用 BlockIo 讀隨身碟 LBA 0（保證產生 xHCI 事件）
  → 再拍快照，印出新變 pending 的 INTID → 還原 INTE／IE、清 IMAN.IP／USBSTS.EINT 與 GIC pending。
  GIC 沒啟用這條 INTID，不會送進 CPU，不需中斷處理常式，也不影響 UEFI 輪詢式的 xHCI 驅動。

  （以下為 v0.5 說明）
  KlimtPmProbeDxe v0.5（2026-10-18）——PM2 跳過 cpu3：GOP V9.3 在 ReadyToBoot 當下就讓 cpu3 跑送幀核心，
  PM2（ReadyToBoot 後約 4 秒）不可再對 cpu3 下 CPU_ON；改測 cpu1、2、4～7 共 6 顆。

  （以下為 v0.4 說明）
  KlimtPmProbeDxe v0.4（2026-10-17）——修 PM2：小程式不再依賴 x0（context_id），改以 PC 相對定址自算信箱。

  v0.4：pm3 實機 cpu1～7 皆 pre=1（OFF）→ CPU_ON 回 0 → AFFINITY_INFO 在 1 ms（小核）／14～16 ms（大核）變 ON，
  之後 200 ms 一直 ON、從未 OFF，信箱全 0 → 核心確實上電且進入小程式，但寫信箱時就出錯卡住（未設例外向量）。
  推定 GenieZone／ATF 沒有照 PSCI 規範把 context_id 放進 x0（Linux 的次核心入口不讀 x0，Android 不會發現）。
  本版小程式：adr 取本頁實體位址、MPIDR.Aff1 算信箱（頁＋0x800＋Aff1×0x40），並把收到的 x0 記在 +40 以便驗證。

  （以下為 v0.3 說明）
  KlimtPmProbeDxe v0.3（2026-10-17）——修 PM2：輪詢改用 DC CIVAC、小程式自推快取並記 SCTLR、全程追蹤 AFFINITY_INFO。

  v0.3：pm2 實機 PSCI v1.1、CPU_ON 對 cpu1～7 全部回 0（成功），但信箱 7/7 都沒魔數；v0.2 只在有魔數時才查 AFFINITY_INFO。
  疑點：主核心輪詢用 DC IVAC（只無效）——若 GenieZone 設 HCR_EL2.DC，次核心 MMU 關閉仍走快取，IVAC 會經一致性把次核心的
  髒資料丟掉。本版：輪詢改 DC CIVAC（先寫回再無效，兩種情況都安全）；小程式寫完自己 DC CIVAC 並多記 SCTLR_EL1（+32）；
  CPU_ON 前先查一次 AFFINITY_INFO；之後每 1 ms 同時查魔數與 AFFINITY_INFO，記第一次 ON(0) 與 OFF(1) 的毫秒數，最長 200 ms。

  （以下為 v0.2 說明）
  KlimtPmProbeDxe v0.2（2026-10-17）——加入 PM2：PSCI 多核心喚醒測試（Windows 多核心與「保留一核送幀」的前提）。

  v0.2：實機 EL1、EL2 由 GenieZone 佔住（Android dmesg：All CPU(s) started at EL1；hyp-compat mediatek,geniezone-hyp；
  PSCIv1.1、SMCCC v1.4、方法 smc）。PM2 在 PM1 之後：查 PSCI 版本與 CPU_ON／AFFINITY_INFO／SYSTEM_RESET 支援；
  逐顆以 CPU_ON 喚醒 cpu1～7（DT MPIDR 0x100～0x700），每顆跑 60 bytes 小程式：MMU 關閉下把 MPIDR、CNTVCT、CurrentEL
  寫進信箱、最後寫魔數 C0DEBEEF，再自己呼叫 CPU_OFF；主核心等魔數（≤100 ms）、再以 AFFINITY_INFO 等它回到 OFF（≤100 ms）。
  快取維護自行以 DC CIVAC／DC IVAC（線長取自 CTR_EL0）處理，不新增程式庫。全程不留下執行中的核心。

  （以下為 v0.1 說明）
  KlimtPmProbeDxe v0.1（2026-10-04）——klimt（MT6991）CPU／DRAM 電源調度「唯讀」探針 PM1。

  目的：替 Windows 的 CPU DVFS（cpufreq-hw／CSRAM）與 _LPI／PPTT 準備實測資料。全部只讀，不寫任何暫存器。
  ReadyToBoot 後 PM_DELAY_100NS 印到 KlimtGopDxe 的診斷列（KlimtDiag protocol）：
    PM1 CPU  MIDR／MPIDR／CurrentEL／CNTFRQ（開機核）
    PM1 Dn   cpufreq-hw domain n（0x0C2C0F20 + n*0x120）：ENABLE(+0x84) PERF_STATE(+0x88) HW_STATE(+0x8C) LATENCY(+0x114)
    PM1 Dn LUT  LUT[0..31]（+0x00，[11:0]＝MHz；遇 0 或與前一項相同即止，同上游 mediatek-cpufreq-hw）
    PM1 Dn EM   EM_POWER_TBL（+0x90）第一項與最後一項
    PM1 DVFSRC  0x1C013000+0x5F0：[5:0] 目前等級、[13:8] 目標、b16 目標有效、[15:12] DRAM 等級
  位址皆在 KlimtMemInfoLib 的 DEVICE 區（0x0～0x80000000）內；Linux 原廠驅動也直接讀這些位址（非安全世界可存取）。
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Protocol/BlockIo.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>
#include <Protocol/ApBridge.h>
#include <KlimtQuiet.h>

#define PM_CSRAM_DOM0      0x0C2C0F20UL
#define PM_DOM_STRIDE      0x120UL
#define PM_DOMAINS         3
#define PM_REG_LUT         0x00
#define PM_REG_ENABLE      0x84
#define PM_REG_PERF_STATE  0x88
#define PM_REG_HW_STATE    0x8C
#define PM_REG_EM          0x90
#define PM_REG_LATENCY     0x114
#define PM_LUT_MAX         32
#define PM_DVFSRC_BASE     0x1C013000UL
#define PM_DVFSRC_LEVEL    0x5F0
#define PSCI_VERSION       0x84000000ULL
#define PSCI_FEATURES      0x8400000AULL
#define PSCI_CPU_ON64      0xC4000003ULL
#define PSCI_AFF_INFO64    0xC4000004ULL
#define PSCI_SYS_RESET     0x84000009ULL
#define PSCI_MIGRATE_TYPE  0x84000006ULL
#define PM2_MAGIC          0xC0DEBEEFU
#define PM2_MBOX_OFF       0x800                   // 同一頁：0x000 小程式、0x800 起每核 0x80 信箱（v0.7）
#define PSCI_CPU_ON32      0x84000003ULL
#define CTX_MBOX           0xFFFFFFFFFFFFFFFFULL  // 代表「用信箱位址當 context」
#define PM3_XHCI_BASE      0x16700000ULL           // DT xhci0@16700000（mediatek,mtk-xhci）
#define PM3_GICD_BASE      0x0C400000ULL
#define PM3_INTID          632                     // DT interrupts <0 0x258 4 0>：SPI 600 → INTID 632
#define PM3_DELAY_100NS    (21ULL * 10000000ULL)   // PM1/PM2 之後再 21 s（ReadyToBoot 後約 25 s）
#define PM_DELAY_100NS     (40ULL * 1000 * 1000)       // RTB 後 4 s（觸控、UFS 摘要之後）

#define C_WHITE   0x00FFFFFF
#define C_CYAN    0x0000FFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00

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
UINT64
ReadMidr (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, midr_el1" : "=r" (V));
  return V;
}

STATIC
UINT64
ReadMpidr (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, mpidr_el1" : "=r" (V));
  return V;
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

STATIC
UINT64
ReadCntFrq (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (V));
  return V;
}

STATIC
VOID
ProbeDomain (
  IN UINTN  Dom
  )
{
  UINTN   Base;
  UINT32  Lut[PM_LUT_MAX];
  UINT32  Prev;
  UINTN   N;
  UINTN   i;
  UINTN   q;
  CHAR8   Line[96];

  Base = PM_CSRAM_DOM0 + Dom * PM_DOM_STRIDE;
  Log (C_CYAN, "PM1 D%u EN=%08x PERF=%u HW=%u LAT=%u", (UINT32)Dom, MmioRead32 (Base + PM_REG_ENABLE),
       MmioRead32 (Base + PM_REG_PERF_STATE), MmioRead32 (Base + PM_REG_HW_STATE), MmioRead32 (Base + PM_REG_LATENCY));

  N    = 0;
  Prev = 0xFFFFFFFF;
  for (i = 0; i < PM_LUT_MAX; i++) {
    Lut[i] = MmioRead32 (Base + PM_REG_LUT + i * 4);
    if (((Lut[i] & 0xFFF) == 0) || ((Lut[i] & 0xFFF) == Prev)) {
      break;                                       // 同上游：遇 0 或與前一項相同即止
    }

    Prev = Lut[i] & 0xFFF;
    N++;
  }

  if (N == 0) {
    Log (C_YELLOW, "PM1 D%u LUT empty (raw0=%08x)", (UINT32)Dom, Lut[0]);
    return;
  }

  for (i = 0; i < N; i += 8) {
    UINTN  k;

    q = AsciiSPrint (Line, sizeof (Line), "PM1 D%u LUT%u:", (UINT32)Dom, (UINT32)i);
    for (k = i; (k < N) && (k < i + 8); k++) {
      q += AsciiSPrint (Line + q, sizeof (Line) - q, " %u", Lut[k] & 0xFFF);
    }

    Log (C_WHITE, "%a", Line);
  }

  Log (C_WHITE, "PM1 D%u n=%u raw0=%08x rawN=%08x EM0=%u EMN=%u", (UINT32)Dom, (UINT32)N, Lut[0], Lut[N - 1],
       MmioRead32 (Base + PM_REG_EM), MmioRead32 (Base + PM_REG_EM + (N - 1) * 4));
}

//
// cpu1～7 的 PSCI 入口小程式（stub5.S，116 B，as＋ld -Ttext=0；一進入就存 x0～x7）
//
STATIC CONST UINT32  mStub[] = {   // source: tools/blobsrc/stub5.S
  0x10000009, 0xD53800AA, 0xD3483D4B, 0x91200129, 0x8B0B1D29, 0xA9040520, 0xA9050D22, 0xA9061524,
  0xA9071D26, 0xF900052A, 0xD53BE042, 0xF9000922, 0xD5384243, 0xF9000D23, 0xD5381005, 0xF9001125,
  0x5297DDE4, 0x72B81BC4, 0xB9000124, 0xD5033F9F, 0xD50B7E29, 0x9101012C, 0xD50B7E2C, 0xD5033F9F,
  0xD2800040, 0xF2B08000, 0xD4000003, 0xD503205F, 0x17FFFFFF,
};

STATIC
UINT64
Psci (
  IN UINT64  Fn,
  IN UINT64  A1,
  IN UINT64  A2,
  IN UINT64  A3
  )
{
  register UINT64  x0 __asm__ ("x0") = Fn;
  register UINT64  x1 __asm__ ("x1") = A1;
  register UINT64  x2 __asm__ ("x2") = A2;
  register UINT64  x3 __asm__ ("x3") = A3;

  __asm__ volatile (
    "smc #0"
    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
    :
    : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory"
    );
  return x0;
}

STATIC
UINT64
Hvc (
  IN UINT64  Fn,
  IN UINT64  A1,
  IN UINT64  A2,
  IN UINT64  A3
  )
{
  register UINT64  x0 __asm__ ("x0") = Fn;
  register UINT64  x1 __asm__ ("x1") = A1;
  register UINT64  x2 __asm__ ("x2") = A2;
  register UINT64  x3 __asm__ ("x3") = A3;

  __asm__ volatile (
    "hvc #0"
    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
    :
    : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory"
    );
  return x0;
}

STATIC
UINT64
ReadCntVct (
  VOID
  )
{
  UINT64  v;

  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (v));
  return v;
}

/**
  Op＝0：清除並無效（DC CIVAC）；Op＝1：只無效（DC IVAC）。範圍以 CTR_EL0.DminLine 的線長對齊。
**/
STATIC
VOID
DCache (
  IN UINTN  Addr,
  IN UINTN  Len,
  IN UINTN  Op
  )
{
  UINT64  Ctr;
  UINTN   Line;
  UINTN   a;

  __asm__ volatile ("mrs %0, ctr_el0" : "=r" (Ctr));
  Line = 4U << ((Ctr >> 16) & 0xF);
  for (a = Addr & ~(Line - 1); a < Addr + Len; a += Line) {
    if (Op == 0) {
      __asm__ volatile ("dc civac, %0" : : "r" (a) : "memory");
    } else {
      __asm__ volatile ("dc ivac, %0" : : "r" (a) : "memory");
    }
  }

  __asm__ volatile ("dsb sy" : : : "memory");
}

STATIC
VOID
PsciProbe (
  VOID
  )
{
  EFI_PHYSICAL_ADDRESS  Pa;
  UINT8                 *Pg;
  UINTN                 c;
  UINTN                 t;
  UINT64                Target;
  INT64                 On;
  INT64                 Aff;
  UINT64                T0;
  volatile UINT64       *Mb;
  UINT32                Ok;
  UINT32                Off;
  INT64                 Pre;
  INT32                 OnMs;
  INT32                 OffMs;
  UINTN                 k;
  UINTN                 r;
  UINT64                Ctx;
  INT32                 Where;
  UINT32                Hits;
  BOOLEAN               Run;
  BOOLEAN               HvcOk;
  BOOLEAN               HvcTried;
  UINT64                HvcVer;
  STATIC CONST struct { UINTN Cpu; UINT64 Fn; BOOLEAN Hvc; UINT64 Ctx; CONST CHAR8 *Name; } Order[] = {
    { 1, PSCI_CPU_ON64, FALSE, 0x1111222233334441ULL, "SMC64" },
    { 2, PSCI_CPU_ON32, FALSE, 0x5A5A0002ULL,         "SMC32" },
    { 4, PSCI_CPU_ON64, FALSE, CTX_MBOX,              "SMC64(mbox)" },
    { 7, PSCI_CPU_ON64, FALSE, 0,                     "SMC64(0)" },
    { 5, PSCI_CPU_ON64, TRUE,  0x1111222233334445ULL, "HVC64" },
    { 6, PSCI_CPU_ON32, TRUE,  0x5A5A0006ULL,         "HVC32" },
  };

  HvcTried = FALSE;
  HvcVer   = 0;
  Log (C_CYAN, "PM2 PSCI ver=%x CPU_ON=%d AFF=%d SYSRST=%d MIGR=%d", (UINT32)Psci (PSCI_VERSION, 0, 0, 0),
       (INT32)Psci (PSCI_FEATURES, PSCI_CPU_ON64, 0, 0), (INT32)Psci (PSCI_FEATURES, PSCI_AFF_INFO64, 0, 0),
       (INT32)Psci (PSCI_FEATURES, PSCI_SYS_RESET, 0, 0), (INT32)Psci (PSCI_MIGRATE_TYPE, 0, 0, 0));

  Pa = 0xFFFFFFFF;                               // v0.7：SMC32 只能傳 32 位元位址
  if (EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, 1, &Pa))) {
    Log (C_YELLOW, "PM2 no page");
    return;
  }

  Pg = (UINT8 *)(UINTN)Pa;
  SetMem (Pg, EFI_PAGE_SIZE, 0);
  CopyMem (Pg, mStub, sizeof (mStub));
  DCache ((UINTN)Pg, EFI_PAGE_SIZE, 0);          // 小程式與歸零的信箱寫到 PoC（次核心 MMU 關閉直接讀記憶體）

  Ok  = 0;
  Off = 0;
  Hits = 0;
  HvcOk = FALSE;
  for (k = 0; k < sizeof (Order) / sizeof (Order[0]); k++) {
    c      = Order[k].Cpu;
    Target = (UINT64)c << 8;                     // DT cpu reg：0x100～0x700
    {
      UINT64  Self;

      __asm__ volatile ("mrs %0, mpidr_el1" : "=r" (Self));
      if (Target == (Self & 0xFFFFFF)) {           // v0.8：不對自己 CPU_ON（UEFI 已搬到這顆核心）
        Log (C_YELLOW, "PM4 cpu%u skipped: UEFI is running on it", (UINT32)c);
        continue;
      }
    }

    Mb     = (volatile UINT64 *)(Pg + PM2_MBOX_OFF + c * 0x80);
    Ctx    = (Order[k].Ctx == CTX_MBOX) ? (UINT64)(UINTN)Mb : Order[k].Ctx;
    if (Order[k].Hvc && !HvcTried) {
      HvcTried = TRUE;
      Log (C_CYAN, "PM4 HVC probe: calling HVC PSCI_VERSION (if the screen stops here, GenieZone faults on HVC)");
      HvcVer = Hvc (PSCI_VERSION, 0, 0, 0);
      HvcOk  = ((HvcVer >> 16) == 1) || (HvcVer == 0x2);
      Log (HvcOk ? C_GREEN : C_YELLOW, "PM4 HVC PSCI_VERSION=%lx -> %a", HvcVer, HvcOk ? "HVC PSCI present" : "no HVC PSCI, skip HVC CPU_ON");
    }

    if (Order[k].Hvc && !HvcOk) {
      continue;
    }

    Log (C_WHITE, "PM4 cpu%u via=%a ctx=%lx ...", (UINT32)c, Order[k].Name, Ctx);
    Pre   = (INT64)Psci (PSCI_AFF_INFO64, Target, 0, 0);
    OnMs  = -1;
    OffMs = -1;
    T0    = ReadCntVct ();
    if (Order[k].Hvc) {
      On = (INT64)Hvc (Order[k].Fn, Target, (UINT64)Pa, Ctx);
    } else {
      On = (INT64)Psci (Order[k].Fn, Target, (UINT64)Pa, Ctx);
    }

    if (Order[k].Fn == PSCI_CPU_ON32) {
      On = (INT64)(INT32)(UINT32)On;             // SMC32 回傳值為 32 位元
    }

    Aff = -9;
    for (t = 0; t < 200; t++) {
      DCache ((UINTN)Mb, 0x80, 0);               // CIVAC 兩條線
      Aff = (INT64)Psci (PSCI_AFF_INFO64, Target, 0, 0);
      if ((Aff == 0) && (OnMs < 0)) {
        OnMs = (INT32)t;
      }

      if ((Aff == 1) && (OffMs < 0) && (t > 0)) {
        OffMs = (INT32)t;
      }

      if (((UINT32)Mb[0] == PM2_MAGIC) && (Aff == 1)) {
        break;
      }

      gBS->Stall (1000);
    }

    Run = (BOOLEAN)((UINT32)Mb[0] == PM2_MAGIC);
    if (Run) {
      Ok++;
    }

    if (Aff == 1) {
      Off++;
    }

    Where = -1;
    for (r = 0; r < 8; r++) {
      if (Run && (Ctx != 0) && ((Mb[8 + r] == Ctx) || ((Order[k].Fn == PSCI_CPU_ON32) && ((UINT32)Mb[8 + r] == (UINT32)Ctx)))) {
        Where = (INT32)r;
        break;
      }
    }

    if (Where == 0) {
      Hits |= (1u << k);
    }

    Log (!Run ? C_YELLOW : ((Where == 0) ? C_GREEN : C_WHITE), "PM4 cpu%u %a on=%d %a pre=%d dt=%uus off@%dms ctx_in=%a%d",
         (UINT32)c, Order[k].Name, (INT32)On, Run ? "RUN" : "none", (INT32)Pre, Run ? (UINT32)((Mb[2] - T0) / 13) : 0, OffMs,
         (Where < 0) ? "none" : "x", Where);
    Log (C_WHITE, "PM4 cpu%u x0=%lx x1=%lx x2=%lx x3=%lx", (UINT32)c, Mb[8], Mb[9], Mb[10], Mb[11]);
    Log (C_WHITE, "PM4 cpu%u x4=%lx x5=%lx x6=%lx x7=%lx", (UINT32)c, Mb[12], Mb[13], Mb[14], Mb[15]);
  }

  Log (C_CYAN, "PM4 SUMMARY ran=%u off=%u hvc=%a ctx_in_x0:%a%a%a%a%a%a", Ok, Off, HvcTried ? (HvcOk ? "yes" : "no") : "untried",
       (Hits & 1) ? " SMC64" : "", (Hits & 2) ? " SMC32" : "", (Hits & 4) ? " SMC64(mbox)" : "", (Hits & 8) ? " SMC64(0)" : "",
       (Hits & 16) ? " HVC64" : "", (Hits & 32) ? " HVC32" : "");
  Log (C_CYAN, "PM4 %a", (Hits != 0) ? "FOUND a CPU_ON variant that keeps context_id in x0" : "no variant keeps context_id in x0");
  gBS->FreePages (Pa, 1);
}


STATIC EFI_EVENT  mIrqEvent = NULL;

/**
  在 USB 的 BlockIo（整顆磁碟、非分割區）讀 LBA 0，製造 xHCI 傳輸事件。回傳讀取狀態。
**/
STATIC
EFI_STATUS
Pm3UsbRead (
  VOID
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                *Handles;
  UINTN                     Count;
  UINTN                     i;
  EFI_BLOCK_IO_PROTOCOL     *Bio;
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  BOOLEAN                   Usb;
  VOID                      *Buf;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = EFI_NOT_FOUND;
  for (i = 0; i < Count; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiBlockIoProtocolGuid, (VOID **)&Bio))) {
      continue;
    }

    if (Bio->Media->LogicalPartition || !Bio->Media->MediaPresent) {
      continue;
    }

    Usb = FALSE;
    for (Dp = DevicePathFromHandle (Handles[i]); (Dp != NULL) && !IsDevicePathEnd (Dp); Dp = NextDevicePathNode (Dp)) {
      if ((DevicePathType (Dp) == MESSAGING_DEVICE_PATH) && (DevicePathSubType (Dp) == MSG_USB_DP)) {
        Usb = TRUE;
      }
    }

    if (!Usb) {
      continue;
    }

    Buf = AllocatePool (Bio->Media->BlockSize);
    if (Buf == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      break;
    }

    Status = Bio->ReadBlocks (Bio, Bio->Media->MediaId, 0, Bio->Media->BlockSize, Buf);
    FreePool (Buf);
    break;
  }

  FreePool (Handles);
  return Status;
}

STATIC
VOID
XhciIrqProbe (
  VOID
  )
{
  UINT32      Cap;
  UINT32      CapLen;
  UINT32      Hcs1;
  UINT32      Hcc1;
  UINT32      Rts;
  UINTN       Op;
  UINTN       Ir0;
  UINT32      Ports;
  UINT32      p;
  UINT32      Sc;
  UINT32      Reg;
  UINT32      Bit;
  UINT32      Before[31];
  UINT32      After;
  UINT32      Cmd0;
  UINT32      Iman0;
  UINT32      Iman1;
  UINT32      Sts1;
  UINT32      r;
  UINT32      b;
  UINT32      Hits;
  BOOLEAN     Hit632;
  EFI_STATUS  Rd;

  Cap    = MmioRead32 (PM3_XHCI_BASE);
  CapLen = Cap & 0xFF;
  Hcs1   = MmioRead32 (PM3_XHCI_BASE + 0x04);
  Hcc1   = MmioRead32 (PM3_XHCI_BASE + 0x10);
  Rts    = MmioRead32 (PM3_XHCI_BASE + 0x18) & ~0x1FU;
  Op     = (UINTN)PM3_XHCI_BASE + CapLen;
  Ir0    = (UINTN)PM3_XHCI_BASE + Rts + 0x20;
  Ports  = (Hcs1 >> 24) & 0xFF;
  Log (C_CYAN, "PM3 xHCI ver=%x caplen=%x hcs1=%x hcc1=%x AC64=%u PPC=%u rts=%x db=%x", Cap >> 16, CapLen, Hcs1, Hcc1, Hcc1 & 1,
       (Hcc1 >> 3) & 1, Rts, MmioRead32 (PM3_XHCI_BASE + 0x14));
  Log (C_CYAN, "PM3 USBCMD=%x USBSTS=%x ports=%u intrs=%u IMAN=%x IMOD=%x", MmioRead32 (Op), MmioRead32 (Op + 4), Ports,
       (Hcs1 >> 8) & 0x7FF, MmioRead32 (Ir0), MmioRead32 (Ir0 + 4));
  for (p = 1; (p <= Ports) && (p <= 8); p++) {
    Sc = MmioRead32 (Op + 0x400 + 0x10 * (p - 1));
    Log (C_WHITE, "PM3 port%u sc=%08x ccs=%u ped=%u pp=%u pls=%u spd=%u", p, Sc, Sc & 1, (Sc >> 1) & 1, (Sc >> 9) & 1, (Sc >> 5) & 0xF,
         (Sc >> 10) & 0xF);
  }

  Reg = PM3_INTID / 32;
  Bit = 1U << (PM3_INTID % 32);
  Log (C_CYAN, "PM3 GIC 632 en=%u pend=%u act=%u cfg=%u grp=%u route=%lx", (MmioRead32 (PM3_GICD_BASE + 0x100 + 4 * Reg) & Bit) != 0,
       (MmioRead32 (PM3_GICD_BASE + 0x200 + 4 * Reg) & Bit) != 0, (MmioRead32 (PM3_GICD_BASE + 0x300 + 4 * Reg) & Bit) != 0,
       (MmioRead32 (PM3_GICD_BASE + 0xC00 + 4 * (PM3_INTID / 16)) >> ((PM3_INTID % 16) * 2)) & 3,
       (MmioRead32 (PM3_GICD_BASE + 0x080 + 4 * Reg) & Bit) != 0, MmioRead64 (PM3_GICD_BASE + 0x6000 + 8 * PM3_INTID));

  for (r = 1; r < 31; r++) {
    Before[r] = MmioRead32 (PM3_GICD_BASE + 0x200 + 4 * r);
  }

  Cmd0  = MmioRead32 (Op);
  Iman0 = MmioRead32 (Ir0);
  MmioWrite32 (Ir0, (Iman0 & ~1U) | 2U);              // IE＝1（IP 是 RW1C，寫 0 不動）
  MmioWrite32 (Op, Cmd0 | 4U);                        // USBCMD.INTE＝1
  Rd = Pm3UsbRead ();
  gBS->Stall (200000);
  Iman1 = MmioRead32 (Ir0);
  Sts1  = MmioRead32 (Op + 4);

  Hits   = 0;
  Hit632 = FALSE;
  for (r = 1; r < 31; r++) {
    After = MmioRead32 (PM3_GICD_BASE + 0x200 + 4 * r) & ~Before[r];
    for (b = 0; b < 32; b++) {
      if ((After >> b) & 1) {
        if (r * 32 + b == PM3_INTID) {
          Hit632 = TRUE;
        }

        if (Hits < 6) {
          Log (C_YELLOW, "PM3 new pending INTID %u (SPI %u)", r * 32 + b, r * 32 + b - 32);
        }

        Hits++;
      }
    }

    if (After != 0) {
      MmioWrite32 (PM3_GICD_BASE + 0x280 + 4 * r, After);   // 清掉這次新冒出來的 pending
    }
  }

  MmioWrite32 (Op, MmioRead32 (Op) & ~4U);            // 還原 INTE
  MmioWrite32 (Ir0, (MmioRead32 (Ir0) & ~2U) | 1U);   // IE＝0、清 IP
  MmioWrite32 (Op + 4, 8U);                           // 清 USBSTS.EINT（RW1C）
  Log ((Hit632 ? C_GREEN : C_YELLOW), "PM3 usbread=%r IMAN %x->%x USBSTS=%x EINT=%u new_pending=%u INTID632=%a", Rd, Iman0, Iman1,
       Sts1, (Sts1 >> 3) & 1, Hits, Hit632 ? "YES" : "no");
}

STATIC
VOID
EFIAPI
OnIrqTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  if (KlimtQuietNow ()) {
    return;
  }

  XhciIrqProbe ();
}

STATIC
VOID
EFIAPI
OnProbeTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT32  Lv;
  UINTN   d;

  gBS->CloseEvent (Event);
  mTimerEvent = NULL;
  if (KlimtQuietNow ()) {
    return;
  }

  Log (C_CYAN, "PM1 DRV V0.6 probe + PM2 PSCI + PM3 xHCI IRQ test");
  Log (C_WHITE, "PM1 CPU MIDR=%08x MPIDR=%lx EL=%u CNTFRQ=%u", (UINT32)ReadMidr (), ReadMpidr (), (UINT32)ReadCurrentEl (),
       (UINT32)ReadCntFrq ());
  for (d = 0; d < PM_DOMAINS; d++) {
    ProbeDomain (d);
  }

  Lv = MmioRead32 (PM_DVFSRC_BASE + PM_DVFSRC_LEVEL);
  Log (C_GREEN, "PM1 DVFSRC 5F0=%08x cur=%u tgt=%u v=%u dram=%u", Lv, Lv & 0x3F, (Lv >> 8) & 0x3F, (Lv >> 16) & 1,
       (Lv >> 12) & 0xF);
  {
    EFI_GUID  BridgeGuid = AP_BRIDGE_PROTOCOL_GUID;
    VOID      *Bridge;

    if (EFI_ERROR (gBS->LocateProtocol (&BridgeGuid, NULL, &Bridge))) {
      PsciProbe ();
    } else {
      Log (C_CYAN, "PM2/PM4 skipped: ApBridgeDxe tests the cores");
    }
  }

  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnIrqTimer, NULL, &mIrqEvent))) {
    gBS->SetTimer (mIrqEvent, TimerRelative, PM3_DELAY_100NS);     // v0.6：PM3
  }
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);                          // 只處理第一次 ReadyToBoot
  mRtbEvent = NULL;
  if (EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnProbeTimer, NULL, &mTimerEvent))) {
    return;
  }

  if (EFI_ERROR (gBS->SetTimer (mTimerEvent, TimerRelative, PM_DELAY_100NS))) {
    gBS->CloseEvent (mTimerEvent);
    mTimerEvent = NULL;
  }
}

EFI_STATUS
EFIAPI
KlimtPmProbeDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  KlimtQuietInit ();
  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtbEvent);
}
