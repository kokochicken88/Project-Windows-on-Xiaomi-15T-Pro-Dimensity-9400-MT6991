/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtWdtDxe v2.2 —— 停用 MTK 看門狗（toprgu）。

  v2.2（2026-12-04，隨機強制重啟調查）：停用時改成「只清 EN（bit0）、保留其他 MODE 位元，並確保 EXRST_EN（bit2）＝1」
    （讀－改－寫，與一般 MTK 看門狗停用做法相同）。v2.1 以前整個寫成只有 KEY，會清掉 EXRST_EN：之後不論是
    TF-A 的系統重置、或任何硬體重置請求來源經 RGU 發出的重置，都不會送出對外重置訊號給 PMIC，晶片只被部分重置
    而卡住，最後由 PMIC 的 Self-Protection-Timer 整機斷電重開（expdb 實測：Windows 期間的重開全是這種，
    RGU STA＝0、原因全失）。改完後這類重置應變成正常的 RGU 重置，preloader 會記下真正的來源位元。
    另外記下進入點停用前的原始 MODE，EndOfDxe 那行改印 `WDT off MODE=xxxxxxxx was=xxxxxxxx n=k`。

  v2.1（2026-11-07）：進入點在停用前先讀 TOPRGU 的重置原因 WDT_STA（+0x0C）與兩個不受重置影響的暫存器
    NONRST_REG（+0x20）、NONRST_REG2（+0x24），EndOfDxe 時多印一行 `RGU STA=xxxxxxxx NR=xxxxxxxx NR2=xxxxxxxx`
    （只讀，不清、不寫）。用途：Windows 執行 klimtufs 時整機自行重開（Kernel-Power 41 BugcheckCode=0＝非藍屏），
    要分辨是硬體看門狗、軟體重置還是安全世界觸發的系統重置。停用流程與 v2.0 完全相同。

  v2.0（2026-10-04 全模組審查，以樹內版 bfd460760b9a0e20 為基底）：
    W1 改為「進入點立即停用」。原本綁在 EndOfDxe 是為了當進度探針（卡住＝跑到了）；現在畫面已有診斷，
       不再需要這個訊號，而 DXE 派發期間任何驅動卡久一點都可能先被 WDT 重置。EndOfDxe 與 ExitBootServices
       各再停用一次當保險（EBS 用 EVT_SIGNAL_EXIT_BOOT_SERVICES 事件類型，不需在 .inf 新增 GUID）。
    W2 停用後讀回 MODE，確認 EN（bit0）已清；沒清就重寫，最多 3 次；EndOfDxe 時把結果印在畫面
       （`WDT off MODE=xxxxxxxx n=k`，綠色；失敗為紅色 `WDT STILL ON …`）。
    W3 事件建立失敗不再 ASSERT（DEBUG 版 ASSERT 會卡死整台機器）：停用已在進入點完成，事件失敗只少了保險。
    W4 移除 PROBE_AT_ENTRY 三態 GIC 探針（會把 WDT 逾時改成 2 秒）與 RealTimeClock 依賴。

  v2.1 以前的說明（已由 v2.2 取代）：MODE 整個寫成「只有 KEY、EN=0」會清掉 EXTEN／DUAL 等設定，之後若有人
  直接觸發 SWRST，只會重置部分區塊（實測過：顯示被拉 reset 但 CPU 沒重置）。原本以為 PSCI SYSTEM_RESET 會由
  TF-A 重設 MODE，但 expdb 顯示 Windows 期間沒有任何一次 RGU 重置（全是 PMIC 斷電重開），所以 v2.2 自己保留。
**/

#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#include <Klimt.h>
#include <Protocol/KlimtDiag.h>

#define WDT_MODE_REG     (KLIMT_WDT_BASE + KLIMT_WDT_MODE_OFFSET)
#define WDT_RESTART_REG  (KLIMT_WDT_BASE + KLIMT_WDT_RESTART_OFFSET)
#define WDT_MODE_EN      BIT0
#define WDT_TRIES        3
#define WDT_MODE_EXRST   BIT2                       // v2.2：對外重置訊號（送 PMIC）
#define WDT_MODE_KEEP    0x0000FFFEU                // v2.2：保留的 MODE 位元（EN 以外的低 16 位）

STATIC EFI_EVENT  mEndOfDxeEvent = NULL;
STATIC EFI_EVENT  mEbsEvent      = NULL;
STATIC UINT32     mModeAfter     = 0;          // 最後一次停用後讀回的 MODE
STATIC UINT32     mWrites        = 0;          // 停用寫入的總次數（含重試與保險）
STATIC UINT32     mRguSta        = 0;          // v2.1：WDT_STA（+0x0C），上一次重置原因
STATIC UINT32     mRguNr         = 0;          // v2.1：NONRST_REG（+0x20）
STATIC UINT32     mRguNr2        = 0;          // v2.1：NONRST_REG2（+0x24）
STATIC UINT32     mModeOrig      = 0;          // v2.2：進入點停用前的原始 MODE
STATIC UINT32     mModeOff       = 0;          // v2.2：停用時寫入的值（KEY | 保留位元 | EXRST，EN=0）

