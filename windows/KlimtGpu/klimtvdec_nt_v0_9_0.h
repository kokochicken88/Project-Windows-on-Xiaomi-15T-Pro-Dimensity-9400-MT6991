// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  klimtvdec_nt_v0_9_0.h - the video decoder inside KlimtGpu.sys: everything that is Windows (pIMP).
  Register mapping, memory, worker thread, timer, log; then KlimtVdecHost.h and klimtvdec_core_v0_9_0.h.

  Safety rules
    * nothing is touched before a program opens the decoder: boot and the GPU part work as before
    * only addresses in kKvMap are mapped; any other address reads as 0 and is logged
    * VH_HANDOFF is only looked for in addresses that are ordinary memory and that Windows does not own
    * the step number is written to the registry (Parameters\VdecStep) before every risky step, flushed to disk
  Parameters: VdecMode (DWORD, default 1; 0 = video decoder off).
*/
#ifndef KLIMTVDEC_NT_V0_9_0_H
#define KLIMTVDEC_NT_V0_9_0_H

#include <stdarg.h>

#pragma warning(push)
#pragma warning(disable : 4018 4057 4100 4127 4189 4242 4244 4245 4310 4389 4456 4457 4459 4505 4701 4702)

#define VH_WINDOWS
#ifndef STATIC
#define STATIC          static
#endif
#ifndef IN
#define IN
#endif
#ifndef OUT
#define OUT
#endif
#ifndef OPTIONAL
#define OPTIONAL
#endif
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a)   (sizeof(a) / sizeof((a)[0]))
#endif
#ifndef ZeroMem
#define ZeroMem(p, n)   RtlZeroMemory((PVOID)(p), (SIZE_T)(n))
#endif
#ifndef CopyMem
#define CopyMem(d, s, n) RtlCopyMemory((PVOID)(d), (const VOID *)(s), (SIZE_T)(n))
#endif
typedef char      CHAR8;
typedef ULONG_PTR UINTN;
#define VH_OFFSET(t, f) FIELD_OFFSET(t, f)
#define VH_IDLE(T0)     KvIdle(T0)

#define KV_TAG          'dVgK'
#define KV_FRAME_TOP    0x1FFFFFFFFULL              // the highest address the phone's tests used for pictures
#ifndef ARM64_SYSINSTR                              // wdm.h has it
#define ARM64_SYSINSTR(op0, op1, crn, crm, op2) (((op1 & 7) << 11) | ((crn & 15) << 7) | ((crm & 15) << 3) | (op2 & 7))
#endif
#define KV_DC_CIVAC     ARM64_SYSINSTR(1, 3, 7, 14, 1)

static UINT32  VhRd(UINT64 A);
static VOID    VhWr(UINT64 A, UINT32 V);
static UINT8  *VhPtr(UINT64 Pa);
static UINT64  VhAlloc(UINT64 Len, BOOLEAN VcpVisible);
static VOID    VhFreeAll(VOID);
static UINT64  VhUs(VOID);
static VOID    VhDelay(UINT32 Us);
static VOID    VhSync(VOID);
static VOID    VhSave(VOID);
static VOID    VhLog(UINT32 Color, CONST CHAR8 *Fmt, ...);
static VOID    VhStep(UINT32 N, CONST CHAR8 *Desc);
static VOID    KvIdle(UINT64 T0);

#include "KlimtVdecHost_v0_14.h"
#include "klimtvdec_v0_9_0.h"
#include "klimtvdec_fmt_v0_9_0.h"

static VOID    KvGateEnter(VOID);
static VOID    KvGateLeave(VOID);
static VOID    KvSpin(VOID);
static VOID    KvUnspin(VOID);
static VOID    KvSet(int n);
static VOID    KvWait(int n, UINT32 Ms);
static BOOLEAN KvThreadStart(VOID);
static VOID    KvThreadJoin(VOID);
static VOID    KvTimes(VOID);
static UINT32  KvAttach(VOID);
static BOOLEAN KvCopyIn(VOID *To, UINT64 User, UINT32 Len);
static BOOLEAN KvCopyOut(UINT64 User, CONST VOID *From, UINT32 Len);
static VOID    KvForCpu(UINT64 Pa, UINT32 Len);

#include "klimtvdec_core_v0_9_0.h"

// ---------------------------------------------------------------- state
typedef struct {
    UINT64  Pa;
    ULONG   Len;
} KV_MAP;

