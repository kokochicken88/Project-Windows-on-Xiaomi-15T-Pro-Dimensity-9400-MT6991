// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/* kgdrm compat (Windows): the request numbers of the DRM ioctls, as drm-uapi/drm.h builds them.
 * Bits 31:30 = direction (1 = to the driver, 2 = from it), 29:16 = size of the argument, 15:8 = 'd', 7:0 = number. */
#ifndef KGDRM_SYS_IOCCOM_H
#define KGDRM_SYS_IOCCOM_H
#define KGDRM_REQ(dir, group, num, size) \
   ((unsigned long)((dir) * 0x40000000u + (unsigned)(size) * 0x10000u + (unsigned)(group) * 0x100u + (unsigned)(num)))
#define _IO(group, num)       KGDRM_REQ(0u, group, num, 0)
#define _IOW(group, num, t)   KGDRM_REQ(1u, group, num, sizeof(t))
#define _IOR(group, num, t)   KGDRM_REQ(2u, group, num, sizeof(t))
#define _IOWR(group, num, t)  KGDRM_REQ(3u, group, num, sizeof(t))
#endif
