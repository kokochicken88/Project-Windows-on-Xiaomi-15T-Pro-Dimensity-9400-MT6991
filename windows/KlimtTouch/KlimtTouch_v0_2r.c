// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*++
  KlimtTouch.sys v0.2r（2026-10-23）— klimt（Xiaomi 15T Pro／MT6991）Windows 觸控驅動。
  Goodix GT9916K（Berlin-D）經 SPI6 PIO 輪詢 → VHF（Virtual HID Framework）回報 HID 多點觸控螢幕（10 點）。

  移植自 UEFI KlimtTouchDxe v2.0（實機驗證）：SPI6 PIO 傳輸、Goodix 讀（F1＋addr＋FF×3）／寫（F0＋addr）、
  dev_confirm、IC info 解析（cmd_addr／frame_addr／touch_data_addr）、座標模式切換（0x90{01,00}、0x91{01}）、
  事件表頭與座標 checksum、補讀、ACK（寫 0）、HTC 回退偵測、IC 要求重置處理。

  前提（UEFI 交接時保持）：MT6373 VAUD18／VCN33_3 兩軌已開、SPI6 時脈與 pinmux（GPIO81～84 AP SPI）已設、
  GPIO3 reset 高。本驅動不碰 SPMI、時脈、pinmux；只用 ACPI 給的兩段 MMIO：
    資源 0：SPI6 控制器 0x161D0000（0x100）；資源 1：GPIO 0x1002D000（0x1000，讀 GPIO7 INT、寫 GPIO3 reset）。
  ACPI：\_SB.TCH0，_HID "KLMT0001"（KlimtAcpiDxe v0.6）。INF 須把 vhf 設為 LowerFilters。

  輪詢：PASSIVE 系統執行緒每 10 ms 一輪；握手失敗則每 1 s 重試。座標＝像素（0～1279、0～2771），直通 HID。
--*/

#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>

//
// ZwWaitForSingleObject 宣告在 ntifs.h（不在 ntddk.h）；ntoskrnl 匯出，自行宣告原型即可（v0.2r 實機 C4013 修正）。
//
NTSYSAPI
NTSTATUS
NTAPI
ZwWaitForSingleObject (
  _In_ HANDLE            Handle,
  _In_ BOOLEAN           Alertable,
  _In_opt_ PLARGE_INTEGER Timeout
  );

#define KT_TAG                 'TlmK'
#define SPI_CFG0               0x00
#define SPI_CFG1               0x04
#define SPI_TX                 0x10
#define SPI_RX                 0x14
#define SPI_CMD                0x18
#define SPI_STATUS0            0x1C
#define SPI_STATUS1            0x20
#define SPI_PAD_SEL            0x24
#define SPI_CFG2               0x28
#define SPI_CFG3               0x40
#define SPI_MISC_5C            0x5C
#define SPI_PKT_HI             0x68
#define CMD_ACT                0x00000001u
#define CMD_RESUME             0x00000002u
#define CMD_RST                0x00000004u
#define CMD_CS_KEEP            0x00000080u
#define CMD_FINISH_IE          0x00010000u
#define CMD_PAUSE_IE           0x00020000u
#define CMD_TICKDLY_SH         22
#define CMD_TICKDLY            0x17u
#define CMD_RST_BIT18_MASK     0x00040004u
#define SPI_CHUNK              32
#define SCK_DIV                16u
#define G_DO_SET_LO            0x104
#define G_DO_CLR_LO            0x108
#define G_DI_LO                0x200
#define G_RESET_BIT            3
#define G_IRQ_BIT              7
#define GDX_ADDR_CONFIRM       0x10000u
#define GDX_ADDR_ICINFO        0x10070u
#define GDX_MAX_XFER           64
#define GDX_SPLIT              24
#define GDX_EVT_HEAD           8
#define GDX_EVT_PT_BYTES       8
#define GDX_EVT_MAX_PT         10
#define GDX_EVT_LEN            (GDX_EVT_HEAD + GDX_EVT_PT_BYTES * GDX_EVT_MAX_PT + 2)
#define TP_MAX_X               1280
#define TP_MAX_Y               2772
#define MAX_CONTACTS           10
#define POLL_MS                10
#define RETRY_MS               1000
#define POLL_FAIL_LIMIT        50

#pragma pack(push, 1)
typedef struct {
  UCHAR   Tip;          // bit0 tip switch
  UCHAR   Id;           // contact identifier
  USHORT  X;
  USHORT  Y;
} KT_HID_CONTACT;

typedef struct {
  UCHAR           ReportId;   // 1
  KT_HID_CONTACT  C[MAX_CONTACTS];
  UCHAR           Count;
  USHORT          ScanTime;   // 100 µs
} KT_HID_INPUT;
#pragma pack(pop)

typedef struct {
  WDFDEVICE   Device;
  PUCHAR      Spi;
  SIZE_T      SpiLen;
  PUCHAR      Gpio;
  SIZE_T      GpioLen;
  VHFHANDLE   Vhf;
  PKTHREAD    Thread;
  KEVENT      StopEvent;
  BOOLEAN     Ready;
  ULONG       TouchDataAddr;
  ULONG       CmdAddr;
  ULONG       FrameAddr;
  ULONG       PollFail;
  ULONG       IntLowRun;
  ULONG       Rearm;
  ULONG       ReqReset;
  ULONG       CsBadRun;
  USHORT      PrevMask;        // 上一份報告中 tip=1 的 contact id（bit n＝id n）
  BOOLEAN     Pending;
  ULONG       PendingPoints;
  ULONGLONG   LastScanTime;
  USHORT      PrevX[16];
  USHORT      PrevY[16];
  ULONG       Touches;
  ULONG       Fails;
  ULONG       State;           // 診斷：0 未開始、1 confirm 失敗、2 IC info 失敗、3 就緒
  ULONG       LastStatus;
  ULONG       Bringups;
  ULONG       Ticks;
  UCHAR       Evt[8 + GDX_EVT_LEN];
  UCHAR       IcInfo[8 + 0x400];
} KT_CTX, *PKT_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME (KT_CTX, KtGetCtx);

DRIVER_INITIALIZE                     DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD             KtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE       KtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE       KtReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY               KtD0Entry;
EVT_WDF_DEVICE_D0_EXIT                KtD0Exit;
EVT_VHF_ASYNC_OPERATION               KtVhfGetFeature;
KSTART_ROUTINE                        KtPollThread;

