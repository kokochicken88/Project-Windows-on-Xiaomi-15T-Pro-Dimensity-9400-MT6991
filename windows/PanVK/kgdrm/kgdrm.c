/*
 * kgdrm.c - panthor uAPI + DRM syncobj emulation over D3DKMT for Mesa PanVK on Windows.
 * pIMP G6 (KlimtGpu v0.7).  See kgdrm.h for the object mapping.
 *
 * Implements include/drm-uapi/{drm,panthor_drm}.h (MIT, shipped with Mesa) with the documented D3DKMT API and the
 * KlimtGpu private-data formats.  Tiler heap: 32-byte context, zeroed, aligned to the GPU cache line; chunk header
 * "next" = (next chunk VA & ~0xFFF) | (chunk size >> 12), other header words zero.
 *
 * v0.16 (panvk-win v0.16, 2026-12-27): kgdrm_instance_mode() for the Mesa patch v0_16-terrain (draws with a
 *     first instance were set up by a long loop in the GPU's command front end); the first tiler heap is twice
 *     as big (256 MB).
 * v0.15 (panvk-win v0.15, 2026-12-26): Minecraft kept the GPU 100 % busy at 10..15 frames per second.
 *   - tiler heap: KlimtGpu does not add chunks when the tiler runs out (it answers "none", then PanVK's handler
 *     draws what it has so far, stores the whole picture, loads it again and goes on).  The heap only had PanVK's
 *     initial 5 chunks = 10 MB: 4289 times out of memory in one session.  Now every chunk PanVK allows (64 =
 *     128 MB) is there from the start; KGDRM_HEAP_CHUNKS=<n> sets another number.  If Windows refuses that much,
 *     half of it is tried, down to the initial number.  Only the chunk headers are written (new memory is zero).
 *   - KlimtGpu >= 0.9.1 lets the GPU cache its memory.  Memory PanVK binds with MAP_UNCACHED (event and query
 *     words that the CPU looks at while the GPU works) is marked with DriverProtection bit 0.
 *   - performance log: GPU caches on / off, tiler out-of-memory events per second.
 * v0.14 (panvk-win v0.14, 2026-12-24): waiting no longer costs whole timer ticks.  Up to v0.13 a wait looked 64
 * times and then slept with Sleep(1), which lasts until the next Windows timer tick (up to 15.6 ms).  With one
 * CPU core the 64 looks gave the core away and were usually enough; with eight cores they are over in
 * microseconds, so nearly every wait fell into the Sleep: vktest's 100 submit + wait round trips went from
 * 16 ms (one core) to 828 ms (eight cores).  Now:
 *   - a wait looks for 30 us and then blocks on an event that dxgkrnl sets when the fence gets its value
 *     (D3DKMTWaitForSynchronizationObjectFromCpu); without that call: a 0.25 ms high-resolution timer;
 *   - with multi-stream packets (KlimtGpu >= 0.7.8) a submit does not wait on the CPU at all: dxgkrnl holds the
 *     packet back until its fences are reached, so the CPU can prepare the next frame while the GPU works;
 *   - a syncobj transfer whose source is signalled by such a packet is queued right behind that signal on the
 *     same context (before: one new thread per transfer, waiting and then signalling from the CPU);
 *   - creating / mapping / freeing buffers no longer blocks submits of other threads (second lock mm_lock);
 *   - after a GPU reset waits end and the group reports a fatal state instead of waiting for ever;
 *   - numbers for the per-second log (kgperf.c).
 *   KGDRM_GPUWAIT=0 = wait on the CPU before every submit as before, KGDRM_POLL=1 = timer instead of events.
 * v0.13 (panvk-win v0.13, 2026-12-19): Minecraft 26.4 hung the GPU (TDR) on every start.  The KlimtGpu
 * TDR snapshot: the fragment CS blocked in SYNC_WAIT on the seqno of a stream later in the SAME
 * GROUP_SUBMIT (PanVK lists a command buffer's streams VT, FRAG, COMP; the fragment work may wait for a
 * compute copy of the same command buffer), two fragment packets in flight, preemption requested and the
 * compute packet still in dxgkrnl.  With KlimtGpu >= 0.7.8 each group gets one more context (KGCX CsIndex
 * 0x80) and a GROUP_SUBMIT becomes ONE dxgkrnl packet whose private data (KGMS_PRIV) lists every stream:
 * the driver puts them on their CS rings together, so the CSs of one submission always run side by side.
 * All wait ops of the submit are waited for (CPU, then GPU) before the packet and all signal ops are
 * signalled after it, on that context.  KGDRM_MULTI=0 or an older driver = the v0.11 per-queue path; a
 * refused multi packet switches the process back to it (logged).
 * v0.11 (panvk-win v0.11, 2026-12-08): vkcube hung on the phone: FRAG blocked in the GPU on the VT seqno
 * while VT's stream sat in dxgkrnl behind its GPU wait (for the previous present, which itself could not
 * retire behind the blocked FRAG on KlimtGpu's single in-order node).  GROUP_SUBMIT now waits on the CPU
 * (lock released) for each queue's wait values before handing that queue's stream to dxgkrnl
 * (kg_cpu_wait_submit).  KGDRM_LOG / KGDRM_GPUWAIT / KGDRM_CPUWAIT_MS environment options.
 * v0.6 (panvk-win v0.6, 2026-12-05): v0.5 on the phone: still 0xC000000D, signal list held ONE object
 * (0x400007c0=1), and the DxgKrnl trace said "Invalid monitored fence value 0x1".  Cause: PanVK uses its
 * queue syncobj as a timeline that it RESETS after every submit and then signals again from point 1
 * (and the three subqueue-init submits signalled it as binary first, so the fence was already at 3).
 * On Linux a reset drops the fence and timeline points start over; a monitored fence never goes back.
 * Fix: every syncobj keeps a base = the fence value that timeline point 0 stands for.  Reset moves the
 * base up to the highest value ever scheduled; timeline point t is fence value base + t everywhere
 * (GPU signal/wait, CPU signal, query, wait, transfer, VM_BIND syncs).  Transfers and async VM_BIND now
 * capture the absolute fence value to wait for when called (Mesa resets the source right after the
 * transfer; the old worker then waited for a fence that would never be submitted).
 * v0.5 (panvk-win v0.5, 2026-12-05): v0.4 on the phone got through vkCreateDevice and the first GROUP_SUBMIT
 * ran on the GPU (fill + copy results present), but SignalSynchronizationObjectFromGpu after it failed
 * with 0xC000000D -> EIO -> VK_ERROR_DEVICE_LOST.  dxgkrnl refuses e.g. the same sync object twice in one
 * call ("The same sync object handle is passed twice").  kg_collect_syncs now merges duplicate handles
 * (highest value wins, for waits and for signals); a failing GPU wait/signal prints its whole list.
 * v0.4 (panvk-win v0.4, 2026-12-05): BO_CREATE writes the real (64 KB rounded) size back to the caller like
 * panthor does (size is in/out).  v0.3 on the phone: Mesa took the unrounded request as the BO size, so the
 * first VM_BIND of vkCreateDevice mapped a size that is not a page multiple -> kg_bind_ops -EINVAL
 * ("DRM_IOCTL_PANTHOR_VM_BIND failed (err=22)", no D3DKMT call made).  kgdrm's own EINVAL/ENOENT
 * refusals in VM_BIND now print why on stderr.
 * v0.2 (panvk-win v0.2, 2026-12-04): kgdrm_open creates the D3DKMT device BEFORE reserving PanVK's GPU VA
 * range.  v0.1 reserved first; on the phone, vktest (Mesa debug messenger) reported "failed to open device"
 * while the same calls passed inside kmtest, whose process had already created a device on the adapter
 * (the per-process VidMm state the reservation needs exists only after the first CreateDevice).  Every
 * failing D3DKMT call is now printed to stderr (function, line, NTSTATUS) - Mesa does not log errno.
 *
 * Error convention: like the DRM ioctls - return -1 with errno set; the drmSyncobj-style entry
 * points return -errno (and set errno), as libdrm does.
 *
 * Copyright (c) 2026 Ko_KO_CHICKEN
 * SPDX-License-Identifier: MIT
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <d3dkmthk.h>

#include "drm-uapi/drm.h"
#include "drm-uapi/panthor_drm.h"
#include "util/u_sync_provider.h"

#include "kgdrm.h"
#include "kgperf.h"
#include "klimtgpu_freq_v0_9_1.h"

#ifndef ETIME
#define ETIME 62
#endif

/* ------------------------------------------------------------------ KlimtGpu private data */
#define KG_UMD_MAGIC        0x504C474BUL
#define KGAL_MAGIC          0x4C41474BUL
#define KGAL_F_CPU_VISIBLE  0x1
#define KGCX_MAGIC          0x58434B47UL
#define KGES_MAGIC          0x5345474BUL

typedef struct { ULONG Magic, Version, GpuId, ShaderPresentLo, SelfTestResult, RunState, VaBits, Flags; } KG_UMD_INFO;
typedef struct { ULONG Magic, Flags; ULONG64 Size; } KGAL_PRIV;
typedef struct { ULONG Magic, CsIndex, GroupKey, Reserved; } KGCX_PRIV;
/* v0.13: KlimtGpu 0.7.8 multi-stream packets (context CsIndex KGCX_CS_MULTI, DMA private data KGMS_PRIV) */
#define KGCX_CS_MULTI       0x80
#define KG_DRV_MULTI        0x780
#define KG_DRV_FREQ         0x800      /* Escape code 4 (frequency, busy time) */
#define KG_DRV_CACHE        0x910      /* GPU caches; DriverProtection bit 0 = uncached; cache + heap numbers in code 4 */
#define KG_PROT_UNCACHED    1ull
#define KGMS_MAGIC          0x534D474BUL           /* 'KGMS' */
#define KGMS_MAX            24
typedef struct { ULONG Cs, Size; ULONG64 Va; } KGMS_ENTRY;
typedef struct { ULONG Magic, Count; KGMS_ENTRY E[KGMS_MAX]; } KGMS_PRIV;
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

/* ------------------------------------------------------------------ D3DKMT thunks (gdi32) */
typedef NTSTATUS(APIENTRY *PFN_ENUM2)(D3DKMT_ENUMADAPTERS2 *);
typedef NTSTATUS(APIENTRY *PFN_QAI)(D3DKMT_QUERYADAPTERINFO *);
typedef NTSTATUS(APIENTRY *PFN_CLOSEADAPTER)(D3DKMT_CLOSEADAPTER *);
typedef NTSTATUS(APIENTRY *PFN_CREATEDEVICE)(D3DKMT_CREATEDEVICE *);
typedef NTSTATUS(APIENTRY *PFN_DESTROYDEVICE)(D3DKMT_DESTROYDEVICE *);
typedef NTSTATUS(APIENTRY *PFN_CREATEPQ)(D3DKMT_CREATEPAGINGQUEUE *);
typedef NTSTATUS(APIENTRY *PFN_DESTROYPQ)(D3DDDI_DESTROYPAGINGQUEUE *);
typedef NTSTATUS(APIENTRY *PFN_CREATECTXV)(D3DKMT_CREATECONTEXTVIRTUAL *);
typedef NTSTATUS(APIENTRY *PFN_DESTROYCTX)(D3DKMT_DESTROYCONTEXT *);
typedef NTSTATUS(APIENTRY *PFN_CREATEALLOC2)(D3DKMT_CREATEALLOCATION *);
typedef NTSTATUS(APIENTRY *PFN_DESTROYALLOC2)(D3DKMT_DESTROYALLOCATION2 *);
typedef NTSTATUS(APIENTRY *PFN_MAKERES)(D3DDDI_MAKERESIDENT *);
typedef NTSTATUS(APIENTRY *PFN_LOCK2)(D3DKMT_LOCK2 *);
typedef NTSTATUS(APIENTRY *PFN_UNLOCK2)(D3DKMT_UNLOCK2 *);
typedef NTSTATUS(APIENTRY *PFN_SUBMIT)(D3DKMT_SUBMITCOMMAND *);
typedef NTSTATUS(APIENTRY *PFN_ESCAPE)(D3DKMT_ESCAPE *);
typedef NTSTATUS(APIENTRY *PFN_CREATESYNC2)(D3DKMT_CREATESYNCHRONIZATIONOBJECT2 *);
typedef NTSTATUS(APIENTRY *PFN_DESTROYSYNC)(D3DKMT_DESTROYSYNCHRONIZATIONOBJECT *);
typedef NTSTATUS(APIENTRY *PFN_SIGNALGPU)(D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU *);
typedef NTSTATUS(APIENTRY *PFN_WAITGPU)(D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMGPU *);
typedef NTSTATUS(APIENTRY *PFN_SIGNALCPU)(D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU *);
typedef NTSTATUS(APIENTRY *PFN_WAITCPU)(const D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU *);
typedef NTSTATUS(APIENTRY *PFN_GETSTATE)(D3DKMT_GETDEVICESTATE *);
typedef NTSTATUS(APIENTRY *PFN_RESERVEVA)(D3DDDI_RESERVEGPUVIRTUALADDRESS *);
typedef NTSTATUS(APIENTRY *PFN_FREEVA)(D3DKMT_FREEGPUVIRTUALADDRESS *);
typedef NTSTATUS(APIENTRY *PFN_UPDATEVA)(D3DKMT_UPDATEGPUVIRTUALADDRESS *);

static struct {
   int ok;
   PFN_ENUM2 Enum2; PFN_QAI Qai; PFN_CLOSEADAPTER CloseAdapter; PFN_CREATEDEVICE CreateDevice;
   PFN_DESTROYDEVICE DestroyDevice; PFN_CREATEPQ CreatePq; PFN_DESTROYPQ DestroyPq;
   PFN_CREATECTXV CreateCtxV; PFN_DESTROYCTX DestroyCtx; PFN_CREATEALLOC2 CreateAlloc2;
   PFN_DESTROYALLOC2 DestroyAlloc2; PFN_MAKERES MakeRes; PFN_LOCK2 Lock2; PFN_UNLOCK2 Unlock2;
   PFN_SUBMIT Submit; PFN_ESCAPE Escape; PFN_CREATESYNC2 CreateSync2; PFN_DESTROYSYNC DestroySync;
   PFN_SIGNALGPU SignalGpu; PFN_WAITGPU WaitGpu; PFN_SIGNALCPU SignalCpu; PFN_RESERVEVA ReserveVa;
   PFN_FREEVA FreeVa; PFN_UPDATEVA UpdateVa;
   PFN_WAITCPU WaitCpu; PFN_GETSTATE GetState;   /* v0.14, may be missing */
} K;

static volatile LONG g_last_status;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_fd_lock;

static void kg_opt_init(void);
static void kg_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static BOOL CALLBACK
kg_init_once(PINIT_ONCE o, PVOID p, PVOID *c)
{
   HMODULE g;

   (void)o; (void)p; (void)c;
   InitializeCriticalSection(&g_fd_lock);
   g = LoadLibraryW(L"gdi32.dll");
   if (!g)
      return TRUE;
#define L_(f, n) (*(FARPROC *)&K.f = GetProcAddress(g, n), K.f != NULL)
   K.ok = L_(Enum2, "D3DKMTEnumAdapters2") && L_(Qai, "D3DKMTQueryAdapterInfo") &&
          L_(CloseAdapter, "D3DKMTCloseAdapter") && L_(CreateDevice, "D3DKMTCreateDevice") &&
          L_(DestroyDevice, "D3DKMTDestroyDevice") && L_(CreatePq, "D3DKMTCreatePagingQueue") &&
          L_(DestroyPq, "D3DKMTDestroyPagingQueue") && L_(CreateCtxV, "D3DKMTCreateContextVirtual") &&
          L_(DestroyCtx, "D3DKMTDestroyContext") && L_(CreateAlloc2, "D3DKMTCreateAllocation2") &&
          L_(DestroyAlloc2, "D3DKMTDestroyAllocation2") && L_(MakeRes, "D3DKMTMakeResident") &&
          L_(Lock2, "D3DKMTLock2") && L_(Unlock2, "D3DKMTUnlock2") &&
          L_(Submit, "D3DKMTSubmitCommand") && L_(Escape, "D3DKMTEscape") &&
          L_(CreateSync2, "D3DKMTCreateSynchronizationObject2") &&
          L_(DestroySync, "D3DKMTDestroySynchronizationObject") &&
          L_(SignalGpu, "D3DKMTSignalSynchronizationObjectFromGpu") &&
          L_(WaitGpu, "D3DKMTWaitForSynchronizationObjectFromGpu") &&
          L_(SignalCpu, "D3DKMTSignalSynchronizationObjectFromCpu") &&
          L_(ReserveVa, "D3DKMTReserveGpuVirtualAddress") &&
          L_(FreeVa, "D3DKMTFreeGpuVirtualAddress") &&
          L_(UpdateVa, "D3DKMTUpdateGpuVirtualAddress");
   (void)(L_(WaitCpu, "D3DKMTWaitForSynchronizationObjectFromCpu"));
   (void)(L_(GetState, "D3DKMTGetDeviceState"));
#undef L_
   kg_opt_init();
   return TRUE;
}

