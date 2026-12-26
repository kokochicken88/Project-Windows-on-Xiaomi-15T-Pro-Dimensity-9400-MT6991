// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/* kgdrm compat (Windows): BSD err.h subset. */
#ifndef KGDRM_ERR_H
#define KGDRM_ERR_H
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
static inline void verrx(int code, const char *fmt, va_list ap)
{ vfprintf(stderr, fmt, ap); fputc('\n', stderr); exit(code); }
static inline void errx(int code, const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); verrx(code, fmt, ap); va_end(ap); }
static inline void err(int code, const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); verrx(code, fmt, ap); va_end(ap); }
static inline void warnx(const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
static inline void warn(const char *fmt, ...)
{ va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
#endif
