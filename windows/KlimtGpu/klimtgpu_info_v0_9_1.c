// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  klimtgpu_info_v0_9_1 - "GPU-Z" for the klimt Mali-G925 (pIMP).  Written for this project.

  GPU-Z recognises GPUs by PCI/ACPI device id against its own closed database; ACPI\KLMT0010 can never be
  in it.  This tool shows the same kind of information from what Windows and KlimtGpu expose:
    1. every Windows graphics adapter (D3DKMT EnumAdapters2): name strings (HardwareInformation.*),
       WDDM version, adapter type, memory segments
    2. for the KlimtGpu adapter: driver info (UMDRIVERPRIVATE), GPU identification registers
       (Escape {KGES, 2}; live when the Mode 2 runtime is up), else the Hw* values the driver keeps in
       Services\KlimtGpu\Parameters from the last time it read the GPU (self-test or runtime)
    3. runtime state (Escape {KGES, 1}) and the last start's breadcrumbs (Phase / Prev*)
    4. v0.9.1: the GPU frequency (Escape {KGES, 4})
  No admin rights needed.  Output: console + klimtgpu_info_v0_9_1.txt next to the exe.
  Only public D3DKMT thunks of gdi32.dll (loaded at run time) and the registry; nothing is changed.
  v0.9.1 commands (own log files next to the exe):
    klimtgpu_info_v0_9_1 freq                    GPU frequency now, and whether it is really reached
    klimtgpu_info_v0_9_1 freq watch <seconds>    one line per second while a game runs, then a summary
    klimtgpu_info_v0_9_1 freq set <level|MHz>    change it now (and keep it, with administrator rights)
    klimtgpu_info_v0_9_1 freq auto | freq list   back to automatic | all levels
    klimtgpu_info_v0_9_1 mem                     memory speed seen by one CPU core

  Register meanings (GPU_ID fields, *_PRESENT masks, L2_FEATURES, THREAD_*): Mali register facts as used by
  Mesa (MIT, src/panfrost); decoding written here.
*/
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <d3dkmthk.h>
#include "klimtgpu_freq_v0_9_1.h"

#ifndef KG_GDI_DLL
#define KG_GDI_DLL      L"gdi32.dll"
#endif

#define KG_UMD_MAGIC    0x504C474BUL      /* "KGLP" */
#define KGES_MAGIC      0x5345474BUL      /* 'KGES' */
#define KG_PARAMS       L"SYSTEM\\CurrentControlSet\\Services\\KlimtGpu\\Parameters"

