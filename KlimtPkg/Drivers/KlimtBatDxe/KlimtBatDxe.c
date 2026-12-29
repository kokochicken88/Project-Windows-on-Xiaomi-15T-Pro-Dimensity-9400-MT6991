/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtBatDxe v0.1（2026-10-08）—— klimt（小米 15T Pro／MT6991）電池監看，唯讀探針。

  硬體（live DT＋Android dmesg 確認）：
    - 電量計 TI BQ28Z610：i2c@13190000（alias i2c10）位址 0x55；DT 屬性皆為 1S（critical_shutdown_vbat_1s 3340 mV、
      normal_shutdown_vbat_1s 3400 mV、report_full_rsoc_1s 9500）。Android 每 30 s 讀溫度：
      `fg_read_word: reg=0x06, val=0x0b,0xf0` → 0x0BF0＝3056（0.1 K）＝32.5 °C，證實標準命令語意與 LSB 先傳。
    - i2c10 時脈：DT clocks＝<wrap_w 7>＝impw_i2c10_i2c（虛擬子時脈）→ 父 id6 impw_i2c10＝imp_iic_wrap_w
      0x131B0000 bit3（STA 0xE00／CLR 0xE04／SET 0xE08；與 i2c6 的 bit2 同區塊）；上游 ck_i2c_west_sel
      （cksys 0xC0 gate b23、0x274 FENC b17，USB log 每次都是 west ON）。
    - 接腳 GPIO101＝SCL10、GPIO102＝SDA10（pinctrl-mt6991.ko 查得 mode 1）；MODE 暫存器 0x1002D3C0 [23:20]／[27:24]。
    - 主充電器 MT6379 charger（SPMI，USB 驅動在用）、快充 SC858x、無線 SC96281：本版都不碰。

  行為：ReadyToBoot 後 3 s 完整讀一次（印 4～5 行），之後每 30 s 一行趨勢（log 檔看得到）。
  **只讀**：除了 I2C 讀取協定本身送出的命令位元組（設定讀取指標，不改變電量計狀態），不寫任何暫存器。
  碰匯流排前 KlimtI2cPrepare 先查上游時脈／wrap 閘（上游沒開就完全不碰）。連續 3 次讀取失敗就停止輪詢。
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/KlimtI2cLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>
#include <KlimtQuiet.h>

#define BAT_ADDR       0x55
#define BAT_FIRST_S    3
#define BAT_PERIOD_S   30
#define BAT_MAX_FAIL   3

//
// BQ28Z610 標準命令（16 bit，LSB 先傳）。
//
#define BQ_TEMP   0x06                          // 0.1 K
#define BQ_VOLT   0x08                          // mV
#define BQ_BSTAT  0x0A                          // BatteryStatus
#define BQ_CURR   0x0C                          // mA，有號（＋充電／－放電）
#define BQ_RM     0x10                          // mAh
#define BQ_FCC    0x12                          // mAh
#define BQ_AVGI   0x14                          // mA，有號
#define BQ_TTE    0x16                          // min（65535＝非放電中）
#define BQ_TTF    0x18                          // min（65535＝非充電中）
#define BQ_CYCLE  0x2A
#define BQ_RSOC   0x2C                          // %
#define BQ_SOH    0x2E                          // %
#define BQ_CHGV   0x30                          // mV（電量計建議充電電壓）
#define BQ_CHGI   0x32                          // mA（電量計建議充電電流）
#define BQ_DC     0x3C                          // mAh

#define C_WHITE   0x00FFFFFF
#define C_CYAN    0x0000FFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED     0x00FF0000

STATIC CONST KLIMT_I2C_BUS  mI2c10 = {
  0x13190000UL,                                     // i2c@13190000（alias i2c10）
  0x131B0000UL, 0xE00, 0xE04, 0xE08, BIT3,          // imp_iic_wrap_w：impw_i2c10 bit3
  0x100000C0UL, BIT23, 0x10000274UL, BIT17, TRUE,   // 上游 ck_i2c_west_sel：gate b23、FENC b17（必要條件）
  0x1002D3C0UL, 20, 24,                             // GPIO101（SCL10）／102（SDA10）MODE，func1
  400                                               // DT clock-frequency 400 kHz
};