static void
kg_init(void)
{
   InitOnceExecuteOnce(&g_once, kg_init_once, NULL, NULL);
}

static int
kg_ok_at(NTSTATUS st, const char *fn, int line)
{
   if (st < 0) {
      InterlockedExchange(&g_last_status, (LONG)st);
      fprintf(stderr, "kgdrm: %s:%d D3DKMT call failed, NTSTATUS 0x%08lx\n", fn, line, (unsigned long)st);
      fflush(stderr);
      return 0;
   }
   return 1;
}
#define kg_ok(st) kg_ok_at((st), __func__, __LINE__)

static int
kg_fail(int err)
{
   errno = err;
   return -1;
}

long
kgdrm_last_status(void)
{
   return (long)g_last_status;
}

int64_t
kgdrm_time_ns(void)
{
   static LARGE_INTEGER freq;
   LARGE_INTEGER now;
   int64_t sec;

   if (freq.QuadPart == 0)
      QueryPerformanceFrequency(&freq);
   QueryPerformanceCounter(&now);
   sec = now.QuadPart / freq.QuadPart;
   return sec * INT64_C(1000000000) +
          (now.QuadPart - sec * freq.QuadPart) * INT64_C(1000000000) / freq.QuadPart;
}

/* ------------------------------------------------------------------ v0.11 options + log */
/* KGDRM_LOG=<path prefix>  every GROUP_SUBMIT (queue, stream, wait/signal lists with the current fence
 *                          values) and every syncobj operation go to <prefix>_<exe>_<pid>.log
 * KGDRM_GPUWAIT=0|1        0: a submit first waits on the CPU for its fences; 1: only dxgkrnl waits for them
 *                          (WaitForSynchronizationObjectFromGpu).  Not set: 1 with multi-stream packets, 0 without
 * KGDRM_POLL=1             v0.14: waits look every 0.25 ms instead of sleeping until dxgkrnl sets an event
 * KGDRM_CPUWAIT_MS=<n>     how long a submit waits on the CPU before falling back to the GPU wait (2000)
 * KGDRM_MULTI=0            v0.13: no multi-stream packets (v0.11 per-queue submission)
 * KGDRM_HEAP_CHUNKS=<n>    v0.15: tiler heap size in chunks of 2 MB (default: 128 for the first heap, then 64)
 * KGDRM_INSTANCE=0|1|2     v0.16: see kgdrm_instance_mode() */
static struct {
   int   multi;        /* v0.13: KGDRM_MULTI (default 1) */
   int   gpuwait;      /* -1 = not set */
   int   poll;         /* v0.14 */
   int   heap_chunks;  /* v0.15, 0 = not set */
   DWORD cpuwait_ms;
   FILE *log;
   CRITICAL_SECTION log_lock;
   int64_t t0;
} g_opt;

static void
kg_opt_init(void)
{
   char v[MAX_PATH];
   DWORD n;

   InitializeCriticalSection(&g_opt.log_lock);
   g_opt.cpuwait_ms = 2000;
   g_opt.multi = 1;
   n = GetEnvironmentVariableA("KGDRM_MULTI", v, sizeof(v));
   if (n > 0 && n < sizeof(v) && v[0] == '0')
      g_opt.multi = 0;
   n = GetEnvironmentVariableA("KGDRM_GPUWAIT", v, sizeof(v));
   g_opt.gpuwait = n > 0 && n < sizeof(v) ? v[0] != '0' : -1;
   n = GetEnvironmentVariableA("KGDRM_POLL", v, sizeof(v));
   g_opt.poll = n > 0 && n < sizeof(v) && v[0] != '0';
   n = GetEnvironmentVariableA("KGDRM_CPUWAIT_MS", v, sizeof(v));
   if (n > 0 && n < sizeof(v))
      g_opt.cpuwait_ms = (DWORD)strtoul(v, NULL, 0);
   n = GetEnvironmentVariableA("KGDRM_HEAP_CHUNKS", v, sizeof(v));
   g_opt.heap_chunks = n > 0 && n < sizeof(v) ? atoi(v) : 0;
   n = GetEnvironmentVariableA("KGDRM_LOG", v, sizeof(v));
   if (n > 0 && n < sizeof(v) - 1 && v[0] != '0') {
      char exe[MAX_PATH], path[2 * MAX_PATH + 64];
      const char *b = exe;
      DWORD m = GetModuleFileNameA(NULL, exe, sizeof(exe));
      if (m == 0 || m >= sizeof(exe))
         strcpy(exe, "app");
      for (const char *q = exe; *q; q++)
         if (*q == '\\' || *q == '/')
            b = q + 1;
      snprintf(path, sizeof(path), "%s_%s_%lu.log", v, b, (unsigned long)GetCurrentProcessId());
      g_opt.log = fopen(path, "w");
   }
   kg_log("kgdrm v0.16 start: multi=%d gpuwait=%d poll=%d cpuwait_ms=%lu events=%s", g_opt.multi, g_opt.gpuwait,
          g_opt.poll, (unsigned long)g_opt.cpuwait_ms, K.WaitCpu ? "yes" : "no");
}

int64_t kgdrm_time_ns(void);

static void
kg_log(const char *fmt, ...)
{
   va_list ap;

   if (!g_opt.log)
      return;
   EnterCriticalSection(&g_opt.log_lock);
   int64_t t = kgdrm_time_ns();
   if (!g_opt.t0)
      g_opt.t0 = t;
   fprintf(g_opt.log, "%9.3f t%-5lu ", (double)(t - g_opt.t0) / 1e6, (unsigned long)GetCurrentThreadId());
   va_start(ap, fmt);
   vfprintf(g_opt.log, fmt, ap);
   va_end(ap);
   fputc('\n', g_opt.log);
   fflush(g_opt.log);
   LeaveCriticalSection(&g_opt.log_lock);
}
#define KG_LOGGING (g_opt.log != NULL)

/* ------------------------------------------------------------------ objects */
typedef struct kg_sobj {
   int                used;
   D3DKMT_HANDLE      h;
   volatile uint64_t *cpu;     /* monitored fence value, CPU view */
   uint64_t           point;   /* highest fence value scheduled = the "current fence" (binary view) */
   int                has_fence; /* binary: a signal operation has been scheduled */
   uint64_t           base;    /* v0.6: fence value of timeline point 0 (raised by reset) */
   D3DKMT_HANDLE      gctx;    /* v0.14: context on which dxgkrnl will signal gval (0 = none) */
   uint64_t           gval;    /*        highest value queued there */
} kg_sobj;

/* v0.6: binary signal - a new fence value above everything scheduled so far */
static inline uint64_t
kg_sobj_next(kg_sobj *s)
{
   uint64_t v = (*s->cpu > s->point ? *s->cpu : s->point) + 1;
   s->point = v;
   s->has_fence = 1;
   return v;
}

/* v0.6: timeline signal of point t (t > 0) - fence value base + t; it becomes the current fence */
static inline uint64_t
kg_sobj_tl_signal(kg_sobj *s, uint64_t t)
{
   uint64_t v = s->base + t;
   if (v > s->point)
      s->point = v;
   s->has_fence = 1;
   return v;
}

typedef struct kg_bo {
   int           used;
   D3DKMT_HANDLE h;
   uint64_t      size;
   uint32_t      flags;        /* DRM_PANTHOR_BO_* */
   void         *map;
   int           maprefs;
   char          label[32];
} kg_bo;

typedef struct kg_vm {
   int           used;
   D3DKMT_HANDLE bindctx;      /* context the VA updates are ordered against */
   uint32_t      fence;        /* syncobj handle used as the update fence */
   uint64_t      fence_val;
   /* driver-internal VA (tiler heaps), its own reservation */
   uint64_t      kva_base, kva_size, kva_next;
} kg_vm;

typedef struct kg_group {
   int           used;
   uint32_t      vm_id;
   uint32_t      nq;
   D3DKMT_HANDLE ctx[3];
   uint32_t      key;
   D3DKMT_HANDLE mctx;         /* v0.13: multi-stream context (0 = none) */
} kg_group;

typedef struct kg_heap {
   int      used;
   uint32_t vm_id;
   uint32_t ctx_bo, chunk_bo;
   uint64_t ctx_va, chunk_va, chunk_bytes;
} kg_heap;

#define KG_MAX(type) (sizeof(((kg_file *)0)->type) / sizeof(((kg_file *)0)->type[0]))

/* v0.14 locks: mm_lock first, then lock.  lock guards every table and the order of the D3DKMT submit calls and
 * is only held for microseconds; mm_lock is held during a whole memory operation (buffer, mapping, heap, VM,
 * group), which gives lock back while Windows works on it. */
typedef struct kg_file {
   LONG              refs;
   CRITICAL_SECTION  lock;
   CRITICAL_SECTION  mm_lock;
   CONDITION_VARIABLE submit_cv;    /* v0.14: a syncobj got a new fence */
   uint32_t          submit_seq;
   volatile LONG     lost;          /* v0.14: the GPU was reset under this device */
   D3DKMT_HANDLE     hAdapter, hDevice, hPq, hPqSync;
   volatile uint64_t *pq_fence;
   KG_ESC_GPUINFO    gi;
   uint64_t          va_base, va_size;   /* PanVK's VA range (reserved) */
   uint32_t          group_key_next;
   uint32_t          drv_version;   /* v0.13: KlimtGpu KG_VERSION (0x780 = 0.7.8) */
   int               multi_off;     /* v0.13: multi-stream packets refused once -> per-queue path */
   kg_bo            *bos;    uint32_t nbos;
   kg_sobj          *sobjs;  uint32_t nsobjs;
   kg_vm             vms[8];
   kg_group          groups[64];
   kg_heap           heaps[64];
   char              desc[256];
} kg_file;

#define KG_MAX_FDS 256
static struct { kg_file *f; } g_fds[KG_MAX_FDS];

static kg_file *
kg_get(int fd)
{
   kg_file *f = NULL;

   kg_init();
   if (fd < KGDRM_FD_BASE || fd >= KGDRM_FD_BASE + KG_MAX_FDS)
      return NULL;
   EnterCriticalSection(&g_fd_lock);
   f = g_fds[fd - KGDRM_FD_BASE].f;
   LeaveCriticalSection(&g_fd_lock);
   return f;
}

int
kgdrm_is_fd(int fd)
{
   return kg_get(fd) != NULL;
}

/* Grow-only handle tables (handles never move: index + 1). */
static uint32_t
kg_new_bo(kg_file *f)
{
   for (uint32_t i = 0; i < f->nbos; i++)
      if (!f->bos[i].used) {
         memset(&f->bos[i], 0, sizeof(f->bos[i]));
         f->bos[i].used = 1;
         return i + 1;
      }
   uint32_t n = f->nbos ? f->nbos * 2 : 256;
   kg_bo *nb = realloc(f->bos, n * sizeof(*nb));
   if (!nb)
      return 0;
   memset(nb + f->nbos, 0, (n - f->nbos) * sizeof(*nb));
   f->bos = nb;
   uint32_t h = f->nbos + 1;
   f->nbos = n;
   f->bos[h - 1].used = 1;
   return h;
}

static kg_bo *
kg_bo_get(kg_file *f, uint32_t h)
{
   return (h && h <= f->nbos && f->bos[h - 1].used) ? &f->bos[h - 1] : NULL;
}

static uint32_t
kg_new_sobj(kg_file *f)
{
   for (uint32_t i = 0; i < f->nsobjs; i++)
      if (!f->sobjs[i].used) {
         memset(&f->sobjs[i], 0, sizeof(f->sobjs[i]));
         f->sobjs[i].used = 1;
         return i + 1;
      }
   uint32_t n = f->nsobjs ? f->nsobjs * 2 : 256;
   kg_sobj *ns = realloc(f->sobjs, n * sizeof(*ns));
   if (!ns)
      return 0;
   memset(ns + f->nsobjs, 0, (n - f->nsobjs) * sizeof(*ns));
   f->sobjs = ns;
   uint32_t h = f->nsobjs + 1;
   f->nsobjs = n;
   f->sobjs[h - 1].used = 1;
   return h;
}

static kg_sobj *
kg_sobj_get(kg_file *f, uint32_t h)
{
   return (h && h <= f->nsobjs && f->sobjs[h - 1].used) ? &f->sobjs[h - 1] : NULL;
}

/* ------------------------------------------------------------------ open / close */
static int
kg_escape(kg_file *f, void *data, UINT size)
{
   D3DKMT_ESCAPE e;

   memset(&e, 0, sizeof(e));
   e.hAdapter = f->hAdapter;
   e.hDevice = f->hDevice;
   e.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
   e.pPrivateDriverData = data;
   e.PrivateDriverDataSize = size;
   return kg_ok(K.Escape(&e));
}

static void
kg_file_free(kg_file *f)
{
   if (!f)
      return;
   if (f->hDevice) {
      D3DKMT_DESTROYDEVICE d = { .hDevice = f->hDevice };
      K.DestroyDevice(&d);             /* also destroys contexts, allocations, sync objects */
   }
   if (f->hAdapter) {
      D3DKMT_CLOSEADAPTER c = { .hAdapter = f->hAdapter };
      K.CloseAdapter(&c);
   }
   free(f->bos);
   free(f->sobjs);
   DeleteCriticalSection(&f->lock);
   DeleteCriticalSection(&f->mm_lock);
   free(f);
}

static int
kg_reserve(kg_file *f, uint64_t want_base, uint64_t size, uint64_t min_addr, uint64_t *out)
{
   D3DDDI_RESERVEGPUVIRTUALADDRESS r;

   memset(&r, 0, sizeof(r));
   r.hAdapter = f->hAdapter;
   r.BaseAddress = want_base;
   r.MinimumAddress = min_addr;
   r.MaximumAddress = 0;
   r.Size = size;
   if (!kg_ok(K.ReserveVa(&r)))
      return 0;
   *out = r.VirtualAddress;
   return 1;
}

