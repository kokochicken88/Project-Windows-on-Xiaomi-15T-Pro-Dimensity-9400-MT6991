/*
 * kgperf.c - per-second performance log (pIMP, panvk-win v0.14).  See kgperf.h.
 * The writer thread only lives while a swapchain exists: the Vulkan loader may unload this DLL later.
 *
 * Copyright (c) 2026 Ko_KO_CHICKEN
 * SPDX-License-Identifier: MIT
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kgdrm.h"
#include "kgperf.h"

volatile long kgperf_on;

static struct {
   volatile LONG64 n, ns, max;
} g_c[KGP_COUNT];

static struct {
   SRWLOCK       lock;                /* open / close */
   int           users;
   HANDLE        thread, stop;
   FILE         *file;
   volatile LONG cores[64];           /* frames handed over while running on this CPU core */
   volatile LONG size;                /* width << 16 | height of the last frame */
   volatile LONG render_tid;
   HANDLE        render;              /* thread that presents (writer + frame, under rlock) */
   SRWLOCK       rlock;
   volatile LONG64 last_frame;
   SRWLOCK       tlock;               /* v0.16: the GPU's timestamps */
   volatile uint64_t *times;
   unsigned      slots;
   double        tick_ns;
} g = { .lock = SRWLOCK_INIT, .rlock = SRWLOCK_INIT, .tlock = SRWLOCK_INIT };

void
kgperf_event(int id, int64_t ns)
{
   LONG64 m;

   if (!kgperf_on || id < 0 || id >= KGP_COUNT)
      return;
   InterlockedIncrement64(&g_c[id].n);
   InterlockedExchangeAdd64(&g_c[id].ns, ns);
   m = g_c[id].max;
   while (ns > m) {
      LONG64 o = InterlockedCompareExchange64(&g_c[id].max, ns, m);
      if (o == m)
         break;
      m = o;
   }
}

void
kgperf_add(int id, int64_t n)
{
   if (!kgperf_on || id < 0 || id >= KGP_COUNT)
      return;
   InterlockedExchangeAdd64(&g_c[id].n, n);
}

void
kgperf_gpu_times(uint64_t *times, unsigned slots, double ns)
{
   AcquireSRWLockExclusive(&g.tlock);
   if (!g.times) {                    /* a second device in the same program is not measured */
      g.times = times;
      g.slots = slots;
      g.tick_ns = ns;
   }
   ReleaseSRWLockExclusive(&g.tlock);
}

void
kgperf_gpu_times_end(uint64_t *times)
{
   AcquireSRWLockExclusive(&g.tlock);
   if (g.times == times)
      g.times = NULL;
   ReleaseSRWLockExclusive(&g.tlock);
}

typedef struct { uint64_t a, b; } span;

static int
by_start(const void *x, const void *y)
{
   const span *p = x, *q = y;
   return p->a < q->a ? -1 : p->a > q->a;
}

/* Time (ms) during which at least one render pass had geometry in the works, from the passes finished since
 * the last call; -1 = unknown. */
static double
vertex_ms(span *s)
{
   unsigned n = 0;
   uint64_t sum = 0, end = 0;
   double r = -1;

   if (!s)
      return -1;
   AcquireSRWLockShared(&g.tlock);
   if (g.times && g.tick_ns > 0) {
      for (unsigned i = 0; i < g.slots; i++) {
         uint64_t a = g.times[2 * i], b = g.times[2 * i + 1];
         if (!a || !b)
            continue;
         g.times[2 * i + 1] = 0;
         g.times[2 * i] = 0;
         if (b > a && (double)(b - a) * g.tick_ns < 2e9)
            s[n++] = (span){ a, b };
      }
      qsort(s, n, sizeof(*s), by_start);
      for (unsigned i = 0; i < n; i++) {
         uint64_t a = s[i].a > end ? s[i].a : end;
         if (s[i].b > a) {
            sum += s[i].b - a;
            end = s[i].b;
         }
      }
      r = (double)sum * g.tick_ns / 1e6;
   }
   ReleaseSRWLockShared(&g.tlock);
   return r;
}

static volatile LONG g_presenter[16];

void
kgperf_presenter(int on)
{
   LONG me = (LONG)GetCurrentThreadId();

   for (int i = 0; i < 16; i++)
      if (InterlockedCompareExchange(&g_presenter[i], on ? me : 0, on ? 0 : me) == (on ? 0 : me))
         return;
}

