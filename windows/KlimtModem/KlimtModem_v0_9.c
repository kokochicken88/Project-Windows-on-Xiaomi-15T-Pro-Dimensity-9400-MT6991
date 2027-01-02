// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtModem_v0_9.c - Xiaomi 15T Pro "klimt" (MT6991) modem driver for Windows on ARM64, v0.9 (NDIS miniport, Root\KlimtModemNet).
 *
 * UEFI（KlimtMdProbeDxe v0.46）把數據機開到就緒、射頻關著，並把服務狀態與檔案副本放進一塊保留記憶體；
 * 這個驅動接著服務（檔案、RPC、AT 指令）；Mode 2 才打開射頻、註冊 4G、開數據，然後把連線交給 Windows 當網路卡用。
 * 放行要呼叫安全韌體，Windows 在 Hyper-V 上面跑時到不了，所以都在 UEFI 做完，這個驅動不呼叫它。
 * 這個檔案是外殼：執行緒、對映、記錄檔、設定；網路卡在 KlimtModemNet_v0_9.c。
 *
 * 設定（HKLM\SYSTEM\CurrentControlSet\Services\KlimtModem\Parameters）：
 *   Mode          0＝不動、1＝開機但射頻關著（預設）、2＝上 4G
 *   StartDelayMs  載入之後多久才動數據機（預設 1000：數據機正在等人）
 *   Running       防護：動數據機之前寫 1，順利跑過一段時間或正常關機才清掉。開機時還是 1＝上次沒有好好結束，這一次先不動
 * 狀態：同一個機碼的 State；記錄檔 %SystemRoot%\KlimtModem\klimtmodem_log.txt（上一次的是 klimtmodem_prev.txt）
 *
 * 一次開機只接手一次；接手之後驅動一直留在記憶體裡（網路卡可以停用再啟用，數據機照樣有人服務），更新版本要重新啟動 Windows。
 */
#include "KlimtModemOs_v0_9.h"
#include "KlimtModemNet_v0_9.h"

#define KM_VERSION        "0.9"
#define KM_TAG            'dMlK'
#define KM_RING           (512U * 1024U)
#define KM_LOG_MAX        (6U * 1024U * 1024U)     // 記錄檔最大；之後只留狀態
#define KM_MAPS           48
#define KM_GUARD_MS       180000U
#define KM_STOP_WAIT_MS   20000
#define KM_DIR            L"\\SystemRoot\\KlimtModem"
#define KM_PARAMS         L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\KlimtModem\\Parameters"

DRIVER_INITIALIZE                       DriverEntry;
static KSTART_ROUTINE                   KmMainThread;
static KSTART_ROUTINE                   KmLogThread;

typedef struct {
  UINT64          Pa;
  UINT64          Len;
  volatile UCHAR  *Va;
} KM_MAP;

static struct {
  LONG             Started;                        // 執行緒開過了
  LONG             Released;                       // 數據機放行過：不能移除
  KEVENT           StopEv;                         // 要停了（關機）
  KEVENT           DoneEv;                         // 主執行緒結束
  KEVENT           LogEv;                          // 記錄執行緒該結束了
  PETHREAD         Main;
  PETHREAD         Logger;
  PDRIVER_OBJECT   Drv;
  PVOID            Power;                          // 系統要睡眠或休眠的通知
  ULONG            Mode;
  ULONG            Delay;
  KM_MAP           Map[KM_MAPS];
  ULONG            Maps;
  ULONG            Last;
  ULONG            BadAddr;
  UINT64           BlockPa;
  volatile UCHAR   *Block;
  // 記錄：一個環，主執行緒寫、記錄執行緒讀
  KSPIN_LOCK       Lock;
  CHAR8            *Ring;
  ULONG            Rd;
  ULONG            Wr;
  ULONG            Lost;
} g;

KEVENT  gKmWake;                                   // Windows 有封包要送

// ---------------------------------------------------------------- 給核心用的：時間、記憶體、記錄

UINT32
KpMs (VOID)
{
  return (UINT32)(KeQueryInterruptTime () / 10000ULL);
}

