/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtI2cLib v1.3——MT6991 I2C 控制器（FIFO 輪詢）最小驅動。

  v1.3（2026-09-28，審查後以原廠 .ko 逐指令核實更正）：
    - imp_iic_wrap 時脈閘暫存器＝STA 0xE00／CLR 0xE04／SET 0xE08（clk-common.ko mtk_clk_register_gate：regs[0]→
      mtk_cg_bit_is_cleared 讀、regs[1]→mtk_cg_enable 寫、regs[2]→mtk_cg_disable 寫）。v1.0～v1.2 的 SET／STA 寫反。
    - gKlimtI2c6：impw_i2c6＝wrap_w bit2（clk-mt6991-peri.ko impw_clks id4 shift 2）；PinModeReg＝0x1002D3D0。
    - 上游 cksys mux 前置檢查（ck_i2c_east/west_sel：CLK_CFG 0x100000C0 gate 位＝0 且 FENC 0x10000274 對應位＝1）。
      UpRequired＝TRUE 的匯流排上游沒開就回 EFI_NOT_READY，wrap 與控制器一個位址都不碰。

  依據 LK（lk_only.img）mtk_i2c_write_read（0x282AC）→ 核心傳輸（0x27A7C）逐指令逆向：
  暫存器版面＝主線 mt_i2c_regs_v3（LK 偏移表 @0xF94FC）；LK 靜態匯流排表 @0x126580：15 條皆
  來源 24.96 MHz、400 kHz、FIFO 輪詢，i2c_hw_init 開機即寫好各匯流排 TIMING/LTIMING/HS/CLOCK_DIV。
  本程式庫不動時序（沿用 LK），時序為 0 即拒絕傳輸；也不主動開上游 mux（由呼叫端決定）。
**/

#ifndef KLIMT_I2C_LIB_H_
#define KLIMT_I2C_LIB_H_

#include <Uefi.h>

typedef struct {
  UINTN          Base;          // 控制器 MMIO 基址
  UINTN          CgBase;        // imp_iic_wrap 時脈閘區塊
  UINT32         CgStaOfs;      // v1.3：STA（該位 1＝閘關）
  UINT32         CgClrOfs;      //       CLR（寫 1＝開閘）
  UINT32         CgSetOfs;      //       SET（寫 1＝關閘；本程式庫不寫）
  UINT32         CgBit;
  UINTN          UpCfgReg;      // v1.3：上游 cksys CLK_CFG（0＝不檢查）
  UINT32         UpGateBit;     //       該 mux 的關閉請求位（1＝關）
  UINTN          UpFencReg;     //       FENC 輸出完成狀態暫存器
  UINT32         UpFencBit;     //       1＝時脈輸出中
  BOOLEAN        UpRequired;    //       TRUE：上游沒開就絕不碰 wrap／控制器
  UINTN          PinModeReg;    // SCL/SDA 所在 GPIO MODE 暫存器（僅診斷；GPIO 區塊可安全讀）
  UINT32         SclShift;
  UINT32         SdaShift;
  UINT32         SpeedKhz;      // 決定 EXT_CONF（≤100：0x8001，否則 0x1801）
} KLIMT_I2C_BUS;

extern CONST KLIMT_I2C_BUS  gKlimtI2c5;     // i2c@120a0000（SC858x 電荷泵 @0x6E）
extern CONST KLIMT_I2C_BUS  gKlimtI2c6;     // i2c@13170000（NXP eUSB2 中繼器 @0x4F；ET5907 LDO @0x35）

typedef struct {
  UINT32  CgSta;                // wrap STA（0xFFFFFFFF＝因上游未開而沒讀）
  UINT32  PinMode;
  UINT32  Timing;
  UINT32  LTiming;
  UINT32  Hs;
  UINT32  ClockDiv;
  UINT32  ExtConf;
  UINT32  IoConfig;
  UINT32  Control;
  UINT32  FifoStat;
  UINT32  IntrStat;
  BOOLEAN ClockEnabledByUs;
  UINT32  UpCfg;                // v1.3：上游 CLK_CFG 原始值
  UINT32  UpFenc;               //       上游 FENC 原始值
  BOOLEAN UpOk;                 //       gate 位＝0 且 FENC 位＝1
} KLIMT_I2C_DIAG;

/**
  上游 cksys mux 是否在輸出（gate 位＝0 且 FENC 位＝1）。只讀 cksys（開機必有電）。UpCfgReg＝0 時回 TRUE。
**/
BOOLEAN
EFIAPI
KlimtI2cUpstreamOn (
  IN  CONST KLIMT_I2C_BUS  *Bus,
  OUT UINT32               *Cfg   OPTIONAL,
  OUT UINT32               *Fenc  OPTIONAL
  );

/**
  確認匯流排可用：先查上游（UpRequired 且沒開 → EFI_NOT_READY，不碰 wrap／控制器）；wrap 閘沒開就 CLR 打開；
  讀診斷暫存器。時序暫存器為 0 回 EFI_NOT_READY；wrap 閘開不了回 EFI_DEVICE_ERROR。
**/
EFI_STATUS
EFIAPI
KlimtI2cPrepare (
  IN  CONST KLIMT_I2C_BUS  *Bus,
  OUT KLIMT_I2C_DIAG       *Diag  OPTIONAL
  );

/**
  寫 WLen byte 後（重新起始）讀 RLen byte。WLen 1..8、RLen 0..8（RLen=0 即純寫）。
  回傳 EFI_NO_RESPONSE＝NACK、EFI_TIMEOUT＝逾時、EFI_NOT_READY＝匯流排未就緒（含上游未開）。
**/
EFI_STATUS
EFIAPI
KlimtI2cWriteRead (
  IN  CONST KLIMT_I2C_BUS  *Bus,
  IN  UINT8                Addr7,
  IN  CONST UINT8          *WBuf,
  IN  UINTN                WLen,
  OUT UINT8                *RBuf  OPTIONAL,
  IN  UINTN                RLen
  );

typedef struct {
  BOOLEAN  Valid;
  UINT32   IntrStat;
  UINT32   FifoStat;
  UINT32   DebugStat;
  UINT32   Control;
  UINT32   Start;
  UINT32   XferLen;
  UINT32   TransacLen;
  UINT32   Polls;
} KLIMT_I2C_ERR;

/** 取回最後一次失敗傳輸（逾時／NACK）當下的控制器狀態。 **/
VOID EFIAPI KlimtI2cGetLastError (OUT KLIMT_I2C_ERR *Err);

EFI_STATUS EFIAPI KlimtI2cReadReg8  (IN CONST KLIMT_I2C_BUS *Bus, IN UINT8 Addr7, IN UINT8 Reg, OUT UINT8 *Val);
EFI_STATUS EFIAPI KlimtI2cWriteReg8 (IN CONST KLIMT_I2C_BUS *Bus, IN UINT8 Addr7, IN UINT8 Reg, IN UINT8 Val);

#endif
