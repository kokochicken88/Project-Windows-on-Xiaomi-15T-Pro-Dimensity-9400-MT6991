// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
//
// KlimtModemStr_v0_9.c - the few string helpers the core uses. Print format follows EDK II PrintLib:
//   %a ASCII 字串、%u %d %x %c、l＝64 位元、寬度、- 靠左、0 補零；十六進位是大寫。
//
#include "KlimtModemOs_v0_9.h"

INTN
CompareMem (const VOID *A, const VOID *B, UINTN N)
{
  const UINT8  *a = (const UINT8 *)A;
  const UINT8  *b = (const UINT8 *)B;

  for ( ; N != 0; N--, a++, b++) {
    if (*a != *b) {
      return (INTN)*a - (INTN)*b;
    }
  }

  return 0;
}

UINTN
AsciiStrLen (const CHAR8 *S)
{
  UINTN  n = 0;

  while (S[n] != 0) {
    n++;
  }

  return n;
}

UINTN
AsciiStrSize (const CHAR8 *S)
{
  return AsciiStrLen (S) + 1;
}

INTN
AsciiStrnCmp (const CHAR8 *A, const CHAR8 *B, UINTN N)
{
  for ( ; N != 0; N--, A++, B++) {
    if ((*A != *B) || (*A == 0)) {
      return (INTN)(UINT8)*A - (INTN)(UINT8)*B;
    }
  }

  return 0;
}

INTN
AsciiStrCmp (const CHAR8 *A, const CHAR8 *B)
{
  return AsciiStrnCmp (A, B, (UINTN)-1);
}

static UINT8
Up8 (CHAR8 c)
{
  return (UINT8)(((c >= 'a') && (c <= 'z')) ? (c - 32) : c);
}

INTN
AsciiStriCmp (const CHAR8 *A, const CHAR8 *B)
{
  while ((*A != 0) && (Up8 (*A) == Up8 (*B))) {
    A++;
    B++;
  }

  return (INTN)Up8 (*A) - (INTN)Up8 (*B);
}

CHAR8 *
AsciiStrStr (const CHAR8 *S, const CHAR8 *Find)
{
  UINTN  n = AsciiStrLen (Find);

  for ( ; ; S++) {
    if (AsciiStrnCmp (S, Find, n) == 0) {
      return (CHAR8 *)(ULONG_PTR)S;
    }

    if (*S == 0) {
      return NULL;
    }
  }
}

UINTN
AsciiStrDecimalToUintn (const CHAR8 *S)
{
  UINTN  v = 0;

  while ((*S == ' ') || (*S == '\t')) {
    S++;
  }

  while ((*S >= '0') && (*S <= '9')) {
    v = v * 10 + (UINTN)(*S++ - '0');
  }

  return v;
}

VOID
AsciiStrnCpyS (CHAR8 *D, UINTN Max, const CHAR8 *S, UINTN N)
{
  UINTN  i;

  if (Max == 0) {
    return;
  }

  for (i = 0; (i + 1 < Max) && (i < N) && (S[i] != 0); i++) {
    D[i] = S[i];
  }

  D[i] = 0;
}

VOID
AsciiStrCpyS (CHAR8 *D, UINTN Max, const CHAR8 *S)
{
  AsciiStrnCpyS (D, Max, S, (UINTN)-1);
}

UINTN
AsciiVSPrint (CHAR8 *D, UINTN Size, const CHAR8 *F, va_list A)
{
  UINTN        n = 0;
  CHAR8        t[24];
  const CHAR8  *s;
  UINTN        len;
  UINTN        w;
  UINTN        z;
  UINT64       v;
  UINT32       base;
  int          left;
  int          zero;
  int          lng;
  int          neg;

#define PUT(c)  do { if (n + 1 < Size) { D[n++] = (CHAR8)(c); } } while (0)
  if (Size == 0) {
    return 0;
  }

  for ( ; *F != 0; F++) {
    if (*F != '%') {
      PUT (*F);
      continue;
    }

    left = zero = lng = neg = 0;
    w    = 0;
    for (F++; (*F == '-') || (*F == '0'); F++) {
      if (*F == '-') {
        left = 1;
      } else {
        zero = 1;
      }
    }

    for ( ; (*F >= '0') && (*F <= '9'); F++) {
      w = w * 10 + (UINTN)(*F - '0');
    }

    for ( ; *F == 'l'; F++) {
      lng = 1;
    }

    s    = t;
    len  = 0;
    base = 10;
    switch (*F) {
      case 0:
        D[n] = 0;
        return n;
      case 'a':
        s = va_arg (A, const CHAR8 *);
        if (s == NULL) {
          s = "<null string>";
        }

        len  = AsciiStrLen (s);
        zero = 0;
        break;
      case 'c':
        t[0] = (CHAR8)va_arg (A, int);
        len  = 1;
        zero = 0;
        break;
      case 'x':
        base = 16;
      // fall through
      case 'u':
      case 'd':
        if (lng) {
          v = va_arg (A, UINT64);
        } else if (*F == 'd') {
          v = (UINT64)(INT64)va_arg (A, INT32);
        } else {
          v = va_arg (A, UINT32);
        }

        if ((*F == 'd') && ((INT64)v < 0)) {
          neg = 1;
          v   = 0 - v;
        }

        z = sizeof (t);
        do {
          t[--z] = "0123456789ABCDEF"[v % base];
          v     /= base;
        } while (v != 0);

        s   = t + z;
        len = sizeof (t) - z;
        break;
      default:
        t[0] = *F;
        len  = 1;
        zero = 0;
        break;
    }

    z = (w > len + (UINTN)neg) ? w - len - (UINTN)neg : 0;
    if (!left && !zero) {
      for ( ; z != 0; z--) {
        PUT (' ');
      }
    }

    if (neg) {
      PUT ('-');
    }

    if (!left) {
      for ( ; z != 0; z--) {
        PUT ('0');
      }
    }

    for ( ; len != 0; len--, s++) {
      PUT (*s);
    }

    for ( ; z != 0; z--) {
      PUT (' ');
    }
  }

  D[n] = 0;
  return n;
#undef PUT
}

UINTN
AsciiSPrint (CHAR8 *D, UINTN Size, const CHAR8 *F, ...)
{
  va_list  A;
  UINTN    n;

  va_start (A, F);
  n = AsciiVSPrint (D, Size, F, A);
  va_end (A);
  return n;
}