typedef struct { ULONG Magic, Version, GpuId, ShaderPresentLo, SelfTestResult, RunState, VaBits, Flags; } KG_UMD_INFO;
typedef struct {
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

typedef NTSTATUS (APIENTRY *PFN_ENUM2)(D3DKMT_ENUMADAPTERS2 *);
typedef NTSTATUS (APIENTRY *PFN_QAI)(D3DKMT_QUERYADAPTERINFO *);
typedef NTSTATUS (APIENTRY *PFN_CLOSEADAPTER)(D3DKMT_CLOSEADAPTER *);
typedef NTSTATUS (APIENTRY *PFN_ESCAPE)(D3DKMT_ESCAPE *);

static struct { PFN_ENUM2 Enum2; PFN_QAI Qai; PFN_CLOSEADAPTER Close; PFN_ESCAPE Escape; } K;
static FILE *gLog;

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

static unsigned Pop32(ULONG v)
{
    unsigned n = 0;
    while (v != 0) {
        n += v & 1u;
        v >>= 1;
    }
    return n;
}

static int Qai(D3DKMT_HANDLE h, KMTQUERYADAPTERINFOTYPE Type, void *Buf, UINT Size)
{
    D3DKMT_QUERYADAPTERINFO Q;

    memset(&Q, 0, sizeof(Q));
    Q.hAdapter              = h;
    Q.Type                  = Type;
    Q.pPrivateDriverData    = Buf;
    Q.PrivateDriverDataSize = Size;
    return K.Qai(&Q) >= 0;
}

static int Esc(D3DKMT_HANDLE h, void *Buf, UINT Size)
{
    D3DKMT_ESCAPE E;

    memset(&E, 0, sizeof(E));
    E.hAdapter              = h;
    E.Type                  = D3DKMT_ESCAPE_DRIVERPRIVATE;
    E.pPrivateDriverData    = Buf;
    E.PrivateDriverDataSize = Size;
    return K.Escape(&E) >= 0;
}

static int RegDw(HKEY Root, const wchar_t *Path, const wchar_t *Name, DWORD *V)
{
    DWORD Size = sizeof(*V);
    return RegGetValueW(Root, Path, Name, RRF_RT_REG_DWORD, NULL, V, &Size) == ERROR_SUCCESS;
}

static DWORD Par(const wchar_t *Name)
{
    DWORD V = 0;
    (void)RegDw(HKEY_LOCAL_MACHINE, KG_PARAMS, Name, &V);
    return V;
}

static ULONG64 ParQ(const wchar_t *Name)
{
    ULONG64 V = 0;
    DWORD   Size = sizeof(V);
    (void)RegGetValueW(HKEY_LOCAL_MACHINE, KG_PARAMS, Name, RRF_RT_REG_QWORD, NULL, &V, &Size);
    return V;
}

static const char *WddmName(D3DKMT_DRIVERVERSION v)
{
    static char B[32];
    unsigned u = (unsigned)v;
    sprintf(B, "WDDM %u.%u", u / 1000, (u % 1000) / 100);
    return B;
}

static const char *PhaseName(DWORD p)
{
    switch (p) {
    case 0: return "none recorded";
    case 1: return "thread up";
    case 2: return "self-test running";
    case 3: return "self-test done";
    case 4: return "runtime starting";
    case 5: return "runtime up";
    case 6: return "runtime start failed";
    case 7: return "self-test failed (no runtime)";
    case 8: return "adapter only (Mode 0)";
    case 9: return "stopped cleanly";
    default: return "?";
    }
}

/* ================================================================ v0.9.1: GPU frequency and memory speed */
#define FREQ_LOG    "klimtgpu_freq.txt"
#define WATCH_LOG   "klimtgpu_freq_watch.txt"
#define MEM_LOG     "klimtgpu_mem.txt"
#define MAX_LEVELS  256

static double Mhz(ULONG KHz) { return (double)KHz / 1000.0; }

static int KgFindAdapter(D3DKMT_HANDLE *hOut, KG_UMD_INFO *Info)
{
    D3DKMT_ADAPTERINFO   Ad[16];
    D3DKMT_ENUMADAPTERS2 En;
    ULONG                i;
    int                  Found = 0;

    memset(&En, 0, sizeof(En));
    En.NumAdapters = 16;
    En.pAdapters   = Ad;
    if (K.Enum2(&En) < 0) {
        return 0;
    }
    for (i = 0; i < En.NumAdapters; i++) {
        D3DKMT_CLOSEADAPTER C;

        memset(Info, 0, sizeof(*Info));
        if (!Found && Qai(Ad[i].hAdapter, KMTQAITYPE_UMDRIVERPRIVATE, Info, sizeof(*Info)) &&
            Info->Magic == KG_UMD_MAGIC) {
            *hOut = Ad[i].hAdapter;
            Found = 1;
            continue;
        }
        C.hAdapter = Ad[i].hAdapter;
        (void)K.Close(&C);
    }
    if (Found) {                                    /* the loop may have cleared it for a later adapter */
        memset(Info, 0, sizeof(*Info));
        (void)Qai(*hOut, KMTQAITYPE_UMDRIVERPRIVATE, Info, sizeof(*Info));
    }
    return Found;
}

static int FreqCall(D3DKMT_HANDLE h, KG_ESC_FREQ *F, ULONG Op, ULONG Arg)
{
    memset(F, 0, sizeof(*F));
    F->Magic = KGES_MAGIC;
    F->Code  = KGF_CODE;
    F->Op    = Op;
    F->Arg   = Arg;
    return Esc(h, F, sizeof(*F)) && F->Version != 0;
}

static const char *StatusText(ULONG s)
{
    switch (s) {
    case KGF_OK:          return "ok";
    case KGF_DOWN:        return "the GPU runtime is not up (Mode 2 needed)";
    case KGF_OFF:         return "frequency control is switched off (GpuFreqControl = 0)";
    case KGF_NO_ANSWER:   return "the GPU's power controller (GPUEB) did not answer";
    case KGF_REFUSED:     return "GPUEB refused the level";
    case KGF_BAD_ARG:     return "no such level";
    case KGF_BUSY:        return "try again";
    case KGF_NOT_REACHED: return "GPUEB did not take the level over (its own limit, or the GPU is asleep)";
    default:              return "unknown";
    }
}

static int Within(ULONG a, ULONG b, unsigned Percent)
{
    ULONG d = a > b ? a - b : b - a;
    return (ULONG64)d * 100 <= (ULONG64)b * Percent;
}

static void PrintTemp(const char *Name, LONG T)
{
    if (T > -40 && T < 150) {
        Out("%s%ld C", Name, T);
    } else {
        Out("%sno reading", Name);
    }
}

/* what the numbers mean, in one line */
static void Verdict(const KG_ESC_FREQ *F)
{
    const KG_FREQ_LIVE *L = &F->Live;

    Out("  RESULT            ");
    if (F->Status == KGF_DOWN || !F->Run) {
        Out("%s\n", StatusText(KGF_DOWN));
    } else if ((LONG)L->ActiveCount <= 0 || L->DvfsState != 0) {
        Out("NOT WORKING: the GPU is asleep or blocked (active %ld, state 0x%lX); a level has no effect now\n",
            (LONG)L->ActiveCount, L->DvfsState);
    } else if (F->Control == 0) {
        Out("watching only (GpuFreqControl = 0); the GPU puts out %.0f MHz\n", Mhz(L->OutStackKHz));
    } else if (L->OppStack != F->Cur) {
        Out("LIMITED BY GPUEB: level %lu was asked for, level %lu is in use (GPUEB ceiling %lu, limiter %lu)\n",
            F->Cur, L->OppStack, L->Ceiling, L->CeilingBy);
    } else if (L->OutStackKHz == 26000) {                 /* what GPUEB publishes while the GPU has no work */
        Out("the GPU has no work now, so its clock rests; level %lu is set.  Start a game and look again\n", F->Cur);
    } else if (!Within(L->OutStackKHz, L->SetStackKHz, 10)) {
        Out("NOT REACHED: %.0f MHz asked for, the clock puts out %.0f MHz\n", Mhz(L->SetStackKHz), Mhz(L->OutStackKHz));
    } else if (F->Idle) {
        Out("OK - no GPU work now, so the clock is down at %.0f MHz; it goes to level %lu by itself when a game runs\n",
            Mhz(L->OutStackKHz), F->Want + F->Hot);
    } else if (F->Hot != 0) {
        Out("OK - %.0f MHz, slowed down by %lu levels because of heat\n", Mhz(L->OutStackKHz), F->Hot);
    } else {
        Out("OK - the GPU really runs at %.0f MHz\n", Mhz(L->OutStackKHz));
    }
}

static void ShowFreq(const KG_ESC_FREQ *F)
{
    const KG_FREQ_LIVE *L = &F->Live, *B = &F->Found;

    Out("\n[GPU frequency] driver 0.%lu.%lu\n", (F->Version >> 8) & 0xF, (F->Version >> 4) & 0xF);
    if (!F->Run) {
        Verdict(F);
        return;
    }
    Out("  now               shader cores %.0f MHz (asked for %.0f), top %.0f MHz (asked for %.0f)\n",
        Mhz(L->OutStackKHz), Mhz(L->SetStackKHz), Mhz(L->OutGpuKHz), Mhz(L->SetGpuKHz));
    Out("  level             %lu of 0..%lu (0 = fastest, %.0f MHz)   wanted %lu%s\n", L->OppStack,
        F->NumStack ? F->NumStack - 1 : 0, Mhz(F->MaxStackKHz), F->Want, F->Auto ? " (chosen by the driver)" : " (chosen by you)");
    Out("  voltage           %.3f V, GPUEB's power estimate for this level %.1f W\n", (double)L->VStack / 100000.0,
        (double)(L->PwrStackMw + L->PwrGpuMw) / 1000.0);
    PrintTemp("  temperature       ", L->TempC);
    PrintTemp(", highest so far ", F->MaxTempC);
    Out(", slowed down %lu times because of heat\n", F->CoolSteps);
    if (F->FoundValid) {
        Out("  found at start    level %lu, %.0f MHz (output %.0f MHz), wake word 0x%08lX\n", B->OppStack, Mhz(B->SetStackKHz),
            Mhz(B->OutStackKHz), F->FoundWord);
        Out("  cycle counter     at start %.0f MHz, after the change %.0f MHz (idle GPU, may read low)\n",
            Mhz(F->FoundCycKHz), Mhz(F->AfterCycKHz));
    }
    if (Par(L"FreqFirstValid")) {
        Out("  before v0.8.0     level %lu, %.0f MHz\n", Par(L"FreqFirstLevel"), Mhz(Par(L"FreqFirstOutKHz")));
    }
    Out("  GPUEB             active %lu, state 0x%lX, ceiling %lu (limiter %lu), floor %lu, wake word 0x%08lX\n",
        L->ActiveCount, L->DvfsState, L->Ceiling, L->CeilingBy, L->Floor, L->WakeWord);
    Out("  changes           %lu, errors %lu, last answer 0x%lX, thermal words %lu / %lu\n", F->Commits, F->CommitErrors,
        F->LastCommitRet, F->ThermTrip, F->ThermLimitLevel);
    if (F->Version >= 0x910) {
        ULONG Use = Par(L"GpuCacheUsed"), Fail = Par(L"GpuCacheFail");

        if (F->AskGpuKHz & KGF_CACHE_VALID) {
            Use = F->AskGpuKHz & 0xFF;
        }
        Out("  GPU caches        %s (work memory %s, page tables %s, firmware %s)\n", Use == 7 ? "ON" : Use == 0 ? "OFF" : "PARTLY ON",
            Use & 1 ? "yes" : "no", Use & 2 ? "yes" : "no", Use & 4 ? "yes" : "no");
        if (Fail != 0) {
            Out("  *** the GPU did not start with its caches (0x%lX); it runs without them = slow.  Switch them on with gpufreq_klimtgpu_v0_9_1.cmd\n", Fail);
        }
        Out("  tiler heap        ran out %lu times since the driver started\n", (F->AskGpuKHz & KGF_CACHE_VALID) ? F->AskStackKHz : Par(L"RunTilerOom"));
    }
    Verdict(F);
}

static int CmdList(D3DKMT_HANDLE h, ULONG *KHz, int Print)
{
    KG_ESC_FREQ F;
    ULONG       i, n;

    if (!FreqCall(h, &F, KGF_OP_READ, 0) || F.Status != KGF_OK || F.NumStack == 0) {
        return 0;
    }
    n = F.NumStack < MAX_LEVELS ? F.NumStack : MAX_LEVELS;
    if (Print) {
        Out("\n[levels]   shader cores   top\n");
    }
    for (i = 0; i < n; i++) {
        if (!FreqCall(h, &F, KGF_OP_ASK, i) || F.Status != KGF_OK) {
            return 0;
        }
        KHz[i] = F.AskStackKHz;
        if (Print) {
            Out("  %3lu      %5.0f MHz      %5.0f MHz\n", i, Mhz(F.AskStackKHz), Mhz(F.AskGpuKHz));
        }
    }
    return (int)n;
}

/* number below 100 = level, else MHz: the fastest level that is not faster than asked.
   1 = ok, 0 = not a level, -1 = the levels could not be read */
static int ParseLevel(D3DKMT_HANDLE h, const char *Text, ULONG *Level)
{
    static ULONG KHz[MAX_LEVELS];
    char        *End;
    unsigned long v = strtoul(Text, &End, 10);
    int          i, n;

    if (End == Text || *End != 0) {
        return 0;
    }
    n = CmdList(h, KHz, 0);
    if (n <= 0) {
        return -1;
    }
    if (v < 100) {
        *Level = v;
        return v < (unsigned long)n;
    }
    for (i = 0; i < n; i++) {
        if (KHz[i] <= v * 1000UL) {
            *Level = (ULONG)i;
            return 1;
        }
    }
    *Level = (ULONG)(n - 1);
    return 1;
}

static void KeepLevel(int Set, ULONG Level)
{
    LONG  R;
    DWORD V = Level;

    if (Set) {
        R = RegSetKeyValueW(HKEY_LOCAL_MACHINE, KG_PARAMS, L"GpuFreqLevel", REG_DWORD, &V, sizeof(V));
    } else {
        R = RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, KG_PARAMS, L"GpuFreqLevel");
        if (R == ERROR_FILE_NOT_FOUND) {
            R = ERROR_SUCCESS;
        }
    }
    Out("  %s\n", R == ERROR_SUCCESS ? "kept for the next Windows starts too" :
        "NOT kept for the next Windows start (needs administrator rights)");
}

