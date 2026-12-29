/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtHighMemDxe v1.1（2026-10-08，第 B 階段）—— 把 klimt（MT6991，12 GiB）UEFI 沒用到的 RAM 加進系統記憶體。

  v1.1：第 A 階段（hm1）實機全過（va=40 pa=40、DT rsv 54＝CSV 54、加入 1249 MiB、GCD 1374 MiB、23 段 69 頁 BAD=0，
  含 4 GiB 以上直接讀寫）→ HMEM_LIMIT 拉到全部（所有 23 段加入，約 11.1 GiB）。報告行拆短（hm1 的 merged=2x 被畫面截斷）。
  新增 DMA 驗證（ReadyToBoot 後 20 s）：(1) 回報 UFS／xHCI 的 PciIo DAC 屬性（1＝驅動宣告 64 位元 DMA，緩衝可能在高位）；
  (2) 防護式讀取：低位配「護欄」G、正好高 4 GiB 處配 H＝G＋4 GiB，UFS 與隨身碟各讀 1 MiB 到 H 與低位參考緩衝比 CRC，
  再驗 G 沒被改——若控制器丟掉 bit32 以上，資料只會落進我們自己的 G，不會破壞別人的記憶體。兩次讀取在同一個
  TPL_CALLBACK 回呼內，log 寫入器不會插隊改到隨身碟的 FAT 區。

  （以下為 v1.0 說明）

  背景：KlimtMemInfoLib 只給 UEFI 0x80000000～0x87C80000（124.5 MiB）；HighMemDxe 已關（它會連 GenieZone
  所在的高位址一起加）。Windows 能用的記憶體完全取決於 UEFI 的記憶體地圖。

  可用＝DT /memory（device_type="memory"）減去
        （DT /reserved-memory 所有帶 reg 的子節點 ∪ DTB /memreserve/ ∪ 內建 CSV 54 段（Android live DT，2026-09-30）
         ∪ [0, 0x88800000)），向內 4 KiB 對齊、丟掉 < 1 MiB 的碎片，並在 4 GiB 處切開。

  第 A 階段（HMEM_LIMIT＝4 GiB）：只把 4 GiB 以下的可用段加進 GCD；4 GiB 以上只建頁表、在 ReadyToBoot 後直接讀寫測試
  （沒加入 GCD，沒有任何人會配置到），先驗證 CPU 端（GenieZone stage-2）沒問題。第 B 階段把 HMEM_LIMIT 拉到全部，
  屆時只剩 DMA（UFS／xHCI 宣告 64 位元時緩衝會落在高位）要驗證。

  加入順序：CpuArch->SetMemoryAttributes(WB) 先建頁表 → gDS->AddMemorySpace(SystemMemory, WB|WC|WT|UC)
  → gDS->SetMemorySpaceAttributes(WB)。反過來的話，AddMemorySpace 那一刻記憶體就可被配置，連建頁表要用的頁
  都可能落在還沒映射的新區而 translation fault。只加入 GCD 中仍為 NonExistent 的部分。WC／UC 能力讓
  NonCoherent DMA（UFS／xHCI）也能用新記憶體。任何前置檢查失敗（沒有 FDT HOB、cells 異常、溢位、總量不合理）→ 一律不加。

  ReadyToBoot 後 1 s 經 KlimtDiag 印出（也會進 log.txt）：來源統計、每段範圍與狀態（+ 已加入、t 高位只建頁表、
  = GCD 已有而跳過、x 失敗）、加入結果、GCD 系統記憶體總量、自我測試（已加入段用 AllocateAddress 取頭／中／尾各一頁
  寫讀；高位段直接寫讀頭／中／尾）。測試前先印出該段，萬一出事畫面會停在那一行。
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Guid/FdtHob.h>
#include <Protocol/BlockIo.h>
#include <Protocol/Cpu.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PciIo.h>
#include <Protocol/KlimtDiag.h>
#include <KlimtQuiet.h>

#define HMEM_APPLY      1                       // 0＝乾跑：只計算與印出
#define HMEM_FLOOR      0x88800000ULL           // 以下一律不碰（UEFI 現有記憶體、LK 區、DTB、BL31 起點）
#define HMEM_LIMIT      MAX_UINT64              // v1.1 第 B 階段：全部加入（第 A 階段為 0x100000000）
#define HMEM_DMA_BYTES  0x100000ULL             // DMA 測試讀 1 MiB
#define HMEM_ALIAS      0x100000000ULL          // H＝G＋4 GiB
#define HMEM_MIN_SIZE   0x100000ULL             // 1 MiB
#define HMEM_PAGE       0x1000ULL
#define HMEM_MAX_RSV    192
#define HMEM_MAX_BANK   8
#define HMEM_MAX_RANGE  64
#define HMEM_CAPS       (EFI_MEMORY_WB | EFI_MEMORY_WC | EFI_MEMORY_WT | EFI_MEMORY_UC)
#define HMEM_SANE_MAX   0x400000000ULL          // 可用總量超過 16 GiB 一定是解析錯

#define C_WHITE   0x00FFFFFF
#define C_CYAN    0x0000FFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED     0x00FF0000

#define ST_NONE    0
#define ST_ADDED   1
#define ST_MAPPED  2
#define ST_SKIP    3
#define ST_FAIL    4

// HMEM-PURE-BEGIN
typedef struct {
  UINT64    Base;
  UINT64    End;                                // [Base, End)
} HMEM_RANGE;

