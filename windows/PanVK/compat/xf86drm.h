// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
// Declarations from libdrm's xf86drm.h (MIT): Copyright 1999, 2000 Precision Insight, Inc., Cedar Park, Texas.
// Copyright 2000 VA Linux Systems, Inc., Sunnyvale, California.  All Rights Reserved.
/*
 * kgdrm compat (Windows): the part of libdrm's xf86drm.h that Mesa's panfrost / Vulkan runtime use,
 * implemented by kgdrm (KlimtGpu v0.7, panthor uAPI emulation over D3DKMT).
 */
#ifndef KGDRM_XF86DRM_H
#define KGDRM_XF86DRM_H

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <fcntl.h>
#include "kgdrm.h"
#include "drm-uapi/drm.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DRM_NODE_PRIMARY 0
#define DRM_NODE_CONTROL 1
#define DRM_NODE_RENDER  2
#define DRM_NODE_MAX     3
#define DRM_BUS_PCI       0
#define DRM_BUS_USB       1
#define DRM_BUS_PLATFORM  2
#define DRM_BUS_HOST1X    3
#ifndef O_CLOEXEC
#define O_CLOEXEC 0x80000           /* mingw has no O_CLOEXEC; only ever passed to kgdrm / unsupported paths */
#endif
#ifndef DRM_CLOEXEC
#define DRM_CLOEXEC 0x80000
#endif
#ifndef DRM_RDWR
#define DRM_RDWR 0x02
#endif
#define DRM_DEVICE_GET_PCI_REVISION (1 << 0)
#define DRM_PLATFORM_DEVICE_NAME_LEN 512

typedef unsigned int drm_magic_t;

typedef struct _drmPciDeviceInfo {
   uint16_t vendor_id, device_id, subvendor_id, subdevice_id;
   uint8_t revision_id;
} drmPciDeviceInfo, *drmPciDeviceInfoPtr;
typedef struct _drmPciBusInfo { uint16_t domain; uint8_t bus, dev, func; } drmPciBusInfo, *drmPciBusInfoPtr;
typedef struct _drmPlatformBusInfo { char fullname[DRM_PLATFORM_DEVICE_NAME_LEN]; } drmPlatformBusInfo, *drmPlatformBusInfoPtr;
typedef struct _drmPlatformDeviceInfo { char **compatible; } drmPlatformDeviceInfo, *drmPlatformDeviceInfoPtr;

typedef struct _drmDevice {
   char **nodes;
   int available_nodes;
   int bustype;
   union { drmPciBusInfoPtr pci; drmPlatformBusInfoPtr platform; void *host1x; } businfo;
   union { drmPciDeviceInfoPtr pci; drmPlatformDeviceInfoPtr platform; void *host1x; } deviceinfo;
} drmDevice, *drmDevicePtr;

typedef struct _drmVersion {
   int version_major, version_minor, version_patchlevel;
   int name_len; char *name;
   int date_len; char *date;
   int desc_len; char *desc;
} drmVersion, *drmVersionPtr;

/* panthor uAPI 1.4: no USER_MMIO_OFFSET (1.5), no device-coherent timestamps (1.6), no BO_QUERY_INFO /
 * WB mmap (1.7), no MMU_INFO / sparse (1.9). */
static inline drmVersionPtr drmGetVersion(int fd)
{
   if (!kgdrm_is_fd(fd))
      return NULL;
   drmVersionPtr v = (drmVersionPtr)calloc(1, sizeof(*v));
   if (!v)
      return NULL;
   v->version_major = 1;
   v->version_minor = 4;
   v->name = strdup("panthor");
   v->name_len = 7;
   v->date = strdup("20261203");
   v->date_len = 8;
   v->desc = strdup("KlimtGpu v0.7 (panthor uAPI over D3DKMT)");
   v->desc_len = (int)strlen(v->desc);
   return v;
}
static inline void drmFreeVersion(drmVersionPtr v)
{
   if (!v) return;
   free(v->name); free(v->date); free(v->desc); free(v);
}
static inline int drmIoctl(int fd, unsigned long request, void *arg) { return kgdrm_ioctl(fd, request, arg); }
static inline int drmOpenWithType(const char *name, const char *busid, int type)
{ (void)name; (void)busid; (void)type; return kgdrm_open(KGDRM_DEV_PATH); }
static inline int drmGetMagic(int fd, drm_magic_t *m) { (void)fd; (void)m; return -EINVAL; }
static inline int drmCloseBufferHandle(int fd, uint32_t handle) { return kgdrm_gem_close(fd, handle); }
static inline int drmPrimeHandleToFD(int fd, uint32_t h, uint32_t flags, int *prime_fd)
{ (void)fd; (void)h; (void)flags; (void)prime_fd; errno = EOPNOTSUPP; return -1; }
static inline int drmPrimeFDToHandle(int fd, int prime_fd, uint32_t *h)
{ (void)fd; (void)prime_fd; (void)h; errno = EOPNOTSUPP; return -1; }