int
kgdrm_open(const char *path)
{
   D3DKMT_ADAPTERINFO ad[16];
   D3DKMT_ENUMADAPTERS2 en;
   kg_file *f;
   int slot;

   (void)path;
   kg_init();
   if (!K.ok)
      return kg_fail(ENODEV);
   f = calloc(1, sizeof(*f));
   if (!f)
      return kg_fail(ENOMEM);
   InitializeCriticalSection(&f->lock);
   InitializeCriticalSection(&f->mm_lock);
   InitializeConditionVariable(&f->submit_cv);
   f->refs = 1;
   f->group_key_next = (uint32_t)GetCurrentProcessId() << 8;

   memset(&en, 0, sizeof(en));
   en.NumAdapters = 16;
   en.pAdapters = ad;
   if (!kg_ok(K.Enum2(&en))) {
      kg_file_free(f);
      return kg_fail(ENODEV);
   }
   for (ULONG i = 0; i < en.NumAdapters; i++) {
      KG_UMD_INFO info;
      D3DKMT_QUERYADAPTERINFO q;

      memset(&info, 0, sizeof(info));
      memset(&q, 0, sizeof(q));
      q.hAdapter = ad[i].hAdapter;
      q.Type = KMTQAITYPE_UMDRIVERPRIVATE;
      q.pPrivateDriverData = &info;
      q.PrivateDriverDataSize = sizeof(info);
      if (!f->hAdapter && K.Qai(&q) >= 0 && info.Magic == KG_UMD_MAGIC && info.Version >= 0x700 &&
          info.RunState == 1) {
         f->hAdapter = ad[i].hAdapter;
         f->drv_version = info.Version;
      } else {
         D3DKMT_CLOSEADAPTER c = { .hAdapter = ad[i].hAdapter };
         K.CloseAdapter(&c);
      }
   }
   if (!f->hAdapter) {
      fprintf(stderr, "kgdrm: open: no KlimtGpu adapter with the runtime up\n");
      kg_file_free(f);
      return kg_fail(ENODEV);
   }

   D3DKMT_CREATEDEVICE cd;
   memset(&cd, 0, sizeof(cd));
   cd.hAdapter = f->hAdapter;
   if (!kg_ok(K.CreateDevice(&cd))) {
      kg_file_free(f);
      return kg_fail(ENODEV);
   }
   f->hDevice = cd.hDevice;

   /* PanVK's VA range.  PanVK's heaps are absolute: executable code lives below 4 GB ([start, 4 GB)),
    * the rest from 4 GB up, so the range must start low and run past 4 GB.  It is reserved right after
    * the device is created (v0.2; before it, the reservation fails: no VidMm process state yet) and before
    * anything else of this process is created on the adapter (dxgkrnl hands out its own VAs - monitored
    * fences, paging fences - from what is left: [2^46, 2^47) and below the start).
    * The first file of a process takes [32 MB, 64 TB); a second one (second VkDevice instance in the
    * same process) shares that range (see README: one VkDevice per process for now). */
   {
      static const uint64_t starts[] = { 0x2000000ull, 0x4000000ull, 0x10000000ull, 0x40000000ull };
      static uint64_t g_base, g_size;           /* per process */
      uint64_t base = 0;
      unsigned i;

      EnterCriticalSection(&g_fd_lock);
      if (g_size) {
         f->va_base = g_base;
         f->va_size = g_size;
      } else {
         for (i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
            uint64_t size = (1ull << 46) - starts[i];
            if (kg_reserve(f, starts[i], size, 0, &base)) {
               g_base = f->va_base = base;
               g_size = f->va_size = size;
               break;
            }
         }
      }
      LeaveCriticalSection(&g_fd_lock);
      if (!f->va_size) {
         fprintf(stderr, "kgdrm: open: GPU VA range [32 MB .. 64 TB) could not be reserved\n");
         kg_file_free(f);
         return kg_fail(ENOMEM);
      }
   }

   D3DKMT_CREATEPAGINGQUEUE pq;
   memset(&pq, 0, sizeof(pq));
   pq.hDevice = f->hDevice;
   pq.Priority = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
   if (!kg_ok(K.CreatePq(&pq))) {
      kg_file_free(f);
      return kg_fail(ENODEV);
   }
   f->hPq = pq.hPagingQueue;
   f->hPqSync = pq.hSyncObject;
   f->pq_fence = (volatile uint64_t *)pq.FenceValueCPUVirtualAddress;

   memset(&f->gi, 0, sizeof(f->gi));
   f->gi.Magic = KGES_MAGIC;
   f->gi.Code = 2;
   if (!kg_escape(f, &f->gi, sizeof(f->gi)) || !f->gi.Valid) {
      fprintf(stderr, "kgdrm: open: GPU info escape failed or not valid (valid %lu)\n", (unsigned long)f->gi.Valid);
      kg_file_free(f);
      return kg_fail(ENODEV);
   }

   snprintf(f->desc, sizeof(f->desc),
            "KlimtGpu gpu_id %08lx cores %08lx%08lx csf %08lx VA [%llx, %llx)",
            (unsigned long)f->gi.GpuId, (unsigned long)f->gi.ShaderPresentHi,
            (unsigned long)f->gi.ShaderPresentLo, (unsigned long)f->gi.CsfId,
            (unsigned long long)f->va_base, (unsigned long long)(f->va_base + f->va_size));

   EnterCriticalSection(&g_fd_lock);
   for (slot = 0; slot < KG_MAX_FDS && g_fds[slot].f; slot++)
      ;
   if (slot == KG_MAX_FDS) {
      LeaveCriticalSection(&g_fd_lock);
      kg_file_free(f);
      return kg_fail(EMFILE);
   }
   g_fds[slot].f = f;
   /* The first file of the process is kept alive until the process exits: its device anchors the
    * process VA reservation above (whatever dxgkrnl ties a reservation's lifetime to). */
   static kg_file *g_anchor;
   if (!g_anchor) {
      g_anchor = f;
      InterlockedIncrement(&f->refs);
   }
   LeaveCriticalSection(&g_fd_lock);
   return KGDRM_FD_BASE + slot;
}

/* Light probe for device enumeration: a KlimtGpu v0.7 adapter with the GPU runtime up exists. */
int
kgdrm_probe(void)
{
   D3DKMT_ADAPTERINFO ad[16];
   D3DKMT_ENUMADAPTERS2 en;
   int found = 0;

   kg_init();
   if (!K.ok)
      return 0;
   memset(&en, 0, sizeof(en));
   en.NumAdapters = 16;
   en.pAdapters = ad;
   if (!kg_ok(K.Enum2(&en)))
      return 0;
   for (ULONG i = 0; i < en.NumAdapters; i++) {
      KG_UMD_INFO info;
      D3DKMT_QUERYADAPTERINFO q;

      memset(&info, 0, sizeof(info));
      memset(&q, 0, sizeof(q));
      q.hAdapter = ad[i].hAdapter;
      q.Type = KMTQAITYPE_UMDRIVERPRIVATE;
      q.pPrivateDriverData = &info;
      q.PrivateDriverDataSize = sizeof(info);
      if (K.Qai(&q) >= 0 && info.Magic == KG_UMD_MAGIC && info.Version >= 0x700 && info.RunState == 1)
         found = 1;
      D3DKMT_CLOSEADAPTER c = { .hAdapter = ad[i].hAdapter };
      K.CloseAdapter(&c);
   }
   return found;
}

int
kgdrm_dup(int fd)
{
   kg_file *f = kg_get(fd);
   int slot;

   if (!f)
      return kg_fail(EBADF);
   EnterCriticalSection(&g_fd_lock);
   for (slot = 0; slot < KG_MAX_FDS && g_fds[slot].f; slot++)
      ;
   if (slot == KG_MAX_FDS) {
      LeaveCriticalSection(&g_fd_lock);
      return kg_fail(EMFILE);
   }
   InterlockedIncrement(&f->refs);
   g_fds[slot].f = f;
   LeaveCriticalSection(&g_fd_lock);
   return KGDRM_FD_BASE + slot;
}

int
kgdrm_close(int fd)
{
   kg_file *f;

   kg_init();
   if (fd < KGDRM_FD_BASE || fd >= KGDRM_FD_BASE + KG_MAX_FDS)
      return kg_fail(EBADF);
   EnterCriticalSection(&g_fd_lock);
   f = g_fds[fd - KGDRM_FD_BASE].f;
   g_fds[fd - KGDRM_FD_BASE].f = NULL;
   LeaveCriticalSection(&g_fd_lock);
   if (!f)
      return kg_fail(EBADF);
   if (InterlockedDecrement(&f->refs) == 0)
      kg_file_free(f);
   return 0;
}

const char *
kgdrm_describe(int fd)
{
   kg_file *f = kg_get(fd);
   return f ? f->desc : "not a KlimtGpu fd";
}

int
kgdrm_user_va_range(int fd, uint64_t *start, uint64_t *size)
{
   kg_file *f = kg_get(fd);

   if (!f)
      return kg_fail(EBADF);
   *start = f->va_base;
   *size = f->va_size;
   return 0;
}

/* ------------------------------------------------------------------ v0.14: waiting */
#define KG_WAIT_OBJS   32            /* = D3DDDI_MAX_OBJECT_WAITED_ON */
#define KG_SPIN_NS     30000         /* answers often come within microseconds: look a little before blocking */
#define KG_SLICE_MS    100           /* look again at least this often, whatever the event does */
#define KG_LOST_NS     INT64_C(1000000000)

typedef struct kg_waiter {
   int64_t       t0;
   HANDLE        ev, timer;
   int           any;                /* one of the objects is enough */
   int           armed;              /* dxgkrnl will set ev for the set ah/av */
   int           timed_out;          /* the last step ended without the event */
   UINT          n, an;
   D3DKMT_HANDLE h[KG_WAIT_OBJS], ah[KG_WAIT_OBJS];
   uint64_t      v[KG_WAIT_OBJS], av[KG_WAIT_OBJS];
} kg_waiter;

/* Events are kept for the next wait.  One may still be set late by a wait that ended by timeout: that only
 * makes its next user look once more. */
static struct { SRWLOCK lock; int n; HANDLE ev[32]; } g_events = { SRWLOCK_INIT, 0, { 0 } };
static volatile LONG g_missed, g_wait_refused;

static HANDLE
kg_event_get(void)
{
   HANDLE h = NULL;

   AcquireSRWLockExclusive(&g_events.lock);
   if (g_events.n)
      h = g_events.ev[--g_events.n];
   ReleaseSRWLockExclusive(&g_events.lock);
   return h ? h : CreateEventW(NULL, FALSE, FALSE, NULL);
}

static void
kg_event_put(HANDLE h)
{
   AcquireSRWLockExclusive(&g_events.lock);
   if (g_events.n < (int)(sizeof(g_events.ev) / sizeof(g_events.ev[0]))) {
      g_events.ev[g_events.n++] = h;
      h = NULL;
   }
   ReleaseSRWLockExclusive(&g_events.lock);
   if (h)
      CloseHandle(h);
}

static void
kg_waiter_begin(kg_waiter *w, int any)
{
   w->t0 = kgdrm_time_ns();
   w->ev = w->timer = NULL;
   w->any = any;
   w->armed = w->timed_out = 0;
   w->n = w->an = 0;
}

/* The condition holds (or the caller gives up): done = it holds. */
static void
kg_waiter_end(kg_waiter *w, int done)
{
   if (done && w->timed_out && InterlockedIncrement(&g_missed) == 3 && !g_opt.poll) {
      /* three times in a row the fence had its value although the event was never set */
      g_opt.poll = 1;
      fprintf(stderr, "kgdrm: fence events do not arrive - waiting with a timer instead\n");
      fflush(stderr);
      kg_log("EVENTS MISSED - timer waits from now on");
   }
   if (w->ev)
      kg_event_put(w->ev);
   if (w->timer)
      CloseHandle(w->timer);
}

/* What is still missing: object h must reach value v. */
static void
kg_waiter_add(kg_waiter *w, D3DKMT_HANDLE h, uint64_t v)
{
   for (UINT i = 0; i < w->n; i++) {
      if (w->h[i] == h) {            /* one entry per object: all = the highest value, any = the lowest */
         if (w->any ? v < w->v[i] : v > w->v[i])
            w->v[i] = v;
         return;
      }
   }
   if (w->n < KG_WAIT_OBJS) {
      w->h[w->n] = h;
      w->v[w->n++] = v;
   }
}

