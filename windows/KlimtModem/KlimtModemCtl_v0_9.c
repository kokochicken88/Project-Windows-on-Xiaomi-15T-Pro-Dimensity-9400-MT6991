// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2027 Ko_KO_CHICKEN
//
// KlimtModemCtl_v0_9.c - the door for the phone side program: state, one SMS to send, and the file of received SMS.
//
// 簡訊內容與號碼只在這裡、數據機核心與 sms_in.txt 之間走，不進記錄檔。
// 一次只收一則；60 秒內輪不到就丟掉並回報失敗，不會隔很久才突然送出去。
//
#include "KlimtModemOs_v0_9.h"
#include "KlimtModemNet_v0_9.h"

#define KC_DIR      L"\\SystemRoot\\KlimtModem"
#define KC_SMS_DIR  L"\\SystemRoot\\KlimtModem\\sms"
#define KC_WAIT_MS  60000U
#define KC_CALL_MS  10000U                         // 一般號碼等這麼久就不撥了；緊急號碼等 60 秒

static struct {
  KSPIN_LOCK  Lock;
  KMC_STATUS  St;
  UINT32      StAt;
  UINT32      Id;                                  // 排隊中的那一則；0＝沒有
  UINT32      At;
  UINT32      Len;
  UINT32      Taken;                               // 主執行緒拿走的那一則；狀態還沒更新前，算正在送
  UINT32      Gone;                                // 等太久丟掉的那一則
  BOOLEAN     Off;
  KMC_CALL    Ca;                                  // 排隊中的撥號、接聽或掛斷；Id 0＝沒有
  UINT32      CaAt;
  UINT32      CaLate;                              // 等太久、沒有撥的那一個
  CHAR8       Tone[16];
  UINT32      ToneN;
  CHAR8       Hex[KMC_HEX_MAX];
} c;

VOID
KcInit (VOID)
{
  KeInitializeSpinLock (&c.Lock);
  c.Off = TRUE;                                    // 服務開始回報狀態才收
}

VOID
KcStopped (VOID)
{
  KIRQL  q;

  KeAcquireSpinLock (&c.Lock, &q);
  c.Off = TRUE;
  c.Id  = 0;
  c.ToneN = 0;
  RtlZeroMemory (&c.Ca, sizeof (c.Ca));
  RtlZeroMemory (&c.St, sizeof (c.St));
  RtlZeroMemory (c.Hex, sizeof (c.Hex));
  KeReleaseSpinLock (&c.Lock, q);
}

BOOLEAN
KpImsWanted (VOID)
{
  return (BOOLEAN)(KmGet (L"Ims", 1) != 0);
}

VOID
KpCtlStatus (const KMC_STATUS *S)
{
  KIRQL   q;
  UINT32  t = KpMs ();

  KeAcquireSpinLock (&c.Lock, &q);
  c.St   = *S;
  c.StAt = t;
  c.Off  = FALSE;
  if (S->TxId == c.Taken) {
    c.Taken = 0;
  }

  KeReleaseSpinLock (&c.Lock, q);
}

/* 要拿著鎖。 */
static VOID
KcExpire (UINT32 t)
{
  if ((c.Id != 0) && (t - c.At >= KC_WAIT_MS)) {
    c.Gone = c.Id;
    c.Id   = 0;
    RtlZeroMemory (c.Hex, sizeof (c.Hex));
  }

  if ((c.Ca.Id != 0) && (t - c.CaAt >= (KmcIsEcc (c.Ca.Num) ? KC_WAIT_MS : KC_CALL_MS))) {
    c.CaLate = (c.Ca.Act == KMC_ACT_DIAL) ? c.Ca.Id : 0;
    RtlZeroMemory (&c.Ca, sizeof (c.Ca));
  }
}