//
// HID 報告描述子（執行期組出：10 個 finger 集合）
//
static UCHAR   gDesc[1024];
static USHORT  gDescLen;

static VOID
DescPut (
  _In_reads_ (n) const UCHAR  *b,
  _In_ ULONG                  n
  )
{
  ULONG  i;

  for (i = 0; (i < n) && (gDescLen < sizeof (gDesc)); i++) {
    gDesc[gDescLen++] = b[i];
  }
}

static VOID
BuildDescriptor (
  VOID
  )
{
  static const UCHAR  Head[] = {
    0x05, 0x0D,             // Usage Page (Digitizer)
    0x09, 0x04,             // Usage (Touch Screen)
    0xA1, 0x01,             // Collection (Application)
    0x85, 0x01,             //   Report ID (1)
  };
  static const UCHAR  Finger[] = {
    0x05, 0x0D,             //   Usage Page (Digitizer)
    0x55, 0x00,             //   Unit Exponent (0)  每個 finger 先把 global 單位狀態歸零
    0x65, 0x00,             //   Unit (none)
    0x35, 0x00,             //   Physical Min (0)
    0x45, 0x00,             //   Physical Max (0)
    0x09, 0x22,             //   Usage (Finger)
    0xA1, 0x02,             //   Collection (Logical)
    0x09, 0x42,             //     Usage (Tip Switch)
    0x15, 0x00,             //     Logical Min (0)
    0x25, 0x01,             //     Logical Max (1)
    0x75, 0x01,             //     Report Size (1)
    0x95, 0x01,             //     Report Count (1)
    0x81, 0x02,             //     Input (Data,Var,Abs)
    0x95, 0x07,             //     Report Count (7)
    0x81, 0x03,             //     Input (Cnst,Var,Abs) 填充
    0x09, 0x51,             //     Usage (Contact Identifier)
    0x25, 0x0F,             //     Logical Max (15)
    0x75, 0x08,             //     Report Size (8)
    0x95, 0x01,             //     Report Count (1)
    0x81, 0x02,             //     Input (Data,Var,Abs)
    0x05, 0x01,             //     Usage Page (Generic Desktop)
    0x75, 0x10,             //     Report Size (16)
    0x55, 0x0E,             //     Unit Exponent (-2)
    0x65, 0x11,             //     Unit (cm)
    0x35, 0x00,             //     Physical Min (0)
    0x09, 0x30,             //     Usage (X)
    0x26, 0xFF, 0x04,       //     Logical Max (1279)
    0x46, 0xD7, 0x02,       //     Physical Max (727＝7.27 cm)
    0x81, 0x02,             //     Input (Data,Var,Abs)
    0x09, 0x31,             //     Usage (Y)
    0x26, 0xD3, 0x0A,       //     Logical Max (2771)
    0x46, 0x27, 0x06,       //     Physical Max (1575＝15.75 cm)
    0x81, 0x02,             //     Input (Data,Var,Abs)
    0xC0,                   //   End Collection
  };
  static const UCHAR  Tail[] = {
    0x05, 0x0D,             //   Usage Page (Digitizer)
    0x55, 0x00,             //   Unit Exponent (0)
    0x65, 0x00,             //   Unit (none)
    0x45, 0x00,             //   Physical Max (0)
    0x09, 0x54,             //   Usage (Contact Count)
    0x25, 0x7F,             //   Logical Max (127)
    0x75, 0x08,             //   Report Size (8)
    0x95, 0x01,             //   Report Count (1)
    0x81, 0x02,             //   Input (Data,Var,Abs)
    0x55, 0x0C,             //   Unit Exponent (-4)
    0x66, 0x01, 0x10,       //   Unit (seconds)
    0x47, 0xFF, 0xFF, 0x00, 0x00,   //   Physical Max (65535)
    0x27, 0xFF, 0xFF, 0x00, 0x00,   //   Logical Max (65535)
    0x75, 0x10,             //   Report Size (16)
    0x09, 0x56,             //   Usage (Scan Time)
    0x81, 0x02,             //   Input (Data,Var,Abs)
    0x85, 0x02,             //   Report ID (2)
    0x55, 0x00,             //   Unit Exponent (0)
    0x65, 0x00,             //   Unit (none)
    0x45, 0x00,             //   Physical Max (0)
    0x09, 0x55,             //   Usage (Contact Count Maximum)
    0x25, 0x0A,             //   Logical Max (10)
    0x75, 0x08,             //   Report Size (8)
    0x95, 0x01,             //   Report Count (1)
    0xB1, 0x02,             //   Feature (Data,Var,Abs)
    0xC0,                   // End Collection
  };
  ULONG  i;

  gDescLen = 0;
  DescPut (Head, sizeof (Head));
  for (i = 0; i < MAX_CONTACTS; i++) {
    DescPut (Finger, sizeof (Finger));
  }

  DescPut (Tail, sizeof (Tail));
}

// ---------------------------------------------------------------------------
//  MMIO／延遲
// ---------------------------------------------------------------------------
static __forceinline ULONG
SRd (
  _In_ PKT_CTX  c,
  _In_ ULONG    Off
  )
{
  return READ_REGISTER_ULONG ((volatile ULONG *)(c->Spi + Off));
}

static __forceinline VOID
SWr (
  _In_ PKT_CTX  c,
  _In_ ULONG    Off,
  _In_ ULONG    V
  )
{
  WRITE_REGISTER_ULONG ((volatile ULONG *)(c->Spi + Off), V);
}

static __forceinline ULONG
GRd (
  _In_ PKT_CTX  c,
  _In_ ULONG    Off
  )
{
  return READ_REGISTER_ULONG ((volatile ULONG *)(c->Gpio + Off));
}

static __forceinline VOID
GWr (
  _In_ PKT_CTX  c,
  _In_ ULONG    Off,
  _In_ ULONG    V
  )
{
  WRITE_REGISTER_ULONG ((volatile ULONG *)(c->Gpio + Off), V);
}

static VOID
SleepMs (
  _In_ ULONG  Ms
  )
{
  LARGE_INTEGER  t;

  t.QuadPart = -10000LL * (LONGLONG)Ms;
  KeDelayExecutionThread (KernelMode, FALSE, &t);
}

