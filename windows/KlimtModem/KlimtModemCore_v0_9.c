// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/** @file
  KlimtModemCore_v0_9.c - Xiaomi 15T Pro "klimt" (MT6991) modem core for Windows, built on KlimtMdProbeDxe (UEFI).

  這個檔案不直接碰 Windows：記憶體、時間、記錄都經過 KlimtModemOs_v0_9.h 的 Kp…／Mmio… 函式，由 KlimtModem_v0_9.c 提供。
  全部在同一條系統執行緒、PASSIVE_LEVEL 執行；沒有鎖。

  不變的規則：
    * NVRAM 唯讀：數據機寫的檔案只留在 RAM
    * 不送查 IMEI／IMSI／ICCID／號碼的指令，不送 PIN；只有手機上的程式要求時才傳簡訊或撥號；要送的 AT 指令都在允許清單裡
    * 收到的內容可能有識別碼或位址：印之前先蓋掉
**/
#include "KlimtModemOs_v0_9.h"

#define C_WHITE           0x00FFFFFF
#define C_CYAN            0x0000FFFF
#define C_GREEN           0x0000FF00
#define C_YELLOW          0x00FFFF00
#define C_RED             0x00FF4040

#define SIP_CCCI_CONTROL  0xC2000505U

#define MD_POWER_CONFIG   6

#define PC_BOOT_STATUS    4

#define SPM_MD1_PWR_CON   0x1C004E00UL

#define PWR_ON            BIT2

#define PWR_ACK           BIT30

#define CCIF_AP_BASE      0x142C0000UL

#define CCIF_MD_BASE      0x142C1000UL

#define CCIF_3RD_BASE     0x14461000UL

#define CCIF_SRAM_OFS     0x100

#define TAG_MAX_SIZE      0x10000U

#define TAG_MAX_NUM       48

#define BOOT_DEF_EXP      0x544300F1U

#define SMEM_NC_DEF       0xEE000000ULL

#define SMEM_C_DEF        0xCA000000ULL

typedef struct {
  CHAR8     Name[64];
  UINT32    DataOffset;
  UINT32    DataSize;
  UINT32    NextOffset;
} CCCI_TAG_V2;

STATIC_ASSERT (sizeof (CCCI_TAG_V2) == 76, "ccci_tag_v2 layout");

STATIC UINT32           mBootExp       = BOOT_DEF_EXP;

STATIC UINT64           mSmemNc        = SMEM_NC_DEF;

STATIC UINT64           mSmemC         = SMEM_C_DEF;

STATIC UINT64           mSmemNcSz      = 0;     // DT 保留區大小（寫入邊界）

STATIC UINT64           mSmemCSz       = 0;

STATIC UINT8            *mTagBuf       = NULL;     // LK tag 區的 RAM 副本（MD6 解碼用）

STATIC UINT32           mTagSize       = 0;

/** 從 Buf 取 Len 位元組做 hex（最多 16 B，空白每 4 B 一格）。 **/
STATIC
VOID
Hex (
  OUT CHAR8        *Out,
  IN  UINTN        OutSize,
  IN  CONST UINT8  *Buf,
  IN  UINTN        Len
  )
{
  UINTN  i;
  UINTN  p;

  if (Len > 16) {
    Len = 16;
  }

  p      = 0;
  Out[0] = 0;
  for (i = 0; (i < Len) && (p + 4 < OutSize); i++) {
    if ((i != 0) && ((i & 3) == 0)) {
      Out[p++] = ' ';
    }

    AsciiSPrint (Out + p, OutSize - p, "%02x", Buf[i]);
    p += 2;
  }
}

/** 名稱是否全為可印字元且有結尾 NUL。 **/
STATIC
BOOLEAN
NameOk (
  IN CONST CHAR8  *Name,
  IN UINTN        Max
  )
{
  UINTN  i;

  for (i = 0; i < Max; i++) {
    if (Name[i] == 0) {
      return (i > 0);
    }

    if ((Name[i] < 0x20) || (Name[i] > 0x7E)) {
      return FALSE;
    }
  }

  return FALSE;
}

typedef struct {
  UINT64    ApPhy;
  UINT64    ApVir;
  INT32     Id;
  UINT32    ApOffset;
  UINT32    Size;
  UINT32    Align;
  UINT32    Flags;
  UINT32    MdOffset;
} RT_SMEM_REGION;               // struct rt_smem_region_lk_fmt

STATIC_ASSERT (sizeof (RT_SMEM_REGION) == 40, "rt_smem_region_lk_fmt");

/** 依名稱找 tag；回傳資料指標（在 mTagBuf 內）與大小。 **/
STATIC
CONST UINT8 *
TagFind (
  IN  CONST CHAR8  *Name,
  OUT UINT32       *Size
  )
{
  CCCI_TAG_V2  T;
  UINT32       Off;
  UINT32       i;

  *Size = 0;
  if (mTagBuf == NULL) {
    return NULL;
  }

  Off = 0;
  for (i = 0; i < TAG_MAX_NUM; i++) {
    if (Off + sizeof (T) > mTagSize) {
      break;
    }

    CopyMem (&T, mTagBuf + Off, sizeof (T));
    if (!NameOk (T.Name, sizeof (T.Name))) {
      break;
    }

    if ((AsciiStrCmp (T.Name, Name) == 0) && (T.DataOffset < mTagSize) && (T.DataSize <= mTagSize - T.DataOffset)) {
      *Size = T.DataSize;
      return mTagBuf + T.DataOffset;
    }

    if ((T.NextOffset <= Off) || (T.NextOffset >= mTagSize)) {
      break;
    }

    Off = T.NextOffset;
  }

  return NULL;
}

#define PC_KERNEL_BOOT_UP      0

#define CCIF_RST_SET           (CCIF_3RD_BASE + 0xF40)

#define CCIF_RST_CLR           (CCIF_3RD_BASE + 0xF44)

#define CCIF_SRAM_SIZE         0x200

#define CCIF_RCHNUM            0x10

#define RBF_HEADER             0xEE0000EEU

#define RBF_FOOTER             0xFF0000FFU

#define RBF_CTL_LEN            40          // 8 + sizeof(ccci_ringbuf 24) + 8

#define QUEUE_NUM              16

#define ID_CCB_DHL             1

#define ID_MDCCCI_DBG          12

#define ID_MDSS_DBG            13

#define ID_CCISM_MCU           19

#define ID_CCISM_MCU_EXP       20

STATIC CONST UINT32  mRxQ98[QUEUE_NUM] = {
  80 * 1024, 80 * 1024, 40 * 1024, 80 * 1024, 20 * 1024, 20 * 1024, 48 * 1024, 0, 8 * 1024, 16 * 1024, 0, 0, 0, 0, 0, 0
};

STATIC CONST UINT32  mTxQ98[QUEUE_NUM] = {
  128 * 1024, 40 * 1024, 8 * 1024, 40 * 1024, 20 * 1024, 20 * 1024, 48 * 1024, 0, 8 * 1024, 16 * 1024, 0, 0, 0, 0, 0, 0
};

STATIC CONST UINT32  mExpQ95[QUEUE_NUM] = {
  12 * 1024, 32 * 1024, 8 * 1024, 0, 0, 0, 8 * 1024, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

// kernel ap_md_mem.c md1 noncacheable／cacheable 表裡「首次開機要清」（沒有 SMF_NCLR_FIRST）的 id
STATIC CONST INT32  mClearIds[] = {
  10, 27, 31, 12, 13, 37, 18, 14, 15, 33, 0, 16, 4, 7, 8, 9, 40, 11, 30,   // NC
  32, 1, 2, 3, 5, 6, 28                                                    // C
};

typedef struct {
  BOOLEAN    Found;
  BOOLEAN    IsC;
  UINT64     ApPhy;
  UINT32     Size;
  UINT32     MdOffset;
  UINT32     Flags;
} SMEM_REG;

/** 等 (Read32(Addr) & Mask) == Want，最多 Ms 毫秒（10 µs 一次）；回 TRUE＝等到。 **/
STATIC
BOOLEAN
PollBits (
  IN UINTN   Addr,
  IN UINT32  Mask,
  IN UINT32  Want,
  IN UINT32  Ms
  )
{
  UINT32  i;

  for (i = 0; i < Ms * 100; i++) {
    if ((MmioRead32 (Addr) & Mask) == Want) {
      return TRUE;
    }

    MicroSecondDelay (10);
  }

  return ((MmioRead32 (Addr) & Mask) == Want);
}

/** 依 id 找 smem 區（NC 表後 C 表、各自取最後一筆＝kernel hash 行為；NC 有就不看 C）。 **/
STATIC
VOID
FindSmem (
  IN  INT32     Id,
  OUT SMEM_REG  *R
  )
{
  CONST CHAR8     *Names[2];
  UINT32          Sz;
  CONST UINT8     *P;
  RT_SMEM_REGION  E;
  UINT32          i;
  UINT32          t;

  Names[0] = "nc_smem_layout";
  Names[1] = "c_smem_layout";
  ZeroMem (R, sizeof (*R));
  for (t = 0; t < 2; t++) {
    P = TagFind (Names[t], &Sz);
    if (P == NULL) {
      continue;
    }

    for (i = 0; (i + 1) * sizeof (E) <= Sz; i++) {
      CopyMem (&E, P + i * sizeof (E), sizeof (E));
      if (E.Id == Id) {
        R->Found    = TRUE;
        R->IsC      = (t == 1);
        R->ApPhy    = E.ApPhy;
        R->Size     = E.Size;
        R->MdOffset = E.MdOffset;
        R->Flags    = E.Flags;
      }
    }

    if (R->Found) {
      return;
    }
  }
}

/** 區域是否完整落在 DT 保留區內（NC 或 C）。 **/
STATIC
BOOLEAN
InSmem (
  IN CONST SMEM_REG  *R
  )
{
  UINT64  B;
  UINT64  S;

  B = R->IsC ? mSmemC : mSmemNc;
  S = R->IsC ? mSmemCSz : mSmemNcSz;
  return (S != 0) && (R->ApPhy >= B) && (R->ApPhy + R->Size <= B + S) && (R->ApPhy + R->Size >= R->ApPhy);
}

STATIC
VOID
Zero32 (
  IN UINT64  Base,
  IN UINT32  Len
  )
{
  UINTN  p;
  UINTN  e;

  // 自己逐字寫 0：不依賴 BaseMemoryLib 用哪種指令（DC ZVA 等），WC／Device 映射都安全
  p = (UINTN)Base;
  e = (UINTN)Base + Len;
  while ((p < e) && ((p & 7) != 0)) {
    MmioWrite8 (p, 0);
    p++;
  }

  while (p + 8 <= e) {
    MmioWrite64 (p, 0);
    p += 8;
  }

  while (p < e) {
    MmioWrite8 (p, 0);
    p++;
  }
}

// ---------- HS1 回應（M2d） ----------
#define ID_RUNTIME_DATA     14

#define CCIF_ACK            0x14

#define CCIF_BUSY           0x04

#define CCIF_TCHNUM         0x0C

#define CH_SRAM             15

#define MD_INIT_CHK_ID      0x5555FFFFU

#define MD_FEATURE_PATTERN  0x49434343U

#define AP_FEATURE_PATTERN  0x43434349U

#define RT_AP_SIZE          0x800

#define RT_REPLAY_BYTES     0x37C


#define DRDI_SMEM_SIZE      0x10000U          // BANK4_DRDI_SMEM_SIZE

#define ID_MD_DRDI          41

STATIC CONST UINT8            *mDrdiMem   = NULL;

STATIC UINT32                 mDrdiSize   = 0;

STATIC BOOLEAN                mDrdiOk     = FALSE;

STATIC UINT32                 mMdRomSize  = 0;      // v0.11：md1rom 大小（assert 時印 LR 附近的程式碼用）

STATIC SMEM_REG               mDrdiSmem;

STATIC UINT32                 mAmmsTotal  = 0;      // init 指令給的 total_num

STATIC INT32                  mAmmsState  = -1;     // rpcd 的 copy state：-1 未複製／0 已複製（非最後）／1 完成

STATIC BOOLEAN                mAmmsQuiet  = FALSE;  // v0.9：重複的 copy 指令不逐行印（log 每行約 10 ms，太慢）

STATIC UINT32                 mAmmsCopies = 0;

STATIC UINT32                 mAmmsBytes  = 0;

/**
  IPC_RPC_AMMS_DRDI_CONTROL（0x4014）——照 ccci_rpcd ccci_rpc_amms_drdi_ctl（逆向自 /vendor/bin/ccci_rpcd v2.00）。
  In＝188 B：[0] cmd（1 init／2 copy）、[1] seq、[4] init:ver(=3)／copy:last 旗標、[5] total_num（≤15）、
     init 項目 {start,size}×n 從 +8、間隔 8；copy 項目 {src,dst,len}×total 從 +8、間隔 12。
  Out＝8 B：[0] status、[1] seq、[4]、[5]、[6]。回傳值＝RPC 回覆的第 1 個參數。
**/
STATIC
INT32
AmmsCtl (
  IN  CONST UINT8  *In,
  OUT UINT8        *Out
  )
{
  UINT32  i;
  UINT32  S;
  UINT32  D;
  UINT32  L;
  UINT32  k;
  CONST UINT8  *Tmp;

  ZeroMem (Out, 8);
  Out[1] = In[1];
  if (In[0] == 1) {
    Log (C_WHITE, "  AMMS init seq %u ver %u total %u", In[1], In[4], In[5]);
    if (!mDrdiOk || (In[4] != 3) || (In[5] > 15)) {
      Log (C_RED, "  AMMS init fail (drdi %u ver %u total %u)", mDrdiOk, In[4], In[5]);
      Out[0] = 0xFF;
      Out[4] = 3;
      Out[6] = 0xFF;
      return -1;
    }

    Out[4] = 3;
    for (i = 0; i < In[5]; i++) {
      S = ReadUnaligned32 ((CONST UINT32 *)(In + 8 + i * 8));
      L = ReadUnaligned32 ((CONST UINT32 *)(In + 12 + i * 8));
      Log (C_WHITE, "    set %2u start %06x size %06x", i, S, L);
      if (S + L > mDrdiSize) {
        Log (C_RED, "  AMMS init: set %u past drdi size %x", i, mDrdiSize);
        Out[6] = 0xFF;
        Out[0] = 0xFE;
        return -1;
      }
    }

    mAmmsTotal = In[5];
    mAmmsState = -1;
    return 0;
  }

  if (In[0] != 2) {
    Log (C_RED, "  AMMS unknown cmd %u", In[0]);
    Out[0] = 0xFF;
    return -1;
  }

  mAmmsCopies++;
  mAmmsQuiet = (In[1] > 3) && (In[4] != 1);
  if (!mAmmsQuiet) {
    Log (C_WHITE, "  AMMS copy seq %u last %u total %u", In[1], In[4], mAmmsTotal);
  }

  for (i = 0; i < mAmmsTotal; i++) {
    S = ReadUnaligned32 ((CONST UINT32 *)(In + 8 + i * 12));
    D = ReadUnaligned32 ((CONST UINT32 *)(In + 12 + i * 12));
    L = ReadUnaligned32 ((CONST UINT32 *)(In + 16 + i * 12));
    if ((L != 0) && ((L > DRDI_SMEM_SIZE) || (S + L > mDrdiSize) || (S + L < S) || (D + L > DRDI_SMEM_SIZE) || (D + L < D))) {
      Log (C_RED, "  AMMS copy set %u bad src %x dst %x len %x", i, S, D, L);
      mAmmsState = -1;
      Out[0]     = 0xFF;
      return -1;
    }
  }

  if (mAmmsState == 1) {
    Log (C_WHITE, "  AMMS already copied");
    return 0;
  }

  Out[4] = (In[4] == 1) ? 0 : 0xFF;
  if (!mDrdiOk) {
    mAmmsState = -1;
    Out[0]     = 0xFF;
    return -1;
  }

  for (i = 0; i < mAmmsTotal; i++) {
    S = ReadUnaligned32 ((CONST UINT32 *)(In + 8 + i * 12));
    D = ReadUnaligned32 ((CONST UINT32 *)(In + 12 + i * 12));
    L = ReadUnaligned32 ((CONST UINT32 *)(In + 16 + i * 12));
    if (L == 0) {
      continue;
    }

    Tmp = mDrdiMem + S;                       // UEFI 已經把整份放進 RAM
    for (k = 0; k < L; k++) {
      MmioWrite8 ((UINTN)mDrdiSmem.ApPhy + D + k, Tmp[k]);
    }

    mAmmsState  = (In[4] == 1) ? 1 : 0;
    mAmmsBytes += L;
    if (!mAmmsQuiet) {
      Log (C_GREEN, "    copy set %2u drdi+%06x -> smem+%05x len %05x ok", i, S, D, L);
    }
  }

  Barrier ();
  Out[0] = (mAmmsState == -1) ? 0xFF : 0;
  return 0;
}

/** AMMS copy 指令是否為最後一個（cmd 2 且 last＝1）。 **/
STATIC
BOOLEAN
In4Last (
  IN CONST UINT8  *In
  )
{
  return (In[0] == 2) && (In[4] == 1);
}

/** 參數完整傾印（每參數最多 256 B）。 **/
STATIC
VOID
ParamDump (
  IN UINT32       p,
  IN CONST UINT8  *Pp,
  IN UINT32       Len
  )
{
  UINT32  o;
  CHAR8   Hx[48];

  for (o = 0; (o < Len) && (o < 256); o += 16) {
    Hex (Hx, sizeof (Hx), Pp + o, (Len - o < 16) ? Len - o : 16);
    Log (C_WHITE, "     p%u +%03x %a", p, o, Hx);
  }
}

// ---------- S7：ring 收發＋RPC 服務（M2e） ----------
#define PKG_HDR             0xAABBAABBU

#define PKG_FTR             0xCCDDEEFFU

#define CH_CONTROL_RX       0

#define CH_FS_RX            14

#define CH_RPC_RX           32

#define CH_RPC_TX           33

#define CH_STATUS_RX        67                // v0.12：MD 對狀態詢問的回覆

#define CH_STATUS_TX        68                // kernel ccci_fsm_poller：佇列 0，data0 0xFFFFFFFF、data1 0、reserved 0

#define RPC_RESP_ID         0xFFFF0000U

#define RPC_MAX_PKT         0x1000            // v0.9：FS 分段最大 0xD94

#define FS_NO_OP            ((UINT32)-1)

#define FS_FUNC_FAIL        ((UINT32)-5)

typedef struct {
  CONST CHAR8  *Name;
  UINT32       Num;
} GPIO_ANS;

// 真機 Android dmesg（klimt_ccci_20261126-165007，ccci_rpc [0x00004002] get_num）
STATIC CONST GPIO_ANS  mGpioAns[] = {
  { "GPIO_SIM1_HOT_PLUG", 44  },
  { "GPIO_SIM2_HOT_PLUG", 45  },
  { "GPIO_SIM1_SIO",      136 },
  { "GPIO_SIM1_SCLK",     134 },
  { "GPIO_SIM1_SRST",     135 },
  { "GPIO_SIM2_SIO",      133 },
  { "GPIO_SIM2_SCLK",     131 },
  { "GPIO_SIM2_SRST",     132 },
};

STATIC UINT8    mPkt[RPC_MAX_PKT + 16];

STATIC UINT8    mResp[RPC_MAX_PKT + 16];

STATIC UINT16   mRpcTxSeq   = 0;

STATIC BOOLEAN  mHs2        = FALSE;

STATIC UINT32   mRxPkts     = 0;

STATIC UINT32   mRpcAnswered = 0;

STATIC UINT32   mFsPkts      = 0;

STATIC BOOLEAN  mMdEx        = FALSE;

STATIC UINT32   mTxBusy      = 0;

STATIC UINT32   mRchHi       = 0;     // v0.10：CCIF 高 16 位通道出現次數與位元

STATIC UINT32   mRchHiMask   = 0;

STATIC UINT32   mPropMiss    = 0;     // v0.12：答不出的系統屬性次數


STATIC BOOLEAN  mPollAck     = FALSE; // v0.12：MD 回了狀態詢問

// v0.12：MD 用 RPC 0x400F 查的 Android 系統屬性。值全部取自這支手機（klimt_global）的開機紀錄，不要填猜的值。
typedef struct {
  CONST CHAR8  *Key;
  CONST CHAR8  *Val;
} SYS_PROP;

STATIC CONST SYS_PROP  mSysProp[] = {
  { "ro.product.vendor.name",          "klimt_global"   },   // MD 在 HS2 之後的憑證檢查會問（custom_nvram_sec.c）
  { "ro.product.vendor.device",        "klimt"          },
  { "ro.product.vendor.brand",         "Xiaomi"         },
  { "ro.product.vendor.manufacturer",  "Xiaomi"         },
  { "ro.product.vendor.model",         "2506BPN68G"     },
  { "ro.product.vendor.marketname",    "Xiaomi 15T Pro" },
  { "ro.product.vendor.cert",          "2506BPN68G"     },
  { "ro.product.name",                 "klimt_global"   },
  { "ro.product.device",               "klimt"          },
  { "ro.product.brand",                "Xiaomi"         },
  { "ro.product.manufacturer",         "Xiaomi"         },
  { "ro.product.model",                "2506BPN68G"     },
  { "ro.product.marketname",           "Xiaomi 15T Pro" },
  { "ro.product.cert",                 "2506BPN68G"     },
  { "ro.product.board",                "klimt"          },
  { "ro.board.platform",               "mt6991"         },
  { "ro.vendor.radio.build_region",    "global"         },
  { "ro.vendor.radio.build_profile",   "miui"           }
};

/** 環形讀：從 ring 資料區 Base（長度 Len）的 Pos 讀 N 位元組到 Dst（逐 32 位元，Pos 與 N 皆 4 對齊）。 **/
STATIC
VOID
RingRead (
  IN  UINTN   Base,
  IN  UINT32  Len,
  IN  UINT32  Pos,
  OUT UINT8   *Dst,
  IN  UINT32  N
  )
{
  UINT32  k;

  for (k = 0; k < N; k += 4) {
    *(UINT32 *)(Dst + k) = MmioRead32 (Base + ((Pos + k) % Len));
  }
}

STATIC
VOID
RingWrite (
  IN UINTN        Base,
  IN UINT32       Len,
  IN UINT32       Pos,
  IN CONST UINT8  *Src,
  IN UINT32       N
  )
{
  UINT32  k;

  for (k = 0; k < N; k += 4) {
    MmioWrite32 (Base + ((Pos + k) % Len), *(CONST UINT32 *)(Src + k));
  }
}

/** 把一個 CCCI 封包（Data，長 N，已含 ccci_header）寫進佇列 Q 的 tx ring 並敲 CCIF。成功回 TRUE。 **/
STATIC
BOOLEAN
RingSend (
  IN CONST SMEM_REG  *Ccism,
  IN UINT32          Q,
  IN CONST UINT8     *Data,
  IN UINT32          N
  )
{
  UINT32  i;
  UINT32  Off;
  UINTN   B;
  UINT32  RxLen;
  UINT32  TxLen;
  UINT32  Rd;
  UINT32  Wr;
  UINT32  Need;
  UINT32  Free;
  UINT32  Hdr[2];
  UINT32  Ftr[2];
  UINT32  Al;

  Off = 0;
  for (i = 0; i < Q; i++) {
    Off += RBF_CTL_LEN + mRxQ98[i] + mTxQ98[i];
  }

  B     = (UINTN)(Ccism->ApPhy + Off);
  RxLen = MmioRead32 (B + 16);
  TxLen = MmioRead32 (B + 28);
  Rd    = MmioRead32 (B + 20);
  Wr    = MmioRead32 (B + 24);
  if ((TxLen != mTxQ98[Q]) || (RxLen != mRxQ98[Q]) || (Rd >= TxLen) || (Wr >= TxLen) || (N > RPC_MAX_PKT) || ((Wr & 7) != 0)) {
    Log (C_RED, "  TX q%u bad ctl rx %x tx %x r %x w %x n %x", Q, RxLen, TxLen, Rd, Wr, N);
    return FALSE;
  }

  Al   = (N + 7) & ~7U;
  Need = 8 + Al + 8;
  for (i = 0; ; i++) {                // v0.9：滿了就等 MD 讀走（最多約 500 ms）
    Free = (Rd > Wr) ? (Rd - Wr - 1) : (TxLen - Wr - 1 + Rd);
    if (Need < Free) {
      break;
    }

    if (i >= 500) {
      Log (C_RED, "  TX q%u full need %x free %x (waited 500 ms)", Q, Need, Free);
      return FALSE;
    }

    MicroSecondDelay (1000);
    Rd = MmioRead32 ((UINTN)(Ccism->ApPhy + Off) + 20);
    if (Rd >= TxLen) {
      return FALSE;
    }
  }

  B     += 32 + RxLen;     // tx 資料區＝buffer＋rx length
  Hdr[0] = PKG_HDR;
  Hdr[1] = N;
  Ftr[0] = PKG_FTR;
  Ftr[1] = PKG_FTR;
  RingWrite (B, TxLen, Wr, (UINT8 *)Hdr, 8);
  RingWrite (B, TxLen, (Wr + 8) % TxLen, Data, Al);
  RingWrite (B, TxLen, (Wr + 8 + Al) % TxLen, (UINT8 *)Ftr, 8);
  Barrier ();
  MmioWrite32 ((UINTN)(Ccism->ApPhy + Off) + 24, (Wr + Need) % TxLen);
  Barrier ();
  if ((MmioRead32 (CCIF_AP_BASE + CCIF_BUSY) & (1u << Q)) != 0) {
    mTxBusy++;                        // 上一個通知 MD 還沒收；資料已在 ring，MD 會一起讀
    return TRUE;
  }

  MmioWrite32 (CCIF_AP_BASE + CCIF_BUSY, 1u << Q);
  MmioWrite32 (CCIF_AP_BASE + CCIF_TCHNUM, Q);
  return TRUE;
}

/**
  GET_EINT_ATTR（0x4005）：照 kernel get_eint_attr_DTSVal。名稱以 strncmp(name, 表名, name_len) 比對
  （name_len 含結尾 NUL ⇒ 等於完全相同）。klimt live DT：MD1-SIM1-HOT-PLUG-EINT 有值、MD1-SIM2 節點空（各型別 -12，
  最後回 -11）、SIM3/4 沒有節點。type：NUM 0、DEBOUNCE 1、POLA 2、SENS 3、SOCKE 4、DEDICATEDEN 5、SRCPIN 6。
**/
STATIC
INT32
EintAttr (
  IN  CONST UINT8  *Name,
  IN  UINT32       Len,
  IN  UINT32       Type,
  OUT UINT32       *Val
  )
{
  // SIM1：interrupts <0 8>（LEVEL_LOW → POLA 0、SENS 0）、debounce <0 100000>（÷1000）、sockettype 0、dedicated 0、src-pin 1
  STATIC CONST INT32  Sim1[7] = { 0, 100, 0, 0, 0, 0, 1 };
  CHAR8               N[72];
  UINT32              k;

  *Val = 0;
  if (Type >= 7) {
    return -12;                       // ERR_SIM_HOT_PLUG_QUERY_TYPE
  }

  k = (Len < sizeof (N) - 1) ? Len : (UINT32)(sizeof (N) - 1);
  CopyMem (N, Name, k);
  N[k] = 0;
  if ((AsciiStrCmp (N, "MD1_SIM1_HOT_PLUG_EINT") == 0) || (AsciiStrCmp (N, "MD1-SIM1-HOT-PLUG-EINT") == 0)) {
    *Val = (UINT32)Sim1[Type];
    return 0;
  }

  return -11;                         // ERR_SIM_HOT_PLUG_QUERY_STRING
}

// ---------- DPMAIF（v0.52）：處理器與數據機之間搬 IP 封包的硬體 ----------
//
// 事實來源：小米公開的 MTK_kernel_device_modules（bsp-dali-v-oss，同一顆 MT6991）eccci/hif 的 drv v3 路徑；程式碼自己寫。
//   位址：AO 0x14117000（上行 +0、下行 +0x400）、PD 0x1410D000（上行 +0、下行 +0x100、共用 +0x400、SRAM +0xC00／+0xD00／+0xE00）
//   這支手機的裝置樹 dpmaif-cap＝0x14A：沒有 LRO、沒有雙接收佇列 → 一個 PIT 環、序號 0～0xFE 循環
//   啟動順序照原廠：CCIF 之後、數據機電源循環之前；停止：上行、下行各關掉並等閒置
//   DPMAIF 直接讀寫實體記憶體、不看快取 → 給它的先寫回，看它寫的先作廢
// 記憶體不還：做完這一段手機一定重開；萬一沒重開，兩個方向也都已經關掉。
#define DP_AOUL        0x14117000UL

#define DP_AODL        0x14117400UL

#define DP_PDUL        0x1410D000UL

#define DP_PDDL        0x1410D100UL

#define DP_MISC        0x1410D400UL

#define DP_SDL         0x1410DC00UL           // SRAM，下行設定

#define DP_SUL         0x1410DD00UL           // SRAM，上行設定

#define DP_SMISC       0x1410DE00UL           // SRAM，數據機位址對照

#define DP_IFRMEM      0x14126000UL           // 時脈閘

#define DP_INFRA_CTL   0x10001208UL

#define DP_CLK_CFG14   0x100000F0UL

#define DP_CLK_CFG14C  0x100000F8UL

#define DP_CLK_UPD1    0x10000008UL

#define DP_CLK_FENC1   0x10000274UL

#define DP_BAT_N       16384U

#define DP_PIT_N       (DP_BAT_N * 2)

#define DP_DRB_N       2048U

#define DP_BUF_N       2048U                  // 兩個 BAT 環各先放這麼多個緩衝，測試期間不補

#define DP_BUF_SZ      0x800U

#define DP_O_BAT       0x000000U

#define DP_O_FRG       0x020000U

#define DP_O_PIT       0x040000U

#define DP_O_DRB       0x0C0000U

#define DP_O_TX        0x0D0000U

#define DP_O_SKB       0x100000U

#define DP_O_PAGE      0x500000U

#define DP_MEM_SZ      0x900000U

STATIC_ASSERT (DP_BAT_N * 8 == DP_O_FRG - DP_O_BAT, "bat ring");

STATIC_ASSERT (DP_PIT_N * 16 == DP_O_DRB - DP_O_PIT, "pit ring");

STATIC_ASSERT (DP_DRB_N * 8 * 4 == DP_O_TX - DP_O_DRB, "drb rings");

STATIC_ASSERT (DP_BUF_N * DP_BUF_SZ == DP_MEM_SZ - DP_O_PAGE, "buffers");

#define DP_PING_DST    0x01010101U            // 1.1.1.1

#define DP_DNS_DST     0x08080808U            // 8.8.8.8

#define DP_ID          0x2027U

#define DP_DNS_PORT    52027U

#define DP_PING_WAIT   2000U

#define DP_TEST_MS     9000U

#define DP_REG_N       18U

STATIC BOOLEAN  mDpUp      = FALSE;           // 啟動成功

STATIC UINT64   mDpMem     = 0;

STATIC UINT32   mDpRd      = 0;               // PIT 讀到哪

STATIC UINT32   mDpSeq     = 0;

STATIC UINT32   mDpSeqAt   = 0;

STATIC UINT32   mDpSeqErr  = 0;

STATIC UINT32   mDpBack[2];                   // 用過、還沒還回去的緩衝（一般、延伸）
STATIC UINT32   mDpPits    = 0;

STATIC UINT32   mDpChan    = 0;

STATIC UINT32   mDpRx      = 0;               // 收到幾個 IP 封包

STATIC UINT32   mDpBad     = 0;

STATIC UINT32   mDpTxq     = 0;               // 數據機用 RPC 0x400D 指定的上行佇列

STATIC UINT32   mDpTxW[4];                    // 每個上行佇列：下一個 DRB 放哪（繞圈）
STATIC UINT32   mDpOwe[4];                    // 寫好、還沒告訴硬體的 DRB（以 4 bytes 計）
STATIC UINT32   mDpTxN     = 0;               // 送出幾個封包
STATIC UINT32   mDpSlot    = 0;               // Windows 的封包下一個放哪一格
STATIC UINT32   mDpBell    = 0;               // 硬體沒收下通知的次數

STATIC UINT64   mDpTxB     = 0;               // 送出幾個位元組
STATIC UINT64   mDpRxB     = 0;
STATIC UINT32   mNetOut    = 0;               // 其中 Windows 的
STATIC UINT32   mNetIn     = 0;               // 交給 Windows 的
STATIC BOOLEAN  mImsWant   = TRUE;
STATIC UINT32   mImsIf     = 0;               // v0.6：IMS 自己那條連線的編號（數據機自己用，不給 Windows）
STATIC BOOLEAN  mImsUp     = FALSE;
STATIC BOOLEAN  mImsSet    = FALSE;           // 這次開機送過 IMS 設定：連線可能不只一條
STATIC UINT32   mImsPk     = 0;               // 送到 AP 來的 IMS 封包
STATIC BOOLEAN  mNetAsk    = FALSE;           // 這次開射頻之後，要求過開數據連線
STATIC UINT32   mOthId     = 0;               // 先來的另一條連線：編號、類型、位址
STATIC UINT32   mOthTy     = 0;
STATIC UINT32   mOthIp     = 0;
STATIC BOOLEAN  mNetUp     = FALSE;           // 連線可以給 Windows 用
STATIC BOOLEAN  mNetDown   = FALSE;           // 網路把連線收掉了，要再開
STATIC BOOLEAN  mKick      = FALSE;           // 有變化：不要等下一次定時才處理

#define DP_SLOT0       2U                     // 前兩格留給我們自己的測試
#define DP_SLOTS       ((DP_O_SKB - DP_O_TX) / DP_BUF_SZ - DP_SLOT0)

STATIC UINT8    mDpAsm[DP_BUF_SZ];            // 組一個完整的封包
STATIC UINT32   mDpAsmLen  = 0;
STATIC BOOLEAN  mDpAsmBad  = FALSE;

// IPv6：先用電信商給的網段自己 ping 一次，真的通才把網路通告交給 Windows
#define N6_MAX         512U
#define N6_TRIES       3U
STATIC UINT8    mN6Ra[N6_MAX];
STATIC UINT32   mN6RaLen   = 0;
STATIC UINT8    mN6Pre[8];
STATIC UINT8    mN6Id[8];
STATIC UINT32   mN6Try     = 0;
STATIC UINT32   mN6At      = 0;
STATIC BOOLEAN  mN6Ok      = FALSE;
STATIC CONST UINT8  mN6Dst[16] = { 0x26, 0x06, 0x47, 0x00, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x11, 0x11 };   // 2606:4700:4700::1111

STATIC BOOLEAN  mDpTook    = FALSE;           // 硬體把上行封包拿走了

STATIC BOOLEAN  mDpFirst   = TRUE;            // 下一個一般 PIT 是封包的第一段

STATIC CHAR8    mDpWhy[48] = "not started";

STATIC UINT32   mDpReg[2][DP_REG_N];          // 啟動後、測試後各拍一次

STATIC UINT32   mDpCg      = 0;

STATIC UINT32   mDpCk      = 0;

STATIC UINT32   mDpIp      = 0;               // 電信商給的 IPv4（主機位元組序）；不印

STATIC UINT32   mDpIf      = 0;               // ccmni 編號

STATIC BOOLEAN  mEifLock   = FALSE;           // 確認指令已經送出，不再換

STATIC CHAR8    mEifCmd[48];                  // AT+EIF=<id>, "ifst", "up", <type>

STATIC UINT32   mPingAt    = 0;

STATIC UINT32   mPingMs    = 0;               // 0＝沒回答；否則毫秒數（至少 1）

STATIC UINT32   mDnsAt     = 0;

STATIC UINT32   mDnsMs     = 0;

STATIC UINT32   mDnsCode   = 99;

STATIC UINT32   mDnsA      = 0;

STATIC CONST UINT32  mDpRegA[DP_REG_N] = {
  DP_AOUL + 0x1C, DP_SUL + 0xE0, DP_SUL + 0xEC, DP_PDUL + 0x88, DP_MISC + 0x00, DP_AOUL + 0x80,
  DP_MISC + 0x50, DP_AOUL + 0x90, DP_SDL + 0xD8, DP_SDL + 0xDC, DP_SDL + 0x78, DP_SDL + 0x60,
  DP_PDDL + 0x0C, DP_PDDL + 0xB4, DP_PDDL + 0xA8, DP_MISC + 0x30, DP_MISC + 0x40, DP_MISC + 0x60
};

STATIC CONST CHAR8  *mDpRegN[DP_REG_N] = {
  "ularb", "ulq0", "ulq3", "uldbg", "ulint", "ulmsk", "dlint", "dlmsk", "batrd", "batwr", "frgrd", "pitwr",
  "batcfg", "dldbg", "flag", "bus", "dmaerr", "busy"
};

STATIC
VOID
DpSet (
  IN UINTN   A,
  IN UINT32  V
  )
{
  MmioWrite32 (A, V);
  Barrier ();
}

STATIC
VOID
DpMod (
  IN UINTN   A,
  IN UINT32  Clr,
  IN UINT32  Or
  )
{
  DpSet (A, (MmioRead32 (A) & ~Clr) | Or);
}

/** 「先等不忙、寫命令、再等做完」；忙＝bit31。 **/
STATIC
BOOLEAN
DpCmd (
  IN UINTN   A,
  IN UINT32  V
  )
{
  if (!PollBits (A, BIT31, 0, 20)) {
    return FALSE;
  }

  DpSet (A, V | BIT31);
  return PollBits (A, BIT31, 0, 20);
}

STATIC
VOID
DpSnap (
  IN UINT32  Which
  )
{
  UINT32  i;

  for (i = 0; i < DP_REG_N; i++) {
    mDpReg[Which][i] = MmioRead32 (mDpRegA[i]);
  }
}

/** UEFI 在放行前已經啟動 DPMAIF，用的就是交接區那一塊。這裡只核對它還照原樣開著，再接著用；不重新設定。 **/
STATIC
BOOLEAN
DpAdopt (
  IN UINT32  UefiUp,
  IN UINT32  Cg,
  IN UINT32  Ck
  )
{
  mDpCg = Cg;
  mDpCk = Ck;
  if (UefiUp == 0) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "UEFI could not start it");
    return FALSE;
  }

  if ((MmioRead32 (DP_IFRMEM + 0xD00) & (BIT2 | BIT3)) != 0) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "its clock was switched off since UEFI");
    return FALSE;
  }

  if ((MmioRead32 (DP_PDDL + 0x28) != (UINT32)(mDpMem + DP_O_PIT)) || (MmioRead32 (DP_SUL + 0x10) != (UINT32)(mDpMem + DP_O_DRB)) ||
      ((MmioRead32 (DP_PDDL + 0x0C) & BIT16) == 0) || ((MmioRead32 (DP_AOUL + 0x1C) & 0xF00) != 0xF00))
  {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "its settings changed since UEFI");
    return FALSE;
  }

  DpSnap (0);
  mDpUp = TRUE;
  AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "running");
  Log (C_GREEN, "  S3 DPMAIF taken over from UEFI: buffers %u+%u", mDpReg[0][9] & 0xFFFF, DP_BUF_N);
  return TRUE;
}

/** 停止：兩個方向都關掉，等硬體閒下來。 **/
STATIC
VOID
DpStop (
  VOID
  )
{
  UINT32   i;
  BOOLEAN  Ul;
  BOOLEAN  Dl;

  if (!mDpUp) {
    return;
  }

  mDpUp = FALSE;
  Ul    = FALSE;
  Dl    = FALSE;
  for (i = 0; (i < 100) && !Ul; i++) {
    DpMod (DP_AOUL + 0x1C, 0xF00, 0);
    Ul = (BOOLEAN)((MmioRead32 (DP_PDUL + 0x88) & BIT11) != 0);
    if (!Ul) {
      MicroSecondDelay (500);
    }
  }

  for (i = 0; (i < 100) && !Dl; i++) {
    DpMod (DP_PDDL + 0x0C, BIT16, 0);
    if (!DpCmd (DP_PDDL + 0x00, 0)) {
      break;
    }

    Dl = (BOOLEAN)((MmioRead32 (DP_PDDL + 0xB4) & BIT23) != 0);
    if (!Dl) {
      MicroSecondDelay (500);
    }
  }

  Log ((Ul && Dl) ? C_WHITE : C_YELLOW, "  DPMAIF stopped: send side %a, receive side %a", Ul ? "idle" : "STILL BUSY", Dl ? "idle" : "STILL BUSY");
}

STATIC
UINT32
Be16 (
  IN CONST UINT8  *P
  )
{
  return ((UINT32)P[0] << 8) | P[1];
}

STATIC
UINT32
Be32 (
  IN CONST UINT8  *P
  )
{
  return (Be16 (P) << 16) | Be16 (P + 2);
}

STATIC
VOID
PutBe16 (
  OUT UINT8   *P,
  IN  UINT32  V
  )
{
  P[0] = (UINT8)(V >> 8);
  P[1] = (UINT8)V;
}

STATIC
VOID
PutBe32 (
  OUT UINT8   *P,
  IN  UINT32  V
  )
{
  PutBe16 (P, V >> 16);
  PutBe16 (P + 2, V);
}

/** 網際網路檢查碼的累加（N 可以是奇數）。 **/
STATIC
UINT32
IpSum (
  IN CONST UINT8  *P,
  IN UINT32       N,
  IN UINT32       S
  )
{
  UINT32  i;

  for (i = 0; i + 1 < N; i += 2) {
    S += Be16 (P + i);
  }

  if ((N & 1) != 0) {
    S += (UINT32)P[N - 1] << 8;
  }

  while ((S >> 16) != 0) {
    S = (S & 0xFFFF) + (S >> 16);
  }

  return S;
}

/** DNS 回答：找第一個 A 記錄。 **/
STATIC
VOID
DnsParse (
  IN CONST UINT8  *D,
  IN UINT32       N
  )
{
  UINT32  o;
  UINT32  Qd;
  UINT32  An;
  UINT32  i;
  UINT32  Rl;

  Qd = Be16 (D + 4);
  An = Be16 (D + 6);
  o  = 12;
  for (i = 0; i < Qd + An; i++) {
    while ((o < N) && (D[o] != 0) && ((D[o] & 0xC0) != 0xC0)) {
      o += 1 + (UINT32)D[o];
    }

    if (o >= N) {
      return;
    }

    o += ((D[o] & 0xC0) == 0xC0) ? 2 : 1;
    if (i < Qd) {
      o += 4;
      continue;
    }

    if (o + 10 > N) {
      return;
    }

    Rl = Be16 (D + o + 8);
    if ((Be16 (D + o) == 1) && (Rl == 4) && (o + 14 <= N)) {
      mDnsA = Be32 (D + o + 10);
      return;
    }

    o += 10 + Rl;
  }
}

/** 看一個 IP 封包。位址不印。回傳 0＝不是 IP、1＝我們自己測試的回答、2＝別的。 **/
STATIC
UINT32
DpPkt (
  IN CONST UINT8  *P,
  IN UINT32       Len,
  IN UINT32       Full,
  IN UINT32       Tms
  )
{
  UINT32       H;
  CONST UINT8  *L;
  UINT32       N;

  mDpRx++;
  if ((Len >= 20) && ((P[0] >> 4) == 4)) {
    H = (UINT32)(P[0] & 15) * 4;
    if ((H >= 20) && (Len >= H) && (Be16 (P + 2) >= H) && (Be16 (P + 2) <= Len) && (IpSum (P, H, 0) == 0xFFFF)) {
      L = P + H;
      N = Len - H;
      if ((P[9] == 1) && (N >= 8) && (L[0] == 0) && (Be32 (P + 12) == DP_PING_DST) && (Be16 (L + 4) == DP_ID) && (mPingAt != 0) && (mPingMs == 0)) {
        if (mPingMs == 0) {
          mPingMs = MAX (Tms - mPingAt, 1);
          Log (C_GREEN, "  t+%4u NET < ping answer from 1.1.1.1 after %u ms", Tms, mPingMs);
        }

        return 1;
      }

      if ((P[9] == 17) && (N >= 20) && (Be16 (L) == 53) && (Be16 (L + 2) == DP_DNS_PORT) && (Be32 (P + 12) == DP_DNS_DST) && (Be16 (L + 8) == DP_ID) && ((L[10] & 0x80) != 0) && (mDnsAt != 0) && (mDnsMs == 0)) {
        if (mDnsMs == 0) {
          mDnsMs   = MAX (Tms - mDnsAt, 1);
          mDnsCode = L[11] & 15;
          DnsParse (L + 8, N - 8);
          Log (C_GREEN, "  t+%4u NET < DNS answer from 8.8.8.8 after %u ms: code %u, example.com = %u.%u.%u.%u", Tms, mDnsMs, mDnsCode,
               mDnsA >> 24, (mDnsA >> 16) & 255, (mDnsA >> 8) & 255, mDnsA & 255);
        }

        return 1;
      }

      if (!mNetUp && (mDpRx <= 12)) {
        Log (C_WHITE, "  t+%4u NET < IPv4 packet, %u bytes, protocol %u, not one of ours", Tms, Full, P[9]);
      }

      return 2;
    }
  } else if ((Len >= 44) && ((P[0] >> 4) == 6)) {
    if (!mNetUp && (mDpRx <= 12)) {
      Log (C_WHITE, "  t+%4u NET < IPv6 packet, %u bytes, protocol %u, type %u", Tms, Full, P[6], P[40]);
    }

    return 2;
  }

  mDpBad++;
  if (mDpBad <= 4) {
    Log (C_YELLOW, "  t+%4u NET < %u bytes that are not an IP packet (first %02x)", Tms, Full, (Len != 0) ? P[0] : 0);
  }

  return 0;
}


/** 網路通告裡的網段（/64、可以自己取位址、還沒過期）。 **/
STATIC
CONST UINT8 *
N6Prefix (
  IN CONST UINT8  *P,
  IN UINT32       Len
  )
{
  UINT32  o;
  UINT32  n;

  for (o = 40 + 16; o + 2 <= Len; o += n) {
    n = (UINT32)P[o + 1] * 8;
    if ((n == 0) || (o + n > Len)) {
      break;
    }

    if ((P[o] == 3) && (n == 32) && (P[o + 2] == 64) && ((P[o + 3] & BIT6) != 0) && (Be32 (P + o + 4) != 0) && ((P[o + 16] & 0xE0) == 0x20)) {
      return P + o + 16;
    }
  }

  return NULL;
}

/** 一個完整的封包：自己的留下，網路通告先記著，其他交給 Windows。 **/
STATIC
VOID
DpTake (
  IN CONST UINT8  *P,
  IN UINT32       Len,
  IN UINT32       Tms
  )
{
  CONST UINT8  *Pre;

  mDpRxB += Len;
  if (DpPkt (P, Len, Len, Tms) != 2) {
    return;
  }

  if ((P[0] >> 4) == 6) {
    if (40 + Be16 (P + 4) > Len) {
      return;
    }

    if ((P[6] == 58) && (P[40] == 134) && (Len <= N6_MAX)) {
      Pre = N6Prefix (P, 40 + Be16 (P + 4));
      if (Pre == NULL) {
        return;
      }

      if ((mN6RaLen == 0) || (CompareMem (Pre, mN6Pre, 8) != 0)) {
        mN6Ok  = FALSE;
        mN6Try = 0;
        KpNetV6 (NULL, 0, NULL);
      }

      CopyMem (mN6Pre, Pre, 8);
      CopyMem (mN6Ra, P, Len);
      mN6RaLen = Len;
      if (!mN6Ok) {
        return;
      }

      KpNetV6 (mN6Ra, mN6RaLen, mN6Pre);
    } else if (!mN6Ok) {
      if (mNetUp && (mN6Try != 0) && (P[6] == 58) && (Len >= 48) && (P[40] == 129) && (CompareMem (P + 8, mN6Dst, 16) == 0) && (Be16 (P + 44) == DP_ID) && (CompareMem (P + 32, mN6Id, 8) == 0)) {
        mN6Ok = TRUE;
        Log (C_GREEN, "  t+%4u NET < IPv6 ping answer after %u ms, Windows gets IPv6 too", Tms, Tms - mN6At);
        KpNetV6 (mN6Ra, mN6RaLen, mN6Pre);
        KpNetRx (mN6Ra, mN6RaLen);
      }

      return;
    }
  }

  if (mNetUp) {
    mNetIn++;
    KpNetRx (P, Len);
  }
}

/** 硬體讀到哪個 DRB。 **/
STATIC
UINT32
DpRd (
  IN UINT32  Q
  )
{
  return ((MmioRead32 (DP_SUL + 0xE0 + 4 * Q) >> 16) / 2) & (DP_DRB_N - 1);
}

/** 看數據機有沒有交封包過來，也看我們送的有沒有被拿走。 **/
STATIC
VOID
DpPoll (
  IN UINT32  Tms
  )
{
  UINT32        W;
  UINT32        Done;
  UINT32        E[4];
  UINT64        A;
  UINT64        B;
  UINT32        Len;
  UINT32        n;

  if (!mDpUp) {
    return;
  }

  if (!mDpTook && (mDpTxN != 0) && (DpRd (mDpTxq) == mDpTxW[mDpTxq])) {
    mDpTook = TRUE;
    Log (C_GREEN, "  t+%4u NET   the modem side took our packet", Tms);
  }

  W = MmioRead32 (DP_SDL + 0x60) & 0x3FFFF;
  if (W >= DP_PIT_N) {
    return;
  }

  for (Done = 0; (mDpRd != W) && (Done < 128); Done++) {
    B = mDpMem + DP_O_PIT + mDpRd * 16;
    Barrier ();
    CopyMem (E, KP (B), 16);
    if ((E[0] == 0) || ((E[3] & 0xFF) != mDpSeq)) {
      if (mDpSeqAt == 0) {
        mDpSeqAt = MAX (Tms, 1);
      }

      if (Tms < mDpSeqAt + 200) {             // 指標先到、內容還沒到：等一下再看
        break;
      }

      mDpSeqErr++;
      if (mDpSeqErr <= 4) {
        Log (C_YELLOW, "  t+%4u NET   descriptor %u has number %u, expected %u (%08x)", Tms, mDpRd, E[3] & 0xFF, mDpSeq, E[0]);
      }

      mDpSeq = E[3] & 0xFF;
    }

    mDpSeqAt = 0;
    mDpSeq   = (mDpSeq >= 0xFE) ? 0 : mDpSeq + 1;
    mDpRd    = (mDpRd + 1) % DP_PIT_N;
    mDpPits++;
    if ((E[0] & BIT0) != 0) {                 // 封包說明
      mDpChan  = (E[0] >> 16) & 0xFF;
      mDpFirst = TRUE;
      continue;
    }

    if (E[0] == 0) {
      continue;
    }

    A   = LShiftU64 (E[2] & 0xFF, 32) | E[1];
    Len = E[0] >> 16;
    mDpBack[((E[0] & BIT2) != 0) ? 1 : 0]++;
    if (mDpFirst) {
      mDpAsmLen = 0;
      mDpAsmBad = FALSE;
    }

    B = mDpMem + (((E[0] & BIT2) != 0) ? DP_O_PAGE : DP_O_SKB);
    n = ((E[0] & BIT2) != 0) ? DP_MEM_SZ - DP_O_PAGE : DP_O_PAGE - DP_O_SKB;
    if ((Len == 0) || (Len > DP_BUF_SZ) || (A < B) || (A + Len > B + n)) {
      mDpBad++;
      mDpAsmBad = TRUE;
      if (mDpBad <= 4) {
        Log (C_YELLOW, "  t+%4u NET   descriptor points outside our buffers (length %u)", Tms, Len);
      }
    } else if (mDpAsmLen + Len > sizeof (mDpAsm)) {
      mDpAsmBad = TRUE;
      mDpBad++;
    } else if (!mDpAsmBad) {
      Barrier ();
      CopyMem (mDpAsm + mDpAsmLen, KP (A), Len);
      mDpAsmLen += Len;
    }

    if (((E[0] & BIT1) == 0) && !mDpAsmBad) {
      if ((mImsIf != 0) && (mDpChan == mImsIf % 100) && (mDpChan != mDpIf)) {
        mImsPk++;                             // IMS 的封包由數據機自己處理；真的送過來也不給 Windows
      } else {
        DpTake (mDpAsm, mDpAsmLen, Tms);
      }
    }

    mDpFirst = (BOOLEAN)((E[0] & BIT1) == 0); // 還有下一段就不是新封包
  }

  if ((Done != 0) && !DpCmd (DP_PDDL + 0x24, Done)) {
    Log (C_YELLOW, "  t+%4u NET   the receive ring did not take back %u entries", Tms, Done);
  }

  for (n = 0; n < 2; n++) {                   // 用過的緩衝還給硬體，湊 32 個一次
    if (mDpBack[n] >= 32) {
      if (DpCmd (DP_PDDL + 0x04, mDpBack[n] | ((n == 1) ? BIT16 : 0))) {
        mDpBack[n] = 0;
      }
    }
  }
}

/** 告訴硬體有新的 DRB；它正在忙就留到下一次。 **/
STATIC
BOOLEAN
DpBell (
  IN UINT32  Q
  )
{
  if (mDpOwe[Q] == 0) {
    return TRUE;
  }

  Barrier ();
  if (!PollBits (DP_PDUL + 0xB0 + 4 * Q, BIT31, 0, 20)) {
    if (++mDpBell <= 4) {
      Log (C_YELLOW, "  NET   the send ring is busy, trying again");
    }

    return FALSE;
  }

  DpSet (DP_PDUL + 0xB0 + 4 * Q, mDpOwe[Q] | BIT31);
  mDpOwe[Q] = 0;
  return TRUE;
}

/** 把 TX 區裡第 Off 個位元組起的一個 IP 封包排進上行環（還沒通知硬體）。 **/
STATIC
VOID
DpPost (
  IN UINT32  Off,
  IN UINT32  Tot
  )
{
  UINT64  Ta;
  UINT64  D;

  Ta = mDpMem + DP_O_TX + Off;
  D  = mDpMem + DP_O_DRB + mDpTxq * DP_DRB_N * 8 + mDpTxW[mDpTxq] * 8;
  WriteUnaligned32 ((UINT32 *)KP (D), 1 | BIT2 | (Tot << 16));             // 說明：長度
  WriteUnaligned32 ((UINT32 *)KP (D + 4), mDpIf << 16);                  // 介面編號
  WriteUnaligned32 ((UINT32 *)KP (D + 8), ((UINT32)RShiftU64 (Ta, 24) & 0xFF00) | (Tot << 16));
  WriteUnaligned32 ((UINT32 *)KP (D + 12), (UINT32)Ta);
  mDpTxW[mDpTxq]  = (mDpTxW[mDpTxq] + 2) & (DP_DRB_N - 1);
  mDpOwe[mDpTxq] += 4;
  mDpTxN++;
  mDpTxB += Tot;
}

/** 把 Windows 要送的封包搬進上行環：最多放滿格子，其他的留在 Windows 那邊排隊。 **/
STATIC
VOID
NetSend (
  VOID
  )
{
  UINT32  Used;
  UINT32  Off;
  UINT32  n;

  if (!mDpUp || !mNetUp) {
    return;
  }

  if (KpNetWaiting ()) {
    for (Used = ((mDpTxW[mDpTxq] - DpRd (mDpTxq)) & (DP_DRB_N - 1)) / 2; Used < DP_SLOTS; Used++) {
      Off = (DP_SLOT0 + mDpSlot) * DP_BUF_SZ;
      n   = KpNetTx ((UINT8 *)KP (mDpMem + DP_O_TX + Off), DP_BUF_SZ);
      if (n == 0) {
        break;
      }

      mDpSlot = (mDpSlot + 1) % DP_SLOTS;
      mNetOut++;
      DpPost (Off, n);
    }
  }

  DpBell (mDpTxq);
}

/** IPv6 測試：最多 3 次 ping，有回答才讓 Windows 用 IPv6。 **/
STATIC
VOID
N6Step (
  IN UINT32  Tms
  )
{
  UINT8   *T;
  UINT32  S;

  if (!mDpUp || !mNetUp || mN6Ok || (mN6RaLen == 0) || (mN6Try > N6_TRIES) || ((mN6Try != 0) && (Tms < mN6At + 2000))) {
    return;
  }

  if (++mN6Try > N6_TRIES) {
    Log (C_YELLOW, "  t+%4u NET   no IPv6 ping answer, Windows gets IPv4 only", Tms);
    return;
  }

  if (mN6Try == 1) {
    WriteUnaligned32 ((UINT32 *)mN6Id, KpRandom ());
    WriteUnaligned32 ((UINT32 *)(mN6Id + 4), KpRandom ());
    mN6Id[0] = (UINT8)((mN6Id[0] & 0xFC) | 1);   // 不會是全 0，也不冒充硬體位址
  }

  mN6At = Tms;
  T     = (UINT8 *)KP (mDpMem + DP_O_TX + DP_BUF_SZ);
  ZeroMem (T, 72);
  T[0] = 0x60;
  PutBe16 (T + 4, 32);
  T[6] = 58;
  T[7] = 64;
  CopyMem (T + 8, mN6Pre, 8);
  CopyMem (T + 16, mN6Id, 8);
  CopyMem (T + 24, mN6Dst, 16);
  T[40] = 128;
  PutBe16 (T + 44, DP_ID);
  PutBe16 (T + 46, mN6Try);
  CopyMem (T + 48, "pIMP IPv6 test 2027-----", 24);
  S = IpSum (T + 40, 32, IpSum (T + 8, 32, 32 + 58));
  PutBe16 (T + 42, 0xFFFF ^ S);
  Log (C_CYAN, "  t+%4u NET > IPv6 ping (try %u)", Tms, mN6Try);
  DpPost (DP_BUF_SZ, 72);
  DpBell (mDpTxq);
}

/** 連線給 Windows 用，或收回來。 **/
STATIC
VOID
NetLink (
  IN BOOLEAN  Up,
  IN UINT32   Tms
  )
{
  if (Up) {
    if (mDpUp && (mDpIp != 0) && !mNetUp) {
      mNetUp = TRUE;
      KpNetLink (TRUE, mDpIp);
      Log (C_GREEN, "  t+%4u *** 4G LINK HANDED TO WINDOWS ***", Tms);
      KpState ("on 4G, Windows can use it");
    }

    return;
  }

  mN6Ok    = FALSE;
  mN6Try   = 0;
  mN6RaLen = 0;
  KpNetV6 (NULL, 0, NULL);
  if (mNetUp) {
    mNetUp = FALSE;
    KpNetLink (FALSE, 0);
  }
}

/** 送一個 IPv4 封包：Dst、Proto，內容已放在 T + 20，長 N。 **/
STATIC
BOOLEAN
DpSend (
  IN UINT8   *T,
  IN UINT32  Proto,
  IN UINT32  Dst,
  IN UINT32  N
  )
{
  UINT32  S;
  UINT32  Tot;

  Tot = 20 + N;
  ZeroMem (T, 20);
  T[0] = 0x45;
  PutBe16 (T + 2, Tot);
  PutBe16 (T + 4, DP_ID + mDpTxN);
  T[8] = 64;
  T[9] = (UINT8)Proto;
  PutBe32 (T + 12, mDpIp);
  PutBe32 (T + 16, Dst);
  PutBe16 (T + 10, 0xFFFF ^ IpSum (T, 20, 0));
  if (Proto == 1) {
    PutBe16 (T + 22, 0);
    PutBe16 (T + 22, 0xFFFF ^ IpSum (T + 20, N, 0));
  } else {
    PutBe16 (T + 26, 0);
    S = 0xFFFF ^ IpSum (T + 20, N, IpSum (T + 12, 8, 17 + N));
    PutBe16 (T + 26, (S == 0) ? 0xFFFF : S);
  }

  DpPost ((UINT32)(T - (UINT8 *)KP (mDpMem + DP_O_TX)), Tot);
  mDpTook = FALSE;
  return DpBell (mDpTxq);
}

/** 一次 ping（1.1.1.1）。 **/
STATIC
BOOLEAN
DpPing (
  VOID
  )
{
  UINT8  *T;

  T = (UINT8 *)KP (mDpMem + DP_O_TX);
  ZeroMem (T + 20, 8);
  T[20] = 8;
  PutBe16 (T + 24, DP_ID);
  PutBe16 (T + 26, 1);
  CopyMem (T + 28, "Happy New Year 2027 from pIMP :)", 32);
  return DpSend (T, 1, DP_PING_DST, 40);
}

/** 一次網址查詢（向 8.8.8.8 問 example.com 的 A 記錄）。 **/
STATIC
BOOLEAN
DpDns (
  VOID
  )
{
  STATIC CONST UINT8  Q[] = { 0x20, 0x27, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0, 7, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1 };
  UINT8               *T;

  T = (UINT8 *)KP (mDpMem + DP_O_TX + 0x800);
  PutBe16 (T + 20, DP_DNS_PORT);
  PutBe16 (T + 22, 53);
  PutBe16 (T + 24, 8 + sizeof (Q));
  CopyMem (T + 28, Q, sizeof (Q));
  return DpSend (T, 17, DP_DNS_DST, 8 + sizeof (Q));
}

/** +EIF: <id>, ifup, <type>, <ipv4>, …：遮掉之前先記下確認指令要用的編號、類型，和我們的 IPv4。 **/
STATIC
VOID
DpEif (
  IN CONST CHAR8  *L
  )
{
  CONST CHAR8  *P;
  UINT32       F[3];
  UINT32       Ip;
  UINT32       i;
  UINT32       V;
  UINT32       n;

  P = L + 5;                                  // "+EIF:"
  if (AsciiStrStr (L, "ifdown") != NULL) {
    V = (UINT32)AsciiStrDecimalToUintn (P + ((*P == ' ') ? 1 : 0));
    if (V == mOthId) {
      mOthId = 0;
    }

    if ((mImsIf != 0) && (V == mImsIf)) {
      mImsUp = FALSE;
      return;
    }

    if ((mEifCmd[0] != 0) && (V % 100 == mDpIf)) {
      mNetDown   = TRUE;
      mKick      = TRUE;
      mEifLock   = FALSE;
      mEifCmd[0] = 0;
      mDpIp      = 0;
      mNetAsk    = FALSE;
      NetLink (FALSE, 0);
    }

    return;
  }

  if (AsciiStrStr (L, "ifup") == NULL) {
    return;
  }

  ZeroMem (F, sizeof (F));
  for (i = 0; i < 3; i++) {
    while (*P == ' ') {
      P++;
    }

    for (V = 0, n = 0; (*P >= '0') && (*P <= '9') && (n < 5); P++, n++) {
      V = V * 10 + (UINT32)(*P - '0');
    }

    if ((n == 0) && (i != 1)) {
      return;
    }

    F[i] = V;
    while ((*P != 0) && (*P != ',')) {
      P++;
    }

    if (*P == ',') {
      P++;
    }
  }

  while ((*P == ' ') || (*P == '"')) {
    P++;
  }

  for (i = 0, Ip = 0; i < 4; i++) {
    for (V = 0, n = 0; (*P >= '0') && (*P <= '9') && (n < 4); P++, n++) {
      V = V * 10 + (UINT32)(*P - '0');
    }

    if ((n == 0) || (V > 255) || ((i < 3) && (*P != '.'))) {
      Ip = 0;
      break;
    }

    Ip = (Ip << 8) | V;
    P += (i < 3) ? 1 : 0;
  }

  if ((mImsIf != 0) && (F[0] == mImsIf)) {
    mImsUp = TRUE;
    return;
  }

  // v0.6：手上的連線好好的，或我們還沒要求開連線：這是數據機自己開的另一條（通常是 IMS），先記著就好
  if ((mEifLock && (F[0] % 100 != mDpIf)) || (mImsSet && !mEifLock && !mNetAsk && (F[0] % 100 != mDpIf || !mNetDown))) {
    mOthId = F[0];
    mOthTy = F[2];
    mOthIp = Ip;
    return;
  }

  if ((mEifLock && ((Ip == mDpIp) || (Ip == 0))) || ((mDpIp != 0) && (Ip == 0))) {
    return;                                   // 已經回覆過，或手上那個有 IPv4 而這個沒有
  }

  if (mEifLock) {                             // 沒先說斷線就換了位址：收回來，重新確認
    mEifLock = FALSE;
    mNetDown = TRUE;
    NetLink (FALSE, 0);
  }

  mKick = TRUE;

  mDpIf = F[0] % 100;
  mDpIp = Ip;
  AsciiSPrint (mEifCmd, sizeof (mEifCmd), "AT+EIF=%u, \"ifst\", \"up\", %u", F[0], F[2]);
}

/** 測試的結果與診斷數字。 **/
STATIC
VOID
DpReport (
  VOID
  )
{
  CHAR8   L[140];
  UINT32  w;
  UINT32  i;
  UINTN   k;

  Log (C_CYAN, "MD NET    data hardware: %a; clock gate was %x, clock was %x; memory %lx", mDpWhy, mDpCg, mDpCk, mDpMem);
  Log (C_CYAN, "MD NET    sent %u packets, %u bytes, on queue %u; %a; received %u packets, %u unreadable, %u descriptors, %u out of order",
       mDpTxN, (UINT32)mDpTxB, mDpTxq, (mDpTxN == 0) ? "nothing to take" : mDpTook ? "all taken by the modem side" : "NOT all taken", mDpRx, mDpBad, mDpPits, mDpSeqErr);
  for (w = 0; w < 2; w++) {
    k = 0;
    L[0] = 0;
    for (i = 0; i < DP_REG_N; i++) {
      k += AsciiSPrint (L + k, sizeof (L) - k, " %a %x", mDpRegN[i], mDpReg[w][i]);
      if ((i % 6 == 5) && ((mDpReg[w][12] | mDpReg[w][0]) != 0)) {
        Log (C_WHITE, "  NET %a%a", (w == 0) ? "start:" : "end:  ", L);
        k = 0;
      }
    }
  }

  if ((mPingMs != 0) || (mDnsMs != 0)) {
    Log (C_GREEN, "MD NET RESULT *** REAL ANSWERS CAME BACK FROM THE INTERNET OVER 4G ***");
  } else if (mPingAt == 0) {
    Log (C_YELLOW, "MD NET RESULT the test was not sent");
  } else {
    Log (C_YELLOW, "MD NET RESULT sent, but no answer came back (%a)", !mDpTook ? "the hardware did not take the packets" : (mDpRx != 0) ? "other packets did arrive" : "nothing at all arrived");
  }

  if (mPingAt != 0) {
    Log (C_CYAN, "MD NET    ping 1.1.1.1: %a (%u ms); DNS question to 8.8.8.8: %a (%u ms, code %u)", (mPingMs != 0) ? "ANSWERED" : "no answer", mPingMs,
         (mDnsMs != 0) ? "ANSWERED" : (mDnsAt != 0) ? "no answer" : "not sent", mDnsMs, mDnsCode);
  }
}

/** 照 port_rpc.c 回覆一個 RPC 請求（Req 長 N，含 ccci_header）。 **/
STATIC
VOID
RpcServe (
  IN CONST SMEM_REG  *Ccism,
  IN UINT32          Q,
  IN CONST UINT8     *Req,
  IN UINT32          N
  )
{
  UINT32       Op;
  UINT32       Np;
  UINT32       Pl[6];
  CONST UINT8  *Pp[6];
  UINT32       p;
  UINT32       Pos;
  UINT32       Out;
  UINT32       V;
  UINT32       k;
  CHAR8        Nm[72];
  UINT8        Dts[68];
  UINT8        Am[8];
  INT32        R5;
  CONST CHAR8  *Sv;

  if (N < 24) {
    Log (C_RED, "  RPC too short %u", N);
    return;
  }

  Op  = ReadUnaligned32 ((CONST UINT32 *)(Req + 16));
  Np  = ReadUnaligned32 ((CONST UINT32 *)(Req + 20));
  Pos = 24;
  if (Np > 6) {
    Log (C_RED, "  RPC op %x para_num %u > 6", Op, Np);
    return;
  }

  for (p = 0; p < Np; p++) {
    if (Pos + 4 > N) {
      Log (C_RED, "  RPC op %x para %u past end", Op, p);
      return;
    }

    Pl[p] = ReadUnaligned32 ((CONST UINT32 *)(Req + Pos));
    Pp[p] = Req + Pos + 4;
    Pos  += 4 + ((Pl[p] + 3) & ~3U);
    if ((Pl[p] >= N) || (Pos > N)) {
      Log (C_RED, "  RPC op %x para %u len %u bad", Op, p, Pl[p]);
      return;
    }
  }

  // 回覆：header 先照抄請求（data0、reserved 保留）
  ZeroMem (mResp, sizeof (mResp));
  CopyMem (mResp, Req, 16);
  WriteUnaligned32 ((UINT32 *)(mResp + 16), Op | RPC_RESP_ID);
  Out = 24;
  Nm[0] = 0;
  if ((Op == 0x4002) && (Np >= 2) && (Pl[0] >= 1)) {
    k = (Pl[0] < sizeof (Nm) - 1) ? Pl[0] : (UINT32)(sizeof (Nm) - 1);
    CopyMem (Nm, Pp[0], k);
    Nm[k] = 0;
    V     = FS_FUNC_FAIL;
    for (p = 0; p < ARRAY_SIZE (mGpioAns); p++) {
      if (AsciiStrCmp (Nm, mGpioAns[p].Name) == 0) {
        V = mGpioAns[p].Num;
      }
    }

    for (p = 0; p < 2; p++) {        // 兩個參數都放 get_num（同 kernel）
      WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
      WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), V);
      Out += 8;
    }

    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    Log (C_GREEN, "  RPC GPIO %a -> %d", Nm, (INT32)V);
  } else if ((Op == 0x400E) && (Np == 1) && (Pl[0] >= 2)) {
    k = (Pl[0] - 2 < sizeof (Nm) - 1) ? Pl[0] - 2 : (UINT32)(sizeof (Nm) - 1);
    CopyMem (Nm, Pp[0] + 2, k);
    Nm[k] = 0;
    SetMem (Dts, sizeof (Dts), 0x0F);
    if ((Pp[0][0] == 1) && (AsciiStrCmp (Nm, "mediatek,md_drdi_rf_set_idx") == 0)) {
      WriteUnaligned32 ((UINT32 *)Dts, 7);
    }

    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), 0);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + Out), sizeof (Dts));
    CopyMem (mResp + Out + 4, Dts, sizeof (Dts));
    Out += 4 + sizeof (Dts);
    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    Log (C_GREEN, "  RPC DTSI req %u %a -> %x", Pp[0][0], Nm, ReadUnaligned32 ((UINT32 *)Dts));
  } else if ((Op == 0x4014) && (Np == 1) && (Pl[0] == 0xBC)) {
    // ccci_rpcd：參數 0＝回傳值（4 B）、參數 1＝out（8 B）
    mAmmsQuiet = FALSE;
    if (Pp[0][0] == 1) {
      ParamDump (0, Pp[0], Pl[0]);
    }

    V = (UINT32)AmmsCtl (Pp[0], Am);
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), V);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 8);
    CopyMem (mResp + Out + 4, Am, 8);
    Out += 12;
    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    if (mAmmsQuiet && (V == 0)) {
      // 安靜：不印
    } else if (In4Last (Pp[0]) && (V == 0)) {
      Log (C_GREEN, "  RPC AMMS_DRDI done: %u copy cmds, %u B copied to DRDI smem", mAmmsCopies, mAmmsBytes);
    } else Log (
      (V == 0) ? C_GREEN : C_RED,
      "  RPC AMMS_DRDI cmd %u -> ret %d out %02x %02x %02x %02x %02x",
      Pp[0][0],
      (INT32)V,
      Am[0],
      Am[1],
      Am[4],
      Am[5],
      Am[6]
      );
  } else if ((Op == 0x4015) && (Np == 1) && (Pl[0] == 8)) {
    // SAVE_MD_CAPID：rpcd 會寫 para 分割區 0x28000——這裡不寫，只記下來並回成功
    Log (
      C_YELLOW,
      "  RPC SAVE_MD_CAPID capid %x aac %x (NOT written) -> 0",
      ReadUnaligned32 ((CONST UINT32 *)Pp[0]),
      ReadUnaligned32 ((CONST UINT32 *)(Pp[0] + 4))
      );
    for (p = 0; p < 2; p++) {
      WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
      WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), 0);
      Out += 8;
    }

    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
  } else if ((Op == 0x400F) && (Np >= 1)) {
    // QUERY_AP_SYS_PROPERTY：rpcd property_get(key, value, NULL) → 參數 0＝長度（未設定＝0）、參數 1＝值字串含 NUL
    k = (Pl[0] < sizeof (Nm) - 1) ? Pl[0] : (UINT32)(sizeof (Nm) - 1);
    CopyMem (Nm, Pp[0], k);
    Nm[k] = 0;
    Sv    = "";
    for (p = 0; p < ARRAY_SIZE (mSysProp); p++) {
      if (AsciiStrCmp (Nm, mSysProp[p].Key) == 0) {
        Sv = mSysProp[p].Val;
        break;
      }
    }

    V = (UINT32)AsciiStrLen (Sv);
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), V);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + Out), V + 1);
    CopyMem (mResp + Out + 4, Sv, V + 1);
    Out += 4 + ((V + 1 + 3) & ~3U);
    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    if (V == 0) {
      mPropMiss++;
      Log (C_RED, "  RPC SYS_PROPERTY <%a> -> no value here, answered \"\" (0)", Nm);
    } else {
      Log (C_GREEN, "  RPC SYS_PROPERTY <%a> -> \"%a\" (%u)", Nm, Sv, V);
    }
  } else if (Op == 0x4016) {
    // RF_ECID_DATA：kernel 只收下，回 {0}{0}（參數個數不是 1 時回 {-2}{-2}）；內容是晶片編號，不印
    V = (Np == 1) ? 0 : (UINT32)-2;
    for (p = 0; p < 2; p++) {
      WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
      WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), V);
      Out += 8;
    }

    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    Log (C_GREEN, "  RPC RF_ECID report (%u B, not logged) -> %d", (Np >= 1) ? Pl[0] : 0, (INT32)V);
  } else if ((Op == 0x4012) || (Op == 0x4017)) {
    // 真機 md11 之前沒出現過，先照 kernel 的格式備著（參數個數不是 1 時 0x4012 回 {-2}{-2}、0x4017 回 {0}{0}）：
    //   0x4012 TRNG → {0}{亂數}，亂數用系統的
    //   0x4017 AFC 校正時暫停 UFS 讀寫 → {0}{結果}。這裡沒有做暫停，照實回 -1（真機 kernel 沒有動作時也是 -1）
    if (Np != 1) {
      R5 = (Op == 0x4012) ? -2 : 0;
      V  = (UINT32)R5;
    } else if (Op == 0x4012) {
      R5 = 0;
      V    = KpRandom ();
    } else {
      R5 = 0;
      V  = (UINT32)-1;
    }

    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), (UINT32)R5);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), V);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    Log (C_YELLOW, "  RPC %a -> ret %d", (Op == 0x4012) ? "TRNG (from Windows)" : "UFS IO hold (not held)", R5);
  } else if ((Op == 0x4005) && (Np >= 3) && (Pl[2] >= 4)) {
    // GET_EINT_ATTR（kernel port_rpc.c get_eint_attr_DTSVal；值取自 klimt live DT 的 MD1-SIM1-HOT-PLUG-EINT）
    R5 = EintAttr (Pp[0], Pl[0], ReadUnaligned32 ((CONST UINT32 *)Pp[2]), &V);
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), (UINT32)R5);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), (R5 == 0) ? V : (UINT32)R5);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    k = (Pl[0] < sizeof (Nm) - 1) ? Pl[0] : (UINT32)(sizeof (Nm) - 1);
    CopyMem (Nm, Pp[0], k);
    Nm[k] = 0;
    Log ((R5 == 0) ? C_GREEN : C_WHITE, "  RPC EINT %a type %u -> %d val %d", Nm, ReadUnaligned32 ((CONST UINT32 *)Pp[2]), R5, (R5 == 0) ? (INT32)V : R5);
  } else if ((Op == 0x400D) && (Np == 1) && (Pl[0] >= 8)) {
    // CCCI_LHIF_MAPPING（kernel ccci_rpc_remap_queue）：{介面, 佇列}；2＝一般上行 → 硬體 0，3＝IMS 上行 → 硬體 3。回 {0}{0}
    V = ReadUnaligned32 ((CONST UINT32 *)(Pp[0] + 4));
    if ((V == 2) || (V == 3)) {
      mDpTxq = (V == 3) ? 3 : 0;
    }

    for (p = 0; p < 2; p++) {
      WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
      WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), 0);
      Out += 8;
    }

    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    Log (C_GREEN, "  RPC interface %u goes over queue %u -> hardware queue %u", ReadUnaligned32 ((CONST UINT32 *)Pp[0]), V, mDpTxq);
  } else if (Op == 0x4010) {
    // SAR_TABLE_IDX_QUERY：rpcd 參數 0＝ret（0＝取得失敗）、參數 1＝值
    for (p = 0; p < 2; p++) {
      WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
      WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), 0);
      Out += 8;
    }

    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    Log (C_YELLOW, "  RPC SAR_TABLE_IDX -> ret 0 (n/a) val 0");
  } else {
    for (p = 0; p < Np; p++) {
      ParamDump (p, Pp[p], Pl[p]);
    }

    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), FS_NO_OP);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + 20), 1);
    Log (C_YELLOW, "  RPC op %x (para %u) unknown -> FS_NO_OP", Op, Np);
  }

  // ccci_header：data1＝總長、word2＝channel 33｜seq<<16｜assert（HS2 前＝1）
  WriteUnaligned32 ((UINT32 *)(mResp + 4), Out);
  WriteUnaligned32 ((UINT32 *)(mResp + 8), CH_RPC_TX | ((UINT32)(mRpcTxSeq & 0x7FFF) << 16) | (mHs2 ? 0 : BIT31));
  mRpcTxSeq++;
  if (RingSend (Ccism, Q, mResp, Out)) {
    mRpcAnswered++;
  }
}

// ---------- M3：數據機檔案服務 FS（v0.10；逐 op 對照 /vendor/bin/ccci_mdinit 內的 ccci_fsd v2.3；資料唯讀＋RAM 覆蓋） ----------
//
// 線上格式（ch 14 收、ch 15 回，同一佇列 DATA_FSD_Q＝4）：
//   [ccci_header 16 B][op_id][para_num][len][data 補 4]…（與 RPC 相同）；回覆 op|0xFFFF0000。
//   大封包分段：data0 bit31＝後面還有；後續分段 [hdr 16][op 4][資料]，取 +0x14 之後接上。每段最多 0xD80 B 資料。
//   ccci_header.reserved＝緩衝索引 0～4：真機 HS2 之後同時用 0 與 1，所以重組要按索引分開。
// 磁碟代號（ccci_fsd 表，路徑 "Z:\…" 的 Z:）→ Android 資料夾 → FAT 卷 \klimt\md\fs\<子資料夾>：
//   Z nvdata/md、X protect_f/md、Y protect_s/md、W /vendor/firmware、V nvdata/md_cmn、U /data/vendor/mdlpm、
//   T /vendor/etc/mdota、S nvcfg、R /vendor/etc/md、Q /data/vendor_de/md、O md_sec
// 寫入／建立／搬移／刪除只動 RAM 快取，絕不寫回 FAT 卷或任何分割區（NVRAM 唯讀規則）。
// 真機 HS2 前的用量（ccci_dump「CCCI MD INIT REGION」）：open 140、read 130、write 49、lseek 151、creat 11＋unlink 11
//   （＝0x100C Move 覆寫 11 次）、readdir 42、mkdir 1；HS2 後 op 次數：1026 872、1024 191、1005 77、1003 68、1001 64、
//   1009 60、1013 18、100C 9、1002 6、1007 4、1025 4、1012 1、1014 1。
#define CH_FS_TX            15

#define FS_BUF_MAX          0x4100            // ccci_fsd 大緩衝模式 0x40DC；MD 一次讀 0x4000 → 回覆 0x4040

#define FS_ROOT_A           "\\klimt\\md\\fs"   // 副本在 FAT 卷上的位置

#define FS_BODY_MAX         0x40C8            // ccci_fsd GetPackInfo 的參數總長上限（從 para_num 起算）

#define FS_SLOTS            5

#define FS_FRAG_DATA        0xD80

#define FS_HANDLES          128

#define FS_CACHE_MAX        1024

#define FS_PATH_MAX         192

#define FS_NAME_MAX         64

#define FS_LIST_MAX         512

#define FS_DEPTH_MAX        6

#define FS_TRACE_MAX        64                // 最後幾筆 op（沒到 HS2 或例外時印出）

#define FS_LOG_LIMIT        1500

#define FS_PREFIX_LEN       13                // "\klimt\md\fs\" 的長度（log 省略）

#define FS_CLUSTER          4096

#define FS_TIME_BASE        1735689600ULL     // 2025-01-01（檔案時間一律用固定值；RAM 改過的加上服務秒數）

#define FSE_PARAM           (-2)

#define FSE_DRIVE           (-4)

#define FSE_TOO_MANY        (-5)

#define FSE_NO_MORE         (-6)

#define FSE_NOT_FOUND       (-9)              // errno ENOENT（檔案或上層資料夾不存在都是這個）

#define FSE_BAD_HANDLE      (-10)

#define FSE_OTP             (-12)

#define FSE_ACCESS          (-16)

#define FSE_GENERAL         (-18)             // 其他 errno（EISDIR、EEXIST、ENOTEMPTY、EBADF、EINVAL…）

#define FSE_PATH_NF         (-19)             // 只有不認得的磁碟代號

#define FSE_PATH_LONG       (-49)

#define FS_FLAG_RO          0x00000100U

#define FS_FLAG_CREATE      0x00010000U

#define FS_FLAG_CREATE_ALW  0x00020000U

#define FS_ATTR_DIR         0x10

#define FS_MOVE_COPY        0x00000001U

#define FS_MOVE_KILL        0x00000002U

#define FS_MOVE_OVERWRITE   0x00010000U

typedef struct {
  CHAR8    Path[FS_PATH_MAX];     // FAT 卷上的路徑（\klimt\md\fs\…，反斜線）
  UINT8    *Data;
  UINT32   Size;
  UINT32   Cap;
  UINT32   Mtime;                 // 相對 FS_TIME_BASE 的秒數（0＝沒改過）
  UINT8    IsDir;
  UINT8    Deleted;
  UINT8    Dirty;
  UINT8    OnDisk;
  UINT8    Opaque;                // 資料夾在 RAM 裡被刪過：FAT 上的內容一律當作不存在
} FS_CACHE;

typedef struct {
  CHAR8    Name[FS_NAME_MAX];
  UINT32   Size;
  UINT8    Attr;
} FS_ENT;

typedef struct {
  UINT8    Kind;                  // 0 空、1 檔案（或唯讀開的資料夾）、2 FindFirst
  UINT8    Ro;
  UINT16   Fc;
  UINT32   Pos;
  FS_ENT   *Ents;
  UINT32   EntCnt;
  UINT32   EntIdx;
  CHAR8    Pat[FS_NAME_MAX];
  CHAR8      Dir[FS_PATH_MAX];     // 搜尋的資料夾
  UINT8    Attr;
  UINT8    Mask;
} FS_HND;

typedef struct {
  CHAR8          Drv;
  UINT8          Virt;            // 真機有這個資料夾、但沒有拉副本 → 當成空資料夾
  CONST CHAR8    *Dir;
} FS_DRV;

typedef struct {
  UINT32   Tms;
  UINT16   Op;
  UINT8    Slot;
  INT32    R;
  UINT32   Arg;
  CHAR8    Nm[44];
} FS_TRACE;

STATIC INT32    FcNew (IN CONST CHAR8 *P);
STATIC BOOLEAN  FsStat (IN CONST CHAR8 *P, OUT BOOLEAN *IsDir, OUT UINT32 *Size, OUT UINT32 *Mtime OPTIONAL);
STATIC INT32    FcGet (IN CONST CHAR8 *P);
STATIC INT32    FsList (IN CONST CHAR8 *Dir, OUT FS_ENT **Ents);
STATIC BOOLEAN  FsVirtRoot (IN CONST CHAR8 *P);
STATIC INT32    FsMissErr (IN CONST CHAR8 *P);


STATIC CONST FS_DRV  mFsDrv[] = {
  { 'Z', 0, "nvdata_md"         }, { 'X', 0, "protect_f_md"     }, { 'Y', 0, "protect_s_md"      },
  { 'W', 1, "vendor_firmware"   }, { 'V', 0, "nvdata_md_cmn"    }, { 'U', 0, "data_vendor_mdlpm" },
  { 'T', 0, "vendor_etc_mdota"  }, { 'S', 1, "nvcfg"            }, { 'R', 0, "vendor_etc_md"     },
  { 'Q', 0, "data_vendor_de_md" }, { 'O', 1, "md_sec"           },
};

STATIC FS_CACHE           *mFc        = NULL;

STATIC UINT32             mFcCnt      = 0;

STATIC UINT32             mFcOpaque   = 0;

STATIC FS_HND             *mFh        = NULL;

STATIC UINT8              *mFsSlot[FS_SLOTS];     // 每個緩衝索引各自重組

STATIC UINT32             mFsSlotLen[FS_SLOTS];

STATIC BOOLEAN            mFsSlotOpen[FS_SLOTS];

STATIC UINT8              *mFsReq     = NULL;     // 正在服務的請求（指向某個 mFsSlot）

STATIC UINT32             mFsReqLen   = 0;

STATIC UINT8              *mFsRsp     = NULL;

STATIC UINT32             mFsRspLen   = 0;

STATIC UINT32             mFsRspNp    = 0;

STATIC UINT16             mFsTxSeq    = 0;

STATIC UINT32             mFsNow      = 0;        // 目前請求的服務時間（ms）

STATIC UINT32             mFsOps      = 0;

STATIC UINT32             mFsErrs     = 0;

STATIC UINT32             mFsRdBytes  = 0;

STATIC UINT32             mFsWrBytes  = 0;

STATIC UINT32             mFsOpCnt[0x28];

STATIC UINT32             mFsLogged   = 0;

STATIC INT32              mFsCwH      = 0;        // 上一次 CMPT_Write 用的 handle

STATIC BOOLEAN            mFsTail     = FALSE;    // 最近一次 FsPath 的路徑以分隔符號結尾（只能是資料夾，不能當檔案建立）

STATIC INT32              mFsCrH      = 0;        // 上一次 CMPT_Read_EX 回的 handle

STATIC UINT32             mFsCrDe[2][2];           // [Ex] 上一次 CMPT_Read／_EX 回的 {done, err}（ccci_fsd 有兩條錯誤路徑不寫這兩欄）

STATIC UINT32             mFsUnk      = 0;        // 沒實作或不認得的 op 次數

STATIC FS_TRACE           mFsTr[FS_TRACE_MAX];

STATIC UINT32             mFsTrCnt    = 0;

/** log 用的短路徑（去掉 \klimt\md\fs\）。 **/
STATIC
CONST CHAR8 *
FsShort (
  IN CONST CHAR8  *P
  )
{
  return (AsciiStrLen (P) > FS_PREFIX_LEN) ? P + FS_PREFIX_LEN : P;
}

/**
  MD 的 UTF-16 路徑（Src，Len 位元組）→ FAT 路徑 Out（\klimt\md\fs\<dir>\…）。
  照 ccci_fsd：取每個 UTF-16 的低位元組、反斜線、拒絕 ".."、前兩字元是磁碟代號。回 0 或 FS 錯誤碼。
  Md 回傳原始 ASCII 形式（給 log 用）。
**/
STATIC
INT32
FsPath (
  IN  CONST UINT8  *Src,
  IN  UINT32       Len,
  OUT CHAR8        *Out,
  OUT CHAR8        *Md
  )
{
  UINT32  i;
  UINT32  n;
  UINT32  k;
  CHAR8   c;
  UINTN   L;

  Out[0] = 0;
  n      = 0;
  for (i = 0; (i + 1 < Len) && (n < FS_PATH_MAX - 1); i += 2) {
    c = (CHAR8)Src[i];
    if (c == 0) {
      break;
    }

    if ((c < 0x20) || (c > 0x7E)) {
      c = '?';
    }

    c = (c == '/') ? '\\' : c;
    if ((c == '\\') && (n > 0) && (Md[n - 1] == '\\')) {
      continue;                            // Linux 把連續斜線當一個
    }

    Md[n++] = c;
  }

  Md[n] = 0;
  if ((n < 2) || (Md[1] != ':')) {
    return FSE_PATH_NF;
  }

  for (i = 1; i < n; i++) {
    if ((Md[i] == '.') && (Md[i - 1] == '.')) {
      return FSE_ACCESS;                   // "can't use relative path for security"
    }
  }

  for (k = 0; k < ARRAY_SIZE (mFsDrv); k++) {
    if (mFsDrv[k].Drv == Md[0]) {
      break;
    }
  }

  if (k == ARRAY_SIZE (mFsDrv)) {
    return FSE_PATH_NF;
  }

  AsciiSPrint (Out, FS_PATH_MAX, "\\klimt\\md\\fs\\%a", mFsDrv[k].Dir);
  L = AsciiStrLen (Out);
  if (L + (n - 2) + 2 >= FS_PATH_MAX) {
    return FSE_PATH_LONG;
  }

  if ((n > 2) && (Md[2] != '\\') && (Md[2] != '/')) {
    Out[L++] = '\\';
  }

  for (i = 2; i < n; i++) {                // 連續的分隔符號合併成一個（同一個檔案只能有一筆快取）；'/' 也算分隔
    c = (Md[i] == '/') ? '\\' : Md[i];
    if ((c != '\\') || (Out[L - 1] != '\\')) {
      Out[L++] = c;
    }
  }

  mFsTail = (BOOLEAN)(Out[L - 1] == '\\');
  if (mFsTail) {
    L--;
  }

  Out[L] = 0;
  return 0;
}

STATIC
CHAR8
FsUp (
  IN CHAR8  c
  )
{
  return ((c >= 'a') && (c <= 'z')) ? (CHAR8)(c - 32) : c;
}

/** P 在資料夾 Dir 底下（任意深度）？不分大小寫。 **/
STATIC
BOOLEAN
FsUnder (
  IN CONST CHAR8  *P,
  IN CONST CHAR8  *Dir
  )
{
  while (*Dir != 0) {
    if (FsUp (*P) != FsUp (*Dir)) {
      return FALSE;
    }

    P++;
    Dir++;
  }

  return (*P == '\\') && (P[1] != 0);
}

STATIC
INT32
FcFind (
  IN CONST CHAR8  *P
  )
{
  UINT32  i;

  for (i = 0; i < mFcCnt; i++) {
    if (AsciiStriCmp (mFc[i].Path, P) == 0) {
      return (INT32)i;
    }
  }

  return -1;
}

/** 標記 RAM 修改。 **/
STATIC
VOID
FcTouch (
  IN INT32  x
  )
{
  mFc[x].Dirty = 1;
  mFc[x].Mtime = 1 + mFsNow / 1000;
}

/** P 在某個「RAM 裡被刪過」的資料夾底下 → FAT 上的內容不算數。 **/
STATIC
BOOLEAN
FcHidden (
  IN CONST CHAR8  *P
  )
{
  UINT32  i;

  if (mFcOpaque == 0) {
    return FALSE;
  }

  for (i = 0; i < mFcCnt; i++) {
    if (mFc[i].Opaque && FsUnder (P, mFc[i].Path)) {
      return TRUE;
    }
  }

  return FALSE;
}

/** 磁碟代號的根資料夾是「真機有、我們沒副本」的虛擬空資料夾？ **/
STATIC
BOOLEAN
FsVirtRoot (
  IN CONST CHAR8  *P
  )
{
  UINT32  k;

  if (AsciiStrLen (P) <= FS_PREFIX_LEN) {
    return FALSE;
  }

  for (k = 0; k < ARRAY_SIZE (mFsDrv); k++) {
    if (mFsDrv[k].Virt && (AsciiStriCmp (P + FS_PREFIX_LEN, mFsDrv[k].Dir) == 0)) {
      return TRUE;
    }
  }

  return FALSE;
}

/** stat：P 存在就回 TRUE（RAM 優先，再看 FAT；不讀內容）。 **/

/** P 的上層資料夾存在嗎（FAT、RAM 建立的、或虛擬根）。 **/
STATIC
BOOLEAN
FsParentOk (
  IN CONST CHAR8  *P
  )
{
  CHAR8    Par[FS_PATH_MAX];
  UINTN    L;
  BOOLEAN  IsDir;
  UINT32   Sz;

  AsciiStrCpyS (Par, FS_PATH_MAX, P);
  L = AsciiStrLen (Par);
  while ((L > 0) && (Par[L - 1] != '\\')) {
    L--;
  }

  if (L <= 1) {
    return FALSE;
  }

  Par[L - 1] = 0;
  return FsStat (Par, &IsDir, &Sz, NULL) && IsDir;
}

/** 在 RAM 建立（或清空）檔案 P。回快取索引或負值。 **/
STATIC
INT32
FcCreate (
  IN CONST CHAR8  *P
  )
{
  INT32  x;

  x = FcFind (P);
  if (x < 0) {
    x = FcNew (P);
    if (x < 0) {
      return -1;
    }
  }

  mFc[x].Deleted = 0;
  mFc[x].IsDir   = 0;
  mFc[x].Size    = 0;
  FcTouch (x);
  return x;
}

/** 在 RAM 刪除 P（不必先讀內容）。資料夾另外標記 Opaque。檔案還開著時，舊 handle 繼續看舊內容（同 Linux unlink）。 **/
STATIC
BOOLEAN
FcKill (
  IN CONST CHAR8  *P,
  IN BOOLEAN      IsDir
  )
{
  INT32   x;
  UINT32  h;

  x = FcFind (P);
  for (h = 1; (x >= 0) && (h <= FS_HANDLES); h++) {
    if ((mFh[h].Kind == 1) && (mFh[h].Fc == x)) {
      mFc[x].Path[0] = '?';                // 改名成查不到的路徑（只剩 handle 看得到），下面另建一筆「已刪除」
      x              = -1;
    }
  }

  if (x < 0) {
    x = FcNew (P);
    if (x < 0) {
      return FALSE;
    }

    mFc[x].OnDisk = 1;
    mFc[x].IsDir  = IsDir ? 1 : 0;
  }

  mFc[x].Deleted = 1;
  FcTouch (x);
  if (IsDir && !mFc[x].Opaque) {
    mFc[x].Opaque = 1;
    mFcOpaque++;
  }

  return TRUE;
}

STATIC
INT32
FsAllocH (
  VOID
  )
{
  UINT32  h;

  for (h = 1; h <= FS_HANDLES; h++) {
    if (mFh[h].Kind == 0) {
      ZeroMem (&mFh[h], sizeof (FS_HND));
      return (INT32)h;
    }
  }

  return FSE_TOO_MANY;
}

STATIC
VOID
FsFreeH (
  IN UINT32  h
  )
{
  if (mFh[h].Ents != NULL) {
    MdFree (mFh[h].Ents);
  }

  ZeroMem (&mFh[h], sizeof (FS_HND));
}

STATIC
BOOLEAN
FsHOk (
  IN INT32  h,
  IN UINT8  Kind
  )
{
  return (h >= 1) && (h <= FS_HANDLES) && (mFh[h].Kind == Kind);
}

/** handle 對應的檔名（log 用）。 **/
STATIC
CONST CHAR8 *
FsHName (
  IN INT32  h
  )
{
  return FsHOk (h, 1) ? FsShort (mFc[mFh[h].Fc].Path) : "?";
}

/**
  P 不存在時該回的錯誤碼：路徑中間某一層是檔案 → errno ENOTDIR → -18；其他 → ENOENT → -9。
**/
STATIC
INT32
FsMissErr (
  IN CONST CHAR8  *P
  )
{
  CHAR8    Par[FS_PATH_MAX];
  UINTN    L;
  BOOLEAN  IsDir;
  UINT32   Sz;

  AsciiStrCpyS (Par, FS_PATH_MAX, P);
  L = AsciiStrLen (Par);
  while (L > 1) {
    while ((L > 1) && (Par[L - 1] != '\\')) {
      L--;
    }

    if (L <= 1) {
      break;
    }

    Par[--L] = 0;
    if (FsStat (Par, &IsDir, &Sz, NULL)) {
      return IsDir ? FSE_NOT_FOUND : FSE_GENERAL;
    }
  }

  return FSE_NOT_FOUND;
}

/** P 所在的磁碟代號資料夾在不在（真機的 R:／Q: 不存在 → statfs 失敗）。 **/
STATIC
BOOLEAN
FsDriveOk (
  IN CONST CHAR8  *P
  )
{
  CHAR8    Root[FS_PATH_MAX];
  UINTN    i;
  BOOLEAN  IsDir;
  UINT32   Sz;

  AsciiStrCpyS (Root, FS_PATH_MAX, P);
  for (i = AsciiStrLen (FS_ROOT_A) + 1; Root[i] != 0; i++) {
    if (Root[i] == '\\') {
      Root[i] = 0;
      break;
    }
  }

  return FsStat (Root, &IsDir, &Sz, NULL) && IsDir;
}

/**
  開檔（照 FS_CCCI_Open）：CREATE 0x10000＝O_RDWR|O_CREAT、CREATE_ALWAYS 0x20000 再加 O_TRUNC、
  否則 0x100＝O_RDONLY、其他 O_RDWR。資料夾只有 O_RDONLY 開得起來（MD 用這招檢查資料夾在不在）。
  回 handle（≥1）或錯誤碼。
**/
STATIC
INT32
FsOpen (
  IN CONST CHAR8  *P,
  IN UINT32       Flag
  )
{
  INT32    x;
  INT32    h;
  BOOLEAN  Create;
  BOOLEAN  Ro;

  Create = (Flag & (FS_FLAG_CREATE | FS_FLAG_CREATE_ALW)) != 0;
  Ro     = !Create && ((Flag & FS_FLAG_RO) != 0);
  h      = FsAllocH ();
  if (h < 0) {
    return h;
  }

  if (AsciiStrnCmp (P, FS_ROOT_A "\\vendor_firmware\\", sizeof (FS_ROOT_A "\\vendor_firmware\\") - 1) == 0) {
    return FSE_NOT_FOUND;                  // W:（/vendor/firmware，唯讀）：ccci_fsd 只會去找 DSP 映像，這台沒有
  }

  x = FcGet (P);
  if (x == -2) {
    return FSE_GENERAL;
  }

  if ((x >= 0) && !mFc[x].IsDir && mFsTail) {
    return FSE_GENERAL;                    // ENOTDIR：檔案後面又接反斜線（Linux：建立→EISDIR，開啟→ENOTDIR）
  }

  if ((x >= 0) && mFc[x].IsDir && !Ro) {
    return FSE_GENERAL;                    // EISDIR
  }

  if (x < 0) {
    if (!Create || !FsParentOk (P)) {
      return FsMissErr (P);                // 檔案或上層資料夾不存在
    }

    if (mFsTail || !FsDriveOk (P)) {
      return FSE_GENERAL;                  // EISDIR：結尾是反斜線，或磁碟代號本身，不能建成檔案
    }


    x = FcCreate (P);
    if (x < 0) {
      return FSE_GENERAL;
    }
  } else if ((Flag & FS_FLAG_CREATE_ALW) != 0) {
    mFc[x].Size = 0;
    FcTouch (x);
  }

  mFh[h].Kind = 1;
  mFh[h].Ro   = Ro ? 1 : 0;
  mFh[h].Fc   = (UINT16)x;
  mFh[h].Pos  = 0;
  return h;
}

/** 關 handle（照 FS_CCCI_Close／FindClose：檔案或搜尋 handle 都收）。 **/
STATIC
INT32
FsClose (
  IN INT32  h
  )
{
  if (!FsHOk (h, 1) && !FsHOk (h, 2)) {
    return FSE_BAD_HANDLE;
  }

  FsFreeH ((UINT32)h);
  return 0;
}

STATIC
INT32
FsSize (
  IN  INT32   h,
  OUT UINT32  *Size
  )
{
  if (!FsHOk (h, 1)) {
    return FsHOk (h, 2) ? FSE_GENERAL : FSE_BAD_HANDLE;   // *Size 不動（0x1026 失敗時原樣回請求裡的 size 欄，同 ccci_fsd）
  }

  *Size = mFc[mFh[h].Fc].IsDir ? FS_CLUSTER : mFc[mFh[h].Fc].Size;
  return 0;
}

/** lseek：回新位置；whence＞2 → -2；位置變負 → EINVAL → -18。 **/
STATIC
INT32
FsSeek (
  IN INT32   h,
  IN INT32   Off,
  IN UINT32  Whence
  )
{
  INT64  P;

  if (!FsHOk (h, 1) && !FsHOk (h, 2)) {
    return FSE_BAD_HANDLE;
  }

  if (Whence > 2) {
    return FSE_PARAM;
  }

  if (mFh[h].Kind == 2) {
    return FSE_GENERAL;                    // 搜尋 handle 不能 seek（EBADF）
  }

  P = Off;
  if (Whence == 1) {
    P += mFh[h].Pos;
  } else if (Whence == 2) {
    P += mFc[mFh[h].Fc].Size;
  }

  if ((P < 0) || (P > 0x7FFFFFFF)) {
    return FSE_GENERAL;
  }

  mFh[h].Pos = (UINT32)P;
  return (INT32)P;
}

/** 讀：資料放進 Dst，*Cnt＝實際長度。回 0 或錯誤碼。 **/
STATIC
INT32
FsRead (
  IN  INT32   h,
  OUT UINT8   *Dst,
  IN  UINT32  Len,
  OUT UINT32  *Cnt
  )
{
  FS_CACHE  *C;
  UINT32    n;

  *Cnt = 0;
  if (!FsHOk (h, 1)) {
    return FsHOk (h, 2) ? FSE_GENERAL : FSE_BAD_HANDLE;   // 搜尋 handle → EBADF
  }

  C = &mFc[mFh[h].Fc];
  if (C->IsDir) {
    return FSE_GENERAL;                    // EISDIR
  }

  if (mFh[h].Pos >= C->Size) {
    return 0;                              // EOF
  }

  n = C->Size - mFh[h].Pos;
  if (n > Len) {
    n = Len;
  }

  CopyMem (Dst, C->Data + mFh[h].Pos, n);
  mFh[h].Pos += n;
  mFsRdBytes += n;
  *Cnt        = n;
  return 0;
}

/** 確保 RAM 緩衝至少 Need 位元組。 **/
STATIC
BOOLEAN
FcGrow (
  IN FS_CACHE  *C,
  IN UINT32    Need
  )
{
  UINT32  NewCap;
  UINT8   *Nb;

  if (Need <= C->Cap) {
    return TRUE;
  }

  NewCap = (Need + 0xFFF) & ~0xFFFU;
  if (NewCap < SIZE_16MB) {
    NewCap += (NewCap / 2) & ~0xFFFU;        // 一路附加的檔案不要每次都換一塊
  }

  Nb     = MdZalloc (NewCap);
  if (Nb == NULL) {
    return FALSE;
  }

  if (C->Data != NULL) {
    CopyMem (Nb, C->Data, C->Size);
    MdFree (C->Data);
  }

  C->Data = Nb;
  C->Cap  = NewCap;
  return TRUE;
}

/** 寫（只進 RAM）。回 0 或錯誤碼；失敗時 *Done＝-1（同 write() 的回傳值）。 **/
STATIC
INT32
FsWrite (
  IN  INT32        h,
  IN  CONST UINT8  *Src,
  IN  UINT32       Len,
  OUT UINT32       *Done
  )
{
  FS_CACHE  *C;
  UINT32    End;

  if (!FsHOk (h, 1)) {
    if (FsHOk (h, 2)) {
      *Done = (UINT32)-1;
      return FSE_GENERAL;                  // 搜尋 handle → EBADF
    }

    return FSE_BAD_HANDLE;                 // *Done 不動（呼叫端已設 0）
  }

  C     = &mFc[mFh[h].Fc];
  *Done = (UINT32)-1;                      // write() 失敗回 -1
  if (mFh[h].Ro || C->IsDir) {
    return FSE_GENERAL;                    // EBADF
  }

  if (Len == 0) {
    *Done = 0;                             // 寫 0 B：不會把檔案撐大到 seek 的位置
    return 0;
  }

  End = mFh[h].Pos + Len;
  if ((End < mFh[h].Pos) || (End > SIZE_16MB) || !FcGrow (C, End)) {
    Log (C_RED, "  FS write %a pos %x len %x refused", FsShort (C->Path), mFh[h].Pos, Len);
    return FSE_GENERAL;
  }

  if (mFh[h].Pos > C->Size) {
    ZeroMem (C->Data + C->Size, mFh[h].Pos - C->Size);
  }

  CopyMem (C->Data + mFh[h].Pos, Src, Len);

  mFh[h].Pos = End;
  if (End > C->Size) {
    C->Size = End;
  }

  FcTouch ((INT32)mFh[h].Fc);
  *Done       = Len;
  mFsWrBytes += Len;
  return 0;
}

/** glob：* 與 ?（ccci_fsd 17da0；這裡不分大小寫）。 **/
STATIC
BOOLEAN
FsMatch (
  IN CONST CHAR8  *Pat,
  IN CONST CHAR8  *S
  )
{
  while (*Pat != 0) {
    if (*Pat == '*') {
      Pat++;
      do {
        if (FsMatch (Pat, S)) {
          return TRUE;
        }
      } while (*S++ != 0);

      return FALSE;
    }

    if ((*S == 0) || ((*Pat != '?') && (*Pat != *S))) {
      return FALSE;
    }

    Pat++;
    S++;
  }

  return *S == 0;
}

/** RecursiveSearch（ccci_fsd 2a010）：Flag b2 檔案、b3 資料夾、b4 遞迴。回個數；*Clu 加上叢集數。 **/
STATIC
INT32
FsWalk (
  IN     CONST CHAR8  *Dir,
  IN     UINT32       Flag,
  IN OUT UINT32       *Clu,
  IN     UINT32       Depth
  )
{
  FS_ENT  *E;
  INT32   n;
  INT32   i;
  INT32   Cnt;
  CHAR8   Sub[FS_PATH_MAX];

  n = FsList (Dir, &E);
  if (n < 0) {
    return 0;
  }

  Cnt = 0;
  for (i = 0; i < n; i++) {
    if (E[i].Attr & FS_ATTR_DIR) {
      Cnt += (Flag >> 3) & 1;
      if (((Flag & 0x10) != 0) && (Depth < FS_DEPTH_MAX)) {
        AsciiSPrint (Sub, FS_PATH_MAX, "%a\\%a", Dir, E[i].Name);
        Cnt += FsWalk (Sub, Flag, Clu, Depth + 1);
      }
    } else if ((Flag & 4) != 0) {
      if (E[i].Size >= 1) {
        *Clu += E[i].Size / FS_CLUSTER + 1;
      }

      Cnt++;
    }
  }

  MdFree (E);
  return Cnt;
}

/** rmdir：非空 → ENOTEMPTY → -18。 **/
STATIC
INT32
FsRmDir (
  IN CONST CHAR8  *P
  )
{
  FS_ENT   *E;
  INT32    n;
  BOOLEAN  IsDir;
  UINT32   Sz;

  if (!FsStat (P, &IsDir, &Sz, NULL)) {
    return FsMissErr (P);
  }

  if (!IsDir) {
    return FSE_GENERAL;                    // ENOTDIR
  }

  n = FsList (P, &E);
  if (n >= 0) {
    MdFree (E);
  }

  if (n != 0) {
    return FSE_GENERAL;
  }

  return FcKill (P, TRUE) ? 0 : FSE_GENERAL;
}

/** RecursiveDelete（ccci_fsd 2ae00）：回刪掉的個數或錯誤碼。 **/
STATIC
INT32
FsWipe (
  IN CONST CHAR8  *Dir,
  IN UINT32       Flag,
  IN UINT32       Depth
  )
{
  FS_ENT  *E;
  INT32   n;
  INT32   i;
  INT32   Cnt;
  INT32   R;
  CHAR8   Sub[FS_PATH_MAX];

  n = FsList (Dir, &E);
  if (n < 0) {
    return 0;
  }

  Cnt = 0;
  for (i = 0; i < n; i++) {
    AsciiSPrint (Sub, FS_PATH_MAX, "%a\\%a", Dir, E[i].Name);
    R = 0;
    if (E[i].Attr & FS_ATTR_DIR) {
      if (((Flag & 0x10) != 0) && (Depth < FS_DEPTH_MAX)) {
        R = FsWipe (Sub, Flag, Depth + 1);
        if (R > 0) {
          Cnt += R;
        }
      }

      if ((R >= 0) && ((Flag & 8) != 0)) {
        R = FsRmDir (Sub);
        if (R == 0) {
          Cnt++;
        }
      }
    } else if ((Flag & 4) != 0) {
      if (FcKill (Sub, FALSE)) {
        Cnt++;
      } else {
        R = FSE_GENERAL;
      }
    }

    if (R < 0) {
      MdFree (E);
      return R;
    }
  }

  MdFree (E);
  return Cnt;
}

/** XDelete(資料夾, 旗標 4／8／0x10 的組合)。 **/
STATIC
INT32
FsXDelete (
  IN CONST CHAR8  *P,
  IN UINT32       Flag
  )
{
  BOOLEAN  IsDir;
  UINT32   Sz;
  INT32    n;
  INT32    R;

  if (((Flag & 0x1C) == 0) || ((Flag & ~0x1CU) != 0)) {
    return FSE_PARAM;
  }

  if (!FsStat (P, &IsDir, &Sz, NULL)) {
    return FsMissErr (P);
  }

  if (!IsDir) {
    return FSE_PARAM;
  }

  n = FsWipe (P, Flag, 0);
  if ((n >= 0) && (Flag >= 0x10) && ((Flag & 8) != 0)) {
    R = FsRmDir (P);
    n = (R < 0) ? R : n + 1;
  }

  return n;
}

/** Delete（unlink）：資料夾 → EISDIR → -18。 **/
STATIC
INT32
FsDelete (
  IN CONST CHAR8  *P
  )
{
  BOOLEAN  IsDir;
  UINT32   Sz;

  if (!FsStat (P, &IsDir, &Sz, NULL)) {
    return FsMissErr (P);
  }

  if (IsDir) {
    return FSE_GENERAL;
  }

  return FcKill (P, FALSE) ? 0 : FSE_GENERAL;
}

/** 把 Src 檔案內容複製成 Dst（都在 RAM）。 **/
STATIC
INT32
FsCopy (
  IN CONST CHAR8  *Src,
  IN CONST CHAR8  *Dst
  )
{
  INT32    x;
  INT32    y;
  BOOLEAN  IsDir;
  UINT32   Sz;

  x = FcGet (Src);
  if (x < 0) {
    return (x == -1) ? FsMissErr (Src) : FSE_GENERAL;
  }

  if (mFc[x].IsDir) {
    return -1;                             // 來源是資料夾：FMove「invalid length」→ -1
  }

  if (!FsParentOk (Dst)) {
    return FsMissErr (Dst);                // creat ENOENT／ENOTDIR
  }

  if (mFsTail || (FsStat (Dst, &IsDir, &Sz, NULL) && IsDir)) {
    return FSE_GENERAL;                    // creat EISDIR（mFsTail＝目的路徑，最後才解析的那個）
  }

  y = FcCreate (Dst);
  if ((y < 0) || !FcGrow (&mFc[y], mFc[x].Size)) {
    return -1;
  }

  if (mFc[x].Size != 0) {
    CopyMem (mFc[y].Data, mFc[x].Data, mFc[x].Size);
  }

  mFc[y].Size = mFc[x].Size;
  return 0;
}

/** Move 的旗標：要有 COPY 或 KILL，而且不能有別的位元。 **/
STATIC
BOOLEAN
FsMoveFlagOk (
  IN UINT32  Flag
  )
{
  return ((Flag & (FS_MOVE_COPY | FS_MOVE_KILL)) != 0) &&
         ((Flag & ~(UINT32)(FS_MOVE_COPY | FS_MOVE_KILL | FS_MOVE_OVERWRITE)) == 0);
}

/**
  Move(src, dst, flag)（ccci_fsd 23330）：COPY 1、KILL 2、OVERWRITE 0x10000。
  真機的 KILL 只印訊息、不刪來源；只有 KILL 時回 -18。MD 在 HS2 前用 OVERWRITE|COPY 11 次（protect_f ↔ protect_s 備份）。
**/
STATIC
INT32
FsMove (
  IN CONST CHAR8  *Src,
  IN CONST CHAR8  *Dst,
  IN UINT32       Flag
  )
{
  INT32    R;
  BOOLEAN  IsDir;
  UINT32   Sz;

  if (AsciiStriCmp (Src, Dst) == 0) {
    return FSE_PARAM;
  }

  if (!FsMoveFlagOk (Flag)) {
    return FSE_PARAM;
  }

  R = FSE_GENERAL;
  if (((Flag & FS_MOVE_OVERWRITE) != 0) && FsStat (Dst, &IsDir, &Sz, NULL)) {
    R = IsDir ? FsXDelete (Dst, 0x1C) : FsDelete (Dst);
    if (R < 0) {
      return R;
    }
  }

  return ((Flag & FS_MOVE_COPY) != 0) ? FsCopy (Src, Dst) : R;
}

/** Rename(old, new)：只支援檔案（資料夾記錄後回 -18）。 **/
STATIC
INT32
FsRename (
  IN CONST CHAR8  *Old,
  IN CONST CHAR8  *New
  )
{
  BOOLEAN  IsDir;
  UINT32   Sz;
  INT32    x;
  INT32    y;
  UINT32   h;

  if (!FsStat (Old, &IsDir, &Sz, NULL)) {
    x = FsMissErr (Old);
    return ((x == FSE_NOT_FOUND) && !FsParentOk (New)) ? FsMissErr (New) : x;
  }

  if (IsDir) {
    Log (C_RED, "  FS rename of a directory not supported");
    return FSE_GENERAL;
  }

  if (AsciiStriCmp (Old, New) == 0) {
    return 0;
  }

  if (!FsParentOk (New)) {
    return FsMissErr (New);
  }

  if (mFsTail) {
    return FSE_GENERAL;                    // ENOTDIR
  }

  if (FsStat (New, &IsDir, &Sz, NULL)) {
    if (IsDir || !FcKill (New, FALSE)) {   // 目的檔被換掉：還開著它的 handle 繼續看舊內容
      return FSE_GENERAL;
    }
  }

  x = FcGet (Old);
  y = (x < 0) ? -1 : FcCreate (New);
  if (y < 0) {
    return FSE_GENERAL;
  }

  if (mFc[y].Data != NULL) {
    MdFree (mFc[y].Data);
  }

  mFc[y].Data = mFc[x].Data;               // 內容與開著的 handle 一起搬過去（同一個 inode）
  mFc[y].Size = mFc[x].Size;
  mFc[y].Cap  = mFc[x].Cap;
  mFc[x].Data = NULL;
  mFc[x].Size = 0;
  mFc[x].Cap  = 0;
  for (h = 1; h <= FS_HANDLES; h++) {
    if ((mFh[h].Kind == 1) && (mFh[h].Fc == x)) {
      mFh[h].Fc = (UINT16)y;
    }
  }

  return FcKill (Old, FALSE) ? 0 : FSE_GENERAL;
}

// ---- 回覆組裝 ----
STATIC
VOID
RspBegin (
  IN UINT32  Op
  )
{
  ZeroMem (mFsRsp, 0x18);
  WriteUnaligned32 ((UINT32 *)(mFsRsp + 0x10), Op | RPC_RESP_ID);
  mFsRspLen = 0x18;
  mFsRspNp  = 0;
}

STATIC
VOID
RspAdd (
  IN CONST VOID  *D,
  IN UINT32      L
  )
{
  if ((L > FS_BUF_MAX) || (mFsRspLen + 4 + ((L + 3) & ~3U) > FS_BUF_MAX)) {
    Log (C_RED, "  FS reply buffer full (len %x add %x)", mFsRspLen, L);
    return;
  }

  WriteUnaligned32 ((UINT32 *)(mFsRsp + mFsRspLen), L);
  if ((L != 0) && (D != NULL)) {
    CopyMem (mFsRsp + mFsRspLen + 4, D, L);
  }

  if ((L & 3) != 0) {
    ZeroMem (mFsRsp + mFsRspLen + 4 + L, 4 - (L & 3));
  }

  mFsRspLen += 4 + ((L + 3) & ~3U);
  mFsRspNp++;
}

STATIC
VOID
RspAddU32 (
  IN UINT32  V
  )
{
  RspAdd (&V, 4);
}

/** 資料已經放在下一個參數的位置（mFsRspLen＋4），只補長度與補齊。 **/
STATIC
VOID
RspAddInPlace (
  IN UINT32  L
  )
{
  WriteUnaligned32 ((UINT32 *)(mFsRsp + mFsRspLen), L);
  if ((L & 3) != 0) {
    ZeroMem (mFsRsp + mFsRspLen + 4 + L, 4 - (L & 3));
  }

  mFsRspLen += 4 + ((L + 3) & ~3U);
  mFsRspNp++;
}

/** 送出回覆（必要時分段：每段 [hdr][op][≤0xD80 B]）。 **/
STATIC
BOOLEAN
RspSend (
  IN CONST SMEM_REG  *Ccism,
  IN UINT32          Q
  )
{
  UINT32  D0;
  UINT32  Res;
  UINT32  Body;
  UINT32  Off;
  UINT32  Chunk;
  UINT32  Frag32[(16 + 4 + FS_FRAG_DATA + 8) / 4];    // RingWrite 以 32 位元讀 → 要 4 對齊
  UINT8   *Frag;
  BOOLEAN Ok;

  Frag = (UINT8 *)Frag32;
  WriteUnaligned32 ((UINT32 *)(mFsRsp + 0x14), mFsRspNp);
  D0   = ReadUnaligned32 ((UINT32 *)mFsReq) & 0x3FFFFFFFU;
  Res  = ReadUnaligned32 ((UINT32 *)(mFsReq + 12));
  Body = mFsRspLen - 0x14;                 // op 之後的位元組
  if (Body <= FS_FRAG_DATA) {
    WriteUnaligned32 ((UINT32 *)mFsRsp, D0);
    WriteUnaligned32 ((UINT32 *)(mFsRsp + 4), mFsRspLen);
    WriteUnaligned32 ((UINT32 *)(mFsRsp + 8), CH_FS_TX | ((UINT32)(mFsTxSeq & 0x7FFF) << 16) | (mHs2 ? 0 : BIT31));
    WriteUnaligned32 ((UINT32 *)(mFsRsp + 12), Res);
    mFsTxSeq++;
    return RingSend (Ccism, Q, mFsRsp, mFsRspLen);
  }

  Ok = TRUE;
  for (Off = 0; (Off < Body) && Ok; Off += Chunk) {
    Chunk = Body - Off;
    if (Chunk > FS_FRAG_DATA) {
      Chunk = FS_FRAG_DATA;
    }

    WriteUnaligned32 ((UINT32 *)Frag, D0 | ((Off + Chunk < Body) ? BIT31 : 0));
    WriteUnaligned32 ((UINT32 *)(Frag + 4), Chunk + 0x14);
    WriteUnaligned32 ((UINT32 *)(Frag + 8), CH_FS_TX | ((UINT32)(mFsTxSeq & 0x7FFF) << 16) | (mHs2 ? 0 : BIT31));
    WriteUnaligned32 ((UINT32 *)(Frag + 12), Res);
    CopyMem (Frag + 16, mFsRsp + 0x10, 4);
    CopyMem (Frag + 20, mFsRsp + 0x14 + Off, Chunk);
    ZeroMem (Frag + 20 + Chunk, 8);
    mFsTxSeq++;
    Ok = RingSend (Ccism, Q, Frag, Chunk + 0x14);
  }

  return Ok;
}

/** 秒數（相對 FS_TIME_BASE＝2025-01-01 00:00）→ ccci_fsd EntryLinuxToDos 的 32 位元 DOS 時間（秒不除 2、月從 0 起）。 **/
STATIC
UINT32
FsDosTime (
  IN UINT32  Sec
  )
{
  return (45U << 25) | (0U << 21) | (1U << 16) | (((Sec / 3600) % 24) << 11) | (((Sec / 60) % 60) << 5) | ((Sec % 60) & 0x1F);
}

/** DOS 目錄項（FS_DOSDirEntry 0x34 B；ccci_fsd 只填屬性、NTReserved、時間、大小，檔名欄全 0）。 **/
STATIC
VOID
FsDirEnt (
  OUT UINT8         *De,
  IN  CONST FS_ENT  *E,
  IN  UINT32        MaxLen,
  OUT UINT8         *NameW,
  OUT UINT32        *NameBytes
  )
{
  UINT32  L;
  UINT32  n;
  UINT32  i;

  ZeroMem (De, 0x34);
  De[0x0B] = E->Attr;
  WriteUnaligned32 ((UINT32 *)(De + 0x0E), FsDosTime (0));
  WriteUnaligned32 ((UINT32 *)(De + 0x16), FsDosTime (0));
  WriteUnaligned32 ((UINT32 *)(De + 0x1C), E->Size);
  L         = (UINT32)AsciiStrLen (E->Name);
  De[0x0C]  = (L < MaxLen) ? 1 : 0;
  n         = (MaxLen == 0) ? 0 : ((L < MaxLen) ? L : MaxLen - 1);
  for (i = 0; i < n; i++) {
    NameW[2 * i]     = (UINT8)E->Name[i];
    NameW[2 * i + 1] = 0;
  }

  NameW[2 * n]     = 0;
  NameW[2 * n + 1] = 0;
  *NameBytes       = (n == 0) ? 0 : (n * 2 + 2);
}

/** FindFirst／FindNext 共用：從 EntIdx 找下一個符合的，組回覆（ret、目錄項、檔名）。 **/
STATIC
INT32
FsFindNext (
  IN INT32   h,
  IN UINT32  MaxLen,
  IN INT32   RetOk
  )
{
  FS_HND  *F;
  UINT8   De[0x34];
  UINT8   NameW[2 * FS_NAME_MAX + 4];
  CHAR8   Full[FS_PATH_MAX];
  UINT32  Nb;
  INT32   x;
  FS_ENT  *E;

  F = &mFh[h];
  while (F->EntIdx < F->EntCnt) {
    E = &F->Ents[F->EntIdx++];
    AsciiSPrint (Full, sizeof (Full), "%a\\%a", F->Dir, E->Name);
    x = FcFind (Full);
    if (x >= 0) {                          // 列舉途中被刪掉／改過：以現在的狀態為準（ccci_fsd 是每一筆當下才 stat）
      if (mFc[x].Deleted) {
        continue;
      }

      E->Attr = mFc[x].IsDir ? FS_ATTR_DIR : 0;
      E->Size = mFc[x].IsDir ? FS_CLUSTER : mFc[x].Size;
    }

    if (((F->Attr & ~E->Attr) == 0) && ((E->Attr & F->Mask) == 0) && FsMatch (F->Pat, E->Name)) {
      FsDirEnt (De, E, MaxLen, NameW, &Nb);
      RspAddU32 ((UINT32)RetOk);
      RspAdd (De, 0x34);
      RspAdd (NameW, Nb);
      return RetOk;
    }
  }

  return FSE_NO_MORE;
}

/** FindFirst／FindNext 失敗時的三個參數。 **/
STATIC
VOID
FsFindFail (
  IN INT32  R
  )
{
  UINT8  De[0x34];

  ZeroMem (De, sizeof (De));
  RspAddU32 ((UINT32)R);
  RspAdd (De, 0x34);
  RspAdd (NULL, 0);
}

STATIC
INT32
FsFindFirst (
  IN CONST CHAR8  *Fat,
  IN UINT8        Attr,
  IN UINT8        Mask,
  IN UINT32       MaxLen
  )
{
  CHAR8   Dir[FS_PATH_MAX];
  UINTN   L;
  FS_ENT  *Ents;
  INT32   nE;
  INT32   h;
  INT32   R;

  AsciiStrCpyS (Dir, FS_PATH_MAX, Fat);
  L = AsciiStrLen (Dir);
  while ((L > 0) && (Dir[L - 1] != '\\')) {
    L--;
  }

  if (L < FS_PREFIX_LEN + 1) {
    return FSE_PATH_NF;
  }

  Dir[L - 1] = 0;
  nE         = FsList (Dir, &Ents);
  if (nE < 0) {
    return nE;
  }

  h = FsAllocH ();
  if (h < 0) {
    MdFree (Ents);
    return h;
  }

  mFh[h].Kind   = 2;
  mFh[h].Ents   = Ents;
  mFh[h].EntCnt = (UINT32)nE;
  mFh[h].Attr   = Attr;
  mFh[h].Mask   = Mask;
  AsciiStrCpyS (mFh[h].Dir, FS_PATH_MAX, Dir);
  AsciiStrnCpyS (mFh[h].Pat, FS_NAME_MAX, Fat + L, FS_NAME_MAX - 1);
  R = FsFindNext (h, MaxLen, h);
  if (R < 0) {
    FsFreeH ((UINT32)h);
  }

  return R;
}

/**
  FS_CMPT 讀取：0x1022（一定要開檔與關檔）與 0x1026 EX（可用已開的 handle、可不關）。
  輸入結構 S：[0] opid_map（b0 open b1 size b2 seek b3 read b4 close）、[3] 開檔旗標、[5] 位移、[6] whence、
  [8] 讀取長度、[10] handle（EX）。回覆：{done, err}、size、count、資料、（EX）handle。
  資料直接讀進回覆緩衝 +0x38。
**/
STATIC
INT32
FsCmptRead (
  IN  BOOLEAN       Ex,
  IN  CONST CHAR8   *Fat,
  IN  INT32         PathR,
  IN  CONST UINT32  *S,
  OUT UINT32        *Count
  )
{
  UINT32   De[2];
  UINT32   Size;
  UINT32   Want;
  UINT32   i;
  INT32    h;
  INT32    Hout;
  INT32    r;
  INT32    R;
  BOOLEAN  Stale;

  Stale = FALSE;
  De[0]  = 0;
  De[1]  = 0;
  Size   = S[4];
  *Count = 0;
  Hout   = -1;
  R      = 0;
  r      = 0;
  if ((S[0] & 1) != 0) {
    h = (PathR == 0) ? FsOpen (Fat, S[3]) : PathR;
    if (h < 0) {
      r = h;
      R = -1;
    } else {
      De[0] = 1;
    }
  } else if (Ex) {
    h = (INT32)S[10];
    if (h < 0) {
      R     = -1;                          // unexpected file_handle：done／err／handle 都沒寫，留上一次的值
      Hout  = mFsCrH;
      Stale = TRUE;
    }
  } else {
    h = -1;
    r = FSE_GENERAL;                       // cmpt_Read, miss read flag：{0, -18}
    R = -7;
  }

  if (R == 0) {
    do {
      if ((S[0] & 2) != 0) {
        r = FsSize (h, &Size);
        if (r < 0) {
          R = -2;
          break;
        }

        De[0] |= 2;
      }

      if ((S[0] & 4) != 0) {
        r = FsSeek (h, (INT32)S[5], S[6]);
        if (r < 0) {
          R = -3;
          break;
        }

        De[0] |= 4;
      }

      if ((S[0] & 8) != 0) {
        Want = S[8];
        if (Want > FS_BUF_MAX - 0x38 - 16) {
          Want = FS_BUF_MAX - 0x38 - 16;
        }

        r = FsRead (h, mFsRsp + 0x38, Want, Count);
        if (r < 0) {
          R = -4;
          break;
        }

        De[0] |= 8;
      }

      if ((S[0] & 0x10) != 0) {
        r = FsClose (h);
        if (r < 0) {
          R = -5;
          break;
        }

        De[0] |= 0x10;
      } else if (!Ex) {
        (VOID)FsClose (h);                 // cmpt_Read, miss close flag：done／err 沒寫，留上一次的值
        R     = -6;
        Stale = TRUE;
      }
    } while (FALSE);

    if (R == 0) {
      Hout = h;
    } else {
      (VOID)FsClose (h);
    }
  }

  De[1] = (R == 0) ? 0 : (UINT32)r;
  i     = Ex ? 1 : 0;
  if (Stale) {
    De[0] = mFsCrDe[i][0];
    De[1] = mFsCrDe[i][1];
  }

  mFsCrDe[i][0] = De[0];
  mFsCrDe[i][1] = De[1];
  RspAdd (De, 8);
  RspAddU32 (Size);
  RspAddU32 (*Count);
  RspAddInPlace (*Count);                  // +0x34 長度、+0x38 資料
  if (Ex) {
    mFsCrH = Hout;
    RspAddU32 ((UINT32)Hout);
  }

  return R;
}

/**
  FS_CMPT 寫入 0x1024：S [0] opid_map（b0 open b2 seek b4 close b5 write）、[3] 開檔旗標、[4] 位移、[5] whence、
  [7] 寫入長度、[8] 已開的 handle（負＝要開檔）。回覆：{done, err}、handle、實際寫入長度。只寫 RAM。
**/
STATIC
INT32
FsCmptWrite (
  IN  CONST CHAR8   *Fat,
  IN  INT32         PathR,
  IN  CONST UINT32  *S,
  IN  CONST UINT8   *Data,
  IN  UINT32        DataLen,
  OUT INT32         *Hused,
  OUT UINT32        *Written
  )
{
  UINT32  De[2];
  INT32   h;
  INT32   r;
  INT32   R;

  De[0]    = 0;
  De[1]    = 0;
  *Written = 0;
  R        = 0;
  r        = 0;
  h        = (INT32)S[8];
  if (h < 0) {
    if ((S[0] & 1) == 0) {
      r = FSE_PARAM;                       // no FS_CMPT_OPEN, no file_handle：{0, -2}
      R = -2;
    } else {
      h = (PathR == 0) ? FsOpen (Fat, S[3]) : PathR;
      if (h < 0) {
        r = h;
        R = -1;
      } else {
        De[0] = 1;
      }
    }
  }

  *Hused = h;
  if (R == 0) {
    mFsCwH = h;                            // 沒開成檔時回覆的 handle 欄是上一次的值（ccci_fsd 的區域結構沒有重設）
    do {
      if ((S[0] & 4) != 0) {
        r = FsSeek (h, (INT32)S[4], S[5]);
        if (r < 0) {
          R = -3;
          break;
        }

        De[0] |= 4;
      }

      if ((S[0] & 0x20) != 0) {
        if (S[7] > DataLen) {
          Log (C_RED, "  FS CMPTW len %x > data %x", S[7], DataLen);
          r = FSE_PARAM;
        } else {
          r = FsWrite (h, Data, S[7], Written);
        }

        if (r < 0) {
          R = -4;
          break;
        }

        De[0] |= 0x20;
      }

      if ((S[0] & 0x10) != 0) {
        r = FsClose (h);
        if (r < 0) {
          R = -5;
          break;
        }

        De[0] |= 0x10;
      }
    } while (FALSE);

    if ((R == -3) || (R == -4)) {
      (VOID)FsClose (h);
    }
  }

  De[1] = (R == 0) ? 0 : (UINT32)r;
  RspAdd (De, 8);
  RspAddU32 ((UINT32)mFsCwH);
  RspAddU32 (*Written);
  return R;
}

/** 記一筆最近的 op。 **/
STATIC
VOID
FsTrace (
  IN UINT32       Op,
  IN UINT32       Slot,
  IN INT32        R,
  IN UINT32       Arg,
  IN CONST CHAR8  *Nm
  )
{
  FS_TRACE  *T;
  UINTN     L;

  T       = &mFsTr[mFsTrCnt % FS_TRACE_MAX];
  T->Tms  = mFsNow;
  T->Op   = (UINT16)Op;
  T->Slot = (UINT8)Slot;
  T->R    = R;
  T->Arg  = Arg;
  L       = AsciiStrLen (Nm);
  if (L >= sizeof (T->Nm)) {
    Nm += L - (sizeof (T->Nm) - 1);        // 留尾端（檔名）
  }

  AsciiStrCpyS (T->Nm, sizeof (T->Nm), Nm);
  mFsTrCnt++;
}

/** 處理一個完整（重組後）的 FS 請求，並送回覆。 **/
STATIC
VOID
FsServe (
  IN CONST SMEM_REG  *Ccism,
  IN UINT32          Q,
  IN UINT32          Tms
  )
{
  UINT32       Op;
  UINT32       Np;
  UINT32       Pl[6];
  CONST UINT8  *Pp[6];
  UINT32       U[6];              // 每個參數的第一個 u32（不足 4 B 補 0）
  UINT32       Pos;
  UINT32       p;
  INT32        R;
  UINT32       V;
  UINT32       Cnt;
  CHAR8        Fat[FS_PATH_MAX];
  CHAR8        Md[FS_PATH_MAX];
  CHAR8        Fat2[FS_PATH_MAX];
  CHAR8        Md2[FS_PATH_MAX];
  INT32        h;
  UINT8        Dk[0x54];
  UINT32       Hint[2];
  UINT32       S[14];             // CMPT 系列結構（最多 0x38 B）
  UINT64       Tm[3];
  BOOLEAN      Loud;
  BOOLEAN      IsDir;
  BOOLEAN      Unk;
  UINT32       Sz;
  UINT32       Slot;
  UINT32       Arg;
  CONST CHAR8  *Nm;
  CHAR8        Hn[FS_PATH_MAX];

  mFsNow = Tms;
  Op     = ReadUnaligned32 ((UINT32 *)(mFsReq + 0x10));
  Np     = ReadUnaligned32 ((UINT32 *)(mFsReq + 0x14));
  Slot   = ReadUnaligned32 ((UINT32 *)(mFsReq + 12));
  mFsOps++;
  if ((Op >= 0x1001) && (Op <= 0x1026)) {
    mFsOpCnt[Op - 0x1001]++;
  }

  Pos = 0x18;
  for (p = 0; (p < Np) && (p < 6); p++) {
    if (Pos + 4 > mFsReqLen) {
      break;
    }

    Pl[p] = ReadUnaligned32 ((UINT32 *)(mFsReq + Pos));
    Pp[p] = mFsReq + Pos + 4;
    if ((Pl[p] == 0) || (Pl[p] > mFsReqLen) || (Pos + 4 + Pl[p] > mFsReqLen)) {
      break;                               // 長度 0 也算錯：ccci_fsd GetPackInfo「length is eaqul to 0」→ 整個請求回 -2
    }

    U[p] = 0;
    CopyMem (&U[p], Pp[p], (Pl[p] < 4) ? Pl[p] : 4);
    Pos += 4 + ((Pl[p] + 3) & ~3U);
  }

  RspBegin (Op);
  if ((Np > 6) || (p != Np) || (Pos > 0x14 + FS_BODY_MAX)) {
    Log (C_RED, "  FS t+%u op %x bad params (np %u parsed %u len %x)", Tms, Op, Np, p, mFsReqLen);
    RspAddU32 ((UINT32)FSE_PARAM);
    if (!RspSend (Ccism, Q)) {
      Log (C_RED, "  FS op %x reply send failed", Op);
    }

    FsTrace (Op, Slot, FSE_PARAM, Np, "bad params");
    mFsErrs++;
    return;
  }

  Loud   = (mFsLogged < FS_LOG_LIMIT);
  Unk    = FALSE;
  Md[0]  = 0;
  Hn[0]  = 0;
  Nm     = Md;
  R      = 0;
  Arg    = 0;
  Cnt    = 0;
  switch (Op) {
    case 0x1001:          // Open(path, flag)
    case 0x1011:          // OpenHint(path, flag, hint[8])
      if ((Np < 2) || ((Op == 0x1011) && (Np < 3))) {
        R = FSE_PARAM;
      } else {
        Arg = U[1];
        R   = FsPath (Pp[0], Pl[0], Fat, Md);
        if (R == 0) {
          R = FsOpen (Fat, U[1]);
        }
      }

      RspAddU32 ((UINT32)R);
      if (Op == 0x1011) {
        ZeroMem (Hint, sizeof (Hint));
        if (Np >= 3) {
          CopyMem (Hint, Pp[2], (Pl[2] < 8) ? Pl[2] : 8);
        }

        RspAdd (Hint, 8);
      }

      if (Loud || (R < 0)) {
        Log (
          (R >= 0) ? C_WHITE : C_YELLOW,
          "  FS %a -> %d f%x%a %a",
          (Op == 0x1001) ? "O" : "OH",
          R,
          Arg,
          (R > 0) ? (mFc[mFh[R].Fc].IsDir ? " (dir)" : (mFc[mFh[R].Fc].OnDisk ? "" : " (RAM)")) : "",
          Md
          );
        mFsLogged++;
      }

      break;

    case 0x1002:          // Seek(h, offset, whence)
      R = FSE_PARAM;
      if (Np >= 3) {
        AsciiStrCpyS (Hn, sizeof (Hn), FsHName ((INT32)U[0]));
        Nm  = Hn;
        Arg = U[1];
        R   = FsSeek ((INT32)U[0], (INT32)U[1], U[2]);
      }

      RspAddU32 ((UINT32)R);
      break;

    case 0x1003:          // Read(h, len) → ret, count, data（資料直接讀進回覆緩衝 +0x2C）
      R = FSE_PARAM;
      if (Np >= 2) {
        AsciiStrCpyS (Hn, sizeof (Hn), FsHName ((INT32)U[0]));
        Nm = Hn;
        V  = U[1];
        if (V > FS_BUF_MAX - 0x2C - 8) {
          V = FS_BUF_MAX - 0x2C - 8;
        }

        R   = FsRead ((INT32)U[0], mFsRsp + 0x2C, V, &Cnt);
        Arg = Cnt;
      }

      RspAddU32 ((UINT32)R);
      RspAddU32 (Cnt);
      RspAddInPlace (Cnt);
      break;

    case 0x1004:          // Write(h, data, len) → ret, written（只寫 RAM）
      R = FSE_PARAM;
      if ((Np >= 3) && (U[2] <= Pl[1])) {
        AsciiStrCpyS (Hn, sizeof (Hn), FsHName ((INT32)U[0]));
        Nm  = Hn;
        Arg = U[2];
        R   = FsWrite ((INT32)U[0], Pp[1], U[2], &Cnt);
      }

      RspAddU32 ((UINT32)R);
      RspAddU32 (Cnt);
      if (Loud || (R < 0)) {
        Log ((R == 0) ? C_WHITE : C_YELLOW, "  FS W -> %d h%d %u B (RAM only) %a", R, (INT32)U[0], Arg, Nm);
        mFsLogged++;
      }

      break;

    case 0x1005:          // Close(h)
    case 0x1014:          // FindClose(h)
      R = FSE_PARAM;
      if (Np >= 1) {
        AsciiStrCpyS (Hn, sizeof (Hn), FsHName ((INT32)U[0]));
        Nm = Hn;
        R  = FsClose ((INT32)U[0]);
      }

      RspAddU32 ((UINT32)R);
      break;

    case 0x1006:          // CloseAll
    case 0x1017:          // Shutdown（ccci_fsd 回 0 個參數）
      for (h = 1; h <= FS_HANDLES; h++) {
        if (mFh[h].Kind != 0) {
          FsFreeH ((UINT32)h);
        }
      }

      if (Op == 0x1006) {
        RspAddU32 (0);
      }

      Log (C_WHITE, "  FS %a", (Op == 0x1006) ? "CloseAll" : "Shutdown");
      break;

    case 0x1007:          // CreateDir(path)：已存在 → EEXIST → -18（RAM）
      R = (Np >= 1) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      if (R == 0) {
        if (FsStat (Fat, &IsDir, &Sz, NULL)) {
          R = FSE_GENERAL;
        } else if (!FsParentOk (Fat)) {
          R = FsMissErr (Fat);
        } else {
          h = FcCreate (Fat);
          if (h < 0) {
            R = FSE_GENERAL;
          } else {
            mFc[h].IsDir = 1;
          }
        }
      }

      RspAddU32 ((UINT32)R);
      Log ((R == 0) ? C_WHITE : C_YELLOW, "  FS MkDir -> %d (RAM; -18 = already there) %a", R, Md);
      break;

    case 0x1008:          // RemoveDir(path)（RAM）
    case 0x100F:          // Delete(path)（RAM）
      R = (Np >= 1) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      if (R == 0) {
        R = (Op == 0x1008) ? FsRmDir (Fat) : FsDelete (Fat);
      }

      RspAddU32 ((UINT32)R);
      Log ((R == 0) ? C_WHITE : C_YELLOW, "  FS %a -> %d (RAM only) %a", (Op == 0x100F) ? "Del" : "RmDir", R, Md);
      break;

    case 0x1009:          // GetFileSize(h) → ret, size
      R = FSE_PARAM;
      if (Np >= 1) {
        AsciiStrCpyS (Hn, sizeof (Hn), FsHName ((INT32)U[0]));
        Nm = Hn;
        R  = FsSize ((INT32)U[0], &Cnt);
      }

      Arg = Cnt;
      RspAddU32 ((UINT32)R);
      RspAddU32 (Cnt);
      break;

    case 0x100A:          // GetFolderSize(path, flag)：flag 2＝叢集數，其他＝位元組
    case 0x100D:          // Count(path, flag)
      R = (Np >= 2) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      if (R == 0) {
        Arg = U[1];
        if ((Op == 0x100A) && !FsDriveOk (Fat)) {
          R = FSE_GENERAL;                 // 先問叢集大小：磁碟代號不存在就失敗
        } else if (!FsStat (Fat, &IsDir, &Sz, NULL)) {
          R = FsMissErr (Fat);
        } else if (!IsDir) {
          R = FSE_PARAM;
        } else {
          V = 0;
          R = FsWalk (Fat, (Op == 0x100A) ? 0x1C : U[1], &V, 0);
          if (Op == 0x100A) {
            R = (INT32)((U[1] == 2) ? V : V * FS_CLUSTER);
          }
        }
      }

      RspAddU32 ((UINT32)R);
      Log ((R >= 0) ? C_WHITE : C_YELLOW, "  FS %a -> %d f%x %a", (Op == 0x100A) ? "FolderSize" : "Count", R, Arg, Md);
      break;

    case 0x100B:          // Rename(old, new)（RAM）
    case 0x100C:          // Move(src, dst, flag)（RAM）
      R = (Np >= ((Op == 0x100C) ? 3U : 2U)) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      Md2[0] = 0;
      if ((Op == 0x100C) && (Np >= 3) && (R != FSE_PATH_NF) && !FsMoveFlagOk (U[2])) {
        R = FSE_PARAM;                     // 順序同 ccci_fsd：磁碟代號 → 旗標 → 路徑
      }

      if (R == 0) {
        R = FsPath (Pp[1], Pl[1], Fat2, Md2);
      }

      if (R == 0) {
        Arg = (Op == 0x100C) ? U[2] : 0;
        R   = (Op == 0x100C) ? FsMove (Fat, Fat2, U[2]) : FsRename (Fat, Fat2);
      }

      RspAddU32 ((UINT32)R);
      Log (
        (R >= 0) ? C_WHITE : C_YELLOW,
        "  FS %a -> %d f%x (RAM only) %a => %a",
        (Op == 0x100C) ? "Move" : "Ren",
        R,
        Arg,
        Md,
        Md2
        );
      break;

    case 0x100E:          // GetDiskInfo → ret, FS_DiskInfo 0x54
      ZeroMem (Dk, sizeof (Dk));
      WriteUnaligned32 ((UINT32 *)(Dk + 0x30), 0x200);
      WriteUnaligned32 ((UINT32 *)(Dk + 0x34), 8);
      WriteUnaligned32 ((UINT32 *)(Dk + 0x38), 0x4000);
      WriteUnaligned32 ((UINT32 *)(Dk + 0x40), 0x200);
      RspAddU32 (0);
      RspAdd (Dk, 0x54);
      Log (C_WHITE, "  FS GetDiskInfo -> 0");
      break;

    case 0x1010:          // GetAttributes(path) → 屬性或錯誤碼
      R = (Np >= 1) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      if (R == 0) {
        R = FsStat (Fat, &IsDir, &Sz, NULL) ? (IsDir ? FS_ATTR_DIR : 0) : FsMissErr (Fat);
      }

      RspAddU32 ((UINT32)R);
      if (Loud || (R < 0)) {
        Log ((R >= 0) ? C_WHITE : C_YELLOW, "  FS Attr -> %d %a", R, Md);
        mFsLogged++;
      }

      break;

    case 0x1012:          // FindFirst(pattern, attr u8, mask u8, maxlen) → handle, entry, name
      R = (Np >= 4) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      for (h = 0; (R == 0) && ((UINT32)h * 2 + 3 < Pl[0]) && ((Pp[0][h * 2 + 2] | Pp[0][h * 2 + 3]) != 0); h++) {
      }                                    // h＝最後一個字的索引

      if ((R == 0) && (Pp[0][h * 2] == '\\')) {
        // 路徑以反斜線結尾＝樣式是空字串：資料夾在就是「沒有更多檔案」
        if (!FsStat (Fat, &IsDir, &Sz, NULL)) {
          R = FsMissErr (Fat);
        } else {
          R = IsDir ? FSE_NO_MORE : FSE_GENERAL;
        }
      } else if (R == 0) {
        R = FsFindFirst (Fat, (UINT8)U[1], (UINT8)U[2], U[3]);
      }

      if (R < 0) {
        FsFindFail (R);
      }

      Log ((R > 0) ? C_WHITE : C_YELLOW, "  FS FindFirst -> %d a%x m%x %a", R, (Np >= 4) ? U[1] : 0, (Np >= 4) ? U[2] : 0, Md);
      break;

    case 0x1013:          // FindNext(h, maxlen)
      R = ((Np >= 2) && FsHOk ((INT32)U[0], 2)) ? FsFindNext ((INT32)U[0], U[1], 0) : FSE_BAD_HANDLE;
      if (R < 0) {
        FsFindFail (R);
      }

      break;

    case 0x1015:          // LockFAT → 0
    case 0x1019:          // ClearDiskFlag → 0
    case 0x101C:          // SetDiskFlag → 0
      RspAddU32 (0);
      Log (C_WHITE, "  FS op %x -> 0", Op);
      break;

    case 0x1016:          // UnlockAll → 1（照 ccci_fsd）
      RspAddU32 (1);
      Log (C_WHITE, "  FS UnlockAll -> 1");
      break;

    case 0x1018:          // XDelete(path, flag)（RAM）→ 刪掉的個數
      R = (Np >= 2) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      if (R == 0) {
        Arg = U[1];
        R   = FsXDelete (Fat, U[1]);
      }

      RspAddU32 ((UINT32)R);
      Log ((R >= 0) ? C_WHITE : C_YELLOW, "  FS XDel -> %d f%x (RAM only) %a", R, Arg, Md);
      break;

    case 0x101A:          // GetDrive(type, serial, altmask)：type 4 → 'Z'
      R = ((Np >= 3) && (U[0] == 4) && ((U[1] == 1) || (U[1] == 2)) && ((U[2] == 1) || (U[2] == 2) || ((U[2] & 3) == 0))) ? 'Z' : FSE_PARAM;
      RspAddU32 ((UINT32)R);
      Log (C_WHITE, "  FS GetDrive %x %x -> %d", (Np >= 1) ? U[0] : 0, (Np >= 2) ? U[1] : 0, R);
      break;

    case 0x101B:          // GetClusterSize(磁碟代號)
      R = FSE_DRIVE;
      for (p = 0; (Np >= 1) && (p < ARRAY_SIZE (mFsDrv)); p++) {
        if ((UINT32)(UINT8)mFsDrv[p].Drv == U[0]) {
          AsciiSPrint (Fat, sizeof (Fat), "%a\\%a", FS_ROOT_A, mFsDrv[p].Dir);
          R = FsDriveOk (Fat) ? FS_CLUSTER : FSE_GENERAL;
        }
      }

      RspAddU32 ((UINT32)R);
      Log (C_WHITE, "  FS GetClusterSize %x -> %d", (Np >= 1) ? U[0] : 0, R);
      break;

    case 0x101D:          // OTPWrite／OTPRead／OTPQueryLength／OTPLock：這裡沒有 OTP → 開不了裝置 -12
    case 0x101E:
    case 0x101F:
    case 0x1020:
      R = FSE_OTP;
      RspAddU32 ((UINT32)R);
      if (Op == 0x101E) {
        V = (Np >= 3) ? U[2] : 0;
        V = (V > 0x1000) ? 0x1000 : V;
        ZeroMem (mFsRsp + mFsRspLen + 4, (V + 3) & ~3U);
        RspAddInPlace (V);
      } else if (Op == 0x101F) {
        RspAddU32 (0);
      }

      Unk = TRUE;
      Log (C_RED, "  FS OTP op %x -> -12 (no OTP here)", Op);
      break;

    case 0x1021:          // Restore(path,…)：ccci_fsd 從 BIN region 還原到 nvdata——這裡什麼都不寫；檔案在就回 0
      R = (Np >= 1) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      if (R == 0) {
        R = FsStat (Fat, &IsDir, &Sz, NULL) ? 0 : FSE_GENERAL;
      }

      RspAddU32 ((UINT32)R);
      Log ((R == 0) ? C_WHITE : C_YELLOW, "  FS Restore -> %d (%a, nothing written) %a", R, (R == 0) ? "file present" : "no file", Md);
      break;

    case 0x1022:          // CMPT_Read(path, struct)
    case 0x1026:          // CMPT_Read_EX(path, struct)
      V = (Op == 0x1026) ? 0x2C : 0x24;
      if ((Np < 2) || (Pl[1] < V)) {
        R = FSE_PARAM;
        RspAddU32 ((UINT32)R);
        Log (C_RED, "  FS CR%a bad struct (np %u len %x)", (Op == 0x1026) ? "X" : "", Np, (Np >= 2) ? Pl[1] : 0);
        break;
      }

      ZeroMem (S, sizeof (S));
      CopyMem (S, Pp[1], (Pl[1] < sizeof (S)) ? Pl[1] : sizeof (S));
      h = FsPath (Pp[0], Pl[0], Fat, Md);
      if ((S[0] & 1) == 0) {
        AsciiStrCpyS (Hn, sizeof (Hn), FsHName ((INT32)S[10]));
        Nm = Hn;
      }

      R   = FsCmptRead (Op == 0x1026, Fat, h, S, &Cnt);
      Arg = S[0];
      if (Loud || (R != 0)) {
        Log (
          (R == 0) ? C_WHITE : C_YELLOW,
          "  FS CR%a -> %d got %u err %d m%x f%x @%x n%x %a",
          (Op == 0x1026) ? "X" : "",
          R,
          Cnt,
          (INT32)ReadUnaligned32 ((UINT32 *)(mFsRsp + 0x20)),
          S[0],
          S[3],
          S[5],
          S[8],
          Nm
          );
        mFsLogged++;
      }

      break;

    case 0x1024:          // CMPT_Write(path, struct, data)（只寫 RAM）
      if ((Np < 3) || (Pl[1] < 0x24)) {
        R = FSE_PARAM;
        RspAddU32 ((UINT32)R);
        Log (C_RED, "  FS CW bad struct (np %u len %x)", Np, (Np >= 2) ? Pl[1] : 0);
        break;
      }

      ZeroMem (S, sizeof (S));
      CopyMem (S, Pp[1], (Pl[1] < sizeof (S)) ? Pl[1] : sizeof (S));
      if ((INT32)S[8] >= 0) {
        AsciiStrCpyS (Hn, sizeof (Hn), FsHName ((INT32)S[8]));
      }

      h = FsPath (Pp[0], Pl[0], Fat, Md);
      if (Hn[0] != 0) {
        Nm = Hn;
      }

      R   = FsCmptWrite (Fat, h, S, Pp[2], Pl[2], &h, &Cnt);
      Arg = S[7];
      if (Loud || (R != 0)) {
        Log (
          (R == 0) ? C_WHITE : C_YELLOW,
          "  FS CW -> %d wrote %u err %d m%x f%x @%x n%x (RAM) %a",
          R,
          Cnt,
          (INT32)ReadUnaligned32 ((UINT32 *)(mFsRsp + 0x20)),
          S[0],
          S[3],
          S[4],
          S[7],
          Nm
          );
        mFsLogged++;
      }

      break;

    case 0x1023:          // BIN_REGION_ACCESS：ccci_fsd 一律回 -2（不做）
      R = FSE_PARAM;
      RspAddU32 ((UINT32)R);
      Log (C_YELLOW, "  FS BinRegionAccess p0 %x -> -2 (same as Android)", (Np >= 1) ? U[0] : 0);
      break;

    case 0x1025:          // GetFileDetail(path) → ret, {mtime, atime, ctime}（u64 秒）
      ZeroMem (Tm, sizeof (Tm));
      R = (Np >= 1) ? FsPath (Pp[0], Pl[0], Fat, Md) : FSE_PARAM;
      if (R == 0) {
        if (FsStat (Fat, &IsDir, &Sz, &V)) {
          Tm[0] = FS_TIME_BASE + V;
          Tm[1] = Tm[0];
          Tm[2] = Tm[0];
        } else {
          R = FsMissErr (Fat);
        }
      }

      RspAddU32 ((UINT32)R);
      RspAdd (Tm, sizeof (Tm));
      Log ((R == 0) ? C_WHITE : C_YELLOW, "  FS Detail -> %d %a", R, Md);
      break;

    default:              // ccci_fsd 不認得的 op 一樣回單一參數 -2
      for (p = 0; (p < Np) && (p < 3); p++) {
        ParamDump (p, Pp[p], (Pl[p] < 48) ? Pl[p] : 48);
      }

      R = FSE_PARAM;
      RspAddU32 ((UINT32)R);
      Unk = TRUE;
      Log (C_RED, "  FS op %x (np %u) unknown -> -2", Op, Np);
      break;
  }

  if (R < 0) {
    mFsErrs++;
  }

  if (Unk) {
    mFsUnk++;
  }

  FsTrace (Op, Slot, R, Arg, Nm);
  if (!RspSend (Ccism, Q)) {
    Log (C_RED, "  FS op %x reply send failed (len %x)", Op, mFsRspLen);
  }
}

/** ch 14 收到一個 ring 封包：按緩衝索引重組分段，完整了就服務。 **/
STATIC
VOID
FsRx (
  IN CONST SMEM_REG  *Ccism,
  IN UINT32          Q,
  IN CONST UINT8     *Pkt,
  IN UINT32          N,
  IN UINT32          Tms
  )
{
  UINT32  D0;
  UINT32  s;

  if (mFsRsp == NULL) {
    return;
  }

  D0 = ReadUnaligned32 ((CONST UINT32 *)Pkt);
  s  = ReadUnaligned32 ((CONST UINT32 *)(Pkt + 12));
  if (s >= FS_SLOTS) {
    Log (C_RED, "  FS buffer index %x > 4 -> use 0", s);
    s = 0;
  }

  if (!mFsSlotOpen[s]) {
    if ((N < 0x18) || (N > FS_BUF_MAX)) {
      Log (C_RED, "  FS first fragment bad length %x", N);
      return;
    }

    CopyMem (mFsSlot[s], Pkt, N);
    mFsSlotLen[s]  = N;
    mFsSlotOpen[s] = TRUE;
  } else {
    if ((N < 0x14) || (mFsSlotLen[s] + (N - 0x14) > FS_BUF_MAX)) {
      Log (C_RED, "  FS fragment overflow (slot %u have %x add %x) -> drop", s, mFsSlotLen[s], N);
      mFsSlotOpen[s] = FALSE;
      return;
    }

    CopyMem (mFsSlot[s] + mFsSlotLen[s], Pkt + 0x14, N - 0x14);
    mFsSlotLen[s] += N - 0x14;
  }

  if ((D0 & BIT31) != 0) {
    return;                                // 還有後續分段
  }

  mFsSlotOpen[s] = FALSE;
  mFsReq         = mFsSlot[s];
  mFsReqLen      = mFsSlotLen[s];
  FsServe (Ccism, Q, Tms);
}

/** 服務結束時的統計；沒到 HS2 或 MD 例外時另外印最後 64 筆 op。 **/
STATIC
VOID
FsStats (
  VOID
  )
{
  UINT32    i;
  UINT32    k;
  UINT32    Dirty;
  UINT32    Shown;
  CHAR8     Line[96];
  UINTN     L;
  FS_TRACE  *T;

  Dirty = 0;
  for (i = 0; i < mFcCnt; i++) {
    if (mFc[i].Dirty) {
      Dirty++;
    }
  }

  Log (
    C_CYAN,
    "MD FS stats: ops %u errs %u unknown %u read %u B write %u B (RAM) cached %u dirty %u",
    mFsOps,
    mFsErrs,
    mFsUnk,
    mFsRdBytes,
    mFsWrBytes,
    mFcCnt,
    Dirty
    );
  L       = 0;
  Line[0] = 0;
  for (i = 0; i < 0x26; i++) {
    if (mFsOpCnt[i] == 0) {
      continue;
    }

    L += AsciiSPrint (Line + L, sizeof (Line) - L, " %x:%u", 0x1001 + i, mFsOpCnt[i]);
    if (L > 70) {
      Log (C_WHITE, "  FS ops%a", Line);
      L       = 0;
      Line[0] = 0;
    }
  }

  if (L > 0) {
    Log (C_WHITE, "  FS ops%a", Line);
  }

  if (!mHs2 || mMdEx) {
    k = (mFsTrCnt > FS_TRACE_MAX) ? (mFsTrCnt - FS_TRACE_MAX) : 0;
    Log (C_CYAN, "MD FS last %u ops (t op slot ret arg name):", mFsTrCnt - k);
    for (; k < mFsTrCnt; k++) {
      T = &mFsTr[k % FS_TRACE_MAX];
      Log ((T->R < 0) ? C_YELLOW : C_WHITE, "  FS> %u %x s%u %d %x %a", T->Tms, T->Op, T->Slot, T->R, T->Arg, T->Nm);
    }
  }

  Shown = 0;
  for (i = 0; (i < mFcCnt) && (Shown < 120); i++) {
    if (mFc[i].Dirty) {
      Shown++;
      Log (C_WHITE, "  FS RAM-changed %a%a%a sz %u", FsShort (mFc[i].Path), mFc[i].Deleted ? " (deleted)" : "", mFc[i].IsDir ? " (dir)" : "", mFc[i].Size);
    }
  }
}

// ---------- AT（v0.26 查詢；v0.27 飛航模式讀 SIM；v0.29 打開射頻找網路） ----------
// 真機是 gsm0710muxd 開 /dev/ttyC0（port_cfg.c：CCCI_UART2，rx 10／tx 12，佇列 5）。數據機準備好會先送 "+EIND: 128"。
// 能送的：不含 '=' 的查詢（會回識別碼的除外），以及 mAtAllowSet 裡一字不差的兩個設定。送出前 AtSafe 再檢查一次。
#define CH_AT_RX            10

#define CH_AT_TX            12

#define CH_MP_RX            216               // CCCI_MIPC1_CHANNEL_RX（ttyCMIPC1）

#define CH_MP_TX            217

#define MP_MAGIC            0x24541984U

#define MP_BUF              8208U

#define AT_Q                5

#define AT_WAIT_MS          3000U             // HS2 後這麼久還沒有 +EIND 就直接試

#define AT_FIRST_TRIES      3U

#define AT_LINE_MAX         600U            // v0.6：一則簡訊的十六進位最長約 360 字

#define AT_VAL_MAX          96U

#define AT_POLL_GAP_MS      700U              // 多久問一輪

#define RADIO_ON_MS         50000U            // CFUN=1 送出後最晚這時送 CFUN=0

#define PUSH_MS             12500U            // v0.50：這一輪開射頻後這麼久還沒註冊，就送附著 APN＋CGATT=1 推一次

#define RD_REG_MS           21000U            // v0.50：這一輪最多等註冊多久

#define RD_LAST_MS          34000U            // v0.50：第一次開射頻後超過這麼久就不再開新的一輪

#define SIM_WAIT_MS         6000U             // v0.51：只為了讀 SIM 的那次上電，最多等 SIM 多久

#define RD_GAP_MS           1500U             // v0.50：關射頻後隔多久再準備下一輪

#define DATA_WAIT_MS        4000U             // 建立連線後等 +EIF 多久

#define OLDWAY_LAST_MS      46000U            // 第一次開射頻後超過這麼久就不再用 AT 開連線

#define RADIO_OFF_MS        8000U             // CFUN=0 最多等這麼久；之後不管怎樣都關電

#define RADIO_OFF_AT_MS     5000U             // v0.38：其中 AT 最多等這麼久，剩下的給 MIPC

#define RADIO_TAIL_MS       2000U             // CFUN=0 有結果之後最多再服務這麼久

typedef struct {
  CONST CHAR8  *Cmd;
  CONST CHAR8  *What;
  UINT32       Tmo;
} AT_CMD;

enum {
  AtiTest, AtiFun0, AtiSim0, AtiCme, AtiRep4, AtiRep5, AtiEv, AtiMt, AtiMo, AtiMi4, AtiMi1, AtiMi2, AtiMi3,
  AtiDsb0, AtiDsb2, AtiTopen, AtiTi1, AtiTi2, AtiTd1, AtiTd2, AtiTclose, AtiMap, AtiPdp, AtiIa,
  AtiEon0, AtiPinW, AtiEoffW, AtiEon, AtiOnM, AtiOn, AtiEifc, AtiEgt, AtiMal,
  AtiImOff, AtiImN1, AtiImC1, AtiImKey, AtiImFlg, AtiImRep, AtiImPdn, AtiImCfg, AtiImQ, AtiImIf, AtiImCf,   // v0.6：IMS
  AtiSmF, AtiSmN, AtiSmN2, AtiSmAck, AtiSmAck0, AtiSmAckI, AtiSmRd, AtiSmTx,               // v0.6：簡訊
  AtiCaSet, AtiCaOk, AtiCaDial, AtiCaAns, AtiCaHang, AtiCaTone, AtiCaList,                  // v0.9：電話
  AtiPin, AtiCsq, AtiCesq, AtiLte, AtiNr, AtiCops, AtiMia, AtiAtt1,
  AtiPdpQ, AtiPdpF, AtiEap, AtiEapL, AtiMact4, AtiUp1, AtiUp0, AtiRdp, AtiEoffR, AtiOffR, AtiIfUp, AtiData,
  AtiEer, AtiAct2, AtiOff, AtiOffM, AtiFun2, AtiMax
};

#define SCR_END  0xFFU

typedef struct {
  UINT8   Step;
  UINT16  Gap;                                 // 前一步有結果之後隔多久才送
} AT_SCR;

// v0.50：依序做的步驟。AtiPin～AtiNr 會反覆問到註冊為止
STATIC CONST AT_SCR  mScrPre[] = {
  { AtiTest, 0 }, { AtiFun0, 0 }, { AtiSim0, 0 }, { AtiCme, 0 }, { AtiRep4, 0 }, { AtiRep5, 0 }, { AtiEv, 0 },
  { AtiMt, 0 }, { AtiMo, 0 }, { AtiMi4, 0 }, { SCR_END, 0 }
};

STATIC CONST AT_SCR  mScrA[] = {
  { AtiDsb0, 3000 }, { AtiImOff, 0 }, { AtiTopen, 0 }, { AtiTi1, 0 }, { AtiTi2, 0 }, { AtiTclose, 0 },
  { AtiEon0, 0 }, { AtiPinW, 0 }, { AtiEoffW, 1000 }, { AtiPdp, 2500 }, { AtiIa, 0 }, { AtiEon, 0 },
  { AtiPin, 0 }, { AtiCsq, 0 }, { AtiCesq, 0 }, { AtiLte, 0 }, { AtiNr, 0 }, { AtiCops, 0 },
  { AtiPdpQ, 2500 }, { AtiEap, 0 }, { AtiEapL, 0 }, { AtiUp1, 0 }, { SCR_END, 0 }
};

// VoLTE 版的第一輪：跟 mScrA 一樣，只在開射頻「之前」多下 IMS 的開關，晚了數據機不看。
// v0.8：讀 SIM 之前一定要 EDSBP=0。實機（v0.7）用 EDSBP=2，數據機換成電信商設定 108，之後到重開機為止，開數據連線都回 5874
STATIC CONST AT_SCR  mScrI[] = {
  { AtiDsb0, 3000 }, { AtiTopen, 0 }, { AtiTi1, 0 }, { AtiTi2, 0 }, { AtiTclose, 0 },
  { AtiEon0, 0 }, { AtiPinW, 0 }, { AtiEoffW, 1000 }, { AtiPdp, 2500 }, { AtiIa, 0 },
  { AtiImN1, 0 }, { AtiImC1, 0 }, { AtiImFlg, 0 }, { AtiMap, 0 }, { AtiImRep, 0 }, { AtiImPdn, 0 }, { AtiImCfg, 0 }, { AtiEon, 0 },
  { AtiPin, 0 }, { AtiCsq, 0 }, { AtiCesq, 0 }, { AtiLte, 0 }, { AtiNr, 0 }, { AtiCops, 0 },
  { AtiPdpQ, 2500 }, { AtiEap, 0 }, { AtiEapL, 0 }, { AtiUp1, 0 }, { SCR_END, 0 }
};

STATIC CONST AT_SCR  mScrB[] = {
  { AtiDsb2, 0 }, { AtiImOff, 0 }, { AtiTopen, 0 }, { AtiTd1, 0 }, { AtiTd2, 0 }, { AtiTclose, 0 }, { AtiPdp, 0 }, { AtiIa, 0 }, { AtiEon, 0 },
  { AtiPin, 0 }, { AtiCsq, 0 }, { AtiCesq, 0 }, { AtiLte, 0 }, { AtiNr, 0 }, { AtiCops, 0 },
  { AtiPdpQ, 1500 }, { AtiEap, 0 }, { AtiEapL, 0 }, { SCR_END, 0 }
};

STATIC CONST AT_SCR  mScrC[] = {
  { AtiMi1, 0 }, { AtiMi2, 0 }, { AtiMi3, 0 }, { AtiMap, 0 }, { AtiPdp, 0 }, { AtiIa, 0 }, { AtiOnM, 0 }, { AtiEifc, 0 }, { AtiEgt, 0 }, { AtiMal, 0 }, { AtiMal, 460 },
  { AtiPin, 0 }, { AtiCsq, 0 }, { AtiCesq, 0 }, { AtiLte, 0 }, { AtiNr, 0 }, { AtiCops, 0 },
  { AtiMact4, 700 }, { AtiUp0, 0 }, { AtiEap, 0 }, { AtiRdp, 0 }, { SCR_END, 0 }
};

#define RD_PRE  0U                             // mRound：0＝準備，1～3＝A～C

#define RD_N    3U

STATIC CONST AT_SCR  *mAtScr[RD_N + 1] = { mScrPre, mScrA, mScrB, mScrC };

#define AT_APN        "internet"               // 電信商的 APN：你的不是 internet 就改這裡再建置

#define AT_CMD_PDP    "AT+CGDCONT=1,\"IPV4V6\",\"" AT_APN "\""

#define AT_CMD_IA     "AT+EIAAPN=\"" AT_APN "\",0,\"IPV4V6\",\"IPV4V6\",1,\"\",\"\""

#define AT_CMD_EAP    "AT+EAPNACT=1,\"" AT_APN "\",\"default\",0"

#define AT_CMD_EAPL   "AT+EAPNACT=1,\"" AT_APN "\",\"default\",0,,\"dnn=" AT_APN "\",,0"

#define AT_TBL2       "protocol=IPV4V6;roaming_protocol=IPV4V6;authtype=0;carrier_enabled=1;max_conns=0;max_conns_time=0;wait_time=0;bearer_bitmask=0;inactive_timer=0\""

#define AT_CMD_TI1    "AT+EAPNSET=\"ims\",1,\"\",\"\""

#define AT_CMD_TI2    "AT+EAPNSET=\"ims\",2,\"type=ims;" AT_TBL2

#define AT_CMD_TD1    "AT+EAPNSET=\"" AT_APN "\",1,\"\",\"\""

#define AT_CMD_TD2    "AT+EAPNSET=\"" AT_APN "\",2,\"type=default;" AT_TBL2

// v0.6：VoLTE、SMS over IMS、IMS 緊急通話開；視訊、Wi-Fi 通話關（順序 volte,vilte,vowifi,viwifi,sms,eims）
#define AT_CMD_IMCFG  "AT+EIMSCFG=1,0,0,0,1,1"
#define AT_CMD_IMOFF  "AT+EIMSCFG=0,0,0,0,0,0"
#define AT_CMD_IMPDN  "AT+EIMSPDN= \"onoff\",1"

STATIC CHAR8  mImIfCmd[48];
STATIC CHAR8  mImCfCmd[40];
STATIC CHAR8  mSmRdCmd[24];
STATIC CHAR8  mSmTxCmd[24];
STATIC CHAR8  mCaCmd[KMC_NUM_MAX + 16];
STATIC CONST CHAR8  *AtShow (IN UINT32 i);

STATIC AT_CMD  mAtCmd[AtiMax] = {
  { "AT",           "channel test",         1000  },
  { "AT+CFUN?",     "mode before",          1000  },
  { "AT+ESIMS?",    "SIM before",           1000  },
  { "AT+CMEE=1",    "errors as numbers",    1000  },
  { "AT+CEREG=3",   "4G refusal reasons",   1000  },
  { "AT+C5GREG=3",  "5G refusal reasons",   1000  },
  { "AT+CGEREP=2,0", "link events on",      1000  },
  { "#test",        "MIPC channel test",    1000  },     // '#'＝走 MIPC，不是 AT
  { "#open",        "MIPC session",         2000  },
  { "#notice-ia",   "MIPC attach notices",  2000  },
  { "#notice-if",   "MIPC link notices",    2000  },
  { "#notice-up",   "MIPC data-up notices", 2000  },
  { "#notice-down", "MIPC data-down not.",  2000  },
  { "AT+EDSBP=0",   "operator switch off",  2000  },
  { "AT+EDSBP=2",   "operator switch on",   2000  },
  { "AT+EAPNLOCK=1", "APN table open",      2000  },
  { AT_CMD_TI1,     "APN table ims 1",      2000  },
  { AT_CMD_TI2,     "APN table ims 2",      2000  },
  { AT_CMD_TD1,     "APN table data 1",     2000  },
  { AT_CMD_TD2,     "APN table data 2",     2000  },
  { "AT+EAPNLOCK=0", "APN table closed",    2000  },
  { "#apn-list",    "MIPC APN list (3)",    4000  },
  { AT_CMD_PDP,     "data profile",         2000  },
  { AT_CMD_IA,      "4G attach APN",        2000  },
  { "AT+EFUN=1",    "SIM power (radio on)", 12000 },
  { "AT+CPIN?",     "SIM ready?",           2000  },
  { "AT+EFUN=0",    "radio off again",      6000  },
  { "AT+EFUN=1",    "RADIO ON",             12000 },
  { "#radio-on",    "RADIO ON over MIPC",   6000  },
  { "AT+CFUN=1",    "RADIO ON (CFUN)",      12000 },
  { "AT+EIFCONFIG=3", "link notices on",    2000  },
  { "AT+EGTYPE=4",  "attach right away",    2000  },
  { "#allow",       "MIPC data allowed",    2000  },
  { AT_CMD_IMOFF,   "IMS switches off",     3000  },
  { "#notice-ims",  "MIPC IMS notices",     2000  },
  { "#answer-spi",  "MIPC IMS questions",   2000  },
  { "#ims-key",     "MIPC IMS setting 1",   3000  },
  { "#ims-switch",  "MIPC IMS setting 2",   3000  },
  { "AT+CIREG=2",   "IMS reports on",       2000  },
  { AT_CMD_IMPDN,   "IMS link allowed",     3000  },
  { AT_CMD_IMCFG,   "IMS switches on",      3000  },
  { "AT+CIREG?",    "IMS registration",     2000  },
  { mImIfCmd,       "IMS link confirmed",   4000  },
  { mImCfCmd,       "IMS link agreed",      4000  },
  { "AT+CMGF=0",    "SMS format",           3000  },
  { "AT+CNMI=2,2,0,0,0", "SMS to us",       3000  },
  { "AT+CNMI=1,2,0,0,0", "SMS to us (2)",   3000  },
  { "AT+CNMA=1",    "SMS taken",            5000  },
  { "AT+CNMA",      "SMS taken (plain)",    5000  },
  { "AT+EIMSCNMA=1", "SMS taken (IMS)",     5000  },
  { mSmRdCmd,       "read a stored SMS",    5000  },
  { mSmTxCmd,       "send an SMS",          10000 },
  { "AT",           "call reports",         3000  },     // 內容由 TaskPick 換
  { mCaCmd,         "incoming call, go on", 4000  },
  { mCaCmd,         "dial",                 20000 },
  { "ATA",          "answer a call",        10000 },
  { mCaCmd,         "hang up",              12000 },
  { mCaCmd,         "a key during a call",  4000  },
  { "AT+CLCC",      "calls now",            3000  },
  { "AT+CPIN?",     "SIM state",            1500  },
  { "AT+CSQ",       "signal",               1500  },
  { "AT+CESQ",      "signal (detailed)",    1500  },
  { "AT+CEREG?",    "4G registration",      1500  },
  { "AT+C5GREG?",   "5G registration",      1500  },
  { "AT+COPS?",     "operator",             1500  },
  { "#attach-apn",  "MIPC attach APN",      4000  },
  { "AT+CGATT=1",   "ask to attach",        9000  },
  { "AT+CGDCONT?",  "data profiles",        1500  },
  { AT_CMD_PDP,     "data profile again",   2000  },
  { AT_CMD_EAP,     "open it (vendor way)", 8000  },
  { AT_CMD_EAPL,    "open it (vendor, long)", 6000 },
  { "#data-up-v4",  "MIPC open, IPv4",      6000  },
  { "AT+CGACT=1,1", "open a data link",     6000  },
  { "AT+CGACT=1,0", "open it (attach one)", 6000  },
  { "AT+CGCONTRDP", "links the modem has",  1500  },
  { "AT+EFUN=0",    "radio off, next round", 6000 },
  { "#radio-pause", "radio off, next round", 3000 },
  { mEifCmd,        "link confirmed",       4000  },
  { "!data",        "test over the link",   60000 },     // '!'＝不是送給數據機的指令；自己會結束
  { "AT+CEER",      "last failure reason",  1000  },
  { "AT+CGACT?",    "data links now",       1000  },
  { "AT+CFUN=0",    "RADIO OFF",            RADIO_OFF_AT_MS },
  { "#radio-off",   "RADIO OFF over MIPC",  RADIO_OFF_MS - RADIO_OFF_AT_MS },
  { "AT+CFUN?",     "mode at the end",      600   }
};

STATIC CONST CHAR8  *mAtAllowSet[] = { "AT+CFUN=1", "AT+CFUN=0", "AT+EFUN=1", "AT+EFUN=0", "AT+EDSBP=0", "AT+EDSBP=2", "AT+EAPNLOCK=1", "AT+EAPNLOCK=0", AT_CMD_TI1, AT_CMD_TI2, AT_CMD_TD1, AT_CMD_TD2, "AT+CEREG=3", "AT+C5GREG=3", AT_CMD_PDP, AT_CMD_IA, AT_CMD_EAP, AT_CMD_EAPL, "AT+EGTYPE=4", "AT+CGATT=1", "AT+CGACT=1,1", "AT+CGACT=1,0", "AT+CMEE=1", "AT+EIFCONFIG=3", "AT+CGEREP=2,0",
  AT_CMD_IMOFF, AT_CMD_IMPDN, AT_CMD_IMCFG, "AT+CIREG=2", "AT+CMGF=0", "AT+CNMI=2,2,0,0,0", "AT+CNMI=1,2,0,0,0", "AT+EIMSCNMA=1",
  "ATS0=0", "AT+CCWA=1", "AT+ECPI=4294967295", "AT+CIREP=1", "AT+EVOCD=1", "AT+ECCP=1", "AT+EECCFC=1", "AT+EAIC=2" };

#define AT_N  AtiMax

#define AT_ST_NONE   0

#define AT_ST_OK     1

#define AT_ST_ERR    2

#define AT_ST_TMO    3

#define AT_ST_NOTX   4

#define URC_N        24U

typedef struct {
  CHAR8   Name[16];
  UINT32  N;
} URC_CNT;

STATIC BOOLEAN  mAtEind    = FALSE;           // 收到 +EIND: 128

STATIC UINT32   mMpSeq     = 0;               // ch 217 的序號

STATIC UINT16   mMpTx      = 0;               // MIPC 交易編號：每個請求加 1

STATIC UINT16   mMpWait    = 0;

STATIC UINT8    mMpBuf[MP_BUF];               // 收到一半的訊息

STATIC UINT32   mMpLen     = 0;

STATIC UINT32   mMpInd     = 0;

STATIC BOOLEAN  mMpUp      = FALSE;           // DATA_ACT_CALL 成功

STATIC BOOLEAN  mAtOpen    = FALSE;           // 有一個指令在等結果

STATIC BOOLEAN  mAtDone    = FALSE;
STATIC UINT32   mKmMode    = 1;               // 1＝不開射頻、2＝上 4G
STATIC BOOLEAN  mKmStop    = FALSE;           // Windows 要關機了
STATIC BOOLEAN  mKmKeep    = FALSE;           // 連線開好了，留在網路上
STATIC BOOLEAN  mOpening   = FALSE;           // 正在重新開連線
STATIC UINT32   mReTry     = 0;               // 連續幾次沒開成
STATIC UINT32   mReAt      = 0;               // 最早什麼時候再試
STATIC UINT32   mReN       = 0;               // 一共重開過幾次
STATIC BOOLEAN  mKmCycle   = FALSE;           // 一直開不成：射頻關掉重來
STATIC UINT32   mAgainAt   = 0;               // 射頻關了，什麼時候再從頭來
STATIC UINT32   mAgainN    = 0;
#define KM_RETRY_MAX     6U
STATIC UINT32   mKmLost    = 0;               // 掉網路的時間（0＝沒掉）
STATIC UINT32   mKmPolls   = 0;               // 問過幾次數據機還在不在
#define KM_KEEP_MS       30000U               // 連著網路時多久看一次訊號

STATIC BOOLEAN  mAtSetSent = FALSE;           // 送過 CFUN=1：之後一定要送 CFUN=0

STATIC BOOLEAN  mAtHurry   = FALSE;           // 時間到了：跳去 CFUN=0

STATIC UINT32   mAtIdx     = 0;

STATIC UINT32   mAtTry     = 0;

STATIC UINT32   mAtSentAt  = 0;

STATIC UINT32   mAtNextAt  = 0;

STATIC UINT32   mAtDoneAt  = 0;

STATIC UINT32   mAtRounds  = 0;

STATIC UINT32   mAtMissed  = 0;               // 連續幾個指令沒有回應

STATIC UINT32   mAtStray   = 0;               // 之前等不到的回應還有幾個可能晚到

STATIC UINT32   mAtHold    = 0;               // 分不清是哪個指令的結果：先記著，再來一個就作廢，沒有再來就算這個指令的

STATIC UINT16   mAtSeq     = 0;

STATIC UINT8    mAtSt[AT_N];

STATIC CHAR8    mAtVal[AT_N][AT_VAL_MAX];

STATIC CHAR8    mAtOld[AT_N][AT_VAL_MAX];     // 上一輪的內容：有變才印

STATIC CHAR8    mAtHoldVal[AT_VAL_MAX];

STATIC CHAR8    mAtLine[AT_LINE_MAX];

STATIC UINT32   mAtLen     = 0;

STATIC UINT32   mOnAt      = 0;               // CFUN=1 送出的時間

STATIC UINT32   mIfUp      = 0;               // 收到幾次 +EIF … ifup

STATIC BOOLEAN  mIf4       = FALSE;

STATIC BOOLEAN  mIf6       = FALSE;

STATIC BOOLEAN  mPushed    = FALSE;           // v0.37：送過 CGATT=1（FALSE 而註冊上＝數據機自己附著）

STATIC BOOLEAN  mAtDead    = FALSE;           // v0.38：有查詢等不到回答，AT 通道被佔住；之後只走 MIPC

typedef struct {
  UINT32  OnAt;                                // 這一輪開射頻的時間（0＝沒做到）
  UINT32  RegAt;                               // 這一輪註冊的時間（0＝沒有）
  CHAR8   Up[120];                             // 這一輪每次開連線的結果
} RD_INFO;

STATIC RD_INFO  mRd[RD_N + 1];

STATIC UINT32   mRound     = RD_PRE;

STATIC UINT32   mRdCnt     = 0;                // 做過幾輪

STATIC UINT32   mPos       = 0;                // 在 mAtScr[mRound] 裡的位置

STATIC BOOLEAN  mCtx1      = FALSE;           // v0.51：CGDCONT? 裡第 1 組還是我們設的 APN

STATIC BOOLEAN  mAtUpOk    = FALSE;           // AT 開連線回 OK

STATIC UINT32   mPushAt    = 0;               // 推附著的步驟做到哪（0＝沒推、1＝附著 APN、2＝CGATT=1、3＝推完）

STATIC UINT32   mOffAt     = 0;               // CFUN=0 送出的時間

STATIC UINT32   mRegAt     = 0;               // 第一次看到已註冊（0＝還沒）

STATIC UINT32   mReg4      = 99;

STATIC UINT32   mReg5      = 99;

STATIC UINT32   mSigBest   = 0;               // CSQ 最好的一次（+1；0＝沒有過）

STATIC URC_CNT  mUrc[URC_N];

STATIC UINT32   mUrcOther  = 0;

STATIC UINT32   mChCnt[128];                  // 射頻打開後各 channel 收到幾包

/** 可不可以送：純查詢，或允許清單裡的設定。 **/
STATIC
BOOLEAN
AtSafe (
  IN CONST CHAR8  *Cmd
  )
{
  STATIC CONST CHAR8  *No[] = { "CGSN", "EGMR", "CIMI", "ICCID", "CCID", "CNUM", "GSN", "=", ";", "\r", "\n" };
  UINT32              i;

  if ((Cmd == mEifCmd) && (AsciiStrnCmp (Cmd, "AT+EIF=", 7) == 0)) {
    return TRUE;                              // DpEif 自己組的，只有數字
  }

  if (((Cmd == mImCfCmd) && (AsciiStrnCmp (Cmd, "AT+EIMSPDN= \"confirm\",", 22) == 0)) || ((Cmd == mImIfCmd) && (AsciiStrnCmp (Cmd, "AT+EIF=", 7) == 0)) || ((Cmd == mSmRdCmd) && (AsciiStrnCmp (Cmd, "AT+CMGR=", 8) == 0)) || ((Cmd == mSmTxCmd) && (AsciiStrnCmp (Cmd, "AT+CMGS=", 8) == 0))) {
    return TRUE;                              // 自己組的，只有數字
  }

  if ((Cmd == mCaCmd) && ((AsciiStrnCmp (Cmd, "ATD", 3) == 0) || (AsciiStrnCmp (Cmd, "AT+EAIC=", 8) == 0) || (AsciiStrnCmp (Cmd, "AT+VTS=", 7) == 0) || (AsciiStrnCmp (Cmd, "AT+CHLD=", 8) == 0) || (AsciiStrCmp (Cmd, "AT+CHUP") == 0))) {
    return TRUE;                              // 自己組的；號碼在 KlimtModemCtl 檢查過，只有數字與開頭的 +
  }

  for (i = 0; i < ARRAY_SIZE (mAtAllowSet); i++) {
    if (AsciiStrCmp (Cmd, mAtAllowSet[i]) == 0) {
      return TRUE;
    }
  }

  if ((Cmd[0] != 'A') || (Cmd[1] != 'T')) {
    return FALSE;
  }

  for (i = 0; i < ARRAY_SIZE (No); i++) {
    if (AsciiStrStr (Cmd, No[i]) != NULL) {
      return FALSE;
    }
  }

  return TRUE;
}

/** 可能是識別碼的（連續 Min 位以上數字，或 12 位以上、含 8 個以上數字的十六進位串）換成 '#'。 **/
STATIC
VOID
AtMask (
  IN OUT CHAR8   *S,
  IN     UINT32  Min
  )
{
  UINT32  i;
  UINT32  k;
  UINT32  Dig;
  UINT32  Run;
  UINT32  Best;

  for (i = 0; S[i] != 0; i = (k > i) ? k : i + 1) {   // v0.32：有 3 個以上小數點的數字串＝位址，數字換成 n
    for (k = i, Dig = 0; ((S[k] >= '0') && (S[k] <= '9')) || (S[k] == '.'); k++) {
      Dig += (S[k] == '.') ? 1 : 0;
    }

    for (Run = i; (Dig >= 3) && (Run < k); Run++) {
      S[Run] = (S[Run] == '.') ? '.' : 'n';
    }
  }

  for (i = 0; S[i] != 0; ) {
    Dig  = 0;
    Run  = 0;
    Best = 0;
    for (k = i; ((S[k] >= '0') && (S[k] <= '9')) || ((S[k] >= 'A') && (S[k] <= 'F')) || ((S[k] >= 'a') && (S[k] <= 'f')); k++) {
      if (S[k] <= '9') {
        Dig++;
        Run++;
        Best = MAX (Best, Run);
      } else {
        Run = 0;
      }
    }

    if ((Best >= Min) || ((k - i >= 12) && (Dig >= 8))) {
      SetMem (S + i, k - i, '#');
    }

    i = (k > i) ? k : i + 1;
  }
}

/** 引號裡的內容蓋掉（基地台編號、號碼、簡訊時間…）。 **/
STATIC
VOID
AtHideQuoted (
  IN OUT CHAR8  *L
  )
{
  BOOLEAN  Q;

  for (Q = FALSE; *L != 0; L++) {
    if (*L == '"') {
      Q = (BOOLEAN)!Q;
    } else if (Q) {
      *L = '*';
    }
  }
}

/** +EIF: <id>, ifup, <type>, <ipv4>, <ipv6>, …：記下有沒有給位址，第 2 個逗號之後的數字與十六進位字換成 n。 **/
STATIC
VOID
AtEif (
  IN OUT CHAR8  *L
  )
{
  UINT32  c;
  UINT32  Len;
  BOOLEAN Up;
  BOOLEAN Nz;

  Up  = (BOOLEAN)(AsciiStrStr (L, "ifup") != NULL);
  Len = 0;
  Nz  = FALSE;
  mIfUp += Up ? 1 : 0;
  for (c = 0; ; L++) {
    if ((*L == ',') || (*L == 0)) {
      if (Up && Nz && (c == 3) && (Len >= 7)) {
        mIf4 = TRUE;
      } else if (Up && Nz && (c == 4) && (Len >= 16)) {
        mIf6 = TRUE;
      }

      if (*L == 0) {
        break;
      }

      c++;
      Len = 0;
      Nz  = FALSE;
      continue;
    }

    if ((*L != ' ') && (*L != '"')) {
      Len++;
      if ((*L != '0') && (*L != '.') && (*L != ':')) {
        Nz = TRUE;
      }
    }

    if ((c >= 3) && (((*L >= '0') && (*L <= '9')) || ((*L >= 'a') && (*L <= 'f')) || ((*L >= 'A') && (*L <= 'F')))) {
      *L = 'n';
    }
  }
}

/** 主動通知：每種只印前 2 次（註冊狀態印前 12 次），引號裡的內容（電話號碼、基地台編號、簡訊）一律蓋掉；沒有名稱的文字行不印內容。 **/
STATIC
VOID
AtUrc (
  IN OUT CHAR8   *L,
  IN     UINT32  Tms
  )
{
  CHAR8    Nm[16];
  UINT32   i;
  UINT32   n;
  UINT32   c;

  for (n = 0; (L[n] != 0) && (L[n] != ':') && (n + 1 < sizeof (Nm)); n++) {
    Nm[n] = L[n];
  }

  Nm[n] = 0;
  if ((L[0] != '+') || (L[n] != ':')) {
    mUrcOther++;
    if (mUrcOther <= 5) {
      Log (C_WHITE, "  t+%4u AT < (text line, %u characters, not shown)", Tms, (UINT32)AsciiStrLen (L));
    }

    return;
  }

  for (i = 0; (i < URC_N) && (mUrc[i].N != 0) && (AsciiStrCmp (mUrc[i].Name, Nm) != 0); i++) {
  }

  if (i == URC_N) {
    mUrcOther++;
    return;
  }

  if (mUrc[i].N == 0) {
    AsciiStrCpyS (mUrc[i].Name, sizeof (mUrc[i].Name), Nm);
  }

  if (AsciiStrCmp (Nm, "+EIF") == 0) {
    DpEif (L);
    AtEif (L);
  }

  if (++mUrc[i].N > (((AsciiStrCmp (Nm, "+CEREG") == 0) || (AsciiStrCmp (Nm, "+C5GREG") == 0) || (AsciiStrCmp (Nm, "+EIF") == 0) || (AsciiStrCmp (Nm, "+EDSBP") == 0) || (AsciiStrCmp (Nm, "+CGEV") == 0)) ? 12U : 2U)) {
    return;
  }

  AtHideQuoted (L);
  if (AsciiStrCmp (Nm, "+CGEV") == 0) {   // 之後的欄位是 IP 位址
    for (n = 0, c = 0; L[n] != 0; n++) {
      if ((L[n] == ',') && (++c == 2)) {
        L[n] = 0;
        break;
      }
    }
  }

  AtMask (L, 5);
  Log (C_GREEN, "  t+%4u AT < %a", Tms, L);
}

/** "+CEREG: n,stat" 的 stat；看不懂回 99。 **/
STATIC
UINT32
AtStat (
  IN CONST CHAR8  *V
  )
{
  while ((*V != 0) && (*V != ',')) {
    V++;
  }

  if ((V[0] != ',') || (V[1] < '0') || (V[1] > '9') || ((V[2] != 0) && (V[2] != ','))) {
    return 99;
  }

  return (UINT32)(V[1] - '0');
}

/** 一個指令有結果了，決定下一個。 **/
STATIC
BOOLEAN
AtIsMp (
  IN UINT32  i
  )
{
  return (BOOLEAN)(mAtCmd[i].Cmd[0] == '#');
}

/** v0.38：這一步是用 MIPC 開數據連線。 **/
STATIC
BOOLEAN
AtIsUp (
  IN UINT32  i
  )
{
  return (BOOLEAN)(i == AtiMact4);
}

/** v0.51：這一步是用 AT 開數據連線。 **/
STATIC
BOOLEAN
AtIsAtUp (
  IN UINT32  i
  )
{
  return (BOOLEAN)((i == AtiUp1) || (i == AtiUp0) || (i == AtiEap) || (i == AtiEapL));
}

STATIC BOOLEAN  mImsKill   = FALSE;           // v0.6：IMS 設定之後一直上不了網：關掉再試
STATIC BOOLEAN  mImsMap    = TRUE;            // v0.9：一開始就給 MIPC 的 APN 表（v0.8 實機兩次都是給了才註冊 IMS）
STATIC UINT32   mW58       = 0;               // v0.9：這一輪遇到幾次 5847

/** 這一步現在用不到。 **/
STATIC
BOOLEAN
AtSkip (
  IN UINT32  Step
  )
{
  if (Step == AtiImOff) {
    return (BOOLEAN)!mImsKill;
  }

  if (mAtScr[mRound] != mScrI) {
    return FALSE;
  }

  return (BOOLEAN)(((Step == AtiMap) && !mImsMap) || (((Step == AtiMap) || (Step == AtiImN1) || (Step == AtiImC1) || (Step == AtiImFlg)) && (mAtSt[AtiMo] != AT_ST_OK)));
}

/** 走到這一輪的下一步。 **/
STATIC
VOID
AtGo (
  IN UINT32  Tms
  )
{
  mPos++;
  while (AtSkip (mAtScr[mRound][mPos].Step)) {
    mPos++;
  }

  mAtIdx    = mAtScr[mRound][mPos].Step;
  mAtNextAt = Tms + mAtScr[mRound][mPos].Gap;
}

/** 開始第 R 輪。 **/
STATIC
VOID
AtRound (
  IN UINT32  R,
  IN UINT32  At
  )
{
  if ((R == 3) && (mAtScr[1] == mScrI) && !mImsKill) {
    mImsKill = TRUE;                          // 兩輪都沒有上網：先求有 4G（v0.6 實機是第一輪 5847、第二輪成功，所以第一輪不算）
    Log (C_YELLOW, "  t+%4u IMS left out from here on: 4G comes first", At);
  }

  mRound    = R;
  if (R == 1) {
    mAtScr[1] = (mImsWant && !mImsKill) ? mScrI : mScrA;
    mImsSet   = (BOOLEAN)(mImsSet || (mAtScr[1] == mScrI));
  }

  mRdCnt++;
  mW58      = 0;
  mPos      = 0;
  mPushAt   = 0;
  mAtRounds = 0;
  mAtIdx    = mAtScr[R][0].Step;
  mAtNextAt = At + mAtScr[R][0].Gap;
}

/** 這一輪做完（或放棄）：印結果，決定要不要再來一輪。 **/
STATIC
VOID
AtRoundEnd (
  IN UINT32  Tms
  )
{
  RD_INFO  *Rd;

  Rd = &mRd[mRound];
  Log (C_CYAN, "  t+%4u ROUND %c done: %a%u ms, opening a link: %a", Tms, 'A' + mRound - 1, (Rd->RegAt != 0) ? "registered after " : "NOT registered in ",
       ((Rd->RegAt != 0) ? Rd->RegAt : Tms) - Rd->OnAt, (Rd->Up[0] != 0) ? Rd->Up : "not tried");
  mAtNextAt = Tms;
  if (!mAtDead && (mRdCnt < RD_N) && (mAtSt[AtiMo] == AT_ST_OK) && (Tms <= mOnAt + RD_LAST_MS)) {
    mAtIdx = AtiEoffR;
  } else {
    mAtIdx = AtiEer;
  }
}

STATIC VOID  AtReport (VOID);

STATIC VOID    AtNext (IN UINT32 St, IN UINT32 Tms);
STATIC UINT32  MpNum (IN OUT UINT8 *B, IN UINT32 Off, IN UINT32 Id, IN UINT32 V, IN UINT32 N);
STATIC UINT32  MpGet (IN CONST UINT8 *P, IN UINT32 Len, IN UINT32 Id, IN UINT32 Def);

// ---------------------------------------------------------------- v0.6：IMS 註冊與簡訊
//
// 兩件事都等 4G 上網好了才做，插在定時問訊號的空檔，不動原來上網的順序。
// IMS：協定（SIP、加密、語音）都在數據機裡面跑；這裡只開開關，連線由數據機自己拉起來、自己用。
// 簡訊：數據機直接交給我們，先存檔、再回「收到了」；內容與號碼一律不進記錄檔。

#define IMS_WAIT_MS     75000U                 // 設定之後等這麼久還沒有 IMS 連線：射頻重開一次（設定還在）
#define IMS_IF_MS       20000U                 // IMS 連線開了卻沒註冊：確認一次那條連線
#define SMS_TRIES       6U

STATIC BOOLEAN  mImsReg    = FALSE;
STATIC BOOLEAN  mImsOnce   = FALSE;            // 為了 IMS 重開過射頻了
STATIC UINT32   mImsExt    = 0;
STATIC BOOLEAN  mImsTold   = FALSE;            // 註冊狀態印過一次了
STATIC UINT32   mEscN      = 0;
STATIC UINT32   mEscAt     = 0;
STATIC UINT32   mImsUpAt   = 0;
STATIC UINT32   mImsQAt    = 0;                // 下一次問註冊狀態
STATIC UINT32   mImsSpiN   = 0;
STATIC UINT32   mImsAid    = 0;                // 數據機用文字問「IMS 連線可以開嗎」：編號 +1
STATIC SMEM_REG  mKmCcism;
STATIC UINT32   mKeepAt    = 0;

STATIC BOOLEAN  mTask      = FALSE;            // 現在這個指令是插隊的
STATIC UINT32   mTaskIdx   = 0;
STATIC UINT32   mTaskAt    = 0;

STATIC UINT32   mSmsSt     = 0;                // 0＝還沒設定、1＝格式好了、2＝可以收發、3＝放棄
STATIC UINT32   mSmsAt     = 0;
STATIC UINT32   mSmsTry    = 0;
STATIC UINT32   mSmsIn     = 0;
STATIC UINT32   mSmsOut    = 0;
STATIC UINT32   mCmtNext   = 0;                // 下一行是簡訊內容：1＝+CMT、2＝+EIMSCMT、3＝+CMGR、4＝不要的
STATIC UINT32   mAckCs     = 0;                // 還要回幾次「收到了」
STATIC UINT32   mAckIms    = 0;
STATIC UINT32   mRdQ[8];
STATIC UINT32   mRdN       = 0;
STATIC UINT32   mSmTxSt    = 0;                // 0＝沒有、1＝等提示、2＝內容送出去了
STATIC UINT32   mTxId      = 0;
STATIC UINT32   mTxRes     = KMC_TX_NONE;
STATIC UINT32   mTxErr     = 0;
STATIC CHAR8    mTxHex[KMC_HEX_MAX];
STATIC UINT32   mCtlAt     = 0;

/** 直接送一段到 AT 通道（簡訊內容、取消）。內容不印。 **/
STATIC
BOOLEAN
AtRaw (
  IN CONST CHAR8  *S,
  IN UINT32       N,
  IN UINT8        End
  )
{
  STATIC UINT8  B[16 + KMC_HEX_MAX + 8];

  ZeroMem (B, sizeof (B));
  CopyMem (B + 16, S, N);
  B[16 + N] = End;
  N        += 17;
  WriteUnaligned32 ((UINT32 *)(B + 4), N);
  WriteUnaligned32 ((UINT32 *)(B + 8), CH_AT_TX | ((UINT32)(mAtSeq & 0x7FFF) << 16) | BIT31);
  if (!RingSend (&mKmCcism, AT_Q, B, N)) {
    return FALSE;
  }

  mAtSeq++;
  return TRUE;
}

/** 收到 '>'：數據機在等簡訊內容。 **/
STATIC
BOOLEAN
SmsPrompt (
  IN UINT32  Tms
  )
{
  if (!mAtOpen || (mAtIdx != AtiSmTx) || (mSmTxSt != 1)) {
    // v0.7：數據機在等我們打字，但我們沒有要打：按 ESC 離開。不離開的話，之後每個指令都被當成內容（v0.6 就這樣卡死）
    if ((mEscAt != 0) && (Tms < mEscAt + 1000)) {
      mEscAt = 0;
      return TRUE;
    }

    if (mEscN < 50) {
      mEscN++;
      Log (C_YELLOW, "  t+%4u AT the modem waits for text nobody asked for (after %a), leaving that (number %u)", Tms, mAtOpen ? AtShow (mAtIdx) : "nothing", mEscN);
      AtRaw ("", 0, 0x1B);
      if (mAtOpen && (mAtCmd[mAtIdx].Tmo > 1000)) {
        mAtSentAt = Tms - (mAtCmd[mAtIdx].Tmo - 1000);   // 再等 1 秒就好
      }
    }

    return TRUE;
  }

  mSmTxSt   = 2;
  mAtSentAt = Tms;
  Log (C_CYAN, "  t+%4u SMS > the modem asked for the text, sending it (%u characters, not shown)", Tms, (UINT32)AsciiStrLen (mTxHex));
  if (!AtRaw (mTxHex, (UINT32)AsciiStrLen (mTxHex), 0x1A)) {
    AtNext (AT_ST_NOTX, Tms);
  }

  return TRUE;
}

/** 要關射頻了：數據機可能還在等簡訊內容，不取消的話後面的指令都會被當成內容。 **/
STATIC
VOID
SmsAbort (
  IN UINT32  Tms
  )
{
  if (mAtOpen && (mAtIdx == AtiSmTx)) {
    if (mSmTxSt == 1) {
      AtRaw ("", 0, 0x1B);
      mEscAt = MAX (Tms, 1);                  // 提示可能已經在路上：那一個不用再按一次
    }

    mTxRes = (mSmTxSt == 2) ? KMC_TX_UNKNOWN : KMC_TX_FAILED;
    Log (C_YELLOW, "  t+%4u SMS sending was cut short", Tms);
  }

  mSmTxSt = 0;
  mTask   = FALSE;
}

/** 整行都是十六進位、長度是偶數。 **/
STATIC
BOOLEAN
SmsHex (
  IN CONST CHAR8  *L
  )
{
  UINT32  i;

  for (i = 0; L[i] != 0; i++) {
    if (!(((L[i] >= '0') && (L[i] <= '9')) || ((L[i] >= 'A') && (L[i] <= 'F')) || ((L[i] >= 'a') && (L[i] <= 'f')))) {
      return FALSE;
    }
  }

  return (BOOLEAN)((i >= 20) && ((i & 1) == 0) && (i < KMC_HEX_MAX));
}

/** "+CIREG: n,reg,ext" 或 "+CIREGU: reg,ext"。 **/
STATIC
VOID
ImsReg (
  IN CONST CHAR8  *P,
  IN UINT32       Tms
  )
{
  UINT32   Ext;
  BOOLEAN  Reg;

  while (*P == ' ') {
    P++;
  }

  Reg = (BOOLEAN)(*P == '1');
  for (Ext = 0; (*P != 0) && (*P != ','); P++) {
  }

  for (P += (*P == ',') ? 1 : 0; ; P++) {
    if ((*P >= '0') && (*P <= '9')) {
      Ext = Ext * 16 + (UINT32)(*P - '0');
    } else if ((*P >= 'A') && (*P <= 'F')) {
      Ext = Ext * 16 + (UINT32)(*P - 'A' + 10);
    } else if ((*P >= 'a') && (*P <= 'f')) {
      Ext = Ext * 16 + (UINT32)(*P - 'a' + 10);
    } else if (*P != ' ') {
      break;
    }
  }

  if (!mImsTold && !Reg) {
    Log (C_WHITE, "  t+%4u IMS the modem says: not registered yet (%x)", Tms, Ext);
  }

  mImsTold = TRUE;
  if ((Reg != mImsReg) || (Reg && (Ext != mImsExt))) {
    if (Reg) {
      Log (C_GREEN, "  t+%4u *** IMS REGISTERED: voice %a, SMS %a (%x) ***", Tms, ((Ext & 1) != 0) ? "yes" : "no", ((Ext & 4) != 0) ? "yes" : "no", Ext);
    } else {
      Log (C_YELLOW, "  t+%4u IMS registration is gone", Tms);
    }
  }

  mImsReg = Reg;
  mImsExt = Ext;
}

/** 簡訊與 IMS 的通知。回傳 TRUE＝處理掉了，別的地方不用看（也不會印）。 **/
STATIC
BOOLEAN
SmsLine (
  IN CONST CHAR8  *L,
  IN UINT32       Tms
  )
{
  CONST CHAR8  *P;
  UINT32       Kind;
  UINT32       i;

  if (mCmtNext != 0) {
    Kind     = mCmtNext;
    mCmtNext = 0;
    if (SmsHex (L)) {
      if (Kind == 4) {
        return TRUE;
      }

      if (KpSmsSave (Kind, L)) {
        mSmsIn++;
        Log (C_GREEN, "  t+%4u *** SMS RECEIVED (%a), saved; the content is not shown here ***", Tms, (Kind == 1) ? "network" : (Kind == 2) ? "over IMS" : "from the card");
        mAckCs  += (Kind == 1) ? 1 : 0;
        mAckIms += (Kind == 2) ? 1 : 0;
      } else {
        Log (C_RED, "  t+%4u an SMS could not be saved", Tms);
      }

      return TRUE;
    }
  }

  if (AsciiStrnCmp (L, "+CMT:", 5) == 0) {
    mCmtNext = 1;
    return TRUE;
  }

  if (AsciiStrnCmp (L, "+EIMSCMT:", 9) == 0) {
    mCmtNext = 2;
    return TRUE;
  }

  if (AsciiStrnCmp (L, "+CMGR:", 6) == 0) {
    mCmtNext = 3;
    return TRUE;
  }

  if ((AsciiStrnCmp (L, "+CDS:", 5) == 0) || (AsciiStrnCmp (L, "+EIMSCDS:", 9) == 0)) {
    mCmtNext = 4;
    return TRUE;
  }

  if (AsciiStrnCmp (L, "+CMTI:", 6) == 0) {
    for (P = L; (*P != 0) && (*P != ','); P++) {
    }

    if ((*P == ',') && (mRdN < ARRAY_SIZE (mRdQ))) {
      for (P++; *P == ' '; P++) {
      }

      if ((*P >= '0') && (*P <= '9')) {
        i            = (UINT32)AsciiStrDecimalToUintn (P);
        mRdQ[mRdN++] = MIN (i, 999U);
      }
    }

    Log (C_WHITE, "  t+%4u SMS a message was put on the card, reading it", Tms);
    return TRUE;
  }

  if (AsciiStrnCmp (L, "+EIMSPDN: \"notify\",", 19) == 0) {
    for (P = L + 19; *P == ' '; P++) {
    }

    if ((*P >= '0') && (*P <= '9')) {
      i       = (UINT32)AsciiStrDecimalToUintn (P);
      mImsAid = MIN (i, 255U) + 1;
    }

    return FALSE;                             // 照常印
  }

  if (AsciiStrnCmp (L, "+CIREGU:", 8) == 0) {
    ImsReg (L + 8, Tms);
    return TRUE;
  }

  if (AsciiStrnCmp (L, "+CIREG:", 7) == 0) {
    for (P = L + 7; (*P != 0) && (*P != ','); P++) {
    }

    ImsReg ((*P == ',') ? P + 1 : P, Tms);
    return TRUE;
  }

  return FALSE;
}

/** 數據機自己把 IMS 的連線拉起來（或收掉）。 **/
STATIC
VOID
ImsInd (
  IN CONST UINT8  *P,
  IN UINT32       Len,
  IN UINT32       Tms
  )
{
  UINT32  If;
  UINT32  Act;
  UINT32  Ty;

  if (MpGet (P, Len, 0x0100, 1) != 0) {
    return;                                   // 短的那種：只是重設
  }

  Act = MpGet (P, Len, 0x0102, 99);
  Ty  = MpGet (P, Len, 0x0103, 99);
  If  = MpGet (P, Len, 0x0104, 0);
  Log (C_GREEN, "  t+%4u IMS the modem %a its own link %u (kind %u)", Tms, (Act == 1) ? "opened" : "closed", If, Ty);
  if ((Ty != 2) || (If == 0)) {
    return;
  }

  mImsUp   = (BOOLEAN)(Act == 1);
  mImsUpAt = MAX (Tms, 1);
  if (!mImsUp) {
    return;
  }

  mImsIf  = If;
  mImsQAt = Tms + 2000;
  if ((mEifCmd[0] != 0) && (If % 100 == mDpIf)) {
    mEifCmd[0] = 0;                           // 剛才把它當成我們的了：不要了，換成真正的那條
    mDpIp      = 0;
    if (mEifLock) {
      mEifLock = FALSE;
      mNetDown = TRUE;
      mKick    = TRUE;
      NetLink (FALSE, 0);
      Log (C_YELLOW, "  t+%4u IMS that link was taken for the data link, giving it back", Tms);
    }

    if ((mOthId != 0) && (mOthId != If)) {
      mDpIf = mOthId % 100;
      mDpIp = mOthIp;
      AsciiSPrint (mEifCmd, sizeof (mEifCmd), "AT+EIF=%u, \"ifst\", \"up\", %u", mOthId, mOthTy);
      mOthId = 0;
    }
  }
}

/** 數據機要一個沒用過的 SPI（IMS 加密連線的編號）。 **/
STATIC
VOID
ImsSpi (
  IN CONST UINT8  *M,
  IN CONST UINT8  *P,
  IN UINT32       Len,
  IN UINT32       Tms
  )
{
  STATIC UINT8   B[16 + 64];
  STATIC UINT32  Last = 0;
  UINT32         Lo;
  UINT32         Hi;
  UINT32         Spi;
  UINT32         N;

  Lo = MpGet (P, Len, 0x0106, 0x100);
  Hi = MpGet (P, Len, 0x0107, 0x0FFFFFFF);
  if (Hi < Lo) {
    Hi = Lo;
  }

  Spi = Lo + ((Hi - Lo == MAX_UINT32) ? KpRandom () : KpRandom () % (Hi - Lo + 1));
  if (Spi == Last) {
    Spi = (Spi == Hi) ? Lo : Spi + 1;
  }

  Last = Spi;
  ZeroMem (B, sizeof (B));
  CopyMem (B + 16, M, 16);                    // 表頭照抄：同一張 SIM、同一個交易編號
  N = MpNum (B + 16, 16, 0x0100, MpGet (P, Len, 0x0100, 0), 4);
  N = MpNum (B + 16, N, 0x0101, 0, 1);
  N = MpNum (B + 16, N, 0x8102, Spi, 4);
  B[16 + 10] = 0x06;
  B[16 + 11] = 0x83;
  B[16 + 14] = (UINT8)(N - 16);
  B[16 + 15] = 0;
  N         += 16;
  WriteUnaligned32 ((UINT32 *)(B + 4), N);
  WriteUnaligned32 ((UINT32 *)(B + 8), CH_MP_TX | ((UINT32)(mMpSeq & 0x7FFF) << 16) | BIT31);
  if (RingSend (&mKmCcism, AT_Q, B, N)) {
    mMpSeq++;
    mImsSpiN++;
  }

  Log (C_WHITE, "  t+%4u IMS the modem asked for a security number (%u so far), answered", Tms, mImsSpiN);
}

STATIC VOID  AtAgain (IN UINT32 Tms);

// ---------------------------------------------------------------- v0.9：電話（還沒有聲音）
//
// 撥號、來電、接聽、掛斷都是插隊的事。通話協定在數據機裡面跑；這裡只下指令、聽進度。
// 緊急號碼（110、112、119、911）一律不擋：沒註冊、沒有 SIM、射頻關著、指令通道沒回答，都照樣去撥，
// 手上有別的電話就先掛掉。只有使用者按下撥號才會撥；這裡不會自己撥任何號碼。
// 號碼一律不進記錄檔。

#define CALL_N          4U
#define CALL_POLL_MS    5000U
#define ECC_REG_MS      8000U                  // 射頻開了之後最多等這麼久的註冊
#define ECC_MAX_MS      30000U                 // 從按下撥號起最多等這麼久，就直接撥
#define ECC_CUT_MS      3000U                  // 前一個指令擋住：等這麼久就不等它了
#define CALL_BACK_MS    300000U                // 射頻本來是關的：講完留著這麼久，讓對方打得回來

typedef struct {
  BOOLEAN  Used;
  BOOLEAN  Seen;
  UINT8    Id;                                 // 0＝剛撥出去，數據機還沒給編號
  UINT8    Dir;                                // 1＝打進來
  UINT8    St;                                 // KMC_CALL_xxx
  UINT32   At;
  CHAR8    Num[KMC_NUM_MAX];
} CALL_REC;

STATIC CALL_REC  mCall[CALL_N];
STATIC BOOLEAN   mDialPend  = FALSE;
STATIC BOOLEAN   mDialEcc   = FALSE;           // 緊急號碼
STATIC BOOLEAN   mDialForce = FALSE;           // 三碼以下：任何狀態都要試
STATIC BOOLEAN   mDialPlain = FALSE;           // 緊急寫法被拒絕過：改用一般寫法再撥同一通
STATIC CHAR8     mDialNum[KMC_NUM_MAX];
STATIC UINT32    mDialAt    = 0;
STATIC BOOLEAN   mHangWant  = FALSE;
STATIC UINT32    mHangTry   = 0;
STATIC BOOLEAN   mAnsWant   = FALSE;
STATIC CHAR8     mTone[16];
STATIC UINT32    mToneN     = 0;
STATIC UINT32    mEaN       = 0;               // 數據機在問「這通來電要不要」
STATIC UINT32    mEaId[4];
STATIC UINT32    mEaSeq[4];
STATIC BOOLEAN   mEaNo[4];
STATIC UINT32    mClccAt    = 0;               // 什麼時候核對一次通話清單；0＝不用
STATIC UINT32    mCaSet     = 0;               // 設定做到第幾個
STATIC UINT32    mCaReq     = 0;               // 手機程式給的編號
STATIC UINT32    mCaRes     = KMC_CALL_NONE;   // 沒有通話時給程式看的結果
STATIC UINT32    mCaCause   = 0;
STATIC UINT32    mCaN       = 0;               // 每次有變化加 1
STATIC BOOLEAN   mRfOn      = FALSE;           // 數據機說射頻開好了
STATIC UINT32    mCaLast    = 0;               // 最後一次有通話的時間
STATIC BOOLEAN   mCaTook    = FALSE;           // 為了緊急號碼搶先進入待命

STATIC CONST CHAR8  *mCaSetCmd[] = { "ATS0=0", "AT+CCWA=1", "AT+ECPI=4294967295", "AT+CIREP=1", "AT+EVOCD=1", "AT+ECCP=1", "AT+EECCFC=1", "AT+EAIC=2" };

/** 有通話，或正要撥。 **/
STATIC
BOOLEAN
CallBusy (
  VOID
  )
{
  UINT32  i;

  for (i = 0; i < CALL_N; i++) {
    if (mCall[i].Used) {
      return TRUE;
    }
  }

  return mDialPend;
}

/** 記錄檔裡不放號碼，也不放按鍵。 **/
STATIC
CONST CHAR8 *
AtShow (
  IN UINT32  i
  )
{
  return (i == AtiCaDial) ? (mDialEcc ? "emergency call (ATDE or ATD)" : "call (ATD, number not shown)") : (i == AtiCaTone) ? "AT+VTS (key not shown)" : mAtCmd[i].Cmd;
}

STATIC
CALL_REC *
CallFind (
  IN UINT32  Id
  )
{
  UINT32  i;

  for (i = 0; i < CALL_N; i++) {
    if (mCall[i].Used && (mCall[i].Id == Id)) {
      return &mCall[i];
    }
  }

  return NULL;
}

STATIC
UINT32
CallCount (
  VOID
  )
{
  UINT32  i;
  UINT32  n;

  for (i = 0, n = 0; i < CALL_N; i++) {
    n += mCall[i].Used ? 1 : 0;
  }

  return n;
}

STATIC
VOID
CallEnd (
  IN OUT CALL_REC  *R,
  IN     UINT32    Cause,
  IN     UINT32    Tms
  )
{
  Log (C_CYAN, "  t+%4u CALL %u ended (cause %u)", Tms, R->Id, Cause);
  ZeroMem (R, sizeof (*R));
  mCaLast = MAX (Tms, 1);
  mCaN++;
  if (CallCount () == 0) {
    mCaRes    = KMC_CALL_ENDED;
    mCaCause  = Cause;
    mAnsWant  = FALSE;
    mHangWant = FALSE;
    mHangTry  = 0;
    mToneN    = 0;
  }
}

/** 全部清掉：射頻關了、服務停了。 **/
STATIC
VOID
CallClear (
  IN UINT32  Tms
  )
{
  UINT32  i;

  for (i = 0; i < CALL_N; i++) {
    if (mCall[i].Used) {
      CallEnd (&mCall[i], 0, Tms);
    }
  }

  mEaN      = 0;
  mHangWant = FALSE;
  mAnsWant  = FALSE;
  mToneN    = 0;
  mClccAt   = 0;
  mCaSet    = 0;
}

/** 新的一通，或更新一通的狀態。 **/
STATIC
VOID
CallSet (
  IN UINT32       Id,
  IN UINT32       Dir,
  IN UINT32       St,
  IN CONST CHAR8  *Num,
  IN UINT32       Tms
  )
{
  STATIC CONST CHAR8  *Nm[] = { "?", "waiting", "dialling", "ringing at the other side", "CONNECTED", "INCOMING", "on hold" };
  CALL_REC            *R;
  UINT32              i;

  R = CallFind (Id);
  if ((R == NULL) && (Dir == 0) && ((R = CallFind (0)) != NULL)) {
    R->Id = (UINT8)Id;                        // 剛撥出去的那通有編號了
  }

  for (i = 0; (R == NULL) && (i < CALL_N); i++) {
    if (!mCall[i].Used) {
      R = &mCall[i];
      ZeroMem (R, sizeof (*R));
      R->Used = TRUE;
      R->Id   = (UINT8)Id;
      R->Dir  = (UINT8)Dir;
      R->At   = Tms;
    }
  }

  if (R == NULL) {
    return;
  }

  if ((R->Num[0] == 0) && (Num != NULL) && (Num[0] != 0)) {
    AsciiStrnCpyS (R->Num, sizeof (R->Num), Num, sizeof (R->Num) - 1);
  }

  if (R->St != St) {
    R->St = (UINT8)St;
    R->At = Tms;
    mCaN++;
    Log (C_GREEN, "  t+%4u *** CALL %u %a ***", Tms, Id, Nm[MIN (St, 6U)]);
  }

  mCaLast = MAX (Tms, 1);
}

/** 把一行切成欄位；引號裡的逗號不算。就地改。 **/
STATIC
UINT32
CallSplit (
  IN OUT CHAR8  *S,
  OUT    CHAR8  **F,
  IN     UINT32 Max
  )
{
  UINT32   n;
  BOOLEAN  Q;
  CHAR8    *W;

  for (n = 0; n < Max; ) {
    while (*S == ' ') {
      S++;
    }

    F[n++] = S;
    for (Q = FALSE, W = S; (*S != 0) && (Q || (*S != ',')); S++) {
      if (*S == '"') {
        Q = (BOOLEAN)!Q;
      } else {
        *W++ = *S;
      }
    }

    if (*S == 0) {
      *W = 0;
      break;
    }

    S++;                                      // 先跳過逗號，*W 可能就是它
    *W = 0;
  }

  return n;
}

/** 只留撥號用的字；有別的字就當成沒有號碼。 **/
STATIC
CONST CHAR8 *
CallNum (
  IN CONST CHAR8  *N
  )
{
  UINT32  i;

  for (i = 0; N[i] != 0; i++) {
    if (!(((N[i] >= '0') && (N[i] <= '9')) || (N[i] == '+') || (N[i] == '*') || (N[i] == '#'))) {
      return "";
    }
  }

  return N;
}

STATIC
UINT32
CallInt (
  IN CONST CHAR8  *S
  )
{
  UINT32  V;
  UINT32  n;

  for (V = 0, n = 0; (*S >= '0') && (*S <= '9') && (n < 9); S++, n++) {
    V = V * 10 + (UINT32)(*S - '0');
  }

  return (n == 0) ? MAX_UINT32 : V;
}

/** 電話的通知與通話清單。回傳 TRUE＝處理掉了（號碼不會被印出來）。 **/
STATIC
BOOLEAN
CallLine (
  IN CONST CHAR8  *L,
  IN UINT32       Tms
  )
{
  STATIC CHAR8  B[256];
  CHAR8         *F[12];
  CALL_REC      *R;
  UINT32        n;
  UINT32        Id;
  UINT32        Ty;
  UINT32        i;
  UINT32        Cause;

  if ((AsciiStrCmp (L, "RING") == 0) || (AsciiStrnCmp (L, "+CRING:", 7) == 0)) {
    mClccAt = (mClccAt == 0) ? Tms + 300 : mClccAt;
    return TRUE;
  }

  if ((AsciiStrnCmp (L, "+ECPI:", 6) != 0) && (AsciiStrnCmp (L, "+EAIC:", 6) != 0) && (AsciiStrnCmp (L, "+CLCC:", 6) != 0)) {
    return FALSE;
  }

  ZeroMem (F, sizeof (F));
  AsciiStrnCpyS (B, sizeof (B), L + 6, sizeof (B) - 1);
  n  = CallSplit (B, F, ARRAY_SIZE (F));
  Id = CallInt (F[0]);
  if ((n < 2) || (Id > 99)) {
    return TRUE;
  }

  if (L[2] == 'A') {                          // EAIC (L[1]='E', L[2]='A')：編號,號碼,種類,模式,序號
    i = (n >= 5) ? CallInt (F[4]) : MAX_UINT32;
    if ((i == MAX_UINT32) || (i > 255)) {
      Log (C_YELLOW, "  t+%4u CALL an incoming call notice could not be read (%u fields)", Tms, n);
      return TRUE;
    }

    if (mEaN < ARRAY_SIZE (mEaId)) {
      mEaId[mEaN]  = Id;
      mEaSeq[mEaN] = i;
      mEaNo[mEaN]  = (BOOLEAN)(CallBusy () && (CallFind (Id) == NULL));
      if (!mEaNo[mEaN]) {
        CallSet (Id, 1, KMC_CALL_INCOMING, CallNum (F[1]), Tms);
      }

      mEaN++;
    }

    return TRUE;
  }

  if (L[1] == 'C') {                          // CLCC：編號,方向,狀態,模式,多方,號碼
    if (!mAtOpen || (mAtIdx != AtiCaList) || (n < 5)) {
      return TRUE;
    }

    AsciiStrCpyS (mAtVal[mAtIdx], AT_VAL_MAX, "calls listed (not shown)");
    Ty = CallInt (F[2]);
    if ((Ty > 5) || (CallInt (F[1]) > 1)) {
      return TRUE;
    }

    CallSet (Id, CallInt (F[1]), (Ty == 0) ? KMC_CALL_ACTIVE : (Ty == 1) ? KMC_CALL_HELD : (Ty == 2) ? KMC_CALL_DIALING : (Ty == 3) ? KMC_CALL_ALERTING : KMC_CALL_INCOMING, (n > 5) ? CallNum (F[5]) : "", Tms);
    R = CallFind (Id);
    if (R != NULL) {
      R->Seen = TRUE;
    }

    return TRUE;
  }

  // ECPI：編號,種類,回鈴,通道,方向,模式,號碼,型式,別名,原因
  Ty    = CallInt (F[1]);
  Cause = (n >= 10) ? CallInt (F[9]) : 0;
  Cause = (Cause == MAX_UINT32) ? 0 : Cause;
  Log (C_WHITE, "  t+%4u CALL %u progress %u (direction %a, mode %a)", Tms, Id, Ty, ((n > 4) && (CallInt (F[4]) <= 1)) ? F[4] : "-", ((n > 5) && (CallInt (F[5]) < 1000)) ? F[5] : "-");
  R       = CallFind (Id);
  mClccAt = Tms + 300;
  switch (Ty) {
    case 130:
      CallSet (Id, 0, KMC_CALL_DIALING, NULL, Tms);
      break;
    case 0:
      if ((R == NULL) || (R->Dir == 1)) {
        CallSet (Id, 1, KMC_CALL_INCOMING, (n > 6) ? CallNum (F[6]) : "", Tms);
      }

      break;
    case 2:
      if ((R == NULL) || (R->Dir == 0)) {
        CallSet (Id, 0, KMC_CALL_ALERTING, NULL, Tms);
      }

      break;
    case 6:
    case 132:
      CallSet (Id, (R != NULL) ? R->Dir : 0, KMC_CALL_ACTIVE, NULL, Tms);
      break;
    case 131:
      if (R != NULL) {
        CallSet (Id, R->Dir, KMC_CALL_HELD, NULL, Tms);
      }

      break;
    case 133:
      R = ((R != NULL) || ((n > 4) && (F[4][0] == '1'))) ? R : CallFind (0);
      if (R != NULL) {
        CallEnd (R, Cause, Tms);
      }

      break;
    default:
      break;
  }

  return TRUE;
}

/** 放掉正在等的指令（它的回答晚點來也認得出來）。 **/
STATIC
VOID
AtDrop (
  IN UINT32  Tms
  )
{
  BOOLEAN  Task;

  if (mAtOpen) {
    Log (C_YELLOW, "  t+%4u AT not waiting for %a any longer", Tms, AtShow (mAtIdx));
    mAtSt[mAtIdx] = AT_ST_TMO;
    mAtStray     += (AtIsMp (mAtIdx) || (mAtIdx == AtiData)) ? 0 : 1;
  }

  Task = mTask;
  SmsAbort (Tms);                             // 會把 mTask 清掉
  mAtOpen = FALSE;
  mAtHold = 0;
  mAtTry  = 0;
  if (Task) {
    mAtIdx    = mTaskIdx;
    mAtNextAt = MAX (mTaskAt, Tms);
  }
}

/** 手機程式交代的事。每一圈都看，不管現在是什麼狀態。 **/
STATIC
VOID
CallTake (
  IN UINT32  Tms
  )
{
  UINT32  Id;
  UINT32  Act;
  CHAR8   N[KMC_NUM_MAX];
  UINT32  i;
  UINT32  Len;

  if (!KpCallTake (&Id, &Act, N)) {
    return;
  }

  Len = (UINT32)AsciiStrLen (N);
  if (Act == KMC_ACT_HANGUP) {
    if (mDialPend) {
      mDialPend = FALSE;                      // 還沒送出去的就不撥了
      mCaRes    = KMC_CALL_ENDED;
      mCaCause  = 0;
      mCaN++;
      Log (C_CYAN, "  t+%4u CALL cancelled before it was dialled", Tms);
    }

    mHangWant = (BOOLEAN)(CallCount () != 0);
    mHangTry  = 0;
    mAnsWant  = FALSE;
  } else if (Act == KMC_ACT_ANSWER) {
    for (i = 0; i < CALL_N; i++) {
      mAnsWant = (BOOLEAN)(mAnsWant || (mCall[i].Used && (mCall[i].St == KMC_CALL_INCOMING)));
    }
  } else if (Act == KMC_ACT_TONE) {
    if (mToneN < ARRAY_SIZE (mTone)) {
      mTone[mToneN++] = N[0];
    }
  } else if (Act == KMC_ACT_DIAL) {
    mCaReq = Id;
    mCaN++;
    if (!KmcIsEcc (N) && CallBusy ()) {
      return;                                 // 已經有一通：程式那邊看得到
    }

    for (i = 0; i < CALL_N; i++) {            // 同一個緊急號碼按了兩次：不要把正在撥的那通掛掉
      if (mCall[i].Used && (mCall[i].Dir == 0) && (mCall[i].St != KMC_CALL_HELD) && (AsciiStrCmp (mCall[i].Num, N) == 0)) {
        return;
      }
    }

    if (mDialPend && (AsciiStrCmp (mDialNum, N) == 0)) {
      return;
    }

    if ((Len > 3) && (!mKmKeep || mAtDead || ((mReg4 != 1) && (mReg4 != 5)))) {
      mCaRes   = KMC_CALL_NO_NET;
      mCaCause = 0;
      Log (C_YELLOW, "  t+%4u CALL not dialled: no network", Tms);
      return;
    }

    AsciiStrCpyS (mDialNum, sizeof (mDialNum), N);
    mDialEcc   = KmcIsEcc (N);
    mDialForce = (BOOLEAN)(Len <= 3);
    mDialPlain = FALSE;
    mDialPend  = TRUE;
    mDialAt    = MAX (Tms, 1);
    mCaRes     = KMC_CALL_WAIT;
    mCaCause   = 0;
    mAnsWant   = FALSE;
    mHangWant  = (BOOLEAN)(CallCount () != 0);   // 只有緊急號碼會走到這裡還有別通
    mHangTry   = 0;
    Log (C_CYAN, "  t+%4u CALL asked for by the user%a", Tms, mDialEcc ? " (EMERGENCY number)" : "");
  }
}

/** 緊急號碼：還沒進入待命就搶先進去。 **/
STATIC
VOID
CallForce (
  IN UINT32  Tms
  )
{
  BOOLEAN  Late;

  if (!mDialPend || !mDialForce || mKmStop) {
    return;
  }

  Late = (BOOLEAN)(Tms >= mDialAt + ECC_MAX_MS);
  if (mKmKeep) {
    if (mAtOpen && (mAtIdx != AtiCaDial) && (Tms >= mDialAt + ECC_CUT_MS) && (Tms >= mAtSentAt + ECC_CUT_MS)) {
      AtDrop (Tms);
    }

    return;
  }

  if (mAtDone) {
    if (!mRfOn && !Late) {
      Log (C_CYAN, "  t+%4u CALL the radio is off, switching it on for the emergency call", Tms);
      AtAgain (Tms);
      return;
    }
  } else if (mAtHurry) {
    return;                                   // 正在關射頻：關完再從頭開（上面那段）
  } else if (!Late) {
    if (!mRfOn || ((mAtIdx < AtiEer) && !((mReg4 == 1) || (mReg4 == 5)) && ((mRd[mRound].OnAt == 0) || (Tms < mRd[mRound].OnAt + ECC_REG_MS)))) {
      return;                                 // 照正常順序走最快；等它註冊或等滿時間
    }

    if (mAtOpen && (Tms < mAtSentAt + ECC_CUT_MS)) {
      return;
    }
  }

  AtDrop (Tms);
  Log (C_YELLOW, "  t+%4u CALL the emergency call goes first, the data link comes later", Tms);
  mAtDone   = FALSE;
  mAtDead   = FALSE;
  mAtMissed = 0;
  mKmKeep   = TRUE;
  mCaTook   = TRUE;
  mKeepAt   = MAX (Tms, 1);
  mOpening  = FALSE;
  mNetDown  = (BOOLEAN)!(mEifLock && (mAtSt[AtiIfUp] == AT_ST_OK) && (mDpIp != 0));
  mKick     = FALSE;
  mReAt     = Tms + 15000;
  mAtIdx    = AtiCsq;
  mAtNextAt = Tms + 2000;
  if (!mNetDown && (mKmMode >= 2)) {
    NetLink (TRUE, Tms);
  }
}

/** 電話的事排第一。回傳 AtiMax＝沒有。 **/
STATIC
UINT32
CallPick (
  IN UINT32  Tms
  )
{
  CALL_REC  *R;
  UINT32    i;

  if (mEaN != 0) {
    AsciiSPrint (mCaCmd, sizeof (mCaCmd), "AT+EAIC=%u,%u,%u", mEaNo[0] ? 1 : 0, mEaId[0], mEaSeq[0]);
    Log (C_CYAN, "  t+%4u CALL %u from outside: %a", Tms, mEaId[0], mEaNo[0] ? "busy, refused" : "let it ring");
    for (i = 1; i < mEaN; i++) {
      mEaId[i - 1]  = mEaId[i];
      mEaSeq[i - 1] = mEaSeq[i];
      mEaNo[i - 1]  = mEaNo[i];
    }

    mEaN--;
    return AtiCaOk;
  }

  if (mHangWant) {
    for (i = 0, R = NULL; i < CALL_N; i++) {
      R = mCall[i].Used ? &mCall[i] : R;
    }

    if ((R == NULL) || (mHangTry >= 3)) {
      mHangWant = FALSE;
    } else {
      if ((mHangTry == 0) && (CallCount () == 1) && (R->Id != 0) && (R->Id <= 9)) {
        AsciiSPrint (mCaCmd, sizeof (mCaCmd), "AT+CHLD=1%u", R->Id);
      } else {
        AsciiSPrint (mCaCmd, sizeof (mCaCmd), "%a", (mHangTry == 1) ? "AT+CHUP" : "AT+CHLD=6");
      }

      mHangTry++;
      return AtiCaHang;
    }
  }

  if (mDialPend && ((CallCount () == 0) || (Tms >= mDialAt + 4000))) {   // 前一通剛掛：等它真的結束，不然數據機可能不收
    mDialPend = FALSE;
    for (i = 0; i < CALL_N; i++) {            // 緊急號碼：掛不掉的也不等了
      if (mCall[i].Used) {
        CallEnd (&mCall[i], 0, Tms);
      }
    }

    AsciiSPrint (mCaCmd, sizeof (mCaCmd), "ATD%a%a;", (mDialEcc && !mDialPlain) ? "E" : "", mDialNum);
    R       = &mCall[0];
    R->Used = TRUE;
    R->Id   = 0;
    R->Dir  = 0;
    R->St   = KMC_CALL_DIALING;
    R->At   = Tms;
    AsciiStrCpyS (R->Num, sizeof (R->Num), mDialNum);
    mCaLast = MAX (Tms, 1);
    mCaN++;
    return AtiCaDial;
  }

  if (mAnsWant) {
    mAnsWant = FALSE;
    return AtiCaAns;
  }

  if (mToneN != 0) {
    AsciiSPrint (mCaCmd, sizeof (mCaCmd), "AT+VTS=%c", mTone[0]);
    mToneN--;
    CopyMem (mTone, mTone + 1, mToneN);
    return AtiCaTone;
  }

  if (((CallCount () != 0) && (Tms >= mClccAt)) || ((mClccAt != 0) && (Tms >= mClccAt))) {
    for (i = 0; i < CALL_N; i++) {
      mCall[i].Seen = FALSE;
    }

    mClccAt = Tms + CALL_POLL_MS;
    return AtiCaList;
  }

  return AtiMax;
}

/** 電話的指令有結果了。 **/
STATIC
VOID
CallDone (
  IN UINT32  Was,
  IN UINT32  St,
  IN UINT32  Tms
  )
{
  CALL_REC     *R;
  CONST CHAR8  *P;
  UINT32       i;

  if (Was == AtiCaSet) {
    mCaSet++;
    return;
  }

  if (Was == AtiCaDial) {
    mClccAt = Tms + 500;
    R       = CallFind (0);
    if (St == AT_ST_OK) {
      Log (C_GREEN, "  t+%4u CALL the modem took the call", Tms);
    } else if ((St == AT_ST_ERR) || (St == AT_ST_NOTX)) {
      if (R == NULL) {
        return;                               // 已經有編號：結束由進度通知或清單決定
      }

      if (mDialEcc && !mDialPlain && !mDialPend) {
        ZeroMem (R, sizeof (*R));             // 同一次按下：換一種寫法，不多撥
        mDialPlain = TRUE;
        mDialPend  = TRUE;
        Log (C_YELLOW, "  t+%4u CALL the emergency form was refused, dialling the plain way", Tms);
        return;
      }

      for (P = mAtVal[Was]; (*P != 0) && ((*P < '0') || (*P > '9')); P++) {
      }

      CallEnd (R, (*P == 0) ? 0 : CallInt (P), Tms);
      mCaRes = KMC_CALL_REFUSED;
      Log (C_YELLOW, "  t+%4u CALL refused: %a", Tms, mAtVal[Was]);
    }

    return;
  }

  if (Was == AtiCaHang) {
    if (St != AT_ST_ERR) {
      mHangWant = FALSE;                      // 沒回答的也別重複；清單會說還在不在
    }

    mClccAt = Tms + 500;
    return;
  }

  if (Was == AtiCaAns) {
    Log ((St == AT_ST_OK) ? C_GREEN : C_YELLOW, "  t+%4u CALL answering: %a", Tms, (St == AT_ST_OK) ? "OK" : "not accepted");
    mClccAt = Tms + 300;
    return;
  }

  if ((Was == AtiCaList) && (St == AT_ST_OK)) {
    for (i = 0; i < CALL_N; i++) {            // 清單上沒有的就是結束了
      R = &mCall[i];
      if (R->Used && !R->Seen && (Tms >= R->At + ((R->Id == 0) ? 8000U : 2500U))) {
        CallEnd (R, 0, Tms);
      }
    }

    mClccAt = (CallCount () != 0) ? Tms + CALL_POLL_MS : 0;
  }
}

/** 有沒有插隊的事要做；有就把 mAtIdx 換成它。 **/
STATIC
BOOLEAN
TaskPick (
  IN UINT32  Tms
  )
{
  UINT32  Id;
  UINT32  Ix;
  UINT32  n;
  BOOLEAN Reg;

  if ((mAtDead || (mAtMissed >= 2)) && !(mDialPend && mDialForce)) {
    return FALSE;                             // 指令通道沒回答：先讓定時的問題確認它還活著（緊急號碼照樣送）
  }

  Reg = (BOOLEAN)((mReg4 == 1) || (mReg4 == 5));
  Ix  = CallPick (Tms);
  if (Ix != AtiMax) {
  } else if (mAckIms != 0) {
    Ix = AtiSmAckI;
  } else if (mAckCs != 0) {
    Ix = AtiSmAck0;                           // v0.7：「=1」那種寫法，數據機會等我們打內容，整條通道就卡住
  } else if (mOpening) {
    return FALSE;                             // 正在重開數據連線：別的等一下
  } else if (mImsAid != 0) {
    AsciiSPrint (mImCfCmd, sizeof (mImCfCmd), "AT+EIMSPDN= \"confirm\",%u,0", mImsAid - 1);
    mImsAid = 0;
    Ix      = AtiImCf;
  } else if (mRdN != 0) {
    AsciiSPrint (mSmRdCmd, sizeof (mSmRdCmd), "AT+CMGR=%u", mRdQ[0]);
    mRdN--;
    CopyMem (mRdQ, mRdQ + 1, mRdN * sizeof (mRdQ[0]));
    Ix = AtiSmRd;
  } else if ((mSmsSt < 2) && (Tms >= mKeepAt + 2000) && (Tms >= mSmsAt)) {
    Ix = (mSmsSt == 0) ? AtiSmF : ((mSmsTry & 1) != 0) ? AtiSmN2 : AtiSmN;
  } else if ((mTxRes != KMC_TX_SENDING) && (((mSmsSt == 2) && Reg) || (mSmsSt == 3)) && KpSmsTake (&Id, &n, mTxHex)) {
    mTxId  = Id;
    mTxErr = 0;
    if ((mSmsSt != 2) || !Reg) {
      mTxRes = KMC_TX_FAILED;
      Log (C_YELLOW, "  t+%4u SMS not sent: %a", Tms, Reg ? "the SMS service is not ready" : "no network");
    } else {
      mTxRes = KMC_TX_SENDING;
      AsciiSPrint (mSmTxCmd, sizeof (mSmTxCmd), "AT+CMGS=%u", n);
      Ix = AtiSmTx;
    }
  } else if ((mCaSet < ARRAY_SIZE (mCaSetCmd)) && (mSmsSt >= 2) && !CallBusy ()) {
    mAtCmd[AtiCaSet].Cmd = mCaSetCmd[mCaSet];
    Ix = AtiCaSet;
  } else if (mImsSet && !mImsKill && (Tms >= mKeepAt + 4000) && (Tms >= mImsQAt)) {
    mImsQAt = Tms + (mImsReg ? 60000U : 10000U);
    Ix      = AtiImQ;
  } else if (mImsSet && !mImsReg && mImsUp && (mImIfCmd[0] == 0) && (mOthId == mImsIf) && (mOthId != 0) && (Tms >= mImsUpAt + IMS_IF_MS)) {
    AsciiSPrint (mImIfCmd, sizeof (mImIfCmd), "AT+EIF=%u, \"ifst\", \"up\", %u", mOthId, mOthTy);
    Ix = AtiImIf;
  } else if (mImsSet && !mImsKill && !mImsReg && !mImsUp && !mImsOnce && Reg && (mTxRes != KMC_TX_SENDING) && (Tms >= mKeepAt + IMS_WAIT_MS) && !KpSmsBusy () && !CallBusy () && (mKmMode >= 2)) {
    mImsOnce = TRUE;
    mImsMap  = TRUE;
    mKmCycle = TRUE;                          // 換第二種給法，只有開射頻時看
    Log (C_CYAN, "  t+%4u IMS the modem opened no link of its own in %u s: trying the second way, radio off and on once (4G comes back by itself)", Tms, IMS_WAIT_MS / 1000);
    return FALSE;
  }

  if (Ix == AtiMax) {
    return FALSE;
  }

  mTaskIdx = mAtIdx;
  mTaskAt  = mAtNextAt;
  mAtIdx   = Ix;
  return TRUE;
}

/** 插隊的事有結果了。 **/
STATIC
VOID
TaskDone (
  IN UINT32  Was,
  IN UINT32  St,
  IN UINT32  Tms
  )
{
  CONST CHAR8  *P;

  if ((Was >= AtiCaSet) && (Was <= AtiCaList)) {
    CallDone (Was, St, Tms);
  } else if ((Was == AtiSmAck) || (Was == AtiSmAck0)) {
    mAckCs--;
  } else if (Was == AtiSmAckI) {
    mAckIms--;
  } else if (Was == AtiSmF) {
    if (St == AT_ST_OK) {
      mSmsSt  = 1;
      mSmsTry = 0;
    } else {
      mSmsSt = (++mSmsTry >= SMS_TRIES) ? 3 : 0;
      mSmsAt = Tms + 10000;
    }
  } else if ((Was == AtiSmN) || (Was == AtiSmN2)) {
    if (St == AT_ST_OK) {
      mSmsSt = 2;
      Log (C_GREEN, "  t+%4u *** SMS READY ***", Tms);
    } else {
      mSmsSt = (++mSmsTry >= SMS_TRIES) ? 3 : 1;
      mSmsAt = Tms + 5000;
    }
  } else if (Was == AtiSmTx) {
    if (St == AT_ST_OK) {
      mTxRes = KMC_TX_SENT;
      mSmsOut++;
      Log (C_GREEN, "  t+%4u *** SMS SENT: the network took it ***", Tms);
    } else if (St == AT_ST_ERR) {
      mTxRes = KMC_TX_FAILED;
      for (P = mAtVal[Was]; (*P != 0) && ((*P < '0') || (*P > '9')); P++) {
      }

      mTxErr = (*P == 0) ? 0 : (UINT32)AsciiStrDecimalToUintn (P);
      Log (C_YELLOW, "  t+%4u SMS refused: %a", Tms, mAtVal[Was]);
    } else {
      if (mSmTxSt == 1) {
        AtRaw ("", 0, 0x1B);                  // 沒等到提示：取消，免得下一個指令變成簡訊內容
      }

      mTxRes = (mSmTxSt == 2) ? KMC_TX_UNKNOWN : KMC_TX_FAILED;
      Log (C_YELLOW, "  t+%4u SMS no answer: %a", Tms, (mSmTxSt == 2) ? "it may have been sent or not" : "the modem did not ask for the text");
    }

    mSmTxSt = 0;
    ZeroMem (mTxHex, sizeof (mTxHex));
  }
}

/** 通話給程式看的部分：來電優先，其次通話中。 **/
STATIC
VOID
CallPush (
  OUT KMC_STATUS  *S
  )
{
  CALL_REC  *R;
  UINT32    i;

  for (i = 0, R = NULL; i < CALL_N; i++) {
    if (mCall[i].Used && ((R == NULL) || (mCall[i].St == KMC_CALL_INCOMING) || ((mCall[i].St == KMC_CALL_ACTIVE) && (R->St != KMC_CALL_INCOMING)))) {
      R = &mCall[i];
    }
  }

  S->CallReq   = mCaReq;
  S->CallSeq   = mCaN;
  S->CallN     = CallCount ();
  S->CallReady = (mCaSet >= ARRAY_SIZE (mCaSetCmd)) ? 1 : 0;
  if (mDialPend) {
    S->Call = KMC_CALL_WAIT;
    AsciiStrCpyS (S->CallNum, sizeof (S->CallNum), mDialNum);
  } else if (R != NULL) {
    S->Call    = R->St;
    S->CallDir = R->Dir;
    AsciiStrCpyS (S->CallNum, sizeof (S->CallNum), R->Num);
  } else {
    S->Call      = mCaRes;
    S->CallCause = mCaCause;
  }
}

/** 給手機上的程式看的狀態。 **/
STATIC
VOID
CtlPush (
  IN UINT32  Tms
  )
{
  KMC_STATUS  S;

  if ((mCtlAt != 0) && (Tms < mCtlAt + 100)) {
    return;
  }

  mCtlAt = MAX (Tms, 1);
  ZeroMem (&S, sizeof (S));
  S.Size      = sizeof (S);
  S.Service   = 1;
  S.Reg4      = mReg4;
  S.Link      = mNetUp ? 1 : 0;
  S.Signal    = mSigBest;
  S.Sms       = mSmsSt;
  S.Ims       = mImsReg ? 3 : (!mImsWant || mImsKill) ? 0 : mImsUp ? 2 : 1;
  S.ImsExt    = mImsExt;
  S.SmsIn     = mSmsIn;
  S.TxId      = mTxId;
  S.TxResult  = mTxRes;
  S.TxError   = mTxErr;
  CallPush (&S);
  KpCtlStatus (&S);
}


/** 重新開連線沒成：下一次晚一點；一直不成就把射頻關掉重來。 **/
STATIC
VOID
KmReFail (
  IN UINT32  Tms
  )
{
  mOpening = FALSE;
  mReTry++;
  mReAt = Tms + MIN (60000U, 2000U << MIN (mReTry, 5U));
  if ((mReTry >= KM_RETRY_MAX) && !CallBusy ()) {
    Log (C_YELLOW, "  t+%4u KM could not open the link %u times in a row, restarting the radio", Tms, mReTry);
    mKmCycle = TRUE;
  }
}

/** 留在網路上的時候：訊號 → 註冊狀態 → 連線，問完隔一段再問；連線被網路收掉就再開。連續 3 個沒回答就隔久一點。 **/
STATIC
VOID
KmKeep (
  IN UINT32  Was,
  IN UINT32  St,
  IN UINT32  Tms
  )
{
  BOOLEAN  Reg;

  if ((Was == AtiLte) && (St == AT_ST_OK)) {
    if ((mReg4 == 1) || (mReg4 == 5)) {
      if (mKmLost != 0) {
        Log (C_GREEN, "  t+%4u KM back on the network after %u s", Tms, (Tms - mKmLost) / 1000);
        KpState (mNetUp ? "on 4G, Windows can use it" : "on 4G again, opening the link");
      }

      mKmLost = 0;
    } else if (mKmLost == 0) {
      mKmLost = MAX (Tms, 1);
      Log (C_YELLOW, "  t+%4u KM the network is gone (state %u)", Tms, mReg4);
      KpState ("4G signal lost, modem is searching");
    }
  }

  Reg = (BOOLEAN)((mReg4 == 1) || (mReg4 == 5));
  if (mAtMissed >= 3) {
    Log (C_YELLOW, "  t+%4u KM the command channel no longer answers", Tms);
    KpState (mNetUp ? "on 4G, Windows can use it, command channel stuck" : "command channel stuck");
    mAtMissed = 0;
    mOpening  = FALSE;
    mAtIdx    = AtiCsq;
    mAtNextAt = Tms + 2 * KM_KEEP_MS;
    return;
  }

  if (Was == AtiIfUp) {
    if (St == AT_ST_OK) {
      mOpening = FALSE;
      if (mEifLock && (mDpIp != 0)) {         // 確認途中沒有又斷掉
        mNetDown = FALSE;
        mReTry   = 0;
        mAgainN  = 0;
        NetLink (TRUE, Tms);
      } else if (mEifLock) {
        mNetDown = FALSE;                     // 只給 IPv6：一直重開也不會變
        Log (C_YELLOW, "  t+%4u KM the operator gave no IPv4 address, Windows cannot use this link", Tms);
        KpState ("on 4G, but no IPv4 address");
      }
    } else {
      mEifLock = FALSE;
      KmReFail (Tms);
    }
  } else if (Was == AtiEap) {
    if (St == AT_ST_OK) {
      mAtIdx    = AtiIfUp;                    // 等位址通知
      mAtNextAt = Tms + DATA_WAIT_MS;
      return;
    }

    KmReFail (Tms);
  } else if (Was == AtiPdpQ) {
    mAtIdx    = ((St == AT_ST_OK) && !mCtx1) ? AtiPdpF : AtiEap;
    mAtNextAt = Tms;
    return;
  } else if (Was == AtiPdpF) {
    mAtIdx    = AtiEap;
    mAtNextAt = Tms;
    return;
  } else if ((Was == AtiAct2) && mOpening) {
    KmReFail (Tms);                           // 說開好了，卻沒有位址通知
  }

  if (mNetDown && Reg && (Was == AtiLte) && (St == AT_ST_OK) && (Tms >= mReAt) && (mKmMode >= 2) && !(mCaTook && CallBusy ())) {
    mOpening  = TRUE;
    mReN++;
    Log (C_CYAN, "  t+%4u KM opening the data link again (number %u)", Tms, mReN);
    KpState ("the network closed the link, opening it again");
    mAtIdx    = AtiPdpQ;
    mAtNextAt = Tms;
    return;
  }

  if (mNetDown) {
    mAtIdx    = AtiLte;
    mAtNextAt = MAX (Tms + 2000, Reg ? mReAt : Tms + 5000);
    return;
  }

  mAtIdx    = (Was == AtiCsq) ? AtiLte : (Was == AtiLte) ? AtiAct2 : AtiCsq;
  mAtNextAt = Tms + ((mAtIdx == AtiCsq) ? KM_KEEP_MS : 0);
}

/** 目前這一步有了結果：決定下一步。 **/
STATIC
VOID
AtNext (
  IN UINT32  St,
  IN UINT32  Tms
  )
{
  UINT32       Was;
  UINT32       V;
  UINTN        k;
  RD_INFO      *Rd;
  CONST CHAR8  *P;

  Was           = mAtIdx;
  Rd            = &mRd[mRound];
  if ((Was == AtiEon) || (Was == AtiEon0) || (Was == AtiOn) || (Was == AtiOnM)) {
    mRfOn = (BOOLEAN)(mRfOn || (St == AT_ST_OK));
  } else if ((Was == AtiEoffW) || (Was == AtiEoffR) || (Was == AtiOffR) || (Was == AtiOff) || (Was == AtiOffM)) {
    mRfOn = FALSE;
  }

  mAtSt[mAtIdx] = (UINT8)St;
  mAtMissed     = (St == AT_ST_TMO) ? mAtMissed + 1 : 0;
  mAtOpen       = FALSE;
  mAtHold       = 0;
  mAtTry        = 0;
  mAtNextAt     = Tms;

  // v0.38：註冊之後一個查詢等不到回答，後面排隊的 AT 也不會有回答（md37：AT+ECNCFG?）→ 有 MIPC 就只走 MIPC
  if ((St == AT_ST_TMO) && !AtIsMp (Was) && mAtSetSent && ((Rd->RegAt != 0) || (mAtMissed >= 3) || (Was == AtiOff) || ((mRd[1].OnAt != 0) && (Was < AtiEon0)) || (Was == AtiRdp)) && (mAtSt[AtiMo] == AT_ST_OK) && !mAtDead) {
    mAtDead = TRUE;
    Log (C_YELLOW, "  t+%4u AT channel is stuck, going on over MIPC only", Tms);
  }

  if (AtIsUp (Was) || AtIsAtUp (Was)) {
    P = mAtVal[Was];
    k = AsciiStrLen (Rd->Up);
    AsciiSPrint (Rd->Up + k, sizeof (Rd->Up) - k, "%a%a %a", (k != 0) ? ", " : "", (Was == AtiMact4) ? "MIPC" : (Was == AtiUp1) ? "CGACT1" : (Was == AtiUp0) ? "CGACT0" : (Was == AtiEap) ? "EAPNACT" : "EAPNACT-long",
      (St == AT_ST_OK) ? "OK" : (St == AT_ST_TMO) ? "silent" : (AsciiStrStr (P, "0x") != NULL) ? AsciiStrStr (P, "0x") : (AsciiStrnCmp (P, "+CME ERROR: ", 12) == 0) ? P + 12 : "error");
    k = AsciiStrLen (Rd->Up);
    if ((k != 0) && (Rd->Up[k - 1] == ')')) {
      Rd->Up[k - 1] = 0;
    }
  }

  if (St == AT_ST_OK) {
    P = mAtVal[Was];
    if ((Was == AtiLte) || (Was == AtiNr)) {
      V = AtStat (P);
      if (Was == AtiLte) {
        mReg4 = V;
      } else {
        mReg5 = V;
      }

      if ((Rd->RegAt == 0) && ((V == 1) || (V == 5))) {
        Rd->RegAt = Tms;
        if (mRegAt == 0) {
          mRegAt = Tms;
        }

        Log (C_GREEN, "  t+%4u *** REGISTERED on the %a network, %u ms after the radio went on (round %c) ***", Tms, (Was == AtiLte) ? "4G" : "5G", Tms - Rd->OnAt, 'A' + mRound - 1);
      }
    } else if ((Was == AtiCsq) && (AsciiStrnCmp (P, "+CSQ: ", 6) == 0)) {
      V = (UINT32)AsciiStrDecimalToUintn (P + 6);
      if (V <= 31) {
        mSigBest = MAX (mSigBest, V + 1);
      }
    }
  }

  if (mKmKeep && mAtDead && (St == AT_ST_OK) && !AtIsMp (Was)) {
    mAtDead = FALSE;
  }

  if (mTask) {                                // v0.6：插隊的事做完了，回到原來的位置
    mTask     = FALSE;
    mAtIdx    = mTaskIdx;
    mAtNextAt = MAX (mTaskAt, Tms);
    TaskDone (Was, St, Tms);
    return;
  }

  if (mKmKeep) {
    KmKeep (Was, St, Tms);
    return;
  }

  if ((Was == AtiAct2) && mAtUpOk && !mAtHurry && !mKmStop && !mAtDead) {
    mKmKeep   = TRUE;                         // 連線開好了：留在網路上，不關射頻
    mAtRounds = MAX (mAtRounds, 1);
    mAtIdx    = AtiCsq;
    mAtNextAt = Tms + KM_KEEP_MS;
    mAtDead   = FALSE;
    mKeepAt   = MAX (Tms, 1);
    Log (C_GREEN, "  t+%4u KM staying on the network (signal is checked every %u s)", Tms, KM_KEEP_MS / 1000);
    AtReport ();
    KpState (((mPingMs != 0) || (mDnsMs != 0)) ? "on 4G, internet test answered" : "on 4G, internet test had no answer");
    if (!mNetDown && mEifLock && (mAtSt[AtiIfUp] == AT_ST_OK) && (mDpIp != 0)) {
      mAgainN = 0;
      mReTry  = 0;
      NetLink (TRUE, Tms);
    } else if (!mNetDown && mEifLock && (mAtSt[AtiIfUp] == AT_ST_OK)) {
      Log (C_YELLOW, "  t+%4u KM the operator gave no IPv4 address, Windows cannot use this link", Tms);
      KpState ("on 4G, but no IPv4 address");
    } else {
      mNetDown = TRUE;                        // 沒有確認成功，或測試途中斷了
      mKick    = TRUE;
      mReAt    = Tms + 2000;
    }

    return;
  }

  if (Was >= AtiEer) {
    mAtIdx = Was + 1;                         // 收尾：CEER → CGACT? → 關射頻 → CFUN?
  } else if ((Was == AtiEoffR) || (Was == AtiOffR)) {
    if (St == AT_ST_OK) {
      AtRound (mRound % RD_N + 1, Tms + RD_GAP_MS);
      Log (C_CYAN, "  t+%4u ROUND %c starts", Tms, 'A' + mRound - 1);
    } else {
      mAtIdx = ((Was == AtiEoffR) && (St == AT_ST_ERR)) ? AtiOffR : AtiEer;   // 關不掉：不要再開一輪
    }
  } else if (Was == AtiIfUp) {
    mAtIdx    = AtiData;
    mAtNextAt = Tms + 200;
  } else if (Was == AtiData) {
    mAtIdx = AtiAct2;
  } else if (Was == AtiPdpQ) {
    AtGo (Tms);
    if ((St == AT_ST_OK) && !mCtx1) {
      Log (C_WHITE, "  t+%4u the radio start dropped our data profile, setting it again", Tms);
      mAtIdx = AtiPdpF;                       // mPos 已經在下一步
    }
  } else if (Was == AtiPdpF) {
    mAtIdx = mAtScr[mRound][mPos].Step;
  } else if (Was == AtiPinW) {
    if ((AsciiStrnCmp (mAtVal[AtiPinW], "+CPIN: READY", 12) == 0) || (Tms >= mOnAt + SIM_WAIT_MS)) {
      AtGo (Tms);
    } else {
      mAtIdx    = AtiPinW;
      mAtNextAt = Tms + 400;
    }
  } else if (Was == AtiEoffW) {
    if (St == AT_ST_OK) {
      Rd->OnAt = 0;                           // 剛才只是讀 SIM；這一輪從下一次開射頻算起
      AtGo (Tms);
    } else {
      mAtIdx = AtiEer;
    }
  } else if ((Was == AtiEon0) && (St == AT_ST_ERR) && (AsciiStrCmp (mAtCmd[AtiEon0].Cmd, "AT+EFUN=1") == 0)) {
    Log (C_YELLOW, "  t+%4u EFUN refused, using CFUN from here on", Tms);
    mAtCmd[AtiEon0].Cmd  = "AT+CFUN=1";
    mAtCmd[AtiEon].Cmd   = "AT+CFUN=1";
    mAtCmd[AtiEoffW].Cmd = "AT+CFUN=0";
    mAtCmd[AtiEoffR].Cmd = "AT+CFUN=0";
    mAtIdx               = AtiEon0;
  } else if ((Was == AtiEon0) && (St != AT_ST_OK)) {
    mAtIdx = AtiEer;
  } else if ((Was == AtiEon) && (St != AT_ST_OK)) {
    mAtIdx = (St == AT_ST_ERR) ? AtiOn : AtiEer;
  } else if (((Was == AtiMt) || (Was == AtiMo)) && (St != AT_ST_OK)) {
    AtRound (1, Tms);                         // MIPC 不通：只做 A（全部用 AT）
    if ((mKmMode < 2) || mKmStop) {
      mAtDone   = TRUE;
      mAtDoneAt = Tms;
      return;
    }
  } else if ((Was == AtiOnM) && (St != AT_ST_OK)) {
    mAtIdx = AtiOn;                           // MIPC 沒說好：換 AT+CFUN=1
  } else if (Was == AtiOn) {
    if (St == AT_ST_ERR) {
      mAtIdx = AtiEer;                        // 被拒絕：不用等
    } else {
      AtGo (Tms);
    }
  } else if ((AtIsUp (Was) || AtIsAtUp (Was)) && (St == AT_ST_OK)) {
    mAtUpOk   = (BOOLEAN)(mAtUpOk || !AtIsUp (Was));
    mAtIdx    = mAtDead ? AtiData : AtiIfUp;  // v0.52：成功：等位址通知 → 確認 → 傳資料 → 收尾
    mAtNextAt = Tms + DATA_WAIT_MS;
  } else if (AtIsAtUp (Was) && (St == AT_ST_ERR) && !mAtDead && (mW58 < 3) && (AsciiStrStr (mAtVal[Was], "5847") != NULL)) {
    mW58++;                                   // v0.9：5847 之後位址常常幾毫秒內就來了：先等，不來再問一次同一句
    mAtIdx    = Was;
    mAtNextAt = Tms + 2500;
  } else if (AtIsUp (Was) && (St == AT_ST_TMO)) {
    mAtIdx = AtiEer;                          // 沒回答：不要疊著再送
  } else if ((Was == AtiPin) && (AsciiStrnCmp (mAtVal[AtiPin], "+CPIN: SIM P", 12) == 0)) {
    mAtIdx = AtiEer;                          // 卡要密碼：不會註冊
  } else if (Was == AtiMia) {
    mPushAt = 2;
    mAtIdx  = AtiAtt1;
  } else if (Was == AtiAtt1) {
    mPushAt = 3;
    mAtIdx  = AtiLte;                         // 回去問註冊（位置還在 AtiNr，下面會重設）
    while (mAtScr[mRound][mPos].Step != AtiLte) {
      mPos--;
    }
  } else if (Was == AtiNr) {
    mAtRounds++;
    if (Rd->RegAt != 0) {
      AtGo (Tms);
    } else if (Tms >= Rd->OnAt + RD_REG_MS) {
      AtRoundEnd (Tms);
    } else if ((mPushAt == 0) && (Tms >= Rd->OnAt + PUSH_MS)) {
      Log (C_WHITE, "  t+%4u not attached by itself after %u ms, asking for it now", Tms, Tms - Rd->OnAt);
      mPushAt = 1;
      mPushed = TRUE;
      mAtIdx  = AtiMia;
    } else {
      while (mAtScr[mRound][mPos].Step != AtiPin) {
        mPos--;
      }

      mAtIdx    = AtiPin;
      mAtNextAt = Tms + AT_POLL_GAP_MS;
      if (AsciiStrnCmp (mAtVal[AtiPin], "+CPIN: READY", 12) == 0) {
        AtGo (Tms + AT_POLL_GAP_MS);
      }
    }
  } else {
    AtGo (Tms);
  }

  if (mAtDead && (Rd->RegAt == 0) && (mAtIdx < AtiEer)) {
    mAtIdx = AtiEer;                          // AT 卡住又還沒註冊：問不到狀態，不用再等
  }

  // 這一輪裡：沒有 MIPC 連線就跳過 MIPC 的步驟；AT 卡住就只留 MIPC 的步驟
  while ((mAtIdx < AtiEer) && (mAtIdx != AtiIfUp) && (mAtIdx != AtiData) && (mAtIdx != AtiEoffR) && (mAtIdx != AtiOffR) && (((mAtSt[AtiMo] != AT_ST_OK) && AtIsMp (mAtIdx) && (mAtIdx > AtiMo)) || (mAtDead && !AtIsMp (mAtIdx)))) {
    if (mAtIdx == AtiOnM) {
      mAtIdx = AtiOn;
      break;
    }

    if ((mAtIdx == AtiMia) || (mAtIdx == AtiAtt1)) {
      mAtIdx = (mAtIdx == AtiMia) ? AtiAtt1 : AtiLte;
      if (mAtIdx == AtiLte) {
        break;
      }

      continue;
    }

    AtGo (Tms);
  }

  // 一個慢指令會擋住後面的 CFUN=0，所以剩的時間不夠就不開始
  if ((AtIsAtUp (mAtIdx) || (mAtIdx == AtiMact4) || (mAtIdx == AtiAtt1)) && (Tms > mOnAt + OLDWAY_LAST_MS - ((mAtIdx == AtiAtt1) ? 3000U : 0))) {
    Log (C_YELLOW, "  t+%4u too late for the next try, finishing", Tms);
    mAtIdx = AtiEer;
  }

  if (mAtIdx == SCR_END) {
    if ((mRound == RD_PRE) && ((mKmMode < 2) || mKmStop)) {
      mAtDone = TRUE;                         // 只要數據機開好；射頻不碰
    } else if (mRound == RD_PRE) {
      AtRound (1, Tms);
      Log (C_CYAN, "  t+%4u ROUND %c starts", Tms, 'A' + mRound - 1);
    } else {
      AtRoundEnd (Tms);
    }
  }

  if ((Was == AtiOff) && (St == AT_ST_OK)) {
    mAtIdx = AtiFun2;                         // 關好了：不用再走 MIPC
  }

  if (mAtDead && (mAtIdx >= AtiEer) && (mAtIdx < AtiOffM)) {
    mAtIdx    = AtiOffM;                      // AT 卡住了：收尾也只走 MIPC
    mAtNextAt = MIN (mAtNextAt, Tms + DATA_WAIT_MS);
  }

  if ((Was == AtiOffM) && (St != AT_ST_OK) && (mAtSt[AtiOff] == AT_ST_NONE)) {
    mAtIdx    = AtiOff;                       // MIPC 也關不掉，而 CFUN=0 還沒送過：最後再試它
    mAtNextAt = Tms;
  } else if ((Was == AtiFun2) || (Was == AtiOffM)) {
    mAtDone = TRUE;
  } else if ((Was == AtiOff) && (St != AT_ST_OK) && (mAtSt[AtiMo] == AT_ST_OK) && (mAtSt[AtiOffM] == AT_ST_NONE)) {
    mAtIdx    = AtiOffM;                      // AT 關不掉：改用 MIPC
    mAtNextAt = Tms;
  } else if ((St == AT_ST_NOTX) || (mAtMissed >= 3) || ((St == AT_ST_TMO) && ((Was == AtiTest) || (Was == AtiOff)))) {
    if (mAtSetSent && (mOffAt == 0)) {
      mAtIdx    = mAtDead ? AtiOffM : AtiOff;                     // 不管怎樣都要試著關掉射頻
      mAtNextAt = Tms;
    } else {
      mAtDone = TRUE;
    }
  }

  if (mAtDone) {
    mAtDoneAt = Tms;
  }
}

/** 這一行是不是目前這個指令的內容：名稱要相符（AT+CFUN? ↔ +CFUN: …），其他是主動通知。 **/
STATIC
BOOLEAN
AtMine (
  IN CONST CHAR8  *Line
  )
{
  CONST CHAR8  *C;
  UINT32       i;

  if (!mAtOpen || (Line[0] != '+') || (mAtIdx == AtiTest)) {
    return FALSE;
  }

  C = mAtCmd[mAtIdx].Cmd + 2;
  for (i = 0; (C[i] != 0) && (C[i] != '?'); i++) {
    if (Line[i] != C[i]) {
      return FALSE;
    }
  }

  if ((i == 0) || (Line[i] != ':')) {
    return FALSE;
  }

  // CEREG=3 之後，主動通知跟回答同名：回答是「n,stat…」，主動通知是「stat…」
  return (BOOLEAN)(((mAtIdx != AtiLte) && (mAtIdx != AtiNr)) || (AtStat (Line) != 99));
}

/** 反覆問的那幾個：不印送出、回音、OK。 **/
STATIC
BOOLEAN
AtQuiet (
  VOID
  )
{
  return (BOOLEAN)(((mAtRounds != 0) && (mAtIdx >= AtiPin) && (mAtIdx <= AtiNr)) || (mKmKeep && ((mAtIdx == AtiAct2) || (mAtIdx == AtiImQ) || (mAtIdx == AtiCaList))));
}

/** 處理一行回應（已去掉換行）。 **/
STATIC
VOID
AtTakeLine (
  IN UINT32  Tms
  )
{
  BOOLEAN  Ok;
  BOOLEAN  Err;

  mAtLine[mAtLen] = 0;
  if (mAtLen == 0) {
    return;
  }

  mAtLen = 0;
  if (((mCmtNext == 0) && CallLine (mAtLine, Tms)) || SmsLine (mAtLine, Tms)) {
    return;
  }

  Ok  = (AsciiStrCmp (mAtLine, "OK") == 0);
  Err = (AsciiStrCmp (mAtLine, "ERROR") == 0) || (AsciiStrnCmp (mAtLine, "+CME ERROR", 10) == 0) || (AsciiStrnCmp (mAtLine, "+CMS ERROR", 10) == 0);
  if (mAtOpen && ((mAtIdx == AtiCaDial) || (mAtIdx == AtiCaAns))) {
    Err = (BOOLEAN)(Err || (AsciiStrCmp (mAtLine, "NO CARRIER") == 0) || (AsciiStrCmp (mAtLine, "BUSY") == 0) || (AsciiStrCmp (mAtLine, "NO ANSWER") == 0) || (AsciiStrCmp (mAtLine, "NO DIALTONE") == 0));
  }

  if (AsciiStrnCmp (mAtLine, "+EIND: 128", 10) == 0) {
    Log (C_GREEN, "  t+%4u AT < %a", Tms, mAtLine);
    mAtEind = TRUE;
    return;
  }

  if (mAtOpen && (AsciiStrCmp (mAtLine, mAtCmd[mAtIdx].Cmd) == 0)) {
    return;                                   // 指令的回音
  }

  if (!Ok && !Err) {
    if (!AtMine (mAtLine)) {
      AtUrc (mAtLine, Tms);
      return;
    }

    if ((mAtIdx == AtiPdpQ) && (AsciiStrnCmp (mAtLine, "+CGDCONT: 1,", 12) == 0) && (AsciiStrStr (mAtLine, "\"" AT_APN "\"") != NULL)) {
      mCtx1 = TRUE;
    }

    if ((mAtIdx != AtiCops) && (mAtIdx != AtiEer)) {   // CEER 是原因文字，不是識別碼
      AtHideQuoted (mAtLine);
    }

    AtMask (mAtLine, (mAtIdx == AtiCops) ? 8 : 5);
    if (mAtVal[mAtIdx][0] == 0) {             // 第一行內容留給最後的總表
      AsciiStrnCpyS (mAtVal[mAtIdx], AT_VAL_MAX, mAtLine, AT_VAL_MAX - 1);
      if (AtQuiet () && (AsciiStrCmp (mAtVal[mAtIdx], mAtOld[mAtIdx]) == 0)) {
        return;
      }

      AsciiStrCpyS (mAtOld[mAtIdx], AT_VAL_MAX, mAtVal[mAtIdx]);
    }

    if (!mKmKeep || !AtQuiet ()) {
      Log (C_GREEN, "  t+%4u AT < %a", Tms, mAtLine);
    }

    return;
  }

  if (!mAtOpen || AtIsMp (mAtIdx) || (mAtIdx == AtiData)) {
    if (mAtStray != 0) {
      mAtStray--;                             // 等不到的那個現在才來
    }

    if (mAtDead) {
      mAtDead = FALSE;
      Log (C_WHITE, "  t+%4u AT channel answers again", Tms);
    }

    return;
  }

  if ((mAtVal[mAtIdx][0] == 0) && (mAtIdx != AtiTest) && (mAtStray != 0)) {
    mAtStray--;                               // 可能是前一個指令晚到的結果；數據機照順序回，再等一下就知道
    mAtHold = Ok ? AT_ST_OK : AT_ST_ERR;
    AsciiStrCpyS (mAtHoldVal, AT_VAL_MAX, Err ? mAtLine : "");
    Log (C_YELLOW, "  t+%4u AT   (%a may belong to an earlier command, waiting for another)", Tms, mAtLine);
    return;
  }

  if (!AtQuiet () || (Err && (AsciiStrCmp (mAtOld[mAtIdx], mAtLine) != 0))) {
    Log (Err ? C_YELLOW : C_GREEN, "  t+%4u AT < %a", Tms, mAtLine);
  }

  if (Err && (mAtVal[mAtIdx][0] == 0)) {
    AsciiStrCpyS (mAtVal[mAtIdx], AT_VAL_MAX, mAtLine);
    AsciiStrCpyS (mAtOld[mAtIdx], AT_VAL_MAX, mAtLine);
  }

  AtNext (Ok ? AT_ST_OK : AT_ST_ERR, Tms);
}

/** 收到 ch 10 的一包：可能是半行，也可能是好幾行。 **/
STATIC
UINT32
Rd16 (
  IN CONST UINT8  *P
  )
{
  return (UINT32)P[0] | ((UINT32)P[1] << 8);
}

/** 加一個 TLV：u16 編號、u16 長度、內容，補 0 到 8 的倍數。回傳新的長度。 **/
STATIC
UINT32
MpTlv (
  IN OUT UINT8       *B,
  IN     UINT32      Off,
  IN     UINT32      Id,
  IN     CONST VOID  *V,
  IN     UINT32      N
  )
{
  B[Off]     = (UINT8)Id;
  B[Off + 1] = (UINT8)(Id >> 8);
  B[Off + 2] = (UINT8)N;
  B[Off + 3] = (UINT8)(N >> 8);
  CopyMem (B + Off + 4, V, N);
  return Off + ((4 + N + 7) & ~7U);
}

STATIC
UINT32
MpNum (
  IN OUT UINT8   *B,
  IN     UINT32  Off,
  IN     UINT32  Id,
  IN     UINT32  V,
  IN     UINT32  N
  )
{
  return MpTlv (B, Off, Id, &V, N);
}

typedef struct {
  CONST CHAR8  *Apn;
  UINT32       Type;
  UINT8        Pdp;
  UINT8        Auth;
} APN_REC;

STATIC CONST APN_REC  mApnRec[] = {
  { AT_APN, 0x029, 1, 1 },
  { "ims",  0x002, 3, 0 },
  { "sos",  0x100, 3, 0 }
};

#define MP_TX_MAX  (16 + 8 + 16 + 3 * 288)

STATIC_ASSERT (ARRAY_SIZE (mApnRec) == 3, "MP_TX_MAX");

/** 做出目前這一步的 MIPC 訊息（不含 CCCI 表頭）。B 要先清 0，至少 MP_TX_MAX 位元組。 **/
STATIC
UINT32
MpBuild (
  OUT UINT8   *B,
  IN  UINT32  Step
  )
{
  UINT32  Id;
  UINT32  N;
  UINT32  i;
  UINT8   Slot;
  UINT8   Rec[284];

  N    = 16;
  Slot = 0x01;                                // SIM 1
  switch (Step) {
    case AtiMt:
      Id   = 0x0305;
      Slot = 0xFF;
      break;
    case AtiMo:
      Id   = 0x0301;
      Slot = 0xFF;
      N    = MpNum (B, N, 0x0100, 2, 4);
      N    = MpTlv (B, N, 0x0101, "/dev/ttyCMIPC1", sizeof ("/dev/ttyCMIPC1"));
      N    = MpNum (B, N, 0x0102, 1, 1);
      break;
    case AtiMi1:
    case AtiMi2:
    case AtiMi3:
    case AtiMi4:
      Id = 0x0307;
      N  = MpNum (B, N, 0x0100, (Step == AtiMi1) ? 0x4302 : (Step == AtiMi2) ? 0x4201 : (Step == AtiMi3) ? 0x4202 : 0x4405, 2);
      break;
    case AtiMia:                              // 附著 APN（同 EIAAPN）：原廠記錄到的值 1,1,1
      Id = 0x0101;
      N  = MpTlv (B, N, 0x0101, AT_APN, sizeof (AT_APN));
      N  = MpNum (B, N, 0x0102, 1, 1);
      N  = MpNum (B, N, 0x0103, 1, 1);
      N  = MpNum (B, N, 0x0104, 1, 1);
      N  = MpTlv (B, N, 0x8105, "", 1);
      N  = MpTlv (B, N, 0x8106, "", 1);
      break;
    case AtiImN1:                             // IMS 連線的通知
      Id = 0x0307;
      N  = MpNum (B, N, 0x0100, 0x4A03, 2);
      break;
    case AtiImC1:                             // 數據機要 SPI 時問我們
      Id   = 0x030B;
      Slot = 0xFF;
      N    = MpNum (B, N, 0x0100, 0x8305, 2);
      break;
    case AtiImKey:
      Id = 0x0A00;
      N  = MpNum (B, N, 0x0100, 1, 4);
      N  = MpTlv (B, N, 0x0101, "mtk_ct_volte_support", sizeof ("mtk_ct_volte_support"));
      N  = MpNum (B, N, 0x0102, 0x32, 1);
      break;
    case AtiImFlg:                            // 同 AT+EIMSCFG 的六個開關
      Id = 0x0A00;
      N  = MpNum (B, N, 0x0100, 0, 4);
      N  = MpTlv (B, N, 0x0102, "\x01\x00\x00\x00\x01\x01", 6);
      break;
    case AtiMal:                              // 允許這張 SIM 用數據：沒有內容
      Id = 0x020D;
      break;
    case AtiMap:                              // 三筆：internet（IPv4）、ims、sos（IPv4v6），都不需帳密
      Id = 0x0113;
      N  = MpNum (B, N, 0x0100, ARRAY_SIZE (mApnRec), 1);
      B[N]      = 0x01;                       // 陣列描述：編號 0x8101、長度 0、第一個元素、共幾個
      B[N + 1]  = 0x81;
      B[N + 12] = (UINT8)(0x10000 - ARRAY_SIZE (mApnRec));
      B[N + 13] = 0xFF;
      B[N + 14] = ARRAY_SIZE (mApnRec);
      N        += 16;
      for (i = 0; i < ARRAY_SIZE (mApnRec); i++) {
        ZeroMem (Rec, sizeof (Rec));
        SetMem (Rec, 4, 0xFF);
        CopyMem (Rec + 12, mApnRec[i].Apn, AsciiStrSize (mApnRec[i].Apn));
        WriteUnaligned32 ((UINT32 *)(Rec + 244), 0x7FFDFFFF);
        WriteUnaligned32 ((UINT32 *)(Rec + 248), mApnRec[i].Type);
        Rec[252] = mApnRec[i].Pdp;
        Rec[253] = Rec[252];
        Rec[254] = mApnRec[i].Auth;           // 原廠記錄到的值
        WriteUnaligned32 ((UINT32 *)(Rec + 256), 1);
        N = MpTlv (B, N, 0x10000 - ARRAY_SIZE (mApnRec) + i, Rec, sizeof (Rec));
      }

      break;
    case AtiOffR:
    case AtiOffM:                             // 關射頻
      Id = 0x0403;
      N  = MpNum (B, N, 0x0100, 0, 1);
      break;
    case AtiOnM:                              // 開射頻
      Id = 0x0403;
      N  = MpNum (B, N, 0x0100, 1, 1);
      break;
    default:                                  // DATA_ACT_CALL
      Id = 0x0201;
      N  = MpTlv (B, N, 0x0101, AT_APN, sizeof (AT_APN));
      N  = MpNum (B, N, 0x0102, 1, 4);
      N  = MpNum (B, N, 0x0103, 1, 1);
      N  = MpNum (B, N, 0x0104, 1, 1);
      N  = MpNum (B, N, 0x0105, 0, 1);
      N  = MpTlv (B, N, 0x8106, "", 1);
      N  = MpTlv (B, N, 0x8107, "", 1);
      N  = MpNum (B, N, 0x0108, 0x7F, 1);
      N  = MpNum (B, N, 0x0109, 0x7FFFFFFF, 4);
      N  = MpNum (B, N, 0x010A, 0, 1);
      N  = MpNum (B, N, 0x010F, 0, 4);
      break;
  }

  WriteUnaligned32 ((UINT32 *)B, MP_MAGIC);
  B[8]    = Slot;
  mMpWait = mMpTx++;
  if (mMpTx == 0xFFFF) {
    mMpTx = 0;
  }

  B[10] = (UINT8)Id;
  B[11] = (UINT8)(Id >> 8);
  B[12] = (UINT8)mMpWait;
  B[13] = (UINT8)(mMpWait >> 8);
  B[14] = (UINT8)(N - 16);
  B[15] = (UINT8)((N - 16) >> 8);
  return N;
}

/** 找數字型 TLV（最多 4 位元組）；沒有就回傳 Def。編號最高位（隱私旗標）不比。 **/
STATIC
UINT32
MpGet (
  IN CONST UINT8  *P,
  IN UINT32       Len,
  IN UINT32       Id,
  IN UINT32       Def
  )
{
  UINT32  o;
  UINT32  n;
  UINT32  i;
  UINT32  V;

  for (o = 0; o + 4 <= Len; o += (n == 0) ? 16 : ((4 + n + 7) & ~7U)) {
    n = Rd16 (P + o + 2);
    if ((n != 0) && (n <= 4) && (o + 4 + n <= Len) && ((Rd16 (P + o) & 0x7FFF) == Id)) {
      for (i = 0, V = 0; i < n; i++) {
        V |= (UINT32)P[o + 4 + i] << (8 * i);
      }

      return V;
    }
  }

  return Def;
}

/** 只印欄位編號、長度，和小於 256 的數字；文字與大數字（可能是位置）不印。Big＝大數字也印（標成私密的 0x8000 除外）。 **/
STATIC
VOID
MpList (
  IN CONST UINT8  *P,
  IN UINT32       Len,
  IN UINT32       Tms,
  IN CONST CHAR8  *What,
  IN BOOLEAN      Big
  )
{
  CHAR8   L[120];
  UINT32  o;
  UINT32  n;
  UINT32  i;
  UINT32  V;
  UINTN   k;

  k    = 0;
  L[0] = 0;
  for (o = 0; (o + 4 <= Len) && (k + 24 < sizeof (L)); o += (n == 0) ? 16 : ((4 + n + 7) & ~7U)) {
    n = Rd16 (P + o + 2);
    for (i = 0, V = 0; (i < n) && (n <= 4) && (o + 4 + i < Len); i++) {
      V |= (UINT32)P[o + 4 + i] << (8 * i);
    }

    if (Big && (n != 0) && (n <= 4) && (V >= 256) && (P[o + 1] < 0x80)) {
      k += AsciiSPrint (L + k, sizeof (L) - k, " %04x=0x%x", Rd16 (P + o), V);
    } else if ((n != 0) && (n <= 4) && (V < 256)) {
      k += AsciiSPrint (L + k, sizeof (L) - k, " %04x=%u", Rd16 (P + o), V);
    } else {
      k += AsciiSPrint (L + k, sizeof (L) - k, " %04x(%u)", Rd16 (P + o), n);
    }
  }

  Log (C_WHITE, "  t+%4u MIPC < %a:%a", Tms, What, L);
}

/** v0.51：附著通知裡的 APN 跟我們要的一不一樣（不印內容）。 **/
STATIC
VOID
MpApn (
  IN CONST UINT8  *P,
  IN UINT32       Len,
  IN UINT32       Tms
  )
{
  UINT32  o;
  UINT32  n;

  for (o = 0; o + 4 <= Len; o += (n == 0) ? 16 : ((4 + n + 7) & ~7U)) {
    n = Rd16 (P + o + 2);
    if ((Rd16 (P + o) == 0x0100) && (n > 1) && (o + 4 + n <= Len)) {
      Log (C_WHITE, "  t+%4u   APN in it: %a", Tms, ((n == sizeof (AT_APN)) && (CompareMem (P + o + 4, AT_APN, sizeof (AT_APN)) == 0)) ? "the one we asked for" : "ANOTHER one");
      return;
    }
  }
}

/** 收到一則完整的 MIPC 訊息。內容可能有位址：只印編號與數量。 **/
STATIC
VOID
MpMsg (
  IN CONST UINT8  *M,
  IN UINT32       Tms
  )
{
  UINT32       Id;
  UINT32       Len;
  UINT32       R;
  UINT32       V;
  CONST UINT8  *P;

  Id  = Rd16 (M + 10);
  Len = Rd16 (M + 14);
  P   = M + 16;
  if ((Id >> 14) != 0) {                      // 通知，或數據機要 AP 做的事
    if (Id == 0x4302) {
      V = MpGet (P, Len, 0x0101, 99);
      if (V == 0) {
        mIfUp++;
        mIf4 = (BOOLEAN)(mIf4 || (MpGet (P, Len, 0x0104, 0) != 0));
        mIf6 = (BOOLEAN)(mIf6 || (MpGet (P, Len, 0x0106, 0) != 0));
      }

      Log (C_GREEN, "  t+%4u MIPC < link %u: %a, IPv4 addresses %u, IPv6 %u", Tms, MpGet (P, Len, 0x0100, 0), (V == 0) ? "UP" : (V == 1) ? "down" : "changed", MpGet (P, Len, 0x0104, 0), MpGet (P, Len, 0x0106, 0));
    } else if (Id == 0x4A03) {
      ImsInd (P, Len, Tms);
    } else if (Id == 0x8305) {
      ImsSpi (M, P, Len, Tms);
    } else if (Id == 0x4405) {
      MpList (P, Len, Tms, "attach notice", FALSE);
      MpApn (P, Len, Tms);
    } else if (++mMpInd <= 12) {
      Log (C_WHITE, "  t+%4u MIPC < notice %04x len %u (id %u, cause %u)", Tms, Id, Len, (Len != 0) ? MpGet (P, Len, 0x0100, 0) : 0, (Id == 0x4202) ? MpGet (P, Len, 0x0102, 0) : 0);
    }

    return;
  }

  if (!mAtOpen || !AtIsMp (mAtIdx) || (Rd16 (M + 12) != mMpWait)) {
    Log (C_YELLOW, "  t+%4u MIPC < late answer %04x", Tms, Id);
    return;
  }

  R = MpGet (P, Len, 0x0000, (mAtIdx == AtiMt) ? 0 : 0xFFFFFFFF);
  if (R != 0) {
    AsciiSPrint (mAtVal[mAtIdx], AT_VAL_MAX, "result %u (0x%x)", R, R);
    Log (C_YELLOW, "  t+%4u MIPC < %04x %a", Tms, Id, mAtVal[mAtIdx]);
    if (AtIsUp (mAtIdx)) {
      MpList (P, Len, Tms, "all fields of that answer", TRUE);
    }

    AtNext (AT_ST_ERR, Tms);
    return;
  }

  if (AtIsUp (mAtIdx)) {
    mMpUp = TRUE;
    V     = MpGet (P, Len, 0x0102, 0);
    mIf4  = (BOOLEAN)(mIf4 || (MpGet (P, Len, 0x0103, 0) != 0));
    mIf6  = (BOOLEAN)(mIf6 || ((V & 2) != 0));
    AsciiSPrint (
      mAtVal[mAtIdx],
      AT_VAL_MAX,
      "id %u link %u type %u IPv4 %u DNS %u+%u MTU %u",
      MpGet (P, Len, 0x0100, 999),
      MpGet (P, Len, 0x012A, 999),
      V,
      MpGet (P, Len, 0x0103, 0),
      MpGet (P, Len, 0x010D, 0),
      MpGet (P, Len, 0x0112, 0),
      MpGet (P, Len, 0x0123, 0)
      );
  }

  Log (C_GREEN, "  t+%4u MIPC < %04x OK %a", Tms, Id, mAtVal[mAtIdx]);
  AtNext (AT_ST_OK, Tms);
}

/** 收到 ch 216 的一包：可能不是完整的一則，湊齊才處理。 **/
STATIC
VOID
MpRx (
  IN CONST UINT8  *P,
  IN UINT32       N,
  IN UINT32       Tms
  )
{
  UINT32  Need;

  if (mMpLen + N > sizeof (mMpBuf)) {
    Log (C_YELLOW, "  t+%4u MIPC too long, dropped (%u + %u bytes)", Tms, mMpLen, N);
    mMpLen = 0;
    return;
  }

  CopyMem (mMpBuf + mMpLen, P, N);
  mMpLen += N;
  while (mMpLen >= 16) {
    if (ReadUnaligned32 ((UINT32 *)mMpBuf) != MP_MAGIC) {
      Log (C_YELLOW, "  t+%4u MIPC unknown data dropped (%u bytes)", Tms, mMpLen);
      mMpLen = 0;
      return;
    }

    Need = 16 + Rd16 (mMpBuf + 14);
    if (Need > sizeof (mMpBuf)) {
      Log (C_YELLOW, "  t+%4u MIPC message of %u bytes dropped", Tms, Need);
      mMpLen = 0;
      return;
    }

    if (mMpLen < Need) {
      return;
    }

    MpMsg (mMpBuf, Tms);
    mMpLen -= Need;
    CopyMem (mMpBuf, mMpBuf + Need, mMpLen);
  }
}

STATIC
VOID
AtRx (
  IN CONST UINT8  *P,
  IN UINT32       N,
  IN UINT32       Tms
  )
{
  UINT32  i;

  for (i = 0; i < N; i++) {
    if ((P[i] == '\r') || (P[i] == '\n')) {
      AtTakeLine (Tms);
    } else if ((P[i] != 0) && (mAtLen + 1 < AT_LINE_MAX)) {
      mAtLine[mAtLen++] = ((P[i] >= 0x20) && (P[i] < 0x7F)) ? (CHAR8)P[i] : '.';
      if ((mAtLen == 1) && (P[i] == '>') && SmsPrompt (Tms)) {
        mAtLen = 0;                           // 提示符號後面沒有換行
      }
    }
  }
}

/** v0.52：連線開通之後的傳輸測試：一次 ping，有回答（或等 2 s）後一次網址查詢；都有回答或 9 s 就結束。 **/
STATIC
VOID
AtData (
  IN UINT32  Tms
  )
{
  UINT32  t;

  if (!mAtOpen) {
    if (Tms < mAtNextAt) {
      return;
    }

    if (!mDpUp || (mDpIp == 0) || (mPingAt != 0)) {
      AsciiSPrint (mAtVal[AtiData], AT_VAL_MAX, "%a", !mDpUp ? "data hardware is not running" : (mDpIp == 0) ? "no IPv4 address" : "already done once");
      Log (C_YELLOW, "  t+%4u NET   nothing sent: %a", Tms, mAtVal[AtiData]);
      AtNext (AT_ST_ERR, Tms);
      return;
    }

    mAtOpen   = TRUE;
    mAtSentAt = Tms;
    mPingAt   = MAX (Tms, 1);
    Log (C_CYAN, "  t+%4u NET > ping 1.1.1.1 (60 bytes)", Tms);
    if (!DpPing ()) {
      Log (C_YELLOW, "  t+%4u NET   the send ring is busy", Tms);
    }

    return;
  }

  t = Tms - mAtSentAt;
  if (mDpIp == 0) {                           // 測試途中連線被收掉了
    AsciiStrCpyS (mAtVal[AtiData], AT_VAL_MAX, "the link was closed during the test");
    Log (C_YELLOW, "  t+%4u NET   %a", Tms, mAtVal[AtiData]);
    AtNext (AT_ST_ERR, Tms);
    return;
  }

  if ((mDnsAt == 0) && ((mPingMs != 0) || (t >= DP_PING_WAIT))) {
    mDnsAt = MAX (Tms, 1);
    Log (C_CYAN, "  t+%4u NET > DNS question to 8.8.8.8: example.com (57 bytes)", Tms);
    if (!DpDns ()) {
      Log (C_YELLOW, "  t+%4u NET   the send ring is busy", Tms);
    }

    return;
  }

  if (((mPingMs != 0) && (mDnsMs != 0)) || (t >= DP_TEST_MS)) {
    DpSnap (1);
    AsciiSPrint (mAtVal[AtiData], AT_VAL_MAX, "ping %a, DNS %a", (mPingMs != 0) ? "answered" : "no answer", (mDnsMs != 0) ? "answered" : "no answer");
    AtNext (((mPingMs != 0) || (mDnsMs != 0)) ? AT_ST_OK : AT_ST_ERR, Tms);
  }
}

/** 射頻已經關好：從頭再來一次（訊號太弱沒註冊上，或連線一直開不成）。 **/
STATIC
VOID
AtAgain (
  IN UINT32  Tms
  )
{
  ZeroMem (mRd, sizeof (mRd));
  ZeroMem (mAtSt + AtiPin, AtiMax - AtiPin);
  mAtDone    = FALSE;
  mAtSetSent = FALSE;
  mAtHurry   = FALSE;
  mAtDead    = FALSE;
  mAtUpOk    = FALSE;
  mAtOpen    = FALSE;
  mKmKeep    = FALSE;
  mKmCycle   = FALSE;
  mOpening   = FALSE;
  mNetDown   = FALSE;
  mKick      = FALSE;
  mEifLock   = FALSE;
  mEifCmd[0] = 0;
  mDpIp      = 0;
  mOnAt      = 0;
  mOffAt     = 0;
  mRegAt     = 0;
  mReg4      = 99;
  mReg5      = 99;
  mKmLost    = 0;
  mReTry     = 0;
  mReAt      = 0;
  mAtMissed  = 0;
  mAtHold    = 0;
  mAtTry     = 0;
  mRdCnt     = 0;
  mPushed    = FALSE;
  mAgainAt   = 0;
  mNetAsk    = FALSE;
  mOthId     = 0;
  mImsUp     = FALSE;
  mImsIf     = 0;
  mImsReg    = FALSE;
  mImsTold   = FALSE;
  mImsQAt    = 0;
  mKeepAt    = 0;
  mTask      = FALSE;
  mCaSet     = 0;
  mCaTook    = FALSE;
  mSmsSt     = 0;
  mSmsAt     = 0;
  mSmsTry    = 0;
  if (mImsSet && !mImsKill && (mAgainN >= 2)) {
    mImsKill = TRUE;
    Log (C_YELLOW, "  t+%4u IMS switched off again: 4G comes first", Tms);
  }

  AtRound (1, Tms);
  Log (C_CYAN, "  t+%4u KM starting over (number %u)", Tms, mAgainN);
}

/** 射頻確定關著、SIM 卡讀得到，才值得隔一陣子再試。 **/
STATIC
BOOLEAN
AtMayAgain (
  VOID
  )
{
  if (!mAtSetSent || mAtDead || ((mAtSt[AtiFun2] != AT_ST_OK) && (mAtSt[AtiOff] != AT_ST_OK))) {
    return FALSE;
  }

  return (BOOLEAN)((AsciiStrnCmp (mAtVal[AtiPinW], "+CPIN: READY", 12) == 0) || (AsciiStrnCmp (mAtVal[AtiPin], "+CPIN: READY", 12) == 0));
}

/** 要送「開射頻」了：記下時間。 **/
STATIC
VOID
AtRadioOn (
  IN UINT32  Tms
  )
{
  mAtSetSent = TRUE;
  if (mOnAt == 0) {
    mOnAt = MAX (Tms, 1);
    KpState ("radio on, looking for the network");
  }

  if (mRd[mRound].OnAt == 0) {
    mRd[mRound].OnAt = MAX (Tms, 1);
  }
}

STATIC
VOID
AtStep (
  IN CONST SMEM_REG  *Ccism,
  IN UINT32          Tms,
  IN UINT32          Hs2At,
  IN UINT32          Lim
  )
{
  STATIC UINT8  B[16 + MP_TX_MAX + 8];
  UINT32  N;

  if (!mHs2 || (Hs2At == 0)) {
    return;
  }

  CallTake (Tms);
  CallForce (Tms);
  if (mAtDone) {
    return;
  }

  if (mKmKeep && mAtOpen && mHangWant && (mAtIdx == AtiCaDial) && (Tms >= mAtSentAt + 1500)) {
    AtDrop (Tms);                             // 撥號指令還沒回答，使用者已經要掛掉
  }

  if (mKmKeep && mCaTook && (mKmMode < 2) && !CallBusy () && (Tms >= MAX (mCaLast, mKeepAt) + CALL_BACK_MS)) {
    mCaTook  = FALSE;
    mKmCycle = TRUE;                          // 射頻本來就是關的：講完一陣子之後關回去
  }

  // 射頻開著的時間有硬上限：不管在等什麼，時間到就關
  if (mAtSetSent && !mAtHurry && (mOffAt == 0) && (mKmStop || mKmCycle || (!mKmKeep && (Tms >= mOnAt + RADIO_ON_MS)) || (Tms + RADIO_OFF_MS + RADIO_TAIL_MS >= Lim))) {
    mAtHurry = TRUE;
    mKmKeep  = FALSE;
    Log (C_YELLOW, "  t+%4u AT radio %a, switching it off", Tms, mKmStop ? "no longer wanted" : mKmCycle ? "needs a restart" : "time is up");
    NetLink (FALSE, Tms);
    SmsAbort (Tms);
    CallClear (Tms);
    if (mAtOpen) {
      mAtSt[mAtIdx] = AT_ST_TMO;
      mAtStray     += (AtIsMp (mAtIdx) || (mAtIdx == AtiData)) ? 0 : 1;
    }

    mAtOpen   = FALSE;
    mAtHold   = 0;
    mAtTry    = 0;
    mAtIdx    = mAtDead ? AtiOffM : AtiOff;
    mAtNextAt = Tms;
  }

  if (mKick && mKmKeep && !mAtOpen && !mOpening) {   // 連線有變化：不等定時
    mKick = FALSE;
    if (mNetDown) {
      if (mEifCmd[0] != 0) {
        mOpening  = TRUE;
        mAtIdx    = AtiIfUp;                  // 數據機自己又開好了：確認就好
        mAtNextAt = Tms;
      } else {
        Log (C_YELLOW, "  t+%4u KM the network closed the data link", Tms);
        KpState ("the network closed the link");
        mReAt     = Tms + 1500;               // 實機：斷線約 1 秒後會自己重新附著
        mAtIdx    = AtiLte;
        mAtNextAt = mReAt;
      }
    }
  }

  if (mKmKeep && !mAtOpen && !mTask && TaskPick (Tms)) {   // v0.6：簡訊、IMS 的事插隊
    mTask     = TRUE;
    mAtNextAt = Tms;
  }

  if (!mKmKeep && !mAtOpen && (mW58 != 0) && AtIsAtUp (mAtIdx) && (mEifCmd[0] != 0) && (mDpIp != 0)) {
    Log (C_GREEN, "  t+%4u NET   the link came up by itself after 5847", Tms);
    mAtUpOk   = TRUE;
    mAtIdx    = AtiIfUp;
    mAtNextAt = Tms;
  }

  if ((mAtIdx == AtiIfUp) && !mAtOpen && (mEifCmd[0] == 0) && (mOthId != 0) && (Tms >= mAtNextAt) && (mOthId != mImsIf) && (mOthIp != 0)) {
    mDpIf = mOthId % 100;                     // 沒有別的了：先來的那條就是我們的
    mDpIp = mOthIp;
    AsciiSPrint (mEifCmd, sizeof (mEifCmd), "AT+EIF=%u, \"ifst\", \"up\", %u", mOthId, mOthTy);
    mOthId = 0;
  }

  if ((mAtIdx == AtiIfUp) && !mAtOpen) {      // v0.52：有位址通知就確認；等不到就不傳
    if (mEifCmd[0] != 0) {
      mAtNextAt = MIN (mAtNextAt, Tms);
    } else if (Tms >= mAtNextAt) {
      Log (C_YELLOW, "  t+%4u NET   the modem did not say which interface it is, nothing is sent", Tms);
      mAtIdx = AtiAct2;
    }
  }

  if (mAtIdx == AtiData) {
    AtData (Tms);
    return;
  }

  if (mAtOpen) {
    if (Tms < mAtSentAt + (((mAtIdx == AtiSmTx) && (mSmTxSt == 2)) ? 60000U : ((mAtIdx == AtiCaDial) && (mAtHold != 0)) ? 4000U : mAtCmd[mAtIdx].Tmo)) {
      return;
    }

    if (mAtHold != 0) {                       // 沒有第二個結果：剛才那個就是這個指令的
      if (mAtIdx == AtiOff) {
        Log (C_YELLOW, "  t+%4u AT cannot tell whether that answer was for RADIO OFF", Tms);
        AtNext (AT_ST_TMO, Tms);              // 不確定是不是它的：當成沒關，改走 MIPC
        return;
      }

      AsciiStrCpyS (mAtVal[mAtIdx], AT_VAL_MAX, mAtHoldVal);
      AtNext (mAtHold, Tms);
      return;
    }

    mAtOpen   = FALSE;
    mAtStray += AtIsMp (mAtIdx) ? 0 : 1;
    if ((mAtIdx != AtiTest) || (mAtTry >= AT_FIRST_TRIES)) {
      Log (C_YELLOW, "  t+%4u AT no answer to %a in %u ms", Tms, AtShow (mAtIdx), mAtCmd[mAtIdx].Tmo);
      AtNext (AT_ST_TMO, Tms);
      return;
    }
  } else if (!mAtEind && (mAtIdx == AtiTest) && (mAtTry == 0) && (Tms < Hs2At + AT_WAIT_MS)) {
    return;
  }

  if (Tms < mAtNextAt) {
    return;
  }

  if (!mAtSetSent && ((mAtIdx == AtiOn) || (mAtIdx == AtiOnM) || (mAtIdx == AtiEon) || (mAtIdx == AtiEon0)) && (Tms + RADIO_ON_MS + RADIO_OFF_MS + RADIO_TAIL_MS > Lim)) {
    Log (C_YELLOW, "  t+%4u AT radio not switched on: only %u ms left", Tms, Lim - Tms);
    mAtDone   = TRUE;
    mAtDoneAt = Tms;
    return;
  }

  if (AtIsMp (mAtIdx)) {                      // v0.34：MIPC 請求
    ZeroMem (B, sizeof (B));
    N = 16 + MpBuild (B + 16, mAtIdx);
    WriteUnaligned32 ((UINT32 *)(B + 4), N);
    WriteUnaligned32 ((UINT32 *)(B + 8), CH_MP_TX | ((UINT32)(mMpSeq & 0x7FFF) << 16) | BIT31);
    mAtVal[mAtIdx][0] = 0;
    if (AtIsUp (mAtIdx)) {
      mNetAsk = TRUE;
    }

    if (mAtIdx == AtiOffM) {
      mOffAt = Tms;
    } else if (mAtIdx == AtiOnM) {
      AtRadioOn (Tms);
    }

    Log (((mAtIdx == AtiOffM) || (mAtIdx == AtiOffR) || (mAtIdx == AtiOnM)) ? C_YELLOW : C_CYAN, "  t+%4u MIPC > %04x %a", Tms, Rd16 (B + 26), mAtCmd[mAtIdx].What);
    if (!RingSend (Ccism, AT_Q, B, N)) {
      AtNext (AT_ST_NOTX, Tms);
      return;
    }

    mMpSeq++;
    mAtTry++;
    mAtOpen   = TRUE;
    mAtSentAt = Tms;
    return;
  }

  if (!AtSafe (mAtCmd[mAtIdx].Cmd) || (AsciiStrLen (mAtCmd[mAtIdx].Cmd) > sizeof (B) - 24)) {
    Log (C_RED, "  AT refused (not allowed): entry %u", mAtIdx);
    AtNext (AT_ST_NOTX, Tms);
    return;
  }

  // kernel port_dev_write：data0 0、data1＝總長、channel＝tx、reserved 0；序號每個 channel 各自從 0 起、assert bit 1
  ZeroMem (B, sizeof (B));
  N = (UINT32)AsciiStrLen (mAtCmd[mAtIdx].Cmd);
  CopyMem (B + 16, mAtCmd[mAtIdx].Cmd, N);
  B[16 + N] = '\r';
  N        += 17;
  WriteUnaligned32 ((UINT32 *)(B + 4), N);
  WriteUnaligned32 ((UINT32 *)(B + 8), CH_AT_TX | ((UINT32)(mAtSeq & 0x7FFF) << 16) | BIT31);
  mAtVal[mAtIdx][0] = 0;
  if (mAtIdx == AtiIfUp) {
    mEifLock = TRUE;
  } else if (mAtIdx == AtiPdpQ) {
    mCtx1 = FALSE;
  } else if (AtIsAtUp (mAtIdx)) {
    mNetAsk = TRUE;
  } else if (mAtIdx == AtiSmTx) {
    mSmTxSt = 1;                              // 等提示符號
  }

  if (!AtQuiet ()) {
    Log ((mAtIdx == AtiOn) || (mAtIdx == AtiOff) || (AsciiStrnCmp (mAtCmd[mAtIdx].Cmd, "AT+EFUN", 7) == 0) ? C_YELLOW : C_CYAN, "  t+%4u AT > %a", Tms, AtShow (mAtIdx));
  }

  if ((mAtIdx == AtiOn) || (mAtIdx == AtiEon) || (mAtIdx == AtiEon0)) {
    AtRadioOn (Tms);
  } else if (mAtIdx == AtiOff) {
    mOffAt = Tms;
  }

  if (!RingSend (Ccism, AT_Q, B, N)) {
    AtNext (AT_ST_NOTX, Tms);
    return;
  }

  mAtSeq++;
  mAtTry++;
  mAtOpen   = TRUE;
  mAtSentAt = Tms;
}

STATIC
UINT32
AtUrcN (
  IN CONST CHAR8  *Name
  )
{
  UINT32  i;

  for (i = 0; (i < URC_N) && (mUrc[i].N != 0); i++) {
    if (AsciiStrCmp (mUrc[i].Name, Name) == 0) {
      return mUrc[i].N;
    }
  }

  return 0;
}

STATIC
VOID
AtReport (
  VOID
  )
{
  STATIC CONST CHAR8  *St[]  = { "not asked", "OK", "ERROR", "no answer", "not sent" };
  STATIC CONST CHAR8  *Reg[] = { "not searching", "registered (home)", "searching", "REFUSED by the network", "unknown", "registered (roaming)" };
  UINT32              i;
  CONST CHAR8         *P;

  for (i = 0; i < 128; i++) {
    if (mChCnt[i] > 3) {
      Log (C_WHITE, "  channel %u: %u packets while the radio was on", i, mChCnt[i]);
    }
  }

  for (i = 0; (i < URC_N) && (mUrc[i].N != 0); i++) {
    if (mUrc[i].N > 2) {
      Log (C_WHITE, "  notice %a: %u times", mUrc[i].Name, mUrc[i].N);
    }
  }

  if (mUrcOther > 5) {
    Log (C_WHITE, "  other text lines: %u", mUrcOther);
  }

  Log (C_CYAN, "MD AT RESULT ready-notice %u, asked %u rounds, radio on t+%u off t+%u, last command done at t+%u", mAtEind, mAtRounds, mOnAt, mOffAt, mAtDoneAt);
  for (i = 0; i < AT_N; i++) {
    if ((mAtSt[i] == AT_ST_NONE) || ((mAtSt[i] == AT_ST_OK) && (mAtVal[i][0] == 0))) {
      continue;                               // 沒送過，或 OK 而沒有內容：不佔黑盒子
    }

    Log (C_WHITE, "  AT %-20a %-14a %-9a %a", mAtCmd[i].What, (AsciiStrStr (mAtCmd[i].Cmd, "\"") != NULL) ? "(APN)" : ((i >= AtiCaSet) && (i <= AtiCaList)) ? "-" : mAtCmd[i].Cmd, St[mAtSt[i]], mAtVal[i]);
  }

  P = mAtVal[AtiPin];
  Log (C_CYAN, "MD RADIO signal best %d of 31 (-1 = none), 4G: %a, 5G: %a", (INT32)mSigBest - 1,
       (mReg4 < ARRAY_SIZE (Reg)) ? Reg[mReg4] : "no answer", (mReg5 < ARRAY_SIZE (Reg)) ? Reg[mReg5] : "no answer");
  if (!mAtSetSent) {
    Log (C_YELLOW, "MD RADIO RESULT not tested: the radio was never switched on");
  } else if (mMdEx) {
    Log (C_RED, "MD RADIO RESULT the modem crashed %a", (mRegAt != 0) ? "AFTER it had registered" : "before it registered");
  } else if (mRegAt != 0) {
    Log (C_GREEN, "MD RADIO RESULT registered with the network after %u ms: %a", mRegAt - mOnAt, mAtVal[AtiCops]);
  } else if (mAtSt[AtiOn] == AT_ST_ERR) {
    Log (C_YELLOW, "MD RADIO RESULT the modem refused to switch the radio on: %a", mAtVal[AtiOn]);
  } else if (AsciiStrCmp (P, "+CPIN: READY") != 0) {
    Log (C_YELLOW, "MD RADIO RESULT not registered: SIM card not ready (%a)", P);
  } else {
    Log (C_YELLOW, "MD RADIO RESULT not registered: %a", ((mReg4 == 3) || (mReg5 == 3)) ? "the network REFUSED this card or phone" :
         (mSigBest != 0) ? "a signal was found, but no network accepted it in time" : "no signal was found");
  }

  for (i = 1; i <= RD_N; i++) {
    if (mRd[i].OnAt != 0) {
      Log (C_CYAN, "MD ROUND %c %a (%u ms); opening a link: %a", 'A' + i - 1, (mRd[i].RegAt != 0) ? "registered" : "not registered",
           (mRd[i].RegAt != 0) ? mRd[i].RegAt - mRd[i].OnAt : 0, (mRd[i].Up[0] != 0) ? mRd[i].Up : "not tried");
    }
  }

  if (mRegAt != 0) {
    if (mMpUp || (mAtUpOk && (mIfUp != 0))) {
      Log (C_GREEN, "MD DATA RESULT the operator gave a data link in round %c: IPv4 %a, IPv6 %a", 'A' + mRound - 1, mIf4 ? "yes" : "no", mIf6 ? "yes" : "no");
    } else if (mAtUpOk) {
      Log (C_YELLOW, "MD DATA RESULT the data link opened, but the modem reported no address: %a", mAtVal[AtiAct2]);
    } else {
      Log (C_YELLOW, "MD DATA RESULT no data link; last failure: %a; attached %a; link events %u, links the modem opened by itself %u", mAtVal[AtiEer], mPushed ? "after CGATT=1" : "BY ITSELF", AtUrcN ("+CGEV"), mIfUp);
    }
  }

  DpReport ();
  if (mAtDead) {
    Log (C_YELLOW, "MD AT     the AT channel got stuck; the rest went over MIPC");
  }

  if (mKmKeep) {
    return;
  }

  if (mAtSetSent && (mAtSt[AtiOffM] == AT_ST_OK)) {
    Log (C_GREEN, "MD RADIO   switched off over MIPC");
  } else if (mAtSetSent && (mAtSt[AtiOff] != AT_ST_OK)) {
    Log (C_YELLOW, "MD RADIO   switching off was not confirmed (AT %a, MIPC %a); the modem is powered off next anyway", St[mAtSt[AtiOff]], St[mAtSt[AtiOffM]]);
  }
}

/** 掃一個佇列的 rx ring，解出所有完整封包並處理。 **/
STATIC
VOID
RingServeQ (
  IN CONST SMEM_REG  *Ccism,
  IN UINT32          Q,
  IN UINTN           Qb,
  IN UINT32          Tms
  )
{
  UINT32  Len;
  UINT32  Rd;
  UINT32  Wr;
  UINT32  Avail;
  UINT32  H[2];
  UINT32  F[2];
  UINT32  N;
  UINT32  Tot;
  UINT32  Ch;
  UINT32  Guard;
  CHAR8   Hx[48];

  Len = mRxQ98[Q];
  if (Len == 0) {
    return;
  }

  for (Guard = 0; Guard < 64; Guard++) {
    Rd = MmioRead32 (Qb + 8);
    Wr = MmioRead32 (Qb + 12);
    if ((Rd == Wr) || (Rd >= Len) || (Wr >= Len)) {
      return;
    }

    Avail = (Wr >= Rd) ? (Wr - Rd) : (Len - Rd + Wr);
    if (Avail < 8 + 16 + 8) {
      return;
    }

    RingRead (Qb + 32, Len, Rd, (UINT8 *)H, 8);
    N   = H[1];
    Tot = 8 + ((N + 7) & ~7U) + 8;
    if ((H[0] != PKG_HDR) || (N < 16) || (N > RPC_MAX_PKT) || (Tot > Avail)) {
      Log (C_RED, "  RX q%u bad pkg hdr %x len %x avail %x r %x w %x", Q, H[0], N, Avail, Rd, Wr);
      MmioWrite32 (Qb + 8, Wr);     // 丟掉這段，避免卡死
      return;
    }

    RingRead (Qb + 32, Len, (Rd + 8) % Len, mPkt, (N + 7) & ~7U);
    RingRead (Qb + 32, Len, (Rd + 8 + ((N + 7) & ~7U)) % Len, (UINT8 *)F, 8);
    MmioWrite32 (Qb + 8, (Rd + Tot) % Len);
    Barrier ();
    mRxPkts++;
    Ch = ReadUnaligned32 ((UINT32 *)(mPkt + 8)) & 0xFFFF;
    if (Ch == CH_FS_RX) {             // v0.9：檔案服務（自己記 log）
      mFsPkts++;
      FsRx (Ccism, Q, mPkt, N, Tms);
      continue;
    }

    if (Ch == CH_RPC_RX) {            // v0.9：RpcServe 自己記一行
      RpcServe (Ccism, Q, mPkt, N);
      continue;
    }

    if ((Ch == CH_AT_RX) && (Q == AT_Q)) {   // v0.26：AT 回應（內容先蓋掉長數字才印）
      AtRx (mPkt + 16, N - 16, Tms);
      continue;
    }

    if ((Ch == CH_MP_RX) && (Q == AT_Q)) {   // v0.34
      MpRx (mPkt + 16, N - 16, Tms);
      continue;
    }

    if (Ch == CH_STATUS_RX) {
      mPollAck = TRUE;
      if (mKmPolls > 1) {
        continue;                               // 第一次之後不印：每 15 秒一次
      }
    }

    if (mAtSetSent && (Ch < 128) && (Ch != CH_STATUS_RX) && (Ch != CH_CONTROL_RX)) {   // v0.29：同一個 channel 只印前 3 包
      if (++mChCnt[Ch] > 3) {
        continue;
      }
    }

    Log (
      C_CYAN,
      "  t+%4u RX q%u ch %u len %u d0 %x d1 %x w2 %x res %x%a",
      Tms,
      Q,
      Ch,
      N,
      ReadUnaligned32 ((UINT32 *)mPkt),
      ReadUnaligned32 ((UINT32 *)(mPkt + 4)),
      ReadUnaligned32 ((UINT32 *)(mPkt + 8)),
      ReadUnaligned32 ((UINT32 *)(mPkt + 12)),
      (F[0] == PKG_FTR) ? "" : " FTR?"
      );
    if (mAtSetSent && (N > 16) && (Ch != CH_STATUS_RX)) {   // v0.27：SIM 開了之後可能帶識別碼：內容不印
      continue;
    }

    if (N > 16) {
      Hex (Hx, sizeof (Hx), mPkt + 16, (N - 16 < 16) ? N - 16 : 16);
      Log (C_WHITE, "     +10 %a", Hx);
    }

    if (N > 32) {
      Hex (Hx, sizeof (Hx), mPkt + 32, (N - 32 < 16) ? N - 32 : 16);
      Log (C_WHITE, "     +20 %a", Hx);
    }

    if (Ch == CH_STATUS_RX) {
      mPollAck = TRUE;
      Log (C_GREEN, "  *** MD answered the status poll at t+%u ms -> MD ALIVE ***", Tms);
    }

    // kernel ccci_fsm_recv_control_packet：只看 data[1]（0＝HS1／HS2，用 reserved 分）；data[0] 是 0xFFFFFFFF，不能拿來判斷
    if (Ch == CH_CONTROL_RX) {
      if ((ReadUnaligned32 ((UINT32 *)(mPkt + 4)) == 0) && (ReadUnaligned32 ((UINT32 *)(mPkt + 12)) != MD_INIT_CHK_ID)) {
        mHs2 = TRUE;
        Log (C_GREEN, "  *** HS2 received at t+%u ms -> MD READY ***", Tms);
      } else {
        Log (C_YELLOW, "  control message %x (4 EX, 5 DRV_VER, 6 EX_REC_OK, 8 EX_PASS)", ReadUnaligned32 ((UINT32 *)(mPkt + 4)));
      }
    }
  }
}

/** 把 Src（最多 Max 位元組，遇 NUL 停）轉成可印字串。 **/
STATIC
VOID
SafeStr (
  OUT CHAR8        *Dst,
  IN  UINTN        DstSize,
  IN  CONST UINT8  *Src,
  IN  UINTN        Max
  )
{
  UINTN  i;

  for (i = 0; (i < Max) && (i + 1 < DstSize) && (Src[i] != 0); i++) {
    Dst[i] = ((Src[i] >= 0x20) && (Src[i] < 0x7F)) ? (CHAR8)Src[i] : '.';
  }

  Dst[i] = 0;
}

STATIC
VOID
MdExDecode (
  IN CONST SMEM_REG  *Mdss
  )
{
  STATIC UINT8  Ex[0x200];
  UINT32        i;
  UINT32        Cores;
  CHAR8         S[80];
  CHAR8         Hx[48];

  for (i = 0; i < sizeof (Ex); i += 4) {
    *(UINT32 *)(Ex + i) = MmioRead32 ((UINTN)Mdss->ApPhy + i);
  }

  Cores = ReadUnaligned32 ((UINT32 *)(Ex + 4));
  Log (C_RED, "  EX overview ver %08x cores %u", ReadUnaligned32 ((UINT32 *)Ex), Cores);
  for (i = 0; (i < Cores) && (i < 5); i++) {
    SafeStr (S, sizeof (S), Ex + 8 + i * 12, 11);
    Log (C_RED, "  EX core %u %a%a", i, S, Ex[8 + i * 12 + 11] ? "  <- OFFENDER" : "");
  }

  Log (
    C_RED,
    "  EX type %04x fmt %u class %u elm %u vpe %u tc %u",
    ReadUnaligned16 ((UINT16 *)(Ex + 0x44)),
    Ex[0x46],
    Ex[0x47],
    Ex[0x48],
    Ex[0x49],
    Ex[0x4A]
    );
  if (Ex[0x47] == 0) {
    SafeStr (S, sizeof (S), Ex + 0x4C, 72);
    Log (C_RED, "  EX ASSERT file %a", S);
    if (AsciiStrLen (S) >= 72) {
      SafeStr (S, sizeof (S), Ex + 0x4C + 72, 72);
      Log (C_RED, "  EX ASSERT file+ %a", S);
    }

    Log (
      C_RED,
      "  EX ASSERT line %u p1 %x p2 %x p3 %x lr %x",
      ReadUnaligned32 ((UINT32 *)(Ex + 0x14C)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x150)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x154)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x158)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x15C))
      );
  } else {
    SafeStr (S, sizeof (S), Ex + 0x58, 8);
    Log (
      C_RED,
      "  EX FATAL code %x %x %x offender %a",
      ReadUnaligned32 ((UINT32 *)(Ex + 0x4C)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x50)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x54)),
      S
      );
    Log (
      C_RED,
      "  EX FATAL pc %x lr %x sp %x addr %x cause %x st %x",
      ReadUnaligned32 ((UINT32 *)(Ex + 0x70)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x74)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x6C)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x78)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x7C)),
      ReadUnaligned32 ((UINT32 *)(Ex + 0x68))
      );
    SafeStr (S, sizeof (S), Ex + 0x80, 72);
    Log (C_RED, "  EX FATAL file %a", S);
  }

  for (i = 0x40; i < 0x180; i += 16) {
    Hex (Hx, sizeof (Hx), Ex + i, 16);
    Log (C_WHITE, "  EX %03x %a", i, Hx);
  }

}

// ---------- CCB 控制區（v0.11） ----------
#define ID_CCB_CTRL     4

#define CCB_NUM         20

#define CCB_ENTRY_SIZE  0x40

#define CCB_GUARD_END   0xEEFF0011U

typedef struct {
  UINT32    User;                     // SMEM_USER_CCB_DHL 1／CCB_MD_MONITOR 2／CCB_META 3
  UINT32    DlPage;
  UINT32    UlPage;
  UINT32    DlSize;
  UINT32    UlSize;
} CCB_CFG;

// 手機 vendor_dlkm 的 ccci_md_all.ko：ccb_configs[20]（與真機開機紀錄的各使用者總長 458752／32768／1064960 相符）
STATIC CONST CCB_CFG  mCcbCfg[CCB_NUM] = {
  { 1, 1024,  1024,  32768,  32768  },
  { 1, 20480, 128,   122880, 128    },
  { 1, 512,   1024,  36864,  32768  },
  { 1, 512,   128,   32768,  128    },
  { 1, 512,   128,   32768,  128    },
  { 1, 512,   128,   131072, 128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   128,    128    },
  { 1, 128,   128,   640,    128    },
  { 2, 512,   1024,  16384,  16384  },
  { 3, 66560, 66560, 532480, 532480 }
};

STATIC SMEM_REG  mCcbCtl;

STATIC BOOLEAN   mCcbOk = FALSE;

/** 一個方向（DL 或 UL）的 0x20 B：guard、alloc、free、read、write 五個 0，然後頁大小、緩衝大小、結尾標記。 **/
STATIC
UINT32
CcbWord (
  IN UINT32  Entry,
  IN UINT32  Word                     // 0～15；0～7＝DL、8～15＝UL
  )
{
  switch (Word) {
    case 5:
      return mCcbCfg[Entry].DlPage;
    case 6:
      return mCcbCfg[Entry].DlSize;
    case 13:
      return mCcbCfg[Entry].UlPage;
    case 14:
      return mCcbCfg[Entry].UlSize;
    case 7:
    case 15:
      return CCB_GUARD_END;
    default:
      return 0;
  }
}

// ---------- 檔案服務的「磁碟」：UEFI 在開機時把 \klimt\md\fs 整包放進 RAM，這裡只讀 ----------
STATIC CONST KMF_ENT  *mPk      = NULL;
STATIC CONST UINT8    *mPkBase  = NULL;
STATIC UINT32         mPkN      = 0;

/** 包裡找 P（不分大小寫）；RAM 裡已經刪過上層資料夾的不算。 **/
STATIC
CONST KMF_ENT *
PkFind (
  IN CONST CHAR8  *P
  )
{
  UINT32  i;

  if (FcHidden (P)) {
    return NULL;
  }

  for (i = 0; i < mPkN; i++) {
    if (AsciiStriCmp (mPk[i].Path, P) == 0) {
      return &mPk[i];
    }
  }

  return NULL;
}

/** 檢查整包的內容，接上來。 **/
STATIC
BOOLEAN
PkAttach (
  IN CONST UINT8  *Base,
  IN UINT32       Size
  )
{
  CONST KMF_HEAD  *H;
  CONST KMF_ENT   *E;
  UINT32          i;
  UINT32          k;

  H = (CONST KMF_HEAD *)Base;
  if ((Size < sizeof (*H)) || (H->Magic != KMF_MAGIC) || (H->Count == 0) || (H->Count > KMF_MAX) || (H->Bytes != Size) ||
      ((UINT64)sizeof (*H) + (UINT64)H->Count * sizeof (KMF_ENT) > Size))
  {
    return FALSE;
  }

  E = (CONST KMF_ENT *)(H + 1);
  for (i = 0; i < H->Count; i++) {
    for (k = 0; (k < KMF_PATH) && (E[i].Path[k] != 0); k++) {
    }

    if ((k == 0) || (k >= FS_PATH_MAX) || (E[i].Path[0] != '\\') || ((E[i].IsDir == 0) && ((E[i].Off > Size) || (E[i].Size > Size - E[i].Off)))) {
      return FALSE;
    }
  }

  mPk     = E;
  mPkN    = H->Count;
  mPkBase = Base;
  return TRUE;
}

STATIC
INT32
FcNew (
  IN CONST CHAR8  *P
  )
{
  FS_CACHE  *C;
  UINT32    i;
  UINT32    h;

  // 改名成 '?' 的（刪除時還開著的檔案）：沒有人開著了就拿來重用，Windows 會一直跑，不能只增不減
  for (i = 0; i < mFcCnt; i++) {
    if (mFc[i].Path[0] != '?') {
      continue;
    }

    for (h = 1; h <= FS_HANDLES; h++) {
      if ((mFh[h].Kind == 1) && (mFh[h].Fc == i)) {
        break;
      }
    }

    if (h > FS_HANDLES) {
      break;
    }
  }

  if (i >= FS_CACHE_MAX) {
    Log (C_RED, "  FS cache full (%u entries)", mFcCnt);
    return -1;
  }

  C = &mFc[i];
  if (i == mFcCnt) {
    mFcCnt++;
  } else if (C->Data != NULL) {
    MdFree (C->Data);
  }

  ZeroMem (C, sizeof (*C));
  AsciiStrCpyS (C->Path, FS_PATH_MAX, P);
  return (INT32)i;
}

/** stat：P 存在就回 TRUE（RAM 優先，再看包）。 **/
STATIC
BOOLEAN
FsStat (
  IN  CONST CHAR8  *P,
  OUT BOOLEAN      *IsDir,
  OUT UINT32       *Size,
  OUT UINT32       *Mtime OPTIONAL
  )
{
  INT32          x;
  CONST KMF_ENT  *E;

  if (Mtime != NULL) {
    *Mtime = 0;
  }

  x = FcFind (P);
  if (x >= 0) {
    if (mFc[x].Deleted) {
      return FALSE;
    }

    *IsDir = (BOOLEAN)mFc[x].IsDir;
    *Size  = mFc[x].IsDir ? FS_CLUSTER : mFc[x].Size;
    if (Mtime != NULL) {
      *Mtime = mFc[x].Mtime;
    }

    return TRUE;
  }

  E = PkFind (P);
  if (E != NULL) {
    *IsDir = (BOOLEAN)(E->IsDir != 0);
    *Size  = (E->IsDir != 0) ? FS_CLUSTER : E->Size;
    return TRUE;
  }

  if (FsVirtRoot (P)) {
    *IsDir = TRUE;
    *Size  = FS_CLUSTER;
    return TRUE;
  }

  return FALSE;
}

/** 找（必要時從包裡抄一份）。回快取索引；不存在（或已刪除）回 -1；讀不進來回 -2。 **/
STATIC
INT32
FcGet (
  IN CONST CHAR8  *P
  )
{
  INT32          x;
  CONST KMF_ENT  *E;
  UINT8          *Buf;

  x = FcFind (P);
  if (x >= 0) {
    return mFc[x].Deleted ? -1 : x;
  }

  E = PkFind (P);
  if (E == NULL) {
    if (!FsVirtRoot (P)) {
      return -1;
    }

    x = FcNew (P);
    if (x >= 0) {
      mFc[x].IsDir = 1;
    }

    return (x >= 0) ? x : -2;
  }

  Buf = NULL;
  if ((E->IsDir == 0) && (E->Size > 0)) {
    Buf = MdAlloc (E->Size);
    if (Buf == NULL) {
      Log (C_RED, "  FS %a: no memory for %u bytes", FsShort (P), E->Size);
      return -2;
    }

    CopyMem (Buf, mPkBase + E->Off, E->Size);
  }

  x = FcNew (P);
  if (x < 0) {
    if (Buf != NULL) {
      MdFree (Buf);
    }

    return -2;
  }

  mFc[x].OnDisk = 1;
  mFc[x].IsDir  = (E->IsDir != 0) ? 1 : 0;
  if (Buf != NULL) {
    mFc[x].Data = Buf;
    mFc[x].Size = E->Size;
    mFc[x].Cap  = E->Size;
  }

  return x;
}

/** 列出資料夾 Dir 的內容（包裡的＋RAM 新建的，排除已刪除）到 Ents。回筆數或錯誤碼。 **/
STATIC
INT32
FsList (
  IN  CONST CHAR8  *Dir,
  OUT FS_ENT       **Ents
  )
{
  FS_ENT       *E;
  UINT32       n;
  BOOLEAN      IsDir;
  UINT32       Sz32;
  UINTN        k;
  INT32        x;
  UINT32       i;
  UINTN        Dl;
  CONST CHAR8  *Nm;
  BOOLEAN      Dup;

  if (!FsStat (Dir, &IsDir, &Sz32, NULL)) {
    return FsMissErr (Dir);                // opendir ENOENT／ENOTDIR
  }

  if (!IsDir) {
    return FSE_GENERAL;                    // ENOTDIR
  }

  E = MdZalloc (sizeof (FS_ENT) * FS_LIST_MAX);
  if (E == NULL) {
    return FSE_GENERAL;
  }

  n  = 0;
  Dl = AsciiStrLen (Dir);
  x  = FcFind (Dir);
  if (((x < 0) || !mFc[x].Opaque) && !FcHidden (Dir)) {
    for (i = 0; (i < mPkN) && (n < FS_LIST_MAX); i++) {
      if (!FsUnder (mPk[i].Path, Dir)) {
        continue;
      }

      Nm = mPk[i].Path + Dl + 1;
      if (AsciiStrStr (Nm, "\\") != NULL) {
        continue;                          // 更深一層
      }

      AsciiStrnCpyS (E[n].Name, FS_NAME_MAX, Nm, FS_NAME_MAX - 1);
      E[n].Attr = (mPk[i].IsDir != 0) ? FS_ATTR_DIR : 0;
      E[n].Size = (mPk[i].IsDir != 0) ? FS_CLUSTER : mPk[i].Size;
      x         = FcFind (mPk[i].Path);
      if (x >= 0) {
        if (mFc[x].Deleted) {
          continue;
        }

        E[n].Attr = mFc[x].IsDir ? FS_ATTR_DIR : 0;
        E[n].Size = mFc[x].IsDir ? FS_CLUSTER : mFc[x].Size;
      }

      n++;
    }
  }

  // RAM 裡有、上面沒列到的項目
  for (i = 0; (i < mFcCnt) && (n < FS_LIST_MAX); i++) {
    if (mFc[i].Deleted || !FsUnder (mFc[i].Path, Dir)) {
      continue;
    }

    Nm = mFc[i].Path + Dl + 1;
    if (AsciiStrStr (Nm, "\\") != NULL) {
      continue;                            // 更深一層
    }

    Dup = FALSE;
    for (k = 0; (k < n) && !Dup; k++) {
      Dup = (BOOLEAN)(AsciiStriCmp (E[k].Name, Nm) == 0);
    }

    if (!Dup) {
      AsciiStrnCpyS (E[n].Name, FS_NAME_MAX, Nm, FS_NAME_MAX - 1);
      E[n].Attr = mFc[i].IsDir ? FS_ATTR_DIR : 0;
      E[n].Size = mFc[i].IsDir ? FS_CLUSTER : mFc[i].Size;
      n++;
    }
  }

  *Ents = E;
  return (INT32)n;
}

STATIC
BOOLEAN
MapWc (
  IN UINT64  Base,
  IN UINT64  Len
  )
{
  if (!KpMap (Base, Len)) {
    Log (C_RED, "  map %lx+%lx failed", Base, Len);
    return FALSE;
  }

  return TRUE;
}

// ======================================================================
//  Windows 這一側：接手 UEFI 留下的東西、放行、一直服務
// ======================================================================
#define KM_POLL_MS       15000U            // 每隔多久問一次數據機還在不在（真機 kernel 也是 15 s）
#define KM_POLL_WAIT_MS  5000U
#define KM_STAT_MS       60000U

STATIC BOOLEAN   mKmReady = FALSE;
STATIC SMEM_REG  mKmCcism;
STATIC SMEM_REG  mKmMdss;
STATIC UINT32    mKmDpUp;
STATIC KMN_NOTE  mKmNote;
STATIC UINT32    mKmDpCg;
STATIC UINT32    mKmDpCk;

/** 檔案服務要用的記憶體。 **/
STATIC
BOOLEAN
FsInit (
  VOID
  )
{
  UINTN  i;

  mFc    = MdZalloc (sizeof (FS_CACHE) * FS_CACHE_MAX);
  mFh    = MdZalloc (sizeof (FS_HND) * (FS_HANDLES + 1));
  mFsRsp = MdZalloc (FS_BUF_MAX + 64);
  if ((mFc == NULL) || (mFh == NULL) || (mFsRsp == NULL)) {
    return FALSE;
  }

  for (i = 0; i < FS_SLOTS; i++) {
    mFsSlot[i] = MdZalloc (FS_BUF_MAX + 16);
    if (mFsSlot[i] == NULL) {
      return FALSE;
    }
  }

  return TRUE;
}

/** 從 KMS_STATE 裡抄 N 個位元組出來（自己配置）。Off 不對或沒記憶體回 NULL。 **/
STATIC
VOID *
KmTake (
  IN CONST KMS_STATE  *S,
  IN UINT64           Off,
  IN UINT64           N
  )
{
  VOID  *P;

  if ((Off < sizeof (*S)) || ((Off & 7) != 0) || (N == 0) || (N > S->Bytes) || (Off > S->Bytes - N)) {
    return NULL;
  }

  P = MdAlloc ((UINTN)N);
  if (P != NULL) {
    CopyMem (P, (CONST UINT8 *)S + Off, (UINTN)N);
  }

  return P;
}

/** 接上 UEFI 服務到一半的狀態：序號、檔案快取、開著的檔案。全部先查過範圍才用。 **/
STATIC
BOOLEAN
KmState (
  IN CONST KMS_STATE  *S,
  IN UINT32           Size
  )
{
  UINT32  i;
  UINT32  Open;
  UINT64  Off;

  if ((Size < sizeof (*S)) || (S->Magic != KMS_MAGIC) || (S->Bytes != Size) || (S->CacheSz != sizeof (FS_CACHE)) || (S->HndSz != sizeof (FS_HND)) ||
      (S->EntSz != sizeof (FS_ENT)) || (S->CacheN > FS_CACHE_MAX) || (S->HndN != FS_HANDLES + 1) || (S->SlotN != FS_SLOTS) || (S->SlotSz != FS_BUF_MAX + 16) ||
      ((S->CacheOff | S->HndOff | S->SlotOff) & 7) || ((UINT64)S->CacheOff + (UINT64)S->CacheN * sizeof (FS_CACHE) > Size) ||
      ((UINT64)S->HndOff + sizeof (FS_HND) * (FS_HANDLES + 1) > Size) || ((UINT64)S->SlotOff + (UINT64)S->SlotSz * FS_SLOTS > Size))
  {
    return FALSE;
  }

  CopyMem (mFc, (CONST UINT8 *)S + S->CacheOff, S->CacheN * sizeof (FS_CACHE));
  for (i = 0; i < S->CacheN; i++) {
    Off         = (UINT64)(UINTN)mFc[i].Data;
    mFc[i].Data = NULL;
    mFc[i].Cap  = 0;
    mFc[i].Path[FS_PATH_MAX - 1] = 0;
    mFcCnt      = i + 1;
    if (Off != 0) {
      mFc[i].Data = KmTake (S, Off, mFc[i].Size);
      if (mFc[i].Data == NULL) {
        return FALSE;
      }

      mFc[i].Cap = mFc[i].Size;
    } else if (mFc[i].IsDir == 0) {
      mFc[i].Size = 0;
    }
  }

  CopyMem (mFh, (CONST UINT8 *)S + S->HndOff, sizeof (FS_HND) * (FS_HANDLES + 1));
  for (i = 0; i <= FS_HANDLES; i++) {            // 先把別人的位址全部拿掉
    Off         = (UINT64)(UINTN)mFh[i].Ents;
    mFh[i].Ents = NULL;
    if (mFh[i].Kind == 2) {
      if ((mFh[i].EntCnt > FS_LIST_MAX) || (mFh[i].EntIdx > mFh[i].EntCnt)) {
        return FALSE;
      }

      if (mFh[i].EntCnt != 0) {
        mFh[i].Ents = KmTake (S, Off, (UINT64)mFh[i].EntCnt * sizeof (FS_ENT));
        if (mFh[i].Ents == NULL) {
          return FALSE;
        }
      }
    } else if ((mFh[i].Kind == 1) && (mFh[i].Fc >= mFcCnt)) {
      return FALSE;
    }

    mFh[i].Pat[FS_NAME_MAX - 1] = 0;
    mFh[i].Dir[FS_PATH_MAX - 1] = 0;
  }

  Open = 0;
  for (i = 0; i < FS_SLOTS; i++) {
    if ((S->SlotOpen[i] == 0) || (S->SlotLen[i] > FS_BUF_MAX)) {
      continue;
    }

    CopyMem (mFsSlot[i], (CONST UINT8 *)S + S->SlotOff + i * S->SlotSz, S->SlotLen[i]);
    mFsSlotLen[i]  = S->SlotLen[i];
    mFsSlotOpen[i] = TRUE;
    Open++;
  }

  mRpcTxSeq  = (UINT16)S->RpcSeq;
  mFsTxSeq   = (UINT16)S->FsSeq;
  mKmPolls   = S->PollSeq;
  mFsCwH     = (INT32)S->CwH;
  mFsCrH     = (INT32)S->CrH;
  CopyMem (mFsCrDe, S->CrDe, sizeof (mFsCrDe));
  mFcOpaque  = S->Opaque;
  mAmmsState = (INT32)S->AmmsState;
  mAmmsTotal = S->AmmsTotal;
  mAtEind    = (BOOLEAN)(S->Eind != 0);
  mHs2       = TRUE;
  Log (C_GREEN, "KM UEFI served the modem until %u ms: ready after %u ms, alive %u, notice %u, %u packets, %u file requests, %u files in RAM, %u half-received", S->EndMs, S->Hs2Ms,
       S->Alive, S->Eind, S->Rx, S->Fs, mFcCnt, Open);
  return TRUE;
}

/**
  看 UEFI 留下的那一塊對不對，接上來。H＝整塊對映後的位址（一般記憶體，只讀）。
  回 FALSE＝不能用，原因已經印了；這時沒有碰過任何硬體。
**/
BOOLEAN
KmAttach (
  IN CONST KMH_HEADER  *H,
  IN BOOLEAN           Deep
  )
{
  KMH_HEADER   C;
  CONST UINT8  *B;
  BOOLEAN      IsDir;
  UINT32       Sz;

  B = (CONST UINT8 *)H;
  CopyMem (&C, H, sizeof (C));
  C.HdrSum = 0;
  C.State  = 0;
  if ((H->Magic != KMH_MAGIC) || (H->Version != KMH_VERSION) || (H->HdrBytes != sizeof (KMH_HEADER)) || (H->Size != KMH_SIZE) || (H->HdrSum != (UINT32)KmhSum (&C, sizeof (C)))) {
    Log (C_RED, "KM handover block is damaged or from another UEFI version (magic %08x version %u); this driver needs KlimtMdProbeDxe v0.45 or v0.46", H->Magic, H->Version);
    return FALSE;
  }

  if ((H->TagOff < KMH_HDR) || (H->TagSize > TAG_MAX_SIZE) || (H->DrdiSize == 0) || (H->DpSize < DP_MEM_SZ) ||
      ((UINT64)H->TagOff + H->TagSize > KMH_SIZE) || ((UINT64)H->DrdiOff + H->DrdiSize > KMH_SIZE) || ((UINT64)H->FsOff + H->FsSize > KMH_SIZE) ||
      ((UINT64)H->DpOff + H->DpSize > KMH_SIZE) || ((H->DrdiOff | H->FsOff | H->TagOff | H->StOff) & 7) || ((UINT64)H->StOff + H->StSize > KMH_SIZE) || (H->DpOff & 0xFFFF))
  {
    Log (C_RED, "KM handover block: parts out of range");
    return FALSE;
  }

  if (Deep && ((KmhSum (B + H->TagOff, H->TagSize) != H->TagSum) || (KmhSum (B + H->DrdiOff, H->DrdiSize) != H->DrdiSum) || (KmhSum (B + H->FsOff, H->FsSize) != H->FsSum) || (KmhSum (B + H->StOff, H->StSize) != H->StSum))) {
    Log (C_RED, "KM handover block: contents changed since UEFI wrote them");
    return FALSE;
  }

  mSmemNc    = H->SmemNc;
  mSmemNcSz  = H->SmemNcSz;
  mSmemC     = H->SmemC;
  mSmemCSz   = H->SmemCSz;
  mBootExp   = H->BootExp;
  mMdRomSize = H->MdRomSize;
  mTagBuf    = (UINT8 *)(UINTN)(B + H->TagOff);
  mTagSize   = H->TagSize;
  mDrdiMem   = B + H->DrdiOff;
  mDrdiSize  = H->DrdiSize;
  mDpMem     = H->Base + H->DpOff;
  mKmDpUp    = H->DpUp;
  mKmDpCg    = H->DpCg;
  mKmDpCk    = H->DpCk;
  if (!FsInit () || !PkAttach (B + H->FsOff, H->FsSize)) {
    Log (C_RED, "KM no memory, or the file pack is not readable");
    return FALSE;
  }

  if (!FsStat ("\\klimt\\md\\fs\\nvdata_md\\NVRAM\\NVD_IMEI\\NV01_000", &IsDir, &Sz, NULL) || IsDir || (Sz == 0)) {
    Log (C_RED, "KM file pack: the first file the modem asks for is missing");
    return FALSE;
  }

  if (!KmState ((CONST KMS_STATE *)(CONST VOID *)(B + H->StOff), H->StSize)) {
    Log (C_RED, "KM the service state from UEFI is not readable");
    return FALSE;
  }

  CopyMem (&mKmNote, B + KMN_OFF, sizeof (mKmNote));
  FindSmem (ID_MD_DRDI, &mDrdiSmem);
  mDrdiOk = (BOOLEAN)(mDrdiSmem.Found && (mDrdiSmem.Size == DRDI_SMEM_SIZE) && InSmem (&mDrdiSmem) && !mDrdiSmem.IsC);
  if (!mDrdiOk) {
    Log (C_RED, "KM DRDI shared memory unusable");
    return FALSE;
  }

  Log (C_GREEN, "KM handover from UEFI %x at %lx: %u files (%u KB), DRDI %u KB; modem started at %u ms, first handshake after %u ms, power %08x", H->UefiVer, H->Base, mPkN, H->FsSize >> 10, H->DrdiSize >> 10, H->GoMs, H->Hs1Ms, H->PwrCon);
  mKmReady = TRUE;
  return TRUE;
}

/** 接手：數據機在 UEFI 裡已經就緒、射頻關著。核對它還好好的，接著服務。Windows 這邊不呼叫安全韌體。 **/
BOOLEAN
KmBoot (
  VOID
  )
{
  UINT8         B[16];
  SMEM_REG      R;
  UINT32        Rch;
  UINT32        Need;
  UINT32        i;
  UINT32        t;
  CHAR8         Hh[48];

  if (!mKmReady) {
    return FALSE;
  }

  t = MmioRead32 (SPM_MD1_PWR_CON);
  if ((t & (PWR_ON | PWR_ACK)) != (PWR_ON | PWR_ACK)) {
    Log (C_RED, "KM the modem has lost its power since UEFI (%08x)", t);
    return FALSE;
  }

  FindSmem (ID_CCISM_MCU, &mKmCcism);
  FindSmem (ID_MDSS_DBG, &mKmMdss);
  Need = 0;
  for (i = 0; i < QUEUE_NUM; i++) {
    Need += RBF_CTL_LEN + mRxQ98[i] + mTxQ98[i];
  }

  if (!mKmCcism.Found || !mKmMdss.Found || (mKmCcism.Size < Need) || !InSmem (&mKmCcism) || !InSmem (&mKmMdss) || (mKmMdss.Size < 32) ||
      !MapWc (mSmemNc, mSmemNcSz))
  {
    Log (C_RED, "KM shared memory layout check failed");
    return FALSE;
  }

  for (t = 0; t < ARRAY_SIZE (mClearIds); t++) {        // 內容 UEFI 清好了，這裡只接上
    FindSmem (mClearIds[t], &R);
    if (R.Found && R.IsC && (R.Size != 0) && InSmem (&R) && ((R.Flags & BIT3) == 0) && !MapWc (R.ApPhy, R.Size)) {
      Log (C_RED, "KM cannot reach shared memory id %d", mClearIds[t]);
      return FALSE;
    }
  }

  Rch = MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM);
  Log (((Rch & BIT16) == 0) ? C_GREEN : C_RED, "KM modem signal %x, power %08x", Rch, MmioRead32 (SPM_MD1_PWR_CON));
  if (mKmNote.Magic == KMN_MAGIC) {
    Log ((mKmNote.BadMs == 0) ? C_WHITE : C_RED, "KM UEFI looked %u times: OS loader at %u ms, Windows at %u ms, last signal %x, modem error %a%u ms (%x)", mKmNote.Looks, mKmNote.LdrMs,
         mKmNote.EbsMs, mKmNote.LastRch, (mKmNote.BadMs == 0) ? "none / " : "FIRST SEEN AT ", mKmNote.BadMs, mKmNote.BadRch);
  }

  if ((Rch & BIT16) != 0) {
    mMdEx = TRUE;
    Log (C_RED, "KM the modem stopped with an error while it waited for Windows");
    MdExDecode (&mKmMdss);
    for (i = 0; i < CCIF_SRAM_SIZE; i += 16) {       // 開機軌跡也在這裡；機型資料以外沒有別的
      for (t = 0; t < 16; t += 4) {
        *(UINT32 *)(VOID *)(B + t) = MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + i + t);
      }

      Hex (Hh, sizeof (Hh), B, 16);
      Log (C_WHITE, "  SRAM %03x %a", i, Hh);
    }

    return FALSE;
  }

  if (!DpAdopt (mKmDpUp, mKmDpCg, mKmDpCk)) {
    Log (C_YELLOW, "  S3 DPMAIF not usable: %a (going on without data)", mDpWhy);
  }

  KpState ("taking over the modem");
  return TRUE;
}

/**
  一直服務數據機，直到要關機、要停、或數據機死掉。Mode：1＝只開機、不開射頻；2＝註冊 4G、開數據、測一次、留在網路上。
  回傳：0＝照要求停下來、1＝數據機沒有就緒、2＝數據機當掉。
**/
UINT32
KmRun (
  IN UINT32  Mode
  )
{
  UINT32   T0;
  UINT32   t;
  UINT32   i;
  UINT32   Off;
  UINT32   Rch;
  UINT32   Hs2At;
  UINT32   LastRx;
  UINT32   LastPkt;
  UINT32   PollAt;
  UINT32   StatAt;
  UINT32   StopAt;
  UINT32   Silent;
  UINT32   Ret;
  BOOLEAN  Waiting;
  BOOLEAN  Told;
  UINT32   Poll[4];

  mKmMode  = Mode;
  mImsWant = KpImsWanted ();
  T0      = KpMs ();
  Hs2At   = 0;
  LastPkt = 0;
  PollAt  = 0;
  StatAt  = 0;
  StopAt  = 0;
  Silent  = 0;
  Ret     = 0;
  Waiting = FALSE;
  Told    = FALSE;
  for ( ; ; ) {
    t = KpMs () - T0;
    if ((StopAt == 0) && KpStop ()) {
      StopAt = MAX (t, 1);
      mKmStop = TRUE;
      KpState ("stopping");
      Log (C_CYAN, "  t+%4u KM asked to stop, radio is %a", t, (mAtSetSent && (mOffAt == 0)) ? "on, switching it off" : "off");
    }

    // 關機：射頻關了（或沒開過）就走；最多等 8 s
    if ((StopAt != 0) && (!mAtSetSent || mAtDone || (t >= StopAt + RADIO_OFF_MS))) {
      break;
    }

    LastRx = mRxPkts;
    Rch    = MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM);
    if (Rch != 0) {
      MmioWrite32 (CCIF_AP_BASE + CCIF_ACK, Rch);
    }

    if ((Rch & 0xFFFF0000U) != 0) {
      mRchHi++;
      mRchHiMask |= Rch & 0xFFFF0000U;
      if (mRchHi <= 20) {
        Log (((Rch & (BIT16 | BIT21)) != 0) ? C_RED : C_WHITE, "  t+%4u CCIF rch %x (control channel)", t, Rch);
      }
    }

    if ((Rch & BIT16) != 0) {
      mMdEx = TRUE;
      Log (C_RED, "  t+%4u *** MD EXCEPTION_INIT (D2H ch16) ***", t);
      MicroSecondDelay (300000);
      MdExDecode (&mKmMdss);
      Ret = 2;
      break;
    }

    Off = 0;
    for (i = 0; i < QUEUE_NUM; i++) {
      RingServeQ (&mKmCcism, i, (UINTN)(mKmCcism.ApPhy + Off), t);
      Off += RBF_CTL_LEN + mRxQ98[i] + mTxQ98[i];
    }

    if (mHs2 && (Hs2At == 0)) {
      Hs2At  = MAX (t, 1);
      PollAt = t;
      StatAt = t;
      KpState ("modem ready");
    }

    if (!mHs2 && (t >= 15000)) {
      Log (C_RED, "  t+%4u the modem did not get ready", t);
      Ret = 1;
      break;
    }

    if (mRxPkts != LastRx) {
      LastPkt = t;
    }

    if (mHs2 && !Waiting && (t >= PollAt + KM_POLL_MS)) {
      Poll[0]  = 0xFFFFFFFFU;
      Poll[1]  = 0;
      Poll[2]  = CH_STATUS_TX | ((mKmPolls & 0x7FFF) << 16) | BIT31;
      Poll[3]  = 0;
      mPollAck = FALSE;
      PollAt   = t;
      if (RingSend (&mKmCcism, 0, (UINT8 *)Poll, sizeof (Poll))) {
        mKmPolls++;
        Waiting = TRUE;
      }
    } else if (Waiting && (mPollAck || (t >= PollAt + KM_POLL_WAIT_MS))) {
      Waiting = FALSE;
      Silent  = mPollAck ? 0 : Silent + 1;
      if (!mPollAck) {
        Log (C_YELLOW, "  t+%4u the modem did not answer the status question (%u in a row)", t, Silent);
        if (Silent == 3) {
          KpState ("modem does not answer");
        }
      }
    }

    if (mHs2 && (t >= StatAt + KM_STAT_MS)) {
      StatAt = t;
      Log (C_CYAN, "  t+%4u rx %u fs %u rpc %u answers %a, files in RAM %u", t, mRxPkts, mFsOps, mRpcAnswered, (Silent == 0) ? "yes" : "NO", mFcCnt);
      Log (C_CYAN, "  t+%4u NET Windows link %a, sent %u (%u KB), received %u (%u KB), bad %u, ring busy %u, link reopened %u", t,
           mNetUp ? "UP" : "down", mNetOut, (UINT32)RShiftU64 (mDpTxB, 10), mNetIn, (UINT32)RShiftU64 (mDpRxB, 10), mDpBad, mDpBell, mReN);
      Log (C_CYAN, "  t+%4u IMS %a, link %a (number %u, %u packets came here); SMS %a, received %u, sent %u", t, mImsReg ? "REGISTERED" : mImsSet ? "not registered" : "not set up",
           mImsUp ? "up" : "down", mImsIf, mImsPk, (mSmsSt == 2) ? "ready" : "not ready", mSmsIn, mSmsOut);
      Log (C_CYAN, "  t+%4u CALL reports %a, calls now %u", t, (mCaSet >= ARRAY_SIZE (mCaSetCmd)) ? "set up" : "not set up yet", CallCount ());
      KpNetStats ();
    }

    if (mIfUp != 0) {
      DpPoll (t);
      KpNetFlush ();
      N6Step (t);
      NetSend ();
    }

    AtStep (&mKmCcism, t, Hs2At, MAX_INT32);
    KpNetPump (t);
    CtlPush (t);
    if (!mAtDone) {
      Told = FALSE;                           // 緊急號碼可能讓它重新開始
    }

    if (mAtDone && Told && (mKmMode >= 2) && (StopAt == 0) && (Silent == 0) && AtMayAgain ()) {
      if (mAgainAt == 0) {
        mAgainN++;
        mAgainAt = t + ((mKmCycle && (mAgainN == 1)) ? 5000U : (mAgainN <= 2) ? 120000U : 300000U);
        Log (C_CYAN, "  t+%4u KM radio is off, trying again in %u s", t, (mAgainAt - t) / 1000);
        KpState ("radio off, trying again in a while");
      } else if (t >= mAgainAt) {
        AtAgain (t);
        Told = FALSE;
      }
    }

    if (mAtDone && !Told) {
      Told = TRUE;
      AtReport ();
      FsStats ();
      if (mKmMode < 2) {
        KpState ("modem ready, radio off");
      } else if (StopAt == 0) {
        KpState ("radio off, see the log");
      }
    }

    if (mRxPkts == LastRx) {
      KpIdle (((t < LastPkt + 3000) || !mAtDone) ? 1000 : 5000);
    }
  }

  NetLink (FALSE, KpMs () - T0);
  KpNetPump (KpMs () - T0);
  DpStop ();
  if (!Told) {
    AtReport ();
    FsStats ();
  }

  Log ((Ret == 0) ? C_GREEN : C_RED, "KM service ended after %u s: %a", (KpMs () - T0) / 1000, (Ret == 0) ? "as asked" : (Ret == 1) ? "the modem never got ready" : "the modem crashed");
  KpState ((Ret == 0) ? "stopped" : (Ret == 1) ? "modem did not get ready" : "modem crashed");
  return Ret;
}
