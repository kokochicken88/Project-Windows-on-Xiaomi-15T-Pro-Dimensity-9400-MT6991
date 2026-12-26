// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  kmtest_klimtgpu_v0_9_0 - user-mode end-to-end test of the KlimtGpu execution path (pIMP G6).

  Runs as a normal user program on the phone (no admin rights needed).  Uses only the public D3DKMT
  thunks of gdi32.dll (loaded at run time):
    1. find the KlimtGpu adapter (EnumAdapters2 + UMDRIVERPRIVATE magic 'KGLP')
    2. CreateDevice, CreatePagingQueue, CreateContextVirtual (KGCX private data: CS 0, group 1)
    3. CreateAllocation2 x2 with KGAL private data (command buffer 64 KB, target 4 KB, CPU visible)
    4. MapGpuVirtualAddress + MakeResident, wait for the paging fence
    5. Lock2 both, write a CSF command stream into the command buffer that stores
       C0FFEE42 600DF00D at target+0 and a counter at target+8
    6. SubmitCommand (GPU VA + length) and poll the target (3 s)
    7. Monitored fence: SignalSynchronizationObjectFromGpu after the submission, poll its CPU value
    8. 600 more submissions of a store-the-counter stream (more than one ring's worth: ring wrap and
       back-pressure), then poll for the last counter
    9. Escape {KGES, 1}: driver runtime diagnostics, printed
    v0.7.5: the driver's OpenAllocation no longer calls DxgkCbGetHandleData (refused for WDDM 2 drivers),
    so CreateAllocation2 is expected to pass and steps 4-8 run for the first time.
    v0.7.4 (diagnostics for the v0.7.3 CreateAllocation2 refusal):
   10. Escape {KGES, 3}: every DDI call the driver saw during this test, in order, with its NTSTATUS
       (so a refusal by dxgkrnl before the driver, by CreateAllocation or by OpenAllocation is visible)
   11. if CreateAllocation2 failed: the same call again in smaller variants (1 allocation CPU visible,
       1 allocation not CPU visible, 1 allocation without private data) with the driver's
       CreateAllocation / OpenAllocation counters after each
   12. the PanVK (kgdrm) open sequence on its own: ReserveGpuVirtualAddress [32 MB, 64 TB), CreateDevice,
       CreatePagingQueue, Escape {KGES, 2} GPU info - the steps behind vkEnumeratePhysicalDevices
  Every step prints PASS/FAIL; the whole output also goes to kmtest_klimtgpu_v0_9_0.log next to the exe.

  Exit code 0 = all passed.  Nothing is left behind (all objects destroyed, also on failure).
  CS encodings: Mesa genxml v13.xml (MIT) facts, the same ones the v0.6 self-test proved in hardware.
*/
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <d3dkmthk.h>

#define CSI(op, data)   (((UINT64)(op) << 56) | (UINT64)(data))

#define KG_UMD_MAGIC    0x504C474BUL      /* "KGLP" */
#define KGAL_MAGIC      0x4C41474BUL      /* 'KGAL' */
#define KGAL_F_CPU_VISIBLE 0x1
#define KGCX_MAGIC      0x58434B47UL      /* 'GKCX' */
#define KGES_MAGIC      0x5345474BUL      /* 'KGES' */

typedef struct { ULONG Magic, Version, GpuId, ShaderPresentLo, SelfTestResult, RunState, VaBits, Flags; } KG_UMD_INFO;
typedef struct { ULONG Magic, Flags; ULONG64 Size; } KGAL_PRIV;
typedef struct { ULONG Magic, CsIndex, GroupKey, Reserved; } KGCX_PRIV;
typedef struct {
    ULONG Magic, Code, Version, Mode, Run, RunStep, RunFail, LastSubmitted, LastCompleted, PendDepth;
    ULONG SlotStarts, SlotFail, NoSlot, RootUnknown, RootInstalls, TlbFlushes, IrqJob, Completions;
    ULONG MmuFaults, FaultAs, FaultStatus, FaultAddrLo, FaultAddrHi, CsFault, CsFaultInfo, CsFatal, CsFatalInfo;
    ULONG RingFull, GpuSubmits, PteWrites, RootSetCount, LastRootLo, LastRootHi, LastRootSeg;
    ULONG SlotFence[7];
    ULONG Allocs, VaBits, TilerOom;
    ULONG AllocCalls, AllocRefused, AllocWhy, OpenCalls, OpenFails, OpenWhy, DestroyAllocCalls, TraceN;   /* v0.7.4 */
    ULONG ThreadBeats, ThreadWhere, UptimeSec;
} KG_ESC_DIAG;
#define KG_TRACE_N 128
typedef struct { ULONG Magic, Code, TraceN, Count, Entry[KG_TRACE_N * 2]; } KG_ESC_TRACE;   /* v0.7.4: code 3 */
typedef struct {                                                    /* code 2 (same layout as the driver) */
    ULONG   Magic, Code, Valid;
    ULONG   GpuId, GpuRevId, CsfId, L2Features, CoreFeatures, TilerFeatures, MemFeatures, MmuFeatures;
    ULONG   AsPresent, ThreadMaxThreads, ThreadMaxWorkgroupSize, ThreadMaxBarrierSize, ThreadFeatures;
    ULONG   TextureFeatures[4];
    ULONG   CoherencyFeatures;
    ULONG   GpuFeaturesLo, GpuFeaturesHi;
    ULONG   ShaderPresentLo, ShaderPresentHi, TilerPresentLo, TilerPresentHi, L2PresentLo, L2PresentHi;
    ULONG   CsgCount, CsPerCsg, CsFeatures, SlotsUsable, CsUsable, VaBits;
    ULONG64 TimestampFreq, Timestamp, KernelVaBase;
} KG_ESC_GPUINFO;

