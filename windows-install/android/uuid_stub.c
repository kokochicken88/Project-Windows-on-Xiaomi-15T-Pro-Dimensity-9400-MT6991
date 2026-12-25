// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
#include <sys/random.h>
#include <stdlib.h>
#include <uuid/uuid.h>
void uuid_generate(uuid_t out)
{
    size_t got = 0;
    while (got < 16) {
        ssize_t r = getrandom(out + got, 16 - got, 0);
        if (r <= 0) abort();                 /* never hand out a predictable GUID */
        got += (size_t)r;
    }
    out[6] = (unsigned char)((out[6] & 0x0F) | 0x40);   /* version 4 */
    out[8] = (unsigned char)((out[8] & 0x3F) | 0x80);   /* RFC 4122 variant */
}
