// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  KlimtCpuFreq v0.1 (2026-11-17) - CPU frequency governor for klimt (Xiaomi 15T Pro, MT6991), Windows on ARM.

  Windows runs on ONE core, cpu7 = Cortex-X925 (KlimtCpuSwitchDxe moves the boot core there, ACPI v0.10 boosts it to
  3730 MHz at ReadyToBoot). Without this driver the X925 stays at 3730 MHz all the time (about 4 W at full load,
  a lot of idle power). Windows has no MediaTek DVFS driver, so this legacy (non-PnP) kernel service does the job
  itself, like Linux "schedutil" in a very small form:

    every SampleMs (default 10 ms request, Windows rounds it to its 15.6 ms tick):
      util = busy share of the last interval (ZwQuerySystemInformation SystemProcessorPerformanceInformation:
             (kernel + user - idle) / (kernel + user))
      util >= UpPct (default 70 %)          -> jump straight to MaxMHz (fast response when you open something)
      otherwise                             -> needed = current MHz * util / TargetPct (default 60 %),
                                               lowest OPP >= needed (never below MinMHz)
      going up happens at once; going down only after DownHold (default 4) intervals in a row asked for less.

  How the frequency is set (same path as the phone's Linux driver mediatek-cpufreq-hw and as UEFI KlimtAcpiDxe):
    FDVFS is active when the word at 0x0C2C2034 == 0xABCD0001 (checked; otherwise the driver does nothing).
    The per-core request register of cpu7 is 0x0C220400 + 7*4 = 0x0C22041C; the value is ceil(kHz / 26000) of a
    real OPP of the D2 table (MCUPM firmware does PLL + voltage). D2 table (CSRAM 0x0C2C1160, [11:0] = MHz) is read
    at start; if it does not look sane the known table 3730..798 MHz (30 OPPs) is used.

  Registry: HKLM\SYSTEM\CurrentControlSet\Services\KlimtCpuFreq\Parameters (all REG_DWORD, read at start)
    Mode       0 = do nothing (CPU stays where UEFI left it, 3730 MHz), 1 = governor (default), 2 = fixed FixedMHz
    MinMHz     800   lowest frequency the governor uses (rounded up to an OPP; 798 MHz OPP for 800... see below)
    MaxMHz     3730  highest frequency
    FixedMHz   3730  Mode 2 only
    UpPct      70    busy % that jumps to MaxMHz
    TargetPct  60    busy % the governor aims for
    DownHold   4     intervals before going down
    SampleMs   10    interval request in ms (2..100)
  MinMHz 800 means "the OPP closest to 800 that is not above it, or the lowest OPP" -> 798 MHz.

  Diagnostics: values written next to Start/Type in Services\KlimtCpuFreq every ~5 s and at shutdown (decode with
  decode_klimtcpufreq_v0_1.ps1 from the PE pe_fixhive.txt):
    Version, State (1 running, 2 Mode 0, 3 fixed, 8 FDVFS not present, 9 error), Err, Magic, LutN, LutTop, LutLow,
    MinOpp, MaxOpp (MHz actually used), CurMHz, ReqVal, Samples, Ups, Downs, AvgMHz (time weighted), UtilAvg (0.1 %),
    Band0..Band7 (seconds at <1000, 1000-1499, 1500-1999, 2000-2499, 2500-2999, 3000-3499, >=3500 MHz; Band7 = max),
    LoopLowUs / LoopHighUs (the same fixed loop timed at MinOpp and MaxOpp right after start; ratio ~ MHz ratio,
    proves that the frequency really changes), AliveSec.

  Safety: only one register is written (the cpu7 FDVFS request), always with a value of a real table OPP; Mode 0
  makes the driver idle; on unload / shutdown the request goes back to the highest allowed OPP (the UEFI state).
*/

#include <ntddk.h>

#define KCF_VERSION         0x00000001u
#define KCF_FDVFS_REQ_PA    0x0C220400ull         /* per-core request words, cpu n at +n*4 */
#define KCF_CPU             7u
#define KCF_FDVFS_MAGIC_PA  0x0C2C2034ull
#define KCF_FDVFS_MAGIC     0xABCD0001u
#define KCF_D2_LUT_PA       0x0C2C1160ull         /* CSRAM domain 2 (X925) LUT, [11:0] = MHz, highest first */
#define KCF_MAX_OPP         32u
#define KCF_SVC             L"KlimtCpuFreq"
#define KCF_PARAMS          L"KlimtCpuFreq\\Parameters"
#define KCF_TAG             'fCKl'

typedef struct _KCF_SPPI {                        /* SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION */
    LARGE_INTEGER IdleTime;
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER DpcTime;
    LARGE_INTEGER InterruptTime;
    ULONG InterruptCount;
} KCF_SPPI;

NTSYSAPI NTSTATUS NTAPI ZwQuerySystemInformation(ULONG SystemInformationClass, PVOID SystemInformation,
                                                 ULONG SystemInformationLength, PULONG ReturnLength);
#define KCF_SystemProcessorPerformanceInformation 8u

static const USHORT gKcfKnownLut[] = { 3730, 3600, 3500, 3400, 3300, 3200, 3100, 3000, 2900, 2800, 2700, 2600, 2500,
                                       2400, 2300, 2200, 2100, 2000, 1900, 1800, 1700, 1600, 1500, 1400, 1300, 1200,
                                       1100, 1000, 900, 798 };

typedef struct _KCF {
    PDEVICE_OBJECT Dev;
    PETHREAD Thread;
    KEVENT Stop;
    volatile LONG Stopping;
    volatile ULONG *Req;                          /* mapped 0x0C22041C (page mapped, pointer inside) */
    PVOID ReqPage;
    ULONG Mode, MinMHz, MaxMHz, FixedMHz, UpPct, TargetPct, DownHold, SampleMs;
    ULONG LutN;
    USHORT Lut[KCF_MAX_OPP];                      /* ascending MHz after setup */
    ULONG Lo, Hi;                                 /* index range in Lut[] the governor may use */
    ULONG Cur;                                    /* current index */
    ULONG Hold;
    /* diagnostics */
    ULONG State, Err, Magic, LutTop, LutLow;
    ULONG Samples, Ups, Downs;
    ULONG64 MhzTime, AllTime, BusyTime, BandTime[8];  /* in 100 ns */
    ULONG LoopLowUs, LoopHighUs;
    LARGE_INTEGER StartQpc, Freq;
    ULONG LastReqVal;
} KCF;

static KCF gK;
volatile ULONG gKcfSink;

static VOID KcfPut(PCWSTR name, ULONG v)
{
    (VOID)RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, KCF_SVC, name, REG_DWORD, &v, sizeof(v));
}

