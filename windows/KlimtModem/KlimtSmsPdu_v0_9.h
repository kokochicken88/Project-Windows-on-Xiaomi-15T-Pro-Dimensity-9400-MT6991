// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2027 Ko_KO_CHICKEN
//
// KlimtSmsPdu_v0_9.h - SMS text <-> the binary form the network uses (3GPP TS 23.040 / 23.038). No Windows calls in here.
//
#ifndef KLIMT_SMS_PDU_H_
#define KLIMT_SMS_PDU_H_

typedef unsigned short  SMS_CH;                    // one UTF-16 unit
#define SMS_ESC  0x1B

typedef struct {
  SMS_CH  From[40];
  SMS_CH  Time[24];                                // 2027-01-01 14:22:33
  SMS_CH  Text[320];
  int     Ref;                                     // long SMS: same Ref = same message; -1 = a single one
  int     Part;
  int     Parts;
} SMS_IN;

static const SMS_CH  mGsm7[128] = {
  0x40, 0xA3, 0x24, 0xA5, 0xE8, 0xE9, 0xF9, 0xEC, 0xF2, 0xC7, 0x0A, 0xD8, 0xF8, 0x0D, 0xC5, 0xE5,
  0x394, 0x5F, 0x3A6, 0x393, 0x39B, 0x3A9, 0x3A0, 0x3A8, 0x3A3, 0x398, 0x39E, 0x20, 0xC6, 0xE6, 0xDF, 0xC9,
  0x20, 0x21, 0x22, 0x23, 0xA4, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F,
  0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
  0xA1, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F,
  0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0xC4, 0xD6, 0xD1, 0xDC, 0xA7,
  0xBF, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F,
  0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0xE4, 0xF6, 0xF1, 0xFC, 0xE0
};
static const unsigned short  mGsmExt[][2] = {
  { 0x0A, 0x0C }, { 0x14, 0x5E }, { 0x28, 0x7B }, { 0x29, 0x7D }, { 0x2F, 0x5C }, { 0x3C, 0x5B }, { 0x3D, 0x7E }, { 0x3E, 0x5D }, { 0x40, 0x7C }, { 0x65, 0x20AC }
};
#define SMS_EXT_N  ((int)(sizeof (mGsmExt) / sizeof (mGsmExt[0])))

static int
SmsNib (int h)
{
  return ((h >= '0') && (h <= '9')) ? h - '0' : ((h >= 'A') && (h <= 'F')) ? h - 'A' + 10 : ((h >= 'a') && (h <= 'f')) ? h - 'a' + 10 : -1;
}

/* 7 位元一個字，從第 Bit 位開始。 */
static int
SmsSept (const unsigned char *B, int Bit)
{
  int  k = Bit >> 3;
  int  s = Bit & 7;

  return ((B[k] >> s) | ((s > 1) ? (B[k + 1] << (8 - s)) : 0)) & 0x7F;
}

static int
SmsGsmOut (const unsigned char *B, int Bit, int N, SMS_CH *T, int Max)
{
  int  i;
  int  k;
  int  c;
  int  n   = 0;
  int  esc = 0;

  for (i = 0; (i < N) && (n + 1 < Max); i++) {
    c = SmsSept (B, Bit + i * 7);
    if (esc) {
      esc = 0;
      for (k = 0; (k < SMS_EXT_N) && (mGsmExt[k][0] != c); k++) {
      }

      T[n++] = (k < SMS_EXT_N) ? mGsmExt[k][1] : mGsm7[c];
    } else if (c == SMS_ESC) {
      esc = 1;
    } else {
      T[n++] = mGsm7[c];
    }
  }

  T[n] = 0;
  return n;
}

