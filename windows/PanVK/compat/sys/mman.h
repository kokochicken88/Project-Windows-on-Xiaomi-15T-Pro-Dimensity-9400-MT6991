// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/* kgdrm compat (Windows): mmap()/munmap() for kgdrm pseudo fds (BO CPU mappings via Lock2). */
#ifndef KGDRM_SYS_MMAN_H
#define KGDRM_SYS_MMAN_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "kgdrm.h"
#define PROT_NONE   0x0
#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define PROT_EXEC   0x4
#define MAP_SHARED  0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED   0x10
#define MAP_ANONYMOUS 0x20
#define MAP_FAILED  ((void *)-1)
static inline void *mmap(void *addr, size_t len, int prot, int flags, int fd, int64_t off)
{ return kgdrm_mmap(addr, len, prot, flags, fd, off); }
static inline int munmap(void *addr, size_t len) { return kgdrm_munmap(addr, len); }
/* pandecode's write protection of decoded memory: not available, silently skipped. */
static inline int mprotect(void *addr, size_t len, int prot) { (void)addr; (void)len; (void)prot; return 0; }
#endif