static void
kg_nap(kg_waiter *w)
{
   LARGE_INTEGER due;

   if (!w->timer)
      w->timer = CreateWaitableTimerExW(NULL, NULL, 2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
   due.QuadPart = -2500;             /* 0.25 ms */
   if (w->timer && SetWaitableTimer(w->timer, &due, 0, NULL, NULL, FALSE))
      WaitForSingleObject(w->timer, 20);
   else
      Sleep(1);
}

/* One step of a wait whose condition the caller just found not met.  Returns when something may have
 * changed; the caller always looks again.  No lock may be held. */
static void
kg_wait_step(kg_file *f, kg_waiter *w, int64_t deadline)
{
   int64_t now = kgdrm_time_ns(), left = deadline - now;
   DWORD ms = KG_SLICE_MS;

   w->timed_out = 0;
   if (left <= 0)
      return;
   if (now - w->t0 < KG_SPIN_NS) {
      for (int i = 0; i < 40; i++)
         YieldProcessor();
      return;
   }
   if (left < (int64_t)KG_SLICE_MS * 1000000)
      ms = (DWORD)(left / 1000000) + 1;
   if (w->n && K.WaitCpu && !g_opt.poll) {
      if (!w->ev)
         w->ev = kg_event_get();
      if (w->ev && !(w->armed && w->an == w->n && !memcmp(w->ah, w->h, w->n * sizeof(w->h[0])) &&
                     !memcmp(w->av, w->v, w->n * sizeof(w->v[0])))) {
         D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU c;
         memset(&c, 0, sizeof(c));
         c.hDevice = f->hDevice;
         c.ObjectCount = w->n;
         c.ObjectHandleArray = w->h;
         c.FenceValueArray = w->v;
         c.hAsyncEvent = w->ev;
         c.Flags.WaitAny = w->any ? 1 : 0;
         NTSTATUS st = K.WaitCpu(&c);     /* already reached: dxgkrnl sets the event at once */
         w->armed = st >= 0;
         if (st < 0 && InterlockedIncrement(&g_wait_refused) == 1) {
            fprintf(stderr, "kgdrm: event wait refused (NTSTATUS 0x%08lx) - 0.25 ms timer used instead\n", (unsigned long)st);
            fflush(stderr);
         }
         w->an = w->n;
         memcpy(w->ah, w->h, w->n * sizeof(w->h[0]));
         memcpy(w->av, w->v, w->n * sizeof(w->v[0]));
      }
      if (w->ev && w->armed) {
         if (WaitForSingleObject(w->ev, ms) == WAIT_OBJECT_0) {
            w->armed = 0;
            InterlockedExchange(&g_missed, 0);
         } else {
            w->timed_out = ms == KG_SLICE_MS;
         }
         return;
      }
   }
   kg_nap(w);
}

/* v0.14: was the GPU reset under us?  Fences of a reset device may never be signalled. */
static int
kg_is_lost(kg_file *f)
{
   D3DKMT_GETDEVICESTATE d;

   if (f->lost)
      return 1;
   if (!K.GetState)
      return 0;
   memset(&d, 0, sizeof(d));
   d.hDevice = f->hDevice;
   d.StateType = D3DKMT_DEVICESTATE_EXECUTION;
   if (K.GetState(&d) < 0 || d.ExecutionState == 0 || d.ExecutionState == D3DKMT_DEVICEEXECUTION_ACTIVE)
      return 0;
   if (InterlockedExchange(&f->lost, 1) == 0) {
      fprintf(stderr, "kgdrm: the GPU device was lost (execution state %d)\n", (int)d.ExecutionState);
      fflush(stderr);
      kg_log("DEVICE LOST, execution state %d", (int)d.ExecutionState);
   }
   return 1;
}

/* Wait until *cpu (the fence of kh) reaches want.  1 = reached, 0 = timeout or device lost. */
static int
kg_wait_value(kg_file *f, D3DKMT_HANDLE kh, const volatile uint64_t *cpu, uint64_t want, int64_t timeout_ns)
{
   int64_t end = kgdrm_time_ns() + timeout_ns;
   kg_waiter w;
   int ok;

   if (*cpu >= want)
      return 1;
   kg_waiter_begin(&w, 0);
   while (!(ok = *cpu >= want) && kgdrm_time_ns() < end) {
      if ((f->lost || kgdrm_time_ns() - w.t0 > KG_LOST_NS) && kg_is_lost(f))
         break;
      w.n = 0;
      if (kh)
         kg_waiter_add(&w, kh, want);
      kg_wait_step(f, &w, end);
   }
   kg_waiter_end(&w, ok);
   return ok;
}

/* A fence has its value: what the GPU wrote before must be read from memory now, not from an earlier guess. */
static inline void
kg_fence_reached(void)
{
#if defined(__aarch64__)
   __asm__ volatile("dmb sy" ::: "memory");
#else
   __sync_synchronize();
#endif
}

/* lock held: a syncobj got a new fence (somebody may wait for that, WAIT_FOR_SUBMIT) */
static void
kg_submitted(kg_file *f)
{
   f->submit_seq++;
   WakeAllConditionVariable(&f->submit_cv);
}

/* ------------------------------------------------------------------ sync objects */
static int
kg_sobj_create_locked(kg_file *f, uint32_t flags, uint32_t *handle)
{
   D3DKMT_CREATESYNCHRONIZATIONOBJECT2 c;
   uint32_t h = kg_new_sobj(f);
   kg_sobj *s;

   if (!h)
      return -ENOMEM;
   s = &f->sobjs[h - 1];
   memset(&c, 0, sizeof(c));
   c.hDevice = f->hDevice;
   c.Info.Type = D3DDDI_MONITORED_FENCE;
   c.Info.MonitoredFence.InitialFenceValue = 0;
   if (!kg_ok(K.CreateSync2(&c))) {
      s->used = 0;
      return -ENOMEM;
   }
   s->h = c.hSyncObject;
   s->cpu = (volatile uint64_t *)c.Info.MonitoredFence.FenceValueCPUVirtualAddress;
   s->point = 0;
   s->base = 0;
   s->has_fence = (flags & DRM_SYNCOBJ_CREATE_SIGNALED) ? 1 : 0;
   *handle = h;
   kg_log("create S%u kh %x flags %x", h, (unsigned)s->h, flags);
   return 0;
}

int
kgdrm_syncobj_create(int fd, uint32_t flags, uint32_t *handle)
{
   kg_file *f = kg_get(fd);
   int r;

   if (!f)
      return errno = EBADF, -EBADF;
   EnterCriticalSection(&f->lock);
   r = kg_sobj_create_locked(f, flags, handle);
   LeaveCriticalSection(&f->lock);
   if (r)
      errno = -r;
   return r;
}

int
kgdrm_syncobj_destroy(int fd, uint32_t handle)
{
   kg_file *f = kg_get(fd);
   kg_sobj *s;

   if (!f)
      return errno = EBADF, -EBADF;
   EnterCriticalSection(&f->lock);
   s = kg_sobj_get(f, handle);
   kg_log("destroy S%u", handle);
   if (s) {
      D3DKMT_DESTROYSYNCHRONIZATIONOBJECT d = { .hSyncObject = s->h };
      K.DestroySync(&d);
      s->used = 0;
   }
   LeaveCriticalSection(&f->lock);
   if (!s)
      return errno = EINVAL, -EINVAL;
   return 0;
}

/* CPU signal to an absolute value (monotonic: never lowers the fence). */
static int
kg_signal_cpu(kg_file *f, kg_sobj *s, uint64_t value)
{
   D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU c;

   kg_submitted(f);
   if (*s->cpu >= value)
      return 1;
   memset(&c, 0, sizeof(c));
   c.hDevice = f->hDevice;
   c.ObjectCount = 1;
   c.ObjectHandleArray = &s->h;
   c.FenceValueArray = &value;
   return kg_ok(K.SignalCpu(&c));
}

int
kgdrm_syncobj_signal(int fd, const uint32_t *handles, uint32_t count)
{
   kg_file *f = kg_get(fd);
   int r = 0;

   if (!f)
      return errno = EBADF, -EBADF;
   EnterCriticalSection(&f->lock);
   for (uint32_t i = 0; i < count; i++) {
      kg_sobj *s = kg_sobj_get(f, handles[i]);
      if (!s) { r = -EINVAL; break; }
      uint64_t v = kg_sobj_next(s);
      kg_log("cpu-signal S%u =%llu (cur %llu)", handles[i], (unsigned long long)v, (unsigned long long)*s->cpu);
      if (!kg_signal_cpu(f, s, v)) { r = -EIO; break; }
   }
   LeaveCriticalSection(&f->lock);
   if (r)
      errno = -r;
   return r;
}

int
kgdrm_syncobj_timeline_signal(int fd, const uint32_t *handles, uint64_t *points, uint32_t count)
{
   kg_file *f = kg_get(fd);
   int r = 0;

   if (!f)
      return errno = EBADF, -EBADF;
   EnterCriticalSection(&f->lock);
   for (uint32_t i = 0; i < count; i++) {
      kg_sobj *s = kg_sobj_get(f, handles[i]);
      if (!s) { r = -EINVAL; break; }
      kg_log("cpu-tl-signal S%u :%llu base %llu (cur %llu)", handles[i], (unsigned long long)points[i],
             (unsigned long long)s->base, (unsigned long long)*s->cpu);
      if (points[i] == 0) {           /* point 0 = binary semantics */
         uint64_t v = kg_sobj_next(s);
         if (!kg_signal_cpu(f, s, v)) { r = -EIO; break; }
      } else if (!kg_signal_cpu(f, s, kg_sobj_tl_signal(s, points[i]))) {
         r = -EIO;
         break;
      }
   }
   LeaveCriticalSection(&f->lock);
   if (r)
      errno = -r;
   return r;
}

int
kgdrm_syncobj_reset(int fd, const uint32_t *handles, uint32_t count)
{
   kg_file *f = kg_get(fd);
   int r = 0;

   if (!f)
      return errno = EBADF, -EBADF;
   EnterCriticalSection(&f->lock);
   for (uint32_t i = 0; i < count; i++) {
      kg_sobj *s = kg_sobj_get(f, handles[i]);
      if (!s) { r = -EINVAL; break; }
      s->has_fence = 0;
      if (s->point < *s->cpu)
         s->point = *s->cpu;
      s->base = s->point;              /* v0.6: timeline points start over above every old value */
      kg_log("reset S%u base %llu (cur %llu)", handles[i], (unsigned long long)s->base,
             (unsigned long long)*s->cpu);
   }
   LeaveCriticalSection(&f->lock);
   if (r)
      errno = -r;
   return r;
}

int
kgdrm_syncobj_query(int fd, uint32_t *handles, uint64_t *points, uint32_t count, uint32_t flags)
{
   kg_file *f = kg_get(fd);
   int r = 0;

   (void)flags;
   if (!f)
      return errno = EBADF, -EBADF;
   EnterCriticalSection(&f->lock);
   for (uint32_t i = 0; i < count; i++) {
      kg_sobj *s = kg_sobj_get(f, handles[i]);
      if (!s) { r = -EINVAL; break; }
      points[i] = *s->cpu > s->base ? *s->cpu - s->base : 0;   /* v0.6: relative to the base */
   }
   LeaveCriticalSection(&f->lock);
   kg_fence_reached();
   if (r)
      errno = -r;
   return r;
}

/* State of one wait element: 1 signaled, 0 pending (fence scheduled), -1 nothing scheduled yet.
 * Lock held.  v0.14: a pending element is also added to the waiter. */
static int
kg_wait_state(kg_file *f, uint32_t handle, uint64_t point, int timeline, unsigned flags, int *bad, kg_waiter *w)
{
   kg_sobj *s;
   int st;

   s = kg_sobj_get(f, handle);
   if (!s) {
      *bad = 1;
      st = 1;
   } else if (timeline && point) {
      /* A timeline point is waitable on the GPU even before its signal is submitted (monitored
       * fence), so WAIT_AVAILABLE is satisfied at once; otherwise wait for the value. */
      if (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE)
         st = 1;
      else
         st = (*s->cpu >= s->base + point) ? 1 : 0;
      if (!st)
         kg_waiter_add(w, s->h, s->base + point);
   } else {
      if (!s->has_fence)
         st = -1;
      else if (*s->cpu >= s->point)
         st = 1;
      else
         st = (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE) ? 1 : 0;
      if (!st)
         kg_waiter_add(w, s->h, s->point);
   }
   return st;
}

static int
kg_wait_inner(kg_file *f, uint32_t *handles, uint64_t *points, unsigned n, int64_t timeout_nsec,
              unsigned flags, uint32_t *first_signaled, int timeline);

/* v0.11: logged wrapper */
static int
kg_wait_common(int fd, uint32_t *handles, uint64_t *points, unsigned n, int64_t timeout_nsec,
               unsigned flags, uint32_t *first_signaled, int timeline)
{
   kg_file *f = kg_get(fd);
   char lb[512];
   int64_t t0;
   int r;

   if (!f || (!KG_LOGGING && !kgperf_on))
      return kg_wait_inner(f, handles, points, n, timeout_nsec, flags, first_signaled, timeline);
   if (!KG_LOGGING) {
      t0 = kgdrm_time_ns();
      r = kg_wait_inner(f, handles, points, n, timeout_nsec, flags, first_signaled, timeline);
      if (timeout_nsec > t0 && !kgperf_is_presenter())
         kgperf_event(KGP_WAIT, kgdrm_time_ns() - t0);
      return r;
   }
   lb[0] = 0;
   for (unsigned i = 0; i < n && strlen(lb) < sizeof(lb) - 48; i++)
      snprintf(lb + strlen(lb), sizeof(lb) - strlen(lb), " S%u:%llu", handles[i],
               points ? (unsigned long long)points[i] : 0ull);
   t0 = kgdrm_time_ns();
   r = kg_wait_inner(f, handles, points, n, timeout_nsec, flags, first_signaled, timeline);
   if (timeout_nsec > t0 && !kgperf_is_presenter())
      kgperf_event(KGP_WAIT, kgdrm_time_ns() - t0);
   kg_log("cpu-wait%s flags %x timeout %lld us ->%d after %lld us:%s", timeline ? "(tl)" : "", flags,
          timeout_nsec > t0 ? (long long)((timeout_nsec - t0) / 1000) : 0ll, r, (long long)((kgdrm_time_ns() - t0) / 1000), lb);
   return r;
}

static int
kg_wait_inner(kg_file *f, uint32_t *handles, uint64_t *points, unsigned n, int64_t timeout_nsec,
              unsigned flags, uint32_t *first_signaled, int timeline)
{
   const int all = (flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL) != 0;
   kg_waiter w;
   int r;

   if (!f)
      return errno = EBADF, -EBADF;
   kg_waiter_begin(&w, !all);
   for (;;) {
      unsigned done = 0, first = ~0u;
      int bad = 0, unsubmitted = 0;
      uint32_t seq;
      int64_t now;

      w.n = 0;
      EnterCriticalSection(&f->lock);
      seq = f->submit_seq;
      for (unsigned i = 0; i < n; i++) {
         int st = kg_wait_state(f, handles[i], points ? points[i] : 0, timeline, flags, &bad, &w);
         if (st == 1) {
            done++;
            if (first == ~0u)
               first = i;
         } else if (st < 0) {
            unsubmitted = 1;
         }
      }
      LeaveCriticalSection(&f->lock);
      if (bad) {
         r = EINVAL;
         break;
      }
      if (all ? done == n : done > 0) {
         if (first_signaled)
            *first_signaled = first == ~0u ? 0 : first;
         kg_fence_reached();
         r = 0;
         break;
      }
      if (unsubmitted && !(flags & DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT)) {
         r = EINVAL;
         break;
      }
      now = kgdrm_time_ns();
      if (now >= timeout_nsec) {
         r = ETIME;
         break;
      }
      if ((f->lost || now - w.t0 > KG_LOST_NS) && kg_is_lost(f)) {
         /* like panthor after a reset: the fences count as signalled, the group reports a fatal state */
         if (first_signaled)
            *first_signaled = 0;
         r = 0;
         break;
      }
      if (unsubmitted && (all || w.n == 0)) {
         /* wait for a fence to appear first (kg_submitted) */
         int64_t left = (timeout_nsec - now) / 1000000 + 1;
         EnterCriticalSection(&f->lock);
         if (f->submit_seq == seq)
            SleepConditionVariableCS(&f->submit_cv, &f->lock, left < KG_SLICE_MS ? (DWORD)left : KG_SLICE_MS);
         LeaveCriticalSection(&f->lock);
         w.timed_out = 0;
      } else if (unsubmitted || n > KG_WAIT_OBJS) {
         kg_nap(&w);                 /* a mix one event cannot express: look every 0.25 ms */
         w.timed_out = 0;
      } else {
         kg_wait_step(f, &w, timeout_nsec);
      }
   }
   kg_waiter_end(&w, r == 0);
   return r ? (errno = r, -r) : 0;
}

int
kgdrm_syncobj_wait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec,
                   unsigned flags, uint32_t *first_signaled)
{
   return kg_wait_common(fd, handles, NULL, num_handles, timeout_nsec, flags, first_signaled, 0);
}

int
kgdrm_syncobj_timeline_wait(int fd, uint32_t *handles, uint64_t *points, unsigned num_handles,
                            int64_t timeout_nsec, unsigned flags, uint32_t *first_signaled)
{
   return kg_wait_common(fd, handles, points, num_handles, timeout_nsec, flags, first_signaled, 1);
}

/* v0.6: wait on the CPU until syncobj `handle` (still the D3DKMT object `kh`) reaches the absolute fence
 * value `abs`.  Returns at once if the object is destroyed (and v0.14: when the GPU was lost). */
static void
kg_wait_abs(kg_file *f, uint32_t handle, D3DKMT_HANDLE kh, uint64_t abs)
{
   kg_waiter w;

   kg_waiter_begin(&w, 0);
   for (;;) {
      int done;
      EnterCriticalSection(&f->lock);
      kg_sobj *s = kg_sobj_get(f, handle);
      done = !s || s->h != kh || *s->cpu >= abs;
      LeaveCriticalSection(&f->lock);
      if (done || ((f->lost || kgdrm_time_ns() - w.t0 > KG_LOST_NS) && kg_is_lost(f)))
         break;
      w.n = 0;
      kg_waiter_add(&w, kh, abs);
      kg_wait_step(f, &w, INT64_MAX);
   }
   kg_waiter_end(&w, 1);
}

static int kg_gpu_signal(D3DKMT_HANDLE ctx, D3DKMT_HANDLE *h, uint64_t *v, UINT n);

/* Transfer: dst(dst_point) gets the payload of src(src_point).  The source fence value is fixed when
 * the call is made (like the fence pointer on Linux: Mesa resets the source right after).
 * v0.14: when dxgkrnl will signal the source on a context (kg_sobj.gctx), the destination's signal is queued
 * behind it on that context.  Otherwise a worker thread waits for the source and then signals the
 * destination, so the call itself never blocks. */
typedef struct {
   int fd;
   uint32_t dst, src;
   D3DKMT_HANDLE dst_kh, src_kh;
   uint64_t dst_value, src_abs;
} kg_xfer;

static DWORD WINAPI
kg_xfer_thread(LPVOID p)
{
   kg_xfer *x = p;
   kg_file *f = kg_get(x->fd);

   if (f) {
      kg_wait_abs(f, x->src, x->src_kh, x->src_abs);
      EnterCriticalSection(&f->lock);
      kg_sobj *d = kg_sobj_get(f, x->dst);
      if (d && d->h == x->dst_kh)
         kg_signal_cpu(f, d, x->dst_value);
      kg_log("transfer done S%u =%llu", x->dst, (unsigned long long)x->dst_value);
      LeaveCriticalSection(&f->lock);
   }
   free(x);
   return 0;
}

int
kgdrm_syncobj_transfer(int fd, uint32_t dst, uint64_t dst_point, uint32_t src, uint64_t src_point,
                       uint32_t flags)
{
   kg_file *f = kg_get(fd);
   kg_sobj *d, *s;
   kg_xfer *x;

   (void)flags;
   if (!f)
      return errno = EBADF, -EBADF;
   x = calloc(1, sizeof(*x));
   if (!x)
      return errno = ENOMEM, -ENOMEM;
   EnterCriticalSection(&f->lock);
   d = kg_sobj_get(f, dst);
   s = kg_sobj_get(f, src);
   if (!d || !s) {
      LeaveCriticalSection(&f->lock);
      free(x);
      return errno = EINVAL, -EINVAL;
   }
   if (src_point == 0 && !s->has_fence) {
      /* nothing to wait for: the binary source is reset - dst becomes "no fence" (binary) */
      if (dst_point == 0)
         d->has_fence = 0;
      LeaveCriticalSection(&f->lock);
      free(x);
      return 0;
   }
   uint64_t src_abs = src_point ? s->base + src_point : s->point;   /* point 0 = the current fence */
   if (*s->cpu < src_abs && s->gctx && s->gval >= src_abs) {
      D3DKMT_HANDLE ctx = s->gctx, dh = d->h;
      uint64_t v = dst_point ? kg_sobj_tl_signal(d, dst_point) : kg_sobj_next(d);

      kg_log("transfer S%u:%llu (=%llu) <- S%u:%llu (=%llu, cur %llu) gpu", dst, (unsigned long long)dst_point,
             (unsigned long long)v, src, (unsigned long long)src_point, (unsigned long long)src_abs,
             (unsigned long long)*s->cpu);
      if (kg_gpu_signal(ctx, &dh, &v, 1)) {
         d->gctx = ctx;
         d->gval = v;
         kg_submitted(f);
         LeaveCriticalSection(&f->lock);
         free(x);
         return 0;
      }
      /* refused: the worker below signals value v from the CPU */
      x->dst_value = v;
   }
   x->fd = fd;
   x->dst = dst;
   x->src = src;
   x->dst_kh = d->h;
   x->src_kh = s->h;
   x->src_abs = src_abs;
   if (!x->dst_value)
      x->dst_value = dst_point ? kg_sobj_tl_signal(d, dst_point) : kg_sobj_next(d);
   kg_submitted(f);
   kg_log("transfer S%u:%llu (=%llu) <- S%u:%llu (=%llu, cur %llu)%s", dst, (unsigned long long)dst_point,
          (unsigned long long)x->dst_value, src, (unsigned long long)src_point, (unsigned long long)x->src_abs,
          (unsigned long long)*s->cpu, *s->cpu >= x->src_abs ? " inline" : " thread");
   /* already signaled: do it inline */
   if (*s->cpu >= x->src_abs) {
      kg_signal_cpu(f, d, x->dst_value);
      LeaveCriticalSection(&f->lock);
      free(x);
      return 0;
   }
   LeaveCriticalSection(&f->lock);
   HANDLE t = CreateThread(NULL, 64 * 1024, kg_xfer_thread, x, 0, NULL);
   if (!t) {
      free(x);
      return errno = ENOMEM, -ENOMEM;
   }
   CloseHandle(t);
   return 0;
}

