/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ #include <Uefi.h>
#include <Library/IoLib.h>
#include <Klimt.h>

//
// 檢查點探針：把看門狗逾時設成 8 秒再 kick，不停用它。
// 意義＝「執行流程走到了這個 FV 位置」。之後若有人卡住，約 8 秒後重啟。
// 只寫 WDT_LENGTH(+0x04) 與 WDT_RESTART(+0x08)，刻意不碰 MODE。
//
#define KLIMT_CKPT_SECONDS  8

EFI_STATUS
EFIAPI
KlimtCkptDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  MmioWrite32 (KLIMT_WDT_BASE + 0x04, ((KLIMT_CKPT_SECONDS << 6) << 5) | 0x08u);
  MmioWrite32 (KLIMT_WDT_BASE + 0x08, 0x1971u);
  return EFI_SUCCESS;
}
