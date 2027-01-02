/*
 * kgdrm_drm.c - libdrm device enumeration for Mesa on Windows: one "platform" device whose render
 * node is KGDRM_DEV_PATH when a KlimtGpu v0.7 adapter with its GPU runtime up exists.
 *
 * Copyright (c) 2026 Ko_KO_CHICKEN
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "xf86drm.h"

static drmDevicePtr
kg_make_device(void)
{
   drmDevicePtr d = calloc(1, sizeof(*d));
   char **nodes = calloc(DRM_NODE_MAX, sizeof(char *));
   drmPlatformBusInfoPtr bus = calloc(1, sizeof(*bus));
   drmPlatformDeviceInfoPtr info = calloc(1, sizeof(*info));
   char **compat = calloc(2, sizeof(char *));

   if (!d || !nodes || !bus || !info || !compat) {
      free(d); free(nodes); free(bus); free(info); free(compat);
      return NULL;
   }
   nodes[DRM_NODE_RENDER] = strdup(KGDRM_DEV_PATH);
   compat[0] = strdup("arm,mali-valhall-csf");
   strcpy(bus->fullname, "/klimt/gpu@48000000");
   info->compatible = compat;
   d->nodes = nodes;
   d->available_nodes = 1 << DRM_NODE_RENDER;
   d->bustype = DRM_BUS_PLATFORM;
   d->businfo.platform = bus;
   d->deviceinfo.platform = info;
   return d;
}

void
drmFreeDevice(drmDevicePtr *device)
{
   drmDevicePtr d;

   if (!device || !*device)
      return;
   d = *device;
   if (d->nodes) {
      for (int i = 0; i < DRM_NODE_MAX; i++)
         free(d->nodes[i]);
      free(d->nodes);
   }
   if (d->deviceinfo.platform) {
      if (d->deviceinfo.platform->compatible) {
         for (char **c = d->deviceinfo.platform->compatible; *c; c++)
            free(*c);
         free(d->deviceinfo.platform->compatible);
      }
      free(d->deviceinfo.platform);
   }
   free(d->businfo.platform);
   free(d);
   *device = NULL;
}

void
drmFreeDevices(drmDevicePtr devices[], int count)
{
   if (!devices)
      return;
   for (int i = 0; i < count; i++)
      drmFreeDevice(&devices[i]);
}

int
drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
   (void)flags;
   if (!kgdrm_probe())        /* an adapter with the runtime up must exist */
      return 0;
   if (!devices || max_devices < 1)
      return 1;
   devices[0] = kg_make_device();
   return devices[0] ? 1 : -ENOMEM;
}

int
drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
   (void)flags;
   if (!device)
      return -EINVAL;
   if (!kgdrm_is_fd(fd))
      return -ENODEV;
   *device = kg_make_device();
   return *device ? 0 : -ENOMEM;
}