/**
  追加一段（Size＝0 忽略；溢位就夾到位址空間頂端；滿了設 *Ovf）。
**/
STATIC
VOID
HmemAdd (
  IN OUT HMEM_RANGE  *A,
  IN OUT UINTN       *N,
  IN     UINTN       Max,
  IN OUT BOOLEAN     *Ovf,
  IN     UINT64      Base,
  IN     UINT64      Size
  )
{
  if (Size == 0) {
    return;
  }

  if (Base + Size < Base) {
    Size = MAX_UINT64 - Base;
  }

  if (*N >= Max) {
    *Ovf = TRUE;
    return;
  }

  A[*N].Base = Base;
  A[*N].End  = Base + Size;
  (*N)++;
}

/**
  依 Base 排序（插入排序，量小）並合併重疊／相鄰段；回傳新段數。
**/
STATIC
UINTN
HmemNormalize (
  IN OUT HMEM_RANGE  *A,
  IN     UINTN       N
  )
{
  UINTN       i;
  UINTN       j;
  UINTN       k;
  HMEM_RANGE  T;

  for (i = 1; i < N; i++) {
    T = A[i];
    j = i;
    while ((j > 0) && (A[j - 1].Base > T.Base)) {
      A[j] = A[j - 1];
      j--;
    }

    A[j] = T;
  }

  if (N == 0) {
    return 0;
  }

  k = 0;
  for (i = 1; i < N; i++) {
    if (A[i].Base <= A[k].End) {
      if (A[i].End > A[k].End) {
        A[k].End = A[i].End;
      }
    } else {
      A[++k] = A[i];
    }
  }

  return k + 1;
}

/**
  把 [B, E) 向內對齊、在 Limit 處切開、丟掉太小的，追加到 Out。
**/
STATIC
VOID
HmemEmit (
  IN     UINT64      B,
  IN     UINT64      E,
  IN     UINT64      Limit,
  IN OUT HMEM_RANGE  *Out,
  IN OUT UINTN       *N,
  IN     UINTN       Max,
  IN OUT BOOLEAN     *Ovf
  )
{
  B = (B + HMEM_PAGE - 1) & ~(HMEM_PAGE - 1);
  E = E & ~(HMEM_PAGE - 1);
  if (E <= B) {
    return;
  }

  if ((B < Limit) && (E > Limit)) {
    HmemEmit (B, Limit, Limit, Out, N, Max, Ovf);
    HmemEmit (Limit, E, Limit, Out, N, Max, Ovf);
    return;
  }

  if ((E - B) < HMEM_MIN_SIZE) {
    return;
  }

  HmemAdd (Out, N, Max, Ovf, B, E - B);
}

/**
  可用＝Bank 減去 Rsv（兩者都必須先 HmemNormalize）。回傳段數。
**/
STATIC
UINTN
HmemSubtract (
  IN     CONST HMEM_RANGE  *Bank,
  IN     UINTN             NB,
  IN     CONST HMEM_RANGE  *Rsv,
  IN     UINTN             NR,
  IN     UINT64            Limit,
  OUT    HMEM_RANGE        *Out,
  IN     UINTN             Max,
  IN OUT BOOLEAN           *Ovf
  )
{
  UINTN   b;
  UINTN   j;
  UINTN   N;
  UINT64  Cur;

  N = 0;
  for (b = 0; b < NB; b++) {
    Cur = Bank[b].Base;
    for (j = 0; (j < NR) && (Cur < Bank[b].End); j++) {
      if (Rsv[j].End <= Cur) {
        continue;
      }

      if (Rsv[j].Base >= Bank[b].End) {
        break;
      }

      if (Rsv[j].Base > Cur) {
        HmemEmit (Cur, Rsv[j].Base, Limit, Out, &N, Max, Ovf);
      }

      Cur = Rsv[j].End;
    }

    if (Cur < Bank[b].End) {
      HmemEmit (Cur, Bank[b].End, Limit, Out, &N, Max, Ovf);
    }
  }

  return N;
}

// HMEM-PURE-END

