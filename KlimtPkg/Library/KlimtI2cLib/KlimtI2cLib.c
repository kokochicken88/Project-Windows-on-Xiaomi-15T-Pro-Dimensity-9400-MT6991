/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtI2cLib v1.3——MT6991 I2C FIFO 輪詢傳輸（照 LK 0x27A7C 的暫存器序列與數值）。

  v1.3（2026-09-28，另一位 AI 助手審查、以原廠 .ko 逐指令核實後更正）：
    - wrap 時脈閘暫存器＝STA 0xE00／CLR 0xE04／SET 0xE08（clk-common.ko mtk_clk_register_gate：regs[0] 給
      mtk_cg_bit_is_cleared 讀、regs[1] 給 mtk_cg_enable 寫、regs[2] 給 mtk_cg_disable 寫；四個 wrap 群的
      cg_regs 皆 {0xE00,0xE04,0xE08}）。v1.0～v1.2 把 SET 與 STA 寫反：「狀態」其實讀 SET 暫存器（實機 cg=0 無意義）；
      CLR 0xE04 一直是對的，所以 I2C5 從未受害（能通是因為閘原本就開）。
    - gKlimtI2c6：impw_i2c6＝wrap_w bit2（clk-mt6991-peri.ko impw_clks：id0 i2c0 b0／id2 i2c3 b1／id4 i2c6 b2／
      id6 i2c10 b3，奇數 id 是無暫存器的 *_i2c 虛擬子時脈；DT <wrap_w 5>＝id5 → 父 id4）。v1.2 的「bit＝index−1」錯。
    - gKlimtI2c6 PinModeReg＝0x1002D3D0（GPIO104/105，func1＝SCL6/SDA6）。v1.2 誤寫 0x100203D0（DT 無此位址），
      而且 Prepare 在檢查時脈之前就讀它——v2.0 死當的三個候選位址之一。
    - 上游 cksys mux（clk-mt6991.ko ck_i2c_*_sel，ops mtk_mux_gate_fenc_clr_set_upd）：gate（關閉請求）在
      CLK_CFG 0x100000C0 的 b7/b15/b23（p/east/west），FENC 完成狀態在 0x10000274 的 b19/b18/b17。
      UpRequired 的匯流排（i2c6）上游沒開 → EFI_NOT_READY，wrap 與控制器一個位址都不碰。I2C5 已實機可用 →
      上游只記錄（順便在實機驗證這份解碼），不阻擋。本程式庫不主動開上游（原廠：寫 CLR 0x100000C8 gate 位 → 輪詢 FENC）。

  v1.4（2026-09-30，另一位 AI 助手審查、Claude 核對屬實）：
    (1) KlimtI2cPrepare 在上游沒開或時脈閘開不了而提早返回時，Timing 等欄位不會填 → 進入時先把全部診斷欄位
        設成 0xFFFFFFFF（＝沒讀），呼叫端不必自己清零。
    (2) ClockEnabledByUs 只在 CLR 之後讀回確認閘已開才設 TRUE（v1.3 不論成敗都設 TRUE）。
    (3) WRRD 的 repeated START：LK 在本機留下 CONTROL=0x38（無 RS），SC858x 以此實機讀寫正常；上游 Linux
        FIFO 模式為 0x3A（DIR_CHANGE|RS）。改為編譯開關 KLIMT_I2C_WRRD_RS（預設 0＝維持 0x38），另排單獨實測。

  v1.1（2026-09-27 實機 v1.0：I2C5 tim=0020 lt=0020 div=0004 hs=8000 ext=1801 io=3，**LK 留下的 CONTROL=0x38**；
    我們用 0x3C（反組譯 WRRD 分支）→ SC858x 讀 ID 逾時（無完成、無 NACK）→ 判定 bit2 DMA_EN 使 FIFO 模式等 DMA
    握手）：WRRD CONTROL 改 0x38（= LK 實際值）；逾時／NACK 時記錄控制器狀態供 KlimtI2cGetLastError 取回。
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/KlimtI2cLib.h>

