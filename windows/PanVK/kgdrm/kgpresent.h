/*
 * kgpresent.h - shows finished frames in a window from a thread of its own (pIMP, panvk-win v0.14).
 *
 * KlimtGpu is render-only: a frame reaches the screen by being copied out of GPU memory and drawn into the
 * window with GDI.  Up to v0.13 the program's own render thread did that inside vkQueuePresentKHR and waited
 * there until the GPU was done, so the CPU and the GPU never worked at the same time.  Now the render thread
 * only queues the image; the presenter waits for the GPU, copies (several CPU cores) and draws.
 *
 * Copyright (c) 2026 Ko_KO_CHICKEN
 * SPDX-License-Identifier: MIT
 */
#ifndef KGPRESENT_H
#define KGPRESENT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kgpresent kgpresent;

typedef struct kgpresent_ops {
   void *ctx;
   int  (*wait)(void *ctx, uint32_t image);     /* block until the GPU has finished the image; 0 = ok */
   void (*release)(void *ctx, uint32_t image);  /* the program may use the image again */
} kgpresent_ops;

#define KGPRESENT_MAX_IMAGES 16

/* keep_all = 1: every frame is shown in order (FIFO); 0: older frames are skipped when a newer one waits.
 * Returns NULL when the thread, the bitmap or the settings do not allow it (the caller then presents itself). */
kgpresent *kgpresent_create(void *hwnd, uint32_t width, uint32_t height, int keep_all, const kgpresent_ops *ops);
void kgpresent_image(kgpresent *p, uint32_t image, const void *pixels, uint32_t pitch);
int  kgpresent_queue(kgpresent *p, uint32_t image);     /* 0 = queued, -1 = the GPU was lost */
void kgpresent_destroy(kgpresent *p);                    /* shows what is still queued, then stops */

/* also used by the direct (no thread) path: copy with several CPU cores */
void kgpresent_acquired(int64_t ns);                     /* the program waited ns for a free image */

#ifdef __cplusplus
}
#endif
#endif