static ULONG
IrqLevel (
  _In_ PKT_CTX  c
  )
{
  return (GRd (c, G_DI_LO) >> G_IRQ_BIT) & 1u;
}

static VOID
ResetLow (
  _In_ PKT_CTX  c
  )
{
  GWr (c, G_DO_CLR_LO, 1u << G_RESET_BIT);
}

static VOID
ResetHigh (
  _In_ PKT_CTX  c
  )
{
  GWr (c, G_DO_SET_LO, 1u << G_RESET_BIT);
}

// ---------------------------------------------------------------------------
//  SPI6（spi-mt65xx PIO，照 KlimtTouchDxe v2.0）
// ---------------------------------------------------------------------------
static VOID
SpiPrepareMessage (
  _In_ PKT_CTX  c
  )
{
  ULONG  Cmd;

  Cmd  = SRd (c, SPI_CMD);
  Cmd |= 0xC0000u;
  Cmd &= ~(1u << 21);
  Cmd &= ~0x3300u;
  Cmd |= 0x3000u;
  Cmd &= ~0xC000u;
  Cmd &= ~0x80u;
  Cmd &= ~0x40u;
  Cmd &= ~0xC21u;
  SWr (c, SPI_CMD, Cmd);
  SWr (c, SPI_PAD_SEL, 1);
  SWr (c, SPI_MISC_5C, (SRd (c, SPI_MISC_5C) & ~0x3Fu) | 0x12u);
  Cmd  = SRd (c, SPI_CMD);
  Cmd &= ~(0x7Fu << CMD_TICKDLY_SH);
  Cmd |= CMD_TICKDLY << CMD_TICKDLY_SH;
  SWr (c, SPI_CMD, Cmd);
}

static VOID
SpiTransferSetup (
  _In_ PKT_CTX  c
  )
{
  SWr (c, SPI_CFG3, 0);
  SWr (c, SPI_CFG2, ((SCK_DIV - 1) << 16) | (SCK_DIV - 1));
  if ((SRd (c, SPI_CFG0) >> 16) == 0) {
    SWr (c, SPI_CFG0, (SRd (c, SPI_CFG0) & 0xFFFFu) | (((2 * SCK_DIV - 1) & 0xFFFFu) << 16));
  }

  SWr (c, SPI_CMD, SRd (c, SPI_CMD) & ~(CMD_FINISH_IE | CMD_PAUSE_IE));
}

static VOID CsLow (_In_ PKT_CTX c)  { SWr (c, SPI_CMD, SRd (c, SPI_CMD) | CMD_CS_KEEP); }
static VOID CsHigh (_In_ PKT_CTX c) { SWr (c, SPI_CMD, SRd (c, SPI_CMD) & ~CMD_CS_KEEP); }

static VOID
SpiUnprepare (
  _In_ PKT_CTX  c
  )
{
  SWr (c, SPI_CMD, SRd (c, SPI_CMD) | CMD_RST);
  SWr (c, SPI_CMD, SRd (c, SPI_CMD) & ~CMD_RST_BIT18_MASK);
}

static VOID SpiBegin (_In_ PKT_CTX c) { SpiPrepareMessage (c); CsLow (c); SpiTransferSetup (c); }
static VOID SpiEnd (_In_ PKT_CTX c)   { CsHigh (c); SpiUnprepare (c); }

static NTSTATUS
SpiChunk (
  _In_ PKT_CTX                       c,
  _In_reads_opt_ (Len) const UCHAR   *Tx,
  _Out_writes_opt_ (Len) UCHAR       *Rx,
  _In_ ULONG                         Len,
  _In_ BOOLEAN                       Resume
  )
{
  UCHAR  TxBuf[SPI_CHUNK];
  ULONG  Word;
  ULONG  Wait;
  ULONG  i;

  if ((Len == 0) || (Len > SPI_CHUNK)) {
    return STATUS_INVALID_PARAMETER;
  }

  RtlZeroMemory (TxBuf, sizeof (TxBuf));
  if (Tx != NULL) {
    RtlCopyMemory (TxBuf, Tx, Len);
  }

  SWr (c, SPI_CFG1, (SRd (c, SPI_CFG1) & 0xFFu) | ((Len - 1) << 16));
  SWr (c, SPI_PKT_HI, (Len - 1) >> 16);
  for (i = 0; i < Len; i += 4) {
    Word = (ULONG)TxBuf[i] | ((ULONG)TxBuf[i + 1] << 8) | ((ULONG)TxBuf[i + 2] << 16) | ((ULONG)TxBuf[i + 3] << 24);
    SWr (c, SPI_TX, Word);
  }

  SWr (c, SPI_CMD, SRd (c, SPI_CMD) | (Resume ? CMD_RESUME : CMD_ACT));
  for (Wait = 0; Wait < 200000; Wait++) {        // ~200 ms 上限（正常 < 100 µs）
    if (SRd (c, SPI_STATUS1) != 0) {
      break;
    }

    KeStallExecutionProcessor (1);
  }

  if (Wait == 200000) {
    return STATUS_IO_TIMEOUT;
  }

  (VOID)SRd (c, SPI_STATUS0);                    // 讀即清
  for (i = 0; i < Len; i += 4) {
    Word = SRd (c, SPI_RX);
    if (Rx != NULL) {
      Rx[i] = (UCHAR)Word;
      if (i + 1 < Len) Rx[i + 1] = (UCHAR)(Word >> 8);
      if (i + 2 < Len) Rx[i + 2] = (UCHAR)(Word >> 16);
      if (i + 3 < Len) Rx[i + 3] = (UCHAR)(Word >> 24);
    }
  }

  return STATUS_SUCCESS;
}

static NTSTATUS
SpiXfer (
  _In_ PKT_CTX                       c,
  _In_reads_opt_ (Len) const UCHAR   *Tx,
  _Out_writes_opt_ (Len) UCHAR       *Rx,
  _In_ ULONG                         Len
  )
{
  ULONG    Off;
  ULONG    This;
  BOOLEAN  First;

  First = TRUE;
  for (Off = 0; Off < Len; Off += This) {
    This = Len - Off;
    if (This > SPI_CHUNK) {
      This = SPI_CHUNK;
    }

    if (!NT_SUCCESS (SpiChunk (c, (Tx != NULL) ? &Tx[Off] : NULL, (Rx != NULL) ? &Rx[Off] : NULL, This, (BOOLEAN)!First))) {
      return STATUS_IO_TIMEOUT;
    }

    First = FALSE;
  }

  return STATUS_SUCCESS;
}