/* Collect GPU wait/signal values for panthor sync ops (lock held).  Signals of binary objects get a
 * fresh point.  Returns 0 or -errno. */
/* v0.5: one entry per D3DKMT sync object (dxgkrnl refuses a handle passed twice); highest value kept */
static void
kg_sync_add(D3DKMT_HANDLE *h, uint64_t *v, UINT *n, D3DKMT_HANDLE nh, uint64_t nv, uint32_t *ids, uint32_t id)
{
   for (UINT i = 0; i < *n; i++) {
      if (h[i] == nh) {
         if (nv > v[i])
            v[i] = nv;
         return;
      }
   }
   h[*n] = nh;
   v[*n] = nv;
   if (ids)
      ids[*n] = id;   /* v0.11: syncobj handle, for the CPU wait */
   (*n)++;
}

static int
kg_sync_has(const D3DKMT_HANDLE *h, UINT n, D3DKMT_HANDLE nh)
{
   for (UINT i = 0; i < n; i++)
      if (h[i] == nh)
         return 1;
   return 0;
}

static int
kg_collect_syncs(kg_file *f, const struct drm_panthor_obj_array *arr, D3DKMT_HANDLE *wh, uint64_t *wv,
                 UINT *nw, D3DKMT_HANDLE *sh, uint64_t *sv, UINT *ns, UINT max, uint32_t *wid, uint32_t *sid,
                 char *lb, size_t lbsz)
{
   const uint8_t *p = (const uint8_t *)(uintptr_t)arr->array;

   *nw = *ns = 0;
   if (arr->count && arr->stride < sizeof(struct drm_panthor_sync_op))
      return -EINVAL;
   for (uint32_t i = 0; i < arr->count; i++) {
      const struct drm_panthor_sync_op *op = (const void *)(p + (size_t)i * arr->stride);
      int timeline = (op->flags & DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_MASK) ==
                     DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ;
      kg_sobj *s = kg_sobj_get(f, op->handle);

      if (!s)
         return -EINVAL;
      if (op->flags & DRM_PANTHOR_SYNC_OP_SIGNAL) {
         uint64_t sval;
         if (*ns >= max)
            return -E2BIG;
         if (timeline && op->timeline_value)
            sval = kg_sobj_tl_signal(s, op->timeline_value);   /* v0.6: base + point */
         else
            sval = kg_sobj_next(s);
         kg_sync_add(sh, sv, ns, s->h, sval, sid, op->handle);
         if (lb)
            snprintf(lb + strlen(lb), lbsz - strlen(lb), " S%u%s%llu=%llu(cur %llu)", op->handle,
                     timeline ? ":" : "#", (unsigned long long)op->timeline_value, (unsigned long long)sval,
                     (unsigned long long)*s->cpu);
      } else {
         uint64_t wval;
         if (*nw >= max)
            return -E2BIG;
         if (timeline && op->timeline_value) {
            wval = s->base + op->timeline_value;                /* v0.6 */
         } else {
            if (!s->has_fence) {
               fprintf(stderr, "kgdrm: submit wait on binary syncobj %u without a fence\n", op->handle);
               fflush(stderr);
               return -EINVAL;   /* panthor: waiting on a binary syncobj without a fence */
            }
            wval = s->point;
         }
         kg_sync_add(wh, wv, nw, s->h, wval, wid, op->handle);
         if (lb)
            snprintf(lb + strlen(lb), lbsz - strlen(lb), " W%u%s%llu=%llu(cur %llu)", op->handle,
                     timeline ? ":" : "#", (unsigned long long)op->timeline_value, (unsigned long long)wval,
                     (unsigned long long)*s->cpu);
      }
   }
   return 0;
}

static int
kg_gpu_wait(D3DKMT_HANDLE ctx, D3DKMT_HANDLE *h, uint64_t *v, UINT n)
{
   D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMGPU w;

   if (!n)
      return 1;
   memset(&w, 0, sizeof(w));
   w.hContext = ctx;
   w.ObjectCount = n;
   w.ObjectHandleArray = h;
   w.MonitoredFenceValueArray = v;
   if (!kg_ok(K.WaitGpu(&w))) {
      fprintf(stderr, "kgdrm:   wait list (ctx 0x%x, %u objects):", (unsigned)ctx, n);
      for (UINT i = 0; i < n; i++)
         fprintf(stderr, " 0x%x=%llu", (unsigned)h[i], (unsigned long long)v[i]);
      fprintf(stderr, "\n");
      fflush(stderr);
      return 0;
   }
   return 1;
}

static int
kg_gpu_signal(D3DKMT_HANDLE ctx, D3DKMT_HANDLE *h, uint64_t *v, UINT n)
{
   D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU s;

   if (!n)
      return 1;
   memset(&s, 0, sizeof(s));
   s.hContext = ctx;
   s.ObjectCount = n;
   s.ObjectHandleArray = h;
   s.MonitoredFenceValueArray = v;
   if (!kg_ok(K.SignalGpu(&s))) {
      fprintf(stderr, "kgdrm:   signal list (ctx 0x%x, %u objects):", (unsigned)ctx, n);
      for (UINT i = 0; i < n; i++)
         fprintf(stderr, " 0x%x=%llu", (unsigned)h[i], (unsigned long long)v[i]);
      fprintf(stderr, "\n");
      fflush(stderr);
      return 0;
   }
   return 1;
}

/* ------------------------------------------------------------------ BOs */
static void
kg_free_alloc(kg_file *f, D3DKMT_HANDLE h)
{
   D3DKMT_DESTROYALLOCATION2 d;

   memset(&d, 0, sizeof(d));
   d.hDevice = f->hDevice;
   d.phAllocationList = &h;
   d.AllocationCount = 1;
   K.DestroyAlloc2(&d);
}

/* mm_lock and lock held (lock is given back while Windows works) */
static int
kg_bo_create(kg_file *f, struct drm_panthor_bo_create *a)
{
   D3DKMT_CREATEALLOCATION c;
   D3DDDI_ALLOCATIONINFO2 ai;
   KGAL_PRIV pd;
   uint32_t h;
   kg_bo *b;

   if (a->size == 0)
      return -EINVAL;
   memset(&pd, 0, sizeof(pd));
   pd.Magic = KGAL_MAGIC;
   pd.Flags = (a->flags & DRM_PANTHOR_BO_NO_MMAP) ? 0 : KGAL_F_CPU_VISIBLE;
   pd.Size = (a->size + 0xFFFF) & ~0xFFFFull;          /* 64 KB: the VA-update granularity */
   memset(&ai, 0, sizeof(ai));
   ai.pPrivateDriverData = &pd;
   ai.PrivateDriverDataSize = sizeof(pd);
   memset(&c, 0, sizeof(c));
   c.hDevice = f->hDevice;
   c.NumAllocations = 1;
   c.pAllocationInfo2 = &ai;
   /* v0.14: other threads may submit while Windows allocates, clears and maps the pages (mm_lock is held) */
   int64_t t0 = kgdrm_time_ns();
   LeaveCriticalSection(&f->lock);
   int ok = kg_ok(K.CreateAlloc2(&c));
   if (ok) {
      D3DDDI_MAKERESIDENT r;
      memset(&r, 0, sizeof(r));
      r.hPagingQueue = f->hPq;
      r.NumAllocations = 1;
      r.AllocationList = &ai.hAllocation;
      ok = kg_ok(K.MakeRes(&r));
      /* Residency is asynchronous: wait for the paging fence before anything can use the BO. */
      if (ok && f->pq_fence)
         kg_wait_value(f, f->hPqSync, f->pq_fence, r.PagingFenceValue, INT64_C(5000000000));
      if (!ok)
         kg_free_alloc(f, ai.hAllocation);
   }
   EnterCriticalSection(&f->lock);
   if (!ok)
      return -ENOMEM;
   h = kg_new_bo(f);
   if (!h) {
      kg_free_alloc(f, ai.hAllocation);
      return -ENOMEM;
   }
   kgperf_event(KGP_BO, kgdrm_time_ns() - t0);
   b = &f->bos[h - 1];
   b->h = ai.hAllocation;
   b->size = pd.Size;
   b->flags = a->flags;
   a->handle = h;
   a->size = pd.Size;                         /* v0.4: in/out like panthor (rounded size) */
   return 0;
}

static int
kg_bo_destroy_locked(kg_file *f, uint32_t handle)
{
   kg_bo *b = kg_bo_get(f, handle);
   D3DKMT_HANDLE h;
   void *map;

   if (!b)
      return -EINVAL;
   h = b->h;
   map = b->map;
   b->map = NULL;
   b->used = 0;
   LeaveCriticalSection(&f->lock);
   if (map) {
      D3DKMT_UNLOCK2 u = { .hDevice = f->hDevice, .hAllocation = h };
      K.Unlock2(&u);
   }
   kg_free_alloc(f, h);
   EnterCriticalSection(&f->lock);
   return 0;
}

int
kgdrm_gem_close(int fd, uint32_t handle)
{
   kg_file *f = kg_get(fd);
   int r;

   if (!f)
      return kg_fail(EBADF);
   EnterCriticalSection(&f->mm_lock);
   EnterCriticalSection(&f->lock);
   r = kg_bo_destroy_locked(f, handle);
   LeaveCriticalSection(&f->lock);
   LeaveCriticalSection(&f->mm_lock);
   return r ? kg_fail(-r) : 0;
}

#define KG_MMAP_TAG          0x4B47000000000000ull
#define KG_FLUSH_ID_OFFSET   DRM_PANTHOR_USER_FLUSH_ID_MMIO_OFFSET

static uint32_t g_flush_id_page[1024] __attribute__((aligned(4096)));   /* reads as flush id 0 */

void *
kgdrm_mmap(void *addr, size_t length, int prot, int flags, int fd, int64_t offset)
{
   kg_file *f = kg_get(fd);
   kg_bo *b;
   void *p = NULL;

   (void)prot;
   if (!f) {
      errno = EBADF;
      return (void *)-1;
   }
   if ((uint64_t)offset == KG_FLUSH_ID_OFFSET)
      return g_flush_id_page;
   if (addr && (flags & 0x10 /* MAP_FIXED */)) {
      errno = ENOTSUP;                       /* placed mappings are not possible over Lock2 */
      return (void *)-1;
   }
   if (((uint64_t)offset & 0xFFFF000000000000ull) != KG_MMAP_TAG) {
      errno = EINVAL;
      return (void *)-1;
   }
   EnterCriticalSection(&f->mm_lock);          /* v0.14: b stays valid, only memory operations touch it */
   EnterCriticalSection(&f->lock);
   b = kg_bo_get(f, (uint32_t)((uint64_t)offset >> 16));
   LeaveCriticalSection(&f->lock);
   if (b && length <= b->size) {
      if (!b->map) {
         D3DKMT_LOCK2 l;
         memset(&l, 0, sizeof(l));
         l.hDevice = f->hDevice;
         l.hAllocation = b->h;
         if (kg_ok(K.Lock2(&l)))
            b->map = l.pData;
      }
      if (b->map) {
         b->maprefs++;
         p = b->map;
      }
   }
   LeaveCriticalSection(&f->mm_lock);
   if (!p) {
      errno = b ? ENOMEM : EINVAL;
      return (void *)-1;
   }
   return p;
}

int
kgdrm_munmap(void *addr, size_t length)
{
   (void)length;
   if (addr == (void *)g_flush_id_page)
      return 0;
   /* v0.14: g_fd_lock is not held while waiting for a file's locks (every call of every thread needs it) */
   for (int i = 0; i < KG_MAX_FDS; i++) {
      int hit = 0;
      EnterCriticalSection(&g_fd_lock);
      kg_file *f = g_fds[i].f;
      if (f)
         InterlockedIncrement(&f->refs);
      LeaveCriticalSection(&g_fd_lock);
      if (!f)
         continue;
      EnterCriticalSection(&f->mm_lock);
      for (uint32_t j = 0; j < f->nbos && !hit; j++) {
         kg_bo *b = &f->bos[j];
         if (b->used && b->map == addr) {
            if (--b->maprefs <= 0) {
               D3DKMT_UNLOCK2 u = { .hDevice = f->hDevice, .hAllocation = b->h };
               K.Unlock2(&u);
               b->map = NULL;
               b->maprefs = 0;
            }
            hit = 1;
         }
      }
      LeaveCriticalSection(&f->mm_lock);
      if (InterlockedDecrement(&f->refs) == 0)
         kg_file_free(f);
      if (hit)
         return 0;
   }
   return kg_fail(EINVAL);
}

/* ------------------------------------------------------------------ VMs */
static int
kg_ctx_create(kg_file *f, uint32_t cs, uint32_t key, D3DKMT_HANDLE *out)
{
   D3DKMT_CREATECONTEXTVIRTUAL c;
   KGCX_PRIV x = { KGCX_MAGIC, cs, key, 0 };

   memset(&c, 0, sizeof(c));
   c.hDevice = f->hDevice;
   c.NodeOrdinal = 0;
   c.EngineAffinity = 1;
   c.pPrivateDriverData = &x;
   c.PrivateDriverDataSize = sizeof(x);
   c.ClientHint = D3DKMT_CLIENTHINT_UNKNOWN;
   if (!kg_ok(K.CreateCtxV(&c)))
      return 0;
   *out = c.hContext;
   return 1;
}

static void
kg_ctx_destroy(D3DKMT_HANDLE h)
{
   if (h) {
      D3DKMT_DESTROYCONTEXT d = { .hContext = h };
      K.DestroyCtx(&d);
   }
}

static int
kg_vm_create(kg_file *f, struct drm_panthor_vm_create *a)
{
   uint32_t id;
   kg_vm *v;

   for (id = 0; id < KG_MAX(vms) && f->vms[id].used; id++)
      ;
   if (id == KG_MAX(vms))
      return -ENOSPC;
   v = &f->vms[id];
   memset(v, 0, sizeof(*v));
   if (!kg_ctx_create(f, 0, 0xB1D00000u | id, &v->bindctx))
      return -ENOMEM;
   if (kg_sobj_create_locked(f, 0, &v->fence)) {
      kg_ctx_destroy(v->bindctx);
      return -ENOMEM;
   }
   v->kva_size = 1ull << 32;                  /* tiler heaps: 4 GB of driver-chosen VA */
   if (!kg_reserve(f, 0, v->kva_size, 1ull << 32, &v->kva_base)) {
      kg_sobj *s = kg_sobj_get(f, v->fence);
      D3DKMT_DESTROYSYNCHRONIZATIONOBJECT d = { .hSyncObject = s->h };
      K.DestroySync(&d);
      s->used = 0;
      kg_ctx_destroy(v->bindctx);
      return -ENOMEM;
   }
   v->kva_next = v->kva_base;
   v->used = 1;
   a->id = id + 1;
   return 0;
}

static kg_vm *
kg_vm_get(kg_file *f, uint32_t id)
{
   return (id && id <= KG_MAX(vms) && f->vms[id - 1].used) ? &f->vms[id - 1] : NULL;
}

/* One VA update batch on the VM's bind context, waiting for completion on the CPU.
 * v0.14: mm_lock and lock are held; lock is given back during the update and the wait. */
static int
kg_va_update(kg_file *f, kg_vm *v, D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION *ops, UINT n)
{
   D3DKMT_UPDATEGPUVIRTUALADDRESS u;
   kg_sobj *s = kg_sobj_get(f, v->fence);
   uint64_t want;

   if (!n)
      return 0;
   memset(&u, 0, sizeof(u));
   u.hDevice = f->hDevice;
   u.hContext = v->bindctx;
   u.hFenceObject = s->h;
   u.NumOperations = n;
   u.Operations = ops;
   u.FenceValue = v->fence_val;           /* already reached: no wait; signalled to +1 when done */
   D3DKMT_HANDLE sh = s->h;               /* s itself may move while the lock is free */
   const volatile uint64_t *cpu = s->cpu;
   int64_t t0 = kgdrm_time_ns();
   int r = 0;
   LeaveCriticalSection(&f->lock);
   if (!kg_ok(K.UpdateVa(&u))) {
      r = -EINVAL;
   } else {
      want = ++v->fence_val;              /* only touched with mm_lock held */
      if (!kg_wait_value(f, sh, cpu, want, INT64_C(10000000000)))
         r = -ETIMEDOUT;
   }
   EnterCriticalSection(&f->lock);
   kgperf_event(KGP_BIND, kgdrm_time_ns() - t0);
   return r;
}

