// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026-2027 Ko_KO_CHICKEN
/*
 * KlimtModemEth_v0_9.c - makes the modem's plain IP link look like an Ethernet network with a router on it.
 *
 * 數據機那邊只有一個 IP 位址、沒有 MAC、沒有 DHCP。這裡在驅動裡面扮演「路由器」：
 * 回答 ARP、DHCP、IPv6 鄰居詢問與路由器詢問，Windows 就會像插了網路線一樣自己設定好。
 * 廣播、多點傳送、來源位址不是電信商給的封包都不送出去（省流量，也避免電信商因為來源不對把連線收掉）。
 * 純計算，不碰硬體也不碰 NDIS，所以可以整段在 PC 上測。
 */
#include "KlimtModemOs_v0_9.h"

const UINT8              gEthHost[6] = { 0x02, 0x4B, 0x4C, 0x4D, 0x54, 0x01 };
static const UINT8       mGwMac[6]   = { 0x02, 0x4B, 0x4C, 0x4D, 0x54, 0xFE };
static const UINT8       mBcast[6]   = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

#define DNS_1  0x08080808U                          // 兩個都在這台手機上測過會回答
#define DNS_2  0x01010101U
#define LEASE  3600U

static UINT32
G16 (const UINT8 *P)
{
  return ((UINT32)P[0] << 8) | P[1];
}

static UINT32
G32 (const UINT8 *P)
{
  return (G16 (P) << 16) | G16 (P + 2);
}

static VOID
S16 (UINT8 *P, UINT32 V)
{
  P[0] = (UINT8)(V >> 8);
  P[1] = (UINT8)V;
}

static VOID
S32 (UINT8 *P, UINT32 V)
{
  S16 (P, V >> 16);
  S16 (P + 2, V);
}

static UINT32
Sum (const UINT8 *P, UINT32 N, UINT32 S)
{
  UINT32  i;

  for (i = 0; i + 1 < N; i += 2) {
    S += G16 (P + i);
  }

  if ((N & 1) != 0) {
    S += (UINT32)P[N - 1] << 8;
  }

  while ((S >> 16) != 0) {
    S = (S & 0xFFFF) + (S >> 16);
  }

  return S;
}

/* 有了（或沒了）位址：挑一個最小、我們的位址在裡面又不是頭尾的網段，旁邊的位址當路由器。 */
VOID
EthSetIp (ETH_NET *E, UINT32 Ip)
{
  UINT32  b;
  UINT32  h;

  E->Ip   = Ip;
  E->Gw   = 0;
  E->Mask = 0;
  if (Ip == 0) {
    return;
  }

  for (b = 2; b < 24; b++) {
    h = Ip & ((1U << b) - 1);
    if ((h != 0) && (h != (1U << b) - 1)) {
      E->Mask = ~((1U << b) - 1);
      E->Gw   = (Ip & E->Mask) | ((h == 1) ? 2U : 1U);
      return;
    }
  }
}

/* 數據機給的 IP 封包前面要加的 14 bytes。回傳標頭長度。 */
UINT32
EthHead (UINT8 *F, const UINT8 *Ip)
{
  CopyMem (F, gEthHost, 6);
  CopyMem (F + 6, mGwMac, 6);
  S16 (F + 12, ((Ip[0] >> 4) == 6) ? 0x86DD : 0x0800);
  return ETH_HDR;
}

/* 把記著的網路通告再給 Windows 一次。 */
UINT32
EthRa (const ETH_NET *E, UINT8 *R)
{
  if (E->RaLen == 0) {
    return 0;
  }

  CopyMem (R + ETH_HDR, E->Ra, E->RaLen);
  EthHead (R, R + ETH_HDR);
  if (R[ETH_HDR + 24] == 0xFF) {                    // 目的地是多點傳送：MAC 也要是
    R[0] = 0x33;
    R[1] = 0x33;
    CopyMem (R + 2, R + ETH_HDR + 36, 4);
  }

  return ETH_HDR + E->RaLen;
}

static UINT32
EthArp (ETH_NET *E, const UINT8 *F, UINT32 N, UINT8 *R)
{
  UINT32  Who;

  if ((N < 42) || (G16 (F + 14) != 1) || (G16 (F + 16) != 0x0800) || (F[18] != 6) || (F[19] != 4) || (G16 (F + 20) != 1)) {
    return 0;
  }

  Who = G32 (F + 38);
  if ((E->Ip == 0) || (Who == E->Ip) || (Who == 0) || (Who == G32 (F + 28)) || ((Who & 0xFFFF0000U) == 0xA9FE0000U)) {
    return 0;                                       // 問自己的位址＝檢查有沒有人用：不能回答
  }

  ZeroMem (R, 60);
  CopyMem (R, F + 22, 6);
  CopyMem (R + 6, mGwMac, 6);
  CopyMem (R + 12, F + 12, 8);
  S16 (R + 20, 2);
  CopyMem (R + 22, mGwMac, 6);
  S32 (R + 28, Who);
  CopyMem (R + 32, F + 22, 10);
  E->Arp++;
  return 60;
}