//
// Android live DT（2026-09-30）/reserved-memory 中 54 段固定、status=okay 的區段（含 no-map 與 map），與 DT 取聯集。
//
STATIC CONST HMEM_RANGE  mCsvRsv[] = {
  { 0x088080000ULL, 0x088090000ULL },   // mblock-1-aee_debug_kinfo
  { 0x088090000ULL, 0x0880A0000ULL },   // mblock-3-minirdump
  { 0x088410000ULL, 0x088420000ULL },   // mblock-6-crypto_hw
  { 0x088800000ULL, 0x088A00000ULL },   // mblock-4-BL31-reserved
  { 0x08BC00000ULL, 0x08C800000ULL },   // mblock-50-debug_met_res-ram
  { 0x08C800000ULL, 0x08CA00000ULL },   // mblock-35-apu_sapu_apurvgzctrlshm
  { 0x08CA00000ULL, 0x08D000000ULL },   // mblock-33-apu_apusys-rv_secure
  { 0x08D000000ULL, 0x08E540000ULL },   // mblock-19-reserve-memory-scp_share
  { 0x08E730000ULL, 0x08EA00000ULL },   // mblock-34-apu_apusys-rv_aee-coredump
  { 0x08EA00000ULL, 0x08EE00000ULL },   // mblock-32-apu_sdsp_mvpugzshmdata
  { 0x08EE00000ULL, 0x08F000000ULL },   // mblock-31-apu_sdsp_mvpugzshmalgo
  { 0x08F000000ULL, 0x090000000ULL },   // mblock-18-scp_aov_reserved
  { 0x090370000ULL, 0x090480000ULL },   // mblock-54-sspm_ap-shared
  { 0x090480000ULL, 0x090700000ULL },   // mblock-21-SSPM-reserved
  { 0x0AEC00000ULL, 0x0AF010000ULL },   // mblock-2-pstore
  { 0x0B8000000ULL, 0x0B92A0000ULL },   // mblock-29-SCP-reserved
  { 0x0BD200000ULL, 0x0BE000000ULL },   // mblock-45-me_vcp_reserved
  { 0x0BE000000ULL, 0x0BE800000ULL },   // mblock-5-aee_lk
  { 0x0BF400000ULL, 0x0BF900000ULL },   // mblock-26-tee-secmem
  { 0x0BFAE0000ULL, 0x0BFC00000ULL },   // mblock-25-MCUPM-reserved
  { 0x0BFC00000ULL, 0x0BFE00000ULL },   // mblock-11-atf-log-reserved
  { 0x0BFFE0000ULL, 0x0BFFF0000ULL },   // mblock-36-ccci_tag_mem
  { 0x0BFFF0000ULL, 0x0C0000000ULL },   // mblock-9-emi_mbist_buf
  { 0x0C0000000ULL, 0x0C0200000ULL },   // mblock-30-mm_ccu_reserved
  { 0x0CA000000ULL, 0x0CC160000ULL },   // mblock-39-ap_md_c_smem
  { 0x0CE000000ULL, 0x0D06C0000ULL },   // mblock-37-md_mem_usage
  { 0x0D1000000ULL, 0x0D1150000ULL },   // mblock-40-md_mem_usage
  { 0x0D2000000ULL, 0x0D88E0000ULL },   // mblock-41-md_mem_usage
  { 0x0D8900000ULL, 0x0D8EC0000ULL },   // mblock-42-md_mem_usage
  { 0x0E8000000ULL, 0x0E8C00000ULL },   // mblock-46-consys_wifi_emi
  { 0x0E8C00000ULL, 0x0E9600000ULL },   // mblock-47-consys_emi
  { 0x0E9600000ULL, 0x0E96A0000ULL },   // mblock-48-shared-dma-pool_wifi-misc-reserve-memory_dma
  { 0x0E96A0000ULL, 0x0EAFA0000ULL },   // mblock-49-shared-dma-pool_wifi-reserve-memory_dma
  { 0x0EB700000ULL, 0x0EC000000ULL },   // mblock-43-md_mem_usage
  { 0x0EC000000ULL, 0x0EDD30000ULL },   // mblock-44-adsp_image_reserved
  { 0x0EE000000ULL, 0x0EE140000ULL },   // mblock-38-ap_md_nc_smem
  { 0x0EF7C0000ULL, 0x0EF800000ULL },   // mblock-53-platform-debug_slbc_shared
  { 0x0EF800000ULL, 0x0F0200000ULL },   // mblock-13-platform-debug_dfdsoc_dump
  { 0x0F0200000ULL, 0x0F0600000ULL },   // mblock-28-tee-shm
  { 0x0F0600000ULL, 0x0FC600000ULL },   // mblock-27-tee-reserved
  { 0x0FC600000ULL, 0x0FC800000ULL },   // mblock-17-me_GPUmputab_PMA
  { 0x0FC810000ULL, 0x0FC990000ULL },   // mblock-52-me_GPUEB_SHARED
  { 0x0FC990000ULL, 0x0FFFF0000ULL },   // mblock-15-framebuffer
  { 0x13CC00000ULL, 0x140000000ULL },   // mblock-24-platform_mtksmmu_mpool
  { 0x16A000000ULL, 0x16AC50000ULL },   // mblock-51-adsp_shared_reserved
  { 0x1FFFF0000ULL, 0x200000000ULL },   // mblock-7-dramc-rk0
  { 0x33FE00000ULL, 0x340000000ULL },   // mblock-16-me_cmdq_reserved
  { 0x37DA00000ULL, 0x37DC00000ULL },   // mblock-22-mkp
  { 0x37DC00000ULL, 0x37DE00000ULL },   // mblock-14-me_gpu_reserved
  { 0x37DE00000ULL, 0x37FE00000ULL },   // mblock-20-gz
  { 0x37FE00000ULL, 0x37FE50000ULL },   // mblock-23-gz-log
  { 0x37FFA0000ULL, 0x37FFB0000ULL },   // mblock-12-security_dice_common
  { 0x37FFB0000ULL, 0x37FFF0000ULL },   // mblock-10-log_store
  { 0x37FFF0000ULL, 0x380000000ULL },   // mblock-8-dramc-rk1
};

STATIC KLIMT_DIAG_PROTOCOL  *mDiag = NULL;
STATIC CONST EFI_GUID       mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC HMEM_RANGE           mBank[HMEM_MAX_BANK];
STATIC UINTN                mBankN       = 0;
STATIC HMEM_RANGE           mRsv[HMEM_MAX_RSV];
STATIC UINTN                mRsvN        = 0;
STATIC HMEM_RANGE           mUse[HMEM_MAX_RANGE];
STATIC UINT8                mUseSt[HMEM_MAX_RANGE];
STATIC UINTN                mUseN        = 0;
STATIC BOOLEAN              mOvf         = FALSE;
STATIC CONST CHAR8          *mWhy        = NULL;     // 非 NULL＝中止，什麼都沒加
STATIC VOID                 *mFdt        = NULL;
STATIC UINT32               mDtRsv       = 0;
STATIC UINT32               mDtDyn       = 0;
STATIC UINT32               mMemRsv      = 0;
STATIC UINT64               mAdded       = 0;
STATIC UINT64               mMapped      = 0;
STATIC UINT64               mOverlap     = 0;
STATIC UINT32               mFail        = 0;
STATIC EFI_STATUS           mFirstErr    = EFI_SUCCESS;
STATIC EFI_EVENT            mRtbEvent    = NULL;
STATIC UINT32               mVaBits      = 0;
STATIC UINT32               mPaBits      = 0;
STATIC UINT32               mBeyondVa    = 0;