typedef NTSTATUS (APIENTRY *PFN_ENUM2)(D3DKMT_ENUMADAPTERS2 *);
typedef NTSTATUS (APIENTRY *PFN_QAI)(D3DKMT_QUERYADAPTERINFO *);
typedef NTSTATUS (APIENTRY *PFN_CLOSEADAPTER)(D3DKMT_CLOSEADAPTER *);
typedef NTSTATUS (APIENTRY *PFN_CREATEDEVICE)(D3DKMT_CREATEDEVICE *);
typedef NTSTATUS (APIENTRY *PFN_DESTROYDEVICE)(D3DKMT_DESTROYDEVICE *);
typedef NTSTATUS (APIENTRY *PFN_CREATEPQ)(D3DKMT_CREATEPAGINGQUEUE *);
typedef NTSTATUS (APIENTRY *PFN_DESTROYPQ)(D3DDDI_DESTROYPAGINGQUEUE *);
typedef NTSTATUS (APIENTRY *PFN_CREATECTXV)(D3DKMT_CREATECONTEXTVIRTUAL *);
typedef NTSTATUS (APIENTRY *PFN_DESTROYCTX)(D3DKMT_DESTROYCONTEXT *);
typedef NTSTATUS (APIENTRY *PFN_CREATEALLOC2)(D3DKMT_CREATEALLOCATION *);
typedef NTSTATUS (APIENTRY *PFN_DESTROYALLOC2)(D3DKMT_DESTROYALLOCATION2 *);
typedef NTSTATUS (APIENTRY *PFN_MAPGVA)(D3DDDI_MAPGPUVIRTUALADDRESS *);
typedef NTSTATUS (APIENTRY *PFN_MAKERES)(D3DDDI_MAKERESIDENT *);
typedef NTSTATUS (APIENTRY *PFN_LOCK2)(D3DKMT_LOCK2 *);
typedef NTSTATUS (APIENTRY *PFN_UNLOCK2)(D3DKMT_UNLOCK2 *);
typedef NTSTATUS (APIENTRY *PFN_SUBMIT)(D3DKMT_SUBMITCOMMAND *);
typedef NTSTATUS (APIENTRY *PFN_ESCAPE)(D3DKMT_ESCAPE *);
typedef NTSTATUS (APIENTRY *PFN_CREATESYNC2)(D3DKMT_CREATESYNCHRONIZATIONOBJECT2 *);
typedef NTSTATUS (APIENTRY *PFN_DESTROYSYNC)(D3DKMT_DESTROYSYNCHRONIZATIONOBJECT *);
typedef NTSTATUS (APIENTRY *PFN_SIGNALGPU)(D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU *);
typedef NTSTATUS (APIENTRY *PFN_RESERVEVA)(D3DDDI_RESERVEGPUVIRTUALADDRESS *);
typedef NTSTATUS (APIENTRY *PFN_FREEVA)(D3DKMT_FREEGPUVIRTUALADDRESS *);

static struct {
    PFN_ENUM2 Enum2; PFN_QAI Qai; PFN_CLOSEADAPTER CloseAdapter; PFN_CREATEDEVICE CreateDevice;
    PFN_DESTROYDEVICE DestroyDevice; PFN_CREATEPQ CreatePq; PFN_DESTROYPQ DestroyPq; PFN_CREATECTXV CreateCtxV;
    PFN_DESTROYCTX DestroyCtx; PFN_CREATEALLOC2 CreateAlloc2; PFN_DESTROYALLOC2 DestroyAlloc2; PFN_MAPGVA MapGva;
    PFN_MAKERES MakeRes; PFN_LOCK2 Lock2; PFN_UNLOCK2 Unlock2; PFN_SUBMIT Submit; PFN_ESCAPE Escape;
    PFN_CREATESYNC2 CreateSync2; PFN_DESTROYSYNC DestroySync; PFN_SIGNALGPU SignalGpu;
    PFN_RESERVEVA ReserveVa; PFN_FREEVA FreeVa;
} K;

static FILE *gLog;
static int   gFails;

static void Out(const char *Fmt, ...)
{
    va_list Ap;

    va_start(Ap, Fmt);
    vprintf(Fmt, Ap);
    va_end(Ap);
    if (gLog != NULL) {
        va_start(Ap, Fmt);
        vfprintf(gLog, Fmt, Ap);
        va_end(Ap);
        fflush(gLog);
    }
}

static int Check(const char *Step, NTSTATUS St)
{
    Out("  %-44s %s (0x%08lX)\n", Step, (St >= 0) ? "PASS" : "FAIL", (unsigned long)St);
    if (St < 0) {
        gFails++;
    }
    return St >= 0;
}

static int Expect(const char *Step, int Ok, const char *Detail)
{
    Out("  %-44s %s  %s\n", Step, Ok ? "PASS" : "FAIL", Detail);
    if (!Ok) {
        gFails++;
    }
    return Ok;
}

