/*
 * kgpresent.c - presenter thread: GPU memory -> bitmap -> window (pIMP, panvk-win v0.14).  See kgpresent.h.
 *
 * GPU buffers are mapped write-combined (the Mali does not snoop the CPU caches), so reading a frame is slow
 * on one core; the rows are shared between the presenter and up to three thread-pool helpers.
 * KGDRM_PRESENT_THREAD=0 switches this off (the program's thread presents, as before v0.14).
 * KGDRM_COPY_THREADS=<1..8> sets how many cores copy (default 4, never more than the CPU has).
 *
 * Copyright (c) 2026 Ko_KO_CHICKEN
 * SPDX-License-Identifier: MIT
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "kgdrm.h"
#include "kgperf.h"
#include "kgpresent.h"

#define ROWS_PER_STEP 32

struct kgpresent {
   HWND               wnd;
   uint32_t           width, height;
   int                keep_all;
   kgpresent_ops      ops;
   const uint8_t     *src[KGPRESENT_MAX_IMAGES];
   uint32_t           src_pitch[KGPRESENT_MAX_IMAGES];
   HDC                mem_dc;
   HBITMAP            bmp;
   HGDIOBJ            old_bmp;
   uint8_t           *bits;
   uint32_t           pitch;
   /* queue */
   CRITICAL_SECTION   cs;
   CONDITION_VARIABLE cv;
   uint32_t           ring[KGPRESENT_MAX_IMAGES];
   uint32_t           head, tail;
   int                stop, lost;
   DWORD              app_thread;
   HANDLE             thread;
   /* parallel copy */
   PTP_WORK           work;
   int                helpers;
   const uint8_t     *cp_src;
   uint32_t           cp_pitch;
   volatile LONG      cp_row;
};

static void
copy_row(uint8_t *d, const uint8_t *s, size_t n)
{
#if defined(__aarch64__)
   for (; n >= 128; n -= 128, s += 128, d += 128) {
      uint8x16_t a0 = vld1q_u8(s), a1 = vld1q_u8(s + 16), a2 = vld1q_u8(s + 32), a3 = vld1q_u8(s + 48);
      uint8x16_t a4 = vld1q_u8(s + 64), a5 = vld1q_u8(s + 80), a6 = vld1q_u8(s + 96), a7 = vld1q_u8(s + 112);
      vst1q_u8(d, a0); vst1q_u8(d + 16, a1); vst1q_u8(d + 32, a2); vst1q_u8(d + 48, a3);
      vst1q_u8(d + 64, a4); vst1q_u8(d + 80, a5); vst1q_u8(d + 96, a6); vst1q_u8(d + 112, a7);
   }
#endif
   if (n)
      memcpy(d, s, n);
}

static void
copy_rows(kgpresent *p)
{
   const LONG rows = (LONG)p->height;

   for (;;) {
      LONG r = InterlockedExchangeAdd(&p->cp_row, ROWS_PER_STEP), e;
      if (r >= rows)
         return;
      e = r + ROWS_PER_STEP < rows ? r + ROWS_PER_STEP : rows;
      for (; r < e; r++)
         copy_row(p->bits + (size_t)r * p->pitch, p->cp_src + (size_t)r * p->cp_pitch, (size_t)p->width * 4);
   }
}

static VOID CALLBACK
copy_helper(PTP_CALLBACK_INSTANCE inst, PVOID ctx, PTP_WORK work)
{
   (void)inst; (void)work;
   copy_rows(ctx);
}

static void
show(kgpresent *p, HDC *wdc, uint32_t image)
{
   int64_t t0 = kgdrm_time_ns(), t1, t2;

   if (IsIconic(p->wnd))
      return;
   if (!*wdc)
      *wdc = GetDC(p->wnd);
   if (!*wdc)
      return;
   p->cp_src = p->src[image];
   p->cp_pitch = p->src_pitch[image];
   InterlockedExchange(&p->cp_row, 0);
   for (int i = 0; i < p->helpers; i++)
      SubmitThreadpoolWork(p->work);
   copy_rows(p);
   if (p->helpers)
      WaitForThreadpoolWorkCallbacks(p->work, TRUE);     /* helpers that did not start yet are not needed */
   t1 = kgdrm_time_ns();
   /* a failure here (window gone, screen locked) only means that this frame is not seen */
   BitBlt(*wdc, 0, 0, (int)p->width, (int)p->height, p->mem_dc, 0, 0, SRCCOPY);
   GdiFlush();
   t2 = kgdrm_time_ns();
   kgperf_event(KGP_COPY, t1 - t0);
   kgperf_event(KGP_BLIT, t2 - t1);
   kgperf_event(KGP_SHOW, t2 - t0);
}

/* Ask Windows for the fast cores (no power throttling) for the calling thread. */
static void
want_fast_core(void)
{
   typedef BOOL(WINAPI *PFN_STI)(HANDLE, int, LPVOID, DWORD);
   struct { ULONG version, control, state; } t = { 1, 1 /* execution speed */, 0 /* do not throttle */ };
   HMODULE k = GetModuleHandleW(L"kernel32.dll");
   union { FARPROC p; PFN_STI set; } f = { NULL };

   if (k)
      f.p = GetProcAddress(k, "SetThreadInformation");
   if (f.p)
      f.set(GetCurrentThread(), 3 /* ThreadPowerThrottling */, &t, sizeof(t));
}