// ---------------------------------------------------------------------------
//  Goodix Berlin
// ---------------------------------------------------------------------------
static NTSTATUS
GdxRead (
  _In_ PKT_CTX                c,
  _In_ ULONG                  Addr,
  _Out_writes_ (Len) UCHAR    *Data,
  _In_ ULONG                  Len
  )
{
  UCHAR     Tx[8 + GDX_MAX_XFER];
  UCHAR     Rx[8 + GDX_MAX_XFER];
  NTSTATUS  s;

  if (Len > GDX_MAX_XFER) {
    return STATUS_INVALID_PARAMETER;
  }

  RtlZeroMemory (Tx, sizeof (Tx));
  Tx[0] = 0xF1;
  Tx[1] = (UCHAR)(Addr >> 24);
  Tx[2] = (UCHAR)(Addr >> 16);
  Tx[3] = (UCHAR)(Addr >> 8);
  Tx[4] = (UCHAR)Addr;
  Tx[5] = 0xFF;
  Tx[6] = 0xFF;
  Tx[7] = 0xFF;
  SpiBegin (c);
  s = SpiXfer (c, Tx, Rx, 8 + Len);
  SpiEnd (c);
  if (NT_SUCCESS (s)) {
    RtlCopyMemory (Data, &Rx[8], Len);
  }

  return s;
}

static NTSTATUS
GdxReadSplit (
  _In_ PKT_CTX                c,
  _In_ ULONG                  Addr,
  _Out_writes_ (Len) UCHAR    *Data,
  _In_ ULONG                  Len
  )
{
  ULONG  Off;
  ULONG  N;

  for (Off = 0; Off < Len; Off += N) {
    N = Len - Off;
    if (N > GDX_SPLIT) {
      N = GDX_SPLIT;
    }

    if (!NT_SUCCESS (GdxRead (c, Addr + Off, Data + Off, N))) {
      return STATUS_IO_TIMEOUT;
    }
  }

  return STATUS_SUCCESS;
}

static NTSTATUS
GdxWrite (
  _In_ PKT_CTX                     c,
  _In_ ULONG                       Addr,
  _In_reads_opt_ (Len) const UCHAR *Data,
  _In_ ULONG                       Len
  )
{
  UCHAR     Tx[5 + GDX_MAX_XFER];
  NTSTATUS  s;

  if (Len > GDX_MAX_XFER) {
    return STATUS_INVALID_PARAMETER;
  }

  RtlZeroMemory (Tx, sizeof (Tx));
  Tx[0] = 0xF0;
  Tx[1] = (UCHAR)(Addr >> 24);
  Tx[2] = (UCHAR)(Addr >> 16);
  Tx[3] = (UCHAR)(Addr >> 8);
  Tx[4] = (UCHAR)Addr;
  if ((Data != NULL) && (Len > 0)) {
    RtlCopyMemory (&Tx[5], Data, Len);
  }

  SpiBegin (c);
  s = SpiXfer (c, Tx, NULL, 5 + Len);
  SpiEnd (c);
  return s;
}

static BOOLEAN
GdxConfirm (
  _In_ PKT_CTX  c
  )
{
  UCHAR  W[8];
  UCHAR  R[8];
  ULONG  t;

  RtlFillMemory (W, sizeof (W), 0xAA);
  for (t = 0; t < 3; t++) {
    RtlZeroMemory (R, sizeof (R));
    if (NT_SUCCESS (GdxWrite (c, GDX_ADDR_CONFIRM, W, sizeof (W))) &&
        NT_SUCCESS (GdxRead (c, GDX_ADDR_CONFIRM, R, sizeof (R))) && (RtlCompareMemory (W, R, sizeof (W)) == sizeof (W)))
    {
      return TRUE;
    }

    SleepMs (1);
  }

  return FALSE;
}

static NTSTATUS
GdxSendCmd (
  _In_ PKT_CTX                         c,
  _In_ UCHAR                           Cmd,
  _In_reads_opt_ (DataLen) const UCHAR *Data,
  _In_ ULONG                           DataLen
  )
{
  UCHAR   Buf[16];
  UCHAR   Ack[16];
  USHORT  Sum;
  ULONG   Len;
  ULONG   i;
  ULONG   Round;
  ULONG   Poll;

  if ((DataLen > sizeof (Buf) - 6) || ((DataLen != 0) && (Data == NULL))) {
    return STATUS_INVALID_PARAMETER;
  }

  if ((c->CmdAddr < 0x10000) || (c->CmdAddr > 0x1FFFF)) {
    return STATUS_INVALID_PARAMETER;
  }

  Len = 4 + DataLen;
  RtlZeroMemory (Buf, sizeof (Buf));
  Buf[2] = (UCHAR)Len;
  Buf[3] = Cmd;
  for (i = 0; i < DataLen; i++) {
    Buf[4 + i] = Data[i];
  }

  Sum = 0;
  for (i = 2; i < Len; i++) {
    Sum = (USHORT)(Sum + Buf[i]);
  }

  Buf[Len]     = (UCHAR)Sum;
  Buf[Len + 1] = (UCHAR)(Sum >> 8);
  for (Round = 1; Round <= 6; Round++) {
    if (!NT_SUCCESS (GdxWrite (c, c->CmdAddr, Buf, sizeof (Buf)))) {
      return STATUS_DEVICE_DATA_ERROR;
    }

    for (Poll = 0; Poll < 6; Poll++) {
      if (!NT_SUCCESS (GdxRead (c, c->CmdAddr, Ack, sizeof (Ack)))) {
        return STATUS_DEVICE_DATA_ERROR;
      }

      if (Ack[1] == 0x80) {
        SleepMs (10);
        return STATUS_SUCCESS;
      }

      if ((Ack[1] & ~0x02) != 0) {
        if (Ack[1] == 0x03) {
          SleepMs (10);
        }

        SleepMs (1);
        break;                                   // 非忙碌錯誤碼 → 重送
      }

      SleepMs (1);                               // 0 或 2：忙，再讀
    }
  }

  return STATUS_IO_TIMEOUT;
}