static int Load(void)
{
    HMODULE G = LoadLibraryW(L"gdi32.dll");

    if (G == NULL) {
        return 0;
    }
#define L_(f, n) (*(FARPROC *)&K.f = GetProcAddress(G, n), K.f != NULL)
    return L_(Enum2, "D3DKMTEnumAdapters2") && L_(Qai, "D3DKMTQueryAdapterInfo") &&
           L_(CloseAdapter, "D3DKMTCloseAdapter") && L_(CreateDevice, "D3DKMTCreateDevice") &&
           L_(DestroyDevice, "D3DKMTDestroyDevice") && L_(CreatePq, "D3DKMTCreatePagingQueue") &&
           L_(DestroyPq, "D3DKMTDestroyPagingQueue") && L_(CreateCtxV, "D3DKMTCreateContextVirtual") &&
           L_(DestroyCtx, "D3DKMTDestroyContext") && L_(CreateAlloc2, "D3DKMTCreateAllocation2") &&
           L_(DestroyAlloc2, "D3DKMTDestroyAllocation2") && L_(MapGva, "D3DKMTMapGpuVirtualAddress") &&
           L_(MakeRes, "D3DKMTMakeResident") && L_(Lock2, "D3DKMTLock2") && L_(Unlock2, "D3DKMTUnlock2") &&
           L_(Submit, "D3DKMTSubmitCommand") && L_(Escape, "D3DKMTEscape") &&
           L_(CreateSync2, "D3DKMTCreateSynchronizationObject2") &&
           L_(DestroySync, "D3DKMTDestroySynchronizationObject") &&
           L_(SignalGpu, "D3DKMTSignalSynchronizationObjectFromGpu") &&
           L_(ReserveVa, "D3DKMTReserveGpuVirtualAddress") && L_(FreeVa, "D3DKMTFreeGpuVirtualAddress");
#undef L_
}

/* Waits until *Fence >= Want (paging / monitored fence CPU mapping), up to Ms. */
static int WaitFence(volatile UINT64 *Fence, UINT64 Want, DWORD Ms)
{
    DWORD T0 = GetTickCount();

    while (*Fence < Want) {
        if (GetTickCount() - T0 > Ms) {
            return 0;
        }
        Sleep(1);
    }
    return 1;
}

static NTSTATUS Esc(D3DKMT_HANDLE hAdapter, D3DKMT_HANDLE hDevice, void *Data, UINT Size)
{
    D3DKMT_ESCAPE E;

    memset(&E, 0, sizeof(E));
    E.hAdapter              = hAdapter;
    E.hDevice               = hDevice;
    E.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    E.pPrivateDriverData    = Data;
    E.PrivateDriverDataSize = Size;
    return K.Escape(&E);
}

/* v0.7.4: driver allocation counters (Escape 1) */
static int Counters(D3DKMT_HANDLE hAdapter, KG_ESC_DIAG *E)
{
    memset(E, 0, sizeof(*E));
    E->Magic = KGES_MAGIC;
    E->Code  = 1;
    return Esc(hAdapter, 0, E, sizeof(*E)) >= 0;
}

static void CountersDelta(const char *Label, const KG_ESC_DIAG *B, const KG_ESC_DIAG *A)
{
    Out("      driver %-26s CreateAllocation calls +%lu refused +%lu (why %lu)  OpenAllocation calls +%lu failed +%lu (why %lu)  DestroyAllocation +%lu  live allocs %lu\n",
        Label, A->AllocCalls - B->AllocCalls, A->AllocRefused - B->AllocRefused, A->AllocWhy,
        A->OpenCalls - B->OpenCalls, A->OpenFails - B->OpenFails, A->OpenWhy,
        A->DestroyAllocCalls - B->DestroyAllocCalls, A->Allocs);
}

static const char *DdiName(ULONG D)
{
    static const char *N[] = { "?", "StartDevice", "QueryAdapterInfo", "StopDevice", "CreateDevice", "CreateContext",
        "CreateProcess", "DestroyProcess", "GetNodeMetadata", "CalibrateGpuClock", "GetRootPageTableSize",
        "SetRootPageTable", "BuildPagingBuffer", "SubmitCommand", "SubmitCommandVirtual", "CreateAllocation",
        "DescribeAllocation", "GetStandardAllocationDriverData", "Escape", "QueryChildRelations",
        "QueryChildStatus", "QueryDeviceDescriptor", "SetPowerState", "SetStablePowerState", "ControlInterrupt",
        "GetScanLine", "SetVidPnSourceAddress", "IsSupportedVidPn", "RecommendFunctionalVidPn",
        "EnumVidPnCofuncModality", "SetVidPnSourceVisibility", "CommitVidPn", "UpdateActiveVidPnPresentPath",
        "RecommendMonitorModes", "QueryVidPnHWCapability", "SetPointerPosition", "SetPointerShape",
        "SystemDisplayEnable", "SystemDisplayWrite", "StopDeviceAndReleasePostDisplayOwnership", "PreemptCommand",
        "ResetFromTimeout", "DestroyDevice", "OpenAllocation", "CloseAllocation", "DestroyAllocation",
        "DestroyContext", "Render", "Present", "Patch" };
    return (D < sizeof(N) / sizeof(N[0])) ? N[D] : "ddi?";
}

static const char *PagingOp(ULONG A)
{
    static const char *N[] = { "?", "TRANSFER", "FILL", "DISCARDCONTENT", "READPHYSICAL", "WRITEPHYSICAL",
        "MAPAPERTURESEGMENT", "UNMAPAPERTURESEGMENT", "SPECIALLOCKTRANSFER", "UPDATECONTEXTALLOCATION",
        "NOTIFYRESIDENCY", "SIGNALMONITOREDFENCE", "MAPAPERTURESEGMENT2", "UPDATEPAGETABLE", "FLUSHTLB",
        "COPYPAGETABLEENTRIES", "UPDATECONTEXTALLOCATION2", "NOTIFYALLOCATION" };
    return (A < sizeof(N) / sizeof(N[0])) ? N[A] : "op?";
}