static void Clock(char *Buf, size_t Size)
{
    SYSTEMTIME T;

    GetLocalTime(&T);
    snprintf(Buf, Size, "%02u:%02u:%02u", T.wHour, T.wMinute, T.wSecond);
}

static void CmdWatch(D3DKMT_HANDLE h, unsigned Secs)
{
    KG_ESC_FREQ F, P;
    unsigned    t, Work = 0, Down = 0;
    double      BusySum = 0.0, OutSum = 0.0, OutMin = 0.0, OutMax = 0.0;
    LONG        Hottest = KGF_TEMP_BAD;

    if (!FreqCall(h, &P, KGF_OP_READ, 0)) {
        Out("the driver does not know this request (older than v0.8.0)\n");
        return;
    }
    ShowFreq(&P);
    Out("\nwatching for %u s, one line per second, also written to " WATCH_LOG " - start the game now\n", Secs);
    Out("time      level  shader MHz     top MHz  volt   temp    GPU busy  packets/s\n");
    for (t = 0; t < Secs; t++) {
        char   Now[16];
        double Busy = 0.0, OutMhz;

        Sleep(1000);
        Clock(Now, sizeof(Now));
        if (!FreqCall(h, &F, KGF_OP_READ, 0) || !F.Run) {
            Out("%s  the GPU runtime is down\n", Now);
            Down++;
            continue;
        }
        if (F.QpcNow > P.QpcNow && F.BusyQpc >= P.BusyQpc) {
            Busy = 100.0 * (double)(F.BusyQpc - P.BusyQpc) / (double)(F.QpcNow - P.QpcNow);
        }
        OutMhz = Mhz(F.Live.OutStackKHz);
        Out("%s   %3lu   %4.0f / %4.0f   %4.0f    %.3f  ", Now, F.Live.OppStack, OutMhz, Mhz(F.Live.SetStackKHz),
            Mhz(F.Live.OutGpuKHz), (double)F.Live.VStack / 100000.0);
        PrintTemp("", F.Live.TempC);
        Out("    %5.1f %%   %5lu%s%s\n", Busy, F.Completions - P.Completions, F.Idle ? "   idle" : "",
            F.Hot ? "   slowed down (heat)" : "");
        if (F.Completions != P.Completions) {
            if (Work == 0 || OutMhz < OutMin) OutMin = OutMhz;
            if (Work == 0 || OutMhz > OutMax) OutMax = OutMhz;
            Work++;
            BusySum += Busy;
            OutSum  += OutMhz;
        }
        if (F.Live.TempC > -40 && F.Live.TempC < 150 && F.Live.TempC > Hottest) {
            Hottest = F.Live.TempC;
        }
        P = F;
    }
    Out("\n[summary] %u s watched, GPU work in %u of them%s\n", Secs, Work, Down ? ", runtime down at times" : "");
    if (Work != 0) {
        double B = BusySum / Work;

        Out("  shader clock while working: average %.0f MHz (%.0f to %.0f)\n", OutSum / Work, OutMin, OutMax);
        PrintTemp("  highest temperature: ", Hottest);
        Out("\n  GPU busy while working: %.0f %%\n", B);
        if (B >= 85.0) {
            Out("  -> the GPU is the limit: a faster clock, a lower resolution or faster memory helps\n");
        } else if (B <= 60.0) {
            Out("  -> the GPU waits most of the time: the limit is the CPU side, a faster GPU clock will not help much\n");
        } else {
            Out("  -> mixed: both the GPU and the CPU side cost time\n");
        }
    } else {
        Out("  no GPU work seen: was the game running with Vulkan during the watch?\n");
    }
}

