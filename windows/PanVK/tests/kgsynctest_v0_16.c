// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/* Build (Linux host): put a copy of tests/windows_mock_v0_16.h as windows.h, an empty winternl.h, mingw-w64 sal.h +
 * concurrencysal.h and the EWDK d3dkmthk.h/d3dkmdt.h/d3dukmdt.h in one folder INC, then
 *   clang -std=gnu11 -fms-extensions -IINC -Icompat -Ikgdrm -I<mesa>/include -I<mesa>/src tests/kgsynctest_v0_16.c -lpthread
 * Not part of the Windows build. */
/* v0.14: dxgkrnl's CPU waits (event set when the fences have their values), Sleep() with Windows' 15.6 ms ticks.
 * Section 2 prints the time of 101 submit + wait round trips.  New sections: 10 any / timeout / several objects,
 * 11 waiting for a fence that another thread submits later, 12 events that never arrive, 13 lost device,
 * 14 transfers without threads, 15 submits while another thread creates buffers, 16 many threads at once.
 * MOCK_NOWAITCPU=1 hides D3DKMTWaitForSynchronizationObjectFromCpu (timer fallback).
 * v0.13: the mock node also has dxgkrnl's limited hardware queue (KG_DEPTH = 2 packets in flight, a context's
 * queue is drained in a row) and understands KlimtGpu 0.7.8 multi-stream packets (KGMS_PRIV private data on
 * the group's 4th context: every stream goes to its ring at once, the packet counts once).  Section 8 replays
 * Minecraft's hang (FRAG waits for a COMP stream of the SAME submit; two frames queued before the node runs):
 * the per-queue path must reproduce it, the multi-stream path must finish.  Section 9 runs section 7's
 * vkcube loop on the multi-stream path in both wait modes.
 * v0.11: the mock dxgkrnl now has one queue per context and ONE in-order node with GPU-side cross-ring waits
 * (see below); section 7 replays a vkcube-like frame/present loop and must finish in the default (CPU-wait)
 * mode; with KGDRM_GPUWAIT behaviour (v0.10) the same loop must reproduce the phone's hang.
 * kgsynctest.c - host (Linux) test of kgdrm v0.6 syncobj emulation against a mock dxgkrnl that applies
 * the monitored-fence rules seen on the phone ("Invalid monitored fence value", duplicate handle).
 * Replays PanVK 26.3.1's queue-syncobj sequence: 3 subqueue inits (binary signal / wait / reset), then
 * submits that signal timeline points 1..N on the queue syncobj, transfer point 0 to the VkFence and a
 * timeline semaphore, reset; vkWaitForFences / vkResetFences; plus async VM_BIND syncs. */
#include "kgdrm.c"
#include <assert.h>
#include <time.h>
#include <errno.h>

/* no per-second log in this test */
volatile long kgperf_on;
void kgperf_event(int id, int64_t ns) { (void)id; (void)ns; }
int kgperf_is_presenter(void) { return 0; }

/* ---------------- Win32 mock */
void InitializeCriticalSection(CRITICAL_SECTION *c)
{
   pthread_mutexattr_t a;
   pthread_mutexattr_init(&a);
   pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
   pthread_mutex_init(c, &a);
}
BOOL InitOnceExecuteOnce(PINIT_ONCE o, PINIT_ONCE_FN fn, PVOID p, LPVOID *c)
{
   pthread_mutex_lock(&o->m);
   if (!o->done) { fn(o, p, c); o->done = 1; }
   pthread_mutex_unlock(&o->m);
   return 1;
}
static struct timespec abs_after(int64_t ns)
{
   struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
   int64_t t = ts.tv_sec * 1000000000LL + ts.tv_nsec + ns;
   ts.tv_sec = t / 1000000000LL; ts.tv_nsec = t % 1000000000LL;
   return ts;
}
void InitializeConditionVariable(CONDITION_VARIABLE *c)
{
   pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a, CLOCK_MONOTONIC); pthread_cond_init(c, &a);
}
BOOL SleepConditionVariableCS(CONDITION_VARIABLE *c, CRITICAL_SECTION *m, DWORD ms)
{
   struct timespec ts = abs_after((int64_t)ms * 1000000);
   return pthread_cond_timedwait(c, m, &ts) == 0;
}
static int sleeps;
void Sleep(DWORD ms)           /* until the first 15.625 ms tick that is at least ms away */
{
   struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
   int64_t t = ts.tv_sec * 1000000000LL + ts.tv_nsec, e = t + (int64_t)ms * 1000000;
   e = (e + 15625000 - 1) / 15625000 * 15625000;
   ts = abs_after(e - t);
   __sync_add_and_fetch(&sleeps, 1);
   clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
}
typedef struct { int magic, manual, set, timer, refs; pthread_mutex_t m; CONDITION_VARIABLE c; int64_t due; } mevent;
static int events_live, drop_events;
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES a, BOOL manual, BOOL init, LPCWSTR n)
{
   mevent *e = calloc(1, sizeof(*e)); e->magic = 0xE7E7; e->manual = manual; e->set = init; e->refs = 1;
   pthread_mutex_init(&e->m, NULL); InitializeConditionVariable(&e->c); __sync_add_and_fetch(&events_live, 1);
   return e;
}
static void ev_unref(mevent *e) { if (__sync_sub_and_fetch(&e->refs, 1) == 0) { e->magic = 0; pthread_mutex_destroy(&e->m); free(e); __sync_sub_and_fetch(&events_live, 1); } }
BOOL SetEvent(HANDLE h) { mevent *e = h; assert(e->magic == 0xE7E7); pthread_mutex_lock(&e->m); e->set = 1; pthread_cond_broadcast(&e->c); pthread_mutex_unlock(&e->m); return 1; }
HANDLE CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES a, LPCWSTR n, DWORD fl, DWORD acc) { mevent *e = CreateEventW(NULL, 0, 0, NULL); e->timer = 1; assert(fl == 2); return e; }
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER *due, LONG p, void *fn, LPVOID arg, BOOL r) { mevent *e = h; e->due = -due->QuadPart * 100; return 1; }
DWORD WaitForSingleObject(HANDLE h, DWORD ms)
{
   mevent *e = h; assert(e->magic == 0xE7E7);
   if (e->timer) { struct timespec ts = abs_after(e->due); clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL); return 0; }
   struct timespec ts = abs_after((int64_t)ms * 1000000);
   DWORD r = 0;
   pthread_mutex_lock(&e->m);
   while (!e->set) if (pthread_cond_timedwait(&e->c, &e->m, &ts)) { r = WAIT_TIMEOUT; break; }
   if (e->set) { r = 0; if (!e->manual) e->set = 0; }
   pthread_mutex_unlock(&e->m);
   return r;
}
typedef struct { LPTHREAD_START_ROUTINE fn; LPVOID arg; } thr_arg;
static int threads_made;
static void *thr_tramp(void *p) { thr_arg a = *(thr_arg *)p; free(p); a.fn(a.arg); return NULL; }
HANDLE CreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T st, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD fl, LPDWORD id)
{
   pthread_t t; thr_arg *a = malloc(sizeof(*a)); a->fn = fn; a->arg = arg;
   if (pthread_create(&t, NULL, thr_tramp, a)) return NULL;
   pthread_detach(t);
   __sync_add_and_fetch(&threads_made, 1);
   return (HANDLE)1;
}
const char *mock_file; static int files_open;
BOOL CloseHandle(HANDLE h) { if (h == (HANDLE)2) files_open--; else if (h != (HANDLE)1) ev_unref(h); return 1; }
HANDLE CreateFileA(LPCSTR n, DWORD a, DWORD b, void *c, DWORD d, DWORD e, HANDLE t) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)t; if (!mock_file || strcmp(n, "C:\\KlimtGpu\\vulkan\\instance_mode.txt")) return INVALID_HANDLE_VALUE; files_open++; return (HANDLE)2; }
BOOL ReadFile(HANDLE h, void *b, DWORD sz, DWORD *got, void *o) { (void)h; (void)o; DWORD l = (DWORD)strlen(mock_file); *got = l < sz ? l : sz; memcpy(b, mock_file, *got); return 1; }
BOOL QueryPerformanceCounter(LARGE_INTEGER *c)
{
   struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
   c->QuadPart = ts.tv_sec * 1000000000LL + ts.tv_nsec; return 1;
}
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1000000000LL; return 1; }
DWORD GetCurrentProcessId(void) { return 1; }
DWORD GetCurrentThreadId(void) { return 1; }
DWORD GetEnvironmentVariableA(LPCSTR n, LPSTR b, DWORD sz) { const char *v = getenv(n); if (!v) return 0; snprintf(b, sz, "%s", v); return (DWORD)strlen(v); }
DWORD GetModuleFileNameA(HMODULE m, LPSTR b, DWORD sz) { snprintf(b, sz, "/tmp/kgsynctest"); return (DWORD)strlen(b); }