/* v0.7.4: the DDI calls since TraceN = From (Escape 3, ring of the last 128) */
static void DumpTrace(D3DKMT_HANDLE hAdapter, ULONG From)
{
    static KG_ESC_TRACE T;
    ULONG               i, Skip, Want;

    memset(&T, 0, sizeof(T));
    T.Magic = KGES_MAGIC;
    T.Code  = 3;
    if (!Check("Escape DDI trace (code 3)", Esc(hAdapter, 0, &T, sizeof(T)))) {
        return;
    }
    Want = T.TraceN - From;
    Skip = (T.Count > Want) ? T.Count - Want : 0;
    Out("    DDI calls during this test: %lu (driver total %lu%s)\n", Want, T.TraceN,
        Want > T.Count ? "; only the last 128 are kept" : "");
    for (i = Skip; i < T.Count; i++) {
        ULONG C = T.Entry[i * 2], St = T.Entry[i * 2 + 1], D = C >> 16, A = C & 0xFFFF;

        if (D == 12) {
            Out("    %4lu  %-32s %-24s -> 0x%08lX\n", From + (i - Skip), DdiName(D), PagingOp(A), St);
        } else {
            Out("    %4lu  %-32s arg 0x%04lX%-14s -> 0x%08lX\n", From + (i - Skip), DdiName(D), A, "", St);
        }
    }
}

/* v0.7.4: one CreateAllocation2 attempt (destroyed right away), with the driver counters around it */
static void AllocVariant(D3DKMT_HANDLE hAdapter, D3DKMT_HANDLE hDevice, const char *Name, ULONG Flags,
                         ULONG64 Size, int WithPriv)
{
    D3DKMT_CREATEALLOCATION C;
    D3DDDI_ALLOCATIONINFO2  AI;
    KGAL_PRIV               P = { KGAL_MAGIC, Flags, Size };
    KG_ESC_DIAG             B, A;
    NTSTATUS                St;

    Counters(hAdapter, &B);
    memset(&C, 0, sizeof(C));
    memset(&AI, 0, sizeof(AI));
    if (WithPriv) {
        AI.pPrivateDriverData    = &P;
        AI.PrivateDriverDataSize = sizeof(P);
    }
    C.hDevice          = hDevice;
    C.NumAllocations   = 1;
    C.pAllocationInfo2 = &AI;
    St = K.CreateAlloc2(&C);
    Out("    variant %-40s 0x%08lX\n", Name, (unsigned long)St);
    if (St >= 0 && AI.hAllocation) {
        D3DKMT_DESTROYALLOCATION2 D;
        memset(&D, 0, sizeof(D));
        D.hDevice          = hDevice;
        D.phAllocationList = &AI.hAllocation;
        D.AllocationCount  = 1;
        (void)K.DestroyAlloc2(&D);
    }
    Counters(hAdapter, &A);
    CountersDelta("", &B, &A);
}