static int FreqMain(int argc, char **argv)
{
    D3DKMT_HANDLE h = 0;
    KG_UMD_INFO   Info;
    KG_ESC_FREQ   F;
    const char   *Cmd = argc > 2 ? argv[2] : "show";
    static ULONG  KHz[MAX_LEVELS];
    ULONG         Level = 0;
    int           Rc = 0;

    if (!KgFindAdapter(&h, &Info)) {
        Out("KlimtGpu adapter not found (driver not loaded)\n");
        return 2;
    }
    if (!FreqCall(h, &F, KGF_OP_READ, 0)) {
        Out("driver 0.%lu.%lu does not know the frequency request: install KlimtGpu v0.9.1\n", (Info.Version >> 8) & 0xF,
            (Info.Version >> 4) & 0xF);
        Rc = 2;
    } else if (_stricmp(Cmd, "show") == 0) {
        if (F.Run) {
            (void)FreqCall(h, &F, KGF_OP_MEASURE, 0);
        }
        ShowFreq(&F);
        if (F.Run && F.CycNowKHz != 0) {
            Out("  cycle counter now %.0f MHz (counts the top clock)\n", Mhz(F.CycNowKHz));
        }
    } else if (_stricmp(Cmd, "list") == 0) {
        if (CmdList(h, KHz, 1) == 0) {
            Out("could not read the levels: the GPU runtime is down or GPUEB does not answer\n");
            Rc = 1;
        }
    } else if (_stricmp(Cmd, "watch") == 0) {
        unsigned long s = argc > 3 ? strtoul(argv[3], NULL, 10) : 180;
        CmdWatch(h, (unsigned)(s < 1 ? 1 : s > 3600 ? 3600 : s));
    } else if (_stricmp(Cmd, "set") == 0 && argc > 3) {
        int Ok = ParseLevel(h, argv[3], &Level);

        if (Ok <= 0) {
            if (Ok == 0) {
                Out("'%s' is not a level or a frequency in MHz (try: freq list)\n", argv[3]);
            } else {
                Out("nothing changed: the GPU runtime is down or GPUEB does not answer\n");
            }
            Rc = 1;
        } else {
            (void)FreqCall(h, &F, KGF_OP_SET, Level);
            Out("set level %lu: %s\n", Level, StatusText(F.Status));
            if (F.Status == KGF_OK || F.Status == KGF_NOT_REACHED) {
                KeepLevel(1, Level);
                Sleep(300);
                (void)FreqCall(h, &F, KGF_OP_READ, 0);
                ShowFreq(&F);
            } else {
                Rc = 1;
            }
        }
    } else if (_stricmp(Cmd, "auto") == 0) {
        (void)FreqCall(h, &F, KGF_OP_AUTO, 0);
        Out("automatic: %s\n", StatusText(F.Status));
        KeepLevel(0, 0);
        Sleep(300);
        (void)FreqCall(h, &F, KGF_OP_READ, 0);
        ShowFreq(&F);
    } else {
        Out("usage: klimtgpu_info_v0_9_1 freq [show | list | watch <seconds> | set <level or MHz> | auto]\n");
        Rc = 1;
    }
    {
        D3DKMT_CLOSEADAPTER C;
        C.hAdapter = h;
        (void)K.Close(&C);
    }
    return Rc;
}