static ULONG KcfGet(PCWSTR name, ULONG def, ULONG lo, ULONG hi)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = def, d = def;
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = (PWSTR)name;
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_DWORD;
    q[0].DefaultData = &d;
    q[0].DefaultLength = sizeof(d);
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, KCF_PARAMS, q, NULL, NULL))) { v = def; }
    if (v < lo || v > hi) { v = def; }
    return v;
}

static PVOID KcfMap(ULONG64 pa, ULONG len)
{
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)pa;
    return MmMapIoSpaceEx(p, len, PAGE_READWRITE | PAGE_NOCACHE);
}

/* value MCUPM expects for an OPP: ceil(kHz / 26000) */
static ULONG KcfVal(ULONG mhz)
{
    return (mhz * 1000u + 25999u) / 26000u;
}

static VOID KcfSet(ULONG idx)
{
    ULONG v;
    if (idx >= gK.LutN || gK.Req == NULL) { return; }
    v = KcfVal(gK.Lut[idx]);
    WRITE_REGISTER_ULONG((volatile ULONG *)gK.Req, v);
    gK.LastReqVal = v;
    gK.Cur = idx;
}

static ULONG KcfQpcUs(LARGE_INTEGER a, LARGE_INTEGER b)
{
    LONGLONG d = b.QuadPart - a.QuadPart;
    if (d < 0 || gK.Freq.QuadPart == 0) { return 0; }
    return (ULONG)((d * 1000000LL) / gK.Freq.QuadPart);
}

/* fixed dependent multiply chain; time at DISPATCH_LEVEL so nothing preempts it */
static DECLSPEC_NOINLINE ULONG KcfLoopUs(VOID)
{
    KIRQL old;
    LARGE_INTEGER a, b;
    ULONG i, x = 0x12345u, best = 0xFFFFFFFFu, r, us;
    for (r = 0; r < 3; r++) {
        KeRaiseIrql(DISPATCH_LEVEL, &old);
        a = KeQueryPerformanceCounter(NULL);
        for (i = 0; i < 1000000u; i++) { x = x * 0x5851F42Du + i; }
        b = KeQueryPerformanceCounter(NULL);
        KeLowerIrql(old);
        gKcfSink = x;
        us = KcfQpcUs(a, b);
        if (us < best) { best = us; }
    }
    return best;
}