BOOLEAN
KpCallTake (UINT32 *Id, UINT32 *Act, CHAR8 *Num)
{
  KIRQL    q;
  BOOLEAN  r = TRUE;
  UINT32   i;

  KeAcquireSpinLock (&c.Lock, &q);
  KcExpire (KpMs ());
  if (c.Ca.Id != 0) {
    *Id  = c.Ca.Id;
    *Act = c.Ca.Act;
    RtlCopyMemory (Num, c.Ca.Num, KMC_NUM_MAX);
    RtlZeroMemory (&c.Ca, sizeof (c.Ca));
  } else if (c.ToneN != 0) {
    *Id    = 1;
    *Act   = KMC_ACT_TONE;
    Num[0] = c.Tone[0];
    Num[1] = 0;
    c.ToneN--;
    for (i = 0; i < c.ToneN; i++) {
      c.Tone[i] = c.Tone[i + 1];
    }
  } else {
    r = FALSE;
  }

  KeReleaseSpinLock (&c.Lock, q);
  return r;
}

/* 號碼只能有數字，開頭可以有一個 +。* 和 # 開頭的是服務代碼（改轉接、查機身號碼），這裡不收。 */
static BOOLEAN
KcNumber (const CHAR8 *N)
{
  UINT32  i;
  UINT32  d = 0;

  for (i = 0; (i < KMC_NUM_MAX) && (N[i] != 0); i++) {
    if ((N[i] >= '0') && (N[i] <= '9')) {
      d++;
    } else if ((N[i] != '+') || (i != 0)) {
      return FALSE;
    }
  }

  return (BOOLEAN)((i < KMC_NUM_MAX) && (d != 0) && (d <= 20));
}

static NTSTATUS
KcCall (const KMC_CALL *w, UINT32 t)
{
  NTSTATUS  s = STATUS_SUCCESS;
  KIRQL     q;
  BOOLEAN   e;
  CHAR8     k = w->Num[0];

  if ((w->Act < KMC_ACT_DIAL) || (w->Act > KMC_ACT_TONE) || ((w->Act == KMC_ACT_DIAL) && !KcNumber (w->Num)) ||
      ((w->Act == KMC_ACT_TONE) && !(((k >= '0') && (k <= '9')) || (k == '*') || (k == '#')))) {
    return STATUS_INVALID_PARAMETER;
  }

  e = (BOOLEAN)((w->Act == KMC_ACT_DIAL) && KmcIsEcc (w->Num));
  KeAcquireSpinLock (&c.Lock, &q);
  KcExpire (t);
  if (w->Act == KMC_ACT_TONE) {
    if (c.Off || (c.St.Call != KMC_CALL_ACTIVE) || (c.ToneN >= sizeof (c.Tone))) {
      s = STATUS_DEVICE_BUSY;
    } else {
      c.Tone[c.ToneN++] = k;
    }
  } else if (c.Off && !e) {
    s = STATUS_DEVICE_NOT_READY;                   // 緊急號碼照收：驅動一接手就撥
  } else if ((w->Act == KMC_ACT_DIAL) && !e && ((c.Ca.Id != 0) || (c.St.CallN != 0) || (c.St.Call == KMC_CALL_WAIT))) {
    s = STATUS_DEVICE_BUSY;
  } else if ((w->Act == KMC_ACT_ANSWER) && (c.Ca.Id != 0)) {
    s = STATUS_DEVICE_BUSY;
  } else {
    c.Ca     = *w;                                 // 掛斷會蓋掉還沒撥的；緊急號碼會蓋掉任何一個
    c.CaAt   = t;
    c.CaLate = 0;
  }

  KeReleaseSpinLock (&c.Lock, q);
  return s;
}

BOOLEAN
KpSmsBusy (VOID)
{
  KIRQL    q;
  BOOLEAN  r;

  KeAcquireSpinLock (&c.Lock, &q);
  KcExpire (KpMs ());
  r = (BOOLEAN)(c.Id != 0);
  KeReleaseSpinLock (&c.Lock, q);
  return r;
}

BOOLEAN
KpSmsTake (UINT32 *Id, UINT32 *TpduLen, CHAR8 *Hex)
{
  KIRQL    q;
  BOOLEAN  r;

  KeAcquireSpinLock (&c.Lock, &q);
  KcExpire (KpMs ());
  r = (BOOLEAN)(c.Id != 0);
  if (r) {
    *Id      = c.Id;
    *TpduLen = c.Len;
    RtlCopyMemory (Hex, c.Hex, sizeof (c.Hex));
    RtlZeroMemory (c.Hex, sizeof (c.Hex));
    c.Taken = c.Id;
    c.Id    = 0;
  }

  KeReleaseSpinLock (&c.Lock, q);
  return r;
}