//
// mt_i2c_regs_v3（LK 偏移表 @0xF94FC，與主線一致）
//
#define I2C_DATA_PORT         0x00
#define I2C_INTR_MASK         0x08
#define I2C_INTR_STAT         0x0C
#define I2C_CONTROL           0x10
#define I2C_TRANSFER_LEN      0x14
#define I2C_TRANSAC_LEN       0x18
#define I2C_DELAY_LEN         0x1C
#define I2C_TIMING            0x20
#define I2C_START             0x24
#define I2C_EXT_CONF          0x28
#define I2C_LTIMING           0x2C
#define I2C_HS                0x30
#define I2C_IO_CONFIG         0x34
#define I2C_FIFO_ADDR_CLR     0x38
#define I2C_TRANSFER_LEN_AUX  0x44
#define I2C_CLOCK_DIV         0x48
#define I2C_SOFTRESET         0x50
#define I2C_SLAVE_ADDR        0x94
#define I2C_DEBUGSTAT         0xE4
#define I2C_FIFO_STAT         0xF4

#define INTR_COMP             BIT0
#define INTR_ACKERR           BIT1
#define INTR_HS_NACKERR       BIT2
#define CONTROL_WR            0x28        // LK：寫（FIFO）
#ifndef KLIMT_I2C_WRRD_RS
#define KLIMT_I2C_WRRD_RS     0           // v1.4：1＝WRRD 加 RS（0x3A，上游 Linux FIFO 值）；0＝LK 實際值 0x38
#endif
#if KLIMT_I2C_WRRD_RS
#define CONTROL_WRRD          0x3A        // ACKERR_DET|DIR_CHANGE|CLK_EXT|RS（不可用含 DMA_EN 的 0x3C）
#else
#define CONTROL_WRRD          0x38        // v1.1：LK 在 I2C5 實際留下的值（0x3C 含 DMA_EN，FIFO 下永不開始）
#endif
#define FIFO_MAX              8

CONST KLIMT_I2C_BUS  gKlimtI2c5 = {
  0x120A0000UL,                           // i2c@120a0000
  0x120C0000UL, 0xE00, 0xE04, 0xE08, BIT0,   // imp_iic_wrap_e STA/CLR/SET：impe_i2c5 bit0（impe_clks id0）
  0x100000C0UL, BIT15, 0x10000274UL, BIT18, FALSE,   // 上游 ck_i2c_east_sel：gate b15、FENC b18（只記錄）
  0x1002D460UL, 0, 4,                     // GPIO176（SCL）/177（SDA）MODE
  400                                     // LK 預設 400 kHz
};

//
// i2c@13170000（alias i2c6）＝NXP eUSB2 中繼器 @0x4F（另掛 ET5907 LDO @0x35）。時脈閘 imp_iic_wrap_w（syscon@131b0000）：
// DT clocks=<wrap_w 5>＝impw_i2c6_i2c（無暫存器的虛擬子時脈）→ 父 impw_i2c6（impw_clks id4，shift 2）→ bit2。
// 上游 ck_i2c_west_sel：CLK_CFG 0x100000C0 b23（1＝關）、FENC 0x10000274 b17（1＝輸出中）——必須先開著才可碰 wrap／控制器。
// SCL=GPIO104、SDA=GPIO105（DT scl/sda-gpio-id 0x68/0x69；func1＝SCL6/SDA6），
// MODE 暫存器 0x1002D000+0x300+0x10*(104/8=13)=0x1002_D3D0，SCL 位移(104%8)*4=0、SDA(105%8)*4=4。
//
CONST KLIMT_I2C_BUS  gKlimtI2c6 = {
  0x13170000UL,                           // i2c@13170000
  0x131B0000UL, 0xE00, 0xE04, 0xE08, BIT2,   // imp_iic_wrap_w STA/CLR/SET：impw_i2c6 bit2（v1.2 誤用 bit4）
  0x100000C0UL, BIT23, 0x10000274UL, BIT17, TRUE,    // 上游 ck_i2c_west_sel：gate b23、FENC b17（必要條件）
  0x1002D3D0UL, 0, 4,                     // GPIO104（SCL）/105（SDA）MODE（v1.2 誤寫 0x100203D0）
  400                                     // DT clock-frequency 400 kHz
};

