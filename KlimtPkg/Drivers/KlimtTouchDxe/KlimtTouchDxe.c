/** @file
  v2.0（2026-10-06 第二輪審查）：T08 St=0 的 INT 低電位輪詢不再計入 sy（同步）次數；ACK 行為不變。
  KlimtTouchDxe — MT6991（klimt）觸控驅動 TP2（Goodix GT9916K over SPI6）。

  v1.9（2026-10-01，另一位 AI 助手稽核 T01～T07，核對屬實後修正；正常路徑行為不變）：
    T01 補讀（>1 點事件）失敗計入連續失敗與停止條件（舊版直接 return，不計、不會停）。
    T02 ACK（寫 0 到 touch_data_addr）失敗 → 這輪不計數、不畫點，下輪重讀同一筆（舊版仍累加 touch／sync 並重畫）；
        計數與畫點移到 ACK 成功之後（TouchReport）。
    T03 INT 低無事件時 mIntOnly 同一輪加兩次 → 只加一次。
    T04 SPI TX 組字的有號左移（UINT8 提升為 int 後 <<24）→ 先轉 UINT32。
    T05 切座標模式、SYNC0 清除、計時器、EBS 事件的結果不再丟棄；計時器沒起來就不印 POLLING。
    T06 閒置（無事件且 INT 高）時 checksum 連錯計數歸零。
    T07 Preflight 的 Ref 先設哨兵；GdxSendCmd 長度檢查改為不會溢位的寫法並檢查 Data 指標；點數 >10 的事件
        丟棄並記錄（不再截成 10 點）；輪詢停止時同步設 mStopped。

  這是第一支「會動硬體」的觸控程式，前身 TP1 只讀探針已證實交接狀態：
    · pinmux GPIO81~84 已是 AP SPI（md=2），GPIO3 reset 為輸出且被壓低
    · SPI6 時脈 mux/CG 已開（fenc bit29=1、CG bit7=0），HWV 無投票
    · SPMI 讀法正確（對照組 VCN18IO/VIBR 讀到 01）
    · 觸控兩軌 VAUD18(iovdd)/VCN33_3(avdd) 選壓已對但 EN=0（要開）
    · SPI6 控制器全是重置值（LK 沒用過）

  因此 TP2 只做四件事，每件都先用 TP1 的實測值做前置檢查，不符就中止：
    1. SPMI 寫開兩軌電源（白名單只允許 0x1B87 / 0x1C23，只動 bit0）
    2. reset 序列（GPIO3 拉低 → 拉高）
    3. SPI6 控制器初始化 + Goodix 握手（dev_confirm、讀版本、讀 IC info）
    4. 10 ms 輪詢觸控座標，用 GOP Blt 在觸點畫點（手指摸螢幕即留軌跡）

  安全原則
  --------
    · 前置檢查任何一項不符 TP1 實測 → 印錯誤、停手、不寫任何硬體
    · SPMI 寫死白名單 0x1B87 / 0x1C23、只 OR bit0、寫後讀回核對
    · SPI6 只碰 spi-mt65xx 用到的暫存器；所有輪詢都有逾時
    · 全程 IE=0（不動中斷），輪詢 GPIO7 輸入值當 irq

  來源：goodix_core_dali.ko、spi-mt65xx.ko、spmi-mtk-pmif.ko、mt6373-regulator.ko、
        pinctrl-mt6991/mtk-v2.ko、clk-mt6991*.ko、live DT。見 NOTICE.md。

  Copyright (c) 2026 Ko_KO_CHICKEN  SPDX-License-Identifier: GPL-2.0-only
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>
#include <KlimtQuiet.h>

// ---------------------------------------------------------------------------
//  基底
// ---------------------------------------------------------------------------
#define GPIO_BASE         0x1002D000UL
#define G_DO_SET_LO       0x104            // GPIO0~31 DO 的 SET（+4）
#define G_DO_CLR_LO       0x108            // ... CLR（+8）
#define G_DI_LO           0x200            // GPIO0~31 DI
#define G_RESET_BIT       3                // GPIO3
#define G_IRQ_BIT         7                // GPIO7

#define PMIF_BASE         0x1C01A000UL
#define SWINF2_ACC        0x880
#define SWINF2_WDATA      0x884
#define SWINF2_RDATA      0x894
#define SWINF2_VLD_CLR    0x8A4
#define SWINF2_STA        0x8A8
#define MT6373_SID        5

#define R_VAUD18_EN       0x1B87           // iovdd 致能 bit0
#define R_VCN33_3_EN      0x1C23           // avdd 致能 bit0
#define R_VCN18IO_EN      0x1C31           // 對照組（LK 已寫 1）

#define SPI6_BASE         0x161D0000UL
#define SPI_CFG0          0x00
#define SPI_CFG1          0x04
#define SPI_TX            0x10             // TX 資料埠
#define SPI_RX            0x14             // RX 資料埠
#define SPI_CMD           0x18
#define SPI_STATUS0       0x1C            // 讀即清，bit1=paused
#define SPI_STATUS1       0x20            // 忙碌旗標
#define SPI_PAD_SEL       0x24
#define SPI_CFG2          0x28
#define SPI_MISC_5C       0x5C
#define SPI_CFG3          0x40            // IPM：半雙工致能/方向（transfer_one 每筆寫）
#define SPI_PKT_HI        0x68            // compat[8]：(len-1)>>16

// CMD 位元（spi-mt65xx MT6991 prepare_message 逆向）
#define CMD_ACT           BIT0
#define CMD_RESUME        BIT1
#define CMD_RST           BIT2
#define CMD_CS_POL        BIT7
#define CMD_TX_ENDIAN     BIT14
#define CMD_RX_ENDIAN     BIT15
#define CMD_CS_KEEP       0x80            // set_cs：低=|=0x80、高=&=~0x80
#define CMD_FINISH_IE     BIT16
#define CMD_PAUSE_IE      BIT17
#define CMD_TICKDLY_SH    22
#define CMD_TICKDLY       0x17

// topckgen / pericfg / hwv（前置檢查用）
#define TOPCK_BASE        0x10000000UL
#define TOPCK_SPI6_CFG    0x090
#define TOPCK_FENC_STA    0x274
#define SPI6_FENC_BIT     29
#define PERICFG_AO_BASE   0x16640000UL
#define PERICFG_PERAO1_STA 0x014
#define SPI6_CG_BIT       7

// Goodix Berlin-D
#define GDX_ADDR_CONFIRM  0x10000UL
#define GDX_ADDR_VERSION  0x10014UL
#define GDX_ADDR_ICINFO   0x10070UL

#define C_WHITE   0x00FFFFFF
#define C_GRAY    0x00AAAAAA
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED     0x00FF0000
#define C_CYAN    0x0000FFFF

#define LOG_MAX          77
#define TP2_DELAY_100NS  (10ULL * 10 * 1000 * 1000)   // RTB 後 10 秒（排在 TP1 之後）
#define SPI_CHUNK        32                            // FIFO 每塊最多 32 byte
#define GDX_MAX_XFER     64                            // 一筆 Goodix 傳輸的資料上限（前綴另計）
#define SCK_DIV          16                            // spi-clk/16 ≈ 6.5 MHz

STATIC CONST EFI_GUID  mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL           *mDiag = NULL;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  *mGop  = NULL;
STATIC EFI_EVENT                     mRtbEvent   = NULL;
STATIC EFI_EVENT                     mTimerEvent = NULL;
STATIC EFI_EVENT                     mPollEvent  = NULL;
STATIC BOOLEAN                       mArmed  = FALSE;
STATIC UINT32                        mTouchDataAddr = 0;
STATIC UINT32                        mPollTick = 0;
STATIC UINT32                        mPollFail = 0;         // 連續 SPI 失敗次數（斷路器）
STATIC UINT32                        mFailTotal  = 0;
STATIC UINT32                        mAckFail    = 0;         // v1.9 T02：ACK 寫入失敗次數
STATIC UINT32                        mTouchCount = 0;
STATIC UINT32                        mOtherCount = 0;
STATIC UINT32                        mIntLow     = 0;         // 輪詢時 INT=0（IC 舉著中斷）的次數
STATIC UINT32                        mIntOnly    = 0;         // INT=0 但 status=0 的次數
STATIC UINT32                        mSyncCount  = 0;         // 寫 0 清除的次數
STATIC UINT32                        mReqReset   = 0;         // IC 要求重置的次數
STATIC UINT32                        mCmdAddr    = 0;         // misc+0  cmd_addr（實機 0x10174）
STATIC UINT32                        mFrameAddr  = 0;         // misc+24 frame_data_addr（HTC 原始幀）
STATIC UINT32                        mIntLowRun  = 0;         // 連續「INT 低但無事件」的輪詢數（HTC 回退偵測）
STATIC UINT32                        mRearm      = 0;         // 重新切座標模式的次數
STATIC UINT32                        mHdrBad     = 0;         // 事件表頭 checksum 不符次數（每次讀取算一次）
STATIC UINT32                        mPtBad      = 0;         // 座標資料 checksum 不符次數（每次讀取算一次）
STATIC UINT32                        mCsBadRun   = 0;         // 同一筆事件連續 checksum 錯的次數
STATIC UINT32                        mDropped    = 0;         // 連續 3 次錯而放棄（清掉）的事件數
STATIC BOOLEAN                       mStopped    = FALSE;     // ExitBootServices 後停止輪詢
STATIC EFI_EVENT                     mEbsEvent   = NULL;

//
// 事件緩衝：表頭 8 + 10 點 × 8 + 校驗 2。廠商是先讀 26 B（表頭＋2 點）、點數 >2
// 再補讀；我們一次讀滿，省掉第二筆交易。STATIC 避免吃堆疊。
//
#define GDX_EVT_HEAD      8
#define GDX_EVT_PT_BYTES  8
#define GDX_EVT_MAX_PT    10
#define GDX_EVT_LEN       (GDX_EVT_HEAD + GDX_EVT_PT_BYTES * GDX_EVT_MAX_PT + 2)   // 90
#define POLL_FAIL_LIMIT   50                                                    // ~0.5 s 連續失敗就停

STATIC UINT8   mEvt[8 + GDX_EVT_LEN];                 // 事件緩衝（表頭＋最多 10 點＋校驗）
STATIC UINT8   mIcInfo[8 + 0x400];                    // IC info 上限 0x400（廠商檢查值）

// ---------------------------------------------------------------------------
//  log
// ---------------------------------------------------------------------------
STATIC
VOID
EFIAPI
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[LOG_MAX];
  VA_LIST  Args;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);

  if ((mDiag != NULL) && (mDiag->Revision >= KLIMT_DIAG_PROTOCOL_REVISION) && (mDiag->PrintLine != NULL)) {
    mDiag->PrintLine (Color, Buf);
  }

  DEBUG ((DEBUG_INFO, "KlimtTouch: %a\n", Buf));
}

STATIC UINT32 Rd (UINTN Base, UINTN Off)          { return MmioRead32 (Base + Off); }
STATIC VOID   Wr (UINTN Base, UINTN Off, UINT32 V){ MmioWrite32 (Base + Off, V); }

// ---------------------------------------------------------------------------
//  SPMI（讀＝TP1 同款；寫＝白名單）
// ---------------------------------------------------------------------------
STATIC
EFI_STATUS
SpmiWaitIdle (
  VOID
  )
{
  UINTN  Wait;

  for (Wait = 0; Wait < 10000; Wait++) {
    if ((Rd (PMIF_BASE, SWINF2_STA) & 0xE) == 0) {
      return EFI_SUCCESS;
    }

    gBS->Stall (2);
  }

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
SpmiRead (
  IN  UINT16  Addr,
  OUT UINT8   *Value
  )
{
  UINTN  Wait;

  if (EFI_ERROR (SpmiWaitIdle ())) {
    return EFI_TIMEOUT;
  }

  Wr (PMIF_BASE, SWINF2_ACC, 0xC5000000u | Addr);

  for (Wait = 0; Wait < 10000; Wait++) {
    if ((Rd (PMIF_BASE, SWINF2_STA) & 0xE) == 0xC) {
      *Value = (UINT8)(Rd (PMIF_BASE, SWINF2_RDATA) & 0xFF);
      Wr (PMIF_BASE, SWINF2_VLD_CLR, 1);
      return EFI_SUCCESS;
    }

    gBS->Stall (2);
  }

  Wr (PMIF_BASE, SWINF2_VLD_CLR, 1);
  return EFI_TIMEOUT;
}

/**
  只允許對觸控兩軌的致能暫存器寫入，且只 OR bit0；寫後讀回核對。
**/
STATIC
EFI_STATUS
SpmiEnableRail (
  IN CONST CHAR8  *Tag,
  IN UINT16       Addr
  )
{
  EFI_STATUS  Status;
  UINT8       Val;

  if ((Addr != R_VAUD18_EN) && (Addr != R_VCN33_3_EN)) {
    Log (C_RED, "TP2 SPMI WR REFUSED %04x (not whitelisted)", Addr);
    return EFI_ACCESS_DENIED;
  }

  Status = SpmiRead (Addr, &Val);
  if (EFI_ERROR (Status)) {
    Log (C_RED, "TP2 %a pre-read TIMEOUT", Tag);
    return Status;
  }

  if ((Val & 1) != 0) {
    Log (C_GREEN, "TP2 %a already on (%02x)", Tag, Val);
    return EFI_SUCCESS;
  }

  if (EFI_ERROR (SpmiWaitIdle ())) {
    return EFI_TIMEOUT;
  }

  Wr (PMIF_BASE, SWINF2_WDATA, (Val | 1));
  Wr (PMIF_BASE, SWINF2_ACC, 0xE5000000u | Addr);       // bit29=write, sid5, 1 byte

  if (EFI_ERROR (SpmiWaitIdle ())) {
    Log (C_RED, "TP2 %a write STA stuck", Tag);
    return EFI_TIMEOUT;
  }

  Status = SpmiRead (Addr, &Val);
  if (EFI_ERROR (Status) || ((Val & 1) == 0)) {
    Log (C_RED, "TP2 %a verify FAIL (%02x)", Tag, Val);
    return EFI_DEVICE_ERROR;
  }

  Log (C_GREEN, "TP2 %a ON ok (%02x)", Tag, Val);
  return EFI_SUCCESS;
}