int
kgperf_is_presenter(void)
{
   LONG me = (LONG)GetCurrentThreadId();

   for (int i = 0; i < 16; i++)
      if (g_presenter[i] == me)
         return 1;
   return 0;
}

void
kgperf_frame(uint32_t width, uint32_t height)
{
   int64_t now, last;
   DWORD tid, cpu;

   if (!kgperf_on)
      return;
   now = kgdrm_time_ns();
   last = InterlockedExchange64(&g.last_frame, now);
   if (last && now > last && now - last < INT64_C(5000000000))
      kgperf_event(KGP_FRAME, now - last);
   cpu = GetCurrentProcessorNumber();
   if (cpu < 64)
      InterlockedIncrement(&g.cores[cpu]);
   InterlockedExchange(&g.size, (LONG)((width << 16) | (height & 0xFFFF)));
   tid = GetCurrentThreadId();
   if ((DWORD)g.render_tid != tid) {
      HANDLE h = NULL;
      if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &h, 0, FALSE,
                          DUPLICATE_SAME_ACCESS)) {
         AcquireSRWLockExclusive(&g.rlock);
         if (g.render)
            CloseHandle(g.render);
         g.render = h;
         InterlockedExchange(&g.render_tid, (LONG)tid);
         ReleaseSRWLockExclusive(&g.rlock);
      }
   }
}

static uint64_t
ft(const FILETIME *t)
{
   return ((uint64_t)t->dwHighDateTime << 32) | t->dwLowDateTime;
}

typedef struct { uint64_t render, process, idle, total; DWORD tid; } cpu_times;

static void
read_cpu(cpu_times *c)
{
   FILETIME a, b, k, u, i;

   memset(c, 0, sizeof(*c));
   AcquireSRWLockShared(&g.rlock);
   c->tid = (DWORD)g.render_tid;
   if (g.render && GetThreadTimes(g.render, &a, &b, &k, &u))
      c->render = ft(&k) + ft(&u);
   ReleaseSRWLockShared(&g.rlock);
   if (GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u))
      c->process = ft(&k) + ft(&u);
   if (GetSystemTimes(&i, &k, &u)) {
      c->idle = ft(&i);
      c->total = ft(&k) + ft(&u);      /* kernel time includes idle time */
   }
}

static double
ms(int64_t ns)
{
   return (double)ns / 1e6;
}

static double
avg(int64_t ns, int64_t n)
{
   return n ? ms(ns) / (double)n : 0.0;
}

static void
header(FILE *f)
{
   fprintf(f,
      "\n"
      "       | frames per s,  ms per frame |  one frame shown: ms   | program waited, ms per s  | buffers, binds | GPU"
      "                       | render thread          | CPU use        | in one frame\n"
      "   sec |   fps shown drop   avg  worst | gpu-done  copy   blit | image  fence submit     n |  n/ms     n/ms |"
      " busy%%  MHz level  C oom/s | busy%%  on cores 0-3/4-6/7 | program  system |"
      " draws indirect passes  GPU ms (vertex part)\n");
}