/**
  頁表遞迴更新的索引會被 & (TT_ENTRY_COUNT - 1) 遮罩：超出 VA 範圍的位址不會報錯，而是繞回去改低位址的映射。
  所以自己讀 TCR_EL1.T0SZ，超出範圍的段一律不碰。
**/
STATIC
VOID
HmemReadVaPa (
  VOID
  )
{
  UINT64                Tcr;
  UINT64                Mmfr0;
  STATIC CONST UINT8    PaTbl[] = { 32, 36, 40, 42, 44, 48, 52 };

  __asm__ volatile ("mrs %0, tcr_el1" : "=r" (Tcr));
  __asm__ volatile ("mrs %0, id_aa64mmfr0_el1" : "=r" (Mmfr0));
  mVaBits = 64 - (UINT32)(Tcr & 0x3F);
  mPaBits = ((Mmfr0 & 0xF) < ARRAY_SIZE (PaTbl)) ? PaTbl[Mmfr0 & 0xF] : 0;
}

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[96];
  VA_LIST  Args;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  DEBUG ((DEBUG_INFO, "KlimtHighMem: %a\n", Buf));
  if (mDiag == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag))) {
      mDiag = NULL;
      return;
    }
  }

  if ((mDiag->Revision >= KLIMT_DIAG_PROTOCOL_REVISION) && (mDiag->PrintLine != NULL)) {
    mDiag->PrintLine (Color, Buf);
  }
}

STATIC
UINT64
HmemCells (
  IN CONST UINT32  *P,
  IN INT32         Cells
  )
{
  UINT64  V;
  INT32   i;

  V = 0;
  for (i = 0; i < Cells; i++) {
    V = LShiftU64 (V, 32) | Fdt32ToCpu (P[i]);
  }

  return V;
}

/**
  從 FDT HOB 讀 /memory 與 /reserved-memory、/memreserve/。失敗設 mWhy 並回 FALSE。
**/
STATIC
BOOLEAN
HmemParseDt (
  VOID
  )
{
  VOID          *Hob;
  INT32         Node;
  INT32         Rm;
  INT32         Ac;
  INT32         Sc;
  INT32         Len;
  INT32         Rn;
  INT32         i;
  CONST UINT32  *Reg;
  CONST CHAR8   *Type;
  UINTN         Tuples;
  UINTN         k;
  UINT64        A;
  UINT64        S;

  Hob = GetFirstGuidHob (&gFdtHobGuid);
  if ((Hob == NULL) || (GET_GUID_HOB_DATA_SIZE (Hob) != sizeof (UINT64))) {
    mWhy = "no FDT HOB";
    return FALSE;
  }

  mFdt = (VOID *)(UINTN)*(UINT64 *)GET_GUID_HOB_DATA (Hob);
  if ((mFdt == NULL) || (FdtCheckHeader (mFdt) != 0)) {
    mWhy = "bad FDT header";
    return FALSE;
  }

  Ac = FdtAddressCells (mFdt, 0);
  Sc = FdtSizeCells (mFdt, 0);
  if ((Ac < 1) || (Ac > 2) || (Sc < 1) || (Sc > 2)) {
    mWhy = "root #cells";
    return FALSE;
  }

  for (Node = FdtFirstSubnode (mFdt, 0); Node >= 0; Node = FdtNextSubnode (mFdt, Node)) {
    Type = FdtGetProp (mFdt, Node, "device_type", &Len);
    if ((Type == NULL) || (Len < 7) || (CompareMem (Type, "memory", 7) != 0)) {   // 不用字串函式（內含長度 ASSERT）
      continue;
    }

    Reg = FdtGetProp (mFdt, Node, "reg", &Len);
    if ((Reg == NULL) || (Len <= 0)) {
      continue;
    }

    Tuples = (UINTN)Len / (UINTN)((Ac + Sc) * 4);
    for (k = 0; k < Tuples; k++) {
      A = HmemCells (Reg + k * (Ac + Sc), Ac);
      S = HmemCells (Reg + k * (Ac + Sc) + Ac, Sc);
      HmemAdd (mBank, &mBankN, HMEM_MAX_BANK, &mOvf, A, S);
    }
  }

  if (mBankN == 0) {
    mWhy = "no /memory";
    return FALSE;
  }

  Rm = FdtPathOffset (mFdt, "/reserved-memory");
  if (Rm < 0) {
    mWhy = "no /reserved-memory";
    return FALSE;
  }

  Ac = FdtAddressCells (mFdt, Rm);
  Sc = FdtSizeCells (mFdt, Rm);
  if ((Ac < 1) || (Ac > 2) || (Sc < 1) || (Sc > 2)) {
    mWhy = "rsv #cells";
    return FALSE;
  }

  for (Node = FdtFirstSubnode (mFdt, Rm); Node >= 0; Node = FdtNextSubnode (mFdt, Node)) {
    Reg = FdtGetProp (mFdt, Node, "reg", &Len);
    if ((Reg == NULL) || (Len <= 0)) {
      mDtDyn++;                                   // 動態配置（Linux 自己的 CMA 等），開機前不存在
      continue;
    }

    mDtRsv++;
    Tuples = (UINTN)Len / (UINTN)((Ac + Sc) * 4);
    for (k = 0; k < Tuples; k++) {
      A = HmemCells (Reg + k * (Ac + Sc), Ac);
      S = HmemCells (Reg + k * (Ac + Sc) + Ac, Sc);
      HmemAdd (mRsv, &mRsvN, HMEM_MAX_RSV, &mOvf, A, S);
    }
  }

  Rn = FdtGetNumberOfReserveMapEntries (mFdt);
  for (i = 0; i < Rn; i++) {
    if (FdtGetReserveMapEntry (mFdt, i, &A, &S) == 0) {
      HmemAdd (mRsv, &mRsvN, HMEM_MAX_RSV, &mOvf, A, S);
      mMemRsv++;
    }
  }

  return TRUE;
}