static INT32
KcNib (CHAR8 h)
{
  return ((h >= '0') && (h <= '9')) ? h - '0' : ((h >= 'A') && (h <= 'F')) ? h - 'A' + 10 : -1;
}

/* 格式不對的一律不收：只有「送一則簡訊」這一種東西能從這裡進去。回傳 TPDU 的長度，0＝不收。 */
static UINT32
KcCheck (const CHAR8 *H)
{
  UINT32  n;
  UINT32  d;

  for (n = 0; (n < KMC_HEX_MAX) && (H[n] != 0); n++) {
    if (KcNib (H[n]) < 0) {
      return 0;
    }
  }

  // 00 服務中心用卡上的；01/11/21/31：SUBMIT、不帶表頭；TP-MR；號碼位數
  if ((n >= KMC_HEX_MAX) || ((n & 1) != 0) || (n < 20) || (H[0] != '0') || (H[1] != '0') || ((KcNib (H[3]) & 3) != 1)) {
    return 0;
  }

  d = (UINT32)(KcNib (H[6]) * 16 + KcNib (H[7]));
  if ((d == 0) || (d > 20)) {
    return 0;
  }

  return n / 2 - 1;
}

NTSTATUS
KcIoctl (PIRP Irp)
{
  PIO_STACK_LOCATION  sp  = IoGetCurrentIrpStackLocation (Irp);
  PVOID               b   = Irp->AssociatedIrp.SystemBuffer;
  ULONG               in  = sp->Parameters.DeviceIoControl.InputBufferLength;
  ULONG               out = sp->Parameters.DeviceIoControl.OutputBufferLength;
  ULONG               inf = 0;
  NTSTATUS            s   = STATUS_INVALID_DEVICE_REQUEST;
  KMC_STATUS          *r;
  const KMC_SEND      *w;
  UINT32              t = KpMs ();
  UINT32              n;
  KIRQL               q;

  if (sp->Parameters.DeviceIoControl.IoControlCode == IOCTL_KMC_STATUS) {
    s = STATUS_BUFFER_TOO_SMALL;
    if ((b != NULL) && (out >= sizeof (KMC_STATUS))) {
      r = (KMC_STATUS *)b;
      KeAcquireSpinLock (&c.Lock, &q);
      KcExpire (t);
      *r       = c.St;
      r->Size  = sizeof (*r);
      r->AgeMs = c.Off ? 0 : t - c.StAt;
      if (c.Id != 0) {
        r->TxId     = c.Id;
        r->TxResult = KMC_TX_WAITING;
        r->TxError  = 0;
      } else if (c.Taken != 0) {
        r->TxId     = c.Taken;
        r->TxResult = c.Off ? KMC_TX_UNKNOWN : KMC_TX_SENDING;
        r->TxError  = 0;
      } else if (c.Gone != 0) {
        r->TxId     = c.Gone;
        r->TxResult = KMC_TX_FAILED;
        r->TxError  = 0;
      }

      if ((c.Ca.Id != 0) && (c.Ca.Act == KMC_ACT_DIAL)) {
        r->Call    = KMC_CALL_WAIT;
        r->CallReq = c.Ca.Id;
        RtlCopyMemory (r->CallNum, c.Ca.Num, KMC_NUM_MAX);
      } else if ((c.CaLate != 0) && (r->CallN == 0)) {
        r->Call      = KMC_CALL_LATE;
        r->CallReq   = c.CaLate;
        r->CallCause = 0;
      }

      KeReleaseSpinLock (&c.Lock, q);
      inf = sizeof (*r);
      s   = STATUS_SUCCESS;
    }
  } else if (sp->Parameters.DeviceIoControl.IoControlCode == IOCTL_KMC_SEND) {
    s = STATUS_INVALID_PARAMETER;
    w = (const KMC_SEND *)b;
    if ((b != NULL) && (in == sizeof (KMC_SEND)) && (w->Size == sizeof (KMC_SEND)) && (w->Id != 0)) {
      n = KcCheck (w->Hex);
      if (n != 0) {
        KeAcquireSpinLock (&c.Lock, &q);
        KcExpire (t);
        if (c.Off) {
          s = STATUS_DEVICE_NOT_READY;
        } else if ((c.Id != 0) || (c.Taken != 0) || (c.St.TxResult == KMC_TX_SENDING)) {
          s = STATUS_DEVICE_BUSY;
        } else {
          c.Id   = w->Id;
          c.At   = t;
          c.Len  = n;
          c.Gone = 0;
          RtlCopyMemory (c.Hex, w->Hex, sizeof (c.Hex));
          s = STATUS_SUCCESS;
        }

        KeReleaseSpinLock (&c.Lock, q);
        if (NT_SUCCESS (s)) {
          KeSetEvent (&gKmWake, IO_NO_INCREMENT, FALSE);
        }
      }
    }
  } else if (sp->Parameters.DeviceIoControl.IoControlCode == IOCTL_KMC_CALL) {
    s = STATUS_INVALID_PARAMETER;
    if ((b != NULL) && (in == sizeof (KMC_CALL)) && (((const KMC_CALL *)b)->Size == sizeof (KMC_CALL)) && (((const KMC_CALL *)b)->Id != 0)) {
      s = KcCall ((const KMC_CALL *)b, t);
      if (NT_SUCCESS (s)) {
        KeSetEvent (&gKmWake, IO_NO_INCREMENT, FALSE);
      }
    }
  }

  Irp->IoStatus.Status      = s;
  Irp->IoStatus.Information = inf;
  IoCompleteRequest (Irp, IO_NO_INCREMENT);
  return s;
}