STATIC KLIMT_DIAG_PROTOCOL  *mDiag = NULL;
STATIC CONST EFI_GUID       mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC EFI_EVENT            mTimer    = NULL;
STATIC UINT32               mTicks    = 0;      // 輪詢次數
STATIC UINT32               mFails    = 0;      // 連續失敗
STATIC BOOLEAN              mBusOk    = FALSE;

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[100];
  VA_LIST  Args;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  DEBUG ((DEBUG_INFO, "KlimtBat: %a\n", Buf));
  if (mDiag == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag))) {
      mDiag = NULL;
      return;
    }
  }

  if ((mDiag->Revision >= KLIMT_DIAG_PROTOCOL_REVISION) && (mDiag->PrintLine != NULL)) {
    mDiag->PrintLine (Color, Buf);
  }
}

STATIC
EFI_STATUS
BqRead16 (
  IN  UINT8   Cmd,
  OUT UINT16  *Val
  )
{
  EFI_STATUS  Status;
  UINT8       R[2];

  R[0]   = 0;
  R[1]   = 0;
  Status = KlimtI2cWriteRead (&mI2c10, BAT_ADDR, &Cmd, 1, R, 2);
  if (!EFI_ERROR (Status)) {
    *Val = (UINT16)(R[0] | ((UINT16)R[1] << 8));
  }

  return Status;
}

/**
  溫度（0.1 K）→ 帶號的 0.1 °C。
**/
STATIC
INT32
BqTempDeciC (
  IN UINT16  Raw
  )
{
  return (INT32)Raw - 2732;
}

STATIC
VOID
LogReadErr (
  IN UINT8       Cmd,
  IN EFI_STATUS  Status
  )
{
  KLIMT_I2C_ERR  E;

  KlimtI2cGetLastError (&E);
  if (E.Valid) {
    Log (C_RED, "BAT rd %02x %r intr=%04x fifo=%04x dbg=%08x", Cmd, Status, E.IntrStat, E.FifoStat, E.DebugStat);
  } else {
    Log (C_RED, "BAT rd %02x %r", Cmd, Status);
  }
}

/**
  完整讀取（第一次）：所有標準命令，任一失敗就記錄並回錯。
**/
STATIC
EFI_STATUS
BatFullRead (
  VOID
  )
{
  STATIC CONST UINT8  Cmds[] = { BQ_VOLT, BQ_CURR, BQ_TEMP, BQ_RSOC, BQ_RM, BQ_FCC, BQ_DC, BQ_SOH,
                                 BQ_CYCLE, BQ_BSTAT, BQ_AVGI, BQ_TTE, BQ_TTF, BQ_CHGV, BQ_CHGI };
  UINT16      V[ARRAY_SIZE (Cmds)];
  UINTN       i;
  EFI_STATUS  Status;
  INT32       T;
  INT32       I;
  BOOLEAN     Sane;

  for (i = 0; i < ARRAY_SIZE (Cmds); i++) {
    Status = BqRead16 (Cmds[i], &V[i]);
    if (EFI_ERROR (Status)) {
      LogReadErr (Cmds[i], Status);
      return Status;
    }
  }

  // V[] 順序同 Cmds：0 VOLT 1 CURR 2 TEMP 3 RSOC 4 RM 5 FCC 6 DC 7 SOH 8 CYCLE 9 BSTAT 10 AVGI 11 TTE 12 TTF 13 CHGV 14 CHGI
  T    = BqTempDeciC (V[2]);
  I    = (INT16)V[1];
  Sane = (BOOLEAN)((V[0] >= 2500) && (V[0] <= 4700) && (V[3] <= 100) && (T > -400) && (T < 1000) && (V[5] <= 20000));
  Log (Sane ? C_GREEN : C_YELLOW, "BAT %u%% %u mV %d mA %d.%u C (%a)%a", V[3], V[0], I, T / 10, (UINT32)((T < 0) ? -T : T) % 10,
       (I > 0) ? "charging" : (I < 0) ? "discharging" : "idle", Sane ? "" : " ?SANITY");
  Log (C_WHITE, "BAT RM=%u FCC=%u DC=%u mAh SOH=%u%% cyc=%u", V[4], V[5], V[6], V[7], V[8]);
  Log (C_WHITE, "BAT stat=%04x avgI=%d mA TTE=%u TTF=%u min", V[9], (INT32)(INT16)V[10], V[11], V[12]);
  Log (C_WHITE, "BAT gauge wants CV=%u mV CI=%u mA", V[13], V[14]);
  return EFI_SUCCESS;
}