// every register block the Windows part uses; all of them were read and written in vcp10 .. vcp13 on the phone
static const KV_MAP kKvMap[] = {
    { 0x31800000ULL, 0x60000 },                     // SRAM of the two cores (text log, MMUP variables)
    { 0x31A04000ULL, 0x1000 },                      // supply switch of the decoder memories
    { 0x31A0A000ULL, 0x1000 }, { 0x31A0D000ULL, 0x1000 },                              // core status
    { 0x31A80000ULL, 0x1000 },                      // multimedia bus votes
    { 0x31A90000ULL, 0x1000 },                      // bandwidth hardware
    { 0x31B00000ULL, 0x6000 },                      // votes for power, clocks and supply
    { 0x31B50000ULL, 0x1000 },                      // power domain state
    { 0x31B80000ULL, 0x1000 }, { 0x31B90000ULL, 0x1000 }, { 0x31BA0000ULL, 0x1000 },   // mailboxes
    { 0x31BB0000ULL, 0x1000 }, { 0x31BC0000ULL, 0x1000 },
    { 0x1000C000ULL, 0x1000 },                      // clock selector, PLL
};
#define KV_MAPS ARRAY_SIZE(kKvMap)

typedef struct {
    PVOID   Raw;
    SIZE_T  RawSize;
    UINT8   *Va;                                    // cached view
    UINT64  Pa;
    UINT64  Len;
} KV_BLOCK;

static PUCHAR     gKvVa[KV_MAPS];
static PUCHAR     gKvPool;                          // the 128 MB shared with the cores (write-combining)
static UINT64     gKvPoolUsed;
static KV_BLOCK   gKvBlock[64];
static ULONG      gKvBlocks;
static KEVENT     gKvGate, gKvEv[2];
static KSPIN_LOCK gKvLock;
static KIRQL      gKvIrql;
static PKTHREAD   gKvThread;
static PEX_TIMER  gKvTimer;
static LONG       gKvBadAddr;
static LONG       gKvReady;                         // KvInit was here

static VOID KvInit(VOID)                            // AddDevice
{
    if (InterlockedCompareExchange(&gKvReady, 1, 0) == 0) {
        KeInitializeEvent(&gKvGate, SynchronizationEvent, TRUE);
        KeInitializeEvent(&gKvEv[0], SynchronizationEvent, FALSE);
        KeInitializeEvent(&gKvEv[1], SynchronizationEvent, FALSE);
        KeInitializeSpinLock(&gKvLock);
    }
}

// ---------------------------------------------------------------- registers, time
static PUCHAR KvReg(UINT64 A)
{
    ULONG i;

    for (i = 0; i < KV_MAPS; i++) {
        if (A >= kKvMap[i].Pa && A - kKvMap[i].Pa < kKvMap[i].Len) {
            return (gKvVa[i] != NULL) ? gKvVa[i] + (A - kKvMap[i].Pa) : NULL;
        }
    }
    if (InterlockedIncrement(&gKvBadAddr) < 20) {
        VhLog(VH_RED, "KV: register %lx is not mapped", A);
    }
    return NULL;
}

static UINT32 VhRd(UINT64 A)
{
    PUCHAR p = KvReg(A);

    return (p != NULL) ? READ_REGISTER_ULONG((volatile ULONG *)p) : 0;
}

static VOID VhWr(UINT64 A, UINT32 V)
{
    PUCHAR p = KvReg(A);

    if (p != NULL) {
        WRITE_REGISTER_ULONG((volatile ULONG *)p, V);
    }
}

static VOID VhSync(VOID)
{
    __dsb(_ARM64_BARRIER_SY);
    __isb(_ARM64_BARRIER_SY);
}

static UINT64 VhUs(VOID)
{
    LARGE_INTEGER F, C;

    C = KeQueryPerformanceCounter(&F);
    return (UINT64)(C.QuadPart / F.QuadPart) * 1000000ULL + (UINT64)(C.QuadPart % F.QuadPart) * 1000000ULL / (UINT64)F.QuadPart;
}

// Sleeps about Us microseconds.  The high resolution timer wakes up within 0.5 .. 1 ms (a normal Windows sleep: 15.6 ms).
static VOID KvNap(UINT32 Us)
{
    LARGE_INTEGER T;

    if (gKvTimer != NULL) {
        (VOID)ExSetTimer(gKvTimer, -(LONGLONG)Us * 10, 0, NULL);
        (VOID)KeWaitForSingleObject(gKvTimer, Executive, KernelMode, FALSE, NULL);
        return;
    }
    T.QuadPart = -(LONGLONG)Us * 10;
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &T);
}

