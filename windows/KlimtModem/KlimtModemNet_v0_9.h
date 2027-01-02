// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026-2027 Ko_KO_CHICKEN
//
// KlimtModemNet_v0_9.h - between the driver shell and the network adapter.
//
#ifndef KLIMT_MODEM_NET_H_
#define KLIMT_MODEM_NET_H_

NTSTATUS  KnRegister (PDRIVER_OBJECT Drv, PUNICODE_STRING Path);
VOID      KnPin (VOID);
VOID      KmUnload (VOID);

// 走到哪一步：先寫進登錄檔再做，萬一當機，下一次開機就知道停在哪。只往前走。
enum {
  KMT_TAKE = 1, KMT_CTL, KMT_SHUT, KMT_POWER, KMT_BOOT, KMT_RUN, KMT_LINK0, KMT_LINK0_OK, KMT_LINK1, KMT_LINK1_OK, KMT_RX, KMT_RX_OK, KMT_MAX
};
VOID      KmStep (ULONG Step);
ULONG     KmGet (PCWSTR Name, ULONG Def);
VOID      KcInit (VOID);
VOID      KcStopped (VOID);
NTSTATUS  KcIoctl (PIRP Irp);

#endif
