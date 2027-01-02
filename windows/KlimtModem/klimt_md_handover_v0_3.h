// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
//
// klimt_md_handover_v0_3.h - what KlimtMdProbeDxe v0.46 (UEFI) leaves in RAM for KlimtModem.sys (Windows).
// One block of 80 MB at one of the fixed addresses below, typed EfiReservedMemoryType, so Windows never uses it.
// 內容有這支手機自己的 NVRAM 副本：只留在 RAM，不寫到任何地方，也不要拿出手機。
//
#ifndef KLIMT_MD_HANDOVER_H_
#define KLIMT_MD_HANDOVER_H_

#define KMH_MAGIC      0x31484D4BU         // "KMH1"
#define KMH_VERSION    3U
#define KMH_SIZE       0x05000000U         // 80 MB
#define KMH_HDR        0x00010000U         // 第一個 64 KB 只放表頭
#define KMH_READY      0x30594452U         // "RDY0"：數據機已經在 UEFI 裡就緒（HS2）、射頻關著；服務狀態在 StOff
#define KMH_TAKEN      0x4E4B4154U         // "TAKN"：Windows 驅動已經接手過，同一次開機不能再來一次
#define KMH_CANDS      { 0xDC000000ULL, 0xC2000000ULL, 0xA0000000ULL, 0x158000000ULL }
#define KMH_CAND_N     4U

#define KMF_MAGIC      0x31464D4BU         // "KMF1"
#define KMF_PATH       192U
#define KMF_MAX        1024U

typedef struct {
  UINT32    Magic;
  UINT32    Version;
  UINT32    HdrBytes;                      // sizeof (KMH_HEADER)
  UINT32    HdrSum;                        // KmhSum32（計算時這欄當 0，State 也當 0）
  UINT32    State;
  UINT32    UefiVer;                       // 0x45
  UINT64    Base;
  UINT64    Size;
  UINT64    SmemNc;
  UINT64    SmemNcSz;
  UINT64    SmemC;
  UINT64    SmemCSz;
  UINT32    BootExp;
  UINT32    PwrCon;
  UINT32    BootSt[2];
  UINT32    PmicOk;
  UINT32    MdRomSize;
  UINT32    TagOff;
  UINT32    TagSize;
  UINT32    DrdiOff;
  UINT32    DrdiSize;
  UINT32    FsOff;
  UINT32    FsSize;
  UINT32    FsCount;
  UINT32    DpOff;                         // DPMAIF 的環與緩衝（驅動自己初始化）
  UINT32    DpSize;
  UINT32    Pad;
  UINT64    TagSum;
  UINT64    DrdiSum;
  UINT64    FsSum;
  UINT32    GoMs;                          // UEFI 放行的時間（從 UEFI 驅動啟動算起）
  UINT32    Hs1Ms;                         // 放行後多久收到第一個握手
  UINT32    DpUp;                          // 1＝DPMAIF 已經由 UEFI 啟動，用的就是 DpOff 那一塊
  UINT32    DpCg;
  UINT32    DpCk;
  UINT32    StOff;                         // KMS_STATE
  UINT32    StSize;
  UINT32    Pad2;
  UINT64    StSum;
} KMH_HEADER;

// 服務進行到哪裡：序號、檔案快取、開著的檔案。Off 都從 KMS_STATE 開頭算
#define KMS_MAGIC      0x31534D4BU         // "KMS1"
#define KMS_SLOTS      8U

typedef struct {
  UINT32    Magic;
  UINT32    Bytes;
  UINT32    CacheSz;                       // sizeof (FS_CACHE)：兩邊的程式要一樣
  UINT32    CacheN;
  UINT32    CacheOff;                      // FS_CACHE[CacheN]；Data 欄放的是 Off（沒有內容就是 0）
  UINT32    HndSz;
  UINT32    HndN;
  UINT32    HndOff;                        // FS_HND[HndN]；Ents 欄放的是 Off
  UINT32    EntSz;
  UINT32    SlotN;
  UINT32    SlotSz;
  UINT32    SlotOff;
  UINT32    SlotLen[KMS_SLOTS];
  UINT32    SlotOpen[KMS_SLOTS];
  UINT32    RpcSeq;
  UINT32    FsSeq;
  UINT32    PollSeq;
  UINT32    CwH;
  UINT32    CrH;
  UINT32    CrDe[4];
  UINT32    Opaque;
  UINT32    AmmsState;
  UINT32    AmmsTotal;
  UINT32    Eind;
  UINT32    Alive;
  UINT32    Hs2Ms;                         // 放行後多久就緒
  UINT32    EndMs;                         // UEFI 停止服務的時間（從 UEFI 驅動啟動算起）
  UINT32    Rx;
  UINT32    Fs;
  UINT32    Rpc;
  UINT32    Pad;
} KMS_STATE;

// 交接之後 UEFI 每 0.2 s 看一眼，記在整塊開頭 +0x1000（不在檢查值裡）
#define KMN_OFF        0x1000U
#define KMN_MAGIC      0x314E4D4BU         // "KMN1"

typedef struct {
  UINT32    Magic;
  UINT32    Looks;
  UINT32    LastMs;
  UINT32    LastRch;
  UINT32    BadMs;                         // 第一次看到數據機出錯（0＝沒有）
  UINT32    BadRch;
  UINT32    LdrMs;                         // 開機程式載入
  UINT32    EbsMs;                         // 交給 Windows
} KMN_NOTE;

typedef struct {
  UINT32    Magic;
  UINT32    Count;
  UINT32    Bytes;                         // 整包大小
  UINT32    Pad;
} KMF_HEAD;

typedef struct {
  char      Path[KMF_PATH];                // \klimt\md\fs\…
  UINT32    Off;                           // 從整包開頭算；資料夾是 0
  UINT32    Size;
  UINT32    IsDir;
  UINT32    Pad;
} KMF_ENT;

/** 整塊資料的檢查值（每 8 bytes 一次；尾巴補 0）。P 要 8 對齊。 **/
static __inline UINT64
KmhSum (
  const void  *P,
  UINT64      N
  )
{
  const UINT64  *W = (const UINT64 *)P;
  const UINT8   *B;
  UINT64        H = 0xCBF29CE484222325ULL ^ N;
  UINT64        T = 0;
  UINT64        i;

  for (i = 0; i < N / 8; i++) {
    H = (H ^ W[i]) * 0x100000001B3ULL;
    H ^= H >> 29;
  }

  B = (const UINT8 *)P + (N & ~7ULL);
  for (i = 0; i < (N & 7); i++) {
    T |= (UINT64)B[i] << (8 * i);
  }

  H = (H ^ T) * 0x100000001B3ULL;
  return H ^ (H >> 32);
}

#endif