static NTSTATUS
TouchModeCoord (
  _In_ PKT_CTX  c
  )
{
  UCHAR     Z;
  UCHAR     D[2];
  NTSTATUS  s1;
  NTSTATUS  s2;

  Z = 0;
  if ((c->FrameAddr >= 0x10000) && (c->FrameAddr <= 0x1FFFF)) {
    (VOID)GdxWrite (c, c->FrameAddr, &Z, 1);    // 清一次原始幀區
    SleepMs (2);
  }

  D[0] = 0x01;
  D[1] = 0x00;
  s1   = GdxSendCmd (c, 0x90, D, 2);            // touch raw 關
  D[0] = 0x01;
  s2   = GdxSendCmd (c, 0x91, D, 1);            // touch coord 開
  (VOID)GdxWrite (c, c->TouchDataAddr, &Z, 1);  // 同步清除 touch 區
  return !NT_SUCCESS (s1) ? s1 : s2;
}

static NTSTATUS
ReadTouchDataAddr (
  _In_ PKT_CTX  c
  )
{
  PUCHAR  Info;
  ULONG   Len;
  ULONG   Pos;
  ULONG   g;
  ULONG   Ta;
  USHORT  Sum;
  USHORT  Tail;

  Info = c->IcInfo;
  if (!NT_SUCCESS (GdxRead (c, GDX_ADDR_ICINFO, Info, 2))) {
    return STATUS_IO_TIMEOUT;
  }

  Len = (ULONG)Info[0] | ((ULONG)Info[1] << 8);
  if ((Len < 0x50) || (Len > 0x400)) {
    return STATUS_DEVICE_DATA_ERROR;
  }

  if (!NT_SUCCESS (GdxReadSplit (c, GDX_ADDR_ICINFO, Info, Len))) {
    return STATUS_IO_TIMEOUT;
  }

  Sum = 0;
  for (g = 0; g < Len - 2; g++) {
    Sum = (USHORT)(Sum + Info[g]);
  }

  Tail = (USHORT)(Info[Len - 2] | (Info[Len - 1] << 8));
  if (Sum != Tail) {
    return STATUS_CRC_ERROR;
  }

  Pos = 2 + 16 + 10 + 4;
  for (g = 0; (g < 5) && (Pos < Len); g++) {
    Pos += 1 + (ULONG)Info[Pos] * 2;
  }

  if (Pos + 48 > Len) {
    return STATUS_DEVICE_DATA_ERROR;
  }

  Ta           = (ULONG)Info[Pos + 44] | ((ULONG)Info[Pos + 45] << 8) | ((ULONG)Info[Pos + 46] << 16) | ((ULONG)Info[Pos + 47] << 24);
  c->CmdAddr   = (ULONG)Info[Pos + 0] | ((ULONG)Info[Pos + 1] << 8) | ((ULONG)Info[Pos + 2] << 16) | ((ULONG)Info[Pos + 3] << 24);
  c->FrameAddr = (ULONG)Info[Pos + 24] | ((ULONG)Info[Pos + 25] << 8) | ((ULONG)Info[Pos + 26] << 16) | ((ULONG)Info[Pos + 27] << 24);
  if ((Ta < 0x10000) || (Ta > 0x1FFFF)) {
    return STATUS_DEVICE_DATA_ERROR;
  }

  c->TouchDataAddr = Ta;
  return STATUS_SUCCESS;
}

static BOOLEAN
Bringup (
  _In_ PKT_CTX  c
  )
{
  NTSTATUS  s;

  SpiPrepareMessage (c);
  SpiTransferSetup (c);
  SpiUnprepare (c);
  c->Bringups++;
  if (!GdxConfirm (c)) {
    c->State = 1;
    DbgPrintEx (DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "KlimtTouch: dev_confirm failed\n");
    return FALSE;
  }

  s = ReadTouchDataAddr (c);
  if (!NT_SUCCESS (s)) {
    c->State      = 2;
    c->LastStatus = (ULONG)s;
    DbgPrintEx (DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "KlimtTouch: ic info %08x\n", s);
    return FALSE;
  }

  s             = TouchModeCoord (c);
  c->LastStatus = (ULONG)s;
  //
  // v0.2r（審查修正 W01）：座標模式指令失敗只記錄（State=4），照常輪詢——與實機驗證過的 UEFI KlimtTouchDxe v2.0
  // 一致（"MODE coord switch FAIL -> polling anyway (watchdog re-arm)"）：UEFI 交接前已切過座標模式，且 IC 重置後
  // 預設即回報座標；若此處回 FALSE，ACK 稍有異狀觸控就永遠不會開始。IC 若真的停在 HTC，由 INT 看門狗重切。
  //
  c->State = NT_SUCCESS (s) ? 3 : 4;
  DbgPrintEx (DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "KlimtTouch: ready tda=%x cmd=%x frame=%x coord=%08x\n", c->TouchDataAddr,
              c->CmdAddr, c->FrameAddr, s);
  c->PollFail  = 0;
  c->IntLowRun = 0;
  c->CsBadRun  = 0;
  return TRUE;
}

// ---------------------------------------------------------------------------
//  HID 回報
// ---------------------------------------------------------------------------
static BOOLEAN
SendHidFrame (
  _In_ PKT_CTX c,
  _Inout_ KT_HID_INPUT *r
  )
{
  HID_XFER_PACKET p;
  NTSTATUS s;
  ULONG i;
  USHORT Mask;
  ULONGLONG ScanTicks;

  r->ReportId = 1;
  ScanTicks = KeQueryInterruptTime () / 1000;
  if (ScanTicks <= c->LastScanTime) {
    ScanTicks = c->LastScanTime + 1;
  }
  r->ScanTime = (USHORT)ScanTicks;
  p.reportBuffer = (PUCHAR)r;
  p.reportBufferLen = sizeof (*r);
  p.reportId = 1;
  s = VhfReadReportSubmit (c->Vhf, &p);
  if (!NT_SUCCESS (s)) {
    c->LastStatus = (ULONG)s;
    c->Fails++;
    return FALSE;
  }
  Mask = 0;
  for (i = 0; i < r->Count; i++) {
    if (r->C[i].Tip) {
      Mask |= (USHORT)(1u << r->C[i].Id);
      c->PrevX[r->C[i].Id] = r->C[i].X;
      c->PrevY[r->C[i].Id] = r->C[i].Y;
    }
  }
  c->PrevMask = Mask;
  c->LastScanTime = ScanTicks;
  c->Touches++;
  return TRUE;
}