// ---------------------------------------------------------------------------
//  GPIO reset
// ---------------------------------------------------------------------------
STATIC VOID ResetLow  (VOID) { Wr (GPIO_BASE, G_DO_CLR_LO, 1u << G_RESET_BIT); }
STATIC VOID ResetHigh (VOID) { Wr (GPIO_BASE, G_DO_SET_LO, 1u << G_RESET_BIT); }
STATIC UINT32 IrqLevel (VOID) { return (Rd (GPIO_BASE, G_DI_LO) >> G_IRQ_BIT) & 1; }

// ---------------------------------------------------------------------------
//  SPI6 控制器
// ---------------------------------------------------------------------------
//
// 一筆 SPI 訊息的完整序列，逐步對照 spi-mt65xx.ko（MT6991：compat[3]/[5]/[7]/[9]=1）：
//   SpiPrepareMessage  = mtk_spi_prepare_message + mtk_spi_prepare_transfer
//   CsLow              = mtk_spi_set_cs(assert)      CMD |= 0x80
//   SpiTransferSetup   = mtk_spi_transfer_one 開頭（CFG3、prepare_transfer、關 IE）
//   SpiChunk ×N        = mtk_spi_transfer_one 的 FIFO 迴圈（首塊 ACT、續塊 RESUME）
//   CsHigh             = mtk_spi_set_cs(deassert)    CMD &= ~0x80（MT6991 分支只做這個）
//   SpiUnprepare       = mtk_spi_unprepare_message   state=IDLE、RST 脈衝、清 bit18
// 因為 unprepare 每筆都把 state 歸零，所以每筆訊息的第一塊一律是 ACT。
//
#define CMD_RST_BIT18_MASK  0x40004u                  // unprepare：清 RST(bit2)＋bit18