/**
  停用看門狗並讀回確認。

  @retval TRUE   MODE 的 EN 已清。
  @retval FALSE  重寫 WDT_TRIES 次後 EN 仍在。
**/
STATIC
BOOLEAN
KlimtWdtDisable (
  VOID
  )
{
  UINTN  i;

  for (i = 0; i < WDT_TRIES; i++) {
    MmioWrite32 (WDT_MODE_REG, mModeOff);
    MmioWrite32 (WDT_RESTART_REG, KLIMT_WDT_RESTART_KEY);
    MmioWrite32 (WDT_MODE_REG, mModeOff);
    mWrites++;
    mModeAfter = MmioRead32 (WDT_MODE_REG);
    if ((mModeAfter & WDT_MODE_EN) == 0) {
      return TRUE;
    }
  }

  DEBUG ((DEBUG_ERROR, "KlimtWdtDxe: MODE still enabled after %u writes: %08x\n", mWrites, mModeAfter));
  return FALSE;
}

/**
  在 KlimtGopDxe 的診斷列印一行結果（沒有 PrintLib 依賴，手動組十六進位）。
**/
STATIC
VOID
KlimtWdtDiagLine (
  IN BOOLEAN  Ok
  )
{
  STATIC CONST EFI_GUID  DiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
  STATIC CONST CHAR8     Hex[]    = "0123456789ABCDEF";
  KLIMT_DIAG_PROTOCOL    *Diag;
  CONST CHAR8            *Pre;
  CHAR8                  Line[64];
  UINTN                  p;
  UINTN                  k;

  if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&DiagGuid, NULL, (VOID **)&Diag)) ||
      (Diag->Revision < KLIMT_DIAG_PROTOCOL_REVISION) || (Diag->PrintLine == NULL))
  {
    return;
  }

  Pre = Ok ? "WDT off MODE=" : "WDT STILL ON MODE=";
  for (p = 0; Pre[p] != 0; p++) {
    Line[p] = Pre[p];
  }

  for (k = 0; k < 8; k++) {
    Line[p++] = Hex[(mModeAfter >> (28 - 4 * k)) & 0xF];
  }

  Pre = " was=";                                   // v2.2：原始 MODE
  for (k = 0; Pre[k] != 0; k++) {
    Line[p++] = Pre[k];
  }

  for (k = 0; k < 8; k++) {
    Line[p++] = Hex[(mModeOrig >> (28 - 4 * k)) & 0xF];
  }

  Line[p++] = ' ';
  Line[p++] = 'n';
  Line[p++] = '=';
  Line[p++] = (CHAR8)('0' + ((mWrites < 9) ? mWrites : 9));
  Line[p]   = 0;
  Diag->PrintLine (Ok ? 0x0000FF00 : 0x00FF0000, Line);
}

/**
  v2.1：印 `RGU STA=xxxxxxxx NR=xxxxxxxx NR2=xxxxxxxx`（青色），值為進入點停用前讀到的原始內容。
**/
STATIC
VOID
KlimtWdtRguLine (
  VOID
  )
{
  STATIC CONST EFI_GUID  DiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
  STATIC CONST CHAR8     Hex[]    = "0123456789ABCDEF";
  CONST CHAR8            *Tag[3]  = { "RGU STA=", " NR=", " NR2=" };
  UINT32                 Val[3];
  KLIMT_DIAG_PROTOCOL    *Diag;
  CHAR8                  Line[64];
  UINTN                  p;
  UINTN                  i;
  UINTN                  k;

  if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&DiagGuid, NULL, (VOID **)&Diag)) ||
      (Diag->Revision < KLIMT_DIAG_PROTOCOL_REVISION) || (Diag->PrintLine == NULL))
  {
    return;
  }

  Val[0] = mRguSta;
  Val[1] = mRguNr;
  Val[2] = mRguNr2;
  p      = 0;
  for (i = 0; i < 3; i++) {
    for (k = 0; Tag[i][k] != 0; k++) {
      Line[p++] = Tag[i][k];
    }

    for (k = 0; k < 8; k++) {
      Line[p++] = Hex[(Val[i] >> (28 - 4 * k)) & 0xF];
    }
  }

  Line[p] = 0;
  Diag->PrintLine (0x0000FFFF, Line);
}

STATIC
VOID
EFIAPI
KlimtWdtOnEndOfDxe (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  KlimtWdtDiagLine (KlimtWdtDisable ());
  KlimtWdtRguLine ();                               // v2.1
  gBS->CloseEvent (Event);
}

/**
  ExitBootServices：最後再停用一次（不印、不配置記憶體、不關事件）。
**/
STATIC
VOID
EFIAPI
KlimtWdtOnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  (VOID)KlimtWdtDisable ();
}

EFI_STATUS
EFIAPI
KlimtWdtDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  mRguSta = MmioRead32 (KLIMT_WDT_BASE + 0x0C);    // v2.1：停用前先記下重置原因（只讀）
  mRguNr  = MmioRead32 (KLIMT_WDT_BASE + 0x20);
  mRguNr2 = MmioRead32 (KLIMT_WDT_BASE + 0x24);
  mModeOrig = MmioRead32 (WDT_MODE_REG);           // v2.2：保留 EN 以外的設定，並確保 EXRST_EN
  mModeOff  = KLIMT_WDT_MODE_KEY | (mModeOrig & WDT_MODE_KEEP) | WDT_MODE_EXRST;
  (VOID)KlimtWdtDisable ();                        // v2.0 W1：立即停用

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, KlimtWdtOnEndOfDxe, NULL,
                               &gEfiEndOfDxeEventGroupGuid, &mEndOfDxeEvent);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "KlimtWdtDxe: EndOfDxe event %r (WDT already disabled)\n", Status));
  }

  Status = gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, KlimtWdtOnExitBootServices, NULL, &mEbsEvent);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "KlimtWdtDxe: EBS event %r (WDT already disabled)\n", Status));
  }

  return EFI_SUCCESS;
}