static VOID VhDelay(UINT32 Us)
{
    if (Us <= 60) {
        KeStallExecutionProcessor(Us);
    } else {
        KvNap(Us);
    }
}

// One turn of a wait loop that began at T0 (0 = long ago).
static VOID KvIdle(UINT64 T0)
{
    KvRings();
    if (T0 != 0 && VhUs() - T0 < 40) {
        KeStallExecutionProcessor(3);
    } else {
        KvNap(400);
    }
}

static VOID KvTimes(VOID)
{
    (VOID)KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
}

// ---------------------------------------------------------------- log
static VOID VhLog(UINT32 Color, CONST CHAR8 *Fmt, ...)
{
    CHAR8   Buf[420], Head[40];
    va_list A;
    UINT32  n, h, At;
    UINT64  T = VhUs();

    va_start(A, Fmt);
    n = KvFormat(Buf, sizeof(Buf) - 2, Fmt, A);
    va_end(A);
    Buf[n++] = '\r';
    Buf[n++] = '\n';
    h = 0;
    Head[h++] = '[';
    {
        CHAR8  Num[24];
        UINT32 k = 0;

        do {
            Num[k++] = (CHAR8)('0' + T % 10);
            T /= 10;
            if (k == 6) {
                Num[k++] = '.';
            }
        } while ((T != 0 || k < 8) && k < sizeof(Num));
        while (k != 0) {
            Head[h++] = Num[--k];
        }
    }
    Head[h++] = ']';
    Head[h++] = ' ';
    if (Color == VH_RED) {
        Head[h++] = '!';
        Head[h++] = '!';
        Head[h++] = ' ';
    }
    At = gKv.LogLen;                                // writers: the worker, or a caller while no worker runs
    if (At + h + n < KV_LOG_SIZE) {
        CopyMem(gKv.Log + At, Head, h);
        CopyMem(gKv.Log + At + h, Buf, n);
        gKv.LogLen = At + h + n;
    }
}

static VOID KvCrumb(UINT32 N)
{
    HANDLE Key;

    if (KeGetCurrentIrql() == PASSIVE_LEVEL && NT_SUCCESS(KgOpenParams(&Key))) {
        KgRegSet(Key, L"VdecStep", N);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);
    }
}

static VOID VhSave(VOID)
{
}

static VOID VhStep(UINT32 N, CONST CHAR8 *Desc)
{
    VhLog(VH_CYAN, "--- step %u: %a", N, Desc);
    KvCrumb(N);
}

// ---------------------------------------------------------------- locks, events, thread
static VOID KvGateEnter(VOID)
{
    KeEnterCriticalRegion();
    (VOID)KeWaitForSingleObject(&gKvGate, Executive, KernelMode, FALSE, NULL);
}

static VOID KvGateLeave(VOID)
{
    (VOID)KeSetEvent(&gKvGate, IO_NO_INCREMENT, FALSE);
    KeLeaveCriticalRegion();
}

static VOID KvSpin(VOID)
{
    KIRQL Old;

    KeAcquireSpinLock(&gKvLock, &Old);
    gKvIrql = Old;
}

static VOID KvUnspin(VOID)
{
    KeReleaseSpinLock(&gKvLock, gKvIrql);
}

static VOID KvSet(int n)
{
    (VOID)KeSetEvent(&gKvEv[n], IO_NO_INCREMENT, FALSE);
}

static VOID KvWait(int n, UINT32 Ms)
{
    LARGE_INTEGER T;

    T.QuadPart = -(LONGLONG)Ms * 10000;
    (VOID)KeWaitForSingleObject(&gKvEv[n], Executive, KernelMode, FALSE, &T);
}