/* v0.7.4: what kgdrm_open (PanVK) does, step by step, in a device of its own */
static void KgdrmOpen(D3DKMT_HANDLE hAdapter)
{
    static const UINT64 Starts[] = { 0x2000000ull, 0x4000000ull, 0x10000000ull, 0x40000000ull };
    D3DDDI_RESERVEGPUVIRTUALADDRESS R;
    D3DKMT_CREATEDEVICE             D;
    D3DKMT_CREATEPAGINGQUEUE        P;
    KG_ESC_GPUINFO                  G;
    D3DKMT_HANDLE                   hDev = 0, hQ = 0;
    UINT64                          Base = 0, Size = 0;
    NTSTATUS                        St = 0;
    char                            B[160];
    unsigned                        i;

    Out("  -- PanVK (kgdrm) open sequence --\n");
    for (i = 0; i < sizeof(Starts) / sizeof(Starts[0]); i++) {
        memset(&R, 0, sizeof(R));
        R.hAdapter       = hAdapter;
        R.BaseAddress    = Starts[i];
        R.MinimumAddress = 0;
        R.MaximumAddress = 0;
        R.Size           = (1ull << 46) - Starts[i];
        St = K.ReserveVa(&R);
        sprintf(B, "ReserveGpuVirtualAddress base %llX size %llX", (unsigned long long)Starts[i],
                (unsigned long long)R.Size);
        Out("    %-60s 0x%08lX -> %016llX\n", B, (unsigned long)St, (unsigned long long)R.VirtualAddress);
        if (St >= 0) {
            Base = R.VirtualAddress;
            Size = R.Size;
            break;
        }
    }
    if (!Expect("kgdrm: VA range reserved", Size != 0, "")) {
        /* the same reservation without a fixed base, to see whether only the base is refused */
        memset(&R, 0, sizeof(R));
        R.hAdapter = hAdapter;
        R.Size     = 1ull << 32;
        St = K.ReserveVa(&R);
        Out("    ReserveGpuVirtualAddress 4 GB anywhere %-20s 0x%08lX -> %016llX\n", "", (unsigned long)St,
            (unsigned long long)R.VirtualAddress);
        if (St >= 0) {
            D3DKMT_FREEGPUVIRTUALADDRESS F;
            memset(&F, 0, sizeof(F));
            F.hAdapter = hAdapter; F.BaseAddress = R.VirtualAddress; F.Size = R.Size;
            (void)K.FreeVa(&F);
        }
        memset(&R, 0, sizeof(R));
        R.hAdapter       = hAdapter;
        R.BaseAddress    = 0x2000000ull;
        R.Size           = 1ull << 32;
        St = K.ReserveVa(&R);
        Out("    ReserveGpuVirtualAddress 4 GB at 32 MB %-20s 0x%08lX -> %016llX\n", "", (unsigned long)St,
            (unsigned long long)R.VirtualAddress);
        if (St >= 0) {
            D3DKMT_FREEGPUVIRTUALADDRESS F;
            memset(&F, 0, sizeof(F));
            F.hAdapter = hAdapter; F.BaseAddress = R.VirtualAddress; F.Size = R.Size;
            (void)K.FreeVa(&F);
        }
    }
    memset(&D, 0, sizeof(D));
    D.hAdapter = hAdapter;
    St = K.CreateDevice(&D);
    hDev = D.hDevice;
    if (Check("kgdrm: CreateDevice", St)) {
        memset(&P, 0, sizeof(P));
        P.hDevice  = hDev;
        P.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
        St = K.CreatePq(&P);
        hQ = P.hPagingQueue;
        if (Check("kgdrm: CreatePagingQueue", St)) {
            memset(&G, 0, sizeof(G));
            G.Magic = KGES_MAGIC;
            G.Code  = 2;
            St = Esc(hAdapter, hDev, &G, sizeof(G));
            sprintf(B, "valid %lu gpu %08lX csf %08lX cores %08lX VA %lu", G.Valid, G.GpuId, G.CsfId,
                    G.ShaderPresentLo, G.VaBits);
            Expect("kgdrm: Escape GPU info (code 2)", St >= 0 && G.Valid != 0, B);
        }
    }
    if (hQ)   { D3DDDI_DESTROYPAGINGQUEUE X; X.hPagingQueue = hQ; (void)K.DestroyPq(&X); }
    if (hDev) { D3DKMT_DESTROYDEVICE X; X.hDevice = hDev; (void)K.DestroyDevice(&X); }
    if (Size) {
        D3DKMT_FREEGPUVIRTUALADDRESS F;
        memset(&F, 0, sizeof(F));
        F.hAdapter = hAdapter; F.BaseAddress = Base; F.Size = Size;
        St = K.FreeVa(&F);
        Check("kgdrm: FreeGpuVirtualAddress", St);
    }
}

static void Diag(D3DKMT_HANDLE hAdapter, D3DKMT_HANDLE hDevice)
{
    KG_ESC_DIAG    E;
    D3DKMT_ESCAPE  Esc;
    NTSTATUS       St;
    int            i;

    memset(&E, 0, sizeof(E));
    E.Magic = KGES_MAGIC;
    E.Code  = 1;
    memset(&Esc, 0, sizeof(Esc));
    Esc.hAdapter              = hAdapter;
    Esc.hDevice               = hDevice;
    Esc.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    Esc.pPrivateDriverData    = &E;
    Esc.PrivateDriverDataSize = sizeof(E);
    St = K.Escape(&Esc);
    if (!Check("Escape diagnostics", St)) {
        return;
    }
    Out("    version %08lX mode %lu run %lu step %lu fail %08lX  VA bits %lu\n", E.Version, E.Mode, E.Run,
        E.RunStep, E.RunFail, E.VaBits);
    Out("    fences submitted %lu completed %lu pending %lu  gpu submits %lu completions %lu irq %lu\n",
        E.LastSubmitted, E.LastCompleted, E.PendDepth, E.GpuSubmits, E.Completions, E.IrqJob);
    Out("    slots started %lu failed %lu none %lu  root unknown %lu installs %lu sets %lu (last %08lX%08lX seg %lu)\n",
        E.SlotStarts, E.SlotFail, E.NoSlot, E.RootUnknown, E.RootInstalls, E.RootSetCount, E.LastRootHi,
        E.LastRootLo, E.LastRootSeg);
    Out("    tlb flushes %lu pte writes %lu ring full %lu allocs %lu tiler oom %lu\n", E.TlbFlushes, E.PteWrites,
        E.RingFull, E.Allocs, E.TilerOom);
    Out("    mmu faults %lu (as %lu status %08lX addr %08lX%08lX)  cs fault %08lX/%08lX fatal %08lX/%08lX\n",
        E.MmuFaults, E.FaultAs, E.FaultStatus, E.FaultAddrHi, E.FaultAddrLo, E.CsFault, E.CsFaultInfo,
        E.CsFatal, E.CsFatalInfo);
    Out("    slot fences:");
    for (i = 0; i < 7; i++) {
        Out(" %lu", E.SlotFence[i]);
    }
    Out("\n");
    Out("    CreateAllocation calls %lu refused %lu (why %lu)  OpenAllocation calls %lu failed %lu (why %lu)  DestroyAllocation calls %lu\n",
        E.AllocCalls, E.AllocRefused, E.AllocWhy, E.OpenCalls, E.OpenFails, E.OpenWhy, E.DestroyAllocCalls);
    Out("      (why: CreateAllocation 1 args 2 private data 3 memory; OpenAllocation 1 args 2 nothing pending 3 not KGAL 4 not a create open 5 count mismatch)\n");
    Out("    driver uptime %lu s  worker thread passes %lu (about one per 10 s)  at %lu (10 = waiting: normal)\n",
        E.UptimeSec, E.ThreadBeats, E.ThreadWhere);
}