/* ---- memory speed as one CPU core sees it.  A lower bound: the memory can only be faster than this. */
#define MEM_BYTES   (128u * 1024u * 1024u)          /* far beyond the 12 MB L3 + 10 MB system cache */

static double Seconds(LARGE_INTEGER a, LARGE_INTEGER b)
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart;
}

static volatile ULONG64 gSink;

static int MemMain(void)
{
    static const unsigned Step[] = { 754, 1532, 2067, 3094, 4212, 5460, 6370, 7488, 8528 };   /* MT/s, from klimt's boot log */
    ULONG64      *A, *B, x = 0;
    size_t        n = MEM_BYTES / 8, i, Lines = MEM_BYTES / 64;
    LARGE_INTEGER t0, t1;
    double        s, Rd = 0, Wr = 0, Cp = 0, Best, Ns = 0;
    int           r;
    unsigned      k;

    Out("memory speed test (one CPU core, %u MB blocks, takes a few seconds)\n", MEM_BYTES >> 20);
    A = (ULONG64 *)VirtualAlloc(NULL, MEM_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    B = (ULONG64 *)VirtualAlloc(NULL, MEM_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (A == NULL || B == NULL) {
        Out("not enough memory\n");
        return 1;
    }
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    memset(A, 1, MEM_BYTES);
    memset(B, 2, MEM_BYTES);
    for (r = 0; r < 6; r++) {
        QueryPerformanceCounter(&t0);
        for (i = 0; i < n; i += 8) {
            x += A[i] ^ A[i + 1] ^ A[i + 2] ^ A[i + 3] ^ A[i + 4] ^ A[i + 5] ^ A[i + 6] ^ A[i + 7];
        }
        QueryPerformanceCounter(&t1);
        gSink = x;
        s = Seconds(t0, t1);
        if (s > 0 && MEM_BYTES / s > Rd) Rd = MEM_BYTES / s;
        QueryPerformanceCounter(&t0);
        memset(B, r, MEM_BYTES);
        QueryPerformanceCounter(&t1);
        s = Seconds(t0, t1);
        if (s > 0 && MEM_BYTES / s > Wr) Wr = MEM_BYTES / s;
        QueryPerformanceCounter(&t0);
        memcpy(B, A, MEM_BYTES);
        QueryPerformanceCounter(&t1);
        s = Seconds(t0, t1);
        if (s > 0 && 2.0 * MEM_BYTES / s > Cp) Cp = 2.0 * MEM_BYTES / s;
    }
    /* latency: one random cycle through all cache lines (Sattolo) */
    for (i = 0; i < Lines; i++) {
        A[i * 8] = i;
    }
    x = 88172645463325252ULL;
    for (i = Lines - 1; i > 0; i--) {
        size_t  j;
        ULONG64 t;
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        j = (size_t)(x % i);
        t = A[i * 8]; A[i * 8] = A[j * 8]; A[j * 8] = t;
    }
    x = 0;
    QueryPerformanceCounter(&t0);
    for (i = 0; i < 4000000; i++) {
        x = A[x * 8];
    }
    QueryPerformanceCounter(&t1);
    gSink = x;
    Ns = Seconds(t0, t1) * 1e9 / 4000000.0;
    Out("  read     %6.1f GB/s\n  write    %6.1f GB/s\n  copy     %6.1f GB/s (read + write)\n  latency  %6.0f ns\n",
        Rd / 1e9, Wr / 1e9, Cp / 1e9, Ns);
    Best = Rd > Wr ? Rd : Wr;
    if (Cp > Best) Best = Cp;
    Best *= 0.8;                                    /* up to 22 of the 128 MB may still sit in the caches */
    k = 0;
    while (k + 1 < sizeof(Step) / sizeof(Step[0]) && Step[k] * 8.0e6 < Best) {     /* 64-bit bus: 8 bytes per transfer */
        k++;
    }
    Out("  RESULT   the memory runs at %u MT/s or faster (steps on this phone: 754 .. 8528 MT/s, a DDR-400 module\n"
        "           would give 3.2 GB/s)\n", Step[k]);
    VirtualFree(A, 0, MEM_RELEASE);
    VirtualFree(B, 0, MEM_RELEASE);
    return 0;
}

/* GPU_ID: [31:28] arch major, [27:24] arch minor, [23:20] arch rev, [19:16] product major,
   [15:12] version major, [11:4] version minor, [3:0] version status */
static void DecodeGpuId(ULONG id)
{
    unsigned am = (id >> 28) & 0xF, an = (id >> 24) & 0xF, ar = (id >> 20) & 0xF, pm = (id >> 16) & 0xF;
    unsigned vM = (id >> 12) & 0xF, vm = (id >> 4) & 0xFF, vs = id & 0xF;
    const char *fam = am >= 14 ? "Mali (arch v14+)" : am == 13 ? "Mali 5th Gen (Mali-G925 / G725 class)" :
                      am == 12 ? "Mali 5th Gen (Mali-G720 / G620 class)" : am == 11 ? "Mali-G715 / G615 class" :
                      am == 10 ? "Mali-G710 / G610 class" : "older Mali";
    Out("  GPU_ID            %08lX  arch %u.%u.%u  product %u  r%up%u status %u\n", id, am, an, ar, pm, vM, vm, vs);
    Out("  family            %s  (Command Stream Frontend: %s)\n", fam, am >= 10 ? "yes" : "no");
}

static void ShowGpu(const KG_ESC_GPUINFO *G, int Live)
{
    unsigned cores = Pop32(G->ShaderPresentLo) + Pop32(G->ShaderPresentHi);
    unsigned l2    = Pop32(G->L2PresentLo) + Pop32(G->L2PresentHi);
    unsigned tiler = Pop32(G->TilerPresentLo) + Pop32(G->TilerPresentHi);

    Out("\n[GPU] %s\n", Live ? "read live from the GPU (Mode 2 runtime)" :
        "kept by the driver from the last time it read the GPU (Hw* values)");
    DecodeGpuId(G->GpuId);
    if (G->GpuRevId) Out("  GPU_REVID         %08lX\n", G->GpuRevId);
    if (G->CsfId)    Out("  CSF_ID            %08lX\n", G->CsfId);
    Out("  shader cores      %u  (SHADER_PRESENT %08lX%08lX)  -> Immortalis-G925 MC%u\n", cores,
        G->ShaderPresentHi, G->ShaderPresentLo, cores);
    if (G->L2PresentLo || G->TilerPresentLo) {
        Out("  L2 slices         %u  (L2_PRESENT %08lX)   tiler units %u\n", l2, G->L2PresentLo, tiler);
    }
    if (G->L2Features) {
        unsigned line = 1u << (G->L2Features & 0xFF), lg = (G->L2Features >> 16) & 0xFF;
        Out("  L2_FEATURES       %08lX  line %u B, size field 2^%u B", G->L2Features, line, lg);
        if (lg >= 10 && lg < 32) Out(" (%u KiB per slice)", (1u << lg) / 1024u);
        Out("\n");
    }
    if (G->ThreadMaxThreads)  Out("  max threads/core  %lu   max workgroup %lu   barrier %lu\n",
                                  G->ThreadMaxThreads, G->ThreadMaxWorkgroupSize, G->ThreadMaxBarrierSize);
    if (G->CoreFeatures)      Out("  CORE_FEATURES     %08lX   TILER %08lX   MEM %08lX   MMU %08lX (VA %lu bits, PA %lu bits)\n",
                                  G->CoreFeatures, G->TilerFeatures, G->MemFeatures, G->MmuFeatures,
                                  G->MmuFeatures & 0xFF, (G->MmuFeatures >> 8) & 0xFF);
    if (G->AsPresent)         Out("  address spaces    %u  (AS_PRESENT %08lX)\n", Pop32(G->AsPresent), G->AsPresent);
    if (G->CoherencyFeatures) Out("  COHERENCY         %08lX   GPU_FEATURES %08lX%08lX   TEXTURE0 %08lX\n",
                                  G->CoherencyFeatures, G->GpuFeaturesHi, G->GpuFeaturesLo, G->TextureFeatures[0]);
    if (G->CsgCount)          Out("  CSF firmware      %lu command-stream groups x %lu streams; work regs %lu, scoreboards %lu\n",
                                  G->CsgCount, G->CsPerCsg, (G->CsFeatures & 0xFF) + 1, (G->CsFeatures >> 8) & 0xFF);
    if (G->TimestampFreq)     Out("  timestamp clock   %.3f MHz%s\n", (double)G->TimestampFreq / 1e6,
                                  Live && G->Timestamp ? "" : "");
    if (Live && G->Timestamp) Out("  GPU timestamp now %llu\n", (unsigned long long)G->Timestamp);
}

static void ShowPrevAndState(void)
{
    DWORD PrevEnd = Par(L"PrevEnd");

    Out("\n[driver state]  Mode %lu (used %lu)  Phase %lu = %s  (registry written at uptime %lu s)  RunActive %lu\n",
        Par(L"Mode"), Par(L"ModeUsed"), Par(L"Phase"), PhaseName(Par(L"Phase")), Par(L"UptimeSec"),
        Par(L"RunActive"));
    Out("  boot guard: trips %lu, self-test aborted %lu, clean restarts seen %lu\n", Par(L"GuardTrips"),
        Par(L"SelfTestAborted"), Par(L"CleanRestarts"));
    if (PrevEnd != 0) {
        Out("  previous start ended %s: phase %lu = %s after %lu s; result %lu step %lu; run step %lu fail %08lX\n",
            PrevEnd == 1 ? "with a clean restart/shutdown" : "UNCLEAN (crash / hang / forced power-off)",
            Par(L"PrevPhase"), PhaseName(Par(L"PrevPhase")), Par(L"PrevUptimeSec"), Par(L"PrevResult"),
            Par(L"PrevStep"), Par(L"PrevRunStep"), Par(L"PrevRunFail"));
        Out("    prev: gpu submits %lu completions %lu job irqs %lu isr %lu storm %lu mmu faults %lu cs fault %08lX fatal %08lX\n",
            Par(L"PrevRunGpuSubmits"), Par(L"PrevRunCompletions"), Par(L"PrevRunIrqJob"), Par(L"PrevIsrCount"),
            Par(L"PrevIsrStorm"), Par(L"PrevRunMmuFaults"), Par(L"PrevRunCsFault"), Par(L"PrevRunCsFatal"));
    }
}

int main(int argc, char **argv)
{
    D3DKMT_ADAPTERINFO   Ad[16];
    D3DKMT_ENUMADAPTERS2 En;
    D3DKMT_HANDLE        hKg = 0;
    HMODULE              G;
    char                 Path[MAX_PATH];
    ULONG                i;
    DWORD                Procs[2];
    const char          *Own = NULL;                       /* v0.9.1: log name of a command */
    int                  Rc = 0;

    if (argc > 1) {
        Own = _stricmp(argv[1], "mem") == 0 ? MEM_LOG :
              _stricmp(argv[1], "freq") != 0 ? NULL :
              argc > 2 && _stricmp(argv[2], "watch") == 0 ? WATCH_LOG : FREQ_LOG;
        if (Own == NULL) {
            printf("usage: klimtgpu_info_v0_9_1 [freq [show|list|watch <s>|set <level or MHz>|auto] | mem]\n");
            return 1;
        }
    }
    Path[0] = 0;
    if (GetModuleFileNameA(NULL, Path, MAX_PATH) > 4 && strlen(Path) + 32 < MAX_PATH) {
        if (Own == NULL) {
            strcpy(Path + strlen(Path) - 4, ".txt");
        } else {
            char *Dir = strrchr(Path, '\\');
            strcpy(Dir != NULL ? Dir + 1 : Path, Own);
        }
        gLog = fopen(Path, "w");
    }
    if (Own != NULL && strcmp(Own, MEM_LOG) == 0) {
        Rc = MemMain();
        goto Done;
    }
    Out("klimtgpu_info_v0_9_1 - klimt Mali-G925 information (pIMP)\n");
    G = LoadLibraryW(KG_GDI_DLL);
    if (G == NULL ||
        (*(FARPROC *)&K.Enum2 = GetProcAddress(G, "D3DKMTEnumAdapters2")) == NULL ||
        (*(FARPROC *)&K.Qai = GetProcAddress(G, "D3DKMTQueryAdapterInfo")) == NULL ||
        (*(FARPROC *)&K.Close = GetProcAddress(G, "D3DKMTCloseAdapter")) == NULL ||
        (*(FARPROC *)&K.Escape = GetProcAddress(G, "D3DKMTEscape")) == NULL) {
        Out("D3DKMT thunks not found in gdi32.dll\n");
        return 2;
    }
    if (Own != NULL) {
        Rc = FreqMain(argc, argv);
        goto Done;
    }
    memset(&En, 0, sizeof(En));
    En.NumAdapters = 16;
    En.pAdapters   = Ad;
    if (K.Enum2(&En) < 0) {
        Out("EnumAdapters2 failed\n");
        return 2;
    }
    Out("\n[Windows graphics adapters: %lu]\n", En.NumAdapters);
    for (i = 0; i < En.NumAdapters; i++) {
        D3DKMT_ADAPTERREGISTRYINFO Reg;
        D3DKMT_DRIVERVERSION       Ver = (D3DKMT_DRIVERVERSION)0;
        D3DKMT_SEGMENTSIZEINFO     Seg;
        D3DKMT_ADAPTERTYPE         Typ;
        KG_UMD_INFO                Info;

        memset(&Reg, 0, sizeof(Reg));
        memset(&Seg, 0, sizeof(Seg));
        memset(&Typ, 0, sizeof(Typ));
        memset(&Info, 0, sizeof(Info));
        Out("  #%lu  LUID %08lX:%08lX  sources %lu\n", i, (ULONG)Ad[i].AdapterLuid.HighPart,
            Ad[i].AdapterLuid.LowPart, Ad[i].NumOfSources);
        if (Qai(Ad[i].hAdapter, KMTQAITYPE_ADAPTERREGISTRYINFO, &Reg, sizeof(Reg))) {
            Out("      adapter  %ls\n      chip     %ls\n      output   %ls\n      firmware %ls\n",
                Reg.AdapterString, Reg.ChipType, Reg.DacType, Reg.BiosString);
        }
        if (Qai(Ad[i].hAdapter, KMTQAITYPE_DRIVERVERSION, &Ver, sizeof(Ver))) {
            Out("      driver   %s", WddmName(Ver));
        }
        if (Qai(Ad[i].hAdapter, KMTQAITYPE_ADAPTERTYPE, &Typ, sizeof(Typ))) {
            Out("   %s%s%s", Typ.RenderSupported ? "render " : "", Typ.DisplaySupported ? "display " : "",
                Typ.SoftwareDevice ? "software " : "");
        }
        Out("\n");
        if (Qai(Ad[i].hAdapter, KMTQAITYPE_GETSEGMENTSIZE, &Seg, sizeof(Seg))) {
            Out("      memory   dedicated %llu MiB, dedicated system %llu MiB, shared system %llu MiB\n",
                (unsigned long long)(Seg.DedicatedVideoMemorySize >> 20),
                (unsigned long long)(Seg.DedicatedSystemMemorySize >> 20),
                (unsigned long long)(Seg.SharedSystemMemorySize >> 20));
        }
        if (hKg == 0 && Qai(Ad[i].hAdapter, KMTQAITYPE_UMDRIVERPRIVATE, &Info, sizeof(Info)) &&
            Info.Magic == KG_UMD_MAGIC) {
            hKg = Ad[i].hAdapter;
            Out("      -> KlimtGpu: driver 0.%lu.%lu  runtime %s  GPU VA %lu bits\n", (Info.Version >> 8) & 0xF,
                (Info.Version >> 4) & 0xF, Info.RunState ? "UP (Mode 2)" : "not running", Info.VaBits);
            if (Info.Version < 0x800) {
                Out("      *** this driver is older than 0.9.1 (this tool's package): run install_klimtgpu_v0_9_1.cmd\n"
                    "          again in a boot where GPU0 is present ***\n");
            }
        } else {
            D3DKMT_CLOSEADAPTER C;
            C.hAdapter = Ad[i].hAdapter;
            (void)K.Close(&C);
        }
    }

    if (hKg == 0) {
        Out("\nKlimtGpu adapter not found (driver not loaded, or ACPI\\KLMT0010 hidden by \\klimt\\gpu\\nowddm)\n");
    } else {
        KG_ESC_GPUINFO Gi;
        KG_ESC_DIAG    Di;

        memset(&Gi, 0, sizeof(Gi));
        Gi.Magic = KGES_MAGIC;
        Gi.Code  = 2;
        if (Esc(hKg, &Gi, sizeof(Gi)) && Gi.Valid) {
            ShowGpu(&Gi, 1);
        } else {
            memset(&Gi, 0, sizeof(Gi));
            Gi.GpuId           = Par(L"HwGpuId");
            Gi.GpuRevId        = Par(L"HwGpuRevId");
            Gi.CsfId           = Par(L"HwCsfId");
            Gi.L2Features      = Par(L"HwL2Features");
            Gi.CoreFeatures    = Par(L"HwCoreFeatures");
            Gi.TilerFeatures   = Par(L"HwTilerFeatures");
            Gi.MemFeatures     = Par(L"HwMemFeatures");
            Gi.MmuFeatures     = Par(L"HwMmuFeatures");
            Gi.AsPresent       = Par(L"HwAsPresent");
            Gi.ThreadMaxThreads = Par(L"HwThreadMaxThreads");
            Gi.ThreadMaxWorkgroupSize = Par(L"HwThreadMaxWorkgroup");
            Gi.ThreadFeatures  = Par(L"HwThreadFeatures");
            Gi.TextureFeatures[0] = Par(L"HwTextureFeatures0");
            Gi.CoherencyFeatures = Par(L"HwCoherencyFeatures");
            Gi.GpuFeaturesLo   = Par(L"HwGpuFeaturesLo");
            Gi.ShaderPresentLo = Par(L"HwShaderPresentLo");
            Gi.ShaderPresentHi = Par(L"HwShaderPresentHi");
            Gi.TilerPresentLo  = Par(L"HwTilerPresentLo");
            Gi.L2PresentLo     = Par(L"HwL2PresentLo");
            Gi.CsgCount        = Par(L"HwCsgCount");
            Gi.CsPerCsg        = Par(L"HwCsPerCsg");
            Gi.CsFeatures      = Par(L"HwCsFeatures");
            Gi.TimestampFreq   = ParQ(L"HwTimestampFreq");
            if (Gi.GpuId != 0) {
                ShowGpu(&Gi, 0);
                if (Par(L"HwIfaceVersion")) {
                    DWORD v = Par(L"HwIfaceVersion");
                    Out("  CSF interface     %lu.%lu.%lu   firmware image %lu bytes\n", (v >> 24) & 0xFF,
                        (v >> 16) & 0xFF, v & 0xFFFF, Par(L"HwFwSize"));
                }
            } else {
                Out("\n[GPU] not read yet: the driver reads the GPU in Mode 1 (self-test) or Mode 2 (runtime);\n"
                    "      run mode_klimtgpu_v0_9_1.cmd 1 or 2 once, then run this tool again\n");
            }
        }
        memset(&Di, 0, sizeof(Di));
        Di.Magic = KGES_MAGIC;
        Di.Code  = 1;
        if (Esc(hKg, &Di, sizeof(Di))) {
            Out("\n[runtime]  mode %lu run %lu step %lu fail %08lX  fences %lu/%lu  gpu submits %lu completions %lu irqs %lu\n",
                Di.Mode, Di.Run, Di.RunStep, Di.RunFail, Di.LastCompleted, Di.LastSubmitted, Di.GpuSubmits,
                Di.Completions, Di.IrqJob);
            Out("           mmu faults %lu  cs fault %08lX fatal %08lX  tiler oom %lu  allocations %lu\n",
                Di.MmuFaults, Di.CsFault, Di.CsFatal, Di.TilerOom, Di.Allocs);
            Out("           driver up %lu s (Windows up %llu s)  worker thread passes %lu, at %lu (10 = waiting: normal)\n",
                Di.UptimeSec, (unsigned long long)(GetTickCount64() / 1000), Di.ThreadBeats, Di.ThreadWhere);
        } else {
            Out("\n[runtime]  Escape 1 refused: driver older than 0.7.4\n");
        }
        {
            KG_ESC_FREQ Fq;                                /* v0.9.1 */

            if (FreqCall(hKg, &Fq, KGF_OP_READ, 0)) {
                ShowFreq(&Fq);
            } else {
                Out("\n[GPU frequency] this driver is older than 0.9.1\n");
            }
        }
        ShowPrevAndState();
        {
            D3DKMT_CLOSEADAPTER C;
            C.hAdapter = hKg;
            (void)K.Close(&C);
        }
    }
Done:
    Out("\n(saved to %s)\n", Path);
    if (gLog != NULL) {
        fclose(gLog);
    }
    if (GetConsoleProcessList(Procs, 2) <= 1) {       /* started by double-click: keep the window */
        printf("Press Enter to close.");
        (void)getchar();
    }
    return Rc;
}
