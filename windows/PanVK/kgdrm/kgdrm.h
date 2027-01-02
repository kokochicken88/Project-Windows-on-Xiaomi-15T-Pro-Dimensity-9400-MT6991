/*
 * kgdrm - a panthor-uAPI emulation layer for Mesa PanVK on Windows (pIMP G6, KlimtGpu v0.7).
 *
 * PanVK and Mesa's panthor kmod backend talk to the kernel through DRM ioctls on a file descriptor.
 * On Windows there is no DRM: this library hands out pseudo file descriptors and implements the
 * subset of the panthor uAPI (include/drm-uapi/panthor_drm.h, MIT) and the DRM syncobj uAPI that
 * Mesa uses, on top of the public D3DKMT thunks (gdi32.dll) and the KlimtGpu v0.7 kernel driver:
 *
 *   panthor object             D3DKMT / KlimtGpu object
 *   ------------------------   -------------------------------------------------------------
 *   file (fd, dup'ed fds)      adapter + device + paging queue
 *   BO (GEM handle)            allocation (KGAL private data), always resident, Lock2 = mmap
 *   VM                         one GPU VA range reserved in the process (dxgkrnl's VA space is per
 *                              process); VM_BIND = UpdateGpuVirtualAddress MAP_PROTECT / UNMAP
 *   group (3 queues)           3 contexts (KGCX: CS index 0..2, one group key) = one Mali CSG
 *   GROUP_SUBMIT               WaitForSynchronizationObjectFromGpu + SubmitCommand(stream VA,
 *                              size) + SignalSynchronizationObjectFromGpu, per queue
 *                              (KlimtGpu >= 0.7.8: one packet for all queues on a 4th context)
 *   syncobj (binary/timeline)  monitored fence (timeline natively; binary = point bookkeeping)
 *                              v0.14: CPU waits = WaitForSynchronizationObjectFromCpu + event
 *   tiler heap                 heap context + chunk chain built here (no kernel growth: an OOM is
 *                              answered "no chunk" by the KMD -> PanVK's incremental rendering)
 *
 * Self-contained C (no Mesa headers needed except drm-uapi/drm.h + panthor_drm.h), so it builds as
 * its own static library and is handed to Mesa's meson as the "libdrm" dependency (libdrm.pc).
 *
 * Copyright (c) 2026 Ko_KO_CHICKEN
 * SPDX-License-Identifier: MIT
 */
#ifndef KGDRM_H
#define KGDRM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KGDRM_FD_BASE   0x4B470000      /* pseudo fds: 0x4B470000 + n (never a real CRT fd) */
#define KGDRM_DEV_PATH  "\\\\.\\KlimtGpu\\render"

int   kgdrm_is_fd(int fd);
int   kgdrm_probe(void);              /* 1 = a KlimtGpu v0.7 adapter with its GPU runtime up exists */
int   kgdrm_open(const char *path);   /* -1 + errno when no KlimtGpu v0.7 adapter with the runtime up */
int   kgdrm_dup(int fd);               /* shares the file (handles, syncobjs) like dup() of a DRM fd */
int   kgdrm_close(int fd);
int   kgdrm_ioctl(int fd, unsigned long request, void *arg);
void *kgdrm_mmap(void *addr, size_t length, int prot, int flags, int fd, int64_t offset);
int   kgdrm_munmap(void *addr, size_t length);

/* GPU VA range PanVK may use (reserved in this process for this file). */
int   kgdrm_user_va_range(int fd, uint64_t *start, uint64_t *size);

struct util_sync_provider;
struct util_sync_provider *kgdrm_sync_provider(int fd);

/* libdrm-style syncobj entry points (panthor_kmod.c calls some of them directly). */
int kgdrm_syncobj_create(int fd, uint32_t flags, uint32_t *handle);
int kgdrm_syncobj_destroy(int fd, uint32_t handle);
int kgdrm_syncobj_wait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec,
                       unsigned flags, uint32_t *first_signaled);
int kgdrm_syncobj_timeline_wait(int fd, uint32_t *handles, uint64_t *points, unsigned num_handles,
                                int64_t timeout_nsec, unsigned flags, uint32_t *first_signaled);
int kgdrm_syncobj_reset(int fd, const uint32_t *handles, uint32_t count);
int kgdrm_syncobj_signal(int fd, const uint32_t *handles, uint32_t count);
int kgdrm_syncobj_timeline_signal(int fd, const uint32_t *handles, uint64_t *points, uint32_t count);
int kgdrm_syncobj_query(int fd, uint32_t *handles, uint64_t *points, uint32_t count, uint32_t flags);
int kgdrm_syncobj_transfer(int fd, uint32_t dst, uint64_t dst_point, uint32_t src, uint64_t src_point,
                           uint32_t flags);
int kgdrm_gem_close(int fd, uint32_t handle);

/* Monotonic clock used for absolute syncobj timeouts: must match Mesa's os_time_get_nano(). */
int64_t kgdrm_time_ns(void);

/* v0.16: how the first instance of indirect draws reaches the vertex attributes (0, 1 or 2, see kgdrm.c). */
int         kgdrm_instance_mode(void);

/* Last D3DKMT status (debugging) and a one-line description of the adapter state. */
long        kgdrm_last_status(void);
const char *kgdrm_describe(int fd);

#ifdef __cplusplus
}
#endif

#endif /* KGDRM_H */