static BOOLEAN
SubmitReport (
  _In_ PKT_CTX c,
  _In_ const UCHAR *Buf,
  _In_ ULONG Points
  )
{
  KT_HID_INPUT r;
  USHORT Now;
  ULONG n, i, Removed;
  UCHAR Id;
  const UCHAR *Pt;

  if (Points > MAX_CONTACTS) {
    c->Fails++;
    return TRUE;  // Invalid hardware packet: discard, do not alter HID state.
  }
  Now = 0;
  for (i = 0; i < Points; i++) {
    Id = (UCHAR)(Buf[GDX_EVT_HEAD + i * GDX_EVT_PT_BYTES] >> 4);
    if ((Now & (1u << Id)) != 0) {
      c->Fails++;
      return TRUE;  // A contact ID must be unique within a frame.
    }
    Now |= (USHORT)(1u << Id);
  }
  Removed = 0;
  for (i = 0; i < 16; i++) {
    if ((c->PrevMask & (1u << i)) && !(Now & (1u << i))) {
      Removed++;
    }
  }
  if (Points + Removed > MAX_CONTACTS) {
    // End departed contacts before admitting new contacts into the ten slots.
    // Include continuing contacts so this is a complete parallel-mode frame.
    RtlZeroMemory (&r, sizeof (r));
    n = 0;
    for (i = 0; i < 16; i++) {
      if ((c->PrevMask & (1u << i)) != 0) {
        r.C[n].Tip = (UCHAR)((Now >> i) & 1u);
        r.C[n].Id = (UCHAR)i;
        r.C[n].X = c->PrevX[i];
        r.C[n].Y = c->PrevY[i];
        n++;
      }
    }
    r.Count = (UCHAR)n;
    if (!SendHidFrame (c, &r)) {
      return FALSE;
    }
  }
  RtlZeroMemory (&r, sizeof (r));
  n = 0;
  for (i = 0; i < Points; i++) {
    Pt = &Buf[GDX_EVT_HEAD + i * GDX_EVT_PT_BYTES];
    r.C[n].Tip = 1;
    r.C[n].Id = (UCHAR)(Pt[0] >> 4);
    r.C[n].X = (USHORT)(Pt[2] | (Pt[3] << 8));
    r.C[n].Y = (USHORT)(Pt[4] | (Pt[5] << 8));
    if (r.C[n].X >= TP_MAX_X) { r.C[n].X = TP_MAX_X - 1; }
    if (r.C[n].Y >= TP_MAX_Y) { r.C[n].Y = TP_MAX_Y - 1; }
    n++;
  }
  for (i = 0; i < 16; i++) {
    if ((c->PrevMask & (1u << i)) && !(Now & (1u << i))) {
      r.C[n].Tip = 0;
      r.C[n].Id = (UCHAR)i;
      r.C[n].X = c->PrevX[i];
      r.C[n].Y = c->PrevY[i];
      n++;
    }
  }
  if (n == 0) { return TRUE; }
  r.Count = (UCHAR)n;
  return SendHidFrame (c, &r);
}

static VOID
PollFailed (_In_ PKT_CTX c)
{
  c->Fails++;
  if (++c->PollFail >= POLL_FAIL_LIMIT) {
    c->Ready = FALSE;
  }
}

// ---------------------------------------------------------------------------
//  一輪輪詢（照 KlimtTouchDxe v2.0 OnPoll）
// ---------------------------------------------------------------------------
static BOOLEAN
CsRetry (
  _In_ PKT_CTX  c
  )
{
  c->CsBadRun++;
  if (c->CsBadRun < 3) {
    return TRUE;                                 // 不清、下輪重讀
  }

  c->CsBadRun = 0;
  return FALSE;                                  // 放棄這筆、照常清
}

static VOID
PollOnce (
  _In_ PKT_CTX  c
  )
{
  PUCHAR   Buf;
  UCHAR    St;
  UCHAR    Zero;
  ULONG    IntLvl;
  ULONG    Points;
  ULONG    Need;
  ULONG    i;
  USHORT   Sum;
  BOOLEAN  Drop;
  BOOLEAN  DoTouch;

  if (c->Pending) {
    c->Pending = !SubmitReport (c, c->Evt, c->PendingPoints);
    return;  // Keep the ACKed frame intact until VHF accepts it.
  }
  Buf     = c->Evt;
  Points  = 0;
  Drop    = FALSE;
  DoTouch = FALSE;
  IntLvl  = IrqLevel (c);
  if (!NT_SUCCESS (GdxRead (c, c->TouchDataAddr, Buf, GDX_EVT_HEAD + 2 * GDX_EVT_PT_BYTES))) {
    PollFailed (c);

    return;
  }

  St          = Buf[0];
  if ((St == 0) && (IntLvl != 0)) {
    c->PollFail = 0;
    c->IntLowRun = 0;
    c->CsBadRun  = 0;
    return;
  }

  if (St == 0) {
    c->IntLowRun++;
    if ((c->IntLowRun >= 100) && (c->Rearm < 3)) {   // INT 一直低卻無事件：IC 退回 HTC → 重切座標模式
      c->Rearm++;
      c->IntLowRun = 0;
      c->LastStatus = (ULONG)TouchModeCoord (c);   // v0.2r：失敗只記錄，不中斷輪詢（最多 3 次，見 Rearm）
      return;
    }
  } else {
    c->IntLowRun = 0;
    Sum          = 0;
    for (i = 0; i < 6; i++) {
      Sum = (USHORT)(Sum + Buf[i]);
    }

    if (Sum != (USHORT)(Buf[6] | (Buf[7] << 8))) {
      if (CsRetry (c)) {
        return;
      }

      Drop = TRUE;
    }
  }

  if (!Drop && ((St & 0x80) != 0)) {
    Points = Buf[2] & 0x0F;
    if (Points > GDX_EVT_MAX_PT) {
      Drop   = TRUE;
      Points = 0;
    }

    Need = GDX_EVT_HEAD + Points * GDX_EVT_PT_BYTES + 2;
    if (!Drop && (Need > 24) && !NT_SUCCESS (GdxReadSplit (c, c->TouchDataAddr + 24, Buf + 24, Need - 24))) {
      PollFailed (c);
      return;                                    // 補讀失敗：不清、下輪重讀
    }

    if (!Drop && (Points > 0)) {
      Sum = 0;
      for (i = 0; i < Points * GDX_EVT_PT_BYTES; i++) {
        Sum = (USHORT)(Sum + Buf[GDX_EVT_HEAD + i]);
      }

      if (Sum != (USHORT)(Buf[GDX_EVT_HEAD + Points * GDX_EVT_PT_BYTES] | (Buf[GDX_EVT_HEAD + Points * GDX_EVT_PT_BYTES + 1] << 8))) {
        if (CsRetry (c)) {
          return;
        }

        Drop = TRUE;
      }
    }

    if (!Drop) {
      c->CsBadRun = 0;
      DoTouch     = TRUE;
    }
  } else if (!Drop && (St != 0)) {
    c->CsBadRun = 0;
  }

  Zero = 0;
  if (!NT_SUCCESS (GdxWrite (c, c->TouchDataAddr, &Zero, 1))) {   // ACK 失敗 → 下輪重讀同一筆
    PollFailed (c);
    return;
  }

  c->PollFail = 0;
  if (DoTouch) {
    c->PendingPoints = Points;
    c->Pending = !SubmitReport (c, Buf, Points);
  }

  if (!Drop && ((St & 0x40) != 0) && ((St & 0x80) == 0) && (Buf[2] == 3) && (c->ReqReset < 3)) {
    c->ReqReset++;                               // IC 要求重置 → reset 後重切座標模式
    ResetLow (c);
    SleepMs (2);
    ResetHigh (c);
    SleepMs (100);
    c->Ready = FALSE;  // Release HID contacts and revalidate IC info next time.
  }
}