/* ---------------- mock dxgkrnl (v0.11): per-context queues + ONE in-order node, like KlimtGpu v0.7.
 * A context's queue stops at a GPU wait until the fence values are reached; a stream goes to the node
 * as soon as it reaches the head of its context queue.  The node runs every ring (VT/FRAG/COMP) in order
 * and a stream may also wait INSIDE the GPU for another ring's progress (PanVK's SYNC_WAIT on the VT
 * seqno) - encoded in the stream address: 0xDE<<40 | ring<<32 | count.  Fences retire strictly in node
 * order; a GPU signal fires once every stream its context dispatched before it has retired. */
#define NF 64
#define NCTX 4          /* v0.13: ctx 3 = the group's multi-stream context */
#define NRING 3
#define KG_DEPTH 2      /* dxgkrnl packets in flight on the node */
static struct { int used; volatile uint64_t val; uint64_t queued; } fences[NF];
static pthread_mutex_t gm = PTHREAD_MUTEX_INITIALIZER;
enum { IT_WORK, IT_WAIT, IT_SIGNAL };
typedef struct item { int type; UINT n; D3DKMT_HANDLE h[KG_MAX_SYNCS]; uint64_t v[KG_MAX_SYNCS];
                      int ns; int ring[KGMS_MAX]; int dep_ring[KGMS_MAX]; uint64_t dep_cnt[KGMS_MAX];
                      uint64_t after; struct item *next; } item;
static item *cqh[NCTX], *cqt[NCTX], *sigs;
typedef struct { int ring, dep_ring, executed; uint64_t dep_cnt, pkt; } nwork;
#define NODE_MAX 200000
static nwork node[NODE_MAX];
static uint64_t node_n, node_retired, ring_exec[NRING], ctx_disp[NCTX], pkt_n;
static volatile int gpu_stop, gpu_pause, gpu_step = 300;
static uint64_t inflight_pkts(void)
{
   uint64_t n = 0, last = ~0ull;
   for (uint64_t k = node_retired; k < node_n; k++)
      if (node[k].pkt != last) { n++; last = node[k].pkt; }
   return n;
}
static int errors, gpu_signals, invalid_value;
#define FIDX(h) ((int)(((h) - 0x40000000u) / 0x40u))
#define CIDX(c) ((int)(((c) - 0x40000900u) >> 8))

typedef struct cwait { UINT n; int any; D3DKMT_HANDLE h[KG_WAIT_OBJS]; uint64_t v[KG_WAIT_OBJS]; mevent *e; struct cwait *next; } cwait;
static cwait *cwaits;
static int cpu_wait_calls, cwait_live;
static void check_cwaits(void)      /* gm held: a fence value changed */
{
   for (cwait **pp = &cwaits; *pp;) {
      cwait *w = *pp; UINT ok = 0;
      for (UINT i = 0; i < w->n; i++) ok += fences[FIDX(w->h[i])].val >= w->v[i];
      if (w->any ? ok > 0 : ok == w->n) {
         *pp = w->next;
         if (!drop_events) SetEvent(w->e);
         ev_unref(w->e); free(w); cwait_live--;
      } else pp = &w->next;
   }
}
static NTSTATUS m_wait_cpu(const D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU *c)
{
   cwait *w = calloc(1, sizeof(*w));
   assert(c->hAsyncEvent && c->ObjectCount >= 1 && c->ObjectCount <= KG_WAIT_OBJS);
   w->n = c->ObjectCount; w->any = c->Flags.WaitAny; w->e = c->hAsyncEvent; __sync_add_and_fetch(&w->e->refs, 1);
   for (UINT i = 0; i < w->n; i++) {
      w->h[i] = c->ObjectHandleArray[i]; w->v[i] = c->FenceValueArray[i];
      for (UINT j = 0; j < i; j++) assert(w->h[i] != w->h[j]);
      assert(fences[FIDX(w->h[i])].used);
   }
   pthread_mutex_lock(&gm);
   w->next = cwaits; cwaits = w; cwait_live++; cpu_wait_calls++;
   check_cwaits();
   pthread_mutex_unlock(&gm);
   return 0;
}
static int dev_state = 1;
static NTSTATUS m_state(D3DKMT_GETDEVICESTATE *s) { s->ExecutionState = dev_state; return 0; }