static VOID KvThreadMain(PVOID Ctx)
{
    UNREFERENCED_PARAMETER(Ctx);
    KvWorker();
    KvCrumb(0);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static BOOLEAN KvThreadStart(VOID)
{
    OBJECT_ATTRIBUTES Oa;
    HANDLE            Th;

    KeClearEvent(&gKvEv[0]);
    KeClearEvent(&gKvEv[1]);
    if (gKvTimer == NULL) {
        gKvTimer = ExAllocateTimer(NULL, NULL, EX_TIMER_HIGH_RESOLUTION);
    }
    InitializeObjectAttributes(&Oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(PsCreateSystemThread(&Th, THREAD_ALL_ACCESS, &Oa, NULL, NULL, KvThreadMain, NULL))) {
        return FALSE;
    }
    (VOID)ObReferenceObjectByHandle(Th, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&gKvThread, NULL);  // cannot fail here
    ZwClose(Th);
    return TRUE;
}

static VOID KvThreadJoin(VOID)
{
    if (gKvThread != NULL) {
        (VOID)KeWaitForSingleObject(gKvThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(gKvThread);
        gKvThread = NULL;
    }
}

// ---------------------------------------------------------------- memory
static VOID KvClean(CONST VOID *Va, UINT64 Len)     // write back and drop these lines: afterwards CPU and hardware agree
{
    ULONG_PTR p = (ULONG_PTR)Va & ~(ULONG_PTR)63, e = (ULONG_PTR)Va + (ULONG_PTR)Len;

    __dsb(_ARM64_BARRIER_SY);
    for (; p < e; p += 64) {
        (VOID)__sys(KV_DC_CIVAC, (__int64)p);
    }
    __dsb(_ARM64_BARRIER_SY);
}

static UINT8 *VhPtr(UINT64 Pa)
{
    ULONG i;

    if (gKvPool != NULL && Pa >= gKv.Ho.Pool && Pa < gKv.Ho.Pool + VH_POOL_SIZE) {
        return gKvPool + (Pa - gKv.Ho.Pool);
    }
    for (i = 0; i < gKvBlocks; i++) {
        if (Pa >= gKvBlock[i].Pa && Pa < gKvBlock[i].Pa + gKvBlock[i].Len) {
            return gKvBlock[i].Va + (Pa - gKvBlock[i].Pa);
        }
    }
    return NULL;
}

static UINT64 VhAlloc(UINT64 Len, BOOLEAN VcpVisible)
{
    PHYSICAL_ADDRESS Lo, Hi, Bd;
    KV_BLOCK        *B;
    UINT64           Pa;
    UINT8           *Va;

    Len = (Len + 0xFFFF) & ~0xFFFFULL;
    if (VcpVisible) {                               // the cores reach only the shared block
        if (gKvPool == NULL || gKvPoolUsed + Len > VH_POOL_SIZE - VH_POOL_FREE) {
            return 0;
        }
        Pa = gKv.Ho.Pool + VH_POOL_FREE + gKvPoolUsed;
        gKvPoolUsed += Len;
        ZeroMem(VhPtr(Pa), Len);                    // the firmware expects cleared memory
        return Pa;
    }
    if (gKvBlocks >= ARRAY_SIZE(gKvBlock)) {
        return 0;
    }
    B = &gKvBlock[gKvBlocks];
    Lo.QuadPart = 0;
    Hi.QuadPart = (LONGLONG)KV_FRAME_TOP;
    Bd.QuadPart = 0;
    B->RawSize = (SIZE_T)(Len + 0x10000);           // 64 KB aligned inside
    B->Raw     = MmAllocateContiguousMemorySpecifyCache(B->RawSize, Lo, Hi, Bd, MmCached);
    if (B->Raw == NULL) {
        VhLog(VH_RED, "KV: Windows has no %u KB in one piece", (UINT32)(B->RawSize >> 10));
        return 0;
    }
    Pa = (UINT64)MmGetPhysicalAddress(B->Raw).QuadPart;
    Va = (UINT8 *)B->Raw + (((Pa + 0xFFFF) & ~0xFFFFULL) - Pa);
    ZeroMem(Va, Len);
    KvClean(Va, Len);
    B->Va  = Va;
    B->Pa  = (Pa + 0xFFFF) & ~0xFFFFULL;
    B->Len = Len;
    KeMemoryBarrier();
    gKvBlocks++;
    return B->Pa;
}

static VOID VhFreeAll(VOID)
{
    while (gKvBlocks != 0) {
        gKvBlocks--;
        KvClean(gKvBlock[gKvBlocks].Va, gKvBlock[gKvBlocks].Len);
        MmFreeContiguousMemorySpecifyCache(gKvBlock[gKvBlocks].Raw, gKvBlock[gKvBlocks].RawSize, MmCached);
        RtlZeroMemory(&gKvBlock[gKvBlocks], sizeof(gKvBlock[0]));
    }
    gKvPoolUsed = 0;
}

static VOID KvForCpu(UINT64 Pa, UINT32 Len)
{
    UINT8 *Va = VhPtr(Pa);

    if (Va != NULL) {
        KvClean(Va, Len);
    }
}

static BOOLEAN KvCopyIn(VOID *To, UINT64 User, UINT32 Len)
{
    if (To == NULL) {
        return FALSE;
    }
    __try {
        ProbeForRead((PVOID)(ULONG_PTR)User, Len, 1);
        CopyMem(To, (PVOID)(ULONG_PTR)User, Len);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }
    return TRUE;
}

static BOOLEAN KvCopyOut(UINT64 User, CONST VOID *From, UINT32 Len)
{
    if (From == NULL) {
        return FALSE;
    }
    __try {
        ProbeForWrite((PVOID)(ULONG_PTR)User, Len, 1);
        CopyMem((PVOID)(ULONG_PTR)User, From, Len);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }
    return TRUE;
}

// ---------------------------------------------------------------- finding what KlimtVcpDxe left
static VOID KvUnmap(VOID)
{
    ULONG i;

    for (i = 0; i < KV_MAPS; i++) {
        if (gKvVa[i] != NULL) {
            MmUnmapIoSpace(gKvVa[i], kKvMap[i].Len);
            gKvVa[i] = NULL;
        }
    }
    if (gKvPool != NULL) {
        MmUnmapIoSpace(gKvPool, VH_POOL_SIZE);
        gKvPool = NULL;
    }
    gKv.Attached = FALSE;
}

static UINT32 KvAttach(VOID)
{
    PHYSICAL_ADDRESS Pa;
    UINT64           P;
    PUCHAR           Va;
    ULONG            i;
    HANDLE           Key;
    BOOLEAN          Found = FALSE;

    if (gKv.Attached) {
        return KV_OK;
    }
    if (NT_SUCCESS(KgOpenParams(&Key))) {
        i = KgRegGet(Key, L"VdecMode", 1);
        ZwClose(Key);
        if (i == 0) {
            return KV_E_OFF;
        }
    }
    for (P = VH_POOL_FIRST; P <= VH_POOL_LAST && !Found; P += 0x01000000ULL) {
        if (KgRangeIsRam(P, VH_POOL_SIZE)) {
            continue;                               // belongs to Windows: nothing was reserved here
        }
        Pa.QuadPart = (LONGLONG)(P + VH_HO_OFS);
        Va = (PUCHAR)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);
        if (Va == NULL) {
            continue;
        }
        CopyMem(&gKv.Ho, Va, sizeof(gKv.Ho));
        MmUnmapIoSpace(Va, PAGE_SIZE);
        Found = (BOOLEAN)(gKv.Ho.Magic == VH_HO_MAGIC && gKv.Ho.Size == sizeof(gKv.Ho) && VhHandoffSum(&gKv.Ho) == 0 &&
                          gKv.Ho.Pool == P && gKv.Ho.PoolSize == VH_POOL_SIZE && gKv.Ho.Area == P);
    }
    if (!Found) {
        RtlZeroMemory(&gKv.Ho, sizeof(gKv.Ho));
        return KV_E_NO_HANDOFF;
    }
    if (gKv.Ho.Version != VH_HO_VERSION) {
        return KV_E_NO_HANDOFF;
    }
    Pa.QuadPart = (LONGLONG)gKv.Ho.Pool;
    gKvPool = (PUCHAR)MmMapIoSpaceEx(Pa, VH_POOL_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (gKvPool == NULL) {
        return KV_E_MEMORY;
    }
    gKv.LogBase = (gKv.Ho.TextLen < KV_LOG_SIZE / 2) ? gKv.Ho.TextLen : KV_LOG_SIZE / 2;
    CopyMem(gKv.Log, gKvPool + VH_HO_TEXT, gKv.LogBase);                // the UEFI part's own log comes first
    gKv.LogLen = gKv.LogBase;
    if (gKv.Ho.Status == 0) {
        for (i = 0; i < KV_MAPS; i++) {
            Pa.QuadPart = (LONGLONG)kKvMap[i].Pa;
            gKvVa[i] = (PUCHAR)MmMapIoSpaceEx(Pa, kKvMap[i].Len, PAGE_READWRITE | PAGE_NOCACHE);
            if (gKvVa[i] == NULL) {
                KvUnmap();
                return KV_E_MEMORY;
            }
        }
    }
    KvAdopt();
    return KV_OK;
}

// The adapter stops or is removed.
static VOID KvShutdown(VOID)
{
    if (gKvReady == 0) {
        return;
    }
    KvGateEnter();
    KvCloseLocked();
    if (!gKv.Dead) {                                // dead: the firmware may still write, nothing is given back
        KvUnmap();
    }
    if (gKvTimer != NULL) {
        (VOID)ExDeleteTimer(gKvTimer, TRUE, TRUE, NULL);
        gKvTimer = NULL;
    }
    KvGateLeave();
}

#pragma warning(pop)
#endif