/**
  趨勢行：電量、電壓、電流、溫度。
**/
STATIC
EFI_STATUS
BatTrend (
  VOID
  )
{
  UINT16      Soc;
  UINT16      Mv;
  UINT16      Ma;
  UINT16      Tk;
  EFI_STATUS  Status;
  INT32       T;

  Status = BqRead16 (BQ_RSOC, &Soc);
  if (!EFI_ERROR (Status)) {
    Status = BqRead16 (BQ_VOLT, &Mv);
  }

  if (!EFI_ERROR (Status)) {
    Status = BqRead16 (BQ_CURR, &Ma);
  }

  if (!EFI_ERROR (Status)) {
    Status = BqRead16 (BQ_TEMP, &Tk);
  }

  if (EFI_ERROR (Status)) {
    Log (C_RED, "BAT t=%us read %r (fail %u/%u)", BAT_FIRST_S + mTicks * BAT_PERIOD_S, Status, mFails + 1, (UINT32)BAT_MAX_FAIL);
    return Status;
  }

  T = BqTempDeciC (Tk);
  Log (C_WHITE, "BAT t=%us %u%% %umV %dmA %d.%uC", BAT_FIRST_S + mTicks * BAT_PERIOD_S, Soc, Mv, (INT32)(INT16)Ma, T / 10,
       (UINT32)((T < 0) ? -T : T) % 10);
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
OnTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS      Status;
  KLIMT_I2C_DIAG  D;

  if (KlimtQuietNow ()) {
    return;
  }

  if (mTicks == 0) {
    Log (C_CYAN, "BAT DRV V0.1 bq28z610@55 on i2c10 (read-only)");
    ZeroMem (&D, sizeof (D));                       // Prepare 提早返回時未填的欄位不印殘值
    Status = KlimtI2cPrepare (&mI2c10, &D);
    Log (EFI_ERROR (Status) ? C_RED : C_WHITE, "BAT I2C10 %r up=%u cg=%08x pin=%u/%u tim=%04x div=%04x", Status, (UINT32)D.UpOk,
         D.CgSta, (D.PinMode >> 20) & 0xF, (D.PinMode >> 24) & 0xF, D.Timing, D.ClockDiv);
    if (EFI_ERROR (Status)) {
      gBS->CloseEvent (Event);                      // 匯流排沒就緒：完全不碰，停止
      mTimer = NULL;
      return;
    }

    if ((((D.PinMode >> 20) & 0xF) != 1) || (((D.PinMode >> 24) & 0xF) != 1)) {
      Log (C_YELLOW, "BAT warn: GPIO101/102 not SCL10/SDA10 (expect 1/1)");
    }

    mBusOk = TRUE;
    Status = BatFullRead ();
  } else {
    Status = BatTrend ();
  }

  mTicks++;
  if (EFI_ERROR (Status)) {
    if (++mFails >= BAT_MAX_FAIL) {
      Log (C_RED, "BAT stop polling after %u failures", mFails);
      gBS->CloseEvent (Event);
      mTimer = NULL;
      return;
    }
  } else {
    mFails = 0;
  }

  if (mTicks == 1) {
    gBS->SetTimer (Event, TimerPeriodic, (UINT64)BAT_PERIOD_S * 10 * 1000 * 1000);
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
  gBS->CloseEvent (Event);
  if (EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnTimer, NULL, &mTimer))) {
    mTimer = NULL;
    return;
  }

  if (EFI_ERROR (gBS->SetTimer (mTimer, TimerRelative, (UINT64)BAT_FIRST_S * 10 * 1000 * 1000))) {
    gBS->CloseEvent (mTimer);
    mTimer = NULL;
  }
}

EFI_STATUS
EFIAPI
KlimtBatDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_EVENT  Rtb;

  KlimtQuietInit ();
  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &Rtb);
}