static VOID KcfSleepMs(ULONG ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -(LONGLONG)ms * 10000LL;
    (VOID)KeWaitForSingleObject(&gK.Stop, Executive, KernelMode, FALSE, &t);
}

static VOID KcfWriteDiag(VOID)
{
    LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
    ULONG i;
    WCHAR nm[8] = L"Band0";
    KcfPut(L"Version", KCF_VERSION);
    KcfPut(L"State", gK.State);
    KcfPut(L"Err", gK.Err);
    KcfPut(L"Magic", gK.Magic);
    KcfPut(L"LutN", gK.LutN);
    KcfPut(L"LutTop", gK.LutTop);
    KcfPut(L"LutLow", gK.LutLow);
    KcfPut(L"MinOpp", gK.LutN ? gK.Lut[gK.Lo] : 0);
    KcfPut(L"MaxOpp", gK.LutN ? gK.Lut[gK.Hi] : 0);
    KcfPut(L"CurMHz", gK.LutN ? gK.Lut[gK.Cur] : 0);
    KcfPut(L"ReqVal", gK.LastReqVal);
    KcfPut(L"Samples", gK.Samples);
    KcfPut(L"Ups", gK.Ups);
    KcfPut(L"Downs", gK.Downs);
    KcfPut(L"AvgMHz", gK.AllTime ? (ULONG)(gK.MhzTime / gK.AllTime) : 0);
    KcfPut(L"UtilAvg", gK.AllTime ? (ULONG)((gK.BusyTime * 1000u) / gK.AllTime) : 0);
    for (i = 0; i < 8; i++) {
        nm[4] = (WCHAR)(L'0' + i);
        KcfPut(nm, (ULONG)(gK.BandTime[i] / 10000000u));
    }
    KcfPut(L"LoopLowUs", gK.LoopLowUs);
    KcfPut(L"LoopHighUs", gK.LoopHighUs);
    KcfPut(L"AliveSec", gK.Freq.QuadPart ? (ULONG)((now.QuadPart - gK.StartQpc.QuadPart) / gK.Freq.QuadPart) : 0);
    KcfPut(L"Mode", gK.Mode);
}

static ULONG KcfBand(ULONG mhz)
{
    if (mhz >= 3700u) { return 7; }
    if (mhz >= 3500u) { return 6; }
    if (mhz < 1000u) { return 0; }
    return (mhz - 500u) / 500u;                   /* 1000-1499 -> 1 ... 3000-3499 -> 5 */
}

/* lowest index in [Lo..Hi] whose MHz >= need (Hi if none) */
static ULONG KcfPick(ULONG need)
{
    ULONG i;
    for (i = gK.Lo; i <= gK.Hi; i++) { if (gK.Lut[i] >= need) { return i; } }
    return gK.Hi;
}

static VOID KcfSetup(VOID)
{
    PVOID p;
    volatile ULONG *lut;
    ULONG i, n = 0, raw[KCF_MAX_OPP], ok = 1;
    USHORT tmp[KCF_MAX_OPP];

    p = KcfMap(KCF_FDVFS_MAGIC_PA & ~0xFFFull, PAGE_SIZE);
    if (p == NULL) { gK.State = 9; gK.Err = 1; return; }
    gK.Magic = READ_REGISTER_ULONG((volatile ULONG *)((PUCHAR)p + (KCF_FDVFS_MAGIC_PA & 0xFFFu)));
    MmUnmapIoSpace(p, PAGE_SIZE);
    if (gK.Magic != KCF_FDVFS_MAGIC) { gK.State = 8; return; }

    p = KcfMap(KCF_D2_LUT_PA & ~0xFFFull, PAGE_SIZE);
    if (p != NULL) {
        lut = (volatile ULONG *)((PUCHAR)p + (KCF_D2_LUT_PA & 0xFFFu));
        for (i = 0; i < KCF_MAX_OPP; i++) {
            raw[i] = READ_REGISTER_ULONG(&lut[i]) & 0xFFFu;
            if (raw[i] == 0 || (i > 0 && raw[i] >= raw[i - 1])) { break; }   /* strictly descending */
            n++;
        }
        MmUnmapIoSpace(p, PAGE_SIZE);
        if (n < 8 || raw[0] < 3000u || raw[0] > 4000u || raw[n - 1] < 300u) { ok = 0; }
    } else { ok = 0; }
    if (ok) {
        for (i = 0; i < n; i++) { tmp[i] = (USHORT)raw[i]; }
    } else {
        gK.Err |= 2;                               /* LUT not readable / insane -> known table */
        n = sizeof(gKcfKnownLut) / sizeof(gKcfKnownLut[0]);
        for (i = 0; i < n; i++) { tmp[i] = gKcfKnownLut[i]; }
    }
    gK.LutN = n;
    gK.LutTop = tmp[0];
    gK.LutLow = tmp[n - 1];
    for (i = 0; i < n; i++) { gK.Lut[i] = tmp[n - 1 - i]; }       /* ascending */

    /* Lo = highest OPP <= MinMHz (or the lowest OPP); Hi = highest OPP <= MaxMHz (at least Lo) */
    gK.Lo = 0;
    for (i = 0; i < n; i++) { if (gK.Lut[i] <= gK.MinMHz) { gK.Lo = i; } }
    gK.Hi = gK.Lo;
    for (i = gK.Lo; i < n; i++) { if (gK.Lut[i] <= gK.MaxMHz) { gK.Hi = i; } }

    p = KcfMap(KCF_FDVFS_REQ_PA, PAGE_SIZE);
    if (p == NULL) { gK.State = 9; gK.Err |= 4; return; }
    gK.ReqPage = p;
    gK.Req = (volatile ULONG *)((PUCHAR)p + KCF_CPU * 4u);
    gK.Cur = gK.Hi;
    gK.LastReqVal = READ_REGISTER_ULONG((volatile ULONG *)gK.Req);   /* what UEFI left (144 = 3730) */
}

