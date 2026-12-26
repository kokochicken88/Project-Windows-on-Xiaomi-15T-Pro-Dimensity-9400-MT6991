// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/* kgpresenttest_v0_14.c - test of the presenter thread (kgpresent.c, kgperf.c) with a real window and a simulated
 * GPU.  Builds for any Windows (also runs under wine):
 *   x86_64-w64-mingw32-gcc -O2 -Ikgdrm tests/kgpresenttest_v0_14.c kgdrm/kgpresent.c kgdrm/kgperf.c -lgdi32 -luser32
 * Not part of the driver build. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kgdrm.h"
#include "kgperf.h"
#include "kgpresent.h"

int64_t kgdrm_time_ns(void)
{
   LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
   return (int64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
}
static int64_t gpu_busy;
void kgdrm_perf_options(char *b, size_t n) { snprintf(b, n, "simulated GPU"); }
int kgdrm_perf_gpu(kgperf_gpu *g) { memset(g, 0, sizeof(*g)); g->valid = 1; g->qpc_freq = 1000000000; g->busy_qpc = (uint64_t)gpu_busy; g->khz = 962000; g->temp_c = 61; g->level = 25; return 1; }

static int errors;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); errors++; } } while (0)

/* ---- simulated swapchain + GPU: one thread finishes the images in order, gpu_ms each */
#define NIMG 3
static struct {
   int w, h, gpu_ms, fail_after;
   uint32_t *px[NIMG]; int pitch;
   CRITICAL_SECTION cs; CONDITION_VARIABLE cv;
   int state[NIMG];                 /* 0 idle, 1 drawing, 2 queued */
   int gpu_done[NIMG];
   int q[1024], qh, qt, stop;       /* images handed to the GPU */
   uint32_t col[NIMG];
   int released, waited;
   int order[4096], norder;         /* frame numbers in the order the presenter asked for them */
   int frame_of[NIMG];
} S;

static DWORD WINAPI gpu(LPVOID a)
{
   (void)a;
   for (;;) {
      EnterCriticalSection(&S.cs);
      while (S.qh == S.qt && !S.stop) SleepConditionVariableCS(&S.cv, &S.cs, INFINITE);
      if (S.qh == S.qt) { LeaveCriticalSection(&S.cs); return 0; }
      int i = S.q[S.qh % 1024];
      LeaveCriticalSection(&S.cs);
      int64_t t = kgdrm_time_ns();
      if (S.gpu_ms) Sleep(S.gpu_ms);
      for (int y = 0; y < S.h; y++) for (int x = 0; x < S.w; x++) S.px[i][y * S.pitch / 4 + x] = S.col[i];
      gpu_busy += kgdrm_time_ns() - t;
      EnterCriticalSection(&S.cs);
      S.qh++; S.gpu_done[i] = 1;
      WakeAllConditionVariable(&S.cv);
      LeaveCriticalSection(&S.cs);
   }
}
static int op_wait(void *c, uint32_t i)
{
   (void)c;
   EnterCriticalSection(&S.cs);
   while (!S.gpu_done[i]) SleepConditionVariableCS(&S.cv, &S.cs, INFINITE);
   S.order[S.norder++ % 4096] = S.frame_of[i];
   S.waited++;
   int fail = S.fail_after && S.waited >= S.fail_after;
   LeaveCriticalSection(&S.cs);
   return fail;
}
static void op_release(void *c, uint32_t i)
{
   (void)c;
   EnterCriticalSection(&S.cs);
   CHECK(S.state[i] == 2, "release of image %u in state %d", (unsigned)i, S.state[i]);
   CHECK(S.gpu_done[i], "release before the GPU was done");
   S.state[i] = 0; S.released++;
   WakeAllConditionVariable(&S.cv);
   LeaveCriticalSection(&S.cs);
}
static LRESULT CALLBACK wp(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcA(h, m, w, l); }
static uint32_t frame_color(int n) { return ((n * 37) & 255) << 16 | ((n * 91) & 255) << 8 | ((n * 13 + 5) & 255); }

