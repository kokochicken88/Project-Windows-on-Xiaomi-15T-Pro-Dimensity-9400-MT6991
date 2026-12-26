// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  klimtvdec_fmt_v0_9_0.h - the few printf forms that KlimtVdecHost.h uses, in EDK2 notation (%a = text, %lx = 64 bit):
  %u %d %x %lx %lu %a %c %%, with width and leading zeros.  No library, any IRQL.
*/
#ifndef KLIMTVDEC_FMT_V0_9_0_H
#define KLIMTVDEC_FMT_V0_9_0_H

static UINT32
KvFormat (CHAR8 *Out, UINT32 Size, CONST CHAR8 *F, va_list A)
{
    UINT32       n = 0, Width, Zero, Long, k, Base;
    UINT64       V;
    CHAR8        Num[24];
    CONST CHAR8  *S;
    BOOLEAN      Neg;

#define KV_PUT(c)  do { if (n + 1 < Size) { Out[n++] = (c); } } while (0)
    for ( ; *F != 0; F++) {
        if (*F != '%') {
            KV_PUT (*F);
            continue;
        }

        F++;
        Zero  = 0;
        Width = 0;
        Long  = 0;
        if (*F == '0') {
            Zero = 1;
            F++;
        }

        while ((*F >= '0') && (*F <= '9')) {
            Width = Width * 10 + (UINT32)(*F - '0');
            F++;
        }

        while (*F == 'l') {
            Long = 1;
            F++;
        }

        if (*F == 0) {
            break;
        }

        if (*F == 'a') {
            S = va_arg (A, CONST CHAR8 *);
            S = (S == NULL) ? "(null)" : S;
            for (k = 0; S[k] != 0; k++) {
                KV_PUT (S[k]);
            }

            for ( ; k < Width; k++) {
                KV_PUT (' ');
            }
        } else if (*F == 'c') {
            KV_PUT ((CHAR8)va_arg (A, int));
        } else if ((*F == 'u') || (*F == 'd') || (*F == 'x')) {
            V    = (Long != 0) ? va_arg (A, UINT64) : (UINT64)va_arg (A, UINT32);
            Neg  = FALSE;
            Base = (*F == 'x') ? 16 : 10;
            if ((*F == 'd') && (Long == 0) && ((INT32)(UINT32)V < 0)) {
                Neg = TRUE;
                V   = 0 - (UINT64)(INT64)(INT32)(UINT32)V;
            }

            k = 0;
            do {
                Num[k++] = "0123456789abcdef"[V % Base];
                V       /= Base;
            } while ((V != 0) && (k < sizeof (Num)));

            if (Neg && (Zero != 0)) {
                KV_PUT ('-');
            }

            while (Width > k + (Neg ? 1U : 0U)) {
                KV_PUT ((Zero != 0) ? '0' : ' ');
                Width--;
            }

            if (Neg && (Zero == 0)) {
                KV_PUT ('-');
            }

            while (k != 0) {
                KV_PUT (Num[--k]);
            }
        } else {
            KV_PUT (*F);
        }
    }

#undef KV_PUT
    if (Size != 0) {
        Out[n] = 0;
    }

    return n;
}

#endif