static VOID KcfThread(PVOID ctx)
{
    KCF_SPPI a[8], b[8];
    ULONG len = 0, n, i;
    LONGLONG dk, du, di, tot, busy;
    ULONG util, need, idx, cnt = 0;
    LARGE_INTEGER q0, q1;
    NTSTATUS st;
    ULONG64 dt;
    UNREFERENCED_PARAMETER(ctx);

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    KcfSetup();
    if (gK.State == 8 || gK.State == 9) { KcfWriteDiag(); PsTerminateSystemThread(STATUS_SUCCESS); }

    /* self test: the loop at the lowest and the highest allowed OPP */
    KcfSet(gK.Lo); KcfSleepMs(30); gK.LoopLowUs = KcfLoopUs();
    KcfSet(gK.Hi); KcfSleepMs(30); gK.LoopHighUs = KcfLoopUs();

    if (gK.Mode == 0) { gK.State = 2; KcfWriteDiag(); PsTerminateSystemThread(STATUS_SUCCESS); }
    if (gK.Mode == 2) {
        gK.State = 3;
        KcfSet(KcfPick(gK.FixedMHz) > gK.Hi ? gK.Hi : KcfPick(gK.FixedMHz));
        while (!gK.Stopping) { KcfWriteDiag(); KcfSleepMs(5000); }
        PsTerminateSystemThread(STATUS_SUCCESS);
    }

    gK.State = 1;
    st = ZwQuerySystemInformation(KCF_SystemProcessorPerformanceInformation, a, sizeof(a), &len);
    if (!NT_SUCCESS(st) || len < sizeof(KCF_SPPI)) { gK.State = 9; gK.Err |= 8; KcfWriteDiag(); PsTerminateSystemThread(STATUS_SUCCESS); }
    q0 = KeQueryPerformanceCounter(NULL);
    KcfWriteDiag();
    while (!gK.Stopping) {
        KcfSleepMs(gK.SampleMs);
        if (gK.Stopping) { break; }
        len = 0;
        st = ZwQuerySystemInformation(KCF_SystemProcessorPerformanceInformation, b, sizeof(b), &len);
        q1 = KeQueryPerformanceCounter(NULL);
        if (!NT_SUCCESS(st) || len < sizeof(KCF_SPPI)) { continue; }
        n = len / sizeof(KCF_SPPI);
        dk = du = di = 0;
        for (i = 0; i < n; i++) {
            dk += b[i].KernelTime.QuadPart - a[i].KernelTime.QuadPart;
            du += b[i].UserTime.QuadPart - a[i].UserTime.QuadPart;
            di += b[i].IdleTime.QuadPart - a[i].IdleTime.QuadPart;
        }
        RtlCopyMemory(a, b, sizeof(a));
        tot = dk + du;                            /* kernel time includes idle time */
        if (tot <= 0) { continue; }               /* no accounting tick in this interval */
        busy = tot - di;
        if (busy < 0) { busy = 0; }
        util = (ULONG)((busy * 100) / tot);

        dt = gK.Freq.QuadPart ? (ULONG64)(((q1.QuadPart - q0.QuadPart) * 10000000LL) / gK.Freq.QuadPart) : 0;
        q0 = q1;
        gK.AllTime += dt;
        gK.MhzTime += dt * gK.Lut[gK.Cur];
        gK.BusyTime += dt * util / 100u;
        gK.BandTime[KcfBand(gK.Lut[gK.Cur])] += dt;
        gK.Samples++;

        if (util >= gK.UpPct) {
            idx = gK.Hi;
        } else {
            need = (gK.Lut[gK.Cur] * util + gK.TargetPct - 1u) / gK.TargetPct;
            idx = KcfPick(need);
        }
        if (idx > gK.Cur) {
            KcfSet(idx); gK.Ups++; gK.Hold = 0;
        } else if (idx < gK.Cur) {
            if (++gK.Hold >= gK.DownHold) { KcfSet(idx); gK.Downs++; gK.Hold = 0; }
        } else {
            gK.Hold = 0;
        }
        if (++cnt >= 320u) { cnt = 0; KcfWriteDiag(); }   /* ~5 s */
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID KcfStop(VOID)
{
    if (InterlockedExchange(&gK.Stopping, 1) != 0) { return; }
    KeSetEvent(&gK.Stop, IO_NO_INCREMENT, FALSE);
    if (gK.Thread != NULL) {
        (VOID)KeWaitForSingleObject(gK.Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(gK.Thread);
        gK.Thread = NULL;
    }
    if (gK.Req != NULL && gK.LutN != 0) { KcfSet(gK.Hi); }   /* back to the UEFI state (highest allowed) */
    if (gK.State == 1) { gK.State = 2; }
    KcfWriteDiag();
}

static NTSTATUS KcfShutdown(PDEVICE_OBJECT Dev, PIRP Irp)
{
    UNREFERENCED_PARAMETER(Dev);
    KcfStop();
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS KcfCreateClose(PDEVICE_OBJECT Dev, PIRP Irp)
{
    UNREFERENCED_PARAMETER(Dev);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static VOID KcfUnload(PDRIVER_OBJECT Drv)
{
    UNREFERENCED_PARAMETER(Drv);
    KcfStop();
    if (gK.Dev != NULL) {
        IoUnregisterShutdownNotification(gK.Dev);
        IoDeleteDevice(gK.Dev);
        gK.Dev = NULL;
    }
    if (gK.ReqPage != NULL) { MmUnmapIoSpace(gK.ReqPage, PAGE_SIZE); gK.ReqPage = NULL; gK.Req = NULL; }
}

DRIVER_INITIALIZE DriverEntry;

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    HANDLE h;
    NTSTATUS st;
    OBJECT_ATTRIBUTES oa;
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&gK, sizeof(gK));
    KeInitializeEvent(&gK.Stop, NotificationEvent, FALSE);
    gK.StartQpc = KeQueryPerformanceCounter(&gK.Freq);
    gK.Mode = KcfGet(L"Mode", 1, 0, 2);
    gK.MinMHz = KcfGet(L"MinMHz", 800, 300, 4000);
    gK.MaxMHz = KcfGet(L"MaxMHz", 3730, 300, 4000);
    gK.FixedMHz = KcfGet(L"FixedMHz", 3730, 300, 4000);
    gK.UpPct = KcfGet(L"UpPct", 70, 10, 100);
    gK.TargetPct = KcfGet(L"TargetPct", 60, 10, 100);
    gK.DownHold = KcfGet(L"DownHold", 4, 1, 100);
    gK.SampleMs = KcfGet(L"SampleMs", 10, 2, 100);
    if (gK.MaxMHz < gK.MinMHz) { gK.MaxMHz = gK.MinMHz; }

    DriverObject->DriverUnload = KcfUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = KcfCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KcfCreateClose;
    DriverObject->MajorFunction[IRP_MJ_SHUTDOWN] = KcfShutdown;
    st = IoCreateDevice(DriverObject, 0, NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &gK.Dev);
    if (NT_SUCCESS(st)) {
        if (!NT_SUCCESS(IoRegisterShutdownNotification(gK.Dev))) { gK.Err |= 0x10; }
        gK.Dev->Flags &= ~DO_DEVICE_INITIALIZING;
    } else {
        gK.Dev = NULL;
        gK.Err |= 0x20;
    }

    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    st = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, &oa, NULL, NULL, KcfThread, NULL);
    if (!NT_SUCCESS(st)) {
        gK.State = 9; gK.Err |= 0x40; KcfWriteDiag();
        return STATUS_SUCCESS;                    /* stay loaded, harmless */
    }
    (VOID)ObReferenceObjectByHandle(h, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&gK.Thread, NULL);
    ZwClose(h);
    return STATUS_SUCCESS;
}