static DWORD WINAPI
writer(LPVOID arg)
{
   int64_t t0 = kgdrm_time_ns(), prev = t0;
   kgperf_gpu g0, g1;
   cpu_times c0, c1;
   unsigned line = 0;
   double sum_t = 0, sum_busy = 0;
   uint64_t frames = 0, busy_n = 0;
   SYSTEM_INFO si;
   LONG size_shown = 0;
   span *spans = malloc(65536 / 16 * sizeof(span));    /* room for PanVK's 4096 slots */

   (void)arg;
   AcquireSRWLockExclusive(&g.tlock);
   if (g.slots > 65536 / 16)
      g.times = NULL;
   ReleaseSRWLockExclusive(&g.tlock);
   GetSystemInfo(&si);
   {
      char o[160];
      kgdrm_perf_options(o, sizeof(o));
      fprintf(g.file, "%s\n", o);
   }
   memset(&g0, 0, sizeof(g0));
   kgdrm_perf_gpu(&g0);
   if (g0.more)
      fprintf(g.file, "GPU caches %s (work memory %s, page tables %s, firmware %s)\n", g0.cache ? "ON" : "OFF",
              g0.cache & 1 ? "yes" : "no", g0.cache & 2 ? "yes" : "no", g0.cache & 4 ? "yes" : "no");
   else
      fprintf(g.file, "GPU caches OFF: this needs KlimtGpu 0.9.1\n");
   read_cpu(&c0);
   for (;;) {
      DWORD w = WaitForSingleObject(g.stop, 1000);
      int64_t now = kgdrm_time_ns(), dt = now - prev;
      struct { int64_t n, ns, max; } v[KGP_COUNT];
      LONG core[3] = { 0, 0, 0 };
      double sec = (double)dt / 1e9, busy = -1, vertex;
      LONG sz;

      for (int i = 0; i < KGP_COUNT; i++) {
         v[i].n = InterlockedExchange64(&g_c[i].n, 0);
         v[i].ns = InterlockedExchange64(&g_c[i].ns, 0);
         v[i].max = InterlockedExchange64(&g_c[i].max, 0);
      }
      for (int i = 0; i < 64; i++) {
         LONG c = InterlockedExchange(&g.cores[i], 0);
         core[i < 4 ? 0 : i < 7 ? 1 : 2] += c;
      }
      memset(&g1, 0, sizeof(g1));
      kgdrm_perf_gpu(&g1);
      read_cpu(&c1);
      vertex = vertex_ms(spans);
      if (dt < 100000000)          /* a rest shorter than 0.1 s says nothing */
         goto next;
      if (g0.valid && g1.valid && g1.qpc_freq && g1.busy_qpc >= g0.busy_qpc)
         busy = 100.0 * (double)(g1.busy_qpc - g0.busy_qpc) / (double)g1.qpc_freq / sec;
      if (line % 30 == 0)
         header(g.file);
      line++;
      sz = g.size;
      {
         LONG call = core[0] + core[1] + core[2];
         fprintf(g.file, "%6.0f | %5.1f %5.1f %4lld %5.1f %6.1f | %8.1f %5.1f %6.1f | %5.0f %6.0f %6.0f %5lld |",
                 ms(now - t0) / 1000, (double)v[KGP_FRAME].n / sec, (double)v[KGP_SHOW].n / sec,
                 (long long)v[KGP_DROP].n, avg(v[KGP_FRAME].ns, v[KGP_FRAME].n), ms(v[KGP_FRAME].max),
                 avg(v[KGP_GPUDONE].ns, v[KGP_GPUDONE].n), avg(v[KGP_COPY].ns, v[KGP_COPY].n),
                 avg(v[KGP_BLIT].ns, v[KGP_BLIT].n), ms(v[KGP_ACQUIRE].ns) / sec, ms(v[KGP_WAIT].ns) / sec,
                 ms(v[KGP_SUBMIT].ns) / sec, (long long)v[KGP_SUBMIT].n);
         fprintf(g.file, " %3lld/%-4.0f %3lld/%-4.0f |", (long long)v[KGP_BO].n, ms(v[KGP_BO].ns),
                 (long long)v[KGP_BIND].n, ms(v[KGP_BIND].ns));
         if (g1.valid)
            fprintf(g.file, " %5.0f %5u %4u%c %3d %5.0f |", busy < 0 ? 0 : busy, (unsigned)(g1.khz / 1000),
                    (unsigned)g1.level, g1.hot ? '*' : ' ', (int)g1.temp_c,
                    g0.more && g1.more ? (double)(g1.oom - g0.oom) / sec : 0.0);
         else
            fprintf(g.file, "   needs KlimtGpu 0.8.0       |");
         fprintf(g.file, " %5.0f  %5.0f/%3.0f/%3.0f%%    | %5.1f/%lu %5.0f%%",
                 c0.tid == c1.tid ? 100.0 * (double)(c1.render - c0.render) / 1e7 / sec : 0.0,
                 call ? 100.0 * core[0] / call : 0.0, call ? 100.0 * core[1] / call : 0.0,
                 call ? 100.0 * core[2] / call : 0.0, (double)(c1.process - c0.process) / 1e7 / sec,
                 (unsigned long)si.dwNumberOfProcessors,
                 c1.total > c0.total ? 100.0 - 100.0 * (double)(c1.idle - c0.idle) / (double)(c1.total - c0.total) : 0.0);
         if (v[KGP_FRAME].n > 0) {     /* v0.16 */
            double fr = (double)v[KGP_FRAME].n;
            fprintf(g.file, " | %5.0f %8.0f %6.1f", (double)v[KGP_DRAW].n / fr, (double)v[KGP_DRAWIND].n / fr,
                    (double)v[KGP_PASS].n / fr);
            if (busy >= 0)
               fprintf(g.file, "  %6.1f", busy * 10 * sec / fr);
            if (vertex >= 0)
               fprintf(g.file, " (%.1f)", vertex / fr);
         }
         if (sz != size_shown) {
            fprintf(g.file, "   image %u x %u", (unsigned)((ULONG)sz >> 16), (unsigned)(sz & 0xFFFF));
            size_shown = sz;
         }
         fputc('\n', g.file);
         fflush(g.file);
         if (v[KGP_FRAME].n) {
            frames += (uint64_t)v[KGP_FRAME].n;
            sum_t += sec;
            if (busy >= 0) {
               sum_busy += busy;
               busy_n++;
            }
         }
      }
next:
      g0 = g1;
      c0 = c1;
      prev = now;
      if (w != WAIT_TIMEOUT)
         break;
   }
   if (sum_t > 0) {
      char o[160];
      kgdrm_perf_options(o, sizeof(o));
      fprintf(g.file, "\n%s", o);
      fprintf(g.file, "\nend: %llu frames in %.0f s with frames = %.1f fps on average", (unsigned long long)frames, sum_t,
              (double)frames / sum_t);
      if (busy_n)
         fprintf(g.file, ", GPU busy %.0f%%", sum_busy / (double)busy_n);
      fputc('\n', g.file);
   }
   fflush(g.file);
   free(spans);
   return 0;
}