static DWORD WINAPI
presenter(LPVOID arg)
{
   kgpresent *p = arg;
   HDC wdc = NULL;

   SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
   want_fast_core();
   kgperf_presenter(1);
   for (;;) {
      uint32_t image, skip[KGPRESENT_MAX_IMAGES], nskip = 0;
      int64_t t0;
      int err;

      EnterCriticalSection(&p->cs);
      while (p->head == p->tail && !p->stop)
         SleepConditionVariableCS(&p->cv, &p->cs, INFINITE);
      if (p->head == p->tail) {
         LeaveCriticalSection(&p->cs);
         break;
      }
      image = p->ring[p->head++ % KGPRESENT_MAX_IMAGES];
      while (!p->keep_all && p->head != p->tail) {
         skip[nskip++] = image;
         image = p->ring[p->head++ % KGPRESENT_MAX_IMAGES];
      }
      LeaveCriticalSection(&p->cs);

      t0 = kgdrm_time_ns();
      err = p->ops.wait(p->ops.ctx, image);
      kgperf_event(KGP_GPUDONE, kgdrm_time_ns() - t0);
      /* the GPU finishes frames in order: the skipped ones are done too */
      for (uint32_t i = 0; i < nskip; i++) {
         p->ops.release(p->ops.ctx, skip[i]);
         kgperf_event(KGP_DROP, 0);
      }
      if (!err) {
         show(p, &wdc, image);
      } else {
         EnterCriticalSection(&p->cs);
         p->lost = 1;
         LeaveCriticalSection(&p->cs);
      }
      p->ops.release(p->ops.ctx, image);
   }
   if (wdc)
      ReleaseDC(p->wnd, wdc);
   kgperf_presenter(0);
   return 0;
}

static int
env_int(const char *name, int def)
{
   char v[32];
   DWORD n = GetEnvironmentVariableA(name, v, sizeof(v));

   return n > 0 && n < sizeof(v) ? atoi(v) : def;
}

static void
free_all(kgpresent *p)
{
   if (p->work)
      CloseThreadpoolWork(p->work);
   if (p->mem_dc) {
      if (p->old_bmp)
         SelectObject(p->mem_dc, p->old_bmp);
      DeleteDC(p->mem_dc);
   }
   if (p->bmp)
      DeleteObject(p->bmp);
   DeleteCriticalSection(&p->cs);
   free(p);
}

kgpresent *
kgpresent_create(void *hwnd, uint32_t width, uint32_t height, int keep_all, const kgpresent_ops *ops)
{
   kgpresent *p;
   BITMAPINFO bi;
   SYSTEM_INFO si;
   void *bits = NULL;
   int cores;

   if (!hwnd || !width || !height || env_int("KGDRM_PRESENT_THREAD", 1) == 0)
      return NULL;
   p = calloc(1, sizeof(*p));
   if (!p)
      return NULL;
   InitializeCriticalSection(&p->cs);
   InitializeConditionVariable(&p->cv);
   p->wnd = hwnd;
   p->width = width;
   p->height = height;
   p->keep_all = keep_all;
   p->ops = *ops;

   memset(&bi, 0, sizeof(bi));
   bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
   bi.bmiHeader.biWidth = (LONG)width;
   bi.bmiHeader.biHeight = -(LONG)height;           /* top row first */
   bi.bmiHeader.biPlanes = 1;
   bi.bmiHeader.biBitCount = 32;
   bi.bmiHeader.biCompression = BI_RGB;
   p->pitch = width * 4;
   p->mem_dc = CreateCompatibleDC(NULL);
   p->bmp = p->mem_dc ? CreateDIBSection(p->mem_dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
   if (!p->bmp || !bits) {
      free_all(p);
      return NULL;
   }
   p->bits = bits;
   p->old_bmp = SelectObject(p->mem_dc, p->bmp);

   GetSystemInfo(&si);
   cores = env_int("KGDRM_COPY_THREADS", 4);
   if (cores > 8)
      cores = 8;
   if (cores > (int)si.dwNumberOfProcessors)
      cores = (int)si.dwNumberOfProcessors;
   if ((uint64_t)width * height < 640 * 480)
      cores = 1;                                     /* small windows: not worth waking anybody */
   if (cores > 1) {
      p->work = CreateThreadpoolWork(copy_helper, p, NULL);
      p->helpers = p->work ? cores - 1 : 0;
   }
   p->thread = CreateThread(NULL, 256 * 1024, presenter, p, 0, NULL);
   if (!p->thread) {
      free_all(p);
      return NULL;
   }
   return p;
}

void
kgpresent_image(kgpresent *p, uint32_t image, const void *pixels, uint32_t pitch)
{
   if (image < KGPRESENT_MAX_IMAGES) {
      p->src[image] = pixels;
      p->src_pitch[image] = pitch;
   }
}

int
kgpresent_queue(kgpresent *p, uint32_t image)
{
   int lost;

   if (p->app_thread != GetCurrentThreadId()) {
      p->app_thread = GetCurrentThreadId();
      want_fast_core();                 /* the thread that prepares the frames */
   }
   kgperf_frame(p->width, p->height);
   EnterCriticalSection(&p->cs);
   lost = p->lost;
   if (!lost) {
      p->ring[p->tail++ % KGPRESENT_MAX_IMAGES] = image;
      WakeConditionVariable(&p->cv);
   }
   LeaveCriticalSection(&p->cs);
   return lost ? -1 : 0;
}

void
kgpresent_destroy(kgpresent *p)
{
   if (!p)
      return;
   EnterCriticalSection(&p->cs);
   p->stop = 1;
   WakeConditionVariable(&p->cv);
   LeaveCriticalSection(&p->cs);
   WaitForSingleObject(p->thread, INFINITE);
   CloseHandle(p->thread);
   free_all(p);
}

void
kgpresent_acquired(int64_t ns)
{
   kgperf_event(KGP_ACQUIRE, ns);
}