VOID
MicroSecondDelay (UINTN Us)
{
  LARGE_INTEGER  t;

  if (Us >= 500) {
    t.QuadPart = -(LONGLONG)Us * 10;
    KeDelayExecutionThread (KernelMode, FALSE, &t);
  } else {
    KeStallExecutionProcessor ((ULONG)((Us == 0) ? 1 : Us));
  }
}

VOID
Barrier (VOID)
{
#if defined (_M_ARM64) && defined (_MSC_VER) && !defined (__clang__)
  __dsb (_ARM64_BARRIER_SY);
#elif defined (__aarch64__)
  __asm__ __volatile__ ("dsb sy" ::: "memory");
#else
  KeMemoryBarrier ();
#endif
}

VOID *
MdAlloc (UINTN N)
{
#pragma warning (suppress: 4996)
  return ExAllocatePoolWithTag (NonPagedPoolNx, (N == 0) ? 1 : N, KM_TAG);
}

VOID *
MdZalloc (UINTN N)
{
  VOID  *p = MdAlloc (N);

  if (p != NULL) {
    RtlZeroMemory (p, N);
  }

  return p;
}

VOID
MdFree (VOID *P)
{
  if (P != NULL) {
    ExFreePoolWithTag (P, KM_TAG);
  }
}

static VOID
KmPut (const CHAR8 *L, ULONG n)
{
  KIRQL  q;
  ULONG  i;
  ULONG  used;

  if (g.Ring == NULL) {
    return;
  }

  KeAcquireSpinLock (&g.Lock, &q);
  used = (g.Wr + KM_RING - g.Rd) % KM_RING;
  if (used + n + 1 >= KM_RING) {
    g.Lost++;
  } else {
    for (i = 0; i < n; i++) {
      g.Ring[(g.Wr + i) % KM_RING] = L[i];
    }

    g.Wr = (g.Wr + n) % KM_RING;
  }

  KeReleaseSpinLock (&g.Lock, q);
}

VOID
Log (UINT32 Color, const CHAR8 *F, ...)
{
  CHAR8    b[200];
  UINTN    n;
  UINT32   t = KpMs ();
  va_list  a;

  n = AsciiSPrint (b, 32, "[%5u.%03u] %c ", t / 1000, t % 1000,
        (Color == 0x00FF4040) ? 'E' : (Color == 0x00FFFF00) ? 'W' : (Color == 0x0000FF00) ? '+' : (Color == 0x0000FFFF) ? '*' : ' ');
  va_start (a, F);
  n += AsciiVSPrint (b + n, sizeof (b) - 2 - n, F, a);
  va_end (a);
  b[n++] = '\r';
  b[n++] = '\n';
  KmPut (b, (ULONG)n);
}

VOID
KpIdle (UINTN Us)
{
  LARGE_INTEGER  t;

  t.QuadPart = -(LONGLONG)Us * 10;
  KeWaitForSingleObject (&gKmWake, Executive, KernelMode, FALSE, &t);
}

BOOLEAN
KmTaken (VOID)
{
  return (BOOLEAN)(g.Released != 0);
}

BOOLEAN
KpStop (VOID)
{
  return (BOOLEAN)(KeReadStateEvent (&g.StopEv) != 0);
}

UINT32
KpRandom (VOID)
{
  static ULONG   s = 0;
  LARGE_INTEGER  c;
  GUID           id;
  ULONG          v;

  // ExUuidCreate 的第 4 版編號來自系統的亂數產生器
  c = KeQueryPerformanceCounter (NULL);
  if (s == 0) {
    s = c.LowPart ^ 0x5DEECE6D;
  }

  v = RtlRandomEx (&s);
  if (NT_SUCCESS (ExUuidCreate (&id))) {
    v ^= id.Data1 ^ ((ULONG)id.Data2 << 16) ^ *(ULONG UNALIGNED *)(id.Data4 + 4);
  }

  return v ^ (c.LowPart << 7);
}

// ---------------------------------------------------------------- 登錄檔