/* 收到的一則（含前面的服務中心）。回傳 1＝看得懂。 */
static int
SmsDecode (const char *Hex, int HexLen, SMS_IN *S)
{
  unsigned char  b[256 + 8];
  int            n;
  int            p;
  int            i;
  int            d;
  int            ton;
  int            first;
  int            dcs;
  int            ud;
  int            uh = 0;
  int            kind;
  int            left;

  for (i = 0; i < (int)sizeof (*S); i++) {
    ((unsigned char *)S)[i] = 0;
  }

  S->Ref = -1;
  for (i = 0; i < (int)sizeof (b); i++) {
    b[i] = 0;
  }

  if ((HexLen < 20) || ((HexLen & 1) != 0) || (HexLen / 2 > 256)) {
    return 0;
  }

  n = HexLen / 2;
  for (i = 0; i < n; i++) {
    if ((SmsNib (Hex[i * 2]) < 0) || (SmsNib (Hex[i * 2 + 1]) < 0)) {
      return 0;
    }

    b[i] = (unsigned char)(SmsNib (Hex[i * 2]) * 16 + SmsNib (Hex[i * 2 + 1]));
  }

  p = 1 + b[0];
  if (p + 3 > n) {
    return 0;
  }

  first = b[p++];
  if ((first & 3) != 0) {                          // 只有 DELIVER
    return 0;
  }

  d   = b[p++];                                    // 號碼有幾個半位元組
  ton = b[p++];
  if ((d > 20) || (p + (d + 1) / 2 + 10 > n)) {
    return 0;
  }

  if ((ton & 0x70) == 0x50) {                      // 文字名稱
    SmsGsmOut (b + p, 0, d * 4 / 7, S->From, 40);
  } else {
    i = 0;
    if ((ton & 0x70) == 0x10) {
      S->From[i++] = '+';
    }

    for (kind = 0; kind < d; kind++) {
      left = ((kind & 1) != 0) ? b[p + kind / 2] >> 4 : b[p + kind / 2] & 15;
      if (left < 15) {
        S->From[i++] = (SMS_CH)"0123456789*#abc"[left];
      }
    }
  }

  p  += (d + 1) / 2 + 1;                           // TP-PID
  dcs = b[p++];
  {
    static const char  f[] = "20..-..-.. ..:..:..";

    for (i = 0, left = 0; f[i] != 0; i++) {
      if ((i >= 2) && (f[i] == '.')) {
        kind = ((left & 1) != 0) ? b[p + left / 2] >> 4 : b[p + left / 2] & 15;
        left++;
        S->Time[i] = (SMS_CH)('0' + ((kind < 10) ? kind : 0));
      } else {
        S->Time[i] = (SMS_CH)f[i];
      }
    }
  }

  p += 7;
  ud = b[p++];
  // 0＝7 位元、1＝8 位元、2＝UCS-2
  kind = (dcs < 0x80) ? (dcs >> 2) & 3 : ((dcs & 0xF0) == 0xE0) ? 2 : ((dcs & 0xF0) == 0xF0) ? (dcs >> 2) & 1 : 0;
  if (kind == 3) {
    kind = 0;
  }

  left = n - p;
  if ((first & 0x40) != 0) {
    uh = b[p] + 1;
    if (uh > left) {
      return 0;
    }

    for (i = 1; i + 1 < uh; i += 2 + b[p + i + 1]) {
      if ((b[p + i] == 0) && (b[p + i + 1] == 3) && (i + 5 <= uh)) {
        S->Ref   = b[p + i + 2];
        S->Parts = b[p + i + 3];
        S->Part  = b[p + i + 4];
      } else if ((b[p + i] == 8) && (b[p + i + 1] == 4) && (i + 6 <= uh)) {
        S->Ref   = 0x10000 + b[p + i + 2] * 256 + b[p + i + 3];
        S->Parts = b[p + i + 4];
        S->Part  = b[p + i + 5];
      }
    }

    if ((S->Parts < 2) || (S->Part < 1) || (S->Part > S->Parts)) {
      S->Ref = -1;
    }
  }

  if (kind == 0) {
    d  = (uh * 8 + 6) / 7;                         // 表頭佔掉的字數（含補位）
    ud = (ud > left * 8 / 7) ? left * 8 / 7 : ud;
    SmsGsmOut (b + p, d * 7, (ud > d) ? ud - d : 0, S->Text, 320);
  } else {
    ud = (ud > left) ? left : ud;
    for (i = 0, d = uh; d + ((kind == 2) ? 1 : 0) < ud; d += kind) {
      S->Text[i++] = (kind == 2) ? (SMS_CH)(b[p + d] * 256 + b[p + d + 1]) : ((b[p + d] >= 0x20) && (b[p + d] < 0x7F)) ? b[p + d] : '.';
    }

    S->Text[i] = 0;
  }

  return 1;
}