static double run(HWND wnd, int w, int h, int gpu_ms, int cpu_ms, int frames, int keep_all, int fail_after, const char *name)
{
   memset(&S, 0, sizeof(S));
   InitializeCriticalSection(&S.cs); InitializeConditionVariable(&S.cv);
   S.w = w; S.h = h; S.gpu_ms = gpu_ms; S.fail_after = fail_after; S.pitch = (w * 4 + 255) & ~255;
   for (int i = 0; i < NIMG; i++) S.px[i] = calloc(1, (size_t)S.pitch * h);
   HANDLE gt = CreateThread(NULL, 0, gpu, NULL, 0, NULL);
   const kgpresent_ops ops = { NULL, op_wait, op_release };
   kgperf_open();
   kgpresent *p = kgpresent_create(wnd, w, h, keep_all, &ops);
   CHECK(p != NULL, "create");
   for (int i = 0; i < NIMG; i++) kgpresent_image(p, i, S.px[i], S.pitch);
   int64_t t0 = kgdrm_time_ns(); int queued = 0, lost = 0;
   for (int n = 0; n < frames; n++) {
      MSG m; while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
      int img = -1;
      EnterCriticalSection(&S.cs);
      while (img < 0) {
         for (int i = 0; i < NIMG; i++) if (S.state[i] == 0) { img = i; break; }
         if (img < 0) SleepConditionVariableCS(&S.cv, &S.cs, INFINITE);
      }
      S.state[img] = 1; S.gpu_done[img] = 0; S.col[img] = frame_color(n); S.frame_of[img] = n;
      LeaveCriticalSection(&S.cs);
      if (cpu_ms) Sleep(cpu_ms);
      EnterCriticalSection(&S.cs);
      S.q[S.qt++ % 1024] = img; S.state[img] = 2;
      WakeAllConditionVariable(&S.cv);
      LeaveCriticalSection(&S.cs);
      if (kgpresent_queue(p, img)) { lost = 1; EnterCriticalSection(&S.cs); while (!S.gpu_done[img]) SleepConditionVariableCS(&S.cv, &S.cs, INFINITE); S.state[img] = 0; LeaveCriticalSection(&S.cs); break; }
      queued++;
   }
   kgpresent_destroy(p);
   double ms = (kgdrm_time_ns() - t0) / 1e6;
   kgperf_close();
   CHECK(S.released == queued, "%s: released %d of %d", name, S.released, queued);
   for (int i = 0; i < NIMG; i++) CHECK(S.state[i] == 0, "%s: image %d left in state %d", name, i, S.state[i]);
   for (int i = 1; i < S.norder && i < 4096; i++) CHECK(S.order[i] > S.order[i - 1] && (!keep_all || S.order[i] == S.order[i - 1] + 1), "%s: order %d then %d", name, S.order[i - 1], S.order[i]);
   if (fail_after) CHECK(lost, "%s: the lost GPU was not reported", name);
   else {
      /* the last frame must be in the window, everywhere */
      HDC dc = GetDC(wnd); COLORREF want = frame_color(frames - 1); want = (want >> 16 & 255) | (want & 0xFF00) | (want & 255) << 16;
      int bad = 0;
      for (int y = 0; y < h; y += h / 7) for (int x = 0; x < w; x += w / 5) if (GetPixel(dc, x, y) != want) bad++;
      if (GetPixel(dc, w - 1, h - 1) != want) bad++;
      CHECK(bad == 0, "%s: %d wrong pixels in the window (got %06lx want %06lx)", name, bad, (unsigned long)GetPixel(dc, w / 2, h / 2), (unsigned long)want);
      ReleaseDC(wnd, dc);
   }
   printf("%-34s %4d frames in %6.0f ms = %5.1f fps, shown %d\n", name, queued, ms, queued * 1000.0 / ms, S.norder);
   EnterCriticalSection(&S.cs); S.stop = 1; WakeAllConditionVariable(&S.cv); LeaveCriticalSection(&S.cs);
   WaitForSingleObject(gt, INFINITE); CloseHandle(gt);
   for (int i = 0; i < NIMG; i++) free(S.px[i]);
   DeleteCriticalSection(&S.cs);
   return ms;
}

int main(void)
{
   setvbuf(stdout, NULL, _IONBF, 0);
   WNDCLASSA wc = { .lpfnWndProc = wp, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "kgp", .style = CS_OWNDC };
   RegisterClassA(&wc);
   HWND wnd = CreateWindowExA(0, "kgp", "kgpresent test", WS_POPUP | WS_VISIBLE, 0, 0, 1000, 700, NULL, NULL, wc.hInstance, NULL);
   CHECK(wnd != NULL, "window");
   for (int i = 0; i < 20; i++) { MSG m; while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m); Sleep(5); }
   double a = run(wnd, 960, 640, 8, 8, 150, 1, 0, "FIFO, cpu 8 ms + gpu 8 ms");
   CHECK(a < 150 * 16, "CPU and GPU do not overlap (%.0f ms)", a);
   run(wnd, 960, 640, 1, 0, 300, 0, 0, "MAILBOX, fast frames");
   run(wnd, 333, 217, 0, 0, 200, 1, 0, "FIFO, small window");
   run(wnd, 960, 640, 1, 0, 60, 1, 20, "GPU lost at frame 20");
   for (int i = 0; i < 25; i++) { char n[40]; sprintf(n, "create / destroy %d", i); if (i < 1 || i == 24) run(wnd, 400 + i, 300, 1, 0, 1 + i % 5, i & 1, 0, n); else { fflush(stdout); run(wnd, 400 + i, 300, 0, 0, 1 + i % 5, i & 1, 0, n); } }
   printf("%s (%d errors)\n", errors ? "TEST FAIL" : "TEST PASS", errors);
   DestroyWindow(wnd);
   return errors != 0;
}