/**
  套用一段：4 GiB 以下先建頁表再加入 GCD；4 GiB 以上（第 A 階段）只建頁表。
**/
STATIC
VOID
HmemApply (
  IN EFI_CPU_ARCH_PROTOCOL  *Cpu,
  IN UINTN                  i
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Desc;
  UINT64                           Base;
  UINT64                           End;
  UINT64                           PieceEnd;
  UINT64                           Len;
  UINT64                           Here;
  BOOLEAN                          Failed;

  Base = mUse[i].Base;
  End  = mUse[i].End;
  if ((mVaBits < 32) || (mVaBits > 52) || (End > LShiftU64 (1ULL, mVaBits))) {
    mUseSt[i] = ST_FAIL;                          // 超出 VA 範圍：不碰（見 HmemReadVaPa）
    mBeyondVa++;
    mFail++;
    return;
  }

  if (Base >= HMEM_LIMIT) {
    Status = Cpu->SetMemoryAttributes (Cpu, Base, End - Base, EFI_MEMORY_WB);
    if (EFI_ERROR (Status)) {
      mUseSt[i] = ST_FAIL;
      mFail++;
      if (mFirstErr == EFI_SUCCESS) {
        mFirstErr = Status;
      }
    } else {
      mUseSt[i] = ST_MAPPED;
      mMapped  += End - Base;
    }

    return;
  }

  Here   = 0;
  Failed = FALSE;
  while (Base < End) {
    Status = gDS->GetMemorySpaceDescriptor (Base, &Desc);
    if (EFI_ERROR (Status) || (Desc.BaseAddress + Desc.Length <= Base)) {
      Failed = TRUE;
      break;
    }

    PieceEnd = MIN (End, Desc.BaseAddress + Desc.Length);
    if (Desc.GcdMemoryType == EfiGcdMemoryTypeNonExistent) {
      Len    = PieceEnd - Base;
      Status = Cpu->SetMemoryAttributes (Cpu, Base, Len, EFI_MEMORY_WB);              // 1. 先建頁表
      if (!EFI_ERROR (Status)) {
        Status = gDS->AddMemorySpace (EfiGcdMemoryTypeSystemMemory, Base, Len, HMEM_CAPS);  // 2. 再加入
      }

      if (!EFI_ERROR (Status)) {
        (VOID)gDS->SetMemorySpaceAttributes (Base, Len, EFI_MEMORY_WB);              // 3. GCD 屬性同步
        Here += Len;
      } else {
        Failed = TRUE;
        if (mFirstErr == EFI_SUCCESS) {
          mFirstErr = Status;
        }
      }
    } else {
      mOverlap += PieceEnd - Base;
    }

    Base = PieceEnd;
  }

  mAdded += Here;
  if (Failed) {
    mFail++;
  }

  mUseSt[i] = (Here != 0) ? ST_ADDED : (Failed ? ST_FAIL : ST_SKIP);
}

/**
  寫讀一頁頭尾各 64 bytes（樣式含位址，抓別名）。呼叫者保證這頁沒人在用。
**/
STATIC
BOOLEAN
HmemTouch (
  IN UINT64  Addr
  )
{
  volatile UINT64  *P;
  UINTN            k;
  BOOLEAN          Ok;

  P = (volatile UINT64 *)(UINTN)Addr;
  for (k = 0; k < 8; k++) {
    P[k]       = 0x5A3C96E1A55AC3F0ULL ^ (Addr + k);
    P[504 + k] = 0xC3A5F00F3C5A0FF0ULL ^ (Addr + 504 + k);
  }

  Ok = TRUE;
  for (k = 0; k < 8; k++) {
    if ((P[k] != (0x5A3C96E1A55AC3F0ULL ^ (Addr + k))) || (P[504 + k] != (0xC3A5F00F3C5A0FF0ULL ^ (Addr + 504 + k)))) {
      Ok = FALSE;
    }
  }

  return Ok;
}