STATIC
VOID
SpiPrepareMessage (
  VOID
  )
{
  UINT32  Cmd;

  //
  // prepare_message @ac4～b74（mode 0、MSB-first、CS 低有效、sample_sel=0）：
  //   CMD |= 0xC0000                 bit18/19（IPM non-idle；compat[7] 時兩位都設）
  //   CMD &= ~bit21                  非 loopback
  //   CMD &= ~0x3300；CMD |= 0x3000  清 cpha(8)/cpol(9)；設 TXMSBF(12)/RXMSBF(13)
  //   CMD &= ~0xC000                 清 RX/TX endian(14/15)
  //   CMD &= ~0x80、&= ~0x40         CS_POL=0（低有效）、sample_sel=0
  //   CMD &= ~0xC21                  清 ACT(0)、bit5、TX/RX DMA(10/11)
  //
  Cmd  = Rd (SPI6_BASE, SPI_CMD);
  Cmd |=  0xC0000u;
  Cmd &= ~(UINT32)(1u << 21);
  Cmd &= ~(UINT32)0x3300u;
  Cmd |=  0x3000u;
  Cmd &= ~(UINT32)0xC000u;
  Cmd &= ~(UINT32)0x80u;
  Cmd &= ~(UINT32)0x40u;
  Cmd &= ~(UINT32)0xC21u;
  Wr (SPI6_BASE, SPI_CMD, Cmd);

  // @b84：compat[0] pad_sel → PAD_SEL = DT mediatek,pad-select（=1；TP1 讀到 0）
  Wr (SPI6_BASE, SPI_PAD_SEL, 1);

  // @ba8～be0：compat[9] → 0x5C = (舊 & ~0x3F) | (8<<pad) | (1<<pad) = |0x12（pad=1）
  Wr (SPI6_BASE, SPI_MISC_5C, (Rd (SPI6_BASE, SPI_MISC_5C) & ~(UINT32)0x3F) | 0x12);

  // @bfc～c24：CMD[28:22] = tick_delay（DT tickdly=0x17）
  Cmd  = Rd (SPI6_BASE, SPI_CMD);
  Cmd &= ~(UINT32)(0x7Fu << CMD_TICKDLY_SH);
  Cmd |=  (UINT32)CMD_TICKDLY << CMD_TICKDLY_SH;
  Wr (SPI6_BASE, SPI_CMD, Cmd);

  // set_hw_cs_timing（@1694）：DT 沒設 cs_setup/hold/inactive → 全部跳過，不寫。
}

//
// transfer_one 開頭（CS 已拉低之後），v1.2 照廠商順序：
//   @ea4～f44  compat[5] IPM：CFG3(0x40) 依方向寫——全雙工 0、只收 0xC、只送 0x8。
//              我們一律全雙工（寫入也收 MISO 丟掉，線上波形與半雙工送出相同）→ 0
//   @fa4      prepare_transfer @1ee8～1f44：CFG2 = (div-1)<<16|(div-1)；CFG0 高 16 為 0 才補
//   @10cc     CMD &= ~0x30000（不用 finish/pause 中斷）
//
STATIC
VOID
SpiTransferSetup (
  VOID
  )
{
  Wr (SPI6_BASE, SPI_CFG3, 0);

  Wr (SPI6_BASE, SPI_CFG2, ((SCK_DIV - 1) << 16) | (SCK_DIV - 1));
  if ((Rd (SPI6_BASE, SPI_CFG0) >> 16) == 0) {
    Wr (SPI6_BASE, SPI_CFG0, (Rd (SPI6_BASE, SPI_CFG0) & 0xFFFF) | (((2 * SCK_DIV - 1) & 0xFFFF) << 16));
  }

  Wr (SPI6_BASE, SPI_CMD, Rd (SPI6_BASE, SPI_CMD) & ~(UINT32)(CMD_FINISH_IE | CMD_PAUSE_IE));
}

STATIC VOID CsLow  (VOID) { Wr (SPI6_BASE, SPI_CMD, Rd (SPI6_BASE, SPI_CMD) | CMD_CS_KEEP); }
STATIC VOID CsHigh (VOID) { Wr (SPI6_BASE, SPI_CMD, Rd (SPI6_BASE, SPI_CMD) & ~(UINT32)CMD_CS_KEEP); }

//
// unprepare_message @df0～e40（compat[7]≠0 分支）：CMD |= RST；CMD &= ~(RST|bit18)。
// 讓控制器從 paused 回到 idle，下一筆訊息才能用 ACT 起頭。
//
STATIC
VOID
SpiUnprepare (
  VOID
  )
{
  Wr (SPI6_BASE, SPI_CMD, Rd (SPI6_BASE, SPI_CMD) | CMD_RST);
  Wr (SPI6_BASE, SPI_CMD, Rd (SPI6_BASE, SPI_CMD) & ~(UINT32)CMD_RST_BIT18_MASK);
}

STATIC VOID SpiBegin (VOID) { SpiPrepareMessage (); CsLow (); SpiTransferSetup (); }
STATIC VOID SpiEnd   (VOID) { CsHigh (); SpiUnprepare (); }

//
// 開機第一次：先做一次 prepare＋unprepare，把 LK 留下的任何狀態清成 idle。
//
STATIC
VOID
SpiInit (
  VOID
  )
{
  SpiPrepareMessage ();
  SpiTransferSetup ();                                 // 讓 init 的 log 看得到 cfg0/cfg2/cfg3
  SpiUnprepare ();
}