static void push_ctx(int c, item *it)
{
   pthread_mutex_lock(&gm);
   it->next = NULL;
   if (cqt[c]) cqt[c]->next = it; else cqh[c] = it;
   cqt[c] = it;
   pthread_mutex_unlock(&gm);
}
static void *gpu_thread(void *p)
{
   while (!gpu_stop) {
      pthread_mutex_lock(&gm);
      if (gpu_pause) { pthread_mutex_unlock(&gm); usleep(300); continue; }
      /* dxgkrnl: move context queue heads to the node (at most KG_DEPTH packets in flight) */
      for (int c = 0; c < NCTX; c++) {
         while (cqh[c]) {
            item *it = cqh[c];
            if (it->type == IT_WAIT) {
               int ok = 1;
               for (UINT i = 0; i < it->n; i++) if (fences[FIDX(it->h[i])].val < it->v[i]) ok = 0;
               if (!ok) break;
            } else if (it->type == IT_WORK) {
               if (inflight_pkts() >= KG_DEPTH) break;
               pkt_n++;
               for (int j = 0; j < it->ns; j++)
                  node[node_n++] = (nwork){ .ring = it->ring[j], .dep_ring = it->dep_ring[j], .dep_cnt = it->dep_cnt[j], .pkt = pkt_n };
               ctx_disp[c] = node_n;
            }
            cqh[c] = it->next; if (!cqh[c]) cqt[c] = NULL;
            if (it->type == IT_SIGNAL) { it->after = ctx_disp[c]; it->next = sigs; sigs = it; }
            else free(it);
         }
      }
      /* hardware: each ring runs its next stream (in node order) once its GPU-side dependency is met */
      for (int r = 0; r < NRING; r++) {
         for (uint64_t k = node_retired; k < node_n; k++) {
            if (node[k].ring != r || node[k].executed) continue;
            if (node[k].dep_ring < 0 || ring_exec[node[k].dep_ring] >= node[k].dep_cnt) {
               node[k].executed = 1; ring_exec[r]++;
            }
            break;   /* a ring is in order: only its first unfinished stream can run */
         }
      }
      while (node_retired < node_n && node[node_retired].executed) node_retired++;   /* in-order retire */
      for (item **pp = &sigs; *pp;) {
         item *it = *pp;
         if (node_retired >= it->after) {
            for (UINT i = 0; i < it->n; i++) { int k = FIDX(it->h[i]); if (it->v[i] > fences[k].val) fences[k].val = it->v[i]; }
            *pp = it->next; free(it);
         } else pp = &it->next;
      }
      check_cwaits();
      pthread_mutex_unlock(&gm);
      usleep(gpu_step);
   }
   return NULL;
}
static NTSTATUS m_create(D3DKMT_CREATESYNCHRONIZATIONOBJECT2 *c)
{
   for (int i = 1; i < NF; i++)
      if (!fences[i].used) {
         fences[i].used = 1;
         fences[i].val = c->Info.MonitoredFence.InitialFenceValue;
         fences[i].queued = fences[i].val;
         c->hSyncObject = 0x40000000u + 0x40u * i;
         c->Info.MonitoredFence.FenceValueCPUVirtualAddress = (void *)&fences[i].val;
         return 0;
      }
   return STATUS_INVALID_PARAMETER;
}
static NTSTATUS m_destroy(D3DKMT_DESTROYSYNCHRONIZATIONOBJECT *d) { fences[FIDX(d->hSyncObject)].used = 0; return 0; }
static NTSTATUS m_signal_gpu(D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU *s)
{
   for (UINT i = 0; i < s->ObjectCount; i++) {
      for (UINT j = 0; j < i; j++)
         if (s->ObjectHandleArray[i] == s->ObjectHandleArray[j]) { printf("MOCK: same sync object handle passed twice\n"); return STATUS_INVALID_PARAMETER; }
      int k = FIDX(s->ObjectHandleArray[i]);
      uint64_t last = fences[k].queued > fences[k].val ? fences[k].queued : fences[k].val;
      if (s->MonitoredFenceValueArray[i] <= last) {
         printf("MOCK: Invalid monitored fence value 0x%llx (0x%x, last 0x%llx)\n",
                (unsigned long long)s->MonitoredFenceValueArray[i], s->ObjectHandleArray[i], (unsigned long long)last);
         invalid_value++;
         return STATUS_INVALID_PARAMETER;
      }
   }
   item *it = calloc(1, sizeof(*it)); it->type = IT_SIGNAL; it->n = s->ObjectCount;
   for (UINT i = 0; i < s->ObjectCount; i++) {
      fences[FIDX(s->ObjectHandleArray[i])].queued = s->MonitoredFenceValueArray[i];
      it->h[i] = s->ObjectHandleArray[i]; it->v[i] = s->MonitoredFenceValueArray[i];
   }
   gpu_signals++;
   push_ctx(CIDX(s->hContext), it);
   return 0;
}
static NTSTATUS m_wait_gpu(D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMGPU *w)
{
   item *it = calloc(1, sizeof(*it)); it->type = IT_WAIT; it->n = w->ObjectCount;
   for (UINT i = 0; i < w->ObjectCount; i++) { it->h[i] = w->ObjectHandleArray[i]; it->v[i] = w->MonitoredFenceValueArray[i]; }
   push_ctx(CIDX(w->hContext), it);
   return 0;
}
static NTSTATUS m_signal_cpu(D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU *c)
{
   pthread_mutex_lock(&gm);
   for (UINT i = 0; i < c->ObjectCount; i++) {
      int k = FIDX(c->ObjectHandleArray[i]);
      if (c->FenceValueArray[i] <= fences[k].val) { printf("MOCK: CPU signal does not raise the fence\n"); pthread_mutex_unlock(&gm); return STATUS_INVALID_PARAMETER; }
      fences[k].val = c->FenceValueArray[i];
      if (fences[k].queued < fences[k].val) fences[k].queued = fences[k].val;
   }
   check_cwaits();
   pthread_mutex_unlock(&gm);
   return 0;
}
static void work_add(item *it, int ring, uint64_t addr)
{
   int j = it->ns++;
   it->ring[j] = ring; it->dep_ring[j] = -1; it->dep_cnt[j] = 0;
   if ((addr >> 40) == 0xDE) { it->dep_ring[j] = (int)((addr >> 32) & 0xFF); it->dep_cnt[j] = addr & 0xFFFFFFFFu; }
}
static item *work_item_ring(int ring, uint64_t addr)
{
   item *it = calloc(1, sizeof(*it)); it->type = IT_WORK;
   work_add(it, ring, addr);
   return it;
}
static int multi_packets, multi_streams;
static NTSTATUS m_submit(D3DKMT_SUBMITCOMMAND *s)
{
   int c = CIDX(s->BroadcastContext[0]);
   if (c == 3) {   /* KlimtGpu 0.7.8 multi-stream context */
      const KGMS_PRIV *m = s->pPrivateDriverData;
      if (!m || s->PrivateDriverDataSize < 8 || m->Magic != KGMS_MAGIC || m->Count < 1 || m->Count > KGMS_MAX ||
          s->PrivateDriverDataSize < 8 + 16 * m->Count || s->Commands != m->E[0].Va) {
         printf("MOCK: bad multi packet\n"); errors++; return STATUS_INVALID_PARAMETER;
      }
      item *it = calloc(1, sizeof(*it)); it->type = IT_WORK;
      for (ULONG k = 0; k < m->Count; k++) {
         if (m->E[k].Cs >= NRING || (m->E[k].Size & 7) || !m->E[k].Size) { printf("MOCK: bad multi entry\n"); errors++; free(it); return STATUS_INVALID_PARAMETER; }
         work_add(it, (int)m->E[k].Cs, m->E[k].Va);
      }
      multi_packets++; multi_streams += (int)m->Count;
      push_ctx(c, it);
      return 0;
   }
   push_ctx(c, work_item_ring(c, s->Commands));
   return 0;
}
static NTSTATUS m_ok(void *p) { return 0; }
/* paging queue: fence 60, done by a thread of its own after paging_ms; allocations are plain numbers */
static int paging_ms = 20, allocs_live;
static volatile uint64_t pq_next;
static void *paging_thread(void *p)
{
   uint64_t v = (uint64_t)(uintptr_t)p;
   usleep(paging_ms * 1000);
   pthread_mutex_lock(&gm);
   if (fences[60].val < v) fences[60].val = v;
   check_cwaits();
   pthread_mutex_unlock(&gm);
   return NULL;
}
/* v0.15: allocations have memory behind them (Lock2), sizes above alloc_limit are refused; VA updates are kept */
static uint64_t alloc_limit; static struct { void *p; uint64_t size; } amem[256]; static int refused_allocs;
static NTSTATUS m_alloc(D3DKMT_CREATEALLOCATION *c)
{
   const KGAL_PRIV *pd = c->pAllocationInfo2[0].pPrivateDriverData; int k = __sync_add_and_fetch(&allocs_live, 1);
   if (alloc_limit && pd->Size > alloc_limit) { __sync_sub_and_fetch(&allocs_live, 1); refused_allocs++; return (NTSTATUS)0xC0000017; }
   c->pAllocationInfo2[0].hAllocation = 0x50000000u + (D3DKMT_HANDLE)k;
   if (k < 256 && alloc_limit) { amem[k].p = calloc(1, pd->Size); amem[k].size = pd->Size; }
   return 0;
}
static NTSTATUS m_lock2(D3DKMT_LOCK2 *l) { l->pData = amem[(l->hAllocation - 0x50000000u) & 255].p; return 0; }
static D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION last_va; static int va_updates, refuse_prot;
static NTSTATUS m_signal_cpu(D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU *s);
static NTSTATUS m_updateva(D3DKMT_UPDATEGPUVIRTUALADDRESS *u)
{
   D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU sg; D3DKMT_HANDLE h = u->hFenceObject; UINT64 v = u->FenceValue + 1;
   last_va = u->Operations[0]; va_updates++;
   if (refuse_prot && last_va.OperationType == D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP_PROTECT && last_va.MapProtect.DriverProtection) return (NTSTATUS)0xC000000D;
   memset(&sg, 0, sizeof(sg)); sg.hDevice = u->hDevice; sg.ObjectCount = 1; sg.ObjectHandleArray = &h; sg.FenceValueArray = &v;
   return m_signal_cpu(&sg);
}
static NTSTATUS m_free(D3DKMT_DESTROYALLOCATION2 *d) { __sync_sub_and_fetch(&allocs_live, 1); return 0; }
static NTSTATUS m_resident(D3DDDI_MAKERESIDENT *r)
{
   pthread_t t; r->PagingFenceValue = __sync_add_and_fetch(&pq_next, 1);
   pthread_create(&t, NULL, paging_thread, (void *)(uintptr_t)r->PagingFenceValue); pthread_detach(t);
   return 0x103;   /* STATUS_PENDING */
}

HMODULE LoadLibraryW(LPCWSTR n) { return (HMODULE)1; }
FARPROC GetProcAddress(HMODULE m, LPCSTR n)
{
   if (!strcmp(n, "D3DKMTCreateSynchronizationObject2")) return (FARPROC)m_create;
   if (!strcmp(n, "D3DKMTDestroySynchronizationObject")) return (FARPROC)m_destroy;
   if (!strcmp(n, "D3DKMTSignalSynchronizationObjectFromGpu")) return (FARPROC)m_signal_gpu;
   if (!strcmp(n, "D3DKMTWaitForSynchronizationObjectFromGpu")) return (FARPROC)m_wait_gpu;
   if (!strcmp(n, "D3DKMTSignalSynchronizationObjectFromCpu")) return (FARPROC)m_signal_cpu;
   if (!strcmp(n, "D3DKMTSubmitCommand")) return (FARPROC)m_submit;
   if (!strcmp(n, "D3DKMTWaitForSynchronizationObjectFromCpu")) return getenv("MOCK_NOWAITCPU") ? NULL : (FARPROC)m_wait_cpu;
   if (!strcmp(n, "D3DKMTGetDeviceState")) return (FARPROC)m_state;
   if (!strcmp(n, "D3DKMTCreateAllocation2")) return (FARPROC)m_alloc;
   if (!strcmp(n, "D3DKMTDestroyAllocation2")) return (FARPROC)m_free;
   if (!strcmp(n, "D3DKMTLock2")) return (FARPROC)m_lock2;
   if (!strcmp(n, "D3DKMTUpdateGpuVirtualAddress")) return (FARPROC)m_updateva;
   if (!strcmp(n, "D3DKMTMakeResident")) return (FARPROC)m_resident;
   return (FARPROC)m_ok;
}

/* ---------------- test */
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); errors++; } } while (0)
static int FD = KGDRM_FD_BASE;

static int submit(uint32_t group, struct drm_panthor_queue_submit *qs, uint32_t n)
{
   struct drm_panthor_group_submit g = { .group_handle = group,
      .queue_submits = { .stride = sizeof(*qs), .count = n, .array = (uintptr_t)qs } };
   return kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_GROUP_SUBMIT, &g);
}

