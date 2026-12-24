/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtXhciDxe v1.3：xHCI 診斷紀錄器（KlimtXhciDxe 寫、KlimtUsbDxe 讀）。

  紀錄器只寫入本結構，不改變 xHCI 行為。由 KlimtXhciDxe 以 protocol（KLIMT_XHCI_DIAG_GUID）安裝在獨立 handle 上。
  事件種類（Kind）：
    'C' 命令完成：Slot、A=命令 TRB 類型、B=完成碼（0xFF＝無事件／逾時）、V=EFI 狀態低 8 位｜Urb->Result<<8
    'K' 傳輸事件異常（完成碼非 Success／Short Packet）：Slot、A=DCI、B=完成碼、V=剩餘長度
    'O' 傳輸逾時：Slot、A=端點位址、B=傳輸類型、V=已完成長度
    'H' Hub 埠狀態（UsbBus 自己發的 GET_STATUS，值變化才記）：Slot=Hub slot、A=埠號（1 起算）、V=wPortStatus|wPortChange<<16
    'S' 建 slot（XhcInitializeDeviceSlot）：Slot=之後查到的 slot、A=埠號、B=EFI 狀態低 8 位、V=路由
    'D' 停用 slot（XhcPollPortStatusChange 內）：Slot、A=埠號、B=EFI 狀態低 8 位、V=路由
  同一筆（Kind/Slot/A/B）連續重複時只累加 Rep。
**/
#ifndef KLIMT_XHCI_DIAG_H_
#define KLIMT_XHCI_DIAG_H_

#define KLIMT_XHCI_DIAG_GUID \
  { 0x6c1f0a52, 0x3d7e, 0x4b8a, { 0x9e, 0x21, 0x47, 0x5a, 0xc3, 0x10, 0x88, 0xd4 } }

#define KLIMT_XHCI_DIAG_MAGIC    0x4758444BU
#define KLIMT_XHCI_DIAG_VERSION  1
#define KLIMT_XHCI_DIAG_MAX      64
#define KLIMT_XHCI_DIAG_SLOTS    33
#define KLIMT_XHCI_DIAG_PORTS    16

typedef struct {
  UINT8     Kind;
  UINT8     Slot;
  UINT8     A;
  UINT8     B;
  UINT8     Rep;
  UINT8     Rsvd[3];
  UINT32    V;
} KLIMT_XHCI_DIAG_EVT;

typedef struct {
  UINT32                 Magic;
  UINT32                 Version;
  UINT32                 Count;            // 已記錄事件總數（單調遞增）；Ev[Count % MAX] 為下一筆
  UINT32                 Rsvd;
  KLIMT_XHCI_DIAG_EVT    Ev[KLIMT_XHCI_DIAG_MAX];
  UINT16                 HubSeen[KLIMT_XHCI_DIAG_SLOTS];                         // bit n＝埠 n 有值
  UINT32                 HubRaw[KLIMT_XHCI_DIAG_SLOTS][KLIMT_XHCI_DIAG_PORTS];  // 最新一次 UsbBus 讀到的原始值
} KLIMT_XHCI_DIAG;

#endif
