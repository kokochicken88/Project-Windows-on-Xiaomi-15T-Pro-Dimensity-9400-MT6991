// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/* kgdrm compat (Windows): ioctl() on kgdrm pseudo fds only. */
#ifndef KGDRM_SYS_IOCTL_H
#define KGDRM_SYS_IOCTL_H
#include <sys/ioccom.h>
#include "kgdrm.h"
static inline int ioctl(int fd, unsigned long request, void *arg) { return kgdrm_ioctl(fd, request, arg); }
#endif