static UINT8 *
Opt (UINT8 *O, UINT32 Id, UINT32 N, UINT32 V)
{
  O[0] = (UINT8)Id;
  O[1] = (UINT8)N;
  if (N == 1) {
    O[2] = (UINT8)V;
  } else {
    S32 (O + 2, V);
  }

  return O + 2 + N;
}

/* DHCP：只有一個位址可以給。D＝BOOTP 開頭，N＝長度。 */
static UINT32
EthDhcp (ETH_NET *E, const UINT8 *F, const UINT8 *D, UINT32 N, UINT8 *R)
{
  UINT32  o;
  UINT32  Type = 0;
  UINT32  Req  = 0;
  UINT32  Srv  = 0;
  UINT32  Ci;
  UINT32  Ans;
  UINT32  Dst;
  UINT32  L;
  UINT32  s;
  UINT8   *B;
  UINT8   *P;

  if ((E->Ip == 0) || (N < 244) || (D[0] != 1) || (D[1] != 1) || (D[2] != 6) || (G32 (D + 236) != 0x63825363U)) {
    return 0;
  }

  for (o = 240; (o < N) && (D[o] != 255); ) {
    if (D[o] == 0) {
      o++;
      continue;
    }

    if ((o + 2 > N) || (o + 2 + D[o + 1] > N)) {
      break;
    }

    if ((D[o] == 53) && (D[o + 1] == 1)) {
      Type = D[o + 2];
    } else if ((D[o] == 50) && (D[o + 1] == 4)) {
      Req = G32 (D + o + 2);
    } else if ((D[o] == 54) && (D[o + 1] == 4)) {
      Srv = G32 (D + o + 2);
    }

    o += 2 + D[o + 1];
  }

  Ci = G32 (D + 12);
  if (Type == 1) {
    Ans = 2;
  } else if (Type == 3) {
    if ((Srv != 0) && (Srv != E->Gw)) {
      return 0;                                     // 它選了別人
    }

    Ans = (((Req != 0) ? Req : Ci) == E->Ip) ? 5 : 6;
  } else if (Type == 8) {
    Ans = 5;
  } else {
    return 0;
  }

  ZeroMem (R, ETH_HDR + 28 + 300);
  B = R + ETH_HDR + 28;
  B[0] = 2;
  B[1] = 1;
  B[2] = 6;
  CopyMem (B + 4, D + 4, 4);                        // xid
  CopyMem (B + 10, D + 10, 2);                      // flags
  CopyMem (B + 28, D + 28, 16);                     // chaddr
  S32 (B + 236, 0x63825363U);
  P = Opt (B + 240, 53, 1, Ans);
  P = Opt (P, 54, 4, E->Gw);
  if (Ans != 6) {
    if (Type == 8) {
      S32 (B + 12, Ci);
    } else {
      S32 (B + 12, (Type == 3) ? Ci : 0);
      S32 (B + 16, E->Ip);
      P = Opt (P, 51, 4, LEASE);
    }

    S32 (B + 20, E->Gw);
    P    = Opt (P, 1, 4, E->Mask);
    P    = Opt (P, 3, 4, E->Gw);
    P[0] = 6;
    P[1] = 8;
    S32 (P + 2, DNS_1);
    S32 (P + 6, DNS_2);
    P += 10;
  }

  *P++ = 255;
  L    = (UINT32)(P - B);
  L    = MAX (L, 300U);
  Dst  = ((Ans != 6) && (Ci != 0)) ? Ci : 0xFFFFFFFFU;
  CopyMem (R, (Dst == 0xFFFFFFFFU) ? mBcast : F + 6, 6);
  CopyMem (R + 6, mGwMac, 6);
  S16 (R + 12, 0x0800);
  R[14] = 0x45;
  S16 (R + 16, 28 + L);
  R[22] = 64;
  R[23] = 17;
  S32 (R + 26, E->Gw);
  S32 (R + 30, Dst);
  S16 (R + 24, 0xFFFF ^ Sum (R + 14, 20, 0));
  S16 (R + 34, 67);
  S16 (R + 36, 68);
  S16 (R + 38, 8 + L);
  s = 0xFFFF ^ Sum (R + 34, 8 + L, Sum (R + 26, 8, 17 + 8 + L));
  S16 (R + 40, (s == 0) ? 0xFFFF : s);
  if (Ans == 2) {
    E->Offer++;
  } else if (Ans == 5) {
    E->Ack++;
  } else {
    E->Nak++;
  }

  return ETH_HDR + 28 + L;
}