//
// 診斷：每 5 s 把狀態寫到 HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\KLMT0001\0\Device Parameters（可離線 reg load 讀）
//
static VOID
SaveStatus (
  _In_ PKT_CTX  c
  )
{
  WDFKEY          k;
  UNICODE_STRING  n;

  if (!NT_SUCCESS (WdfDeviceOpenRegistryKey (c->Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &k))) {
    return;
  }

  RtlInitUnicodeString (&n, L"KtState");      (VOID)WdfRegistryAssignULong (k, &n, c->State);
  RtlInitUnicodeString (&n, L"KtLastStatus"); (VOID)WdfRegistryAssignULong (k, &n, c->LastStatus);
  RtlInitUnicodeString (&n, L"KtBringups");   (VOID)WdfRegistryAssignULong (k, &n, c->Bringups);
  RtlInitUnicodeString (&n, L"KtTouchAddr");  (VOID)WdfRegistryAssignULong (k, &n, c->TouchDataAddr);
  RtlInitUnicodeString (&n, L"KtCmdAddr");    (VOID)WdfRegistryAssignULong (k, &n, c->CmdAddr);
  RtlInitUnicodeString (&n, L"KtReports");    (VOID)WdfRegistryAssignULong (k, &n, c->Touches);
  RtlInitUnicodeString (&n, L"KtFails");      (VOID)WdfRegistryAssignULong (k, &n, c->Fails);
  RtlInitUnicodeString (&n, L"KtRearm");      (VOID)WdfRegistryAssignULong (k, &n, c->Rearm);
  RtlInitUnicodeString (&n, L"KtReqReset");   (VOID)WdfRegistryAssignULong (k, &n, c->ReqReset);
  RtlInitUnicodeString (&n, L"KtTicks");      (VOID)WdfRegistryAssignULong (k, &n, c->Ticks);
  WdfRegistryClose (k);
}

VOID
KtPollThread (
  _In_ PVOID  Context
  )
{
  PKT_CTX        c;
  LARGE_INTEGER  t;
  ULONG          Ms;

  c = (PKT_CTX)Context;
  for ( ; ; ) {
    if (!c->Ready) {
      c->Pending = FALSE;
      if (SubmitReport (c, c->Evt, 0)) {
        c->Ready = Bringup (c);
      }
    }

    if (c->Ready) {
      PollOnce (c);
    }

    c->Ticks++;
    if ((c->Ticks == 1) || ((c->Ticks % (c->Ready ? 500u : 5u)) == 0)) {   // 約每 5 s
      SaveStatus (c);
    }

    Ms         = c->Ready ? POLL_MS : RETRY_MS;
    t.QuadPart = -10000LL * (LONGLONG)Ms;
    if (KeWaitForSingleObject (&c->StopEvent, Executive, KernelMode, FALSE, &t) == STATUS_SUCCESS) {
      break;
    }
  }

  PsTerminateSystemThread (STATUS_SUCCESS);
}

// ---------------------------------------------------------------------------
//  VHF：feature report 2＝Contact Count Maximum
// ---------------------------------------------------------------------------
VOID
KtVhfGetFeature (
  _In_ PVOID             VhfClientContext,
  _In_ VHFOPERATIONHANDLE VhfOperationHandle,
  _In_opt_ PVOID         VhfOperationContext,
  _In_ PHID_XFER_PACKET  HidTransferPacket
  )
{
  NTSTATUS  s;

  UNREFERENCED_PARAMETER (VhfClientContext);
  UNREFERENCED_PARAMETER (VhfOperationContext);
  s = STATUS_INVALID_PARAMETER;
  if ((HidTransferPacket->reportId == 2) && (HidTransferPacket->reportBufferLen >= 2)) {
    HidTransferPacket->reportBuffer[0] = 2;
    HidTransferPacket->reportBuffer[1] = MAX_CONTACTS;
    s = STATUS_SUCCESS;
  }

  VhfAsyncOperationComplete (VhfOperationHandle, s);
}