/**
  一塊全雙工傳輸（≤32 byte）。Tx/Rx 可為 NULL。Resume 表示接續前一塊（CS 保持）。
**/
STATIC
EFI_STATUS
SpiChunk (
  IN  CONST UINT8  *Tx,
  OUT UINT8        *Rx,
  IN  UINTN        Len,
  IN  BOOLEAN      Resume
  )
{
  UINT32  Cfg1;
  UINT32  Word;
  UINTN   Wait;
  UINTN   i;
  UINT8   TxBuf[SPI_CHUNK];

  if ((Len == 0) || (Len > SPI_CHUNK)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (TxBuf, sizeof (TxBuf));
  if (Tx != NULL) {
    CopyMem (TxBuf, Tx, Len);
  }

  Cfg1 = (Rd (SPI6_BASE, SPI_CFG1) & 0xFF) | (UINT32)((Len - 1) << 16);
  Wr (SPI6_BASE, SPI_CFG1, Cfg1);
  Wr (SPI6_BASE, SPI_PKT_HI, (UINT32)((Len - 1) >> 16));   // @1164/11c0：compat[8] 封包長度高位

  // TX FIFO：按 le32 塞滿（尾數已補零）
  for (i = 0; i < Len; i += 4) {
    Word = (UINT32)TxBuf[i] | ((UINT32)TxBuf[i + 1] << 8) | ((UINT32)TxBuf[i + 2] << 16) | ((UINT32)TxBuf[i + 3] << 24);   // v1.9 T04
    Wr (SPI6_BASE, SPI_TX, Word);
  }

  Wr (SPI6_BASE, SPI_CMD, Rd (SPI6_BASE, SPI_CMD) | (Resume ? CMD_RESUME : CMD_ACT));

  for (Wait = 0; Wait < 200000; Wait++) {            // ~200 ms
    if (Rd (SPI6_BASE, SPI_STATUS1) != 0) {
      break;
    }

    gBS->Stall (1);
  }

  if (Wait == 200000) {
    return EFI_TIMEOUT;
  }

  (VOID)Rd (SPI6_BASE, SPI_STATUS0);                 // 讀即清

  if (Rx != NULL) {
    for (i = 0; i < Len; i += 4) {
      Word = Rd (SPI6_BASE, SPI_RX);
      Rx[i] = (UINT8)Word;
      if (i + 1 < Len) Rx[i + 1] = (UINT8)(Word >> 8);
      if (i + 2 < Len) Rx[i + 2] = (UINT8)(Word >> 16);
      if (i + 3 < Len) Rx[i + 3] = (UINT8)(Word >> 24);
    }
  } else {
    for (i = 0; i < Len; i += 4) {
      (VOID)Rd (SPI6_BASE, SPI_RX);
    }
  }

  return EFI_SUCCESS;
}

// ---------------------------------------------------------------------------
//  Goodix 協定
// ---------------------------------------------------------------------------

/**
  Goodix 讀：F1 + addr(4B big) + FF FF FF 前綴後接資料，全雙工，資料在 rx 尾段。
  一次交易做完（單塊，前綴 8 + 資料 Len）。Len ≤ 24。
**/
//
// 一筆邏輯全雙工傳輸，長度不限 32：內部切成 ≤32 byte 的 FIFO 塊，
// 第一塊用 ACT，其後用 RESUME（CS 由呼叫者以 CsLow/CsHigh 保持）。
// 這對應 MTK spi_transfer_one 對 >32 byte xfer 的自動分塊。
//
STATIC
EFI_STATUS
SpiXfer (
  IN  CONST UINT8  *Tx,
  OUT UINT8        *Rx,
  IN  UINTN        Len
  )
{
  UINTN    Off;
  UINTN    This;
  BOOLEAN  First;

  First = TRUE;
  for (Off = 0; Off < Len; Off += This) {
    This = Len - Off;
    if (This > SPI_CHUNK) {
      This = SPI_CHUNK;
    }

    if (EFI_ERROR (
          SpiChunk (
            (Tx != NULL) ? &Tx[Off] : NULL,
            (Rx != NULL) ? &Rx[Off] : NULL,
            This,
            (BOOLEAN)!First
            )
          ))
    {
      return EFI_TIMEOUT;
    }

    First = FALSE;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
GdxRead (
  IN  UINT32  Addr,
  OUT UINT8   *Data,
  IN  UINTN   Len
  )
{
  UINT8  Tx[8 + GDX_MAX_XFER];
  UINT8  Rx[8 + GDX_MAX_XFER];
  UINTN  Total;

  if (Len > GDX_MAX_XFER) {
    return EFI_INVALID_PARAMETER;
  }

  Total = 8 + Len;
  ZeroMem (Tx, Total);
  Tx[0] = 0xF1;
  Tx[1] = (UINT8)(Addr >> 24);
  Tx[2] = (UINT8)(Addr >> 16);
  Tx[3] = (UINT8)(Addr >> 8);
  Tx[4] = (UINT8)Addr;
  Tx[5] = 0xFF;
  Tx[6] = 0xFF;
  Tx[7] = 0xFF;

  SpiBegin ();
  if (EFI_ERROR (SpiXfer (Tx, Rx, Total))) {
    SpiEnd ();
    return EFI_TIMEOUT;
  }

  SpiEnd ();
  CopyMem (Data, &Rx[8], Len);
  return EFI_SUCCESS;
}

//
// v1.3：分段讀。每筆交易資料 ≤24 B（加 8 B 前綴 = 32 B，剛好一個 FIFO 塊），
// 完全不跨塊、不用 RESUME；位址逐段遞增（Goodix 允許從任意位址讀，廠商讀
// >2 點時也是從下一個位址補讀）。實機 v1.2 在第二塊以後的資料可疑，故改走這條。
//
#define GDX_SPLIT  24

STATIC
EFI_STATUS
GdxReadSplit (
  IN  UINT32  Addr,
  OUT UINT8   *Data,
  IN  UINTN   Len
  )
{
  UINTN  Off;
  UINTN  N;

  for (Off = 0; Off < Len; Off += N) {
    N = Len - Off;
    if (N > GDX_SPLIT) {
      N = GDX_SPLIT;
    }

    if (EFI_ERROR (GdxRead (Addr + (UINT32)Off, Data + Off, N))) {
      return EFI_TIMEOUT;
    }
  }

  return EFI_SUCCESS;
}


STATIC
VOID
Printable (
  OUT CHAR8        *Dst,
  IN  CONST UINT8  *Src,
  IN  UINTN        N
  )
{
  UINTN  i;

  for (i = 0; i < N; i++) {
    Dst[i] = ((Src[i] >= 0x20) && (Src[i] < 0x7F)) ? (CHAR8)Src[i] : '.';
  }

  Dst[N] = '\0';
}



/**
  Goodix 寫：F0 + addr(4B big) + 資料。Len ≤ 27。
**/
STATIC
EFI_STATUS
GdxWrite (
  IN UINT32       Addr,
  IN CONST UINT8  *Data,
  IN UINTN        Len
  )
{
  UINT8  Tx[5 + GDX_MAX_XFER];
  UINTN  Total;

  if (Len > GDX_MAX_XFER) {
    return EFI_INVALID_PARAMETER;
  }

  Total = 5 + Len;
  ZeroMem (Tx, Total);
  Tx[0] = 0xF0;
  Tx[1] = (UINT8)(Addr >> 24);
  Tx[2] = (UINT8)(Addr >> 16);
  Tx[3] = (UINT8)(Addr >> 8);
  Tx[4] = (UINT8)Addr;
  if ((Data != NULL) && (Len > 0)) {
    CopyMem (&Tx[5], Data, Len);
  }

  SpiBegin ();
  if (EFI_ERROR (SpiXfer (Tx, NULL, Total))) {
    SpiEnd ();
    return EFI_TIMEOUT;
  }

  SpiEnd ();
  return EFI_SUCCESS;
}

/**
  往 0x10000 寫 8 個 0xAA 再讀回比對，確認 IC 活著（失敗重試 3 次）。
**/
STATIC
EFI_STATUS
GdxConfirm (
  VOID
  )
{
  UINT8  Pat[8];
  UINT8  Chk[8];
  UINTN  Try;
  UINTN  i;

  SetMem (Pat, sizeof (Pat), 0xAA);

  for (Try = 0; Try < 3; Try++) {
    if (!EFI_ERROR (GdxWrite (GDX_ADDR_CONFIRM, Pat, sizeof (Pat))) &&
        !EFI_ERROR (GdxRead (GDX_ADDR_CONFIRM, Chk, sizeof (Chk))))
    {
      for (i = 0; i < sizeof (Chk); i++) {
        if (Chk[i] != 0xAA) {
          break;
        }
      }

      if (i == sizeof (Chk)) {
        return EFI_SUCCESS;
      }
    }

    gBS->Stall (5000);
  }

  return EFI_DEVICE_ERROR;
}

// ---------------------------------------------------------------------------
//  觸點畫圓（GOP Blt）
// ---------------------------------------------------------------------------
STATIC
VOID
Dot (
  IN UINTN   X,
  IN UINTN   Y,
  IN UINT32  Rgb
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Px;
  UINTN                          W;
  UINTN                          H;
  UINTN                          X0;
  UINTN                          Y0;

  if (mGop == NULL) {
    return;
  }

  W = mGop->Mode->Info->HorizontalResolution;
  H = mGop->Mode->Info->VerticalResolution;
  if ((X >= W) || (Y >= H)) {
    return;
  }

  Px.Blue     = (UINT8)Rgb;
  Px.Green    = (UINT8)(Rgb >> 8);
  Px.Red      = (UINT8)(Rgb >> 16);
  Px.Reserved = 0;

  X0 = (X > 8) ? (X - 8) : 0;
  Y0 = (Y > 8) ? (Y - 8) : 0;

  mGop->Blt (mGop, &Px, EfiBltVideoFill, 0, 0, X0, Y0,
             ((X0 + 16) <= W) ? 16 : (W - X0),
             ((Y0 + 16) <= H) ? 16 : (H - Y0), 0);
}

// ---------------------------------------------------------------------------
//  前置檢查（必須與 TP1 實測一致）
// ---------------------------------------------------------------------------
STATIC
BOOLEAN
PreflightOk (
  VOID
  )
{
  UINT32  Mux;
  UINT32  Fenc;
  UINT32  Cg;
  UINT8   Ref;

  Mux  = Rd (TOPCK_BASE, TOPCK_SPI6_CFG);
  Fenc = Rd (TOPCK_BASE, TOPCK_FENC_STA);
  Cg   = Rd (PERICFG_AO_BASE, PERICFG_PERAO1_STA);

  if ((((Mux >> 16) & 7) != 7) || (((Mux >> 23) & 1) != 0) ||
      (((Fenc >> SPI6_FENC_BIT) & 1) != 1) || (((Cg >> SPI6_CG_BIT) & 1) != 0))
  {
    Log (C_RED, "TP2 PREFLIGHT clk FAIL mux=%08x fenc=%08x cg=%08x", Mux, Fenc, Cg);
    return FALSE;
  }

  // 對照組：SPMI 讀法要能讀到 VCN18IO=01（面板已開）
  Ref = 0xEE;                                          // v1.9 T07：哨兵（讀失敗時不印殘值）
  if (EFI_ERROR (SpmiRead (R_VCN18IO_EN, &Ref)) || ((Ref & 1) == 0)) {
    Log (C_RED, "TP2 PREFLIGHT spmi ref FAIL (%02x)", Ref);
    return FALSE;
  }

  Log (C_GREEN, "TP2 PREFLIGHT ok clk+spmi");
  return TRUE;
}

//
// Goodix Berlin 命令（逐指令對照 goodix_core_dali.ko brl_send_cmd @4944）：
//   buf[16]：[0]state [1]ack [2]len [3]cmd [4..len-1]data，checksum = buf[2..len-1] 的 u8 和，
//   le16 放 buf[len]、buf[len+1]（@49bc～49c8，mode 0）。整個 16 B 寫到 cmd_addr（@49fc）；
//   讀回 16 B 看 ack=buf[1]（@4a64）：0x80 成功（再等 10 ms）；0 或 2 忙→等 1 ms 再讀，最多 6 次；
//   其他值→重送，最多 6 輪。
//
STATIC
EFI_STATUS
GdxSendCmd (
  IN UINT8        Cmd,
  IN CONST UINT8  *Data,
  IN UINTN        DataLen
  )
{
  UINT8   Buf[16];
  UINT8   Ack[16];
  UINT16  Sum;
  UINTN   Len;
  UINTN   i;
  UINTN   Round;
  UINTN   Poll;

  if ((DataLen > sizeof (Buf) - 6) || ((DataLen != 0) && (Data == NULL))) {   // v1.9 T07：先比上限，不做會溢位的加法
    return EFI_INVALID_PARAMETER;
  }

  Len = 4 + DataLen;
  if ((mCmdAddr < 0x10000) || (mCmdAddr > 0x1FFFF)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (Buf, sizeof (Buf));
  Buf[2] = (UINT8)Len;
  Buf[3] = Cmd;
  for (i = 0; i < DataLen; i++) {
    Buf[4 + i] = Data[i];
  }

  Sum = 0;
  for (i = 2; i < Len; i++) {
    Sum = (UINT16)(Sum + Buf[i]);
  }

  Buf[Len]     = (UINT8)Sum;
  Buf[Len + 1] = (UINT8)(Sum >> 8);

  for (Round = 1; Round <= 6; Round++) {
    if (EFI_ERROR (GdxWrite (mCmdAddr, Buf, sizeof (Buf)))) {
      return EFI_DEVICE_ERROR;
    }

    for (Poll = 0; Poll < 6; Poll++) {
      if (EFI_ERROR (GdxRead (mCmdAddr, Ack, sizeof (Ack)))) {
        return EFI_DEVICE_ERROR;
      }

      if (Ack[1] == 0x80) {
        gBS->Stall (10000);
        Log (C_GREEN, "TP2 CMD %02x %02x %02x ack=80 OK round=%u",
             Cmd, (DataLen > 0) ? Data[0] : 0, (DataLen > 1) ? Data[1] : 0, (UINT32)Round);
        return EFI_SUCCESS;
      }

      if ((Ack[1] & ~0x02) != 0) {
        if (Ack[1] == 0x03) {
          gBS->Stall (10000);
        }

        gBS->Stall (1000);
        break;                                         // 非忙碌的錯誤碼 → 重送
      }

      gBS->Stall (1000);                               // 0 或 2：忙，再讀
    }

    if (Round == 6) {
      Log (C_RED, "TP2 CMD %02x FAIL last ack=%02x state=%02x", Cmd, Ack[1], Ack[0]);
    }
  }

  return EFI_TIMEOUT;
}

//
// 切到座標回報模式（= goodix_htc_enable(0) @164c）：清一次原始幀區，送 0x90{01,00}（raw 關）
// 與 0x91{01}（座標開），再同步清除 touch 區。開機用一次；IC 要求重置後、或偵測到 IC
// 退回 HTC（INT 長時間低卻無事件）時再用。IC 重置後韌體會回到 HTC 預設，必須重送。
//
STATIC
EFI_STATUS
TouchModeCoord (
  IN BOOLEAN  Verbose
  )
{
  UINT8       FHdr[8];
  UINT8       Z;
  UINT32      B;
  UINT8       D[2];
  EFI_STATUS  S1;
  EFI_STATUS  S2;

  if ((mFrameAddr >= 0x10000) && (mFrameAddr <= 0x1FFFF)) {
    ZeroMem (FHdr, sizeof (FHdr));
    (VOID)GdxRead (mFrameAddr, FHdr, sizeof (FHdr));
    Z = 0;
    B = IrqLevel ();
    (VOID)GdxWrite (mFrameAddr, &Z, 1);
    gBS->Stall (2000);
    if (Verbose) {
      Log (C_WHITE, "TP2 FRAME@%05x hdr=%02x %02x %02x %02x %02x %02x %02x %02x INT %u->%u",
           mFrameAddr, FHdr[0], FHdr[1], FHdr[2], FHdr[3], FHdr[4], FHdr[5], FHdr[6], FHdr[7], B, IrqLevel ());
    }
  } else if (Verbose) {
    Log (C_YELLOW, "TP2 frame_data_addr out of range %08x", mFrameAddr);
  }

  if (Verbose) {
    Log (C_WHITE, "TP2 HTC off: cmd_addr=%05x", mCmdAddr);
  }

  D[0] = 0x01;
  D[1] = 0x00;
  S1   = GdxSendCmd (0x90, D, 2);                      // touch raw 關
  D[0] = 0x01;
  S2   = GdxSendCmd (0x91, D, 1);                      // touch coord 開

  Z = 0;
  (VOID)GdxWrite (mTouchDataAddr, &Z, 1);              // 同步清除 touch 區
  return EFI_ERROR (S1) ? S1 : S2;
}

//
// ExitBootServices：停掉輪詢（之後 boot services 與本驅動的記憶體都不可再用）。
//
STATIC
VOID
EFIAPI
OnExitBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mStopped = TRUE;
  if (mPollEvent != NULL) {
    gBS->SetTimer (mPollEvent, TimerCancel, 0);
  }
}

//
// IC info（與上游 goodix_berlin_parse_ic_info 同版面）：len(2)+version(16)+feature(10)+
// param(4：drv/sen/button/force)，接 5 組「count(u8)+2*count」，然後 misc；
// touch_data_addr = misc+44。checksum：尾端 le16 = 前 Len-2 bytes 的 u8 和。
// 2026-09-26 實機：len=251 csum=tail=1B79、drv=18 sen=39、grp=5,5,0,0,0、misc@57、
// cfg=0x3C、tda=0x10308。全部用分段單塊讀（實機證實跨 FIFO 塊續傳資料錯）。
//
STATIC
EFI_STATUS
ReadTouchDataAddr (
  OUT UINT32  *Addr
  )
{
  UINT8   *Info;
  UINTN   Len;
  UINTN   Pos;
  UINTN   g;
  UINT32  Ta;
  UINT16  Sum;
  UINT16  Tail;
  UINT8   Cnt[5];

  Info = mIcInfo;
  if (EFI_ERROR (GdxRead (GDX_ADDR_ICINFO, Info, 2))) {
    return EFI_TIMEOUT;
  }

  Len = Info[0] | (Info[1] << 8);
  if ((Len < 0x50) || (Len > 0x400)) {
    Log (C_RED, "TP2 ICINFO len bad %u", (UINT32)Len);
    return EFI_DEVICE_ERROR;
  }

  if (EFI_ERROR (GdxReadSplit (GDX_ADDR_ICINFO, Info, Len))) {
    return EFI_TIMEOUT;
  }

  Sum = 0;
  for (g = 0; g < Len - 2; g++) {
    Sum = (UINT16)(Sum + Info[g]);
  }

  Tail = (UINT16)(Info[Len - 2] | (Info[Len - 1] << 8));
  if (Sum != Tail) {
    //
    // checksum 不符就不要相信裡面的位址：寧可停，也不對猜的位址輪詢。
    //
    Log (C_RED, "TP2 ICINFO csum BAD calc=%04x tail=%04x len=%u", Sum, Tail, (UINT32)Len);
    return EFI_CRC_ERROR;
  }

  Pos = 2 + 16 + 10 + 4;
  ZeroMem (Cnt, sizeof (Cnt));
  for (g = 0; (g < 5) && (Pos < Len); g++) {
    Cnt[g] = Info[Pos];
    Pos   += 1 + (UINTN)Info[Pos] * 2;
  }

  if (Pos + 44 + 4 > Len) {
    Log (C_RED, "TP2 ICINFO misc overflow pos=%u len=%u", (UINT32)Pos, (UINT32)Len);
    return EFI_DEVICE_ERROR;
  }

  Ta = Info[Pos + 44] | (Info[Pos + 45] << 8) |
       (Info[Pos + 46] << 16) | ((UINT32)Info[Pos + 47] << 24);

  mCmdAddr   = Info[Pos + 0] | (Info[Pos + 1] << 8) | (Info[Pos + 2] << 16) | ((UINT32)Info[Pos + 3] << 24);
  mFrameAddr = Info[Pos + 24] | (Info[Pos + 25] << 8) | (Info[Pos + 26] << 16) | ((UINT32)Info[Pos + 27] << 24);

  Log (C_GREEN, "TP2 ICINFO len=%u csum=%04x OK drv=%u sen=%u grp=%u,%u,%u,%u,%u cfg=%02x",
       (UINT32)Len, Sum, Info[28], Info[29], Cnt[0], Cnt[1], Cnt[2], Cnt[3], Cnt[4], Info[10]);

  if ((Ta < 0x10000) || (Ta > 0x1FFFF)) {
    Log (C_RED, "TP2 touch_data_addr out of range %08x (misc@%u)", Ta, (UINT32)Pos);
    return EFI_DEVICE_ERROR;
  }

  *Addr = Ta;
  return EFI_SUCCESS;
}

//
// 10 ms 輪詢。對照上游 goodix_berlin_irq：讀表頭＋2 點（24 B，單塊）；status bit7
// 為觸控；byte2 低 4 位為點數；>2 點再從下一個位址分段補讀；**只要有任何事件
// （status≠0）處理完都寫 0 清除**（上游每次中斷都清，v1.3 只在觸控時清）。
// 不以 INT 準位當閘門。事件與統計印在診斷環上，實機不用人工描述也看得到。
//
#define TP_MAX_X   1280
#define TP_MAX_Y   2772

STATIC
BOOLEAN
LogThisCount (
  IN UINT32  N
  )
{
  return (BOOLEAN)((N <= 3) || (N == 10) || (N == 100) || (N == 1000) || (N == 10000));
}

//
// checksum 錯時的處置（對照廠商 brl_event_handler：checksum 錯 → ts_event->retry=1，不呼叫
// after_event_handler，也就是不清、等下一次中斷重讀）。輪詢版：前 2 次回 TRUE（這輪不清、
// 下輪重讀）；第 3 次回 FALSE（放棄這筆、照常清掉，避免 IC 卡住）。前 3 次錯誤印出表頭。
//
STATIC
BOOLEAN
CsRetry (
  IN CONST UINT8  *Buf,
  IN CONST CHAR8  *What
  )
{
  mCsBadRun++;
  if (mHdrBad + mPtBad <= 3) {
    Log (C_YELLOW, "TP2 CS BAD %a run=%u hdr=%02x %02x %02x %02x %02x %02x %02x %02x",
         What, mCsBadRun, Buf[0], Buf[1], Buf[2], Buf[3], Buf[4], Buf[5], Buf[6], Buf[7]);
  }

  if (mCsBadRun < 3) {
    return TRUE;
  }

  mCsBadRun = 0;
  mDropped++;
  return FALSE;
}

//
// v1.9 T01／T02／T07：一次輪詢失敗（SPI 讀、補讀、ACK 寫）——計入連續失敗，達上限就停並同步 mStopped。
//
STATIC
VOID
PollFailed (
  IN CONST CHAR8  *What
  )
{
  mPollFail++;
  mFailTotal++;
  if (mPollFail >= POLL_FAIL_LIMIT) {
    gBS->SetTimer (mPollEvent, TimerCancel, 0);
    mStopped = TRUE;
    Log (C_RED, "TP2 POLL STOP: %u %a fails in a row", mPollFail, What);
  }
}

//
// v1.9 T02：ACK 成功之後才計數、畫點（ACK 失敗時這筆會在下輪重讀，不能先算）。
//
STATIC
VOID
TouchReport (
  IN UINT8  *Buf,
  IN UINT8  Points,
  IN UINT8  St
  )
{
  UINT32  Oor;
  UINT8   p;
  UINT8   Id;
  UINT32  X;
  UINT32  Y;
  UINT8   *Pt;

  mTouchCount++;
  Oor = 0;
  for (p = 0; p < Points; p++) {
    Pt = &Buf[GDX_EVT_HEAD + p * GDX_EVT_PT_BYTES];
    Id = Pt[0] >> 4;
    X  = Pt[2] | ((UINT32)Pt[3] << 8);
    Y  = Pt[4] | ((UINT32)Pt[5] << 8);
    if ((X < TP_MAX_X) && (Y < TP_MAX_Y)) {
      Dot (X, Y, (Id == 0) ? 0x0000FF00 : 0x00FF3030);
    } else {
      Oor++;
    }
  }

  if (LogThisCount (mTouchCount)) {
    if (Points == 0) {
      Log (C_GREEN, "TP2 TOUCH #%u n=0 (release) st=%02x", mTouchCount, St);
    } else {
      Log (C_GREEN, "TP2 TOUCH #%u n=%u id=%u x=%u y=%u oor=%u st=%02x",
           mTouchCount, (UINT32)Points, Buf[8] >> 4,
           (UINT32)(Buf[10] | ((UINT32)Buf[11] << 8)), (UINT32)(Buf[12] | ((UINT32)Buf[13] << 8)), Oor, St);
    }
  }
}

STATIC
VOID
EFIAPI
OnPoll (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT8    *Buf;
  UINT8    Zero;
  UINT8    St;
  UINT32   IntLvl;
  UINTN    Points;
  UINTN    Need;
  UINTN    i;
  UINT16   Sum;
  BOOLEAN  Drop;
  BOOLEAN  DoTouch;
  BOOLEAN  DoOther;

  if (KlimtQuietNow ()) {
    return;
  }

  DoTouch = FALSE;
  DoOther = FALSE;
  Points  = 0;
  if (mStopped) {
    return;
  }

  mPollTick++;
  IntLvl = IrqLevel ();
  if (IntLvl == 0) {
    mIntLow++;
  }

  if ((mPollTick == 500) || (mPollTick == 3000) || (mPollTick == 12000)) {
    Log (C_CYAN, "TP2 POLL t=%us n=%u tch=%u oth=%u fl=%u i0=%u sy=%u hc=%u pc=%u dr=%u",
         mPollTick / 100, mPollTick, mTouchCount, mOtherCount, mFailTotal, mIntLow, mSyncCount,
         mHdrBad, mPtBad, mDropped);
  }

  Buf = mEvt;
  if (EFI_ERROR (GdxRead (mTouchDataAddr, Buf, GDX_EVT_HEAD + 2 * GDX_EVT_PT_BYTES))) {
    PollFailed ("SPI");
    return;
  }

  mPollFail = 0;
  St        = Buf[0];
  if ((St == 0) && (IntLvl != 0)) {
    mIntLowRun = 0;
    mCsBadRun  = 0;                                    // v1.9 T06：閒置即結束「同一筆連錯」計數
    return;                                            // 無事件、INT 也沒舉
  }

  if (St == 0) {
    //
    // INT 舉著但沒事件：座標模式下不該持續發生。連續 1 秒（100 次）就視為 IC 退回
    // HTC（例如 IC 自行重啟），重送切換命令（最多 3 次）。
    //
    mIntOnly++;
    mIntLowRun++;
    if ((mIntLowRun >= 100) && (mRearm < 3)) {
      mRearm++;
      mIntLowRun = 0;
      Log (C_YELLOW, "TP2 WDOG INT low 1s w/o event -> re-arm #%u", mRearm);
      (VOID)TouchModeCoord (FALSE);
      return;
    }
  } else {
    mIntLowRun = 0;
  }

  //
  // 表頭 checksum（廠商 checksum_cmp(hdr, 8, U8_LE)：bytes 0..5 的 u8 和 == le16@6）。
  // 2026-09-26 實機 v1.7：hc=0 pc=0、cs=ok/ok，格式確認 → v1.8 起正式過濾。
  //
  Drop = FALSE;
  if (St != 0) {
    Sum = 0;
    for (i = 0; i < 6; i++) {
      Sum = (UINT16)(Sum + Buf[i]);
    }

    if (Sum != (UINT16)(Buf[6] | (Buf[7] << 8))) {
      mHdrBad++;
      if (CsRetry (Buf, "hdr")) {
        return;                                        // 不清、下輪重讀
      }

      Drop = TRUE;                                     // 連 3 次錯：放棄這筆、照常清
    }
  }

  if (!Drop && ((St & 0x80) != 0)) {
    Points = Buf[2] & 0x0F;
    if (Points > GDX_EVT_MAX_PT) {                     // v1.9 T07：不支援的點數 → 丟棄並記錄，不截成 10 點
      mDropped++;
      if (mDropped <= 3) {
        Log (C_YELLOW, "TP2 EVT points=%u > %u dropped", (UINT32)Points, (UINT32)GDX_EVT_MAX_PT);
      }

      Drop   = TRUE;
      Points = 0;
    }

    //
    // 需要的長度 = 表頭 8 + 點數×8 + 座標 checksum 2；超過首讀的 24 B 就從下一個位址補讀。
    //
    Need = GDX_EVT_HEAD + Points * GDX_EVT_PT_BYTES + 2;
    if (!Drop && (Need > 24) && EFI_ERROR (GdxReadSplit (mTouchDataAddr + 24, Buf + 24, Need - 24))) {
      PollFailed ("split read");                       // v1.9 T01：補讀失敗也計入
      return;                                          // 補讀失敗：這輪不畫也不清，下輪重讀
    }

    if (!Drop && (Points > 0)) {
      Sum = 0;
      for (i = 0; i < Points * GDX_EVT_PT_BYTES; i++) {
        Sum = (UINT16)(Sum + Buf[GDX_EVT_HEAD + i]);
      }

      if (Sum != (UINT16)(Buf[GDX_EVT_HEAD + Points * GDX_EVT_PT_BYTES] |
                          (Buf[GDX_EVT_HEAD + Points * GDX_EVT_PT_BYTES + 1] << 8)))
      {
        mPtBad++;
        if (CsRetry (Buf, "pt")) {
          return;
        }

        Drop = TRUE;
      }
    }

    if (!Drop) {
      mCsBadRun = 0;
      DoTouch   = TRUE;                                // v1.9 T02：ACK 成功後才計數／畫點
    }
  } else if (!Drop && (St != 0)) {
    mCsBadRun = 0;
    DoOther   = TRUE;                                  // v1.9 T02
  }                                                    // v1.9 T03：St==0 的 mIntOnly 已在上面加過，不再重複

  //
  // 主線 goodix_berlin_irq：每次中斷處理完無條件寫 0 到 touch_data_addr。
  //
  Zero = 0;
  if (EFI_ERROR (GdxWrite (mTouchDataAddr, &Zero, 1))) {   // v1.9 T02：ACK 失敗 → 不計數不畫，下輪重讀同一筆
    mAckFail++;
    PollFailed ("ack");
    return;
  }

  if (DoTouch) {
    TouchReport (Buf, (UINT8)Points, St);
  }

  if (DoOther) {
    mOtherCount++;
    if (mOtherCount <= 3) {
      Log (C_YELLOW, "TP2 EVT #%u hdr=%02x %02x %02x %02x %02x %02x %02x %02x",
           mOtherCount, Buf[0], Buf[1], Buf[2], Buf[3], Buf[4], Buf[5], Buf[6], Buf[7]);
    }
  }

  if (St != 0) {                                      // v2.0 T08：St=0 的 INT 低電位輪詢不算同步（ACK 照做）
    mSyncCount++;
    if (mSyncCount <= 2) {
      gBS->Stall (2000);
      Log (C_WHITE, "TP2 SYNC #%u st=%02x INT %u->%u", mSyncCount, St, IntLvl, IrqLevel ());
    }
  }

  //
  // request 事件（bit6）且 byte2==3：IC 要求重置。重置後韌體回到 HTC 預設 → 必須重送切換命令。
  //
  if (!Drop && ((St & 0x40) != 0) && ((St & 0x80) == 0) && (Buf[2] == 3) && (mReqReset < 3)) {
    mReqReset++;
    Log (C_YELLOW, "TP2 IC requests reset #%u -> reset + re-arm", mReqReset);
    ResetLow ();
    gBS->Stall (2000);
    ResetHigh ();
    gBS->Stall (100000);
    (VOID)TouchModeCoord (FALSE);
  }
}

// ---------------------------------------------------------------------------
//  bring-up 主體
// ---------------------------------------------------------------------------
STATIC
VOID
RunBringup (
  VOID
  )
{
  UINT8       Ver[28];
  EFI_STATUS  Status;

  if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag))) {
    mDiag = NULL;
  }

  gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&mGop);

  Log (C_CYAN, "TP2 DRV V2.0 Goodix bringup");

  if (!PreflightOk ()) {
    Log (C_RED, "TP2 ABORT (preflight)");
    return;
  }

  // 1. 電源（白名單，讀回核對）
  if (EFI_ERROR (SpmiEnableRail ("iovdd", R_VAUD18_EN))) {
    return;
  }

  gBS->Stall (5000);
  if (EFI_ERROR (SpmiEnableRail ("avdd", R_VCN33_3_EN))) {
    return;
  }

  gBS->Stall (15000);

  // 2. reset 序列（GPIO3 已是輸出）
  ResetLow ();
  gBS->Stall (2000);
  ResetHigh ();
  gBS->Stall (100000);                                 // 給 IC ~100 ms 開機
  Log (C_WHITE, "TP2 RESET done, INT(GPIO7)=%u (idle expect 1)", IrqLevel ());

  // 3. SPI + Goodix 握手
  SpiInit ();
  Log (C_WHITE, "TP2 SPI init cmd=%08x cfg0=%08x cfg2=%08x cfg3=%x", Rd (SPI6_BASE, SPI_CMD), Rd (SPI6_BASE, SPI_CFG0), Rd (SPI6_BASE, SPI_CFG2), Rd (SPI6_BASE, SPI_CFG3));

  Status = GdxConfirm ();
  if (EFI_ERROR (Status)) {
    Log (C_RED, "TP2 dev_confirm FAIL (no SPI reply?)");
    return;
  }

  Log (C_GREEN, "TP2 dev_confirm OK");

  //
  // 版本 28 B（= goodix_berlin_fw_version）：rom_pid[6]@0、rom_vid[3]@6、保留@9、
  // patch_pid[8]@10、patch_vid[4]@18、sensor_id@23、checksum le16@26（bytes 0..25 的 u8 和）。
  // 2026-09-26 實機：BERLIN / 9916K / 05800A13 / sid 255 / csum 0487。
  //
  if (!EFI_ERROR (GdxReadSplit (GDX_ADDR_VERSION, Ver, 28))) {
    CHAR8   Rom[7];
    CHAR8   Pid[9];
    UINT16  Sum;
    UINTN   i;

    Printable (Rom, &Ver[0], 6);
    Printable (Pid, &Ver[10], 8);
    Sum = 0;
    for (i = 0; i < 26; i++) {
      Sum = (UINT16)(Sum + Ver[i]);
    }

    Log ((Sum == (UINT16)(Ver[26] | (Ver[27] << 8))) ? C_WHITE : C_YELLOW,
         "TP2 VER %a pid=%a vid=%02x%02x%02x%02x sid=%u csum=%04x %a",
         Rom, Pid, Ver[18], Ver[19], Ver[20], Ver[21], Ver[23], Sum,
         (Sum == (UINT16)(Ver[26] | (Ver[27] << 8))) ? "OK" : "BAD");
  }

  //
  // touch_data_addr 一定要從 IC info 正確解出（ReadTouchDataAddr 內含長度與
  // 範圍檢查）。解不出來就不進輪詢——寧可停在這裡看診斷，也不對猜的位址
  // 反覆下 SPI 讀寫。dev_confirm 與版本已證明 SPI 鏈路本身是通的。
  //
  if (EFI_ERROR (ReadTouchDataAddr (&mTouchDataAddr))) {
    Log (C_RED, "TP2 STOP: no valid touch_data_addr (SPI ok, parse failed)");
    return;
  }

  Log (C_GREEN, "TP2 touch_data_addr=%08x ready", mTouchDataAddr);

  // 4. 開輪詢：手指摸螢幕就畫點
  //
  // v1.6：小米這支 IC 開機預設在 HTC（Host Touch Computing／THP）原始幀模式：
  // 座標回報關閉、原始幀放在 frame_data_addr、INT 拉低等主機清 frame 區
  // （goodix_core_dali：brl_event_handler @6664/6698 讀 frame、@6700 讀 touch；
  //  brl_after_event_handler @6b9c～6bbc 依 core[0x6e4] 清 frame 或 touch 區）。
  // 照 goodix_htc_enable(0) @164c：送 0x90{01,00}（raw 關）＋ 0x91{01}（座標開）。
  //
  if (EFI_ERROR (TouchModeCoord (TRUE))) {            // v1.9 T05：結果不再丟棄（照樣輪詢，看門狗會重送切換）
    Log (C_RED, "TP2 MODE coord switch FAIL -> polling anyway (watchdog re-arm)");
  }

  //
  // v1.5：開始輪詢前先照主線「同步清除」一次，並印出清除前後的 INT。
  // 若 IC 一直舉著 INT 是在等這一下，這裡會看到 INT 0->1。
  //
  {
    UINT8   Zero0;
    UINT32  Before;

    Zero0  = 0;
    Before = IrqLevel ();
    Status = GdxWrite (mTouchDataAddr, &Zero0, 1);
    gBS->Stall (2000);
    Log (EFI_ERROR (Status) ? C_RED : C_WHITE, "TP2 SYNC0 %a INT %u->%u (st cleared before polling)",
         EFI_ERROR (Status) ? "WRITE FAIL" : "ok", Before, IrqLevel ());
  }

  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnPoll, NULL, &mPollEvent);
  if (EFI_ERROR (Status)) {
    Log (C_RED, "TP2 POLL event FAIL %r", Status);   // v1.9 T05
    return;
  }

  Status = gBS->SetTimer (mPollEvent, TimerPeriodic, 100000);  // 10 ms
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mPollEvent);
    mPollEvent = NULL;
    Log (C_RED, "TP2 POLL timer FAIL %r (not polling)", Status);
    return;
  }

  if (EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnExitBoot, NULL,
                                     &gEfiEventExitBootServicesGuid, &mEbsEvent)))
  {
    Log (C_YELLOW, "TP2 EBS event FAIL (timer stops at EBS anyway)");
  }

  Log (C_CYAN, "TP2 POLLING 10ms INT=%u - touch the screen", IrqLevel ());
}

// ---------------------------------------------------------------------------
//  RTB 後延遲觸發
// ---------------------------------------------------------------------------
STATIC
VOID
EFIAPI
OnTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  mTimerEvent = NULL;
  RunBringup ();
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mArmed) {
    return;
  }

  mArmed = TRUE;
  gBS->CloseEvent (Event);
  mRtbEvent = NULL;

  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnTimer, NULL, &mTimerEvent))) {
    gBS->SetTimer (mTimerEvent, TimerRelative, TP2_DELAY_100NS);
  }
}

EFI_STATUS
EFIAPI
KlimtTouchDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  KlimtQuietInit ();
  gBS->CreateEventEx (
         EVT_NOTIFY_SIGNAL,
         TPL_CALLBACK,
         OnReadyToBoot,
         NULL,
         &gEfiEventReadyToBootGuid,
         &mRtbEvent
         );
  return EFI_SUCCESS;
}