int
kgperf_wanted(void)
{
   char v[MAX_PATH];
   DWORD n = GetEnvironmentVariableA("KGDRM_PERF", v, sizeof(v));

   if (n > 0)
      return strcmp(v, "0") != 0 || n >= sizeof(v);
   return GetFileAttributesA("C:\\KlimtGpu\\perf\\on.txt") != INVALID_FILE_ATTRIBUTES;
}

static FILE *
open_file(void)
{
   char dir[MAX_PATH], v[MAX_PATH], exe[MAX_PATH], path[3 * MAX_PATH];
   const char *b = exe;
   DWORD n = GetEnvironmentVariableA("KGDRM_PERF", v, sizeof(v));
   FILE *f;

   strcpy(dir, "C:\\KlimtGpu\\perf");
   if (n > 0 && n < sizeof(v)) {
      if (!strcmp(v, "0"))
         return NULL;
      if (strcmp(v, "1"))
         strcpy(dir, v);
   } else if (GetFileAttributesA("C:\\KlimtGpu\\perf\\on.txt") == INVALID_FILE_ATTRIBUTES) {
      return NULL;
   }
   n = GetModuleFileNameA(NULL, exe, sizeof(exe));
   if (n == 0 || n >= sizeof(exe))
      strcpy(exe, "program");
   for (const char *q = exe; *q; q++)
      if (*q == '\\' || *q == '/')
         b = q + 1;
   snprintf(path, sizeof(path), "%s\\%s_%lu.txt", dir, b, (unsigned long)GetCurrentProcessId());
   f = fopen(path, "a");
   if (!f)
      return NULL;
   {
      SYSTEMTIME st;
      GetLocalTime(&st);
      fprintf(f, "panvk-win v0.16 performance log  %04u-%02u-%02u %02u:%02u:%02u  %s\n", st.wYear, st.wMonth, st.wDay,
              st.wHour, st.wMinute, st.wSecond, exe);
   }
   return f;
}

void
kgperf_open(void)
{
   AcquireSRWLockExclusive(&g.lock);
   if (g.users++ == 0 && (g.file = open_file()) != NULL) {
      g.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
      memset((void *)g_c, 0, sizeof(g_c));
      g.last_frame = 0;
      kgperf_on = 1;
      g.thread = g.stop ? CreateThread(NULL, 128 * 1024, writer, NULL, 0, NULL) : NULL;
      if (!g.thread) {
         kgperf_on = 0;
         if (g.stop)
            CloseHandle(g.stop);
         g.stop = NULL;
         fclose(g.file);
         g.file = NULL;
      }
   }
   ReleaseSRWLockExclusive(&g.lock);
}

void
kgperf_close(void)
{
   AcquireSRWLockExclusive(&g.lock);
   if (g.users > 0 && --g.users == 0 && g.thread) {
      SetEvent(g.stop);
      WaitForSingleObject(g.thread, INFINITE);
      kgperf_on = 0;
      CloseHandle(g.thread);
      CloseHandle(g.stop);
      g.thread = g.stop = NULL;
      fclose(g.file);
      g.file = NULL;
      AcquireSRWLockExclusive(&g.rlock);
      if (g.render)
         CloseHandle(g.render);
      g.render = NULL;
      g.render_tid = 0;
      ReleaseSRWLockExclusive(&g.rlock);
   }
   ReleaseSRWLockExclusive(&g.lock);
}