/* 這個字在 7 位元字表裡的寫法：0..127、128+（前面要加 ESC）、-1＝沒有。 */
static int
SmsGsmIn (SMS_CH C)
{
  int  i;

  for (i = 0; i < 128; i++) {
    if ((mGsm7[i] == C) && (i != SMS_ESC)) {
      return i;
    }
  }

  for (i = 0; i < SMS_EXT_N; i++) {
    if (mGsmExt[i][1] == C) {
      return 128 + mGsmExt[i][0];
    }
  }

  return -1;
}

#define SMS_E_NUMBER  (-1)
#define SMS_E_EMPTY   (-2)
#define SMS_E_LONG    (-3)

/* 一則要送的簡訊。Hex 至少 400 字。回傳長度；負數＝為什麼不行。 */
static int
SmsEncode (const SMS_CH *To, const SMS_CH *Text, char *Hex)
{
  static const char  h[] = "0123456789ABCDEF";
  unsigned char      b[200];
  int                p = 0;
  int                n;
  int                i;
  int                c;
  int                k;
  int                bit;
  int                at;
  int                plus = 0;

  for (i = 0; i < (int)sizeof (b); i++) {
    b[i] = 0;
  }

  b[p++] = 0;                                      // 服務中心：用卡上的
  b[p++] = 0x01;                                   // SUBMIT，不要送達回報
  b[p++] = 0;
  at     = p;
  p     += 2;
  for (i = 0, n = 0; To[i] != 0; i++) {
    c = To[i];
    if ((c == ' ') || (c == '-') || (c == '(') || (c == ')')) {
      continue;
    }

    if ((c == '+') && (n == 0) && !plus) {
      plus = 1;
      continue;
    }

    c = ((c >= '0') && (c <= '9')) ? c - '0' : (c == '*') ? 10 : (c == '#') ? 11 : -1;
    if ((c < 0) || (n >= 20)) {
      return SMS_E_NUMBER;
    }

    b[p + n / 2] = (unsigned char)(((n & 1) == 0) ? (0xF0 | c) : ((b[p + n / 2] & 15) | (c << 4)));
    n++;
  }

  if (n == 0) {
    return SMS_E_NUMBER;
  }

  b[at]     = (unsigned char)n;
  b[at + 1] = plus ? 0x91 : 0x81;
  p        += (n + 1) / 2;
  b[p++]    = 0;
  for (i = 0, n = 0; Text[i] != 0; i++) {
    c = SmsGsmIn (Text[i]);
    if (c < 0) {
      break;
    }

    n += (c >= 128) ? 2 : 1;
  }

  if (Text[0] == 0) {
    return SMS_E_EMPTY;
  }

  if (Text[i] == 0) {
    if (n > 160) {
      return SMS_E_LONG;
    }

    b[p++] = 0;
    b[p++] = (unsigned char)n;
    for (i = 0, bit = 0; Text[i] != 0; i++) {
      c = SmsGsmIn (Text[i]);
      for (k = (c >= 128) ? 0 : 1; k < 2; k++, bit += 7) {
        n = (k == 0) ? SMS_ESC : (c & 127);
        b[p + bit / 8] |= (unsigned char)(n << (bit & 7));
        if ((bit & 7) > 1) {
          b[p + bit / 8 + 1] |= (unsigned char)(n >> (8 - (bit & 7)));
        }
      }
    }

    p += (bit + 7) / 8;
  } else {
    for (n = 0; Text[n] != 0; n++) {
    }

    if (n > 70) {
      return SMS_E_LONG;
    }

    b[p++] = 8;
    b[p++] = (unsigned char)(n * 2);
    for (i = 0; i < n; i++) {
      b[p++] = (unsigned char)(Text[i] >> 8);
      b[p++] = (unsigned char)Text[i];
    }
  }

  for (i = 0; i < p; i++) {
    Hex[i * 2]     = h[b[i] >> 4];
    Hex[i * 2 + 1] = h[b[i] & 15];
  }

  Hex[p * 2] = 0;
  return p * 2;
}

#endif