static VOID
KcDir (PCWSTR Name)
{
  UNICODE_STRING     n;
  OBJECT_ATTRIBUTES  a;
  IO_STATUS_BLOCK    io;
  HANDLE             h;

  RtlInitUnicodeString (&n, Name);
  InitializeObjectAttributes (&a, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  if (NT_SUCCESS (ZwCreateFile (&h, FILE_LIST_DIRECTORY | SYNCHRONIZE, &a, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    FILE_OPEN_IF, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
    ZwClose (h);
  }
}

/* 一行一則：種類、空白、十六進位原文。寫到碟上才算存好。 */
BOOLEAN
KpSmsSave (UINT32 Kind, const CHAR8 *Hex)
{
  static CHAR8       l[KMC_HEX_MAX + 8];
  UNICODE_STRING     n;
  OBJECT_ATTRIBUTES  a;
  IO_STATUS_BLOCK    io;
  HANDLE             h;
  NTSTATUS           s;
  LARGE_INTEGER      end;
  ULONG              k;

  k = (ULONG)AsciiStrLen (Hex);
  if (k + 5 > sizeof (l)) {
    return FALSE;
  }

  l[0] = (CHAR8)('0' + Kind);
  l[1] = ' ';
  RtlCopyMemory (l + 2, Hex, k);
  l[k + 2] = '\r';
  l[k + 3] = '\n';
  KcDir (KC_DIR);
  KcDir (KC_SMS_DIR);
  RtlInitUnicodeString (&n, KC_SMS_DIR L"\\sms_in.txt");
  InitializeObjectAttributes (&a, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  s = ZwCreateFile (&h, FILE_APPEND_DATA | SYNCHRONIZE, &a, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
  if (!NT_SUCCESS (s)) {
    return FALSE;
  }

  end.HighPart = -1;
  end.LowPart  = 0xFFFFFFFF;                       // FILE_WRITE_TO_END_OF_FILE
  s = ZwWriteFile (h, NULL, NULL, NULL, &io, l, k + 4, &end, NULL);
  if (NT_SUCCESS (s)) {
    ZwFlushBuffersFile (h, &io);
  }

  ZwClose (h);
  RtlZeroMemory (l, sizeof (l));
  return (BOOLEAN)NT_SUCCESS (s);
}
