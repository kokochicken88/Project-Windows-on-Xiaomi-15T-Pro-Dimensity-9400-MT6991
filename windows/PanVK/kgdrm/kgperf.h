/*
 * kgperf.h - per-second performance log of a program that uses PanVK on KlimtGpu (pIMP, panvk-win v0.14).
 *
 * Off by default.  Switched on by the file C:\KlimtGpu\perf\on.txt (install_panvk creates it, delete it to
 * stop) or by the environment variable KGDRM_PERF (0 = off, 1 = on, anything else = folder to write to).
 * While a swapchain exists, one line per second goes to C:\KlimtGpu\perf\<exe>_<pid>.txt: frames per second,
 * where a frame's time goes (waiting, copying to the window), how busy the GPU is and at which clock, and
 * which CPU cores the render thread runs on.
 *
 * Copyright (c) 2026 Ko_KO_CHICKEN
 * SPDX-License-Identifier: MIT
 */
#ifndef KGPERF_H
#define KGPERF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum kgperf_id {
   KGP_FRAME,       /* frames the program handed over; time = distance to the previous one */
   KGP_SHOW,        /* frames copied to the window; time = copy + blit */
   KGP_COPY,        /*   reading the frame out of GPU memory */
   KGP_BLIT,        /*   GDI BitBlt into the window */
   KGP_GPUDONE,     /* presenter waiting for the GPU to finish the frame */
   KGP_DROP,        /* frames not shown because a newer one was already there */
   KGP_ACQUIRE,     /* program waiting for a free swapchain image */
   KGP_WAIT,        /* program waiting for fences and semaphores */
   KGP_SUBMIT,      /* GROUP_SUBMIT calls */
   KGP_SUBMITWAIT,  /*   submits that had to wait on the CPU first */
   KGP_BO,          /* buffer creations */
   KGP_BIND,        /* GPU address space updates */
   KGP_DRAW,        /* v0.16: direct draws recorded */
   KGP_DRAWIND,     /*   draws inside indirect draw commands */
   KGP_PASS,        /*   render passes */
   KGP_COUNT
};

/* what kgdrm.c reads from the KlimtGpu driver (Escape code 4, KlimtGpu >= 0.8.0) */
typedef struct kgperf_gpu {
   int      valid;
   uint64_t busy_qpc, qpc_freq;     /* total time with GPU work queued */
   uint32_t khz;                    /* clock of the shader cores now */
   int32_t  temp_c;
   uint32_t level, want, hot, idle; /* level 0 = fastest */
   int      more;                   /* KlimtGpu >= 0.9.1: the next two are known */
   uint32_t cache;                  /* GPU caches in use: 1 work memory, 2 page-table walks, 4 firmware */
   uint32_t oom;                    /* times the tiler ran out of heap memory since the driver started */
} kgperf_gpu;

extern volatile long kgperf_on;                 /* 1 while a log is being written */

void kgperf_event(int id, int64_t ns);           /* one event that took ns nanoseconds */
void kgperf_add(int id, int64_t n);              /* v0.16: n events, no time */
/* Also in kgdrm.h.  Repeated here because a build folder first made with panvk-win v0.1 still finds that
 * version's kgdrm.h first (meson caches the include path), while kgperf.h exists only in the current one. */
int  kgdrm_instance_mode(void);
int  kgperf_wanted(void);                        /* v0.16: 1 = a log will be written once there is a window */
/* v0.16: `slots` pairs of GPU timestamps { render pass started, its geometry is binned } that the GPU keeps
 * writing (0 = not written yet), `ns` nanoseconds per tick.  _end before the memory goes away. */
void kgperf_gpu_times(uint64_t *times, unsigned slots, double ns);
void kgperf_gpu_times_end(uint64_t *times);
void kgperf_frame(uint32_t width, uint32_t height); /* on the thread that calls vkQueuePresentKHR */
void kgperf_open(void);                          /* a swapchain was created */
void kgperf_close(void);                         /* a swapchain was destroyed: the last one ends the log */

void kgperf_presenter(int on);                   /* the calling thread is / is no longer a presenter thread */
int  kgperf_is_presenter(void);                  /* its waits are not the program's waits */

int  kgdrm_perf_gpu(kgperf_gpu *g);              /* in kgdrm.c */
void kgdrm_perf_options(char *b, size_t n);      /* in kgdrm.c: driver version and waiting mode, one line */

#ifdef __cplusplus
}
#endif
#endif