static volatile int g_no_prot;            /* v0.15: DriverProtection was refused once */

static int
kg_bind_ops(kg_file *f, kg_vm *v, const struct drm_panthor_vm_bind_op *op)
{
   D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION u;
   uint32_t type = op->flags & DRM_PANTHOR_VM_BIND_OP_TYPE_MASK;

   memset(&u, 0, sizeof(u));
   if (type == DRM_PANTHOR_VM_BIND_OP_TYPE_MAP) {
      kg_bo *b = kg_bo_get(f, op->bo_handle);
      if (!b || op->bo_offset + op->size > b->size || (op->va & 0xFFF) || (op->size & 0xFFF)) {
         fprintf(stderr, "kgdrm: VM_BIND map refused: bo %u (%s, size 0x%llx) offset 0x%llx size 0x%llx va 0x%llx flags 0x%x\n",
                 op->bo_handle, b ? "ok" : "unknown", b ? (unsigned long long)b->size : 0ull,
                 (unsigned long long)op->bo_offset, (unsigned long long)op->size,
                 (unsigned long long)op->va, op->flags);
         fflush(stderr);
         return -EINVAL;
      }
      u.OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP_PROTECT;
      u.MapProtect.BaseAddress = op->va;
      u.MapProtect.SizeInBytes = op->size;
      u.MapProtect.hAllocation = b->h;
      u.MapProtect.AllocationOffsetInBytes = op->bo_offset;
      u.MapProtect.AllocationSizeInBytes = op->size;
      u.MapProtect.Protection.Write = (op->flags & DRM_PANTHOR_VM_BIND_OP_MAP_READONLY) ? 0 : 1;
      u.MapProtect.Protection.Execute = (op->flags & DRM_PANTHOR_VM_BIND_OP_MAP_NOEXEC) ? 0 : 1;
      if ((op->flags & DRM_PANTHOR_VM_BIND_OP_MAP_UNCACHED) && f->drv_version >= KG_DRV_CACHE && !g_no_prot) {
         int r;

         u.MapProtect.DriverProtection = KG_PROT_UNCACHED;
         r = kg_va_update(f, v, &u, 1);
         if (r != -EINVAL)
            return r;
         g_no_prot = 1;                   /* refused: such memory is then cached, visible to the CPU after each stream */
         fprintf(stderr, "kgdrm: Windows refused an uncached mapping, mapped cached instead\n");
         fflush(stderr);
         u.MapProtect.DriverProtection = 0;
      }
      return kg_va_update(f, v, &u, 1);
   }
   if (type == DRM_PANTHOR_VM_BIND_OP_TYPE_UNMAP) {
      u.OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_UNMAP;
      u.Unmap.BaseAddress = op->va;
      u.Unmap.SizeInBytes = op->size;
      u.Unmap.Protection.NoAccess = 1;
      return kg_va_update(f, v, &u, 1);
   }
   if (type == DRM_PANTHOR_VM_BIND_OP_TYPE_SYNC_ONLY)
      return 0;
   fprintf(stderr, "kgdrm: VM_BIND op type 0x%x not supported (flags 0x%x)\n", type, op->flags);
   fflush(stderr);
   return -EINVAL;
}

/* Asynchronous VM_BIND: input syncs are waited for on a worker thread, then the update is applied
 * and the output syncs are signalled from the CPU (a GPU wait would not order the paging update). */
typedef struct {
   int fd;
   uint32_t vm_id;
   uint32_t nops;
   struct drm_panthor_vm_bind_op *ops;
   struct drm_panthor_sync_op *syncs;   /* all ops' syncs, flattened */
   uint32_t *nsync;                     /* per op */
   D3DKMT_HANDLE *kh;                   /* v0.6: D3DKMT object of each sync (slot reuse check) */
} kg_async_bind;

static DWORD WINAPI
kg_async_bind_thread(LPVOID p)
{
   kg_async_bind *ab = p;
   kg_file *f = kg_get(ab->fd);
   uint32_t k = 0;

   for (uint32_t i = 0; f && i < ab->nops; i++) {
      struct drm_panthor_sync_op *s = ab->syncs + k;
      uint32_t ns = ab->nsync[i];

      for (uint32_t j = 0; j < ns; j++) {
         if (s[j].flags & DRM_PANTHOR_SYNC_OP_SIGNAL)
            continue;
         kg_wait_abs(f, s[j].handle, ab->kh[k + j], s[j].timeline_value);   /* v0.6: absolute */
      }
      EnterCriticalSection(&f->mm_lock);
      EnterCriticalSection(&f->lock);
      kg_vm *v = kg_vm_get(f, ab->vm_id);
      if (v)
         kg_bind_ops(f, v, &ab->ops[i]);
      for (uint32_t j = 0; j < ns; j++) {
         if (!(s[j].flags & DRM_PANTHOR_SYNC_OP_SIGNAL))
            continue;
         kg_sobj *so = kg_sobj_get(f, s[j].handle);
         if (!so || so->h != ab->kh[k + j])
            continue;
         /* the point was assigned at submission time (stored in timeline_value) */
         kg_signal_cpu(f, so, s[j].timeline_value);
      }
      LeaveCriticalSection(&f->lock);
      LeaveCriticalSection(&f->mm_lock);
      k += ns;
   }
   free(ab->ops);
   free(ab->syncs);
   free(ab->nsync);
   free(ab->kh);
   free(ab);
   return 0;
}

static int
kg_vm_bind(kg_file *f, struct drm_panthor_vm_bind *a)
{
   kg_vm *v = kg_vm_get(f, a->vm_id);
   const uint8_t *p = (const uint8_t *)(uintptr_t)a->ops.array;
   int r = 0;

   if (!v || (a->ops.count && a->ops.stride < sizeof(struct drm_panthor_vm_bind_op))) {
      fprintf(stderr, "kgdrm: VM_BIND refused: vm %u %s, stride %u\n", a->vm_id, v ? "ok" : "unknown",
              a->ops.stride);
      fflush(stderr);
      return -EINVAL;
   }
   if (!(a->flags & DRM_PANTHOR_VM_BIND_ASYNC)) {
      for (uint32_t i = 0; i < a->ops.count && !r; i++) {
         const struct drm_panthor_vm_bind_op *op = (const void *)(p + (size_t)i * a->ops.stride);
         if (op->syncs.count) {
            fprintf(stderr, "kgdrm: VM_BIND refused: syncs without ASYNC\n");
            fflush(stderr);
            return -EINVAL;               /* panthor: syncs only with ASYNC */
         }
         r = kg_bind_ops(f, v, op);
      }
      return r;
   }

   kg_async_bind *ab = calloc(1, sizeof(*ab));
   uint32_t total = 0;
   if (!ab)
      return -ENOMEM;
   for (uint32_t i = 0; i < a->ops.count; i++)
      total += ((const struct drm_panthor_vm_bind_op *)(p + (size_t)i * a->ops.stride))->syncs.count;
   ab->fd = 0;
   ab->vm_id = a->vm_id;
   ab->nops = a->ops.count;
   ab->ops = calloc(a->ops.count ? a->ops.count : 1, sizeof(*ab->ops));
   ab->syncs = calloc(total ? total : 1, sizeof(*ab->syncs));
   ab->nsync = calloc(a->ops.count ? a->ops.count : 1, sizeof(*ab->nsync));
   ab->kh = calloc(total ? total : 1, sizeof(*ab->kh));
   if (!ab->ops || !ab->syncs || !ab->nsync || !ab->kh) {
      free(ab->ops); free(ab->syncs); free(ab->nsync); free(ab->kh); free(ab);
      return -ENOMEM;
   }
   uint32_t k = 0;
   for (uint32_t i = 0; i < a->ops.count; i++) {
      const struct drm_panthor_vm_bind_op *op = (const void *)(p + (size_t)i * a->ops.stride);
      const uint8_t *sp = (const uint8_t *)(uintptr_t)op->syncs.array;

      ab->ops[i] = *op;
      ab->nsync[i] = op->syncs.count;
      if (op->syncs.count && op->syncs.stride < sizeof(struct drm_panthor_sync_op))
         r = -EINVAL;
      for (uint32_t j = 0; j < op->syncs.count && !r; j++) {
         struct drm_panthor_sync_op so = *(const struct drm_panthor_sync_op *)(sp + (size_t)j * op->syncs.stride);
         kg_sobj *s = kg_sobj_get(f, so.handle);
         if (!s) {
            r = -EINVAL;
            break;
         }
         /* v0.6: timeline_value is replaced by the ABSOLUTE fence value, fixed now (signal and wait);
          * the worker uses it as is.  The D3DKMT handle is kept in ab->kh[] so that a syncobj slot
          * recycled meanwhile is not touched. */
         int tl = (so.flags & DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_MASK) ==
                  DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ && so.timeline_value;
         if (so.flags & DRM_PANTHOR_SYNC_OP_SIGNAL) {
            so.timeline_value = tl ? kg_sobj_tl_signal(s, so.timeline_value) : kg_sobj_next(s);
         } else if (tl) {
            so.timeline_value = s->base + so.timeline_value;
         } else if (!s->has_fence) {
            fprintf(stderr, "kgdrm: VM_BIND refused: wait on binary syncobj %u without a fence\n", so.handle);
            fflush(stderr);
            r = -EINVAL;
            break;
         } else {
            so.timeline_value = s->point;
         }
         ab->kh[k] = s->h;
         ab->syncs[k++] = so;
      }
   }
   if (r) {
      free(ab->ops); free(ab->syncs); free(ab->nsync); free(ab->kh); free(ab);
      return r;
   }
   /* the fd is needed by the worker; any fd of this file works */
   EnterCriticalSection(&g_fd_lock);
   for (int i = 0; i < KG_MAX_FDS; i++)
      if (g_fds[i].f == f) {
         ab->fd = KGDRM_FD_BASE + i;
         break;
      }
   LeaveCriticalSection(&g_fd_lock);
   kg_submitted(f);
   HANDLE t = CreateThread(NULL, 64 * 1024, kg_async_bind_thread, ab, 0, NULL);
   if (!t) {
      free(ab->ops); free(ab->syncs); free(ab->nsync); free(ab->kh); free(ab);
      return -ENOMEM;
   }
   CloseHandle(t);
   return 0;
}

static int
kg_vm_destroy(kg_file *f, uint32_t id)
{
   kg_vm *v = kg_vm_get(f, id);

   if (!v)
      return -EINVAL;
   kg_ctx_destroy(v->bindctx);
   if (v->kva_base) {
      D3DKMT_FREEGPUVIRTUALADDRESS fr = { .hAdapter = f->hAdapter, .BaseAddress = v->kva_base,
                                          .Size = v->kva_size };
      K.FreeVa(&fr);
   }
   kg_sobj *s = kg_sobj_get(f, v->fence);
   if (s) {
      D3DKMT_DESTROYSYNCHRONIZATIONOBJECT d = { .hSyncObject = s->h };
      K.DestroySync(&d);
      s->used = 0;
   }
   v->used = 0;
   return 0;
}

/* ------------------------------------------------------------------ groups */
static int
kg_group_create(kg_file *f, struct drm_panthor_group_create *a)
{
   uint32_t id;
   kg_group *g;

   if (!kg_vm_get(f, a->vm_id) || a->queues.count == 0 || a->queues.count > 3)
      return -EINVAL;
   for (id = 0; id < KG_MAX(groups) && f->groups[id].used; id++)
      ;
   if (id == KG_MAX(groups))
      return -ENOSPC;
   g = &f->groups[id];
   memset(g, 0, sizeof(*g));
   g->key = ++f->group_key_next;
   g->vm_id = a->vm_id;
   g->nq = a->queues.count;
   for (uint32_t q = 0; q < g->nq; q++) {
      if (!kg_ctx_create(f, q, g->key, &g->ctx[q])) {
         for (uint32_t r = 0; r < q; r++)
            kg_ctx_destroy(g->ctx[r]);
         return -ENOMEM;
      }
   }
   /* v0.13: one more context for multi-stream packets (KlimtGpu 0.7.8+); without it the per-queue path */
   if (g_opt.multi && f->drv_version >= KG_DRV_MULTI && !kg_ctx_create(f, KGCX_CS_MULTI, g->key, &g->mctx))
      g->mctx = 0;
   g->used = 1;
   a->group_handle = id + 1;
   kg_log("group g%u key %u vm %u queues %u ctx %x %x %x multi %x (driver 0x%x)", id + 1, g->key, g->vm_id, g->nq,
          (unsigned)g->ctx[0], (unsigned)g->ctx[1], (unsigned)g->ctx[2], (unsigned)g->mctx, f->drv_version);
   return 0;
}

static kg_group *
kg_group_get(kg_file *f, uint32_t h)
{
   return (h && h <= KG_MAX(groups) && f->groups[h - 1].used) ? &f->groups[h - 1] : NULL;
}

static int
kg_group_destroy(kg_file *f, uint32_t h)
{
   kg_group *g = kg_group_get(f, h);

   if (!g)
      return -EINVAL;
   /* v0.14: nothing more can be queued behind signals of these contexts */
   for (uint32_t i = 0; i < f->nsobjs; i++) {
      D3DKMT_HANDLE c = f->sobjs[i].gctx;
      if (c && (c == g->mctx || c == g->ctx[0] || c == g->ctx[1] || c == g->ctx[2]))
         f->sobjs[i].gctx = 0;
   }
   for (uint32_t q = 0; q < g->nq; q++)
      kg_ctx_destroy(g->ctx[q]);
   if (g->mctx)
      kg_ctx_destroy(g->mctx);
   g->used = 0;
   return 0;
}

#define KG_MAX_SYNCS 64

/* v0.11: before a queue's stream goes to dxgkrnl, wait on the CPU (f->lock released) until every wait
 * fence of it has been reached.  With only dxgkrnl GPU waits (v0.10), vkcube hung: the VT stream of a frame
 * was held back by its dxgkrnl wait while the FRAG stream of the same frame - which waits for VT inside
 * the GPU (SYNC_WAIT on the VT progress seqno) - had already reached the hardware; the KlimtGpu node
 * retires fences in submission order, so the blocked FRAG kept everything behind it from completing.
 * Waiting here keeps every stream behind the things it depends on.  After cpuwait_ms the GPU wait
 * is used anyway (logged).  The GPU wait is still queued after this (a no-op once the values are reached). */
static void
kg_cpu_wait_submit(kg_file *f, uint32_t q, const uint32_t *id, const D3DKMT_HANDLE *kh, const uint64_t *v,
                   UINT n)
{
   int64_t t0 = kgdrm_time_ns(), lim = t0 + (int64_t)g_opt.cpuwait_ms * 1000000;
   int pending;
   kg_waiter w;

   kg_waiter_begin(&w, 0);
   LeaveCriticalSection(&f->lock);
   for (;;) {
      pending = 0;
      w.n = 0;
      EnterCriticalSection(&f->lock);
      for (UINT i = 0; i < n; i++) {
         kg_sobj *s = kg_sobj_get(f, id[i]);
         if (s && s->h == kh[i] && *s->cpu < v[i]) {
            pending++;
            kg_waiter_add(&w, kh[i], v[i]);
         }
      }
      LeaveCriticalSection(&f->lock);
      if (!pending || kgdrm_time_ns() >= lim)
         break;
      kg_wait_step(f, &w, lim);
   }
   kg_waiter_end(&w, !pending);
   EnterCriticalSection(&f->lock);
   if (kgperf_on)
      kgperf_event(KGP_SUBMITWAIT, kgdrm_time_ns() - t0);
   int64_t us = (kgdrm_time_ns() - t0) / 1000;
   if (pending) {
      kg_log("  CPUWAIT TIMEOUT q%u after %lld us, %d of %u not reached - GPU wait used", q, (long long)us,
             pending, n);
      for (UINT i = 0; i < n; i++) {
         kg_sobj *s = kg_sobj_get(f, id[i]);
         kg_log("    W%u kh %x want %llu cur %llu", id[i], (unsigned)kh[i], (unsigned long long)v[i],
                s ? (unsigned long long)*s->cpu : 0ull);
      }
   } else if (us >= 1000) {
      kg_log("  cpuwait q%u %lld us", q, (long long)us);
   }
}