int main(void)
{
    D3DKMT_ADAPTERINFO      Ad[16];
    D3DKMT_ENUMADAPTERS2    En;
    D3DKMT_HANDLE           hAdapter = 0, hDevice = 0, hPq = 0, hCtx = 0, hFence = 0;
    D3DKMT_HANDLE           hAlloc[2] = { 0, 0 };
    D3DGPU_VIRTUAL_ADDRESS  Va[2] = { 0, 0 };
    volatile UINT64        *PqFence = NULL, *MonFence = NULL;
    volatile ULONG         *Tgt = NULL;
    UINT64                 *Cmd = NULL;
    KG_UMD_INFO             Info;
    KG_ESC_DIAG             Cnt0, Cnt1;
    ULONG                   Trace0 = 0;
    int                     AllocFailed = 0;
    ULONG                   i, n;
    NTSTATUS                St;
    char                    Path[MAX_PATH], Buf[160];
    DWORD                   T0;

    if (GetModuleFileNameA(NULL, Path, MAX_PATH) > 4) {
        strcpy(Path + strlen(Path) - 4, ".log");
        gLog = fopen(Path, "w");
    }
    Out("kmtest_klimtgpu_v0_9_0 - KlimtGpu v0.7.6 execution path test\n");
    if (!Expect("load D3DKMT thunks (gdi32)", Load(), "")) {
        return 2;
    }

    /* 1. adapter */
    memset(&En, 0, sizeof(En));
    En.NumAdapters = 16;
    En.pAdapters   = Ad;
    St = K.Enum2(&En);
    if (!Check("EnumAdapters2", St)) {
        return 2;
    }
    memset(&Info, 0, sizeof(Info));
    for (i = 0; i < En.NumAdapters; i++) {
        D3DKMT_QUERYADAPTERINFO Q;
        KG_UMD_INFO             Try;

        memset(&Try, 0, sizeof(Try));
        memset(&Q, 0, sizeof(Q));
        Q.hAdapter              = Ad[i].hAdapter;
        Q.Type                  = KMTQAITYPE_UMDRIVERPRIVATE;
        Q.pPrivateDriverData    = &Try;
        Q.PrivateDriverDataSize = sizeof(Try);
        if (hAdapter == 0 && K.Qai(&Q) >= 0 && Try.Magic == KG_UMD_MAGIC) {   /* v0.7.3: keep the match */
            hAdapter = Ad[i].hAdapter;
            Info     = Try;
        } else {
            D3DKMT_CLOSEADAPTER C;
            C.hAdapter = Ad[i].hAdapter;
            (void)K.CloseAdapter(&C);
        }
    }
    sprintf(Buf, "version %08lX gpu %08lX selftest %lu run %lu VA %lu", Info.Version, Info.GpuId,
            Info.SelfTestResult, Info.RunState, Info.VaBits);
    if (!Expect("KlimtGpu adapter found", hAdapter != 0, hAdapter ? Buf : "(not found)")) {
        return 2;
    }
    Expect("driver is v0.7.6 (this package)", Info.Version >= 0x760,
           Info.Version >= 0x760 ? "" : "older driver (install KlimtGpu v0.7.6 and restart)");
    if (Counters(hAdapter, &Cnt0)) {
        Trace0 = Cnt0.TraceN;
    }
    Expect("driver is v0.7 or newer", Info.Version >= 0x700, "");
    Expect("Mode 2 runtime up (RunState 1)", Info.RunState == 1,
           Info.RunState == 1 ? "" : "set Parameters\\Mode = 2 (install_klimtgpu_v0_9_0.cmd) and reboot");

    /* 2. device, paging queue, context */
    {
        D3DKMT_CREATEDEVICE D;
        memset(&D, 0, sizeof(D));
        D.hAdapter = hAdapter;
        St = K.CreateDevice(&D);
        hDevice = D.hDevice;
        if (!Check("CreateDevice", St)) goto Done;
    }
    {
        D3DKMT_CREATEPAGINGQUEUE P;
        memset(&P, 0, sizeof(P));
        P.hDevice  = hDevice;
        P.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
        St = K.CreatePq(&P);
        hPq     = P.hPagingQueue;
        PqFence = (volatile UINT64 *)P.FenceValueCPUVirtualAddress;
        if (!Check("CreatePagingQueue", St)) goto Done;
    }
    {
        D3DKMT_CREATECONTEXTVIRTUAL C;
        KGCX_PRIV X = { KGCX_MAGIC, 0, 1, 0 };
        memset(&C, 0, sizeof(C));
        C.hDevice               = hDevice;
        C.NodeOrdinal           = 0;
        C.EngineAffinity        = 1;
        C.pPrivateDriverData    = &X;
        C.PrivateDriverDataSize = sizeof(X);
        C.ClientHint            = D3DKMT_CLIENTHINT_UNKNOWN;
        St = K.CreateCtxV(&C);
        hCtx = C.hContext;
        if (!Check("CreateContextVirtual (CS 0, group 1)", St)) goto Done;
    }

    /* 3. allocations */
    {
        D3DKMT_CREATEALLOCATION  C;
        D3DDDI_ALLOCATIONINFO2   AI[2];
        KGAL_PRIV                P[2] = { { KGAL_MAGIC, KGAL_F_CPU_VISIBLE, 0x10000 },
                                          { KGAL_MAGIC, KGAL_F_CPU_VISIBLE, 0x1000 } };
        memset(&C, 0, sizeof(C));
        memset(AI, 0, sizeof(AI));
        for (i = 0; i < 2; i++) {
            AI[i].pPrivateDriverData    = &P[i];
            AI[i].PrivateDriverDataSize = sizeof(P[i]);
        }
        C.hDevice          = hDevice;
        C.NumAllocations   = 2;
        C.pAllocationInfo2 = AI;
        Counters(hAdapter, &Cnt1);
        St = K.CreateAlloc2(&C);
        hAlloc[0] = AI[0].hAllocation;
        hAlloc[1] = AI[1].hAllocation;
        if (!Check("CreateAllocation2 (KGAL x2)", St)) {
            KG_ESC_DIAG Cnt2;

            AllocFailed = 1;
            hAlloc[0] = hAlloc[1] = 0;
            Counters(hAdapter, &Cnt2);
            CountersDelta("", &Cnt1, &Cnt2);
            Out("  -- CreateAllocation2 variants --\n");
            AllocVariant(hAdapter, hDevice, "1 x 64 KB CPU visible", KGAL_F_CPU_VISIBLE, 0x10000, 1);
            AllocVariant(hAdapter, hDevice, "1 x 64 KB not CPU visible", 0, 0x10000, 1);
            AllocVariant(hAdapter, hDevice, "1 x 4 KB CPU visible", KGAL_F_CPU_VISIBLE, 0x1000, 1);
            AllocVariant(hAdapter, hDevice, "1 without private data (driver refuses)", 0, 0, 0);
            goto Done;
        }
    }

    /* 4. GPU VA + residency */
    {
        UINT64 Want = 0;
        for (i = 0; i < 2; i++) {
            D3DDDI_MAPGPUVIRTUALADDRESS M;
            memset(&M, 0, sizeof(M));
            M.hPagingQueue      = hPq;
            M.hAllocation       = hAlloc[i];
            M.SizeInPages       = (i == 0) ? 16 : 1;
            M.Protection.Write  = 1;
            M.Protection.Execute = 1;
            St = K.MapGva(&M);
            Va[i] = M.VirtualAddress;
            if (M.PagingFenceValue > Want) Want = M.PagingFenceValue;
            sprintf(Buf, "MapGpuVirtualAddress %s -> %016llX", i ? "target" : "commands",
                    (unsigned long long)Va[i]);
            if (!Check(Buf, St)) goto Done;
        }
        {
            D3DDDI_MAKERESIDENT R;
            memset(&R, 0, sizeof(R));
            R.hPagingQueue   = hPq;
            R.NumAllocations = 2;
            R.AllocationList = hAlloc;
            St = K.MakeRes(&R);
            if (St == 0x103 /* STATUS_PENDING */ || St >= 0) {
                if (R.PagingFenceValue > Want) Want = R.PagingFenceValue;
                St = 0;
            }
            if (!Check("MakeResident", St)) goto Done;
        }
        sprintf(Buf, "fence %llu", (unsigned long long)Want);
        if (!Expect("paging fence reached", PqFence != NULL && WaitFence(PqFence, Want, 5000), Buf)) goto Done;
    }

    /* 5. CPU mappings + command stream */
    {
        D3DKMT_LOCK2 L;
        memset(&L, 0, sizeof(L));
        L.hDevice = hDevice; L.hAllocation = hAlloc[0];
        St = K.Lock2(&L);
        Cmd = (UINT64 *)L.pData;
        if (!Check("Lock2 commands", St)) goto Done;
        memset(&L, 0, sizeof(L));
        L.hDevice = hDevice; L.hAllocation = hAlloc[1];
        St = K.Lock2(&L);
        Tgt = (volatile ULONG *)L.pData;
        if (!Check("Lock2 target", St)) goto Done;
    }
    for (i = 0; i < 1024; i++) Tgt[i] = 0x11111111;
    n = 0;
    Cmd[n++] = CSI(1, (0ULL << 48) | (Va[1] & 0xFFFFFFFFFFFFULL));          /* MOVE48 r0 = target      */
    Cmd[n++] = CSI(2, (2ULL << 48) | 0xC0FFEE42);                           /* MOVE32 r2               */
    Cmd[n++] = CSI(2, (3ULL << 48) | 0x600DF00D);                           /* MOVE32 r3               */
    Cmd[n++] = CSI(21, (2ULL << 48) | (0ULL << 40) | (3ULL << 16) | 0);     /* STORE_MULTIPLE r2..r3   */
    Cmd[n++] = CSI(3, 1ULL << 16);                                          /* WAIT sb0                */
    Cmd[n++] = CSI(2, (4ULL << 48) | 1);                                    /* MOVE32 r4 = 1           */
    Cmd[n++] = CSI(21, (4ULL << 48) | (0ULL << 40) | (1ULL << 16) | 8);     /* STORE r4 -> target+8    */
    Cmd[n++] = CSI(3, 1ULL << 16);                                          /* WAIT sb0                */
    MemoryBarrier();

    /* 6. submit + poll */
    {
        D3DKMT_SUBMITCOMMAND S;
        memset(&S, 0, sizeof(S));
        S.Commands              = Va[0];
        S.CommandLength         = n * 8;
        S.BroadcastContextCount = 1;
        S.BroadcastContext[0]   = hCtx;
        St = K.Submit(&S);
        if (!Check("SubmitCommand (8 instructions)", St)) goto Done;
    }
    T0 = GetTickCount();
    while (Tgt[2] != 1 && GetTickCount() - T0 < 3000) Sleep(1);
    sprintf(Buf, "%08lX %08lX %08lX  (%lu ms)", Tgt[0], Tgt[1], Tgt[2], GetTickCount() - T0);
    Expect("GPU wrote the target", Tgt[0] == 0xC0FFEE42 && Tgt[1] == 0x600DF00D && Tgt[2] == 1, Buf);

    /* 7. monitored fence signalled after the work */
    {
        D3DKMT_CREATESYNCHRONIZATIONOBJECT2 C;
        D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU G;
        UINT64 V = 1;
        memset(&C, 0, sizeof(C));
        C.hDevice   = hDevice;
        C.Info.Type = D3DDDI_MONITORED_FENCE;
        C.Info.MonitoredFence.InitialFenceValue = 0;
        St = K.CreateSync2(&C);
        hFence   = C.hSyncObject;
        MonFence = (volatile UINT64 *)C.Info.MonitoredFence.FenceValueCPUVirtualAddress;
        if (Check("CreateSynchronizationObject2 (monitored fence)", St)) {
            memset(&G, 0, sizeof(G));
            G.hContext = hCtx;
            G.ObjectCount = 1;
            G.ObjectHandleArray = &hFence;
            G.MonitoredFenceValueArray = &V;
            St = K.SignalGpu(&G);
            if (Check("SignalSynchronizationObjectFromGpu", St)) {
                Expect("monitored fence reached 1", MonFence != NULL && WaitFence(MonFence, 1, 3000), "");
            }
        }
    }

    /* 8. 600 submissions (ring wrap + back-pressure): chunk k stores k+2 at target+8 */
    {
        ULONG Ok = 1;
        for (i = 0; i < 600; i++) {
            UINT64 *C = Cmd + 16 + (i % 512) * 8;            /* 64-byte chunks after the first stream */
            D3DKMT_SUBMITCOMMAND S;

            if (i >= 512) {
                /* reusing a chunk: wait until the GPU is past the submission that used it */
                T0 = GetTickCount();
                while (Tgt[2] < i - 512 + 2 + 1 && GetTickCount() - T0 < 3000) Sleep(0);
            }
            C[0] = CSI(1, (0ULL << 48) | (Va[1] & 0xFFFFFFFFFFFFULL));
            C[1] = CSI(2, (4ULL << 48) | (i + 2));
            C[2] = CSI(21, (4ULL << 48) | (0ULL << 40) | (1ULL << 16) | 8);
            C[3] = CSI(3, 1ULL << 16);
            MemoryBarrier();
            memset(&S, 0, sizeof(S));
            S.Commands              = Va[0] + (UINT64)((PUCHAR)C - (PUCHAR)Cmd);
            S.CommandLength         = 4 * 8;
            S.BroadcastContextCount = 1;
            S.BroadcastContext[0]   = hCtx;
            St = K.Submit(&S);
            if (St < 0) {
                Ok = 0;
                break;
            }
        }
        sprintf(Buf, "stopped at %lu", i);
        Expect("600 submissions accepted", Ok, Ok ? "" : Buf);
        T0 = GetTickCount();
        while (Tgt[2] != 601 && GetTickCount() - T0 < 5000) Sleep(1);
        sprintf(Buf, "last value %lu (want 601, %lu ms)", Tgt[2], GetTickCount() - T0);
        Expect("all 600 executed in order", Tgt[2] == 601, Buf);
    }

Done:
    if (hAdapter != 0) {
        Diag(hAdapter, hDevice);
        DumpTrace(hAdapter, Trace0);
    }
    /* cleanup (reverse order) */
    if (hFence) { D3DKMT_DESTROYSYNCHRONIZATIONOBJECT D; D.hSyncObject = hFence; (void)K.DestroySync(&D); }
    for (i = 0; i < 2; i++) {
        if (hAlloc[i] && ((i == 0 && Cmd) || (i == 1 && Tgt))) {
            D3DKMT_UNLOCK2 U; U.hDevice = hDevice; U.hAllocation = hAlloc[i]; (void)K.Unlock2(&U);
        }
    }
    if (hAlloc[0] || hAlloc[1]) {
        D3DKMT_DESTROYALLOCATION2 D;
        memset(&D, 0, sizeof(D));
        D.hDevice = hDevice;
        D.phAllocationList = hAlloc;
        D.AllocationCount = hAlloc[1] ? 2 : 1;
        (void)K.DestroyAlloc2(&D);
    }
    if (hCtx)    { D3DKMT_DESTROYCONTEXT D; D.hContext = hCtx; (void)K.DestroyCtx(&D); }
    if (hPq)     { D3DDDI_DESTROYPAGINGQUEUE D; D.hPagingQueue = hPq; (void)K.DestroyPq(&D); }
    if (hDevice) { D3DKMT_DESTROYDEVICE D; D.hDevice = hDevice; (void)K.DestroyDevice(&D); }
    if (hAdapter && Info.RunState == 1) {
        KgdrmOpen(hAdapter);
    }
    (void)AllocFailed;
    if (hAdapter){ D3DKMT_CLOSEADAPTER D; D.hAdapter = hAdapter; (void)K.CloseAdapter(&D); }
    Out("\nRESULT: %s (%d failed)\n", gFails ? "FAIL" : "PASS", gFails);
    if (gLog) fclose(gLog);
    return gFails ? 1 : 0;
}