/* ---------------- helpers of the v0.14 sections */
typedef struct { uint32_t h; uint64_t point; int ms; } late_signal;
static void *late_signal_fn(void *p)
{
   late_signal *l = p; usleep(l->ms * 1000);
   if (l->point) kgdrm_syncobj_timeline_signal(FD, &l->h, &l->point, 1); else kgdrm_syncobj_signal(FD, &l->h, 1);
   return NULL;
}
static void *unpause_fn(void *p) { usleep(5000); pthread_mutex_lock(&gm); gpu_pause = 0; pthread_mutex_unlock(&gm); return NULL; }
static volatile int bo_stop; static int bo_count;
static void *bo_loop(void *p)
{
   while (!bo_stop) {
      struct drm_panthor_bo_create c = { .size = 1 << 20 };
      int r = kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_BO_CREATE, &c);
      CHECK(r == 0 && c.handle, "bo create r=%d", r);
      CHECK(kgdrm_gem_close(FD, c.handle) == 0, "gem close");
      bo_count++;
   }
   return NULL;
}
static void *many_fn(void *p)
{
   uint32_t S; int r; long id = (long)p;
   CHECK(kgdrm_syncobj_create(FD, 0, &S) == 0, "create 16");
   for (int n = 0; n < 200; n++) {
      struct drm_panthor_sync_op so = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = S };
      struct drm_panthor_queue_submit a[2] = { { .queue_index = (uint32_t)(id % 3), .stream_size = 64, .stream_addr = 0x1000 }, { .queue_index = 0, .syncs = { .stride = sizeof(so), .count = 1, .array = (uintptr_t)&so } } };
      r = submit(1, a, 2); CHECK(r == 0, "16 submit r=%d", r);
      r = kgdrm_syncobj_wait(FD, &S, 1, kgdrm_time_ns() + 2000000000LL, 0, NULL); CHECK(r == 0, "16 wait %ld/%d r=%d", id, n, r);
      if (r) break;
      kgdrm_syncobj_reset(FD, &S, 1);
   }
   return NULL;
}