STATIC KLIMT_I2C_ERR  mLastErr;

STATIC UINT32 R32 (CONST KLIMT_I2C_BUS *B, UINT32 O)           { return MmioRead32 (B->Base + O); }

STATIC
VOID
CaptureErr (
  IN CONST KLIMT_I2C_BUS  *Bus,
  IN UINT32               IntrStat,
  IN UINTN                Polls
  )
{
  mLastErr.Valid     = TRUE;
  mLastErr.IntrStat  = IntrStat;
  mLastErr.FifoStat  = R32 (Bus, I2C_FIFO_STAT);
  mLastErr.DebugStat = R32 (Bus, I2C_DEBUGSTAT);
  mLastErr.Control   = R32 (Bus, I2C_CONTROL);
  mLastErr.Start     = R32 (Bus, I2C_START);
  mLastErr.XferLen   = R32 (Bus, I2C_TRANSFER_LEN);
  mLastErr.TransacLen= R32 (Bus, I2C_TRANSAC_LEN);
  mLastErr.Polls     = (UINT32)Polls;
}

VOID
EFIAPI
KlimtI2cGetLastError (
  OUT KLIMT_I2C_ERR  *Err
  )
{
  *Err = mLastErr;
}
STATIC VOID   W32 (CONST KLIMT_I2C_BUS *B, UINT32 O, UINT32 V) { MmioWrite32 (B->Base + O, V); }

BOOLEAN
EFIAPI
KlimtI2cUpstreamOn (
  IN  CONST KLIMT_I2C_BUS  *Bus,
  OUT UINT32               *Cfg   OPTIONAL,
  OUT UINT32               *Fenc  OPTIONAL
  )
{
  UINT32  C;
  UINT32  F;

  C = 0;
  F = 0;
  if (Bus->UpCfgReg != 0) {
    C = MmioRead32 (Bus->UpCfgReg);                  // cksys：開機必有電、讀取安全
    F = MmioRead32 (Bus->UpFencReg);
  }

  if (Cfg != NULL) {
    *Cfg = C;
  }

  if (Fenc != NULL) {
    *Fenc = F;
  }

  if (Bus->UpCfgReg == 0) {
    return TRUE;
  }

  return (BOOLEAN)(((C & Bus->UpGateBit) == 0) && ((F & Bus->UpFencBit) != 0));
}

//
// v1.3：碰 wrap／控制器之前的共同檢查。UpRequired 且上游沒開 → FALSE（連 wrap 都不讀）。
//
STATIC
BOOLEAN
BusAccessible (
  IN CONST KLIMT_I2C_BUS  *Bus
  )
{
  if (Bus->UpRequired && !KlimtI2cUpstreamOn (Bus, NULL, NULL)) {
    return FALSE;
  }

  return (BOOLEAN)((MmioRead32 (Bus->CgBase + Bus->CgStaOfs) & Bus->CgBit) == 0);
}