STATIC
VOID
HmemSelfTest (
  VOID
  )
{
  EFI_STATUS            Status;
  UINTN                 i;
  UINTN                 p;
  UINT64                Pg[3];
  EFI_PHYSICAL_ADDRESS  A;
  UINT32                Ok;
  UINT32                Busy;
  UINT32                Bad;
  UINT32                TOk;
  UINT32                TBusy;
  UINT32                TBad;

  TOk   = 0;
  TBusy = 0;
  TBad  = 0;
  for (i = 0; i < mUseN; i++) {
    if ((mUseSt[i] != ST_ADDED) && (mUseSt[i] != ST_MAPPED)) {
      continue;
    }

    Pg[0] = mUse[i].Base;
    Pg[1] = (mUse[i].Base + (mUse[i].End - mUse[i].Base) / 2) & ~(HMEM_PAGE - 1);
    Pg[2] = mUse[i].End - HMEM_PAGE;
    Ok    = 0;
    Busy  = 0;
    Bad   = 0;
    Log (C_WHITE, "HMEM T%02u %c %09lx-%09lx testing", (UINT32)i, (mUseSt[i] == ST_ADDED) ? '+' : 't', mUse[i].Base, mUse[i].End);
    for (p = 0; p < 3; p++) {
      if (mUseSt[i] == ST_ADDED) {
        A      = Pg[p];
        Status = gBS->AllocatePages (AllocateAddress, EfiBootServicesData, 1, &A);
        if (EFI_ERROR (Status)) {
          Busy++;                                 // 已被別人用了：不碰
          continue;
        }

        if (HmemTouch (A)) {
          Ok++;
        } else {
          Bad++;
        }

        gBS->FreePages (A, 1);
      } else if (HmemTouch (Pg[p])) {             // 高位：沒加入 GCD、沒人會用 → 直接寫讀
        Ok++;
      } else {
        Bad++;
      }
    }

    TOk   += Ok;
    TBusy += Busy;
    TBad  += Bad;
    Log ((Bad != 0) ? C_RED : C_GREEN, "HMEM T%02u ok=%u busy=%u bad=%u", (UINT32)i, Ok, Busy, Bad);
  }

  Log ((TBad != 0) ? C_RED : C_GREEN, "HMEM TEST pages ok=%u busy=%u BAD=%u", TOk, TBusy, TBad);
}

/**
  裝置路徑含 MESSAGING/SubType 節點（有界走訪）。
**/
STATIC
BOOLEAN
HmemPathHas (
  IN EFI_DEVICE_PATH_PROTOCOL  *Dp,
  IN UINT8                     SubType
  )
{
  UINTN  n;
  UINTN  Len;

  for (n = 0; (Dp != NULL) && (n < 64); n++) {
    if ((Dp->Type == END_DEVICE_PATH_TYPE) && (Dp->SubType == END_ENTIRE_DEVICE_PATH_SUBTYPE)) {
      break;
    }

    if ((Dp->Type == MESSAGING_DEVICE_PATH) && (Dp->SubType == SubType)) {
      return TRUE;
    }

    Len = (UINTN)Dp->Length[0] | ((UINTN)Dp->Length[1] << 8);
    if (Len < 4) {
      break;
    }

    Dp = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)Dp + Len);
  }

  return FALSE;
}

/**
  回報 UFS（class 01/09）與 xHCI（0C/03/30）的 PciIo DAC 屬性：1＝驅動已宣告 64 位元 DMA。
**/
STATIC
VOID
HmemDacReport (
  VOID
  )
{
  EFI_HANDLE           *H;
  UINTN                N;
  UINTN                i;
  EFI_PCI_IO_PROTOCOL  *Pci;
  UINT8                Cc[3];
  UINT64               Attr;
  INT32                Ufs;
  INT32                Xhc;

  Ufs = -1;
  Xhc = -1;
  H   = NULL;
  N   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiPciIoProtocolGuid, NULL, &N, &H))) {
    Log (C_YELLOW, "HMEM DAC: no PciIo");
    return;
  }

  for (i = 0; i < N; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiPciIoProtocolGuid, (VOID **)&Pci)) ||
        EFI_ERROR (Pci->Pci.Read (Pci, EfiPciIoWidthUint8, 0x09, 3, Cc)))
    {
      continue;
    }

    Attr = 0;
    if (EFI_ERROR (Pci->Attributes (Pci, EfiPciIoAttributeOperationGet, 0, &Attr))) {
      continue;
    }

    if ((Cc[2] == 0x01) && (Cc[1] == 0x09)) {
      Ufs = ((Attr & EFI_PCI_IO_ATTRIBUTE_DUAL_ADDRESS_CYCLE) != 0) ? 1 : 0;
    } else if ((Cc[2] == 0x0C) && (Cc[1] == 0x03) && (Cc[0] == 0x30)) {
      Xhc = ((Attr & EFI_PCI_IO_ATTRIBUTE_DUAL_ADDRESS_CYCLE) != 0) ? 1 : 0;
    }
  }

  FreePool (H);
  Log (C_WHITE, "HMEM DAC ufs=%d xhci=%d (pciio n=%u, 1=64-bit DMA)", Ufs, Xhc, (UINT32)N);
}