static inline int drmSyncobjCreate(int fd, uint32_t flags, uint32_t *h) { return kgdrm_syncobj_create(fd, flags, h); }
static inline int drmSyncobjDestroy(int fd, uint32_t h) { return kgdrm_syncobj_destroy(fd, h); }
static inline int drmSyncobjHandleToFD(int fd, uint32_t h, int *o) { (void)fd; (void)h; (void)o; errno = EOPNOTSUPP; return -EOPNOTSUPP; }
static inline int drmSyncobjFDToHandle(int fd, int o, uint32_t *h) { (void)fd; (void)o; (void)h; errno = EOPNOTSUPP; return -EOPNOTSUPP; }
static inline int drmSyncobjImportSyncFile(int fd, uint32_t h, int s) { (void)fd; (void)h; (void)s; errno = EOPNOTSUPP; return -EOPNOTSUPP; }
static inline int drmSyncobjExportSyncFile(int fd, uint32_t h, int *s) { (void)fd; (void)h; (void)s; errno = EOPNOTSUPP; return -EOPNOTSUPP; }
static inline int drmSyncobjWait(int fd, uint32_t *h, unsigned n, int64_t t, unsigned fl, uint32_t *first)
{ return kgdrm_syncobj_wait(fd, h, n, t, fl, first); }
static inline int drmSyncobjReset(int fd, const uint32_t *h, uint32_t n) { return kgdrm_syncobj_reset(fd, h, n); }
static inline int drmSyncobjSignal(int fd, const uint32_t *h, uint32_t n) { return kgdrm_syncobj_signal(fd, h, n); }
static inline int drmSyncobjTimelineSignal(int fd, const uint32_t *h, uint64_t *p, uint32_t n)
{ return kgdrm_syncobj_timeline_signal(fd, h, p, n); }
static inline int drmSyncobjTimelineWait(int fd, uint32_t *h, uint64_t *p, unsigned n, int64_t t, unsigned fl, uint32_t *first)
{ return kgdrm_syncobj_timeline_wait(fd, h, p, n, t, fl, first); }
static inline int drmSyncobjQuery(int fd, uint32_t *h, uint64_t *p, uint32_t n) { return kgdrm_syncobj_query(fd, h, p, n, 0); }
static inline int drmSyncobjQuery2(int fd, uint32_t *h, uint64_t *p, uint32_t n, uint32_t fl) { return kgdrm_syncobj_query(fd, h, p, n, fl); }
static inline int drmSyncobjTransfer(int fd, uint32_t d, uint64_t dp, uint32_t s, uint64_t sp, uint32_t fl)
{ return kgdrm_syncobj_transfer(fd, d, dp, s, sp, fl); }

/* One platform device when a KlimtGpu v0.7 adapter with the runtime up exists (kgdrm_drm.c). */
int  drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices);
void drmFreeDevices(drmDevicePtr devices[], int count);
int  drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device);
void drmFreeDevice(drmDevicePtr *device);
static inline int drmGetDeviceFromDevId(dev_t id, uint32_t flags, drmDevicePtr *device)
{ (void)id; (void)flags; (void)device; return -ENOENT; }
static inline char *drmGetDeviceNameFromFd2(int fd) { return kgdrm_is_fd(fd) ? strdup(KGDRM_DEV_PATH) : NULL; }
static inline char *drmGetRenderDeviceNameFromFd(int fd) { return drmGetDeviceNameFromFd2(fd); }
static inline int drmGetNodeTypeFromFd(int fd) { return kgdrm_is_fd(fd) ? DRM_NODE_RENDER : -1; }

#ifdef __cplusplus
}
#endif
#endif