/* v0.13: the whole GROUP_SUBMIT as one dxgkrnl packet on the group's multi-stream context.  Returns 1 when
 * done (*ret = 0 or -errno), 0 when the caller must use the per-queue path (nothing was submitted). */
static int
kg_group_submit_multi(kg_file *f, kg_group *g, struct drm_panthor_group_submit *a, int *ret)
{
   const uint8_t *p = (const uint8_t *)(uintptr_t)a->queue_submits.array;
   D3DKMT_HANDLE wh[KG_MAX_SYNCS], sh[KG_MAX_SYNCS], th[KG_MAX_SYNCS], tsh[KG_MAX_SYNCS];
   uint64_t wv[KG_MAX_SYNCS], sv[KG_MAX_SYNCS], tv[KG_MAX_SYNCS], tsv[KG_MAX_SYNCS];
   uint32_t wid[KG_MAX_SYNCS], tid[KG_MAX_SYNCS], sid[KG_MAX_SYNCS], tsid[KG_MAX_SYNCS];
   UINT nw = 0, ns = 0, ntw, nts;
   KGMS_PRIV ms;
   char lb[1024];
   int first = 1;

   /* validate everything first: a refusal must leave no half-submitted group */
   for (uint32_t i = 0; i < a->queue_submits.count; i++) {
      const struct drm_panthor_queue_submit *qs = (const void *)(p + (size_t)i * a->queue_submits.stride);
      if (qs->queue_index >= g->nq || (qs->stream_size & 7))
         return *ret = -EINVAL, 1;
   }
   lb[0] = 0;
   for (uint32_t i = 0; i < a->queue_submits.count; i++) {
      const struct drm_panthor_queue_submit *qs = (const void *)(p + (size_t)i * a->queue_submits.stride);
      int r = kg_collect_syncs(f, &qs->syncs, th, tv, &ntw, tsh, tsv, &nts, KG_MAX_SYNCS, tid, tsid,
                               KG_LOGGING ? lb : NULL, sizeof(lb));
      if (r)
         return *ret = r, 1;
      for (UINT k = 0; k < ntw; k++) {
         if (nw >= KG_MAX_SYNCS && !kg_sync_has(wh, nw, th[k]))
            return *ret = -E2BIG, 1;
         kg_sync_add(wh, wv, &nw, th[k], tv[k], wid, tid[k]);
      }
      for (UINT k = 0; k < nts; k++) {
         if (ns >= KG_MAX_SYNCS && !kg_sync_has(sh, ns, tsh[k]))
            return *ret = -E2BIG, 1;
         kg_sync_add(sh, sv, &ns, tsh[k], tsv[k], sid, tsid[k]);
      }
   }
   kg_log("MSUBMIT g%u %u qsubmits%s", a->group_handle, a->queue_submits.count, lb);
   /* v0.14: fences already reached need no call; the others are left to dxgkrnl (KGDRM_GPUWAIT=0: CPU first) */
   {
      UINT m = 0;
      for (UINT k = 0; k < nw; k++) {
         kg_sobj *so = kg_sobj_get(f, wid[k]);
         if (so && so->h == wh[k] && *so->cpu >= wv[k])
            continue;
         wh[m] = wh[k];
         wv[m] = wv[k];
         wid[m++] = wid[k];
      }
      nw = m;
   }
   if (nw && g_opt.gpuwait == 0)
      kg_cpu_wait_submit(f, 0x80, wid, wh, wv, nw);
   if (!kg_gpu_wait(g->mctx, wh, wv, nw))
      return *ret = -EIO, 1;

   /* streams in list order, KGMS_MAX per packet (more than that is split into packets in order) */
   memset(&ms, 0, sizeof(ms));
   ms.Magic = KGMS_MAGIC;
   for (uint32_t i = 0; i <= a->queue_submits.count; i++) {
      const struct drm_panthor_queue_submit *qs =
         i < a->queue_submits.count ? (const void *)(p + (size_t)i * a->queue_submits.stride) : NULL;
      int flush = (qs == NULL && ms.Count) || (qs && qs->stream_size && ms.Count == KGMS_MAX);

      if (flush) {
         D3DKMT_SUBMITCOMMAND s;
         NTSTATUS st;
         memset(&s, 0, sizeof(s));
         s.Commands = ms.E[0].Va;
         s.CommandLength = ms.E[0].Size;
         s.BroadcastContextCount = 1;
         s.BroadcastContext[0] = g->mctx;
         s.pPrivateDriverData = &ms;
         s.PrivateDriverDataSize = 8 + 16 * ms.Count;
         st = K.Submit(&s);
         if (!kg_ok(st)) {
            if (first) {
               /* nothing of this submit reached dxgkrnl yet (the waits are no-ops once reached):
                * fall back to the per-queue path for the rest of the process */
               fprintf(stderr, "kgdrm: multi-stream submit refused (NTSTATUS 0x%08lx) - per-queue path\n",
                       (unsigned long)st);
               fflush(stderr);
               kg_log("  MULTI REFUSED 0x%08lx - per-queue path from now on", (unsigned long)st);
               f->multi_off = 1;
               return 0;
            }
            return *ret = -EIO, 1;
         }
         if (KG_LOGGING) {
            char eb[512];
            eb[0] = 0;
            for (uint32_t k = 0; k < ms.Count; k++)
               snprintf(eb + strlen(eb), sizeof(eb) - strlen(eb), " q%u:%llx+%u", (unsigned)ms.E[k].Cs,
                        (unsigned long long)ms.E[k].Va, (unsigned)ms.E[k].Size);
            kg_log("  packet %u streams%s", (unsigned)ms.Count, eb);
         }
         first = 0;
         ms.Count = 0;
      }
      if (qs && qs->stream_size) {
         ms.E[ms.Count].Cs = qs->queue_index;
         ms.E[ms.Count].Size = qs->stream_size;
         ms.E[ms.Count].Va = qs->stream_addr;
         ms.Count++;
      }
   }
   if (!kg_gpu_signal(g->mctx, sh, sv, ns))
      return *ret = -EIO, 1;
   for (UINT k = 0; k < ns; k++) {      /* v0.14: transfers can be queued behind these signals */
      kg_sobj *so = kg_sobj_get(f, sid[k]);
      if (so && so->h == sh[k]) {
         so->gctx = g->mctx;
         so->gval = sv[k];
      }
   }
   kg_submitted(f);
   kg_log("  done multi");
   return *ret = 0, 1;
}

static int
kg_group_submit(kg_file *f, struct drm_panthor_group_submit *a)
{
   kg_group *g = kg_group_get(f, a->group_handle);
   const uint8_t *p = (const uint8_t *)(uintptr_t)a->queue_submits.array;

   if (!g || (a->queue_submits.count && a->queue_submits.stride < sizeof(struct drm_panthor_queue_submit)))
      return -EINVAL;
   if (g->mctx && !f->multi_off) {
      int ret;
      if (kg_group_submit_multi(f, g, a, &ret))
         return ret;
   }
   for (uint32_t i = 0; i < a->queue_submits.count; i++) {
      const struct drm_panthor_queue_submit *qs = (const void *)(p + (size_t)i * a->queue_submits.stride);
      D3DKMT_HANDLE wh[KG_MAX_SYNCS], sh[KG_MAX_SYNCS];
      uint64_t wv[KG_MAX_SYNCS], sv[KG_MAX_SYNCS];
      uint32_t wid[KG_MAX_SYNCS];
      char lb[1024];
      UINT nw, ns;
      int r;

      if (qs->queue_index >= g->nq || (qs->stream_size & 7))
         return -EINVAL;
      lb[0] = 0;
      r = kg_collect_syncs(f, &qs->syncs, wh, wv, &nw, sh, sv, &ns, KG_MAX_SYNCS, wid,
                           NULL, KG_LOGGING ? lb : NULL, sizeof(lb));
      if (r)
         return r;
      D3DKMT_HANDLE ctx = g->ctx[qs->queue_index];
      kg_log("SUBMIT g%u q%u/%u stream %llx+%u%s", a->group_handle, qs->queue_index, a->queue_submits.count,
             (unsigned long long)qs->stream_addr, qs->stream_size, lb);
      if (nw && g_opt.gpuwait != 1)
         kg_cpu_wait_submit(f, qs->queue_index, wid, wh, wv, nw);
      if (!kg_gpu_wait(ctx, wh, wv, nw))
         return -EIO;
      if (qs->stream_size) {
         D3DKMT_SUBMITCOMMAND s;
         memset(&s, 0, sizeof(s));
         s.Commands = qs->stream_addr;
         s.CommandLength = qs->stream_size;
         s.BroadcastContextCount = 1;
         s.BroadcastContext[0] = ctx;
         if (!kg_ok(K.Submit(&s)))
            return -EIO;
      }
      kg_log("  done q%u", qs->queue_index);
      if (!kg_gpu_signal(ctx, sh, sv, ns))
         return -EIO;
      kg_submitted(f);
   }
   return 0;
}

/* ------------------------------------------------------------------ tiler heaps */
static int
kg_internal_bo(kg_file *f, kg_vm *v, uint64_t size, uint32_t *bo, uint64_t *va, void **cpu)
{
   struct drm_panthor_bo_create c = { .size = size };
   struct drm_panthor_vm_bind_op op;
   int r;

   size = (size + 0xFFFF) & ~0xFFFFull;
   if (v->kva_next + size > v->kva_base + v->kva_size)
      return -ENOSPC;
   r = kg_bo_create(f, &c);
   if (r)
      return r;
   memset(&op, 0, sizeof(op));
   op.flags = DRM_PANTHOR_VM_BIND_OP_TYPE_MAP | DRM_PANTHOR_VM_BIND_OP_MAP_NOEXEC;
   op.bo_handle = c.handle;
   op.va = v->kva_next;
   op.size = size;
   r = kg_bind_ops(f, v, &op);
   if (r) {
      kg_bo_destroy_locked(f, c.handle);
      return r;
   }
   kg_bo *b = kg_bo_get(f, c.handle);
   D3DKMT_LOCK2 l;
   memset(&l, 0, sizeof(l));
   l.hDevice = f->hDevice;
   l.hAllocation = b->h;
   if (!kg_ok(K.Lock2(&l))) {
      kg_bo_destroy_locked(f, c.handle);
      return -ENOMEM;
   }
   b->map = l.pData;
   b->maprefs = 1;
   *bo = c.handle;
   *va = v->kva_next;
   *cpu = l.pData;
   v->kva_next += size;
   return 0;
}

static int
kg_heap_create(kg_file *f, struct drm_panthor_tiler_heap_create *a)
{
   kg_vm *v = kg_vm_get(f, a->vm_id);
   uint32_t id, line, stride, count;
   kg_heap *hp;
   void *ctx_cpu, *chunk_cpu;
   int r;

   if (!v || a->initial_chunk_count == 0 || a->chunk_size < (256u << 10) || a->chunk_size > (2u << 20) ||
       (a->chunk_size & (a->chunk_size - 1)) || a->initial_chunk_count > a->max_chunks)
      return -EINVAL;
   for (id = 0; id < KG_MAX(heaps) && f->heaps[id].used; id++)
      ;
   if (id == KG_MAX(heaps))
      return -ENOSPC;
   hp = &f->heaps[id];
   memset(hp, 0, sizeof(*hp));
   line = 1u << (f->gi.L2Features & 0xFF);
   stride = 32 < line ? line : 32;
   r = kg_internal_bo(f, v, stride, &hp->ctx_bo, &hp->ctx_va, &ctx_cpu);
   if (r)
      return r;
   memset(ctx_cpu, 0, stride);
   /* All initial chunks in one BO, each chunk_size aligned (chunk VAs must be 4 KB aligned; the BO
    * VA is 64 KB aligned).  Chunk i's header points at chunk i-1; chunk 0 ends the list; the first
    * chunk handed out is the last one built (same order as a freshly created panthor heap). */
   count = a->max_chunks;                       /* v0.15: nobody adds chunks later */
   if (id == 0)
      count *= 2;                               /* v0.16: the queue games draw with */
   if (g_opt.heap_chunks > 0)
      count = (uint32_t)g_opt.heap_chunks;
   if (count > 256)
      count = 256;
   for (;;) {
      if (count < a->initial_chunk_count)
         count = a->initial_chunk_count;
      hp->chunk_bytes = (uint64_t)count * a->chunk_size;
      r = kg_internal_bo(f, v, hp->chunk_bytes, &hp->chunk_bo, &hp->chunk_va, &chunk_cpu);
      if (!r || count == a->initial_chunk_count)
         break;
      count /= 2;
   }
   if (r) {
      kg_bo_destroy_locked(f, hp->ctx_bo);
      return r;
   }
   for (uint32_t i = 0; i < count; i++) {
      uint64_t *hdr = (uint64_t *)((uint8_t *)chunk_cpu + (size_t)i * a->chunk_size);

      memset(hdr, 0, 64);                       /* the rest is zero already: new pages from Windows */
      if (i != 0)
         hdr[0] = ((hp->chunk_va + (uint64_t)(i - 1) * a->chunk_size) & ~0xFFFull) |
                  (a->chunk_size >> 12);
   }
   kg_log("tiler heap %u: %u chunks of %u KB (PanVK asked for %u, at most %u)", id + 1, count, a->chunk_size >> 10,
          a->initial_chunk_count, a->max_chunks);
   MemoryBarrier();
   hp->vm_id = a->vm_id;
   hp->used = 1;
   a->handle = id + 1;
   a->tiler_heap_ctx_gpu_va = hp->ctx_va;
   a->first_heap_chunk_gpu_va = hp->chunk_va + (uint64_t)(count - 1) * a->chunk_size;
   return 0;
}

static int
kg_heap_destroy(kg_file *f, uint32_t h)
{
   kg_heap *hp = (h && h <= KG_MAX(heaps) && f->heaps[h - 1].used) ? &f->heaps[h - 1] : NULL;
   kg_vm *v;

   if (!hp)
      return -EINVAL;
   v = kg_vm_get(f, hp->vm_id);
   if (v) {
      struct drm_panthor_vm_bind_op op;
      memset(&op, 0, sizeof(op));
      op.flags = DRM_PANTHOR_VM_BIND_OP_TYPE_UNMAP;
      op.va = hp->ctx_va;
      op.size = kg_bo_get(f, hp->ctx_bo)->size;
      kg_bind_ops(f, v, &op);
      op.va = hp->chunk_va;
      op.size = kg_bo_get(f, hp->chunk_bo)->size;
      kg_bind_ops(f, v, &op);
   }
   kg_bo_destroy_locked(f, hp->ctx_bo);
   kg_bo_destroy_locked(f, hp->chunk_bo);
   hp->used = 0;
   return 0;
}

/* ------------------------------------------------------------------ DEV_QUERY */
static int
kg_copy_out(const struct drm_panthor_dev_query *q, const void *src, size_t size)
{
   if (q->pointer == 0) {
      ((struct drm_panthor_dev_query *)q)->size = (uint32_t)size;
      return 0;
   }
   memset((void *)(uintptr_t)q->pointer, 0, q->size);
   memcpy((void *)(uintptr_t)q->pointer, src, q->size < size ? q->size : size);
   return 0;
}