/**
  防護式 DMA 讀取測試（見檔頭）。只讀不寫；只讀整顆碟（非分割）的 LBA 0 起 1 MiB。
**/
STATIC
VOID
HmemDmaTest (
  IN CONST CHAR8  *Name,
  IN UINT8        SubType
  )
{
  EFI_HANDLE                *H;
  UINTN                     N;
  UINTN                     i;
  UINTN                     r;
  UINTN                     j;
  EFI_BLOCK_IO_PROTOCOL     *Bio;
  EFI_BLOCK_IO_PROTOCOL     *Use;
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  UINTN                     Bytes;
  UINTN                     Pages;
  EFI_PHYSICAL_ADDRESS      Ref;
  EFI_PHYSICAL_ADDRESS      G;
  EFI_PHYSICAL_ADDRESS      Hi;
  EFI_PHYSICAL_ADDRESS      A;
  BOOLEAN                   Paired;
  UINT32                    Tries;
  UINT32                    GCrc0;
  UINT32                    GCrc1;
  UINT32                    RefCrc;
  UINT32                    HiCrc;
  EFI_STATUS                RefSt;
  EFI_STATUS                HiSt;
  BOOLEAN                   Ok;

  Use = NULL;
  H   = NULL;
  N   = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &N, &H))) {
    for (i = 0; (i < N) && (Use == NULL); i++) {
      if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiBlockIoProtocolGuid, (VOID **)&Bio)) ||
          EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiDevicePathProtocolGuid, (VOID **)&Dp)))
      {
        continue;
      }

      if (!HmemPathHas (Dp, SubType) || (Bio->Media == NULL) || !Bio->Media->MediaPresent || Bio->Media->LogicalPartition ||
          (Bio->Media->BlockSize < 512) || (Bio->Media->BlockSize > 0x10000) || ((HMEM_DMA_BYTES % Bio->Media->BlockSize) != 0) ||
          (MultU64x32 (Bio->Media->LastBlock + 1, Bio->Media->BlockSize) < HMEM_DMA_BYTES))
      {
        continue;
      }

      Use = Bio;
    }

    FreePool (H);
  }

  if (Use == NULL) {
    Log (C_YELLOW, "HMEM DMA %a: no whole disk", Name);
    return;
  }

  Bytes = (UINTN)HMEM_DMA_BYTES;
  Pages = EFI_SIZE_TO_PAGES (Bytes);
  Ref   = 0xFFFFFFFF;
  if (EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, Pages, &Ref))) {
    Log (C_YELLOW, "HMEM DMA %a: no low ref buffer", Name);
    return;
  }

  //
  // 找護欄 G（4 GiB 以下、已加入）與 Hi＝G＋4 GiB（也在已加入段內），兩者都要 AllocateAddress 成功。
  //
  Paired = FALSE;
  Tries  = 0;
  G      = 0;
  Hi     = 0;
  for (r = 0; (r < mUseN) && !Paired; r++) {
    if ((mUseSt[r] != ST_ADDED) || (mUse[r].Base >= HMEM_ALIAS)) {
      continue;
    }

    for (A = (mUse[r].Base + 0xFFFFF) & ~0xFFFFFULL; (A + Bytes <= mUse[r].End) && !Paired && (Tries < 64); A += 0x100000) {
      for (j = 0; j < mUseN; j++) {
        if ((mUseSt[j] == ST_ADDED) && (A + HMEM_ALIAS >= mUse[j].Base) && (A + HMEM_ALIAS + Bytes <= mUse[j].End)) {
          break;
        }
      }

      if (j == mUseN) {
        continue;
      }

      Tries++;
      G = A;
      if (EFI_ERROR (gBS->AllocatePages (AllocateAddress, EfiBootServicesData, Pages, &G))) {
        continue;
      }

      Hi = A + HMEM_ALIAS;
      if (EFI_ERROR (gBS->AllocatePages (AllocateAddress, EfiBootServicesData, Pages, &Hi))) {
        gBS->FreePages (G, Pages);
        continue;
      }

      Paired = TRUE;
    }
  }

  if (!Paired) {
    gBS->FreePages (Ref, Pages);
    Log (C_YELLOW, "HMEM DMA %a: no guard/alias pair (tries=%u)", Name, Tries);
    return;
  }

  SetMem ((VOID *)(UINTN)Ref, Bytes, 0xA5);
  SetMem ((VOID *)(UINTN)Hi, Bytes, 0x5A);
  SetMem ((VOID *)(UINTN)G, Bytes, 0xC3);
  GCrc0  = 0;
  GCrc1  = 0;
  RefCrc = 0;
  HiCrc  = 0;
  gBS->CalculateCrc32 ((VOID *)(UINTN)G, Bytes, &GCrc0);
  Log (C_WHITE, "HMEM DMA %a blk=%u hi=%09lx guard=%09lx testing", Name, Use->Media->BlockSize, Hi, G);
  RefSt = Use->ReadBlocks (Use, Use->Media->MediaId, 0, Bytes, (VOID *)(UINTN)Ref);
  HiSt  = Use->ReadBlocks (Use, Use->Media->MediaId, 0, Bytes, (VOID *)(UINTN)Hi);
  gBS->CalculateCrc32 ((VOID *)(UINTN)Ref, Bytes, &RefCrc);
  gBS->CalculateCrc32 ((VOID *)(UINTN)Hi, Bytes, &HiCrc);
  gBS->CalculateCrc32 ((VOID *)(UINTN)G, Bytes, &GCrc1);
  Ok = (BOOLEAN)(!EFI_ERROR (RefSt) && !EFI_ERROR (HiSt) && (RefCrc == HiCrc) && (GCrc0 == GCrc1));
  Log (Ok ? C_GREEN : C_RED, "HMEM DMA %a rd %r/%r crc %08x/%08x guard %a", Name, RefSt, HiSt, RefCrc, HiCrc,
       (GCrc0 == GCrc1) ? "intact" : "HIT");
  gBS->FreePages (Hi, Pages);
  gBS->FreePages (G, Pages);
  gBS->FreePages (Ref, Pages);
}

STATIC
VOID
EFIAPI
OnDmaTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  if (KlimtQuietNow ()) {
    return;
  }

  if (mWhy != NULL) {
    return;
  }

  Log (C_CYAN, "HMEM DMA CHECK (RTB+20s)");
  HmemDacReport ();
  HmemDmaTest ("ufs", MSG_UFS_DP);
  HmemDmaTest ("usb", MSG_USB_DP);
}