int main(void)
{
   pthread_t gt; pthread_create(&gt, NULL, gpu_thread, NULL);
   kg_init();
   kg_file *f = calloc(1, sizeof(*f));
   InitializeCriticalSection(&f->lock);
   InitializeCriticalSection(&f->mm_lock);
   InitializeConditionVariable(&f->submit_cv);
   f->refs = 1;
   f->hPq = 0x60000000; f->hPqSync = 0x40000000u + 0x40u * 60; fences[60].used = 1; f->pq_fence = &fences[60].val;
   g_fds[0].f = f;
   /* one group with 3 queues (= PanVK's 3 subqueues) */
   f->groups[0].used = 1; f->groups[0].nq = 3;
   f->groups[0].ctx[0] = 0x40000900; f->groups[0].ctx[1] = 0x40000a00; f->groups[0].ctx[2] = 0x40000b00;
   uint32_t G = 1, Q, F, T, U;
   int r;

   CHECK(kgdrm_syncobj_create(FD, 0, &Q) == 0, "create Q");
   /* 1. subqueue init: binary signal, wait, reset (panvk init_subqueue) */
   for (uint32_t sq = 0; sq < 3; sq++) {
      struct drm_panthor_sync_op so = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = Q };
      struct drm_panthor_queue_submit qs = { .queue_index = sq, .stream_size = 64, .stream_addr = 0x1000,
         .syncs = { .stride = sizeof(so), .count = 1, .array = (uintptr_t)&so } };
      r = submit(G, &qs, 1);
      CHECK(r == 0, "init submit %u r=%d", sq, r);
      r = kgdrm_syncobj_wait(FD, &Q, 1, kgdrm_time_ns() + 2000000000LL, 0, NULL);
      CHECK(r == 0, "init wait %u r=%d", sq, r);
      kgdrm_syncobj_reset(FD, &Q, 1);
   }
   CHECK(kgdrm_syncobj_create(FD, 0, &F) == 0, "create F");          /* VkFence (binary) */
   CHECK(kgdrm_syncobj_create(FD, 0, &T) == 0, "create T");          /* timeline semaphore */
   CHECK(kgdrm_syncobj_create(FD, DRM_SYNCOBJ_CREATE_SIGNALED, &U) == 0, "create U");  /* created signalled */
   { uint64_t pt = 0; kgdrm_syncobj_query(FD, &T, &pt, 1, 0); CHECK(pt == 0, "T query %llu", (unsigned long long)pt); }

   /* 2. 101 submits like vktest (first + 100 round trips); every 3rd also signals subqueue 1 */
   int64_t rt0 = kgdrm_time_ns();
   for (int i = 0; i < 101; i++) {
      struct drm_panthor_sync_op wop = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_WAIT,
                                         .handle = T, .timeline_value = (uint64_t)i };
      struct drm_panthor_sync_op sop[2] = {
         { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = Q, .timeline_value = 1 },
         { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = Q, .timeline_value = 2 } };
      int two = (i % 3) == 2;
      struct drm_panthor_queue_submit qs[5]; uint32_t n = 0;
      if (i) qs[n++] = (struct drm_panthor_queue_submit){ .queue_index = 0, .syncs = { .stride = sizeof(wop), .count = 1, .array = (uintptr_t)&wop } };
      qs[n++] = (struct drm_panthor_queue_submit){ .queue_index = 0, .stream_size = 64, .stream_addr = 0x2000 };
      if (two) qs[n++] = (struct drm_panthor_queue_submit){ .queue_index = 1, .stream_size = 64, .stream_addr = 0x3000 };
      qs[n++] = (struct drm_panthor_queue_submit){ .queue_index = 0, .syncs = { .stride = sizeof(sop[0]), .count = 1, .array = (uintptr_t)&sop[0] } };
      if (two) qs[n++] = (struct drm_panthor_queue_submit){ .queue_index = 1, .syncs = { .stride = sizeof(sop[1]), .count = 1, .array = (uintptr_t)&sop[1] } };
      r = submit(G, qs, n);
      CHECK(r == 0, "submit %d r=%d errno=%d", i, r, errno);
      if (r) break;
      /* process_signals: transfer point 0 of Q to the fence and to T(i+1); then reset Q */
      CHECK(kgdrm_syncobj_transfer(FD, F, 0, Q, 0, 0) == 0, "xfer F %d", i);
      CHECK(kgdrm_syncobj_transfer(FD, T, (uint64_t)i + 1, Q, 0, 0) == 0, "xfer T %d", i);
      kgdrm_syncobj_reset(FD, &Q, 1);
      /* vkWaitForFences + vkResetFences */
      r = kgdrm_syncobj_wait(FD, &F, 1, kgdrm_time_ns() + 3000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL);
      CHECK(r == 0, "fence wait %d r=%d", i, r);
      kgdrm_syncobj_reset(FD, &F, 1);
      /* fence must now read "unsignalled" (no fence) */
      r = kgdrm_syncobj_wait(FD, &F, 1, 0, 0, NULL);
      CHECK(r != 0, "fence still signalled after reset %d", i);
      uint64_t pt = (uint64_t)i + 1;
      r = kgdrm_syncobj_timeline_wait(FD, &T, &pt, 1, kgdrm_time_ns() + 3000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL);
      CHECK(r == 0, "T wait %d r=%d", i, r);
      kgdrm_syncobj_query(FD, &T, &pt, 1, 0);
      CHECK(pt == (uint64_t)i + 1, "T query %d -> %llu", i, (unsigned long long)pt);
   }
   printf("2. 101 submit + wait round trips: %.0f ms, %d Sleep calls\n", (kgdrm_time_ns() - rt0) / 1e6, sleeps);
   /* 3. Q after reset: timeline query starts over */
   { uint64_t pt = 7; kgdrm_syncobj_query(FD, &Q, &pt, 1, 0); CHECK(pt == 0, "Q query after reset %llu", (unsigned long long)pt); }
   /* 4. CPU timeline signal on a reset object + wait */
   {
      uint64_t one = 1, two = 2;
      CHECK(kgdrm_syncobj_timeline_signal(FD, &Q, &one, 1) == 0, "cpu tl signal");
      CHECK(kgdrm_syncobj_timeline_wait(FD, &Q, &one, 1, kgdrm_time_ns() + 1000000000LL, 0, NULL) == 0, "cpu tl wait");
      CHECK(kgdrm_syncobj_timeline_wait(FD, &Q, &two, 1, kgdrm_time_ns() + 20000000LL, 0, NULL) != 0, "pt 2 must not be signalled");
      kgdrm_syncobj_reset(FD, &Q, 1);
   }
   /* 5. transfer from a source that is reset right after (pending GPU work): dst must still signal */
   {
      struct drm_panthor_sync_op sop = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = Q, .timeline_value = 1 };
      struct drm_panthor_queue_submit qs[3] = {
         { .queue_index = 2, .stream_size = 64, .stream_addr = 0x4000 }, { .queue_index = 2, .stream_size = 64, .stream_addr = 0x4000 },
         { .queue_index = 2, .syncs = { .stride = sizeof(sop), .count = 1, .array = (uintptr_t)&sop } } };
      for (int k = 0; k < 20; k++) push_ctx(2, work_item_ring(2, 0x9000));   /* GPU busy ~6 ms */
      CHECK(submit(G, qs, 3) == 0, "late submit");
      CHECK(kgdrm_syncobj_transfer(FD, F, 0, Q, 0, 0) == 0, "late xfer");
      kgdrm_syncobj_reset(FD, &Q, 1);
      CHECK(kgdrm_syncobj_wait(FD, &F, 1, kgdrm_time_ns() + 2000000000LL, 0, NULL) == 0, "late fence wait (worker)");
      kgdrm_syncobj_reset(FD, &F, 1);
   }
   /* 6. async VM_BIND: wait on T(101) (done), signal a binary fence and a reset timeline */
   {
      f->vms[0].used = 1;
      struct drm_panthor_sync_op so[3] = {
         { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_WAIT, .handle = T, .timeline_value = 101 },
         { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = F },
         { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = Q, .timeline_value = 1 } };
      struct drm_panthor_vm_bind_op op = { .flags = 0x7 /* invalid type: kg_bind_ops refuses, result ignored */,
         .syncs = { .stride = sizeof(so[0]), .count = 3, .array = (uintptr_t)so } };
      struct drm_panthor_vm_bind vb = { .vm_id = 1, .flags = DRM_PANTHOR_VM_BIND_ASYNC,
         .ops = { .stride = sizeof(op), .count = 1, .array = (uintptr_t)&op } };
      r = kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_VM_BIND, &vb);
      CHECK(r == 0, "async bind r=%d", r);
      CHECK(kgdrm_syncobj_wait(FD, &F, 1, kgdrm_time_ns() + 2000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, NULL) == 0, "bind fence");
      uint64_t one = 1;
      CHECK(kgdrm_syncobj_timeline_wait(FD, &Q, &one, 1, kgdrm_time_ns() + 2000000000LL, 0, NULL) == 0, "bind tl signal");
      CHECK(kgdrm_syncobj_wait(FD, &U, 1, 0, 0, NULL) == 0, "created-signalled U");
   }
   /* 7. v0.11: vkcube-like loop.  Frame n: VT waits for present-done A (of frame n-1), FRAG waits INSIDE the
    *    GPU for this frame's VT stream, COMP; the three subqueues signal Q:1..3, then Q:0 -> render-done R
    *    and the frame fence F[n&1], Q reset.  Present: COMP waits R, runs the blit, signals A.  The app
    *    waits for F of frame n-2 before reusing it (2 frames in flight). */
   {
      int res[2];
      for (int mode = 0; mode < 2; mode++) {
         uint32_t A, R, FF[2];
         kgdrm_syncobj_reset(FD, &Q, 1);   /* section 6 left Q:1 signalled (PanVK resets after every submit) */
         g_opt.gpuwait = mode;   /* 0 = v0.11 default (CPU wait first), 1 = v0.10 behaviour */
         CHECK(kgdrm_syncobj_create(FD, 0, &A) == 0 && kgdrm_syncobj_create(FD, 0, &R) == 0 &&
               kgdrm_syncobj_create(FD, 0, &FF[0]) == 0 && kgdrm_syncobj_create(FD, 0, &FF[1]) == 0, "create 7");
         uint64_t vt_sub = ring_exec[0];
         pthread_mutex_lock(&gm); vt_sub = 0; for (uint64_t k = 0; k < node_n; k++) if (node[k].ring == 0) vt_sub++;
         for (item *it = cqh[0]; it; it = it->next) if (it->type == IT_WORK) vt_sub++;
         pthread_mutex_unlock(&gm);
         int n, ok = 1;
         struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
         for (n = 0; n < 200 && ok; n++) {
            uint32_t Fn = FF[n & 1];
            if (n >= 2) {
               r = kgdrm_syncobj_wait(FD, &Fn, 1, kgdrm_time_ns() + 3000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL);
               if (r) { ok = 0; break; }
               kgdrm_syncobj_reset(FD, &Fn, 1);
            }
            struct drm_panthor_sync_op wA = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_WAIT, .handle = A };
            struct drm_panthor_sync_op sq[3];
            for (int k = 0; k < 3; k++)
               sq[k] = (struct drm_panthor_sync_op){ .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL,
                                                     .handle = Q, .timeline_value = (uint64_t)k + 1 };
            vt_sub++;
            struct drm_panthor_queue_submit qs[7]; uint32_t m = 0;
            if (n) qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 0, .syncs = { .stride = sizeof(wA), .count = 1, .array = (uintptr_t)&wA } };
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 0, .stream_size = 64, .stream_addr = 0x1000 };
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 1, .stream_size = 64,
                                                         .stream_addr = (0xDEull << 40) | (0ull << 32) | vt_sub };
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 2, .stream_size = 64, .stream_addr = 0x3000 };
            for (int k = 0; k < 3; k++)
               qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = (uint32_t)k, .syncs = { .stride = sizeof(sq[0]), .count = 1, .array = (uintptr_t)&sq[k] } };
            r = submit(G, qs, m);
            if (r) { CHECK(0, "7 frame submit %d r=%d", n, r); ok = 0; break; }
            kgdrm_syncobj_transfer(FD, R, 0, Q, 0, 0);
            kgdrm_syncobj_transfer(FD, Fn, 0, Q, 0, 0);
            kgdrm_syncobj_reset(FD, &Q, 1);
            /* present */
            struct drm_panthor_sync_op wR = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_WAIT, .handle = R };
            struct drm_panthor_sync_op sA = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = A };
            struct drm_panthor_queue_submit ps[3] = {
               { .queue_index = 2, .syncs = { .stride = sizeof(wR), .count = 1, .array = (uintptr_t)&wR } },
               { .queue_index = 2, .stream_size = 64, .stream_addr = 0x5000 },
               { .queue_index = 2, .syncs = { .stride = sizeof(sA), .count = 1, .array = (uintptr_t)&sA } } };
            r = submit(G, ps, 3);
            if (r) { CHECK(0, "7 present submit %d r=%d", n, r); ok = 0; break; }
         }
         clock_gettime(CLOCK_MONOTONIC, &t1);
         res[mode] = ok;
         printf("7. vkcube-like loop, %s: %s after %d frames (%.0f ms)\n", mode ? "GPU waits only (v0.10)" : "CPU wait first (v0.11)",
                ok ? "finished" : "HUNG", n, (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
         if (!ok) {
            pthread_mutex_lock(&gm);
            uint64_t k = node_retired;
            printf("   node: %llu submitted, %llu retired; oldest unretired ring %d dep ring %d count %llu (ring done %llu)\n",
                   (unsigned long long)node_n, (unsigned long long)node_retired, node[k].ring, node[k].dep_ring,
                   (unsigned long long)node[k].dep_cnt, node[k].dep_ring >= 0 ? (unsigned long long)ring_exec[node[k].dep_ring] : 0ull);
            for (int c = 0; c < NCTX; c++) printf("   ctx %d queue head: %s\n", c, cqh[c] ? (cqh[c]->type == IT_WAIT ? "GPU WAIT (held)" : "other") : "empty");
            pthread_mutex_unlock(&gm);
         }
      }
      CHECK(res[0], "7: CPU-wait mode must not hang");
      CHECK(!res[1], "7: the mock should reproduce the v0.10 hang with GPU waits only");
   }
   /* 8. v0.13: Minecraft-like submits.  Each frame: VT stream, FRAG stream that waits INSIDE the GPU for the
    *    COMP stream of the same submit (listed after it, like PanVK's VT, FRAG, COMP order), COMP stream;
    *    Q:1..3, transfer to the frame fence.  The app queues two frames before the node runs (gpu_pause). */
   {
      int res[2];
      for (int mode = 0; mode < 2; mode++) {   /* 0 = per-queue path (v0.11), 1 = multi-stream (v0.13) */
         uint32_t FF[2];
         /* drain the node first */
         for (int k = 0; k < 2000; k++) { pthread_mutex_lock(&gm); int idle = node_retired == node_n && !cqh[0] && !cqh[1] && !cqh[2] && !cqh[3]; pthread_mutex_unlock(&gm); if (idle) break; usleep(1000); }
         pthread_mutex_lock(&gm);
         if (node_retired != node_n) {   /* previous hang: drop it (TDR) */
            for (uint64_t k = node_retired; k < node_n; k++) node[k].executed = 1;
            node_retired = node_n;
            for (int c = 0; c < NCTX; c++) { while (cqh[c]) { item *it = cqh[c]; cqh[c] = it->next; if (it->type != IT_SIGNAL) free(it); else { it->next = sigs; sigs = it; it->after = 0; } } cqt[c] = NULL; }
         }
         uint64_t comp_sub = 0;
         for (uint64_t k = 0; k < node_n; k++) if (node[k].ring == 2) comp_sub++;
         pthread_mutex_unlock(&gm);
         g_opt.gpuwait = 0;
         f->multi_off = 0;
         f->groups[0].mctx = mode ? 0x40000c00 : 0;
         kgdrm_syncobj_reset(FD, &Q, 1);
         CHECK(kgdrm_syncobj_create(FD, 0, &FF[0]) == 0 && kgdrm_syncobj_create(FD, 0, &FF[1]) == 0, "create 8");
         int n, ok = 1;
         int mp0 = multi_packets;
         struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
         for (n = 0; n < 200 && ok; n++) {
            uint32_t Fn = FF[n & 1];
            if ((n & 1) == 0) {
               if (n >= 2) {
                  pthread_mutex_lock(&gm); gpu_pause = 0; pthread_mutex_unlock(&gm);
                  for (int k = 0; k < 2; k++) {
                     uint32_t Fk = FF[k];
                     r = kgdrm_syncobj_wait(FD, &Fk, 1, kgdrm_time_ns() + 1000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL);
                     if (r) { ok = 0; break; }
                     kgdrm_syncobj_reset(FD, &Fk, 1);
                  }
                  if (!ok) break;
               }
               pthread_mutex_lock(&gm); gpu_pause = 1; pthread_mutex_unlock(&gm);   /* queue two frames */
            }
            struct drm_panthor_sync_op sq[3];
            for (int k = 0; k < 3; k++)
               sq[k] = (struct drm_panthor_sync_op){ .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL,
                                                     .handle = Q, .timeline_value = (uint64_t)k + 1 };
            comp_sub++;
            struct drm_panthor_queue_submit qs[6]; uint32_t m = 0;
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 0, .stream_size = 64, .stream_addr = 0x1000 };
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 1, .stream_size = 64,
                                                         .stream_addr = (0xDEull << 40) | (2ull << 32) | comp_sub };
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 2, .stream_size = 64, .stream_addr = 0x3000 };
            for (int k = 0; k < 3; k++)
               qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = (uint32_t)k, .syncs = { .stride = sizeof(sq[0]), .count = 1, .array = (uintptr_t)&sq[k] } };
            r = submit(G, qs, m);
            if (r) { CHECK(0, "8 frame submit %d r=%d", n, r); ok = 0; break; }
            kgdrm_syncobj_transfer(FD, Fn, 0, Q, 0, 0);
            kgdrm_syncobj_reset(FD, &Q, 1);
         }
         pthread_mutex_lock(&gm); gpu_pause = 0; pthread_mutex_unlock(&gm);
         if (ok) {
            for (int k = 0; k < 2 && ok; k++) {
               uint32_t Fk = FF[k];
               if (kgdrm_syncobj_wait(FD, &Fk, 1, kgdrm_time_ns() + 1000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL)) ok = 0;
            }
         }
         clock_gettime(CLOCK_MONOTONIC, &t1);
         res[mode] = ok;
         printf("8. Minecraft-like (FRAG waits for COMP of the same submit), %s: %s after %d frames (%.0f ms, %d multi packets)\n",
                mode ? "multi-stream packets (v0.13)" : "per-queue packets (v0.11)", ok ? "finished" : "HUNG", n,
                (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6, multi_packets - mp0);
         if (!ok) {
            pthread_mutex_lock(&gm);
            uint64_t k = node_retired;
            printf("   node: %llu streams submitted, %llu retired, %llu packets in flight; oldest unretired ring %d waits ring %d count %llu (ring done %llu)\n",
                   (unsigned long long)node_n, (unsigned long long)node_retired, (unsigned long long)inflight_pkts(), node[k].ring, node[k].dep_ring,
                   (unsigned long long)node[k].dep_cnt, node[k].dep_ring >= 0 ? (unsigned long long)ring_exec[node[k].dep_ring] : 0ull);
            for (int c = 0; c < NCTX; c++) printf("   ctx %d queue head: %s\n", c, cqh[c] ? (cqh[c]->type == IT_WAIT ? "GPU WAIT" : cqh[c]->type == IT_WORK ? "WORK (held by the depth limit)" : "SIGNAL") : "empty");
            pthread_mutex_unlock(&gm);
         }
      }
      CHECK(!res[0], "8: the mock should reproduce the Minecraft hang on the per-queue path");
      CHECK(res[1], "8: the multi-stream path must not hang");
   }
   /* 9. v0.13: section 7's vkcube loop on the multi-stream path, CPU-wait and GPU-wait modes */
   {
      for (int k = 0; k < 2000; k++) { pthread_mutex_lock(&gm); int idle = node_retired == node_n; pthread_mutex_unlock(&gm); if (idle) break; usleep(1000); }
      for (int mode = 0; mode < 2; mode++) {
         uint32_t A, R, FF[2];
         f->groups[0].mctx = 0x40000c00; f->multi_off = 0;
         kgdrm_syncobj_reset(FD, &Q, 1);
         g_opt.gpuwait = mode;
         CHECK(kgdrm_syncobj_create(FD, 0, &A) == 0 && kgdrm_syncobj_create(FD, 0, &R) == 0 &&
               kgdrm_syncobj_create(FD, 0, &FF[0]) == 0 && kgdrm_syncobj_create(FD, 0, &FF[1]) == 0, "create 9");
         uint64_t vt_sub = 0;
         pthread_mutex_lock(&gm); for (uint64_t k = 0; k < node_n; k++) if (node[k].ring == 0) vt_sub++; pthread_mutex_unlock(&gm);
         int n, ok = 1;
         struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
         for (n = 0; n < 200 && ok; n++) {
            uint32_t Fn = FF[n & 1];
            if (n >= 2) {
               r = kgdrm_syncobj_wait(FD, &Fn, 1, kgdrm_time_ns() + 1000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL);
               if (r) { ok = 0; break; }
               kgdrm_syncobj_reset(FD, &Fn, 1);
            }
            struct drm_panthor_sync_op wA = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_WAIT, .handle = A };
            struct drm_panthor_sync_op sq[3];
            for (int k = 0; k < 3; k++)
               sq[k] = (struct drm_panthor_sync_op){ .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL,
                                                     .handle = Q, .timeline_value = (uint64_t)k + 1 };
            vt_sub++;
            struct drm_panthor_queue_submit qs[7]; uint32_t m = 0;
            if (n) qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 0, .syncs = { .stride = sizeof(wA), .count = 1, .array = (uintptr_t)&wA } };
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 0, .stream_size = 64, .stream_addr = 0x1000 };
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 1, .stream_size = 64,
                                                         .stream_addr = (0xDEull << 40) | (0ull << 32) | vt_sub };
            qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = 2, .stream_size = 64, .stream_addr = 0x3000 };
            for (int k = 0; k < 3; k++)
               qs[m++] = (struct drm_panthor_queue_submit){ .queue_index = (uint32_t)k, .syncs = { .stride = sizeof(sq[0]), .count = 1, .array = (uintptr_t)&sq[k] } };
            r = submit(G, qs, m);
            if (r) { CHECK(0, "9 frame submit %d r=%d", n, r); ok = 0; break; }
            kgdrm_syncobj_transfer(FD, R, 0, Q, 0, 0);
            kgdrm_syncobj_transfer(FD, Fn, 0, Q, 0, 0);
            kgdrm_syncobj_reset(FD, &Q, 1);
            struct drm_panthor_sync_op wR = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_WAIT, .handle = R };
            struct drm_panthor_sync_op sA = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = A };
            struct drm_panthor_queue_submit ps[3] = {
               { .queue_index = 2, .syncs = { .stride = sizeof(wR), .count = 1, .array = (uintptr_t)&wR } },
               { .queue_index = 2, .stream_size = 64, .stream_addr = 0x5000 },
               { .queue_index = 2, .syncs = { .stride = sizeof(sA), .count = 1, .array = (uintptr_t)&sA } } };
            r = submit(G, ps, 3);
            if (r) { CHECK(0, "9 present submit %d r=%d", n, r); ok = 0; break; }
         }
         clock_gettime(CLOCK_MONOTONIC, &t1);
         printf("9. vkcube-like loop on multi-stream packets, %s: %s after %d frames (%.0f ms)\n", mode ? "GPU waits only" : "CPU wait first",
                ok ? "finished" : "HUNG", n, (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
         CHECK(ok, "9: multi-stream vkcube loop must not hang (mode %d)", mode);
      }
   }

   /* ---- v0.14 sections ---- */
   for (int k = 0; k < 2000; k++) { pthread_mutex_lock(&gm); int idle = node_retired == node_n; pthread_mutex_unlock(&gm); if (idle) break; usleep(1000); }
   f->groups[0].mctx = 0x40000c00; f->multi_off = 0; g_opt.gpuwait = -1; g_opt.poll = 0; g_missed = 0;
   kgdrm_syncobj_reset(FD, &Q, 1);
   {  /* 10. any / all / timeout */
      uint32_t X[3];
      for (int i = 0; i < 3; i++) CHECK(kgdrm_syncobj_create(FD, 0, &X[i]) == 0, "create 10");
      uint64_t pts[3] = { 5, 6, 7 }, one6 = 6;
      int64_t t = kgdrm_time_ns();
      r = kgdrm_syncobj_timeline_wait(FD, X, pts, 3, t + 20000000, 0, NULL);
      double ms = (kgdrm_time_ns() - t) / 1e6;
      CHECK(r == -ETIME && ms >= 19 && ms < 60, "10 timeout r=%d %.1f ms", r, ms);
      late_signal ls = { X[1], 6, 8 };
      pthread_t th; pthread_create(&th, NULL, late_signal_fn, &ls);
      uint32_t first = 99; t = kgdrm_time_ns();
      r = kgdrm_syncobj_timeline_wait(FD, X, pts, 3, t + 2000000000LL, 0, &first);
      ms = (kgdrm_time_ns() - t) / 1e6;
      CHECK(r == 0 && first == 1 && ms >= 7 && ms < 30, "10 any r=%d first=%u %.1f ms", r, first, ms);
      pthread_join(th, NULL);
      r = kgdrm_syncobj_timeline_wait(FD, X, pts, 3, kgdrm_time_ns() + 20000000, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL);
      CHECK(r == -ETIME, "10 all must time out r=%d", r);
      r = kgdrm_syncobj_timeline_wait(FD, &X[1], &one6, 1, 0, 0, NULL);
      CHECK(r == 0, "10 zero timeout on a signalled point r=%d", r);
      printf("10. any / all / timeout: ok so far, event registrations %d, still registered %d\n", cpu_wait_calls, cwait_live);
      for (int i = 0; i < 3; i++) { uint64_t p = 50; kgdrm_syncobj_timeline_signal(FD, &X[i], &p, 1); }
   }
   {  /* 11. WAIT_FOR_SUBMIT: the fence is submitted by another thread later */
      uint32_t S; CHECK(kgdrm_syncobj_create(FD, 0, &S) == 0, "create 11");
      late_signal ls = { S, 0, 10 };
      pthread_t th; pthread_create(&th, NULL, late_signal_fn, &ls);
      int64_t t = kgdrm_time_ns();
      r = kgdrm_syncobj_wait(FD, &S, 1, t + 2000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, NULL);
      double ms = (kgdrm_time_ns() - t) / 1e6;
      CHECK(r == 0 && ms < 40, "11 r=%d %.1f ms", r, ms);
      pthread_join(th, NULL);
      printf("11. fence submitted 10 ms later by another thread: waited %.1f ms\n", ms);
   }
   {  /* 14. frame loop on multi-stream packets: no threads, no CPU waits in submits, transfers queued to the GPU */
      uint32_t R, FF[2]; int t0 = threads_made, w0;
      CHECK(kgdrm_syncobj_create(FD, 0, &R) == 0 && kgdrm_syncobj_create(FD, 0, &FF[0]) == 0 && kgdrm_syncobj_create(FD, 0, &FF[1]) == 0, "create 14");
      w0 = cpu_wait_calls;
      int64_t t = kgdrm_time_ns(), worst = 0;
      for (int n = 0; n < 300; n++) {
         uint32_t Fn = FF[n & 1];
         if (n >= 2) { r = kgdrm_syncobj_wait(FD, &Fn, 1, kgdrm_time_ns() + 1000000000LL, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL); CHECK(r == 0, "14 fence %d", n); if (r) break; kgdrm_syncobj_reset(FD, &Fn, 1); }
         struct drm_panthor_sync_op wR = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_WAIT, .handle = R };
         struct drm_panthor_sync_op sQ = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_TIMELINE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = Q, .timeline_value = 1 };
         struct drm_panthor_queue_submit a[3] = { { .queue_index = 0, .stream_size = 64, .stream_addr = 0x1000 }, { .queue_index = 1, .stream_size = 64, .stream_addr = 0x3000 },
            { .queue_index = 0, .syncs = { .stride = sizeof(sQ), .count = 1, .array = (uintptr_t)&sQ } } };
         struct drm_panthor_queue_submit b[3] = { { .queue_index = 2, .syncs = { .stride = sizeof(wR), .count = 1, .array = (uintptr_t)&wR } },
            { .queue_index = 2, .stream_size = 64, .stream_addr = 0x5000 }, { .queue_index = 2, .syncs = { .stride = sizeof(sQ), .count = 1, .array = (uintptr_t)&sQ } } };
         int64_t s0 = kgdrm_time_ns();
         r = submit(G, a, 3); CHECK(r == 0, "14 submit a %d", n);
         kgdrm_syncobj_transfer(FD, R, 0, Q, 0, 0); kgdrm_syncobj_reset(FD, &Q, 1);
         r = submit(G, b, 3); CHECK(r == 0, "14 submit b %d", n);
         kgdrm_syncobj_transfer(FD, Fn, 0, Q, 0, 0); kgdrm_syncobj_reset(FD, &Q, 1);
         s0 = kgdrm_time_ns() - s0; if (s0 > worst) worst = s0;
      }
      printf("14. 300 frames (render + present submit): %.0f ms, slowest pair of submits %.2f ms, new threads %d, event waits %d\n",
             (kgdrm_time_ns() - t) / 1e6, worst / 1e6, threads_made - t0, cpu_wait_calls - w0);
      CHECK(threads_made == t0, "14: transfers must not create threads");
      for (int k = 0; k < 2; k++) CHECK(kgdrm_syncobj_wait(FD, &FF[k], 1, kgdrm_time_ns() + 1000000000LL, 0, NULL) == 0, "14 end");
   }
   {  /* 15. submits go on while another thread creates and frees buffers (20 ms each) */
      pthread_t th; bo_stop = 0; pthread_create(&th, NULL, bo_loop, NULL);
      int64_t worst = 0, t = kgdrm_time_ns(); int n = 0;
      while (kgdrm_time_ns() - t < 400000000LL) {
         struct drm_panthor_queue_submit a = { .queue_index = 0, .stream_size = 64, .stream_addr = 0x1000 };
         int64_t s0 = kgdrm_time_ns(); r = submit(G, &a, 1); s0 = kgdrm_time_ns() - s0; CHECK(r == 0, "15 submit");
         if (s0 > worst) worst = s0;
         n++; usleep(1000);
      }
      bo_stop = 1; pthread_join(th, NULL);
      printf("15. %d submits beside %d buffer creations of 20 ms: slowest submit %.2f ms, buffers left %d\n", n, bo_count, worst / 1e6, allocs_live);
      CHECK(worst < 10000000, "15: a submit was blocked by a buffer creation (%.1f ms)", worst / 1e6);
      CHECK(allocs_live == 0, "15: buffers leaked");
   }
   {  /* 16. four threads waiting and signalling at once */
      pthread_t th[4]; int64_t t = kgdrm_time_ns();
      for (long k = 0; k < 4; k++) pthread_create(&th[k], NULL, many_fn, (void *)k);
      for (int k = 0; k < 4; k++) pthread_join(th[k], NULL);
      printf("16. 4 threads x 200 submit + wait: %.0f ms\n", (kgdrm_time_ns() - t) / 1e6);
   }
   if (!getenv("MOCK_NOWAITCPU")) {  /* 12. events never arrive: still correct, then the timer takes over */
      uint32_t S; CHECK(kgdrm_syncobj_create(FD, 0, &S) == 0, "create 12");
      drop_events = 1; g_missed = 0;
      double tm[6];
      for (int k = 0; k < 6; k++) {
         late_signal ls = { S, 0, 5 };
         pthread_t th; kgdrm_syncobj_reset(FD, &S, 1);
         struct drm_panthor_sync_op so = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = S };
         struct drm_panthor_queue_submit a[2] = { { .queue_index = 0, .stream_size = 64, .stream_addr = 0x1000 }, { .queue_index = 0, .syncs = { .stride = sizeof(so), .count = 1, .array = (uintptr_t)&so } } };
         (void)ls; (void)th;
         pthread_mutex_lock(&gm); gpu_pause = 1; pthread_mutex_unlock(&gm);
         CHECK(submit(G, a, 2) == 0, "12 submit");
         pthread_create(&th, NULL, unpause_fn, NULL);
         int64_t t = kgdrm_time_ns();
         r = kgdrm_syncobj_wait(FD, &S, 1, t + 3000000000LL, 0, NULL);
         tm[k] = (kgdrm_time_ns() - t) / 1e6;
         pthread_join(th, NULL);
         CHECK(r == 0, "12 wait %d r=%d", k, r);
      }
      printf("12. events lost: waits took %.0f %.0f %.0f %.0f %.0f %.0f ms, poll mode %d\n", tm[0], tm[1], tm[2], tm[3], tm[4], tm[5], g_opt.poll);
      CHECK(g_opt.poll == 1 && tm[5] < 40, "12: must switch to the timer");
      drop_events = 0; g_opt.poll = 0; g_missed = 0;
   }
   {  /* 13. GPU reset: a wait for work that never finishes ends, the group reports a fatal state */
      uint32_t S; CHECK(kgdrm_syncobj_create(FD, 0, &S) == 0, "create 13");
      struct drm_panthor_sync_op so = { .flags = DRM_PANTHOR_SYNC_OP_HANDLE_TYPE_SYNCOBJ | DRM_PANTHOR_SYNC_OP_SIGNAL, .handle = S };
      struct drm_panthor_queue_submit a[2] = { { .queue_index = 0, .stream_size = 64, .stream_addr = 0x1000 }, { .queue_index = 0, .syncs = { .stride = sizeof(so), .count = 1, .array = (uintptr_t)&so } } };
      pthread_mutex_lock(&gm); gpu_pause = 1; pthread_mutex_unlock(&gm);
      CHECK(submit(G, a, 2) == 0, "13 submit");
      dev_state = 2;
      int64_t t = kgdrm_time_ns();
      r = kgdrm_syncobj_wait(FD, &S, 1, INT64_MAX, 0, NULL);
      double ms = (kgdrm_time_ns() - t) / 1e6;
      struct drm_panthor_group_get_state gs = { .group_handle = G };
      int r2 = kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_GROUP_GET_STATE, &gs);
      printf("13. device lost: wait returned %d after %.0f ms, group state 0x%x\n", r, ms, gs.state);
      CHECK(r == 0 && r2 == 0 && gs.state != 0 && ms > 900 && ms < 1600, "13");
      dev_state = 1; f->lost = 0;
      pthread_mutex_lock(&gm); gpu_pause = 0; pthread_mutex_unlock(&gm);
      CHECK(kgdrm_syncobj_wait(FD, &S, 1, kgdrm_time_ns() + 1000000000LL, 0, NULL) == 0, "13 afterwards");
   }
   {  /* 18. v0.16: which way indirect draws get their first instance: variable, file, default */
      extern const char *mock_file; const char *was = getenv("KGDRM_INSTANCE");
      unsetenv("KGDRM_INSTANCE"); mock_file = NULL; CHECK(kgdrm_instance_mode() == 1, "18 default");
      static const struct { const char *t; int want; } M[] = { { "2\r\n", 2 }, { "0", 0 }, { "1\r\n", 1 }, { "", 1 }, { "x", 1 }, { "7", 1 } };
      for (unsigned i = 0; i < sizeof(M) / sizeof(M[0]); i++) { mock_file = M[i].t; CHECK(kgdrm_instance_mode() == M[i].want, "18 file \"%s\"", M[i].t); }
      mock_file = "2"; setenv("KGDRM_INSTANCE", "0", 1); CHECK(kgdrm_instance_mode() == 0, "18 variable wins");
      setenv("KGDRM_INSTANCE", "9", 1); CHECK(kgdrm_instance_mode() == 2, "18 nonsense in the variable: file");
      unsetenv("KGDRM_INSTANCE"); if (was) setenv("KGDRM_INSTANCE", was, 1); mock_file = NULL;
      CHECK(files_open == 0, "18: %d files left open", files_open);
      printf("18. instance_mode: default, 6 files, variable\n");
   }
   {  /* 17. v0.15: tiler heap with every chunk, the chain is right, less memory -> fewer chunks; uncached marking */
      static const struct { uint64_t limit; uint32_t want; int opt; } T[] = { { 1ull << 30, 128, 0 }, { 40u << 20, 16, 0 }, { 11u << 20, 5, 0 },
         { 1ull << 30, 24, 24 }, { 1ull << 30, 5, 2 } };
      kg_vm *v = &f->vms[1]; uint32_t S; int live = allocs_live;
      CHECK(kgdrm_syncobj_create(FD, 0, &S) == 0, "create 17");
      memset(v, 0, sizeof(*v)); v->used = 1; v->fence = S; v->bindctx = 1; v->kva_base = v->kva_next = 0x700000000ull; v->kva_size = 1ull << 32;
      f->drv_version = 0x910; f->gi.L2Features = 0x08130306;
      for (int t = 0; t < 5; t++) {
         struct drm_panthor_tiler_heap_create h = { .vm_id = 2, .initial_chunk_count = 5, .chunk_size = 2u << 20, .max_chunks = 64, .target_in_flight = 65535 };
         alloc_limit = T[t].limit; g_opt.heap_chunks = T[t].opt;
         r = kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_TILER_HEAP_CREATE, &h);
         CHECK(r == 0, "17 heap create %d r=%d", t, r);
         kg_heap *hp = &f->heaps[h.handle - 1]; uint8_t *cpu = kg_bo_get(f, hp->chunk_bo)->map; uint64_t va = h.first_heap_chunk_gpu_va; uint32_t n = 0;
         while (va) {
            CHECK(va >= hp->chunk_va && va + (2u << 20) <= hp->chunk_va + hp->chunk_bytes && !(va & 0xFFF), "17 chunk outside");
            uint64_t next = *(uint64_t *)(cpu + (va - hp->chunk_va)); n++;
            CHECK(next == 0 || (next & 0xFFF) == (2u << 20) >> 12, "17 chunk size field"); va = next & ~0xFFFull; if (n > 300) break;
         }
         CHECK(n == T[t].want, "17 heap %d has %u chunks, want %u", t, n, T[t].want);
         struct drm_panthor_tiler_heap_destroy d = { .handle = h.handle };
         CHECK(kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_TILER_HEAP_DESTROY, &d) == 0, "17 destroy");
      }
      {  /* v0.16: only the first heap is twice as big */
         struct drm_panthor_tiler_heap_create a = { .vm_id = 2, .initial_chunk_count = 5, .chunk_size = 2u << 20, .max_chunks = 64, .target_in_flight = 65535 }, b = a;
         alloc_limit = 1ull << 30; g_opt.heap_chunks = 0;
         CHECK(!kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_TILER_HEAP_CREATE, &a) && !kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_TILER_HEAP_CREATE, &b), "17 two heaps");
         CHECK(f->heaps[a.handle - 1].chunk_bytes == 256u << 20 && f->heaps[b.handle - 1].chunk_bytes == 128u << 20, "17 heap sizes");
         struct drm_panthor_tiler_heap_destroy d = { .handle = a.handle }; CHECK(!kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_TILER_HEAP_DESTROY, &d), "17 destroy a");
         d.handle = b.handle; CHECK(!kgdrm_ioctl(FD, DRM_IOCTL_PANTHOR_TILER_HEAP_DESTROY, &d), "17 destroy b");
      }
      CHECK(allocs_live == live, "17: %d buffers leaked", allocs_live - live);
      printf("17. tiler heaps: 128 / 16 / 5 chunks with much / 40 MB / 11 MB of memory, %d refused allocations\n", refused_allocs);
      g_opt.heap_chunks = 0; alloc_limit = 1ull << 30;
      struct drm_panthor_bo_create bc = { .size = 65536 }; CHECK(kg_bo_create(f, &bc) == 0, "17 bo");
      struct drm_panthor_vm_bind_op op = { .flags = DRM_PANTHOR_VM_BIND_OP_TYPE_MAP | DRM_PANTHOR_VM_BIND_OP_MAP_UNCACHED | DRM_PANTHOR_VM_BIND_OP_MAP_NOEXEC, .bo_handle = bc.handle, .va = 0x10000000, .size = 65536 };
      EnterCriticalSection(&f->mm_lock); EnterCriticalSection(&f->lock);
      CHECK(kg_bind_ops(f, v, &op) == 0 && last_va.MapProtect.DriverProtection == 1, "17 uncached mark");
      op.flags &= ~DRM_PANTHOR_VM_BIND_OP_MAP_UNCACHED; CHECK(kg_bind_ops(f, v, &op) == 0 && last_va.MapProtect.DriverProtection == 0, "17 cached");
      op.flags |= DRM_PANTHOR_VM_BIND_OP_MAP_UNCACHED; refuse_prot = 1; CHECK(kg_bind_ops(f, v, &op) == 0 && last_va.MapProtect.DriverProtection == 0 && g_no_prot, "17 refused mark");
      refuse_prot = 0; g_no_prot = 0; f->drv_version = 0x900; CHECK(kg_bind_ops(f, v, &op) == 0 && last_va.MapProtect.DriverProtection == 0, "17 old driver");
      LeaveCriticalSection(&f->lock); LeaveCriticalSection(&f->mm_lock);
   }
   usleep(20000);
   printf("multi packets %d (%d streams)\n", multi_packets, multi_streams);
   printf("gpu signals %d, invalid-value refusals %d, Q base %llu point %llu fence %llu\n", gpu_signals, invalid_value,
          (unsigned long long)f->sobjs[Q - 1].base, (unsigned long long)f->sobjs[Q - 1].point, (unsigned long long)*f->sobjs[Q - 1].cpu);
   printf("%s (%d errors)\n", errors ? "TEST FAIL" : "TEST PASS", errors);
   return errors != 0;
}
