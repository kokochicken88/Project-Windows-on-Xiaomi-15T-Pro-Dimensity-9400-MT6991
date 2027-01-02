// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/* kgdrm compat (Windows): poll() is never usable on Windows here (no sync_file fds). */
#ifndef KGDRM_POLL_H
#define KGDRM_POLL_H
#include <errno.h>
#define POLLIN   0x001
#define POLLPRI  0x002
#define POLLOUT  0x004
#define POLLERR  0x008
#define POLLHUP  0x010
#define POLLNVAL 0x020
struct pollfd { int fd; short events; short revents; };
typedef unsigned long nfds_t;
static inline int poll(struct pollfd *fds, nfds_t n, int timeout)
{ (void)fds; (void)n; (void)timeout; errno = ENOSYS; return -1; }
#endif