STATIC
VOID
EFIAPI
OnReport (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINTN                            i;
  UINT64                           BankTotal;
  UINT64                           Sys;
  UINTN                            N;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  *Map;
  CHAR8                            Tag;

  gBS->CloseEvent (Event);
  BankTotal = 0;
  for (i = 0; i < mBankN; i++) {
    BankTotal += mBank[i].End - mBank[i].Base;
  }

  Log (C_CYAN, "HMEM DRV V1.1 stage B apply=%u floor=%lx limit=ALL", (UINT32)HMEM_APPLY, HMEM_FLOOR);
  Log ((mBeyondVa != 0) ? C_RED : C_WHITE, "HMEM va=%u pa=%u bits, beyond-va ranges=%u", mVaBits, mPaBits, mBeyondVa);
  Log (C_WHITE, "HMEM fdt=%p banks=%u %lu MiB", mFdt, (UINT32)mBankN, RShiftU64 (BankTotal, 20));
  Log (C_WHITE, "HMEM rsv dt=%u dyn=%u memres=%u csv=%u merged=%u", mDtRsv, mDtDyn, mMemRsv,
       (UINT32)ARRAY_SIZE (mCsvRsv), (UINT32)mRsvN);
  if (mWhy != NULL) {
    Log (C_RED, "HMEM ABORT: %a -> nothing added", mWhy);
    return;
  }

  for (i = 0; i < mUseN; i++) {
    Tag = (mUseSt[i] == ST_ADDED) ? '+' : (mUseSt[i] == ST_MAPPED) ? 't' : (mUseSt[i] == ST_SKIP) ? '=' : (mUseSt[i] == ST_FAIL) ? 'x' : '.';
    Log ((mUseSt[i] == ST_FAIL) ? C_RED : C_WHITE, "HMEM %c%02u %09lx-%09lx %5lu MiB", Tag, (UINT32)i, mUse[i].Base, mUse[i].End,
         RShiftU64 (mUse[i].End - mUse[i].Base, 20));
  }

  Log ((mFail != 0) ? C_RED : C_GREEN, "HMEM added %lu MiB, hi mapped %lu MiB, overlap %lu MiB, fail %u (%r)",
       RShiftU64 (mAdded, 20), RShiftU64 (mMapped, 20), RShiftU64 (mOverlap, 20), mFail, mFirstErr);
  Map = NULL;
  N   = 0;
  Sys = 0;
  if (!EFI_ERROR (gDS->GetMemorySpaceMap (&N, &Map))) {
    for (i = 0; i < N; i++) {
      if (Map[i].GcdMemoryType == EfiGcdMemoryTypeSystemMemory) {
        Sys += Map[i].Length;
      }
    }

    FreePool (Map);
  }

  Log (C_GREEN, "HMEM GCD system memory now %lu MiB (%u descriptors)", RShiftU64 (Sys, 20), (UINT32)N);
  HmemSelfTest ();
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_EVENT  T;

  gBS->CloseEvent (Event);
  mRtbEvent = NULL;
  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReport, NULL, &T)) &&
      EFI_ERROR (gBS->SetTimer (T, TimerRelative, 10 * 1000 * 1000)))
  {
    gBS->CloseEvent (T);
  }

  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnDmaTimer, NULL, &T)) &&
      EFI_ERROR (gBS->SetTimer (T, TimerRelative, 20 * 10 * 1000 * 1000)))
  {
    gBS->CloseEvent (T);
  }
}

EFI_STATUS
EFIAPI
KlimtHighMemDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS             Status;
  EFI_CPU_ARCH_PROTOCOL  *Cpu;
  UINTN                  i;
  UINT64                 BankTotal;
  UINT64                 UseTotal;
  UINTN                  b;
  BOOLEAN                Inside;

  KlimtQuietInit ();
  if (HmemParseDt ()) {
    for (i = 0; i < ARRAY_SIZE (mCsvRsv); i++) {
      HmemAdd (mRsv, &mRsvN, HMEM_MAX_RSV, &mOvf, mCsvRsv[i].Base, mCsvRsv[i].End - mCsvRsv[i].Base);
    }

    HmemAdd (mRsv, &mRsvN, HMEM_MAX_RSV, &mOvf, 0, HMEM_FLOOR);
    if (mOvf) {
      mWhy = "table overflow";
    } else {
      mBankN = HmemNormalize (mBank, mBankN);
      mRsvN  = HmemNormalize (mRsv, mRsvN);
      mUseN  = HmemSubtract (mBank, mBankN, mRsv, mRsvN, HMEM_LIMIT, mUse, HMEM_MAX_RANGE, &mOvf);
      if (mOvf) {
        mWhy = "range overflow";
      }
    }
  }

  if (mWhy == NULL) {                             // 合理性：總量、每段都在某個 bank 內、不低於 floor
    BankTotal = 0;
    UseTotal  = 0;
    for (b = 0; b < mBankN; b++) {
      BankTotal += mBank[b].End - mBank[b].Base;
    }

    for (i = 0; (i < mUseN) && (mWhy == NULL); i++) {
      UseTotal += mUse[i].End - mUse[i].Base;
      Inside    = FALSE;
      for (b = 0; b < mBankN; b++) {
        if ((mUse[i].Base >= mBank[b].Base) && (mUse[i].End <= mBank[b].End)) {
          Inside = TRUE;
        }
      }

      if (!Inside || (mUse[i].Base < HMEM_FLOOR)) {
        mWhy = "range outside bank/floor";
      }
    }

    if ((mWhy == NULL) && ((UseTotal > BankTotal) || (UseTotal > HMEM_SANE_MAX) || (mUseN == 0))) {
      mWhy = "insane total";
    }
  }

  HmemReadVaPa ();
  if ((mWhy == NULL) && HMEM_APPLY) {
    Status = gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&Cpu);
    if (EFI_ERROR (Status)) {
      mWhy = "no CpuArch";
    } else {
      for (i = 0; i < mUseN; i++) {
        HmemApply (Cpu, i);
      }
    }
  }

  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtbEvent);
}