static NTSTATUS
KmKey (HANDLE *h)
{
  UNICODE_STRING     n;
  OBJECT_ATTRIBUTES  a;

  RtlInitUnicodeString (&n, KM_PARAMS);
  InitializeObjectAttributes (&a, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  return ZwCreateKey (h, KEY_READ | KEY_WRITE, &a, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
}

ULONG
KmGet (PCWSTR Name, ULONG Def)
{
  HANDLE                          h;
  UNICODE_STRING                  n;
  UCHAR                           b[sizeof (KEY_VALUE_PARTIAL_INFORMATION) + 16];
  PKEY_VALUE_PARTIAL_INFORMATION  v = (PKEY_VALUE_PARTIAL_INFORMATION)(PVOID)b;
  ULONG                           len;
  ULONG                           r = Def;

  if (!NT_SUCCESS (KmKey (&h))) {
    return Def;
  }

  RtlInitUnicodeString (&n, Name);
  if (NT_SUCCESS (ZwQueryValueKey (h, &n, KeyValuePartialInformation, v, sizeof (b), &len)) && (v->Type == REG_DWORD) && (v->DataLength == sizeof (ULONG))) {
    r = *(ULONG UNALIGNED *)v->Data;
  }

  ZwClose (h);
  return r;
}

static VOID
KmSet (PCWSTR Name, ULONG Value, BOOLEAN Flush)
{
  HANDLE          h;
  UNICODE_STRING  n;

  if (NT_SUCCESS (KmKey (&h))) {
    RtlInitUnicodeString (&n, Name);
    ZwSetValueKey (h, &n, 0, REG_DWORD, &Value, sizeof (Value));
    if (Flush) {
      ZwFlushKey (h);
    }

    ZwClose (h);
  }
}

static const CHAR8  *mStepName[KMT_MAX] = {
  "nothing", "taking over the modem", "making the control device", "asking for the shutdown notice", "asking for the power notice", "checking the modem",
  "running", "telling Windows the cable is out", "running, no link yet", "telling Windows the cable is in", "running with a link", "handing over the first packets", "running with traffic"
};
static ULONG        mStep = 0;

/* 只有主執行緒叫。每一步只寫一次，而且寫到碟上才回來。 */
VOID
KmStep (ULONG Step)
{
  if (Step > mStep) {
    mStep = Step;
    KmSet (L"Step", Step, TRUE);
  }
}

VOID
KpState (const CHAR8 *S)
{
  HANDLE          h;
  UNICODE_STRING  n;
  WCHAR           w[80];
  ULONG           i;

  Log (0x0000FFFF, "STATE %a", S);
  for (i = 0; (S[i] != 0) && (i + 1 < ARRAY_SIZE (w)); i++) {
    w[i] = (WCHAR)(UCHAR)S[i];
  }

  w[i] = 0;
  if (NT_SUCCESS (KmKey (&h))) {
    RtlInitUnicodeString (&n, L"State");
    ZwSetValueKey (h, &n, 0, REG_SZ, w, (i + 1) * sizeof (WCHAR));
    ZwClose (h);
  }
}

// ---------------------------------------------------------------- 記錄執行緒

static HANDLE
KmOpenLog (VOID)
{
  OBJECT_ATTRIBUTES  a;
  UNICODE_STRING     n;
  UNICODE_STRING     dir;
  IO_STATUS_BLOCK    io;
  HANDLE             d;
  HANDLE             h;
  struct {
    FILE_RENAME_INFORMATION  i;
    WCHAR                    more[96];
  } r;
  static const WCHAR  Prev[] = KM_DIR L"\\klimtmodem_prev.txt";

  RtlInitUnicodeString (&dir, KM_DIR);
  InitializeObjectAttributes (&a, &dir, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  if (NT_SUCCESS (ZwCreateFile (&d, FILE_LIST_DIRECTORY | SYNCHRONIZE, &a, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    FILE_OPEN_IF, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
    ZwClose (d);
  }

  RtlInitUnicodeString (&n, KM_DIR L"\\klimtmodem_log.txt");
  InitializeObjectAttributes (&a, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  if (NT_SUCCESS (ZwCreateFile (&h, DELETE | SYNCHRONIZE, &a, &io, NULL, FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
    RtlZeroMemory (&r, sizeof (r));
    r.i.ReplaceIfExists = TRUE;
    r.i.FileNameLength  = sizeof (Prev) - sizeof (WCHAR);
    RtlCopyMemory ((PUCHAR)&r + FIELD_OFFSET (FILE_RENAME_INFORMATION, FileName), Prev, sizeof (Prev) - sizeof (WCHAR));
    ZwSetInformationFile (h, &io, &r, sizeof (r), FileRenameInformation);
    ZwClose (h);
  }

  if (!NT_SUCCESS (ZwCreateFile (&h, FILE_GENERIC_WRITE, &a, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
                     FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_SEQUENTIAL_ONLY, NULL, 0))) {
    return NULL;
  }

  return h;
}

static VOID
KmLogThread (PVOID Ctx)
{
  HANDLE           f = NULL;
  IO_STATUS_BLOCK  io;
  LARGE_INTEGER    t;
  KIRQL            q;
  ULONG            rd;
  ULONG            wr;
  ULONG            n;
  ULONG            total = 0;
  ULONG            tries = 0;
  BOOLEAN          last;
  BOOLEAN          dirty = FALSE;

  UNREFERENCED_PARAMETER (Ctx);
  t.QuadPart = -2000000;                           // 0.2 s
  for ( ; ; ) {
    last = (BOOLEAN)(KeWaitForSingleObject (&g.LogEv, Executive, KernelMode, FALSE, &t) == STATUS_SUCCESS);
    if ((f == NULL) && (tries++ % 5 == 0)) {
      f = KmOpenLog ();
    }

    if (f != NULL) {
      KeAcquireSpinLock (&g.Lock, &q);
      rd = g.Rd;
      wr = g.Wr;
      KeReleaseSpinLock (&g.Lock, q);
      while (rd != wr) {
        n = (wr > rd) ? (wr - rd) : (KM_RING - rd);
        n = MIN (n, 32768U);
        if (total < KM_LOG_MAX) {
          ZwWriteFile (f, NULL, NULL, NULL, &io, g.Ring + rd, n, NULL, NULL);
          total += n;
          dirty  = TRUE;
        }

        rd = (rd + n) % KM_RING;
        KeAcquireSpinLock (&g.Lock, &q);
        g.Rd = rd;
        KeReleaseSpinLock (&g.Lock, q);
      }

      if (dirty) {
        ZwFlushBuffersFile (f, &io);               // 萬一整台停住，最後幾行也在碟上
        dirty = FALSE;
      }
    }

    if (last) {
      break;
    }
  }

  if (f != NULL) {
    ZwClose (f);
  }

  PsTerminateSystemThread (STATUS_SUCCESS);
}

// ---------------------------------------------------------------- 對映與暫存器

static BOOLEAN
KmMapAdd (UINT64 Pa, UINT64 Len, ULONG Prot)
{
  PHYSICAL_ADDRESS  p;
  volatile UCHAR    *v;

  if (g.Maps >= KM_MAPS) {
    return FALSE;
  }

  p.QuadPart = (LONGLONG)Pa;
  v          = (volatile UCHAR *)MmMapIoSpaceEx (p, (SIZE_T)Len, Prot);
  if (v == NULL) {
    return FALSE;
  }

  g.Map[g.Maps].Pa  = Pa;
  g.Map[g.Maps].Len = Len;
  g.Map[g.Maps].Va  = v;
  g.Maps++;
  return TRUE;
}

/* 這段實體位址有沒有任何一部分是 Windows 自己在用的記憶體。 */
static BOOLEAN
KmIsRam (UINT64 Pa, UINT64 Len)
{
  PPHYSICAL_MEMORY_RANGE  r = MmGetPhysicalMemoryRanges ();
  ULONG                   i;
  BOOLEAN                 hit = FALSE;

  if (r == NULL) {
    return TRUE;                                   // 查不到就當成是：不碰
  }

  for (i = 0; (r[i].BaseAddress.QuadPart != 0) || (r[i].NumberOfBytes.QuadPart != 0); i++) {
    if ((Pa < (UINT64)r[i].BaseAddress.QuadPart + (UINT64)r[i].NumberOfBytes.QuadPart) && ((UINT64)r[i].BaseAddress.QuadPart < Pa + Len)) {
      hit = TRUE;
      break;
    }
  }

  ExFreePool (r);
  return hit;
}

BOOLEAN
KpMap (UINT64 Base, UINT64 Len)
{
  UINT64  a = Base & ~0xFFFULL;
  UINT64  e = (Base + Len + 0xFFF) & ~0xFFFULL;
  ULONG   i;

  for (i = 0; i < g.Maps; i++) {
    if ((a >= g.Map[i].Pa) && (e <= g.Map[i].Pa + g.Map[i].Len)) {
      return TRUE;
    }
  }

  if (KmIsRam (a, e - a)) {
    Log (0x00FF4040, "  %lx+%lx belongs to Windows, not touched", a, e - a);
    return FALSE;
  }

  return KmMapAdd (a, e - a, PAGE_READWRITE | PAGE_WRITECOMBINE);
}

static volatile UCHAR *
KmVa (UINT64 A, ULONG n)
{
  KM_MAP  *m = &g.Map[g.Last];
  ULONG   i;

  if ((g.Last < g.Maps) && (A >= m->Pa) && (A + n <= m->Pa + m->Len)) {
    return m->Va + (A - m->Pa);
  }

  for (i = 0; i < g.Maps; i++) {
    m = &g.Map[i];
    if ((A >= m->Pa) && (A + n <= m->Pa + m->Len)) {
      g.Last = i;
      return m->Va + (A - m->Pa);
    }
  }

  if (g.BadAddr++ < 20) {
    Log (0x00FF4040, "  address %lx is not mapped (skipped)", A);
  }

  return NULL;
}

VOID *
KP (UINT64 Pa)
{
  volatile UCHAR  *v = KmVa (Pa, 1);

  // 呼叫的人都只問保留區裡面的位址；真的問錯就給區塊開頭，不讓整台當掉
  return (VOID *)(ULONG_PTR)((v != NULL) ? v : g.Block);
}

UINT32
MmioRead32 (UINTN A)
{
  volatile UCHAR  *v = KmVa (A, 4);

  return (v == NULL) ? 0xFFFFFFFF : READ_REGISTER_ULONG ((volatile ULONG *)v);
}

UINT32
MmioWrite32 (UINTN A, UINT32 V)
{
  volatile UCHAR  *v = KmVa (A, 4);

  if (v != NULL) {
    WRITE_REGISTER_ULONG ((volatile ULONG *)v, V);
  }

  return V;
}

UINT8
MmioWrite8 (UINTN A, UINT8 V)
{
  volatile UCHAR  *v = KmVa (A, 1);

  if (v != NULL) {
    *v = V;
  }

  return V;
}

UINT64
MmioWrite64 (UINTN A, UINT64 V)
{
  volatile UCHAR  *v = KmVa (A, 8);

  if (v != NULL) {
    *(volatile UINT64 *)v = V;                     // 只用在共享記憶體（WC），不用在暫存器
  }

  return V;
}

// ---------------------------------------------------------------- 主執行緒

static const KMH_HEADER *
KmFindBlock (VOID)
{
  static const UINT64  c[KMH_CAND_N] = KMH_CANDS;
  PHYSICAL_ADDRESS     p;
  KMH_HEADER           *h;
  ULONG                i;
  UINT32               m;

  for (i = 0; i < KMH_CAND_N; i++) {
    if (KmIsRam (c[i], KMH_SIZE)) {
      continue;                                    // Windows 在用：UEFI 沒有留在這裡
    }

    p.QuadPart = (LONGLONG)c[i];
    h          = (KMH_HEADER *)MmMapIoSpaceEx (p, PAGE_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (h == NULL) {
      continue;
    }

    m = h->Magic;
    if ((m == KMH_MAGIC) && (h->Base == c[i])) {
      m = h->State;
      MmUnmapIoSpace (h, PAGE_SIZE);
      if ((m == 0x59444152U) || (m == 0x44534C52U)) {
        Log (0x00FF4040, "the UEFI on the phone is too old: it needs KlimtMdProbeDxe v0.45 or newer");
        KpState ("UEFI too old");
        return NULL;
      }

      if (m != KMH_READY) {
        Log (0x00FFFF00, "handover block at %lx was already used in this start of the phone (%08x)", c[i], m);
        KpState ("already used, restart Windows");
        return NULL;
      }

      if (!KmMapAdd (c[i], KMH_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE)) {
        Log (0x00FF4040, "cannot map the handover block");
        KpState ("cannot map the UEFI data");
        return NULL;
      }

      g.BlockPa = c[i];
      g.Block   = g.Map[g.Maps - 1].Va;
      return (const KMH_HEADER *)(ULONG_PTR)g.Block;
    }

    MmUnmapIoSpace (h, PAGE_SIZE);
    Log (0x00FFFFFF, "no handover block at %lx (%08x)", c[i], m);
  }

  Log (0x00FF4040, "UEFI left nothing for this driver: check the modem files in \\klimt\\md\\fs and the MD lines of the UEFI log");
  KpState ("no data from UEFI");
  return NULL;
}

static BOOLEAN
KmMapRegs (VOID)
{
  static const struct {
    UINT64  Pa;
    ULONG   Len;
  } r[] = {
    { 0x142C0000, 0x2000 }, { 0x1410D000, 0x1000 }, { 0x14117000, 0x1000 }, { 0x14126000, 0x1000 }, { 0x14461000, 0x1000 },
    { 0x1C004000, 0x1000 }, { 0x10000000, 0x1000 }, { 0x10001000, 0x1000 }
  };
  ULONG  i;

  for (i = 0; i < ARRAY_SIZE (r); i++) {
    if (!KmMapAdd (r[i].Pa, r[i].Len, PAGE_READWRITE | PAGE_NOCACHE)) {
      Log (0x00FF4040, "cannot map registers at %lx", r[i].Pa);
      return FALSE;
    }
  }

  return TRUE;
}

static KDEFERRED_ROUTINE  KmGuardDpc;
static KTIMER             mGuardTimer;
static KDPC               mGuardDpc;
static KEVENT             mGuardEv;
static WORK_QUEUE_ITEM    mGuardItem;

static VOID
KmGuardWork (PVOID Ctx)
{
  UNREFERENCED_PARAMETER (Ctx);
  KmSet (L"Running", 0, TRUE);
  Log (0x0000FF00, "guard cleared: running fine for %u s", KM_GUARD_MS / 1000);
  KeSetEvent (&mGuardEv, IO_NO_INCREMENT, FALSE);
}

static VOID
KmGuardDpc (PKDPC Dpc, PVOID Ctx, PVOID A, PVOID B)
{
  UNREFERENCED_PARAMETER (Dpc);
  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (A);
  UNREFERENCED_PARAMETER (B);
#pragma warning (suppress: 4996)
  ExQueueWorkItem (&mGuardItem, DelayedWorkQueue);
}

/* 系統要離開 S0（休眠、快速啟動的關機）：醒來時數據機已經斷過電，不能再碰，所以先好好停下來。 */
static VOID
KmPowerNote (PVOID Ctx, PVOID A, PVOID B)
{
  UNREFERENCED_PARAMETER (Ctx);
  if ((A != (PVOID)(ULONG_PTR)PO_CB_SYSTEM_STATE_LOCK) || (B != NULL)) {
    return;
  }

  Log (0x0000FFFF, "Windows is leaving the running state");
  if (KeGetCurrentIrql () == PASSIVE_LEVEL) {
    KmStopAll ();
  } else {
    KeSetEvent (&g.StopEv, IO_NO_INCREMENT, FALSE);
  }
}

static VOID
KmPin (VOID)
{
  UNICODE_STRING     name;
  OBJECT_ATTRIBUTES  a;
  PCALLBACK_OBJECT   cb;

  KnPin ();
  KmStep (KMT_POWER);
  RtlInitUnicodeString (&name, L"\\Callback\\PowerState");
  InitializeObjectAttributes (&a, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
  if (NT_SUCCESS (ExCreateCallback (&cb, &a, FALSE, TRUE))) {
    g.Power = ExRegisterCallback (cb, KmPowerNote, NULL);
    ObDereferenceObject (cb);
  }
}

static VOID
KmWork (VOID)
{
  LARGE_INTEGER     t;
  const KMH_HEADER  *H;
  UINT32            r;

  Log (0x0000FFFF, "KlimtModem v" KM_VERSION " mode %u, start in %u ms", g.Mode, g.Delay);
  if (g.Mode == 0) {
    KpState ("switched off (Mode 0)");
    return;
  }

  if (KmGet (L"Running", 0) != 0) {
    r = KmGet (L"Step", 0);
    Log (0x00FFFF00, "the last run stopped at step %u: %a", r, mStepName[MIN (r, (UINT32)KMT_MAX - 1)]);
    KmSet (L"Running", 0, TRUE);
    Log (0x00FFFF00, "the last run did not end normally (freeze, or the phone was forced off): the modem is left alone this time, next start tries again");
    KpState ("skipped once: last run did not end normally");
    return;
  }

  t.QuadPart = -(LONGLONG)g.Delay * 10000;
  if (KeWaitForSingleObject (&g.StopEv, Executive, KernelMode, FALSE, &t) == STATUS_SUCCESS) {
    return;
  }

  H = KmFindBlock ();
  if (H == NULL) {
    return;
  }

  if (!KmAttach (H, TRUE)) {
    KpState ("UEFI data not usable, see the log");
    return;
  }

  if (!KmMapRegs ()) {
    KpState ("cannot map the registers");
    return;
  }

  if (KpStop ()) {
    return;
  }

  // 從這裡開始動硬體
  KmSet (L"Running", 1, TRUE);
  KmStep (KMT_TAKE);
  InterlockedExchange (&g.Released, 1);
  g.Drv->DriverUnload = NULL;                      // 數據機一直需要有人回答：網路卡被停用或移除，驅動也要留在記憶體裡
  KmPin ();
  ((KMH_HEADER *)(ULONG_PTR)g.Block)->State = KMH_TAKEN;
  Barrier ();
  t.QuadPart = -(LONGLONG)KM_GUARD_MS * 10000;
  KeSetTimer (&mGuardTimer, t, &mGuardDpc);
  KeSetPriorityThread (KeGetCurrentThread (), LOW_REALTIME_PRIORITY);
  ExSetTimerResolution (10000, TRUE);              // 1 ms：數據機一問一答，照 UEFI 的節奏
  KmStep (KMT_BOOT);
  if (!KmBoot ()) {
    KpState ("modem not started, see the log");
  } else {
    KmStep (KMT_RUN);
    r = KmRun (g.Mode);
    Log (0x0000FFFF, "service result %u, log lines lost %u, bad addresses %u", r, g.Lost, g.BadAddr);
  }

  KcStopped ();
  ExSetTimerResolution (0, FALSE);
  if (!KeCancelTimer (&mGuardTimer)) {
    t.QuadPart = -50000000;                        // 已經到了：等它寫完
    KeWaitForSingleObject (&mGuardEv, Executive, KernelMode, FALSE, &t);
  }

  KmSet (L"Running", 0, TRUE);                     // 走到這裡＝Windows 還活著
}

static VOID
KmWorkCallout (PVOID Ctx)
{
  UNREFERENCED_PARAMETER (Ctx);
  KmWork ();
}

static VOID
KmMainThread (PVOID Ctx)
{
  UNREFERENCED_PARAMETER (Ctx);
  if (!NT_SUCCESS (KeExpandKernelStackAndCalloutEx (KmWorkCallout, NULL, 48 * 1024, TRUE, NULL))) {
    Log (0x00FF4040, "no larger stack, nothing done");
    KpState ("no memory");
  }

  KeSetEvent (&g.DoneEv, IO_NO_INCREMENT, FALSE);
  PsTerminateSystemThread (STATUS_SUCCESS);
}

// ---------------------------------------------------------------- 驅動外殼

static PETHREAD
KmStartThread (PKSTART_ROUTINE Fn)
{
  HANDLE             h;
  PETHREAD           th = NULL;
  OBJECT_ATTRIBUTES  a;

  InitializeObjectAttributes (&a, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
  if (!NT_SUCCESS (PsCreateSystemThread (&h, THREAD_ALL_ACCESS, &a, NULL, NULL, Fn, NULL))) {
    return NULL;
  }

  if (!NT_SUCCESS (ObReferenceObjectByHandle (h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&th, NULL))) {
    th = NULL;
  }

  ZwClose (h);
  return th;
}

/* 要停了：關射頻、收掉主執行緒，最後把記錄寫完。可以重複叫。PASSIVE_LEVEL。 */
VOID
KmStopAll (VOID)
{
  LARGE_INTEGER  t;

  if (g.Main != NULL) {
    KeSetEvent (&g.StopEv, IO_NO_INCREMENT, FALSE);
    t.QuadPart = -(LONGLONG)KM_STOP_WAIT_MS * 10000;
    if (KeWaitForSingleObject (&g.DoneEv, Executive, KernelMode, FALSE, &t) != STATUS_SUCCESS) {
      Log (0x00FF4040, "the service did not stop in time");
    } else {
      KeWaitForSingleObject (g.Main, Executive, KernelMode, FALSE, &t);      // 執行緒真的結束了，映像才能卸下
    }
  }

  if (g.Logger != NULL) {
    KeSetEvent (&g.LogEv, IO_NO_INCREMENT, FALSE);
    t.QuadPart = -100000000;
    KeWaitForSingleObject (g.Logger, Executive, KernelMode, FALSE, &t);
  }
}

/* 網路卡第一次出現時叫；之後停用再啟用都不會重來。 */
VOID
KmServiceStart (VOID)
{
  if (InterlockedCompareExchange (&g.Started, 1, 0) == 0) {
    KcInit ();
    g.Logger = KmStartThread (KmLogThread);
    g.Main   = KmStartThread (KmMainThread);
  }
}

/* 只有數據機沒接手過才會走到這裡（接手之後驅動不會被卸下）。 */
VOID
KmUnload (VOID)
{
  ULONG  i;

  KmStopAll ();
  KeCancelTimer (&mGuardTimer);
  KeFlushQueuedDpcs ();
  for (i = 0; i < g.Maps; i++) {
    MmUnmapIoSpace ((PVOID)(ULONG_PTR)g.Map[i].Va, (SIZE_T)g.Map[i].Len);
  }

  if (g.Main != NULL) {
    ObDereferenceObject (g.Main);
  }

  if (g.Logger != NULL) {
    ObDereferenceObject (g.Logger);
  }

  MdFree (g.Ring);
  g.Ring = NULL;
}

NTSTATUS
DriverEntry (PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
  NTSTATUS  s;

  g.Drv = DriverObject;
  KeInitializeEvent (&g.StopEv, NotificationEvent, FALSE);
  KeInitializeEvent (&g.DoneEv, NotificationEvent, FALSE);
  KeInitializeEvent (&g.LogEv, NotificationEvent, FALSE);
  KeInitializeEvent (&mGuardEv, NotificationEvent, FALSE);
  KeInitializeEvent (&gKmWake, SynchronizationEvent, FALSE);
  KeInitializeSpinLock (&g.Lock);
  KeInitializeTimer (&mGuardTimer);
  KeInitializeDpc (&mGuardDpc, KmGuardDpc, NULL);
#pragma warning (suppress: 4996)
  ExInitializeWorkItem (&mGuardItem, KmGuardWork, NULL);
  g.Ring  = (CHAR8 *)MdAlloc (KM_RING);
  g.Mode  = KmGet (L"Mode", 1);
  g.Delay = KmGet (L"StartDelayMs", 1000);
  if (g.Mode > 2) {
    g.Mode = 0;
  }

  if (g.Delay > 600000) {
    g.Delay = 1000;
  }

  s = KnRegister (DriverObject, RegistryPath);
  if (!NT_SUCCESS (s)) {
    MdFree (g.Ring);
    g.Ring = NULL;
  }

  return s;
}