/* 鄰居詢問：除了「檢查我要用的位址有沒有人用」，問誰都說是我（路由器）。 */
static UINT32
EthNd (ETH_NET *E, const UINT8 *F, UINT32 N, UINT8 *R)
{
  const UINT8  *I = F + ETH_HDR;
  UINT32       i;
  UINT32       z;

  if ((N < ETH_HDR + 64) || (I[7] != 255) || (I[48] == 0xFF)) {
    return 0;
  }

  for (i = 0, z = 0; i < 16; i++) {
    z |= I[8 + i];
  }

  if ((z == 0) || (CompareMem (I + 8, I + 48, 16) == 0)) {
    return 0;
  }

  ZeroMem (R, ETH_HDR + 72);
  CopyMem (R, F + 6, 6);
  CopyMem (R + 6, mGwMac, 6);
  S16 (R + 12, 0x86DD);
  R[14] = 0x60;
  S16 (R + 18, 32);
  R[20] = 58;
  R[21] = 255;
  CopyMem (R + 22, I + 48, 16);
  CopyMem (R + 38, I + 8, 16);
  R[54] = 136;
  R[58] = 0xE0;                                     // 路由器、回答、覆蓋
  CopyMem (R + 62, I + 48, 16);
  R[78] = 2;
  R[79] = 1;
  CopyMem (R + 80, mGwMac, 6);
  S16 (R + 56, 0xFFFF ^ Sum (R + 54, 32, Sum (R + 22, 32, 32 + 58)));
  E->Nd++;
  return ETH_HDR + 72;
}

/*
 * Windows 送出來的一個框。回傳要送給數據機的 IP 長度（內容在 F + 14），0＝不送。
 * *Rn＝要回給 Windows 的框有多長（放在 R，至少 ETH_REPLY bytes），0＝沒有。
 */
UINT32
EthFromOs (ETH_NET *E, const UINT8 *F, UINT32 N, UINT8 *R, UINT32 *Rn)
{
  const UINT8  *I = F + ETH_HDR;
  UINT32       T;
  UINT32       H;
  UINT32       Dst;

  *Rn = 0;
  if (N < ETH_HDR + 20) {
    return 0;
  }

  N -= ETH_HDR;
  T  = G16 (F + 12);
  if (T == 0x0806) {
    *Rn = EthArp (E, F, N + ETH_HDR, R);
    return 0;
  }

  if (T == 0x0800) {
    H = (UINT32)(I[0] & 15) * 4;
    T = G16 (I + 2);
    if (((I[0] >> 4) != 4) || (H < 20) || (T < H) || (T > N)) {
      return 0;
    }

    Dst = G32 (I + 16);
    if ((I[9] == 17) && (T >= H + 8) && ((G16 (I + 6) & 0x3FFF) == 0) && (G16 (I + H) == 68) && (G16 (I + H + 2) == 67)) {
      *Rn = EthDhcp (E, F, I + H + 8, T - H - 8, R);
      return 0;
    }

    if ((E->Ip == 0) || (G32 (I + 12) != E->Ip) || (Dst >= 0xE0000000U) || (Dst == (E->Ip | ~E->Mask)) || (Dst == E->Gw) || (Dst == E->Ip) || ((Dst >> 24) == 0) || ((Dst >> 24) == 127) || ((Dst >> 16) == 0xA9FE)) {
      E->Drop++;
      return 0;
    }

    return T;
  }

  if ((T == 0x86DD) && (N >= 40) && ((I[0] >> 4) == 6)) {
    T = 40 + G16 (I + 4);
    if (T > N) {
      return 0;
    }

    if ((I[6] == 58) && (T >= 48)) {
      if (I[40] == 133) {
        *Rn = EthRa (E, R);
        return 0;
      }

      if (I[40] == 135) {
        *Rn = (E->RaLen != 0) ? EthNd (E, F, ETH_HDR + T, R) : 0;
        return 0;
      }

      if ((I[40] == 134) || (I[40] == 136) || (I[40] == 137)) {
        return 0;
      }
    }

    if ((E->RaLen == 0) || (CompareMem (I + 8, E->Pre, 8) != 0) || ((I[24] & 0xE0) != 0x20)) {
      E->Drop++;                                    // 只送：電信商給的網段 → 網際網路上的一般位址
      return 0;
    }

    return T;
  }

  return 0;
}
