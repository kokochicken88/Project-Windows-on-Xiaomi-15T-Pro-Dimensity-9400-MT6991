/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtDiag.h — KlimtGopDxe 對其他驅動提供的「大字診斷列」介面。

  KlimtGopDxe 把自己的診斷文字環（40 行、2 倍字、每行立即送幀）開放出來，
  其他驅動（UFS、觸控…）LocateProtocol 之後呼叫 PrintLine 就能把一行字
  印到手機螢幕上 —— UART 到貨之前的主要 log 管道。

  沿用 KlimtGopDxe V8 就有的 marker protocol GUID；V8.2 起介面多了
  PrintLine 與 Revision，第一個欄位 IsOurHandle 維持不變。

  放在 KlimtPkg/Include/Protocol/KlimtDiag.h（KlimtPkg.dec 的 [Includes]
  已含 Include，模組 [Packages] 列 KlimtPkg/KlimtPkg.dec 即可 include）。
  GUID 不進 .dec，各模組用本檔的巨集自己定義一份 STATIC CONST EFI_GUID。

  v9.6（2026-12-08，KlimtGopDxe V9.6／KlimtBootApp v0.6 Boot Menu）：結構尾端加 SetMode。
    螢幕 log 與 USB log.txt「半退役」：GOP 開機後先處於 PENDING（只收進記憶體、不畫、不寫隨身碟），
    由 Boot Menu 依設定呼叫 SetMode(DEBUG) 或 SetMode(QUIET)；選單畫面期間用 SetMode(MENU)（不畫診斷）。
    60 秒內沒有人呼叫 SetMode → GOP 自己切 DEBUG（開機中途卡住時一樣看得到 log）。
    舊模組只用前兩個欄位，照常可用（Revision 變大，Revision 比較仍成立）。
**/

#ifndef KLIMT_DIAG_H_
#define KLIMT_DIAG_H_

#define KLIMT_DIAG_PROTOCOL_GUID \
  { 0x9f3ac26b, 0x77b4, 0x4e8d, { 0xa5, 0xc3, 0x2f, 0x60, 0x4b, 0xd8, 0xe1, 0x17 } }

#define KLIMT_DIAG_PROTOCOL_REVISION  0x00090006

#define KLIMT_DIAG_MODE_PENDING  0   // 開機預設：記錄、不畫、不寫隨身碟（60 s 後自動 DEBUG）
#define KLIMT_DIAG_MODE_QUIET    1   // 一般使用：記錄、不畫、不寫隨身碟
#define KLIMT_DIAG_MODE_DEBUG    2   // 除錯：診斷環畫在螢幕＋\<tag>_log.txt 寫隨身碟（V9.5 以前的行為）
#define KLIMT_DIAG_MODE_MENU     3   // Boot Menu 佔用整個畫面：記錄、不畫任何診斷元素

typedef
BOOLEAN
(EFIAPI *KLIMT_DIAG_IS_OUR_HANDLE)(
  IN UINT32      Tag,
  IN EFI_HANDLE  Handle
  );

/**
  印一行到 KlimtGopDxe 的診斷文字環（立即送幀）。
  Color 為 0x00RRGGBB；Line 為 ASCII，超過 71 字會被截斷。
  可在 TPL_CALLBACK（含）以下呼叫。
**/
typedef
VOID
(EFIAPI *KLIMT_DIAG_PRINT_LINE)(
  IN UINT32       Color,
  IN CONST CHAR8  *Line
  );

/**
  V9.6：切換診斷顯示模式（KLIMT_DIAG_MODE_*），回傳切換前的模式。切到 DEBUG 時整個診斷環重畫、
  隨身碟 log 從開機第一行開始補寫；切到 QUIET 時清掉診斷面板。可在 TPL_CALLBACK（含）以下呼叫。
**/
typedef
UINT32
(EFIAPI *KLIMT_DIAG_SET_MODE)(
  IN UINT32  Mode
  );

typedef struct {
  KLIMT_DIAG_IS_OUR_HANDLE  IsOurHandle;   // V8 原有，維持第一個欄位
  KLIMT_DIAG_PRINT_LINE     PrintLine;     // V8.2 新增
  UINT32                    Revision;      // V8.2 新增 = KLIMT_DIAG_PROTOCOL_REVISION
  KLIMT_DIAG_SET_MODE       SetMode;       // V9.6 新增（Revision >= 0x00090006 才有）
} KLIMT_DIAG_PROTOCOL;

#endif // KLIMT_DIAG_H_