static int
kg_dev_query(kg_file *f, struct drm_panthor_dev_query *q)
{
   const KG_ESC_GPUINFO *g = &f->gi;

   switch (q->type) {
   case DRM_PANTHOR_DEV_QUERY_GPU_INFO: {
      struct drm_panthor_gpu_info i;
      memset(&i, 0, sizeof(i));
      i.gpu_id = g->GpuId;
      i.gpu_rev = g->GpuRevId;
      i.csf_id = g->CsfId;
      i.l2_features = g->L2Features;
      i.tiler_features = g->TilerFeatures;
      i.mem_features = g->MemFeatures;
      i.mmu_features = g->MmuFeatures;
      i.thread_features = g->ThreadFeatures;
      i.max_threads = g->ThreadMaxThreads;
      i.thread_max_workgroup_size = g->ThreadMaxWorkgroupSize;
      i.thread_max_barrier_size = g->ThreadMaxBarrierSize;
      i.coherency_features = g->CoherencyFeatures;
      memcpy(i.texture_features, g->TextureFeatures, sizeof(i.texture_features));
      i.as_present = g->AsPresent;
      i.selected_coherency = DRM_PANTHOR_GPU_COHERENCY_NONE;   /* the KMD runs non-coherent */
      i.shader_present = ((uint64_t)g->ShaderPresentHi << 32) | g->ShaderPresentLo;
      i.l2_present = ((uint64_t)g->L2PresentHi << 32) | g->L2PresentLo;
      i.tiler_present = ((uint64_t)g->TilerPresentHi << 32) | g->TilerPresentLo;
      i.core_features = g->CoreFeatures;
      i.gpu_features = ((uint64_t)g->GpuFeaturesHi << 32) | g->GpuFeaturesLo;
      return kg_copy_out(q, &i, sizeof(i));
   }
   case DRM_PANTHOR_DEV_QUERY_CSIF_INFO: {
      struct drm_panthor_csif_info c;
      memset(&c, 0, sizeof(c));
      c.csg_slot_count = g->SlotsUsable;
      c.cs_slot_count = g->CsUsable;
      c.cs_reg_count = (g->CsFeatures & 0xFF) + 1;
      c.scoreboard_slot_count = (g->CsFeatures >> 8) & 0xFF;
      c.unpreserved_cs_reg_count = 4;
      return kg_copy_out(q, &c, sizeof(c));
   }
   case DRM_PANTHOR_DEV_QUERY_TIMESTAMP_INFO: {
      struct drm_panthor_timestamp_info t;
      KG_ESC_GPUINFO now;
      memset(&t, 0, sizeof(t));
      memset(&now, 0, sizeof(now));
      now.Magic = KGES_MAGIC;
      now.Code = 2;
      kg_escape(f, &now, sizeof(now));
      t.timestamp_frequency = g->TimestampFreq;
      t.current_timestamp = now.Timestamp;
      t.timestamp_offset = 0;
      return kg_copy_out(q, &t, sizeof(t));
   }
   case DRM_PANTHOR_DEV_QUERY_GROUP_PRIORITIES_INFO: {
      struct drm_panthor_group_priorities_info p;
      memset(&p, 0, sizeof(p));
      p.allowed_mask = (1u << PANTHOR_GROUP_PRIORITY_LOW) | (1u << PANTHOR_GROUP_PRIORITY_MEDIUM);
      return kg_copy_out(q, &p, sizeof(p));
   }
   case DRM_PANTHOR_DEV_QUERY_MMU_INFO: {
      struct drm_panthor_mmu_info m = { .page_size_bitmap = 1ull << 12 };
      return kg_copy_out(q, &m, sizeof(m));
   }
   default:
      return -EINVAL;
   }
}

/* ------------------------------------------------------------------ ioctl dispatch */
static int
kg_ioctl_locked(kg_file *f, unsigned long req, void *arg)
{
   switch (req) {
   case DRM_IOCTL_PANTHOR_DEV_QUERY:
      return kg_dev_query(f, arg);
   case DRM_IOCTL_PANTHOR_VM_CREATE:
      return kg_vm_create(f, arg);
   case DRM_IOCTL_PANTHOR_VM_DESTROY:
      return kg_vm_destroy(f, ((struct drm_panthor_vm_destroy *)arg)->id);
   case DRM_IOCTL_PANTHOR_VM_BIND:
      return kg_vm_bind(f, arg);
   case DRM_IOCTL_PANTHOR_VM_GET_STATE: {
      struct drm_panthor_vm_get_state *s = arg;
      if (!kg_vm_get(f, s->vm_id))
         return -EINVAL;
      s->state = DRM_PANTHOR_VM_STATE_USABLE;
      return 0;
   }
   case DRM_IOCTL_PANTHOR_BO_CREATE:
      return kg_bo_create(f, arg);
   case DRM_IOCTL_PANTHOR_BO_MMAP_OFFSET: {
      struct drm_panthor_bo_mmap_offset *m = arg;
      kg_bo *b = kg_bo_get(f, m->handle);
      if (!b || (b->flags & DRM_PANTHOR_BO_NO_MMAP))
         return -EINVAL;
      m->offset = KG_MMAP_TAG | ((uint64_t)m->handle << 16);
      return 0;
   }
   case DRM_IOCTL_PANTHOR_GROUP_CREATE:
      return kg_group_create(f, arg);
   case DRM_IOCTL_PANTHOR_GROUP_DESTROY:
      return kg_group_destroy(f, ((struct drm_panthor_group_destroy *)arg)->group_handle);
   case DRM_IOCTL_PANTHOR_GROUP_SUBMIT:
      return kg_group_submit(f, arg);
   case DRM_IOCTL_PANTHOR_GROUP_GET_STATE: {
      struct drm_panthor_group_get_state *s = arg;
      if (!kg_group_get(f, s->group_handle))
         return -EINVAL;
      s->state = f->lost ? DRM_PANTHOR_GROUP_STATE_FATAL_FAULT : 0;    /* v0.14 */
      s->fatal_queues = f->lost ? 7 : 0;
      return 0;
   }
   case DRM_IOCTL_PANTHOR_TILER_HEAP_CREATE:
      return kg_heap_create(f, arg);
   case DRM_IOCTL_PANTHOR_TILER_HEAP_DESTROY:
      return kg_heap_destroy(f, ((struct drm_panthor_tiler_heap_destroy *)arg)->handle);
   case DRM_IOCTL_PANTHOR_BO_SET_LABEL: {
      struct drm_panthor_bo_set_label *l = arg;
      kg_bo *b = kg_bo_get(f, l->handle);
      if (!b)
         return -EINVAL;
      if (l->label)
         snprintf(b->label, sizeof(b->label), "%s", (const char *)(uintptr_t)l->label);
      return 0;
   }
   case DRM_IOCTL_PANTHOR_BO_SYNC:
      return 0;                    /* CPU mappings are write-combined: nothing to maintain */
   case DRM_IOCTL_PANTHOR_BO_QUERY_INFO: {
      struct drm_panthor_bo_query_info *qi = arg;
      kg_bo *b = kg_bo_get(f, qi->handle);
      if (!b)
         return -EINVAL;
      qi->extra_flags = 0;
      qi->create_flags = b->flags;
      return 0;
   }
   case DRM_IOCTL_GEM_CLOSE:
      return kg_bo_destroy_locked(f, ((struct drm_gem_close *)arg)->handle);
   default:
      return -ENOTTY;
   }
}

int
kgdrm_ioctl(int fd, unsigned long req, void *arg)
{
   kg_file *f = kg_get(fd);
   int r;

   if (!f)
      return kg_fail(EBADF);

   /* syncobj ioctls (also reachable through the drmSyncobj* functions) */
   switch (req) {
   case DRM_IOCTL_SYNCOBJ_CREATE: {
      struct drm_syncobj_create *c = arg;
      r = kgdrm_syncobj_create(fd, c->flags, &c->handle);
      return r ? -1 : 0;
   }
   case DRM_IOCTL_SYNCOBJ_DESTROY:
      return kgdrm_syncobj_destroy(fd, ((struct drm_syncobj_destroy *)arg)->handle) ? -1 : 0;
   case DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD:
   case DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE:
      return kg_fail(EOPNOTSUPP);
   default:
      break;
   }

   int mm = 0;                          /* v0.14: memory and object operations also take mm_lock, first */
   switch (req) {
   case DRM_IOCTL_PANTHOR_BO_CREATE:
   case DRM_IOCTL_PANTHOR_VM_BIND:
   case DRM_IOCTL_GEM_CLOSE:
   case DRM_IOCTL_PANTHOR_VM_CREATE:
   case DRM_IOCTL_PANTHOR_VM_DESTROY:
   case DRM_IOCTL_PANTHOR_GROUP_CREATE:
   case DRM_IOCTL_PANTHOR_GROUP_DESTROY:
   case DRM_IOCTL_PANTHOR_TILER_HEAP_CREATE:
   case DRM_IOCTL_PANTHOR_TILER_HEAP_DESTROY:
      mm = 1;
      EnterCriticalSection(&f->mm_lock);
      break;
   default:
      break;
   }
   int64_t t0 = req == DRM_IOCTL_PANTHOR_GROUP_SUBMIT && kgperf_on ? kgdrm_time_ns() : 0;
   EnterCriticalSection(&f->lock);
   r = kg_ioctl_locked(f, req, arg);
   LeaveCriticalSection(&f->lock);
   if (mm)
      LeaveCriticalSection(&f->mm_lock);
   if (t0)
      kgperf_event(KGP_SUBMIT, kgdrm_time_ns() - t0);
   if (r)
      return kg_fail(-r);
   return 0;
}

/* ------------------------------------------------------------------ v0.14: numbers for kgperf.c */
void
kgdrm_perf_options(char *b, size_t n)
{
   uint32_t ver = 0;

   kg_init();
   EnterCriticalSection(&g_fd_lock);
   for (int i = 0; i < KG_MAX_FDS && !ver; i++)
      if (g_fds[i].f)
         ver = g_fds[i].f->drv_version;
   LeaveCriticalSection(&g_fd_lock);
   snprintf(b, n, "KlimtGpu 0x%x, multi %d, gpuwait %d, waits by %s (refused %ld), first instance way %d", ver,
            g_opt.multi, g_opt.gpuwait, K.WaitCpu && !g_opt.poll ? "event" : "timer", (long)g_wait_refused,
            kgdrm_instance_mode());
}

/* How PanVK gives an indirect draw's first instance to its vertex attributes:
 *   0 Mesa's way, 1 the same with far fewer instructions, 2 the hardware's instance offset.
 * KGDRM_INSTANCE decides; else the first character of C:\KlimtGpu\vulkan\instance_mode.txt, which
 * install_panvk writes after vktest has tried them on this GPU; else 1. */
int
kgdrm_instance_mode(void)
{
   char v[16];
   DWORD n = GetEnvironmentVariableA("KGDRM_INSTANCE", v, sizeof(v));
   int mode = 1;
   HANDLE h;

   if (n > 0 && n < sizeof(v) && v[0] >= '0' && v[0] <= '2') {
      mode = v[0] - '0';
   } else {
      h = CreateFileA("C:\\KlimtGpu\\vulkan\\instance_mode.txt", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                      FILE_ATTRIBUTE_NORMAL, NULL);
      if (h != INVALID_HANDLE_VALUE) {
         if (ReadFile(h, v, 1, &n, NULL) && n == 1 && v[0] >= '0' && v[0] <= '2')
            mode = v[0] - '0';
         CloseHandle(h);
      }
   }
   kg_init();
   kg_log("first instance of indirect draws: way %d", mode);
   return mode;
}

int
kgdrm_perf_gpu(kgperf_gpu *g)
{
   KG_ESC_FREQ q;
   kg_file *f = NULL;

   memset(g, 0, sizeof(*g));
   kg_init();
   EnterCriticalSection(&g_fd_lock);
   for (int i = 0; i < KG_MAX_FDS && !f; i++)
      f = g_fds[i].f;
   if (f)
      InterlockedIncrement(&f->refs);
   LeaveCriticalSection(&g_fd_lock);
   if (!f)
      return 0;
   if (f->drv_version >= KG_DRV_FREQ) {
      D3DKMT_ESCAPE e;
      memset(&q, 0, sizeof(q));
      q.Magic = KGES_MAGIC;
      q.Code = KGF_CODE;
      q.Op = KGF_OP_READ;
      memset(&e, 0, sizeof(e));
      e.hAdapter = f->hAdapter;
      e.hDevice = f->hDevice;
      e.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
      e.pPrivateDriverData = &q;
      e.PrivateDriverDataSize = sizeof(q);
      if (K.Escape(&e) >= 0 && q.Run) {
         g->valid = 1;
         g->busy_qpc = q.BusyQpc;
         g->qpc_freq = q.QpcFreq;
         g->khz = q.Live.OutStackKHz;
         g->temp_c = q.Live.TempC;
         g->level = q.Live.OppStack;
         g->want = q.Want;
         g->hot = q.Hot;
         g->idle = q.Idle;
         if (q.Version >= KG_DRV_CACHE && (q.AskGpuKHz & KGF_CACHE_VALID)) {   /* v0.15 */
            g->more = 1;
            g->cache = q.AskGpuKHz & 0xFF;
            g->oom = q.AskStackKHz;
         }
      }
   }
   if (InterlockedDecrement(&f->refs) == 0)
      kg_file_free(f);
   return g->valid;
}

/* ------------------------------------------------------------------ util_sync_provider */
struct kg_sync_provider {
   struct util_sync_provider base;
   int fd;
};

#define SP_FD(p) (((struct kg_sync_provider *)(p))->fd)

static int sp_create(struct util_sync_provider *p, uint32_t flags, uint32_t *h)
{ return kgdrm_syncobj_create(SP_FD(p), flags, h); }
static int sp_destroy(struct util_sync_provider *p, uint32_t h)
{ return kgdrm_syncobj_destroy(SP_FD(p), h); }
static int sp_handle_to_fd(struct util_sync_provider *p, uint32_t h, int *o)
{ (void)p; (void)h; (void)o; return errno = EOPNOTSUPP, -EOPNOTSUPP; }
static int sp_fd_to_handle(struct util_sync_provider *p, int fd, uint32_t *h)
{ (void)p; (void)fd; (void)h; return errno = EOPNOTSUPP, -EOPNOTSUPP; }
static int sp_import_sync_file(struct util_sync_provider *p, uint32_t h, int fd)
{ (void)p; (void)h; (void)fd; return errno = EOPNOTSUPP, -EOPNOTSUPP; }
static int sp_export_sync_file(struct util_sync_provider *p, uint32_t h, int *fd)
{ (void)p; (void)h; (void)fd; return errno = EOPNOTSUPP, -EOPNOTSUPP; }
static int sp_wait(struct util_sync_provider *p, uint32_t *h, unsigned n, int64_t t, unsigned fl, uint32_t *first)
{ return kgdrm_syncobj_wait(SP_FD(p), h, n, t, fl, first); }
static int sp_reset(struct util_sync_provider *p, const uint32_t *h, uint32_t n)
{ return kgdrm_syncobj_reset(SP_FD(p), h, n); }
static int sp_signal(struct util_sync_provider *p, const uint32_t *h, uint32_t n)
{ return kgdrm_syncobj_signal(SP_FD(p), h, n); }
static int sp_timeline_signal(struct util_sync_provider *p, const uint32_t *h, uint64_t *pt, uint32_t n)
{ return kgdrm_syncobj_timeline_signal(SP_FD(p), h, pt, n); }
static int sp_timeline_wait(struct util_sync_provider *p, uint32_t *h, uint64_t *pt, unsigned n, int64_t t,
                            unsigned fl, uint32_t *first)
{ return kgdrm_syncobj_timeline_wait(SP_FD(p), h, pt, n, t, fl, first); }
static int sp_query(struct util_sync_provider *p, uint32_t *h, uint64_t *pt, uint32_t n, uint32_t fl)
{ return kgdrm_syncobj_query(SP_FD(p), h, pt, n, fl); }
static int sp_transfer(struct util_sync_provider *p, uint32_t d, uint64_t dp, uint32_t s, uint64_t spt, uint32_t fl)
{ return kgdrm_syncobj_transfer(SP_FD(p), d, dp, s, spt, fl); }
static void sp_finalize(struct util_sync_provider *p)
{ free(p); }
static struct util_sync_provider *sp_clone(struct util_sync_provider *p)
{ return kgdrm_sync_provider(SP_FD(p)); }

struct util_sync_provider *
kgdrm_sync_provider(int fd)
{
   struct kg_sync_provider *p;

   if (!kg_get(fd))
      return NULL;
   p = calloc(1, sizeof(*p));
   if (!p)
      return NULL;
   p->fd = fd;
   p->base.create = sp_create;
   p->base.destroy = sp_destroy;
   p->base.handle_to_fd = sp_handle_to_fd;
   p->base.fd_to_handle = sp_fd_to_handle;
   p->base.import_sync_file = sp_import_sync_file;
   p->base.export_sync_file = sp_export_sync_file;
   p->base.wait = sp_wait;
   p->base.reset = sp_reset;
   p->base.signal = sp_signal;
   p->base.timeline_signal = sp_timeline_signal;
   p->base.timeline_wait = sp_timeline_wait;
   p->base.query = sp_query;
   p->base.transfer = sp_transfer;
   p->base.finalize = sp_finalize;
   p->base.clone = sp_clone;
   return &p->base;
}