// ---------------------------------------------------------------------------
//  WDF
// ---------------------------------------------------------------------------
NTSTATUS
KtPrepareHardware (
  _In_ WDFDEVICE     Device,
  _In_ WDFCMRESLIST  ResourcesRaw,
  _In_ WDFCMRESLIST  ResourcesTranslated
  )
{
  PKT_CTX                          c;
  ULONG                            i;
  ULONG                            nMem;
  PCM_PARTIAL_RESOURCE_DESCRIPTOR  d;
  VHF_CONFIG                       cfg;
  NTSTATUS                         s;

  UNREFERENCED_PARAMETER (ResourcesRaw);
  c    = KtGetCtx (Device);
  nMem = 0;
  for (i = 0; i < WdfCmResourceListGetCount (ResourcesTranslated); i++) {
    d = WdfCmResourceListGetDescriptor (ResourcesTranslated, i);
    if ((d == NULL) || (d->Type != CmResourceTypeMemory)) {
      continue;
    }

    if (nMem == 0) {
      c->SpiLen = d->u.Memory.Length;
      c->Spi    = (PUCHAR)MmMapIoSpaceEx (d->u.Memory.Start, c->SpiLen, PAGE_READWRITE | PAGE_NOCACHE);
    } else if (nMem == 1) {
      c->GpioLen = d->u.Memory.Length;
      c->Gpio    = (PUCHAR)MmMapIoSpaceEx (d->u.Memory.Start, c->GpioLen, PAGE_READWRITE | PAGE_NOCACHE);
    }

    nMem++;
  }

  if ((c->Spi == NULL) || (c->Gpio == NULL) || (c->SpiLen < 0x70) || (c->GpioLen < 0x204)) {
    DbgPrintEx (DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "KlimtTouch: resources missing (mem=%u)\n", nMem);
    return STATUS_DEVICE_CONFIGURATION_ERROR;
  }

  BuildDescriptor ();
  VHF_CONFIG_INIT (&cfg, WdfDeviceWdmGetDeviceObject (Device), gDescLen, gDesc);
  cfg.VhfClientContext               = c;
  cfg.VendorID                       = 0x27C6;   // Goodix
  cfg.ProductID                      = 0x9916;
  cfg.VersionNumber                  = 0x0001;
  cfg.EvtVhfAsyncOperationGetFeature = KtVhfGetFeature;
  s = VhfCreate (&cfg, &c->Vhf);
  if (!NT_SUCCESS (s)) {
    DbgPrintEx (DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "KlimtTouch: VhfCreate %08x\n", s);
    return s;
  }

  s = VhfStart (c->Vhf);
  if (!NT_SUCCESS (s)) {
    DbgPrintEx (DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "KlimtTouch: VhfStart %08x\n", s);
  }

  return s;
}

NTSTATUS
KtReleaseHardware (
  _In_ WDFDEVICE     Device,
  _In_ WDFCMRESLIST  ResourcesTranslated
  )
{
  PKT_CTX  c;

  UNREFERENCED_PARAMETER (ResourcesTranslated);
  c = KtGetCtx (Device);
  if (c->Vhf != NULL) {
    VhfDelete (c->Vhf, TRUE);
    c->Vhf = NULL;
  }

  if (c->Spi != NULL) {
    MmUnmapIoSpace (c->Spi, c->SpiLen);
    c->Spi = NULL;
  }

  if (c->Gpio != NULL) {
    MmUnmapIoSpace (c->Gpio, c->GpioLen);
    c->Gpio = NULL;
  }

  return STATUS_SUCCESS;
}

NTSTATUS
KtD0Entry (
  _In_ WDFDEVICE               Device,
  _In_ WDF_POWER_DEVICE_STATE  PreviousState
  )
{
  PKT_CTX            c;
  HANDLE             h;
  OBJECT_ATTRIBUTES  oa;
  NTSTATUS           s;

  UNREFERENCED_PARAMETER (PreviousState);
  c        = KtGetCtx (Device);
  c->Ready = FALSE;
  KeClearEvent (&c->StopEvent);
  InitializeObjectAttributes (&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
  s = PsCreateSystemThread (&h, THREAD_ALL_ACCESS, &oa, NULL, NULL, KtPollThread, c);
  if (!NT_SUCCESS (s)) {
    return s;
  }

  s = ObReferenceObjectByHandle (h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&c->Thread, NULL);
  if (!NT_SUCCESS (s)) {
    KeSetEvent (&c->StopEvent, 0, FALSE);
    // Retain the handle until the worker has stopped touching MMIO/context.
    (VOID)ZwWaitForSingleObject (h, FALSE, NULL);
    ZwClose (h);
    c->Thread = NULL;
    return s;
  }
  ZwClose (h);
  return STATUS_SUCCESS;
}

NTSTATUS
KtD0Exit (
  _In_ WDFDEVICE               Device,
  _In_ WDF_POWER_DEVICE_STATE  TargetState
  )
{
  PKT_CTX  c;

  UNREFERENCED_PARAMETER (TargetState);
  c = KtGetCtx (Device);
  KeSetEvent (&c->StopEvent, 0, FALSE);
  if (c->Thread != NULL) {
    KeWaitForSingleObject (c->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject (c->Thread);
    c->Thread = NULL;
  }
  c->Pending = FALSE;
  (VOID)SubmitReport (c, c->Evt, 0);
  return STATUS_SUCCESS;
}

NTSTATUS
KtDeviceAdd (
  _In_ WDFDRIVER        Driver,
  _Inout_ PWDFDEVICE_INIT DeviceInit
  )
{
  WDF_PNPPOWER_EVENT_CALLBACKS  pnp;
  WDF_OBJECT_ATTRIBUTES         attr;
  WDFDEVICE                     dev;
  PKT_CTX                       c;
  NTSTATUS                      s;

  UNREFERENCED_PARAMETER (Driver);
  WDF_PNPPOWER_EVENT_CALLBACKS_INIT (&pnp);
  pnp.EvtDevicePrepareHardware = KtPrepareHardware;
  pnp.EvtDeviceReleaseHardware = KtReleaseHardware;
  pnp.EvtDeviceD0Entry         = KtD0Entry;
  pnp.EvtDeviceD0Exit          = KtD0Exit;
  WdfDeviceInitSetPnpPowerEventCallbacks (DeviceInit, &pnp);
  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE (&attr, KT_CTX);
  s = WdfDeviceCreate (&DeviceInit, &attr, &dev);
  if (!NT_SUCCESS (s)) {
    return s;
  }

  c         = KtGetCtx (dev);
  c->Device = dev;
  KeInitializeEvent (&c->StopEvent, NotificationEvent, FALSE);
  return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry (
  _In_ PDRIVER_OBJECT   DriverObject,
  _In_ PUNICODE_STRING  RegistryPath
  )
{
  WDF_DRIVER_CONFIG  cfg;

  WDF_DRIVER_CONFIG_INIT (&cfg, KtDeviceAdd);
  return WdfDriverCreate (DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