EFI_STATUS
EFIAPI
KlimtI2cPrepare (
  IN  CONST KLIMT_I2C_BUS  *Bus,
  OUT KLIMT_I2C_DIAG       *Diag  OPTIONAL
  )
{
  UINT32   Sta;
  UINTN    i;
  BOOLEAN  Enabled;
  BOOLEAN  UpOk;
  UINT32   Cfg;
  UINT32   Fenc;

  UpOk = KlimtI2cUpstreamOn (Bus, &Cfg, &Fenc);
  if (Diag != NULL) {
    Diag->UpCfg            = Cfg;
    Diag->UpFenc           = Fenc;
    Diag->UpOk             = UpOk;
    Diag->CgSta            = 0xFFFFFFFF;             // 尚未讀
    Diag->ClockEnabledByUs = FALSE;
    Diag->Timing           = 0xFFFFFFFF;             // v1.4：提早返回時保持「沒讀」而不是殘值
    Diag->LTiming          = 0xFFFFFFFF;
    Diag->Hs               = 0xFFFFFFFF;
    Diag->ClockDiv         = 0xFFFFFFFF;
    Diag->ExtConf          = 0xFFFFFFFF;
    Diag->IoConfig         = 0xFFFFFFFF;
    Diag->Control          = 0xFFFFFFFF;
    Diag->FifoStat         = 0xFFFFFFFF;
    Diag->IntrStat         = 0xFFFFFFFF;
    Diag->PinMode          = (Bus->PinModeReg != 0) ? MmioRead32 (Bus->PinModeReg) : 0;   // GPIO 區塊，安全
  }

  if (!UpOk && Bus->UpRequired) {
    return EFI_NOT_READY;                            // v1.3：上游沒開，wrap／控制器一個位址都不碰（v2.0 死當教訓）
  }

  Enabled = FALSE;
  Sta     = MmioRead32 (Bus->CgBase + Bus->CgStaOfs);   // v1.3：STA＝0xE00（v1.2 誤讀 SET 0xE08）
  if ((Sta & Bus->CgBit) != 0) {                          // STA=1 → 閘關著 → CLR 打開（mtk_cg_enable）
    MmioWrite32 (Bus->CgBase + Bus->CgClrOfs, Bus->CgBit);
    for (i = 0; (i < 100) && ((MmioRead32 (Bus->CgBase + Bus->CgStaOfs) & Bus->CgBit) != 0); i++) {
      gBS->Stall (10);
    }

    Sta     = MmioRead32 (Bus->CgBase + Bus->CgStaOfs);
    Enabled = (BOOLEAN)((Sta & Bus->CgBit) == 0);     // v1.4：確認閘真的開了才算「由我們打開」
  }

  if (Diag != NULL) {
    Diag->CgSta            = Sta;
    Diag->ClockEnabledByUs = Enabled;
  }

  if ((Sta & Bus->CgBit) != 0) {
    return EFI_DEVICE_ERROR;                               // 開不了時脈 → 絕不碰控制器
  }

  if (Diag != NULL) {
    Diag->Timing   = R32 (Bus, I2C_TIMING);
    Diag->LTiming  = R32 (Bus, I2C_LTIMING);
    Diag->Hs       = R32 (Bus, I2C_HS);
    Diag->ClockDiv = R32 (Bus, I2C_CLOCK_DIV);
    Diag->ExtConf  = R32 (Bus, I2C_EXT_CONF);
    Diag->IoConfig = R32 (Bus, I2C_IO_CONFIG);
    Diag->Control  = R32 (Bus, I2C_CONTROL);
    Diag->FifoStat = R32 (Bus, I2C_FIFO_STAT);
    Diag->IntrStat = R32 (Bus, I2C_INTR_STAT);
  }

  return ((R32 (Bus, I2C_TIMING) & 0xFFFF) == 0) ? EFI_NOT_READY : EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
KlimtI2cWriteRead (
  IN  CONST KLIMT_I2C_BUS  *Bus,
  IN  UINT8                Addr7,
  IN  CONST UINT8          *WBuf,
  IN  UINTN                WLen,
  OUT UINT8                *RBuf  OPTIONAL,
  IN  UINTN                RLen
  )
{
  UINTN   i;
  UINT32  St;

  if ((WBuf == NULL) || (WLen == 0) || (WLen > FIFO_MAX) || (RLen > FIFO_MAX) ||
      ((RLen != 0) && (RBuf == NULL)) || (Addr7 > 0x7F))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (!BusAccessible (Bus) || ((R32 (Bus, I2C_TIMING) & 0xFFFF) == 0)) {   // v1.3：上游＋wrap 都開著才讀控制器
    return EFI_NOT_READY;
  }

  //
  // LK 0x27CB8～0x27D6C 的順序與數值
  //
  W32 (Bus, I2C_EXT_CONF, (Bus->SpeedKhz <= 100) ? 0x8001 : 0x1801);
  W32 (Bus, I2C_DELAY_LEN, 2);
  W32 (Bus, I2C_IO_CONFIG, 3);                           // 開汲極
  W32 (Bus, I2C_CONTROL, (RLen != 0) ? CONTROL_WRRD : CONTROL_WR);
  W32 (Bus, I2C_SLAVE_ADDR, (UINT32)Addr7 << 1);           // 寫方向；讀段由 DIR_CHANGE 切換
  W32 (Bus, I2C_INTR_STAT, INTR_COMP | INTR_ACKERR | INTR_HS_NACKERR);
  W32 (Bus, I2C_FIFO_ADDR_CLR, 5);
  W32 (Bus, I2C_INTR_MASK, R32 (Bus, I2C_INTR_MASK) & 0xFFF8);   // 輪詢：遮掉中斷
  W32 (Bus, I2C_TRANSFER_LEN, (UINT32)WLen);
  W32 (Bus, I2C_TRANSFER_LEN_AUX, (UINT32)RLen);
  W32 (Bus, I2C_TRANSAC_LEN, (RLen != 0) ? 2 : 1);
  for (i = 0; i < WLen; i++) {
    MmioWrite8 (Bus->Base + I2C_DATA_PORT, WBuf[i]);     // LK：strb
  }

  W32 (Bus, I2C_START, 1);
  St = 0;
  for (i = 0; i < 10000; i++) {                           // 最多 100 ms
    St = R32 (Bus, I2C_INTR_STAT);
    if ((St & (INTR_ACKERR | INTR_HS_NACKERR | INTR_COMP)) != 0) {
      break;
    }

    gBS->Stall (10);
  }

  if ((St & (INTR_ACKERR | INTR_HS_NACKERR | INTR_COMP)) != INTR_COMP) {
    CaptureErr (Bus, St, i);                              // 先記下控制器狀態，再清除／重置
  }

  W32 (Bus, I2C_INTR_STAT, INTR_COMP | INTR_ACKERR | INTR_HS_NACKERR);
  if ((St & (INTR_ACKERR | INTR_HS_NACKERR)) != 0) {
    W32 (Bus, I2C_SOFTRESET, 1);                          // LK 錯誤路徑
    return EFI_NO_RESPONSE;
  }

  if ((St & INTR_COMP) == 0) {
    W32 (Bus, I2C_SOFTRESET, 1);
    return EFI_TIMEOUT;
  }

  for (i = 0; i < RLen; i++) {
    RBuf[i] = MmioRead8 (Bus->Base + I2C_DATA_PORT);     // LK：ldrb
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
KlimtI2cReadReg8 (
  IN  CONST KLIMT_I2C_BUS  *Bus,
  IN  UINT8                Addr7,
  IN  UINT8                Reg,
  OUT UINT8                *Val
  )
{
  return KlimtI2cWriteRead (Bus, Addr7, &Reg, 1, Val, 1);
}

EFI_STATUS
EFIAPI
KlimtI2cWriteReg8 (
  IN CONST KLIMT_I2C_BUS  *Bus,
  IN UINT8                Addr7,
  IN UINT8                Reg,
  IN UINT8                Val
  )
{
  UINT8  B[2];

  B[0] = Reg;
  B[1] = Val;
  return KlimtI2cWriteRead (Bus, Addr7, B, 2, NULL, 0);
}
