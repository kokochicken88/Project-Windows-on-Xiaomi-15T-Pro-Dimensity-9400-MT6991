/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026-2027 Ko_KO_CHICKEN */
/** @file
  KlimtMdProbeDxe v0.46 - starts the cellular modem of the MT6991 and hands it over to KlimtModem.sys (Windows).

  什麼時候做：BDS 倒數的時候，而且檔案系統上有 \klimt\md\fs（這支手機自己的數據機檔案副本）才做；沒有就完全不碰數據機。
  做什麼：
    1. 讀 LK 留下的標籤與共享記憶體配置；讀 md1drdi（modem 分割區，唯讀）
    2. 清共享記憶體、建 CCIF 環與 CCB、啟動 DPMAIF（資料路徑）、數據機電源循環、放行
    3. 回答握手，當檔案服務與 RPC 服務，直到數據機就緒而且安靜下來。射頻不開
    4. 把服務進行到哪裡、檔案副本、DRDI 放進一塊 80 MB 的保留記憶體，Windows 驅動接著服務
  規則：分割區與 ESP 一律唯讀，數據機寫的檔案只留在 RAM；不送任何 AT 指令。
  保險：這一段開著看門狗（約 32 s）。停住時手機自己重開，下一次開機跳過數據機；連續兩次就一直跳過，直到記憶體斷電。

  依據：Xiaomi 公開的核心模組原始碼（MiCode/MTK_kernel_device_modules bsp-dali-v-oss 的 eccci 與 dpmaif drv v3）、
  手機上的 ccci_rpcd／ccci_fsd 的行為、實機記錄。來源列在 NOTICE.md。
**/
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/ArmSmcLib.h>
#include <Guid/EventGroup.h>
#include <Guid/FdtHob.h>
#include <Protocol/BlockIo.h>
#include <Protocol/Cpu.h>
#include <Protocol/MemoryAttribute.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/FileInfo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/KlimtDiag.h>
#define KLIMT_QUIET_SENDER
#include <KlimtQuiet.h>

#define NET_PA            0xAF000000ULL        // pstore 區的開頭：重開後還在，KlimtGopDxe 只用最後一頁
#define NET_MAGIC         0x54454E4DU          // "MNET"
#define NET_RUNNING       1U
#define NET_DONE          2U
#define NET_SKIPPED       3U
#define MD_STAGE_MS       8000U                // 整段最多這麼久

STATIC UINT64   mBoxT0 = 0;
STATIC BOOLEAN  mWdtOn = FALSE;

#define RGU_BASE          0x1C010000ULL        // toprgu（同 KlimtWdtDxe）
#define RGU_MODE          (RGU_BASE + 0x00)
#define RGU_LENGTH        (RGU_BASE + 0x04)
#define RGU_RESTART       (RGU_BASE + 0x08)
#define RGU_MODE_KEY      0x22000000U
#define RGU_RESTART_KEY   0x1971U
#define RGU_MODE_EN       BIT0
#define RGU_MODE_EXRST    BIT2

/** 驅動進入點起算的毫秒數。 **/
STATIC
UINT32
BoxMs (
  VOID
  )
{
  return (UINT32)DivU64x32 (GetTimeInNanoSecond (GetPerformanceCounter () - mBoxT0), 1000000);
}

/** 踢看門狗（沒武裝就什麼都不做）。 **/
STATIC
VOID
BoxKick (
  VOID
  )
{
  if (mWdtOn) {
    MmioWrite32 (RGU_RESTART, RGU_RESTART_KEY);
  }
}

#define MD_PROBE_VER      "0.46"
STATIC VOID  AtRx (IN CONST UINT8 *P, IN UINT32 N, IN UINT32 Tms);
STATIC VOID  HoWatch (VOID);
#define C_WHITE           0x00FFFFFF
#define C_CYAN            0x0000FFFF
#define C_GREEN           0x0000FF00
#define C_YELLOW          0x00FFFF00
#define C_RED             0x00FF4040
#define SIP_CCCI_CONTROL  0xC2000505U
#define MD_POWER_CONFIG   6
#define PC_CHECK_FLAG     2
#define PC_CHECK_DONE     3
#define PC_BOOT_STATUS    4
#define SPM_MD1_PWR_CON   0x1C004E00UL
#define SPM_MD1_EXTB_ISO  0x1C004EFCUL
#define PWR_RST_B         BIT0
#define PWR_ISO           BIT1
#define PWR_ON            BIT2
#define PWR_CLK_DIS       BIT4
#define PWR_ACK           BIT30
#define CCIF_AP_BASE      0x142C0000UL
#define CCIF_MD_BASE      0x142C1000UL
#define CCIF_3RD_BASE     0x14461000UL
#define CCIF_SRAM_OFS     0x100
// 數據機階段最晚在驅動進入點後多少毫秒結束
#define MD_STAGE_END_RTB  10000U           // 在 ReadyToBoot 跑：選單比結束晚約 8.0 s
STATIC UINT32  mStageEndMs = MD_STAGE_END_RTB;
#define MD_STAGE_END_MS   mStageEndMs
#define TAG_DEF_BASE      0xBFFE0000ULL
#define TAG_MAX_SIZE      0x10000U
#define TAG_MAX_NUM       48
#define BOOT_DEF_EXP      0x544300F1U
#define SMEM_NC_DEF       0xEE000000ULL
#define SMEM_LP_DEF       0xEE020000ULL
#define SMEM_DBM_DEF      0xEE024000ULL
#define SMEM_C_DEF        0xCA000000ULL
#pragma pack(1)
typedef struct {
  UINT64    Base;
  UINT32    Size;
  INT32     ErrNo;
  INT32     Version;
  INT32     TagNum;
  UINT32    LdFlag;
  INT32     LdMdErrno;
} LK_INFO_V2;

typedef struct {
  CHAR8     Name[64];
  UINT32    DataOffset;
  UINT32    DataSize;
  UINT32    NextOffset;
} CCCI_TAG_V2;
#pragma pack()

STATIC_ASSERT (sizeof (LK_INFO_V2) == 32, "lk_info_v2 layout");
STATIC_ASSERT (sizeof (CCCI_TAG_V2) == 76, "ccci_tag_v2 layout");

STATIC CONST EFI_GUID   mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL  *mDiag     = NULL;
STATIC CONST VOID       *mFdt          = NULL;
STATIC EFI_CPU_ARCH_PROTOCOL  *mCpu    = NULL;

// 結果彙整
STATIC BOOLEAN          mHaveInfo      = FALSE;
STATIC LK_INFO_V2       mInfo;
STATIC UINT32           mBootExp       = BOOT_DEF_EXP;
STATIC UINT32           mMdGen         = 0;
STATIC UINT32           mTagsOk        = 0;
STATIC UINT64           mSmemNc        = SMEM_NC_DEF;
STATIC UINT64           mSmemC         = SMEM_C_DEF;
STATIC UINT64           mSmemLp        = SMEM_LP_DEF;
STATIC UINT64           mSmemDbm       = SMEM_DBM_DEF;
STATIC UINT64           mTagBase       = TAG_DEF_BASE;
STATIC UINT64           mSmemNcSz      = 0;     // DT 保留區大小（寫入邊界）
STATIC UINT64           mSmemCSz       = 0;
STATIC UINT8            *mTagBuf       = NULL;     // LK tag 區的 RAM 副本（MD6 解碼用）
STATIC UINT32           mTagSize       = 0;
STATIC UINT64           mBootSt0       = 0;
STATIC UINT64           mBootRet       = MAX_UINT64;
STATIC UINT32           mPwrCon        = 0;
STATIC BOOLEAN          mMdOn          = FALSE;

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[160];                       // GOP 的 log 檔一行留 159 字（畫面只取前 76）
  VA_LIST  Args;

  if (mDiag == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag))) {
      mDiag = NULL;
      return;
    }
  }

  if ((mDiag->Revision < KLIMT_DIAG_PROTOCOL_REVISION) || (mDiag->PrintLine == NULL)) {
    return;
  }

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  mDiag->PrintLine (Color, Buf);
}

STATIC
UINT64
Cells (
  IN CONST UINT32  *P,
  IN INT32         N
  )
{
  UINT64  V;

  V = Fdt32ToCpu (ReadUnaligned32 (P));
  if (N == 2) {
    V = (V << 32) | Fdt32ToCpu (ReadUnaligned32 (P + 1));
  }

  return V;
}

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

/**
  讓 [Base, Base+Len) 可讀：GCD 是系統記憶體（UEFI 已映射 WB）就直接用；否則用 CpuArch 建 Device（UC）映射。
  回傳 TRUE＝可讀。不還原（Device 映射無推測存取；Windows 會換掉整套頁表）。
**/
STATIC
BOOLEAN
MapRead (
  IN CONST CHAR8  *What,
  IN UINT64       Base,
  IN UINT64       Len
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Desc;
  UINT64                           A;
  UINT64                           L;

  A = Base & ~0xFFFULL;
  L = ((Base + Len + 0xFFF) & ~0xFFFULL) - A;

  Status = gDS->GetMemorySpaceDescriptor (A, &Desc);
  if (!EFI_ERROR (Status) && (Desc.GcdMemoryType == EfiGcdMemoryTypeSystemMemory) &&
      (A + L <= Desc.BaseAddress + Desc.Length))
  {
    Log (C_WHITE, "  %a %lx: GCD sysmem (WB, already mapped)", What, Base);
    return TRUE;
  }

  if (mCpu == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&mCpu))) {
      mCpu = NULL;
      Log (C_RED, "  %a: no CpuArch protocol", What);
      return FALSE;
    }
  }

  Status = mCpu->SetMemoryAttributes (mCpu, A, L, EFI_MEMORY_UC);
  Log (
    EFI_ERROR (Status) ? C_RED : C_WHITE,
    "  %a %lx+%lx: GCD t%d -> map UC %r",
    What,
    A,
    L,
    EFI_ERROR (gDS->GetMemorySpaceDescriptor (A, &Desc)) ? -1 : (INT32)Desc.GcdMemoryType,
    Status
    );
  return !EFI_ERROR (Status);
}

STATIC
BOOLEAN
RsvInteresting (
  IN CONST CHAR8  *N
  )
{
  return (AsciiStrStr (N, "ccci") != NULL) || (AsciiStrStr (N, "md_") != NULL) ||
         (AsciiStrStr (N, "smem") != NULL) || (AsciiStrStr (N, "dpmaif") != NULL) ||
         (AsciiStrStr (N, "modem") != NULL);
}

STATIC
VOID
Md0Fdt (
  VOID
  )
{
  VOID          *Hob;
  INT32         Node;
  INT32         Len;
  INT32         Rm;
  INT32         Ac;
  INT32         Sc;
  CONST UINT32  *P;
  CONST CHAR8   *Name;
  CONST UINT8   *Raw;
  UINT64        A;
  UINT64        S;
  UINT32        Shown;
  UINT32        Total;

  Log (C_CYAN, "MD0 FDT (LK -> UEFI device tree)");
  Hob = GetFirstGuidHob (&gFdtHobGuid);
  if ((Hob == NULL) || (GET_GUID_HOB_DATA_SIZE (Hob) != sizeof (UINT64))) {
    Log (C_RED, "  no FDT HOB");
    return;
  }

  mFdt = (CONST VOID *)(UINTN)*(UINT64 *)GET_GUID_HOB_DATA (Hob);
  if ((mFdt == NULL) || (FdtCheckHeader (mFdt) != 0)) {
    Log (C_RED, "  bad FDT header");
    mFdt = NULL;
    return;
  }

  Node = FdtNodeOffsetByCompatible (mFdt, -1, "mediatek,mddriver");
  if (Node < 0) {
    Log (C_RED, "  no mediatek,mddriver node (%d)", Node);
  } else {
    Name = FdtGetName (mFdt, Node, &Len);
    Log (C_WHITE, "  node %a", (Name != NULL) ? Name : "?");

    P = FdtGetProp (mFdt, Node, "mediatek,md-generation", &Len);
    if ((P != NULL) && (Len >= 4)) {
      mMdGen = Fdt32ToCpu (ReadUnaligned32 (P));
    }

    P = FdtGetProp (mFdt, Node, "mediatek,boot-status-value", &Len);
    if ((P != NULL) && (Len >= 4)) {
      mBootExp = Fdt32ToCpu (ReadUnaligned32 (P));
    }

    Log (C_WHITE, "  md_gen %u  boot-status-value %08x", mMdGen, mBootExp);

    P = FdtGetProp (mFdt, Node, "md_low_power_addr", &Len);
    if ((P != NULL) && (Len >= 8)) {
      mSmemLp = Cells (P, 2);
    }

    P = FdtGetProp (mFdt, Node, "md_dbm_addr", &Len);
    if ((P != NULL) && (Len >= 8)) {
      mSmemDbm = Cells (P, 2);
    }

    Raw = (CONST UINT8 *)FdtGetProp (mFdt, Node, "ccci,modem_info_v2", &Len);
    if ((Raw == NULL) || (Len < (INT32)sizeof (LK_INFO_V2))) {
      Log (C_YELLOW, "  ccci,modem_info_v2 MISSING (len %d)", (Raw == NULL) ? -1 : Len);
      P = FdtGetProp (mFdt, Node, "ccci,modem_info", &Len);
      Log (C_YELLOW, "  ccci,modem_info (v1) %a len %d", (P != NULL) ? "present" : "missing", (P != NULL) ? Len : -1);
    } else {
      CopyMem (&mInfo, Raw, sizeof (mInfo));     // LK 以原生小端整塊寫入
      mHaveInfo = TRUE;
      Log (
        C_GREEN,
        "  modem_info_v2 len %d: base %lx size %x ver %d",
        Len,
        mInfo.Base,
        mInfo.Size,
        mInfo.Version
        );
      Log (
        C_GREEN,
        "  tags %d ld_flag %x err %d ld_md_errno %d",
        mInfo.TagNum,
        mInfo.LdFlag,
        mInfo.ErrNo,
        mInfo.LdMdErrno
        );
      if ((mInfo.Base != 0) && (mInfo.Base < 0x100000000ULL)) {
        mTagBase = mInfo.Base;
      }
    }
  }

  Rm = FdtPathOffset (mFdt, "/reserved-memory");
  if (Rm < 0) {
    Log (C_YELLOW, "  no /reserved-memory");
    return;
  }

  Ac    = FdtAddressCells (mFdt, Rm);
  Sc    = FdtSizeCells (mFdt, Rm);
  Shown = 0;
  Total = 0;
  if ((Ac < 1) || (Ac > 2) || (Sc < 1) || (Sc > 2)) {
    Log (C_YELLOW, "  rsv #cells %d/%d", Ac, Sc);
    return;
  }

  for (Node = FdtFirstSubnode (mFdt, Rm); Node >= 0; Node = FdtNextSubnode (mFdt, Node)) {
    Total++;
    Name = FdtGetName (mFdt, Node, &Len);
    if ((Name == NULL) || !RsvInteresting (Name)) {
      continue;
    }

    if (Shown >= 16) {
      continue;
    }

    Shown++;
    P = FdtGetProp (mFdt, Node, "reg", &Len);
    if ((P == NULL) || (Len < (Ac + Sc) * 4)) {
      P = FdtGetProp (mFdt, Node, "size", &Len);
      Log (C_WHITE, "  R %-32a dyn size %lx", Name, ((P != NULL) && (Len >= Sc * 4)) ? Cells (P, Sc) : 0);
      continue;
    }

    A = Cells (P, Ac);
    S = Cells (P + Ac, Sc);
    Log (C_WHITE, "  R %-32a %lx+%lx", Name, A, S);
    if (AsciiStrStr (Name, "ap_md_nc_smem") != NULL) {
      mSmemNc   = A;
      mSmemNcSz = S;
    } else if (AsciiStrStr (Name, "ap_md_c_smem") != NULL) {
      mSmemC   = A;
      mSmemCSz = S;
    } else if ((AsciiStrStr (Name, "ccci_tag_mem") != NULL) && !mHaveInfo) {
      mTagBase = A;
    }
  }

  Log (C_WHITE, "  rsv nodes %u, md-related shown %u", Total, Shown);
}

STATIC
VOID
Md1Tags (
  VOID
  )
{
  UINT8        *B;
  CCCI_TAG_V2  T;
  UINT32       Off;
  UINT32       Size;
  UINT32       Num;
  UINT32       i;
  CHAR8        H[48];
  CHAR8        Nm[24];

  Log (C_CYAN, "MD1 LK tag area @%lx", mTagBase);
  Size = TAG_MAX_SIZE;
  if (mHaveInfo && (mInfo.Size != 0) && (mInfo.Size < TAG_MAX_SIZE)) {
    Size = mInfo.Size;
  }

  Log (C_WHITE, "> map tag area");
  if (!MapRead ("tag", mTagBase, TAG_MAX_SIZE)) {
    return;
  }

  // Device 映射不容許非對齊存取 → 先用 32 位元 MMIO 讀到 RAM 緩衝，之後只解析緩衝
  B = AllocateZeroPool (TAG_MAX_SIZE);
  if (B == NULL) {
    Log (C_RED, "  no pool");
    return;
  }

  Log (C_WHITE, "> read tag area (%x B)", Size);
  for (i = 0; i < Size; i += 4) {
    *(UINT32 *)(B + i) = MmioRead32 ((UINTN)mTagBase + i);
  }

  Hex (H, sizeof (H), B, 16);
  Log (C_WHITE, "  +0  %a", H);
  Hex (H, sizeof (H), B + 64, 12);
  Log (C_WHITE, "  +64 %a (off/size/next)", H);

  Num = TAG_MAX_NUM;
  if (mHaveInfo && (mInfo.TagNum > 0) && (mInfo.TagNum < TAG_MAX_NUM)) {
    Num = (UINT32)mInfo.TagNum;
  }

  Off = 0;
  for (i = 0; i < Num; i++) {
    if (Off + sizeof (T) > Size) {
      Log (C_YELLOW, "  T%02u off %x beyond size %x", i, Off, Size);
      break;
    }

    CopyMem (&T, B + Off, sizeof (T));
    if (!NameOk (T.Name, sizeof (T.Name))) {
      Log ((i == 0) ? C_YELLOW : C_WHITE, "  T%02u @%x: no valid name -> end", i, Off);
      break;
    }

    AsciiStrnCpyS (Nm, sizeof (Nm), T.Name, sizeof (Nm) - 1);
    H[0] = 0;
    if ((T.DataOffset < Size) && (T.DataSize <= Size - T.DataOffset)) {
      Hex (H, sizeof (H), B + T.DataOffset, (T.DataSize < 8) ? T.DataSize : 8);
    } else {
      AsciiStrCpyS (H, sizeof (H), "(out of range)");
    }

    Log (C_WHITE, "  T%02u %-20a o%04x n%-4x %a", i, Nm, T.DataOffset, T.DataSize, H);
    mTagsOk++;
    if ((T.NextOffset <= Off) || (T.NextOffset >= Size)) {
      if (i + 1 < Num) {
        Log (C_YELLOW, "  next %x invalid -> stop", T.NextOffset);
      }

      break;
    }

    Off = T.NextOffset;
  }

  Log (mTagsOk ? C_GREEN : C_YELLOW, "  tags parsed %u", mTagsOk);
  if (mTagsOk != 0) {
    mTagBuf  = B;        // 留給 MD6
    mTagSize = Size;
  } else {
    FreePool (B);
  }
}

STATIC
VOID
Md3Smc (
  IN UINTN        Sub,
  IN CONST CHAR8  *What
  )
{
  ARM_SMC_ARGS  A;

  ZeroMem (&A, sizeof (A));
  A.Arg0 = SIP_CCCI_CONTROL;
  A.Arg1 = MD_POWER_CONFIG;
  A.Arg2 = Sub;
  Log (C_WHITE, "> SMC %x %u %u (%a)", SIP_CCCI_CONTROL, MD_POWER_CONFIG, (UINT32)Sub, What);
  ArmCallSmc (&A);
  Log (C_WHITE, "  a0 %lx a1 %lx", (UINT64)A.Arg0, (UINT64)A.Arg1);
  Log (C_WHITE, "  a2 %lx a3 %lx", (UINT64)A.Arg2, (UINT64)A.Arg3);
  if (Sub == PC_BOOT_STATUS) {
    mBootRet = A.Arg0;
    mBootSt0 = A.Arg1;
    Log (
      ((UINT32)A.Arg1 == mBootExp) ? C_GREEN : C_YELLOW,
      "  boot_status_0 %08x %a exp %08x",
      (UINT32)A.Arg1,
      ((UINT32)A.Arg1 == mBootExp) ? "==" : "!=",
      mBootExp
      );
  }
}

STATIC
VOID
Md3 (
  VOID
  )
{
  Log (C_CYAN, "MD3 SMC MD_POWER_CONFIG queries");
  Md3Smc (PC_BOOT_STATUS, "BOOT_STATUS");
  Md3Smc (PC_CHECK_DONE, "CHECK_DONE");
  Md3Smc (PC_CHECK_FLAG, "CHECK_FLAG");
}

STATIC
VOID
Md4Spm (
  VOID
  )
{
  UINT32  Iso;

  Log (C_CYAN, "MD4 SPM MD1 power domain");
  Log (C_WHITE, "> read SPM %lx", SPM_MD1_PWR_CON);
  mPwrCon = MmioRead32 (SPM_MD1_PWR_CON);
  Iso     = MmioRead32 (SPM_MD1_EXTB_ISO);
  // kernel scpsys_md_power_on（MTK_SCPD_MD_OPS）：只設 PWR_ON 並等 PWR_ACK，不做 ON_2ND／ACK2
  mMdOn   = ((mPwrCon & (PWR_ACK | PWR_ON)) == (PWR_ACK | PWR_ON)) &&
            ((mPwrCon & (PWR_ISO | PWR_CLK_DIS)) == 0) && ((mPwrCon & PWR_RST_B) != 0);
  Log (C_WHITE, "  PWR_CON %08x EXTB_ISO %08x", mPwrCon, Iso);
  Log (
    mMdOn ? C_GREEN : C_YELLOW,
    "  rst %u iso %u on %u on2 %u cd %u b25 %u ack %u ack2 %u => %a",
    mPwrCon & 1,
    (mPwrCon >> 1) & 1,
    (mPwrCon >> 2) & 1,
    (mPwrCon >> 3) & 1,
    (mPwrCon >> 4) & 1,
    (mPwrCon >> 25) & 1,
    (mPwrCon >> 30) & 1,
    (mPwrCon >> 31) & 1,
    mMdOn ? "ON" : "OFF"
    );
}

STATIC
VOID
Md5CcifOne (
  IN CONST CHAR8  *What,
  IN UINTN        Base,
  IN BOOLEAN      Sram
  )
{
  UINT8   Buf[16];
  CHAR8   H[48];
  UINTN   i;
  UINTN   j;
  UINT32  Nz;

  Log (C_WHITE, "> read CCIF %a %lx", What, (UINT64)Base);
  Log (
    C_WHITE,
    "  %a con %x busy %x start %x",
    What,
    MmioRead32 (Base + 0x00),
    MmioRead32 (Base + 0x04),
    MmioRead32 (Base + 0x08)
    );
  Log (
    C_WHITE,
    "  %a tch %x rch %x ack %x",
    What,
    MmioRead32 (Base + 0x0C),
    MmioRead32 (Base + 0x10),
    MmioRead32 (Base + 0x14)
    );
  if (!Sram) {
    return;
  }

  for (j = 0; j < 64; j += 16) {
    for (i = 0; i < 16; i += 4) {
      *(UINT32 *)(Buf + i) = MmioRead32 (Base + CCIF_SRAM_OFS + j + i);
    }

    Hex (H, sizeof (H), Buf, 16);
    Log (C_WHITE, "  %a sram+%02x %a", What, (UINT32)j, H);
  }

  Nz = 0;
  for (i = 0; i < 0x200; i += 4) {
    if (MmioRead32 (Base + CCIF_SRAM_OFS + i) != 0) {
      Nz++;
    }
  }

  Log (C_WHITE, "  %a sram nonzero words %u/128", What, Nz);
}

STATIC
VOID
Md5Ccif (
  VOID
  )
{
  Log (C_CYAN, "MD5 CCIF");
  if (!mMdOn) {
    Log (C_YELLOW, "  MD power OFF -> skip CCIF");
    return;
  }

  Md5CcifOne ("ap", CCIF_AP_BASE, TRUE);
  Md5CcifOne ("md", CCIF_MD_BASE, TRUE);
  Md5CcifOne ("c3", CCIF_3RD_BASE, FALSE);
}

#pragma pack(1)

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
#pragma pack()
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

STATIC
UINT32
TagU32 (
  IN CONST CHAR8  *Name
  )
{
  UINT32       Sz;
  CONST UINT8  *P;

  P = TagFind (Name, &Sz);
  return ((P != NULL) && (Sz >= 4)) ? ReadUnaligned32 ((CONST UINT32 *)P) : 0xFFFFFFFF;
}

#define CCCI_SEC_FLIGHT_MODE   7
#define CCCI_SEC_CCIF_CLK_REQ  14
#define CCCI_SEC_EMI_BUS_CLR   17
#define PC_KERNEL_BOOT_UP      0
#define BOOT_PARKED            0x544300F0U
#define CKSYS_CLK_MODE         0x10000000UL
#define MD_DPSW_BASE           0x21AC0000UL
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

STATIC
VOID
Barrier (
  VOID
  )
{
  __asm__ __volatile__ ("dsb sy" ::: "memory");
}

STATIC
ARM_SMC_ARGS
CcciSmc (
  IN UINTN        X1,
  IN UINTN        X2,
  IN CONST CHAR8  *What
  )
{
  ARM_SMC_ARGS  A;

  ZeroMem (&A, sizeof (A));
  A.Arg0 = SIP_CCCI_CONTROL;
  A.Arg1 = X1;
  A.Arg2 = X2;
  Log (C_WHITE, "> SMC %x %u %u (%a)", SIP_CCCI_CONTROL, (UINT32)X1, (UINT32)X2, What);
  ArmCallSmc (&A);
  Log (C_WHITE, "  a0 %lx a1 %lx", (UINT64)A.Arg0, (UINT64)A.Arg1);
  Log (C_WHITE, "  a2 %lx a3 %lx", (UINT64)A.Arg2, (UINT64)A.Arg3);
  return A;
}
// ---------- SPMI（MT6363，SID 4；讀＝觸控驅動同款 SWINF2，寫＝白名單） ----------
#define PMIF_BASE        0x1C01A000UL
#define SWINF2_ACC       0x880
#define SWINF2_WDATA     0x884
#define SWINF2_RDATA     0x894
#define SWINF2_VLD_CLR   0x8A4
#define SWINF2_STA       0x8A8
#define MT6363_SID       4
#define R6363_BUCK_EN    0x240        // b5 VBUCK5、b6 VBUCK6
#define R6363_VSRAM_EN   0x243        // b5 VSRAM_MDFE
#define R6363_VB5_VOSEL  0x251
#define R6363_VB6_VOSEL  0x252
#define R6363_VSRAM_VSEL 0x259
#define R6363_VB5_DBG    0x1431
#define R6363_VB6_DBG    0x1432
#define R6363_VB5_OPEN   0x170D
#define R6363_VB6_OPEN   0x178D
#define VOSEL_VDIGRF     0x70         // 700000 / 6250
#define VOSEL_VMODEM     0x80         // 800000 / 6250

STATIC
EFI_STATUS
SpmiWaitIdle (
  VOID
  )
{
  UINTN  Wait;

  for (Wait = 0; Wait < 10000; Wait++) {
    if ((MmioRead32 (PMIF_BASE + SWINF2_STA) & 0xE) == 0) {
      return EFI_SUCCESS;
    }

    MicroSecondDelay (2);
  }

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
SpmiRead (
  IN  UINT16  Addr,
  OUT UINT8   *Value
  )
{
  UINTN  Wait;

  *Value = 0xFF;
  if (EFI_ERROR (SpmiWaitIdle ())) {
    return EFI_TIMEOUT;
  }

  MmioWrite32 (PMIF_BASE + SWINF2_ACC, 0xC0000000u | ((UINT32)MT6363_SID << 24) | Addr);
  for (Wait = 0; Wait < 10000; Wait++) {
    if ((MmioRead32 (PMIF_BASE + SWINF2_STA) & 0xE) == 0xC) {
      *Value = (UINT8)(MmioRead32 (PMIF_BASE + SWINF2_RDATA) & 0xFF);
      MmioWrite32 (PMIF_BASE + SWINF2_VLD_CLR, 1);
      return EFI_SUCCESS;
    }

    MicroSecondDelay (2);
  }

  MmioWrite32 (PMIF_BASE + SWINF2_VLD_CLR, 1);
  return EFI_TIMEOUT;
}

/** 只允許寫 VBUCK5／VBUCK6 VOSEL，寫後讀回核對。 **/
STATIC
EFI_STATUS
SpmiWriteVosel (
  IN UINT16  Addr,
  IN UINT8   Val
  )
{
  UINT8  Rb;

  if ((Addr != R6363_VB5_VOSEL) && (Addr != R6363_VB6_VOSEL)) {
    Log (C_RED, "  SPMI WR REFUSED %04x (not whitelisted)", Addr);
    return EFI_ACCESS_DENIED;
  }

  if (EFI_ERROR (SpmiWaitIdle ())) {
    return EFI_TIMEOUT;
  }

  MmioWrite32 (PMIF_BASE + SWINF2_WDATA, Val);
  MmioWrite32 (PMIF_BASE + SWINF2_ACC, 0xE0000000u | ((UINT32)MT6363_SID << 24) | Addr);
  if (EFI_ERROR (SpmiWaitIdle ())) {
    return EFI_TIMEOUT;
  }

  if (EFI_ERROR (SpmiRead (Addr, &Rb)) || (Rb != Val)) {
    Log (C_RED, "  SPMI %04x readback %02x != %02x", Addr, Rb, Val);
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}
// ---------- MD MTCMOS（scpsys_md_power_off／on 照抄；IFR 匯流排保護兩步） ----------
#define IFR_BUS_BASE     0x1002C000UL
#define BP0_SET          (IFR_BUS_BASE + 0x04)
#define BP0_CLR          (IFR_BUS_BASE + 0x08)
#define BP0_EN           (IFR_BUS_BASE + 0x00)
#define BP0_STA          (IFR_BUS_BASE + 0x0C)
#define BP0_MASK         BIT29
#define BP1_SET          (IFR_BUS_BASE + 0x24)
#define BP1_CLR          (IFR_BUS_BASE + 0x28)
#define BP1_EN           (IFR_BUS_BASE + 0x20)
#define BP1_STA          (IFR_BUS_BASE + 0x2C)
#define BP1_MASK         BIT0
#define CCCI_SEC_EMI_BUS_SET  16

STATIC UINT8  mVsramSel = 0;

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

/** 解除 MD 匯流排保護（反序：step1 再 step0），各等 sta 清掉。 **/
STATIC
BOOLEAN
BusProtClear (
  VOID
  )
{
  BOOLEAN  Ok;

  MmioWrite32 (BP1_CLR, BP1_MASK);
  Ok = PollBits (BP1_STA, BP1_MASK, 0, 100);
  MmioWrite32 (BP0_CLR, BP0_MASK);
  Ok = PollBits (BP0_STA, BP0_MASK, 0, 100) && Ok;
  Log (
    Ok ? C_WHITE : C_RED,
    "  bp clr en0 %08x sta0 %08x en1 %08x sta1 %08x",
    MmioRead32 (BP0_EN),
    MmioRead32 (BP0_STA),
    MmioRead32 (BP1_EN),
    MmioRead32 (BP1_STA)
    );
  return Ok;
}

/** 設 MD 匯流排保護（step0 再 step1），各等 sta 置位；失敗就反向解除。 **/
STATIC
BOOLEAN
BusProtSet (
  VOID
  )
{
  UINT32  r;

  for (r = 0; r <= 10; r++) {
    MmioWrite32 (BP0_SET, BP0_MASK);
    if ((MmioRead32 (BP0_EN) & BP0_MASK) == BP0_MASK) {
      break;
    }
  }

  if (!PollBits (BP0_STA, BP0_MASK, BP0_MASK, 100)) {
    Log (C_RED, "  bp0 set timeout en %08x sta %08x", MmioRead32 (BP0_EN), MmioRead32 (BP0_STA));
    MmioWrite32 (BP0_CLR, BP0_MASK);
    return FALSE;
  }

  for (r = 0; r <= 10; r++) {
    MmioWrite32 (BP1_SET, BP1_MASK);
    if ((MmioRead32 (BP1_EN) & BP1_MASK) == BP1_MASK) {
      break;
    }
  }

  if (!PollBits (BP1_STA, BP1_MASK, BP1_MASK, 100)) {
    Log (C_RED, "  bp1 set timeout en %08x sta %08x", MmioRead32 (BP1_EN), MmioRead32 (BP1_STA));
    MmioWrite32 (BP1_CLR, BP1_MASK);
    MmioWrite32 (BP0_CLR, BP0_MASK);
    return FALSE;
  }

  Log (
    C_WHITE,
    "  bp set en0 %08x sta0 %08x en1 %08x sta1 %08x",
    MmioRead32 (BP0_EN),
    MmioRead32 (BP0_STA),
    MmioRead32 (BP1_EN),
    MmioRead32 (BP1_STA)
    );
  return TRUE;
}

/** scpsys_md_power_on：EXTB_ISO 清 3 → PWR_ON → 等 ACK → 解除匯流排保護。 **/
STATIC
BOOLEAN
MdMtcmosOn (
  VOID
  )
{
  BOOLEAN  Ok;

  Log (C_WHITE, "> MTCMOS ON (iso down, PWR_ON, ack, bp clr)");
  MmioWrite32 (SPM_MD1_EXTB_ISO, MmioRead32 (SPM_MD1_EXTB_ISO) & ~(UINT32)0x3);
  MmioWrite32 (SPM_MD1_PWR_CON, MmioRead32 (SPM_MD1_PWR_CON) | PWR_ON);
  Ok = PollBits (SPM_MD1_PWR_CON, PWR_ACK, PWR_ACK, 1000);
  Log (
    Ok ? C_WHITE : C_RED,
    "  MTCMOS ON ack %a PWR_CON %08x ISO %08x",
    Ok ? "ok" : "TIMEOUT",
    MmioRead32 (SPM_MD1_PWR_CON),
    MmioRead32 (SPM_MD1_EXTB_ISO)
    );
  if (!Ok) {
    return FALSE;
  }

  return BusProtClear ();
}

/** scpsys_md_power_off：匯流排保護 → 清 PWR_ON → 等 ACK=0 → EXTB_ISO |= 3。失敗會嘗試開回去。 **/
STATIC
BOOLEAN
MdMtcmosOff (
  VOID
  )
{
  Log (C_WHITE, "> MTCMOS OFF (bp set, clr PWR_ON, ack 0, iso up)");
  if (!BusProtSet ()) {
    return FALSE;
  }

  MmioWrite32 (SPM_MD1_PWR_CON, MmioRead32 (SPM_MD1_PWR_CON) & ~(UINT32)PWR_ON);
  if (!PollBits (SPM_MD1_PWR_CON, PWR_ACK, 0, 1000)) {
    Log (C_RED, "  MTCMOS OFF ack stuck PWR_CON %08x -> restore", MmioRead32 (SPM_MD1_PWR_CON));
    MmioWrite32 (SPM_MD1_PWR_CON, MmioRead32 (SPM_MD1_PWR_CON) | PWR_ON);
    PollBits (SPM_MD1_PWR_CON, PWR_ACK, PWR_ACK, 1000);
    BusProtClear ();
    return FALSE;
  }

  MmioWrite32 (SPM_MD1_EXTB_ISO, MmioRead32 (SPM_MD1_EXTB_ISO) | 0x3);
  Log (C_WHITE, "  MTCMOS OFF PWR_CON %08x ISO %08x", MmioRead32 (SPM_MD1_PWR_CON), MmioRead32 (SPM_MD1_EXTB_ISO));
  return TRUE;
}

STATIC UINT8    mVb5Sel  = 0;
STATIC UINT8    mVb6Sel  = 0;
STATIC BOOLEAN  mPmicOk  = FALSE;
STATIC BOOLEAN  mPmicOk0 = FALSE;            // gate before the modem ran

STATIC
UINT8
Rd6363 (
  IN UINT16  Addr
  )
{
  UINT8  V;

  if (EFI_ERROR (SpmiRead (Addr, &V))) {
    return 0xEE;
  }

  return V;
}

/** P0：MT6363 唯讀快照＋寫入閘門判定。 **/
STATIC
VOID
Md8Pmic (
  IN CONST CHAR8  *When
  )
{
  UINT8    Id[4];
  UINT8    En;
  UINT8    Ven;
  UINT8    Vs;
  UINT8    D5;
  UINT8    D6;
  UINTN    i;
  BOOLEAN  IdOk;

  Log (C_WHITE, "> P0 MT6363 read (%a)", When);
  for (i = 0; i < 4; i++) {
    Id[i] = Rd6363 ((UINT16)(0x08 + i));
  }

  En      = Rd6363 (R6363_BUCK_EN);
  mVb5Sel = Rd6363 (R6363_VB5_VOSEL);
  mVb6Sel = Rd6363 (R6363_VB6_VOSEL);
  D5      = Rd6363 (R6363_VB5_DBG);
  D6      = Rd6363 (R6363_VB6_DBG);
  Ven     = Rd6363 (R6363_VSRAM_EN);
  Vs      = Rd6363 (R6363_VSRAM_VSEL);
  mVsramSel = Vs;
  Log (C_WHITE, "  P0 id %02x %02x %02x %02x  buck_en %02x", Id[0], Id[1], Id[2], Id[3], En);
  Log (
    C_WHITE,
    "  P0 vb5 sel %02x (%u mV) dbg %02x  vb6 sel %02x (%u mV) dbg %02x",
    mVb5Sel,
    (UINT32)mVb5Sel * 625 / 100,
    D5,
    mVb6Sel,
    (UINT32)mVb6Sel * 625 / 100,
    D6
    );
  Log (
    C_WHITE,
    "  P0 op_en %02x %02x  vsram_mdfe en %02x sel %02x (%u mV)",
    Rd6363 (R6363_VB5_OPEN),
    Rd6363 (R6363_VB6_OPEN),
    Ven,
    Vs,
    400 + (UINT32)(Vs & 0x7F) * 625 / 100
    );

  IdOk = FALSE;
  for (i = 0; i < 4; i++) {
    if (Id[i] == 0x63) {
      IdOk = TRUE;
    }
  }

  mPmicOk = IdOk && ((En & (BIT5 | BIT6)) == (BIT5 | BIT6)) &&
            (mVb5Sel >= 0x60) && (mVb5Sel <= 0x98) && (mVb6Sel >= 0x60) && (mVb6Sel <= 0x98) &&
            (((mVb5Sel > VOSEL_VDIGRF) ? mVb5Sel - VOSEL_VDIGRF : VOSEL_VDIGRF - mVb5Sel) <= 0x20) &&
            (((mVb6Sel > VOSEL_VMODEM) ? mVb6Sel - VOSEL_VMODEM : VOSEL_VMODEM - mVb6Sel) <= 0x20);
  if (!mPmicOk && mPmicOk0 && IdOk && ((En & (BIT5 | BIT6)) == (BIT5 | BIT6)) &&
      (mVb5Sel >= 0x40) && (mVb5Sel <= 0x98) && (mVb6Sel >= 0x40) && (mVb6Sel <= 0x98)) {
    mPmicOk = TRUE;                          // the modem's own DVFS left a lower level, still the same chip and rails
  }

  Log (mPmicOk ? C_GREEN : C_YELLOW, "  P0 PMIC/DPSW write gate: %a", mPmicOk ? "OPEN" : "CLOSED (skip PMIC+DPSW)");
}

/** 靜默查 boot status（觀察迴圈用）。 **/
STATIC
VOID
BootStatus (
  OUT UINT32  *S0,
  OUT UINT32  *S1
  )
{
  ARM_SMC_ARGS  A;

  ZeroMem (&A, sizeof (A));
  A.Arg0 = SIP_CCCI_CONTROL;
  A.Arg1 = MD_POWER_CONFIG;
  A.Arg2 = PC_BOOT_STATUS;
  ArmCallSmc (&A);
  *S0 = (UINT32)A.Arg1;
  *S1 = (UINT32)A.Arg2;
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

/** 以 Normal-NC（WC）映射一段 smem；失敗回 FALSE。 **/
STATIC
BOOLEAN
MapWc (
  IN UINT64  Base,
  IN UINT64  Len
  )
{
  UINT64      A;
  UINT64      L;
  EFI_STATUS  Status;

  if (mCpu == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&mCpu))) {
      mCpu = NULL;
      return FALSE;
    }
  }

  A      = Base & ~0xFFFULL;
  L      = ((Base + Len + 0xFFF) & ~0xFFFULL) - A;
  Status = mCpu->SetMemoryAttributes (mCpu, A, L, EFI_MEMORY_WC);
  if (EFI_ERROR (Status)) {
    Log (C_RED, "  map WC %lx+%lx: %r", A, L, Status);
    return FALSE;
  }

  return TRUE;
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

/** 建 16 組 ring buffer（ccci_create_ringbuf 格式），回傳用掉的位元組數；超出 Cap 回 0。 **/
STATIC
UINT32
BuildRings (
  IN UINT64        Base,
  IN UINT32        Cap,
  IN CONST UINT32  *Rx,
  IN CONST UINT32  *Tx
  )
{
  UINT32  i;
  UINT32  Off;
  UINT32  Len;
  UINTN   B;

  Off = 0;
  for (i = 0; i < QUEUE_NUM; i++) {
    Len = RBF_CTL_LEN + Rx[i] + Tx[i];
    if (Off + Len > Cap) {
      return 0;
    }

    B = (UINTN)(Base + Off);
    MmioWrite32 (B + 0, RBF_HEADER);
    MmioWrite32 (B + 4, RBF_HEADER);
    MmioWrite32 (B + 8, 0);          // rx read
    MmioWrite32 (B + 12, 0);         // rx write
    MmioWrite32 (B + 16, Rx[i]);     // rx length
    MmioWrite32 (B + 20, 0);         // tx read
    MmioWrite32 (B + 24, 0);         // tx write
    MmioWrite32 (B + 28, Tx[i]);     // tx length
    MmioWrite32 (B + Len - 4, RBF_FOOTER);
    MmioWrite32 (B + Len - 8, RBF_FOOTER);
    Off += Len;
  }

  return Off;
}
// ---------- HS1 回應（M2d） ----------
#define ID_RUNTIME_DATA     14
#define CCIF_ACK            0x14
#define CCIF_BUSY           0x04
#define CCIF_START          0x08
#define CCIF_TCHNUM         0x0C
#define CH_SRAM             15
#define MD_INIT_CHK_ID      0x5555FFFFU
#define MD_FEATURE_PATTERN  0x49434343U
#define AP_FEATURE_PATTERN  0x43434349U
#define RT_AP_SIZE          0x800
#define RT_REPLAY_BYTES     0x37C

// 真機 Android（klimt_ccci_20261126-165007／ccci_dump「AP runtime data」）原樣：64 個 ccci_runtime_feature 項
STATIC UINT8         mHs1[0xF0];

STATIC CONST UINT32  mRtReplay[224] = {
0x00000200, 0x00000010, 0x00000000, 0x000F0000,
0x00000000, 0x00000000, 0x00000201, 0x00000008,
0x40010000, 0x00010000, 0x00000202, 0x00000008,
0x40054000, 0x000B4280, 0x00000003, 0x00000000,
0x00000004, 0x00000000, 0x00000005, 0x00000000,
0x00000206, 0x00000010, 0x00000000, 0x00000000,
0x00000000, 0x00000000, 0x00000207, 0x00000010,
0x99FAE573, 0x00000000, 0x00000000, 0x00000000,
0x00000008, 0x00000000, 0x00000209, 0x00000010,
0x00000000, 0x00000079, 0x00000000, 0x00000000,
0x0000020A, 0x00000010, 0x00000003, 0x00000000,
0x00000000, 0x00000000, 0x0000120B, 0x00000020,
0x6B07F24A, 0x00000000, 0xFFFFFE20, 0x00000000,
0x0008B95F, 0x00000000, 0x0CA4FC18, 0x00000000,
0x0000020C, 0x00000010, 0x00000000, 0x00000000,
0x00000000, 0x00000000, 0x0000020D, 0x00000008,
0xCE000000, 0x04187650, 0x0000020E, 0x00000008,
0x40028000, 0x00008000, 0x0000020F, 0x00000010,
0x40030000, 0x00001000, 0x43100000, 0x0017C000,
0x00000210, 0x00000008, 0x43300000, 0x00E00000,
0x00000211, 0x00000008, 0x40034000, 0x00002000,
0x00000212, 0x00000008, 0x40038000, 0x0000B000,
0x00000013, 0x00000000, 0x00000214, 0x00000004,
0x00000DF0, 0x00000015, 0x00000000, 0x00000116,
0x00000000, 0x00000117, 0x00000000, 0x00000118,
0x00000000, 0x00000219, 0x00000008, 0x40128000,
0x00000000, 0x0000021A, 0x00000008, 0x40044000,
0x0000D000, 0x0000021B, 0x00000000, 0x0000021C,
0x00000008, 0x40108400, 0x0001E400, 0x0000011D,
0x00000000, 0x0000021E, 0x00000008, 0x42000000,
0x00D80000, 0x0000021F, 0x00000008, 0x44100000,
0x00060000, 0x00000220, 0x00000004, 0x00000000,
0x00000121, 0x00000000, 0x00000122, 0x00000000,
0x00000223, 0x00000008, 0x40000000, 0x00010000,
0x00000224, 0x00000008, 0x42D80000, 0x00300000,
0x00000025, 0x00000000, 0x00000226, 0x00000030,
0x00000000, 0x1E000000, 0xCE000000, 0x00000000,
0x40000000, 0x00140000, 0xEE000000, 0x00000000,
0x42000000, 0x02160000, 0xCA000000, 0x00000000,
0x00000027, 0x00000000, 0x00000028, 0x00000000,
0x00000029, 0x00000000, 0x0000012A, 0x00000000,
0x0000012B, 0x00000000, 0x0000012C, 0x00000000,
0x0000022D, 0x00000008, 0x40128000, 0x00010000,
0x0000012E, 0x00000000, 0x0000012F, 0x00000000,
0x00000130, 0x00000000, 0x00000031, 0x00000000,
0x00000032, 0x00000000, 0x00000033, 0x00000000,
0x00000034, 0x00000000, 0x00000035, 0x00000000,
0x00000236, 0x0000002C, 0x53504D00, 0x000003E8,
0x000000A0, 0x00000BB8, 0x00000001, 0x00000A82,
0x00000001, 0x00000B9A, 0x00000001, 0x00000460,
0x00000001, 0x00000037, 0x00000000, 0x00000238,
0x00000008, 0x40020000, 0x00000200, 0x00000239,
0x00000008, 0x40024000, 0x00000200, 0x0000003A,
0x00000000, 0x0000003B, 0x00000000, 0x0000003C,
0x00000000, 0x0000003D, 0x00000000, 0x0000003E,
0x00000000, 0x0000003F, 0x00000000, 0x00000000
};

/** 逐項比對重放項與 MD 這次的 feature 查詢（規則見下）。回傳不符數。 **/
STATIC
UINT32
RtCheck (
  IN CONST UINT8  *MdFeat       // md_query_ap_feature.feature_set[64]
  )
{
  CONST UINT8  *B;
  UINT32       Off;
  UINT32       Len;
  UINT32       n;
  UINT32       Bad;
  UINT8        Id;
  UINT8        Mask;

  B   = (CONST UINT8 *)mRtReplay;
  Off = 0;
  Bad = 0;
  for (n = 0; (n < 64) && (Off + 8 <= RT_REPLAY_BYTES); n++) {
    Id  = B[Off];
    Len = ReadUnaligned32 ((CONST UINT32 *)(B + Off + 4));
    if (Id != n) {
      Log (C_RED, "  RT replay entry %u has id %u", n, Id);
      return 99;
    }

    // 照 kernel ccci_md_prepare_runtime_data 的規則判斷重放項與這次 MD 查詢是否相容：
    //   MD 0（不存在）／2（必須）→ 原樣回；1（不支援）→ 0；3（可選）／4（向下相容）→ AP 決定 1 或 2
    Mask = MdFeat[n] & 0x0F;
    if ((((Mask == 2) || (Mask == 0)) && (B[Off + 1] != MdFeat[n])) ||
        ((Mask == 1) && (B[Off + 1] != 0)) ||
        (((Mask == 3) || (Mask == 4)) && ((B[Off + 1] & 0x0F) != 1) && ((B[Off + 1] & 0x0F) != 2)) ||
        (Mask > 4))
    {
      Log (C_YELLOW, "  RT feat %02x md %02x replay %02x", n, MdFeat[n], B[Off + 1]);
      Bad++;
    }

    Off += 8 + Len;
  }

  if ((n != 64) || (Off != RT_REPLAY_BYTES)) {
    Log (C_RED, "  RT replay walk n %u off %x", n, Off);
    return 99;
  }

  return Bad;
}
// ---------- DRDI 來源：照 ccci_rpcd＋libccci_util find_image_from_pt，從 modem_<slot> 分割區找 md1drdi ----------
#define MDIMG_MAGIC         0x58881688U
#define MDIMG_HDR_SIZE      0x200
#define DRDI_SMEM_SIZE      0x10000U          // BANK4_DRDI_SMEM_SIZE
#define DRDI_IOBUF_SIZE     0x14000U          // 64 KB＋兩個 4 KB 區塊的邊界餘量
#define ID_MD_DRDI          41

STATIC EFI_BLOCK_IO_PROTOCOL  *mDrdiBio   = NULL;
STATIC UINT64                 mDrdiOff    = 0;      // md1drdi 資料在分割區內的位元組偏移
STATIC UINT32                 mDrdiSize   = 0;
STATIC BOOLEAN                mDrdiOk     = FALSE;
STATIC UINT8                  *mIoBuf     = NULL;
STATIC UINT32                 mMdRomSize  = 0;      // md1rom 大小（assert 時印 LR 附近的程式碼用）
STATIC SMEM_REG               mDrdiSmem;
STATIC UINT32                 mAmmsTotal  = 0;      // init 指令給的 total_num
STATIC INT32                  mAmmsState  = -1;     // rpcd 的 copy state：-1 未複製／0 已複製（非最後）／1 完成
STATIC BOOLEAN                mAmmsQuiet  = FALSE;  // 重複的 copy 指令不逐行印（log 每行約 10 ms，太慢）
STATIC UINT32                 mAmmsCopies = 0;
STATIC UINT32                 mAmmsBytes  = 0;

/** 從 BlockIo 讀任意位元組範圍（經頁對齊中繼緩衝；唯讀）。 **/
STATIC
BOOLEAN
DiskRead (
  IN  EFI_BLOCK_IO_PROTOCOL  *Bio,
  IN  UINT64                 Off,
  OUT UINT8                  *Dst,
  IN  UINT32                 Len
  )
{
  UINT32      Bs;
  UINT64      Lba;
  UINT32      Skip;
  UINT32      Chunk;
  UINT32      Bytes;
  UINT64      Total;
  EFI_STATUS  St;

  Bs = Bio->Media->BlockSize;
  if ((mIoBuf == NULL) || (Bs == 0) || (Bs > 0x2000) || ((DRDI_IOBUF_SIZE % Bs) != 0)) {
    return FALSE;
  }

  Total = MultU64x32 (Bio->Media->LastBlock + 1, Bs);
  if ((Off + Len > Total) || (Off + Len < Off)) {
    return FALSE;
  }

  while (Len > 0) {
    Lba   = DivU64x32 (Off, Bs);
    Skip  = (UINT32)(Off - MultU64x32 (Lba, Bs));
    Chunk = DRDI_IOBUF_SIZE - Skip;
    if (Chunk > Len) {
      Chunk = Len;
    }

    Bytes = ((Skip + Chunk + Bs - 1) / Bs) * Bs;
    St    = Bio->ReadBlocks (Bio, Bio->Media->MediaId, Lba, Bytes, mIoBuf);
    if (EFI_ERROR (St)) {
      Log (C_RED, "  DRDI ReadBlocks lba %lx n %x %r", Lba, Bytes, St);
      return FALSE;
    }

    CopyMem (Dst, mIoBuf + Skip, Chunk);
    Dst += Chunk;
    Off += Chunk;
    Len -= Chunk;
  }

  return TRUE;
}

/** 照 find_image_from_pt_internal 走 MD 映像標頭鏈，找名稱 Want；順便記 md1rom 的 dsize。 **/
STATIC
BOOLEAN
MdImgFind (
  IN  EFI_BLOCK_IO_PROTOCOL  *Bio,
  IN  CONST CHAR8            *Want,
  OUT UINT64                 *Off,
  OUT UINT32                 *Size,
  OUT UINT32                 *RomSize
  )
{
  UINT8   H[MDIMG_HDR_SIZE];
  UINT64  Cur;
  UINT32  Pad;
  UINT32  D;
  UINT32  Al;
  UINT32  Hs;
  UINT32  W;
  UINT32  n;

  Cur      = 0;
  Pad      = 0;
  *RomSize = 0;
  for (n = 0; n < 48; n++) {
    if (!DiskRead (Bio, Cur, H, MDIMG_HDR_SIZE)) {
      return FALSE;
    }

    if (ReadUnaligned32 ((UINT32 *)H) != MDIMG_MAGIC) {
      Cur += Pad;
      if (!DiskRead (Bio, Cur, H, MDIMG_HDR_SIZE) || (ReadUnaligned32 ((UINT32 *)H) != MDIMG_MAGIC)) {
        Log (C_YELLOW, "    img magic %08x at %lx", ReadUnaligned32 ((UINT32 *)H), Cur);
        return FALSE;
      }
    }

    H[0x27] = 0;
    D       = ReadUnaligned32 ((UINT32 *)(H + 4));
    Log (C_WHITE, "    img %-10a at %08lx dsize %08x end %x al %x", (CHAR8 *)(H + 8), Cur, D, ReadUnaligned32 ((UINT32 *)(H + 0x40)), ReadUnaligned32 ((UINT32 *)(H + 0x44)));
    if (AsciiStrCmp ((CHAR8 *)(H + 8), "md1rom") == 0) {
      *RomSize = D;
    }

    if (AsciiStrCmp ((CHAR8 *)(H + 8), Want) == 0) {
      *Off  = Cur + MDIMG_HDR_SIZE;
      *Size = D;
      return TRUE;
    }

    if (ReadUnaligned32 ((UINT32 *)(H + 0x40)) != 0) {
      return FALSE;                         // img_list_end
    }

    Al = ReadUnaligned32 ((UINT32 *)(H + 0x44));
    if (Al != 0) {
      D = (D + Al - 1) & (UINT32)(0U - Al);
    }

    Hs = ReadUnaligned32 ((UINT32 *)(H + 0x34));
    if (Hs == 0) {
      Hs = MDIMG_HDR_SIZE;
    }

    W   = Hs + D;
    Cur = Cur + W;
    Pad = ((W + 0xFFF) & ~0xFFFU) - W + 0x100;
  }

  return FALSE;
}

/** RTB 時（放行 MD 前）找 md1drdi：modem_a、modem_b、md1img_a、md1img_b；優先選 md1rom 大小＝LK tag md1img 的那個。 **/
STATIC
VOID
DrdiPrepare (
  VOID
  )
{
  STATIC CONST CHAR16  *Names[] = { L"modem_a", L"modem_b", L"md1img_a", L"md1img_b" };
  EFI_HANDLE                   *Hs;
  UINTN                        Cnt;
  UINTN                        i;
  UINTN                        k;
  EFI_PARTITION_INFO_PROTOCOL  *Pi;
  EFI_BLOCK_IO_PROTOCOL        *Bio;
  UINT64                       Off;
  UINT32                       Size;
  UINT32                       Rom;
  UINT32                       Want;
  BOOLEAN                      Pick;
  EFI_BLOCK_IO_PROTOCOL        *FbBio;
  UINT64                       FbOff;
  UINT32                       FbSize;

  FbBio  = NULL;
  FbOff  = 0;
  FbSize = 0;

  Log (C_CYAN, "MD DR DRDI source (md1drdi in modem partition, read-only)");
  FindSmem (ID_MD_DRDI, &mDrdiSmem);
  Log (C_WHITE, "  DR smem id41 %a %lx+%x md %x", mDrdiSmem.Found ? "ok" : "none", mDrdiSmem.ApPhy, mDrdiSmem.Size, mDrdiSmem.MdOffset);
  if (!mDrdiSmem.Found || (mDrdiSmem.Size != DRDI_SMEM_SIZE) || !InSmem (&mDrdiSmem) || mDrdiSmem.IsC) {
    Log (C_RED, "  DR drdi smem unusable -> AMMS will fail");
    return;
  }

  mIoBuf = AllocatePages (EFI_SIZE_TO_PAGES (DRDI_IOBUF_SIZE));
  if (mIoBuf == NULL) {
    Log (C_RED, "  DR no io buffer");
    return;
  }

  Want = TagU32 ("md1img");
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Cnt, &Hs))) {
    Log (C_RED, "  DR no PartitionInfo handles");
    return;
  }

  Log (C_WHITE, "  DR %u partitions, want md1rom size %x", (UINT32)Cnt, Want);
  for (k = 0; (k < ARRAY_SIZE (Names)) && !mDrdiOk; k++) {
    for (i = 0; i < Cnt; i++) {
      if (EFI_ERROR (gBS->HandleProtocol (Hs[i], &gEfiPartitionInfoProtocolGuid, (VOID **)&Pi)) ||
          (Pi->Type != PARTITION_TYPE_GPT) ||
          (StrnCmp (Pi->Info.Gpt.PartitionName, Names[k], 36) != 0) ||
          EFI_ERROR (gBS->HandleProtocol (Hs[i], &gEfiBlockIoProtocolGuid, (VOID **)&Bio)))
      {
        continue;
      }

      Log (C_WHITE, "  DR %s bs %u blocks %lx", Names[k], Bio->Media->BlockSize, Bio->Media->LastBlock + 1);
      if (!MdImgFind (Bio, "md1drdi", &Off, &Size, &Rom)) {
        Log (C_YELLOW, "  DR %s: md1drdi not found", Names[k]);
        continue;
      }

      if ((Size == 0) || (Size > 0x20000000)) {
        Log (C_YELLOW, "  DR %s: md1drdi size %x abnormal", Names[k], Size);
        continue;
      }

      Pick = (Want == 0) || (Rom == Want);
      Log (
        Pick ? C_GREEN : C_YELLOW,
        "  DR %s: md1drdi off %lx size %x md1rom %x%a",
        Names[k],
        Off,
        Size,
        Rom,
        Pick ? " <- use" : " (md1rom != tag)"
        );
      if (Pick) {
        mDrdiBio   = Bio;
        mDrdiOff   = Off;
        mDrdiSize  = Size;
        mDrdiOk    = TRUE;
        mMdRomSize = Rom;
        break;
      }

      if (FbBio == NULL) {
        FbBio      = Bio;
        FbOff      = Off;
        FbSize     = Size;
        mMdRomSize = Rom;
      }
    }
  }

  FreePool (Hs);
  if (!mDrdiOk && (FbBio != NULL)) {
    Log (C_YELLOW, "  DR no md1rom size match -> use first found");
    mDrdiBio  = FbBio;
    mDrdiOff  = FbOff;
    mDrdiSize = FbSize;
    mDrdiOk   = TRUE;
  }

  if (!mDrdiOk) {
    Log (C_RED, "  DR md1drdi not found -> AMMS init will report fail");
  }
}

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
  UINT8   *Tmp;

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
  Tmp    = AllocatePool (DRDI_SMEM_SIZE);
  if ((Tmp == NULL) || !mDrdiOk) {
    mAmmsState = -1;
    Out[0]     = 0xFF;
    if (Tmp != NULL) {
      FreePool (Tmp);
    }

    return -1;
  }

  for (i = 0; i < mAmmsTotal; i++) {
    S = ReadUnaligned32 ((CONST UINT32 *)(In + 8 + i * 12));
    D = ReadUnaligned32 ((CONST UINT32 *)(In + 12 + i * 12));
    L = ReadUnaligned32 ((CONST UINT32 *)(In + 16 + i * 12));
    if (L == 0) {
      continue;
    }

    if (!DiskRead (mDrdiBio, mDrdiOff + S, Tmp, L)) {
      Log (C_RED, "  AMMS read set %u src %x len %x fail", i, S, L);
      mAmmsState = -1;
      Out[0]     = 0xFF;
      FreePool (Tmp);
      return -1;
    }

    for (k = 0; k < L; k++) {             // Normal-NC（WC）映射，可逐位元組寫
      MmioWrite8 ((UINTN)mDrdiSmem.ApPhy + D + k, Tmp[k]);
    }

    mAmmsState  = (In[4] == 1) ? 1 : 0;
    mAmmsBytes += L;
    if (!mAmmsQuiet) {
      Log (C_GREEN, "    copy set %2u drdi+%06x -> smem+%05x len %05x ok", i, S, D, L);
    }
  }

  Barrier ();
  FreePool (Tmp);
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
#define CH_STATUS_RX        67                // MD 對狀態詢問的回覆
#define CH_STATUS_TX        68                // kernel ccci_fsm_poller：佇列 0，data0 0xFFFFFFFF、data1 0、reserved 0
#define RPC_RESP_ID         0xFFFF0000U
#define RPC_MAX_PKT         0x1000            // FS 分段最大 0xD94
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
STATIC UINT32   mPropMiss    = 0;     // 答不出的系統屬性次數
STATIC UINT64   mRnd         = 0;     // RPC 0x4012 的亂數狀態
STATIC BOOLEAN  mPollAck     = FALSE; // MD 回了狀態詢問

// MD 用 RPC 0x400F 查的 Android 系統屬性。值全部取自這支手機（klimt_global）的開機紀錄，不要填猜的值。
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
  for (i = 0; ; i++) {                // 滿了就等 MD 讀走（最多約 500 ms）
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
// ---------- DPMAIF：處理器與數據機之間搬 IP 封包的硬體 ----------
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
#define DP_O_SKB       0x100000U
#define DP_O_PAGE      0x500000U
#define DP_MEM_SZ      0x900000U
STATIC_ASSERT (DP_BAT_N * 8 == DP_O_FRG - DP_O_BAT, "bat ring");
STATIC_ASSERT (DP_PIT_N * 16 == DP_O_DRB - DP_O_PIT, "pit ring");
STATIC_ASSERT (DP_BUF_N * DP_BUF_SZ == DP_MEM_SZ - DP_O_PAGE, "buffers");
#define DP_REG_N       18U

STATIC BOOLEAN  mDpUp      = FALSE;           // 啟動成功
STATIC UINT64   mDpMem     = 0;
STATIC UINT64   mDpGive    = 0;               // 不是 0 就用這一塊（交接區）
STATIC UINT32   mDpTxq     = 0;               // 數據機用 RPC 0x400D 指定的上行佇列
STATIC CHAR8    mDpWhy[48] = "not started";
STATIC UINT32   mDpReg[2][DP_REG_N];          // 啟動後、測試後各拍一次
STATIC UINT32   mDpCg      = 0;
STATIC UINT32   mDpCk      = 0;

STATIC CONST UINT32  mDpRegA[DP_REG_N] = {
  DP_AOUL + 0x1C, DP_SUL + 0xE0, DP_SUL + 0xEC, DP_PDUL + 0x88, DP_MISC + 0x00, DP_AOUL + 0x80,
  DP_MISC + 0x50, DP_AOUL + 0x90, DP_SDL + 0xD8, DP_SDL + 0xDC, DP_SDL + 0x78, DP_SDL + 0x60,
  DP_PDDL + 0x0C, DP_PDDL + 0xB4, DP_PDDL + 0xA8, DP_MISC + 0x30, DP_MISC + 0x40, DP_MISC + 0x60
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

/** 啟動。失敗就回 FALSE 並留下原因；數據機照常測，只是不傳資料。 **/
STATIC
BOOLEAN
DpStart (
  VOID
  )
{
  EFI_PHYSICAL_ADDRESS  Pa;
  EFI_STATUS            St;
  CONST UINT8           *T;
  UINT64                Md;
  UINT64                B;
  UINT32                Sz;
  UINT32                i;
  UINT32                k;
  UINT32                V;

  V = 0;
  // 1. 數據機記憶體的起點（LK 給的），上面的硬體要用它換算數據機那一側的位址
  T  = TagFind ("md_bank0_base", &Sz);
  Md = ((T != NULL) && (Sz >= 8)) ? ReadUnaligned64 ((CONST UINT64 *)T) : 0;
  if ((Md < 0x80000000ULL) || (Md >= 0x400000000ULL) || ((Md & 0x1FFFFFF) != 0)) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "no modem memory address");
    return FALSE;
  }

  // 2. 記憶體
  Pa = mDpGive;                               // 交接區裡的那一塊，Windows 接著用
  St = EFI_SUCCESS;
  if (mDpGive == 0) {
    Pa = 0x87FFFFFFULL;                       // 先試 Wi-Fi 探針的 DMA 一直在用的那一段
    St = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, EFI_SIZE_TO_PAGES (DP_MEM_SZ), &Pa);
  }

  if (EFI_ERROR (St)) {
    Pa = 0xEFFFFFFFULL;
    St = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, EFI_SIZE_TO_PAGES (DP_MEM_SZ), &Pa);
  }

  if (EFI_ERROR (St)) {
    AsciiSPrint (mDpWhy, sizeof (mDpWhy), "no memory (%r)", St);
    return FALSE;
  }

  mDpMem = Pa;
  ZeroMem ((VOID *)(UINTN)Pa, DP_MEM_SZ);
  for (k = 0; k < 2; k++) {
    B = Pa + ((k == 0) ? DP_O_BAT : DP_O_FRG);
    for (i = 0; i < ((mDpGive != 0) ? DP_BAT_N : DP_BUF_N); i++) {   // 交給 Windows 時整圈都填好：第 i 格固定用第 i % DP_BUF_N 個緩衝
      WriteUnaligned64 ((UINT64 *)(UINTN)(B + i * 8), Pa + ((k == 0) ? DP_O_SKB : DP_O_PAGE) + (i % DP_BUF_N) * DP_BUF_SZ);   // {位址低 32、高 8}
    }
  }

  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)Pa, DP_MEM_SZ);
  Barrier ();

  // 3. 時脈
  Log (C_WHITE, "> S3 DPMAIF clock (memory %lx, modem memory %lx)", Pa, Md);
  mDpCg = MmioRead32 (DP_IFRMEM + 0xD00);
  mDpCk = MmioRead32 (DP_CLK_CFG14);
  if ((mDpCk & BIT7) != 0) {
    DpSet (DP_CLK_CFG14C, BIT7);
    DpSet (DP_CLK_UPD1, BIT25);
    if (!PollBits (DP_CLK_FENC1, BIT7, BIT7, 20)) {
      AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "main clock did not start");
      return FALSE;
    }
  }

  DpSet (DP_IFRMEM + 0xD08, BIT2 | BIT3);
  if ((MmioRead32 (DP_IFRMEM + 0xD00) & (BIT2 | BIT3)) != 0) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "clock gate stayed closed");
    return FALSE;
  }

  MicroSecondDelay (100);

  // 4. 共用部分
  Log (C_WHITE, "> S3 DPMAIF registers");
  DpMod (DP_INFRA_CTL, 0, BIT15);
  DpMod (DP_MISC + 0x94, 0, BIT0);
  if (!PollBits (DP_MISC + 0x94, BIT0, 0, 20)) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "memory clear did not finish");
    return FALSE;
  }

  DpSet (DP_MISC + 0x68, 0x7F);
  for (i = 0; i < 24; i++) {                  // 每 32 MB 一格，三格一個暫存器；前 16 格有效
    if (i % 3 == 0) {
      V = 0;
    }

    V |= (((UINT32)RShiftU64 (Md + MultU64x32 (0x2000000ULL, i), 25) & 0x1FF) << 1 | ((i < 16) ? 1U : 0U)) << (10 * (i % 3));
    if (i % 3 == 2) {
      DpSet (DP_SMISC + 0x0C + (i / 3) * 4, V);
    }
  }

  DpSet (DP_AOUL + 0x8C, BIT9 | BIT10 | BIT15 | BIT16);
  DpSet (DP_PDDL + 0xA8, 0xFF);

  // 5. 中斷來源照原廠設（UEFI 的中斷控制器沒有開這兩條線，我們用輪詢）
  DpSet (DP_MISC + 0x00, 0xFFFFFFFF);
  DpSet (DP_AOUL + 0x84, 0x01FF800F);
  DpSet (DP_AOUL + 0x88, (UINT32)~0x01FF800FU);
  DpSet (DP_MISC + 0x50, 0xFFFFFFFF);
  DpSet (DP_AOUL + 0x94, 0x41);
  DpSet (DP_AOUL + 0x98, (UINT32)~0x41U);
  DpSet (DP_MISC + 0x60, 0xFFFFFFFF);
  DpSet (DP_AOUL + 0x9C, 0);

  // 6. 下行：封包規則
  DpMod (DP_SDL + 0x00, 0xFFFFFFFF, (1U << 16) | ((64 / 16) << 8) | 64);
  DpMod (DP_SDL + 0x0C, BIT22 | BIT23, BIT23 | BIT13);
  DpSet (DP_SDL + 0x04, 3 * 1024 + 8);
  DpMod (DP_SDL + 0x08, 0xFF000000, 124U << 24);
  DpMod (DP_PDDL + 0x0C, 0, BIT22);

  //    PIT 環
  B = Pa + DP_O_PIT;
  DpSet (DP_PDDL + 0x28, (UINT32)B);
  DpMod (DP_PDDL + 0x2C, 0xFF03FFFF, ((UINT32)RShiftU64 (B, 8) & 0xFF000000) | DP_PIT_N);
  DpMod (DP_PDDL + 0x34, 0, BIT0);
  if (!DpCmd (DP_PDDL + 0x20, BIT0)) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "PIT ring not accepted");
    return FALSE;
  }

  //    BAT 環兩個：一般緩衝、延伸緩衝
  DpMod (DP_SDL + 0x08, 0x1FFFF, (1664 / 128) << 8);
  DpMod (DP_SDL + 0x0C, 0x3F << 16, 62U << 16);
  for (k = 0; k < 2; k++) {
    if (k == 1) {
      DpMod (DP_SDL + 0x10, BIT28 | 0xFFFF, BIT28 | ((1920 / 128) << 8) | 62);
    }

    B = Pa + ((k == 0) ? DP_O_BAT : DP_O_FRG);
    DpSet (DP_PDDL + 0x08, (UINT32)B);
    DpMod (DP_PDDL + 0x0C, 0xFF01FFFF, ((UINT32)RShiftU64 (B, 8) & 0xFF000000) | DP_BAT_N);
    if (!DpCmd (DP_PDDL + 0x00, BIT0 | ((k == 1) ? BIT16 : 0))) {
      AsciiSPrint (mDpWhy, sizeof (mDpWhy), "BAT ring %u not accepted", k);
      return FALSE;
    }
  }

  DpMod (DP_SDL + 0x0C, 0, BIT31);
  if (!DpCmd (DP_PDDL + 0x04, DP_BUF_N | BIT16) || !DpCmd (DP_PDDL + 0x04, DP_BUF_N)) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "buffers not accepted");
    return FALSE;
  }

  DpMod (DP_PDDL + 0x0C, 0, BIT16);
  if (!DpCmd (DP_PDDL + 0x00, BIT16) || !DpCmd (DP_PDDL + 0x00, 0)) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "receive side not enabled");
    return FALSE;
  }

  // 7. 上行：四個 DRB 環
  for (i = 0; i < 4; i++) {
    B = Pa + DP_O_DRB + i * DP_DRB_N * 8;
    DpMod (DP_SUL + 0x14 + 0x10 * i, 0xFF00FFFF, ((UINT32)RShiftU64 (B, 8) & 0xFF000000) | (DP_DRB_N * 8 / 4));
    DpSet (DP_SUL + 0x10 + 0x10 * i, (UINT32)B);
    DpMod (DP_AOUL + 0x1C, 0, (1U << i) | (1U << (i + 8)));
  }

  // 8. 設定完成
  DpMod (DP_MISC + 0x90, 0, BIT0);
  if (!PollBits (DP_MISC + 0x90, BIT0, 0, 20)) {
    AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "settings were not taken over");
    return FALSE;
  }

  DpSet (DP_AOUL + 0x00, BIT0);
  DpSet (DP_AODL + 0x00, BIT0);
  V = MmioRead32 (DP_MISC + 0x60);
  if (V != 0) {
    DpSet (DP_MISC + 0x60, V);
  }

  DpSnap (0);
  mDpUp = TRUE;
  AsciiStrCpyS (mDpWhy, sizeof (mDpWhy), "running");
  Log (C_GREEN, "  S3 DPMAIF running: buffers taken over %u+%u", mDpReg[0][9] & 0xFFFF, DP_BUF_N);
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
  UINT64       Rn;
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
    // 照 kernel 的格式備著（參數個數不是 1 時 0x4012 回 {-2}{-2}、0x4017 回 {0}{0}）：
    //   0x4012 TRNG → {0}{亂數}。這裡只有計時器可用，亂數品質差，只供 UEFI 測試；Windows 驅動要換成系統亂數
    //   0x4017 AFC 校正時暫停 UFS 讀寫 → {0}{結果}。這裡沒有做暫停，照實回 -1（真機 kernel 沒有動作時也是 -1）
    if (Np != 1) {
      R5 = (Op == 0x4012) ? -2 : 0;
      V  = (UINT32)R5;
    } else if (Op == 0x4012) {
      R5 = 0;
      Rn = GetPerformanceCounter () ^ ((UINT64)mRxPkts << 32) ^ mRnd;
      Rn = MultU64x64 (Rn ^ RShiftU64 (Rn, 30), 0xBF58476D1CE4E5B9ULL);
      Rn = MultU64x64 (Rn ^ RShiftU64 (Rn, 27), 0x94D049BB133111EBULL);
      Rn = Rn ^ RShiftU64 (Rn, 31);
      mRnd = Rn;
      V    = (UINT32)Rn;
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
    Log (C_YELLOW, "  RPC %a -> ret %d", (Op == 0x4012) ? "TRNG (timer based, test only)" : "UFS IO hold (not held)", R5);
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
// ---------- M3：數據機檔案服務 FS（逐 op 對照 /vendor/bin/ccci_mdinit 內的 ccci_fsd v2.3；資料唯讀＋RAM 覆蓋） ----------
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

STATIC CONST FS_DRV  mFsDrv[] = {
  { 'Z', 0, "nvdata_md"         }, { 'X', 0, "protect_f_md"     }, { 'Y', 0, "protect_s_md"      },
  { 'W', 1, "vendor_firmware"   }, { 'V', 0, "nvdata_md_cmn"    }, { 'U', 0, "data_vendor_mdlpm" },
  { 'T', 0, "vendor_etc_mdota"  }, { 'S', 1, "nvcfg"            }, { 'R', 0, "vendor_etc_md"     },
  { 'Q', 0, "data_vendor_de_md" }, { 'O', 1, "md_sec"           },
};

STATIC EFI_FILE_PROTOCOL  *mFsRoot    = NULL;     // FAT 卷根目錄（有 \klimt\md\fs 的那個；只用唯讀模式開檔）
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
// ======================================================================
// 數據機階段自己的記憶體區。檔案服務要載入約 350 個檔案（11 MB），逐一配置再歸還會在低位記憶體留下碎片
//  （對照表 76 項變 144 項），後面 Wi-Fi 的保留區與 OS 載入器都被擠到別的位置。改成要一整塊、自己切、用完整塊歸還。
// ======================================================================
#define ARENA_SIZE    0x04000000ULL                // 64 MB
#define ARENA_MAGIC   0x4E455241U                  // "AREN"

typedef struct {
  UINT32  Magic;
  UINT32  Free;
  UINT64  Size;                                    // 含這個表頭，16 對齊
} ARENA_BLK;

STATIC BOOLEAN  mArenaOn   = FALSE;
STATIC UINT64   mArenaBase = 0;
STATIC UINT64   mArenaTop  = 0;                    // 用過的最高位址（收尾只清到這裡）
STATIC UINT32   mArenaFail = 0;

STATIC
VOID
ArenaSetup (
  VOID
  )
{
  ARENA_BLK  *H;

  H          = (ARENA_BLK *)(UINTN)mArenaBase;
  H->Magic   = ARENA_MAGIC;
  H->Free    = 1;
  H->Size    = ARENA_SIZE;
  mArenaTop  = mArenaBase + sizeof (ARENA_BLK);
  mArenaFail = 0;
  mArenaOn   = TRUE;
}

/** 準備記憶體區：向 UEFI 要一整塊固定位址的記憶體（候選位址依序試）。都要不到就退回逐一配置。 **/
STATIC
VOID
ArenaInit (
  VOID
  )
{
  STATIC CONST UINT64   Cand[] = { 0xA0000000ULL, 0x98000000ULL, 0xC2000000ULL, 0xDC000000ULL, 0x280000000ULL };
  EFI_PHYSICAL_ADDRESS  Pa;
  EFI_STATUS            St;
  UINT32                i;

  mArenaOn = FALSE;
  St = EFI_NOT_FOUND;
  for (i = 0; i < ARRAY_SIZE (Cand); i++) {
    Pa = Cand[i];
    St = gBS->AllocatePages (AllocateAddress, EfiBootServicesData, EFI_SIZE_TO_PAGES (ARENA_SIZE), &Pa);
    if (!EFI_ERROR (St)) {
      mArenaBase = Pa;
      ArenaSetup ();
      Log (C_GREEN, "MD arena: %lx+%lx taken as one block, given back as one block (candidate %u)", mArenaBase, ARENA_SIZE, i);
      return;
    }
  }

  Log (C_RED, "MD arena: no block free (%r) -> UEFI allocator file by file", St);
}

STATIC
VOID *
MdAlloc (
  IN UINTN  Size
  )
{
  ARENA_BLK  *H;
  ARENA_BLK  *N;
  UINT64     A;
  UINT64     Need;

  if (!mArenaOn) {
    return AllocatePool (Size);
  }

  if (Size > ARENA_SIZE / 2) {
    mArenaFail++;
    return NULL;
  }

  Need = ((UINT64)Size + sizeof (ARENA_BLK) + 15) & ~15ULL;
  for (A = mArenaBase; A < mArenaBase + ARENA_SIZE; A += H->Size) {
    H = (ARENA_BLK *)(UINTN)A;
    if ((H->Magic != ARENA_MAGIC) || (H->Size < sizeof (ARENA_BLK)) || (H->Size > mArenaBase + ARENA_SIZE - A)) {
      break;                                       // 表頭壞了：不再配置
    }

    if (H->Free == 0) {
      continue;
    }

    // 跟後面空的接起來
    while (A + H->Size < mArenaBase + ARENA_SIZE) {
      N = (ARENA_BLK *)(UINTN)(A + H->Size);
      if ((N->Magic != ARENA_MAGIC) || (N->Free == 0)) {
        break;
      }

      H->Size += N->Size;
    }

    if (H->Size < Need) {
      continue;
    }

    if (H->Size - Need >= 64) {
      N        = (ARENA_BLK *)(UINTN)(A + Need);
      N->Magic = ARENA_MAGIC;
      N->Free  = 1;
      N->Size  = H->Size - Need;
      H->Size  = Need;
    }

    H->Free   = 0;
    mArenaTop = MAX (mArenaTop, MIN (A + H->Size + sizeof (ARENA_BLK), mArenaBase + ARENA_SIZE));
    return (VOID *)(H + 1);
  }

  mArenaFail++;
  return NULL;
}

STATIC
VOID *
MdZalloc (
  IN UINTN  Size
  )
{
  VOID  *P;

  P = MdAlloc (Size);
  if (P != NULL) {
    ZeroMem (P, Size);
  }

  return P;
}

STATIC
VOID
MdFree (
  IN VOID  *P
  )
{
  ARENA_BLK  *H;

  if (((UINT64)(UINTN)P < mArenaBase) || ((UINT64)(UINTN)P >= mArenaBase + ARENA_SIZE) || (mArenaTop == 0)) {
    FreePool (P);
    return;
  }

  H = (ARENA_BLK *)P - 1;
  if ((H->Magic == ARENA_MAGIC) && (H->Free == 0)) {
    H->Free = 1;
  }
}

/** 收尾：用過的部分清成 0 並寫回 DRAM（裡面是 NVRAM 內容）；對應留著，HighMem 之後會照自己的方式加入。 **/
STATIC
VOID
ArenaDone (
  VOID
  )
{
  if (!mArenaOn) {
    return;
  }

  ZeroMem ((VOID *)(UINTN)mArenaBase, (UINTN)(mArenaTop - mArenaBase));
  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)mArenaBase, (UINTN)(mArenaTop - mArenaBase));
  Log ((mArenaFail == 0) ? C_WHITE : C_YELLOW, "  MD arena: %lu KB used at most, wiped; %u requests refused",
       RShiftU64 (mArenaTop - mArenaBase, 10), mArenaFail);
  mArenaOn  = FALSE;
  mArenaTop = 0;
  gBS->FreePages (mArenaBase, EFI_SIZE_TO_PAGES (ARENA_SIZE));
}

/** 在目前已掛載的檔案系統裡找 \klimt\md\fs，找到就設 mFsRoot。回傳檔案系統總數。 **/
STATIC
UINT32
FsLocate (
  VOID
  )
{
  EFI_HANDLE                       *H;
  UINTN                            N;
  UINTN                            i;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *D;

  H = NULL;
  N = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H))) {
    return 0;
  }

  for (i = 0; (i < N) && (mFsRoot == NULL); i++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)) ||
        EFI_ERROR (Sfs->OpenVolume (Sfs, &Root)))
    {
      continue;
    }

    if (!EFI_ERROR (Root->Open (Root, &D, L"\\klimt\\md\\fs", EFI_FILE_MODE_READ, 0))) {
      D->Close (D);
      mFsRoot = Root;
      Log (C_GREEN, "MD FS data: \\klimt\\md\\fs on volume %u of %u (read-only, writes stay in RAM)", (UINT32)i + 1, (UINT32)N);
    } else {
      Root->Close (Root);
    }
  }

  FreePool (H);
  return (UINT32)N;
}

/** 初始化：配置緩衝、找 FAT 卷上的 \klimt\md\fs。 **/
STATIC
VOID
FsInit (
  VOID
  )
{
  UINTN              i;
  UINTN              L;
  UINT32             N;
  EFI_FILE_PROTOCOL  *D;
  CHAR16             W[64];
  CHAR8              Have[32];
  CHAR8              Miss[32];
  UINTN              a;
  UINTN              b;

  mFc    = MdZalloc (sizeof (FS_CACHE) * FS_CACHE_MAX);
  mFh    = MdZalloc (sizeof (FS_HND) * (FS_HANDLES + 1));
  mFsRsp = MdZalloc (FS_BUF_MAX + 64);
  for (i = 0; i < FS_SLOTS; i++) {
    mFsSlot[i] = MdZalloc (FS_BUF_MAX + 16);
    if (mFsSlot[i] == NULL) {
      mFsRsp = NULL;
    }
  }

  if ((mFc == NULL) || (mFh == NULL) || (mFsRsp == NULL)) {
    mFsRsp = NULL;                         // FsRx 看到 NULL 就不服務
    Log (C_RED, "MD FS init: out of memory");
    return;
  }

  // BDS 在 ReadyToBoot 之前已經 ConnectAll；不再自己把所有區塊裝置重新 connect
  N = FsLocate ();
  if (mFsRoot == NULL) {
    Log (C_RED, "MD FS data: \\klimt\\md\\fs NOT FOUND on %u volumes -> run klimt_mdfs_esp first", N);
    return;
  }

  // 哪些磁碟代號有副本（Z X Y V U T 應該都在）
  a = 0;
  b = 0;
  for (i = 0; i < ARRAY_SIZE (mFsDrv); i++) {
    UnicodeSPrint (W, sizeof (W), L"\\klimt\\md\\fs\\%a", mFsDrv[i].Dir);
    if (!EFI_ERROR (mFsRoot->Open (mFsRoot, &D, W, EFI_FILE_MODE_READ, 0))) {
      D->Close (D);
      Have[a++] = ' ';
      Have[a++] = mFsDrv[i].Drv;
    } else {
      Miss[b++] = ' ';
      Miss[b++] = mFsDrv[i].Drv;
    }
  }

  Have[a] = 0;
  Miss[b] = 0;
  L       = a / 2;
  Log ((L >= 6) ? C_GREEN : C_YELLOW, "MD FS drives: present%a / no copy%a", Have, Miss);
}

/** ASCII 路徑 → CHAR16。 **/
STATIC
VOID
FsWide (
  OUT CHAR16       *W,
  IN  CONST CHAR8  *A
  )
{
  UINTN  i;

  for (i = 0; (A[i] != 0) && (i < FS_PATH_MAX - 1); i++) {
    W[i] = (CHAR16)(UINT8)A[i];
  }

  W[i] = 0;
}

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

STATIC
INT32
FcNew (
  IN CONST CHAR8  *P
  )
{
  FS_CACHE  *C;

  if (mFcCnt >= FS_CACHE_MAX) {
    Log (C_RED, "  FS cache full (%u entries)", mFcCnt);
    return -1;
  }

  C = &mFc[mFcCnt];
  ZeroMem (C, sizeof (*C));
  AsciiStrCpyS (C->Path, FS_PATH_MAX, P);
  return (INT32)(mFcCnt++);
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

/** FAT 上以唯讀開 P 並取屬性。成功時 *F 為開啟的檔案。 **/
STATIC
BOOLEAN
FsDiskOpen (
  IN  CONST CHAR8        *P,
  OUT EFI_FILE_PROTOCOL  **F,
  OUT BOOLEAN            *IsDir,
  OUT UINT64             *Size
  )
{
  CHAR16  W[FS_PATH_MAX];
  UINT64  Info[(SIZE_OF_EFI_FILE_INFO + 256 + 7) / 8];    // 8 對齊
  UINTN   Sz;

  if ((mFsRoot == NULL) || FcHidden (P)) {
    return FALSE;
  }

  FsWide (W, P);
  if (EFI_ERROR (mFsRoot->Open (mFsRoot, F, W, EFI_FILE_MODE_READ, 0))) {
    return FALSE;
  }

  Sz = sizeof (Info);
  if (EFI_ERROR ((*F)->GetInfo (*F, &gEfiFileInfoGuid, &Sz, Info))) {
    (*F)->Close (*F);
    return FALSE;
  }

  *IsDir = (((EFI_FILE_INFO *)Info)->Attribute & EFI_FILE_DIRECTORY) != 0;
  *Size  = ((EFI_FILE_INFO *)Info)->FileSize;
  return TRUE;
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
STATIC
BOOLEAN
FsStat (
  IN  CONST CHAR8  *P,
  OUT BOOLEAN      *IsDir,
  OUT UINT32       *Size,
  OUT UINT32       *Mtime OPTIONAL
  )
{
  INT32              x;
  EFI_FILE_PROTOCOL  *F;
  UINT64             Sz;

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

  if (FsDiskOpen (P, &F, IsDir, &Sz)) {
    F->Close (F);
    *Size = *IsDir ? FS_CLUSTER : (UINT32)Sz;
    return TRUE;
  }

  if (FsVirtRoot (P)) {
    *IsDir = TRUE;
    *Size  = FS_CLUSTER;
    return TRUE;
  }

  return FALSE;
}

/** 找（必要時從 FAT 讀進整個檔案）。回快取索引；不存在（或已刪除）回 -1；讀不進來回 -2。 **/
STATIC
INT32
FcGet (
  IN CONST CHAR8  *P
  )
{
  INT32              x;
  EFI_FILE_PROTOCOL  *F;
  BOOLEAN            IsDir;
  UINT64             Sz;
  UINTN              Rd;
  UINT8              *Buf;
  EFI_STATUS         St;

  x = FcFind (P);
  if (x >= 0) {
    return mFc[x].Deleted ? -1 : x;
  }

  if (!FsDiskOpen (P, &F, &IsDir, &Sz)) {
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
  if (!IsDir && (Sz > 0)) {
    if (Sz > SIZE_16MB) {
      F->Close (F);
      Log (C_RED, "  FS %a too big (%lx)", FsShort (P), Sz);
      return -2;
    }

    Buf = MdAlloc ((UINTN)Sz);
    Rd  = (UINTN)Sz;
    St  = (Buf == NULL) ? EFI_OUT_OF_RESOURCES : EFI_SUCCESS;
    if (!EFI_ERROR (St) && mArenaOn && (mIoBuf != NULL)) {
      UINT64  Done;                            // 磁碟驅動只碰 UEFI 自己的緩衝，再抄進記憶體區

      for (Done = 0; Done < Sz; Done += Rd) {
        Rd = (UINTN)MIN (Sz - Done, (UINT64)DRDI_IOBUF_SIZE);
        St = F->Read (F, &Rd, mIoBuf);
        if (EFI_ERROR (St) || (Rd == 0) || (Rd > DRDI_IOBUF_SIZE)) {
          break;
        }

        CopyMem (Buf + Done, mIoBuf, Rd);
      }

      Rd = (UINTN)Done;
    } else if (!EFI_ERROR (St)) {
      St = F->Read (F, &Rd, Buf);
    }

    if (EFI_ERROR (St) || (Rd != (UINTN)Sz)) {
      if (Buf != NULL) {
        MdFree (Buf);
      }

      F->Close (F);
      Log (C_RED, "  FS read %a from FAT failed: %r (%lx of %lx)", FsShort (P), St, (UINT64)Rd, Sz);
      return -2;
    }
  }

  F->Close (F);
  x = FcNew (P);
  if (x < 0) {
    if (Buf != NULL) {
      MdFree (Buf);
    }

    return -2;
  }

  mFc[x].OnDisk = 1;
  mFc[x].IsDir  = IsDir ? 1 : 0;
  if (Buf != NULL) {
    mFc[x].Data = Buf;
    mFc[x].Size = (UINT32)Sz;
    mFc[x].Cap  = (UINT32)Sz;
  }

  return x;
}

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
  if (mArenaOn && (NewCap < SIZE_16MB)) {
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

/** 列出資料夾 Dir 的內容（FAT 上的＋RAM 新建的，排除已刪除）到 Ents。回筆數或錯誤碼。 **/
STATIC
INT32
FsList (
  IN  CONST CHAR8  *Dir,
  OUT FS_ENT       **Ents
  )
{
  FS_ENT             *E;
  UINT32             n;
  EFI_FILE_PROTOCOL  *D;
  BOOLEAN            IsDir;
  UINT32             Sz32;
  UINT64             Sz64;
  UINT64             Buf[(SIZE_OF_EFI_FILE_INFO + 512 + 7) / 8];
  EFI_FILE_INFO      *Fi;
  UINTN              Sz;
  UINTN              k;
  CHAR8              Full[FS_PATH_MAX];
  INT32              x;
  UINT32             i;
  UINTN              Dl;
  CONST CHAR8        *Nm;
  BOOLEAN            Dup;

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

  n = 0;
  x = FcFind (Dir);
  if (((x < 0) || !mFc[x].Opaque) && FsDiskOpen (Dir, &D, &IsDir, &Sz64)) {
    while (IsDir && (n < FS_LIST_MAX)) {
      Sz = sizeof (Buf);
      if (EFI_ERROR (D->Read (D, &Sz, Buf)) || (Sz == 0)) {
        break;
      }

      Fi = (EFI_FILE_INFO *)Buf;
      if ((StrCmp (Fi->FileName, L".") == 0) || (StrCmp (Fi->FileName, L"..") == 0)) {
        continue;
      }

      for (k = 0; (Fi->FileName[k] != 0) && (k < FS_NAME_MAX - 1); k++) {
        E[n].Name[k] = (Fi->FileName[k] < 0x80) ? (CHAR8)Fi->FileName[k] : '?';
      }

      E[n].Name[k] = 0;
      E[n].Attr    = ((Fi->Attribute & EFI_FILE_DIRECTORY) != 0) ? FS_ATTR_DIR : 0;
      E[n].Size    = ((Fi->Attribute & EFI_FILE_DIRECTORY) != 0) ? FS_CLUSTER : (UINT32)Fi->FileSize;
      AsciiSPrint (Full, FS_PATH_MAX, "%a\\%a", Dir, E[n].Name);
      x = FcFind (Full);
      if (x >= 0) {
        if (mFc[x].Deleted) {
          continue;
        }

        E[n].Attr = mFc[x].IsDir ? FS_ATTR_DIR : 0;
        E[n].Size = mFc[x].IsDir ? FS_CLUSTER : mFc[x].Size;
      }

      n++;
    }

    D->Close (D);
  }

  // RAM 裡有、上面沒列到的項目
  Dl = AsciiStrLen (Dir);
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
      Dup = (AsciiStriCmp (E[k].Name, Nm) == 0);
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

/**
  放行數據機之前的檢查：有副本、清點檔案數、第一個會被問到的檔案在。
  回 FALSE＝不要放行——沒有 NVRAM 副本時數據機會當成第一次開機，測試沒有意義。
**/
STATIC
BOOLEAN
FsCheck (
  VOID
  )
{
  CHAR8    P[FS_PATH_MAX];
  UINT32   i;
  UINT32   V;
  INT32    Cnt[3];
  BOOLEAN  IsDir;
  UINT32   Sz;

  if ((mFsRsp == NULL) || (mFsRoot == NULL)) {
    return FALSE;                          // 原因 FsInit 已經印了
  }

  for (i = 0; i < ARRAY_SIZE (Cnt); i++) { // mFsDrv 前三個＝Z X Y
    AsciiSPrint (P, sizeof (P), "\\klimt\\md\\fs\\%a", mFsDrv[i].Dir);
    V      = 0;
    Cnt[i] = FsWalk (P, 0x14, &V, 0);
  }

  Log (C_WHITE, "MD FS files: Z %d X %d Y %d", Cnt[0], Cnt[1], Cnt[2]);
  if (!FsStat ("\\klimt\\md\\fs\\nvdata_md\\NVRAM\\NVD_IMEI\\NV01_000", &IsDir, &Sz, NULL) || IsDir || (Sz == 0)) {
    Log (C_RED, "MD FS check: first file the modem asks for is missing -> copy incomplete");
    return FALSE;
  }

  return TRUE;
}
// ---------- AT 通道 ----------
// 真機是 gsm0710muxd 開 /dev/ttyC0（port_cfg.c：CCCI_UART2，rx 10／tx 12，佇列 5）。數據機準備好會先送 "+EIND: 128"。
// 能送的：不含 '=' 的查詢（會回識別碼的除外），以及 mAtAllowSet 裡一字不差的兩個設定。送出前 AtSafe 再檢查一次。
#define CH_AT_RX            10
#define CH_MP_RX            216               // CCCI_MIPC1_CHANNEL_RX（ttyCMIPC1）
#define AT_Q                5

STATIC BOOLEAN  mAtEind    = FALSE;           // 收到 +EIND: 128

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
    if (Ch == CH_FS_RX) {             // 檔案服務（自己記 log）
      mFsPkts++;
      FsRx (Ccism, Q, mPkt, N, Tms);
      continue;
    }

    if (Ch == CH_RPC_RX) {            // RpcServe 自己記一行
      RpcServe (Ccism, Q, mPkt, N);
      continue;
    }

    if ((Ch == CH_AT_RX) && (Q == AT_Q)) {   // AT 回應（內容先蓋掉長數字才印）
      AtRx (mPkt + 16, N - 16, Tms);
      continue;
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
// ---------- CCB 控制區 ----------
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

/** 照 libccci_util ccci_ccb_init_users() 寫 CCB 控制區；回 FALSE＝不要放行 MD。 **/
STATIC
BOOLEAN
CcbInit (
  VOID
  )
{
  SMEM_REG  Dat;
  UINT32    i;
  UINT32    w;
  UINT32    Bad;
  UINT32    Sum;
  UINT32    Tot;

  FindSmem (ID_CCB_CTRL, &mCcbCtl);
  FindSmem (ID_CCB_DHL, &Dat);
  if (!mCcbCtl.Found || mCcbCtl.IsC || (mCcbCtl.Size < CCB_NUM * CCB_ENTRY_SIZE) || !InSmem (&mCcbCtl) || !Dat.Found) {
    Log (C_RED, "  S3b CCB ctrl region unusable: %lx+%x", mCcbCtl.ApPhy, mCcbCtl.Size);
    return FALSE;
  }

  // 各使用者的總長對齊 4 KB 後相加（kernel collect_ccb_info）
  Tot = 0;
  Sum = 0;
  for (i = 0; i < CCB_NUM; i++) {
    Sum += mCcbCfg[i].DlSize + mCcbCfg[i].UlSize;
    if ((i + 1 == CCB_NUM) || (mCcbCfg[i + 1].User != mCcbCfg[i].User)) {
      Tot += (Sum + 0xFFF) & ~0xFFFU;
      Sum  = 0;
    }
  }

  // runtime data 的 feature 15（CCB_SHARE_MEMORY）：控制區 MD 位址、大小、資料區 MD 位址、總長
  if ((mRtReplay[0x118 / 4] != 0x0000020F) ||
      (mRtReplay[0x120 / 4] != 0x40000000 + mCcbCtl.MdOffset) || (mRtReplay[0x124 / 4] != mCcbCtl.Size) ||
      (mRtReplay[0x128 / 4] != 0x40000000 + Dat.MdOffset) || (mRtReplay[0x12C / 4] != Tot) || (Dat.Size < Tot))
  {
    Log (C_RED, "  S3b CCB layout differs from runtime data: ctrl %x+%x data %x+%x need %x", mCcbCtl.MdOffset, mCcbCtl.Size, Dat.MdOffset, Dat.Size, Tot);
    return FALSE;
  }

  Log (C_WHITE, "> S3b CCB control %lx+%x (%u buffers, data %x B)", mCcbCtl.ApPhy, mCcbCtl.Size, CCB_NUM, Tot);
  for (i = 0; i < CCB_NUM; i++) {
    for (w = 0; w < 16; w++) {
      MmioWrite32 ((UINTN)mCcbCtl.ApPhy + i * CCB_ENTRY_SIZE + w * 4, CcbWord (i, w));
    }
  }

  Barrier ();
  Bad = 0;
  for (i = 0; i < CCB_NUM; i++) {
    for (w = 0; w < 16; w++) {
      if (MmioRead32 ((UINTN)mCcbCtl.ApPhy + i * CCB_ENTRY_SIZE + w * 4) != CcbWord (i, w)) {
        Bad++;
      }
    }
  }

  Log ((Bad == 0) ? C_GREEN : C_RED, "  S3b CCB control written, read-back wrong words %u", Bad);
  mCcbOk = (BOOLEAN)(Bad == 0);
  return mCcbOk;
}

/**
  kernel md_cd_power_off（gen 6299／mt6991）：vmodem 降到 vsram 電壓 → EMI 匯流排保護 → MTCMOS 關 → 4 ms → flight mode → 時脈關。
**/
STATIC
BOOLEAN
MdPowerOff (
  IN CONST CHAR8  *Why
  )
{
  UINT32  Ck;
  UINT32  P0;
  UINT32  P1;

  Log (C_WHITE, "> MD power off (%a)", Why);
  // OFF-a md1_dpsw_pmic_setting_off：vmodem 設成 vsram 的電壓（vsram 400 mV＋6.25×sel → buck sel＝64＋sel）
  if (mPmicOk && (mVsramSel >= 0x20) && (mVsramSel <= 0x50)) {
    Log (C_WHITE, "> S4 OFF vmodem -> vsram level VB6 %02x -> %02x", mVb6Sel, (UINT8)(64 + mVsramSel));
    Log (C_WHITE, "  S4 OFF vmodem %r", SpmiWriteVosel (R6363_VB6_VOSEL, (UINT8)(64 + mVsramSel)));
  } else {
    Log (C_YELLOW, "  S4 OFF vmodem step skipped (gate %u vsram sel %02x)", mPmicOk, mVsramSel);
  }

  CcciSmc (CCCI_SEC_EMI_BUS_SET, 0, "S4 OFF MD_EMI_BUS_SET");
  if (!MdMtcmosOff ()) {
    Log (C_RED, "  S4 MTCMOS OFF failed -> bus clear, vmodem back, stop");
    CcciSmc (CCCI_SEC_EMI_BUS_CLR, 0, "S4 recover MD_EMI_BUS_CLEAR");
    if (mPmicOk) {
      Log (C_WHITE, "  S4 recover vmodem %r", SpmiWriteVosel (R6363_VB6_VOSEL, VOSEL_VMODEM));
    }

    return FALSE;
  }

  MicroSecondDelay (4000);                                  // gen99：MTCMOS off 後等 4 ms
  CcciSmc (CCCI_SEC_FLIGHT_MODE, 1, "S4 OFF FLIGHT_MODE_SET on");
  Log (C_WHITE, "> S4 OFF cksys clk_mode |= 0x300");
  Ck = MmioRead32 (CKSYS_CLK_MODE);
  MmioWrite32 (CKSYS_CLK_MODE, Ck | BIT8 | BIT9);
  Log (C_WHITE, "  S4 OFF clk_mode %08x -> %08x", Ck, MmioRead32 (CKSYS_CLK_MODE));
  BootStatus (&P0, &P1);
  Log (C_WHITE, "  S4 OFF done: boot %08x %x", P0, P1);
  return TRUE;
}
#define MD_ST_N  9
STATIC UINT32             mMdSt0[MD_ST_N];

/** 數據機共用狀態的快照（全部唯讀）。 **/
STATIC
VOID
MdStateRead (
  OUT UINT32  *V
  )
{
  V[0] = MmioRead32 (SPM_MD1_PWR_CON);
  V[1] = MmioRead32 (SPM_MD1_EXTB_ISO);
  V[2] = MmioRead32 (CKSYS_CLK_MODE);
  V[3] = MmioRead32 (BP0_EN);
  V[4] = MmioRead32 (BP0_STA);
  V[5] = MmioRead32 (BP1_EN);
  V[6] = MmioRead32 (BP1_STA);
  V[7] = Rd6363 (R6363_VB5_VOSEL);
  V[8] = Rd6363 (R6363_VB6_VOSEL);
}

STATIC
BOOLEAN
MdPowerOn (
  VOID
  )
{
  UINT32  Ck;

  if (mPmicOk) {
    Log (C_WHITE, "> S4 ON vdigrf VB5 -> %02x", VOSEL_VDIGRF);
    Log (C_WHITE, "  S4 ON vdigrf %r", SpmiWriteVosel (R6363_VB5_VOSEL, VOSEL_VDIGRF));
  }

  Log (C_WHITE, "> S4 ON cksys clk_mode &= ~0x300");
  Ck = MmioRead32 (CKSYS_CLK_MODE);
  MmioWrite32 (CKSYS_CLK_MODE, Ck & ~(UINT32)(BIT8 | BIT9));
  Log (C_WHITE, "  S4 ON clk_mode %08x -> %08x", Ck, MmioRead32 (CKSYS_CLK_MODE));
  CcciSmc (CCCI_SEC_FLIGHT_MODE, 0, "S4 ON FLIGHT_MODE_SET off");
  if (!MdMtcmosOn ()) {
    Log (C_RED, "  S4 MTCMOS ON failed -> vmodem back, stop (MD not released)");
    if (mPmicOk) {
      Log (C_WHITE, "  S4 recover vmodem %r", SpmiWriteVosel (R6363_VB6_VOSEL, VOSEL_VMODEM));
    }

    return FALSE;
  }

  CcciSmc (CCCI_SEC_EMI_BUS_CLR, 0, "S4 ON MD_EMI_BUS_CLEAR");
  Log (C_WHITE, "> S4 read MD DPSW %lx", (UINT64)(MD_DPSW_BASE + 0xA00));
  Log (C_WHITE, "  S4 DPSW_CTRL_INTF_RW %08x", MmioRead32 (MD_DPSW_BASE + 0xA00));
  if (mPmicOk) {
    Log (C_WHITE, "> S4d DPSW writes (A00 300C A20 302C A04)");
    MmioWrite32 (MD_DPSW_BASE + 0xA00, 0x0);
    MmioWrite32 (MD_DPSW_BASE + 0x300C, 0x1);
    MmioWrite32 (MD_DPSW_BASE + 0x300C, 0x0);
    MmioWrite32 (MD_DPSW_BASE + 0xA20, 0x0);
    MmioWrite32 (MD_DPSW_BASE + 0x302C, 0x341);
    MmioWrite32 (MD_DPSW_BASE + 0xA04, 0x1);
    Log (C_WHITE, "> S4d VBUCK6 (vmodem) VOSEL -> %02x", VOSEL_VMODEM);
    Log (C_WHITE, "  S4d %r", SpmiWriteVosel (R6363_VB6_VOSEL, VOSEL_VMODEM));
    MicroSecondDelay (100);
    Log (C_WHITE, "  S4d DPSW A00 %08x", MmioRead32 (MD_DPSW_BASE + 0xA00));
  }

  return TRUE;
}
#define KMH_MAGIC      0x31484D4BU         // "KMH1"
#define KMH_VERSION    3U
#define KMH_SIZE       0x05000000U         // 80 MB
#define KMH_HDR        0x00010000U         // 第一個 64 KB 只放表頭
#define KMH_READY      0x30594452U         // "RDY0"：數據機已經在 UEFI 裡就緒（HS2）、射頻關著；服務狀態在 StOff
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

STATIC UINT64  mHoBase = 0;
STATIC UINT8   *mHoFs  = NULL;                 // 檔案包開頭
STATIC UINT32  mHoCap  = 0;
STATIC UINT32  mHoUsed = 0;                    // 檔案內容寫到哪（從包的開頭算）
STATIC UINT32  mHoN    = 0;
STATIC UINT32  mHoErr  = 0;

/** 把資料夾 Dir（ASCII，\klimt\md\fs…）底下全部放進包裡。只讀 ESP。 **/
STATIC
VOID
HoWalk (
  IN CONST CHAR8  *Dir,
  IN UINT32       Depth
  )
{
  EFI_FILE_PROTOCOL  *D;
  EFI_FILE_PROTOCOL  *F;
  CHAR16             *W;
  UINT64             *Buf;
  EFI_FILE_INFO      *Fi;
  KMF_ENT            *E;
  UINTN              Sz;
  UINTN              Got;
  UINTN              k;
  UINT32             Done;
  UINT32             First;
  UINT32             i;
  UINT32             End;

  if (Depth > 8) {
    mHoErr++;
    return;
  }

  W   = MdZalloc (sizeof (CHAR16) * FS_PATH_MAX + 1024);
  if (W == NULL) {
    mHoErr++;
    return;
  }

  Buf = (UINT64 *)(W + FS_PATH_MAX);
  FsWide (W, Dir);
  if (EFI_ERROR (mFsRoot->Open (mFsRoot, &D, W, EFI_FILE_MODE_READ, 0))) {
    mHoErr++;
    MdFree (W);
    return;
  }

  First = mHoN;
  for ( ; ; ) {
    Sz = 1024;
    if (EFI_ERROR (D->Read (D, &Sz, Buf))) {
      mHoErr++;
      break;
    }

    if (Sz == 0) {
      break;
    }

    Fi = (EFI_FILE_INFO *)Buf;
    if ((StrCmp (Fi->FileName, L".") == 0) || (StrCmp (Fi->FileName, L"..") == 0)) {
      continue;
    }

    if ((mHoN >= KMF_MAX) || (AsciiStrLen (Dir) + StrLen (Fi->FileName) + 2 > KMF_PATH) || (Fi->FileSize > SIZE_16MB)) {
      mHoErr++;
      continue;
    }

    E = (KMF_ENT *)(mHoFs + sizeof (KMF_HEAD)) + mHoN;
    ZeroMem (E, sizeof (*E));
    AsciiSPrint (E->Path, KMF_PATH, "%a\\%s", Dir, Fi->FileName);
    for (k = 0; Fi->FileName[k] != 0; k++) {
      if (Fi->FileName[k] > 0x7E) {
        mHoErr++;                              // 副本裡沒有這種名字；有就是檔案系統壞了
      }
    }

    E->IsDir = ((Fi->Attribute & EFI_FILE_DIRECTORY) != 0) ? 1 : 0;
    E->Size  = (E->IsDir != 0) ? 0 : (UINT32)Fi->FileSize;
    mHoN++;
  }

  D->Close (D);
  End = mHoN;
  for (i = First; i < End; i++) {
    E = (KMF_ENT *)(mHoFs + sizeof (KMF_HEAD)) + i;
    if (E->IsDir != 0) {
      HoWalk (E->Path, Depth + 1);
      continue;
    }

    E->Off = mHoUsed;
    if (E->Size > mHoCap - mHoUsed) {
      mHoErr++;
      E->Size = 0;
      continue;
    }

    FsWide (W, E->Path);
    if (EFI_ERROR (mFsRoot->Open (mFsRoot, &F, W, EFI_FILE_MODE_READ, 0))) {
      mHoErr++;
      E->Size = 0;
      continue;
    }

    for (Done = 0; Done < E->Size; Done += (UINT32)Got) {   // 磁碟驅動只碰 UEFI 自己的緩衝，再抄過去
      Got = MIN (E->Size - Done, DRDI_IOBUF_SIZE);
      if (EFI_ERROR (F->Read (F, &Got, mIoBuf)) || (Got == 0) || (Got > DRDI_IOBUF_SIZE)) {
        mHoErr++;
        break;
      }

      CopyMem (mHoFs + mHoUsed + Done, mIoBuf, Got);
    }

    F->Close (F);
    mHoUsed = (mHoUsed + E->Size + 7) & ~7U;
  }

  MdFree (W);
}

/** 做不成：還掉那塊記憶體，Windows 驅動會看到「沒有」而不動數據機。 **/
STATIC
VOID
HoGiveUp (
  IN CONST CHAR8  *Why
  )
{
  if (mHoBase != 0) {
    DpStop ();                                 // 沒啟動過就什麼都不做
    ZeroMem ((VOID *)(UINTN)mHoBase, KMH_SIZE);
    WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)mHoBase, KMH_SIZE);
    if (mDpGive == 0) {
      gBS->FreePages (mHoBase, EFI_SIZE_TO_PAGES (KMH_SIZE));
    }                                          // DPMAIF 拿過這塊的位址：留著不還，免得之後被別人用到
    mHoBase = 0;
  }

  Log (C_RED, "MD HANDOVER RESULT nothing left for Windows: %a", Why);
}

/**
  放行前的準備：清共享記憶體、建環、CCIF、DPMAIF。
**/
STATIC
BOOLEAN
HoPrepare (
  VOID
  )
{
  SMEM_REG  Ccism;
  SMEM_REG  Exp;
  SMEM_REG  Mdss;
  SMEM_REG  Mdcc;
  SMEM_REG  R;
  UINT32    Need;
  UINT32    Used;
  UINT32    Cleared;
  UINT32    i;
  UINT32    t;

  FindSmem (ID_CCISM_MCU, &Ccism);
  FindSmem (ID_CCISM_MCU_EXP, &Exp);
  FindSmem (ID_MDSS_DBG, &Mdss);
  FindSmem (ID_MDCCCI_DBG, &Mdcc);
  Need = 0;
  Used = 0;
  for (i = 0; i < QUEUE_NUM; i++) {
    Need += RBF_CTL_LEN + mRxQ98[i] + mTxQ98[i];
    Used += RBF_CTL_LEN + 2 * mExpQ95[i];
  }

  if (!Ccism.Found || !Exp.Found || !Mdss.Found || !Mdcc.Found || (Ccism.Size < Need) || (Exp.Size < Used) ||
      !InSmem (&Ccism) || !InSmem (&Exp) || !InSmem (&Mdss) || !InSmem (&Mdcc) || (Mdss.Size < 32) || (Mdcc.Size < 32) ||
      !MapWc (mSmemNc, mSmemNcSz))
  {
    return FALSE;
  }

  CcciSmc (CCCI_SEC_CCIF_CLK_REQ, 0, "S1 CCIF_CLK_REQUEST");
  Cleared = 0;
  for (t = 0; t < ARRAY_SIZE (mClearIds); t++) {
    FindSmem (mClearIds[t], &R);
    if (!R.Found || (R.Size == 0)) {
      continue;
    }

    if (!InSmem (&R) || (R.Flags & BIT3)) {
      Log (C_YELLOW, "  S2 id %d %lx+%x not cleared (range/flags %x)", mClearIds[t], R.ApPhy, R.Size, R.Flags);
      continue;
    }

    if (R.IsC && !MapWc (R.ApPhy, R.Size)) {
      return FALSE;                            // 沒清的話數據機會讀到亂的內容
    }

    Zero32 (R.ApPhy, R.Size);
    Cleared += R.Size;
  }

  Barrier ();
  BoxKick ();
  Zero32 (Ccism.ApPhy, Ccism.Size);
  Used = BuildRings (Ccism.ApPhy, Ccism.Size, mRxQ98, mTxQ98);
  Zero32 (Exp.ApPhy, Exp.Size);
  Need = BuildRings (Exp.ApPhy, Exp.Size, mExpQ95, mExpQ95);
  Barrier ();
  Log (C_WHITE, "  S2 cleared %x bytes; S3 rings %x and %x", Cleared, Used, Need);
  if ((Used == 0) || (Need == 0) || !CcbInit ()) {
    return FALSE;
  }

  for (i = 0; i < CCIF_SRAM_SIZE; i += 4) {
    MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + i, 0);
  }

  MmioWrite32 (CCIF_RST_SET, BIT0);
  MmioWrite32 (CCIF_RST_CLR, BIT0);
  for (i = 0; i < CCIF_SRAM_SIZE; i += 4) {
    MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + i, 0);
    MmioWrite32 (CCIF_MD_BASE + CCIF_SRAM_OFS + i, 0);
  }

  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + CCIF_SRAM_SIZE - 12, 0x7274626E);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + CCIF_SRAM_SIZE - 8, 0x40000000 + Mdss.MdOffset);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + CCIF_SRAM_SIZE - 4, Mdss.Size);
  Barrier ();
  if (!DpStart ()) {
    Log (C_YELLOW, "  S3 DPMAIF not running: %a (going on without data)", mDpWhy);
  }

  return TRUE;
}

/** 第一個握手到了：讀進來、確認、核對、回答。 **/
STATIC
BOOLEAN
HoAnswer (
  IN UINT32  Ack
  )
{
  SMEM_REG  R;
  UINT32    Need;
  UINT32    Rch;
  UINT32    i;

  for (i = 0; i < 0xF0; i += 4) {
    *(UINT32 *)(mHs1 + i) = MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + i);
  }

  MmioWrite32 (CCIF_AP_BASE + CCIF_ACK, Ack & 0xFFFF);
  // b. 格式檢查
  if ((ReadUnaligned32 ((UINT32 *)(mHs1 + 12)) != MD_INIT_CHK_ID) ||
      (ReadUnaligned32 ((UINT32 *)(mHs1 + 16)) != MD_FEATURE_PATTERN) ||
      (ReadUnaligned32 ((UINT32 *)(mHs1 + 16 + 4 + 64)) != MD_FEATURE_PATTERN))
  {
    Log (C_RED, "  S6 HS1 format unexpected -> stop");
    return FALSE;
  }

  // c. 比對重放資料
  Need = RtCheck (mHs1 + 20);
  Log (Need ? C_RED : C_GREEN, "  S6 runtime replay check: %u mismatch", Need);
  FindSmem (ID_RUNTIME_DATA, &R);
  if ((Need != 0) || !R.Found || (R.Size < RT_AP_SIZE) || !InSmem (&R) || ((0x40000000 + R.MdOffset) != 0x4001E800)) {
    Log (C_RED, "  S6 stop: mismatch or runtime region %lx+%x md %x", R.ApPhy, R.Size, R.MdOffset);
    return FALSE;
  }

  // d. 寫 AP runtime data＋SRAM 回應，送 H2D_SRAM
  Log (C_WHITE, "> S6 write runtime data %lx + SRAM reply", R.ApPhy);
  Zero32 (R.ApPhy, RT_AP_SIZE);
  for (i = 0; i < RT_REPLAY_BYTES; i += 4) {
    MmioWrite32 ((UINTN)R.ApPhy + i, mRtReplay[i / 4]);
  }

  for (i = 0; i < 0x9C; i += 4) {
    MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x100 + i, 0);
  }

  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0xF0, 0);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0xF4, 16 + 0x9C);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0xF8, 1);              // CCCI_CONTROL_TX
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0xFC, MD_INIT_CHK_ID);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x100, AP_FEATURE_PATTERN);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x104, 0x00001000);    // feature_set[1]＝ver 1、mask 0
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x144, 2);             // MULTI_MD_MPU_SUPPORT
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x148, 0x4001E800);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x14C, 0x800);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x150, 0x4001F000);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x154, 0x800);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x158, 0x40000000);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x15C, 0x138000);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x160, 0x42000000);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x164, 0x2160000);
  MmioWrite32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 0x198, AP_FEATURE_PATTERN);
  Barrier ();
  Rch = MmioRead32 (CCIF_AP_BASE + CCIF_BUSY);
  if ((Rch & (1u << CH_SRAM)) != 0) {
    Log (C_RED, "  S6 CCIF busy %x on ch15 -> not sent", Rch);
    return FALSE;
  }

  MmioWrite32 (CCIF_AP_BASE + CCIF_BUSY, 1u << CH_SRAM);
  MmioWrite32 (CCIF_AP_BASE + CCIF_TCHNUM, CH_SRAM);
  Log (
    C_GREEN,
    "  S6 runtime data sent: busy %x start %x",
    MmioRead32 (CCIF_AP_BASE + CCIF_BUSY),
    MmioRead32 (CCIF_AP_BASE + CCIF_START)
    );
  return TRUE;
}
#define HO_QUIET_MS  700U                      // 安靜這麼久才交出去
#define HO_TAIL_MS   500U                      // 留給打包的時間

STATIC UINT32  mHoHs2  = 0;
STATIC UINT32  mHoPoll = 0;

STATIC VOID  MdExDecode (IN CONST SMEM_REG *Mdss);

/** 服務到就緒而且安靜。回 TRUE＝可以交出去（HS2 收到、沒有當掉）。 **/
STATIC
BOOLEAN
HoServe (
  VOID
  )
{
  SMEM_REG  Ccism;
  SMEM_REG  Mdss;
  UINT32    T0;
  UINT32    t;
  UINT32    Lim;
  UINT32    Rch;
  UINT32    Off;
  UINT32    i;
  UINT32    LastRx;
  UINT32    LastPkt;
  UINT32    PollAt;
  UINT32    Poll[4];

  FindSmem (ID_CCISM_MCU, &Ccism);
  FindSmem (ID_MDSS_DBG, &Mdss);
  T0      = BoxMs ();
  Lim     = (MD_STAGE_END_MS > T0 + HO_TAIL_MS) ? (MD_STAGE_END_MS - T0 - HO_TAIL_MS) : 0;
  LastPkt = 0;
  PollAt  = 0;
  Log (C_CYAN, "MD HANDOVER serving the modem until it is ready and quiet (%u ms at most)", Lim);
  for ( ; ; ) {
    t = BoxMs () - T0;
    if ((t >= Lim) || ((PollAt != 0) && mPollAck && mAtEind && (t >= LastPkt + HO_QUIET_MS))) {
      break;
    }

    BoxKick ();
    LastRx = mRxPkts;
    Rch    = MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM);
    if (Rch != 0) {
      MmioWrite32 (CCIF_AP_BASE + CCIF_ACK, Rch);
    }

    if ((Rch & BIT16) != 0) {
      mMdEx = TRUE;
      Log (C_RED, "  t+%4u *** MD EXCEPTION_INIT (rch %x) ***", t, Rch);
      MicroSecondDelay (300000);
      MdExDecode (&Mdss);
      break;
    }

    Off = 0;
    for (i = 0; i < QUEUE_NUM; i++) {
      RingServeQ (&Ccism, i, (UINTN)(Ccism.ApPhy + Off), t);
      Off += RBF_CTL_LEN + mRxQ98[i] + mTxQ98[i];
    }

    if (mHs2 && (mHoHs2 == 0)) {
      mHoHs2 = MAX (t, 1);
    }

    if (mRxPkts != LastRx) {
      LastPkt = t;
    }

    if (mHs2 && (PollAt == 0) && (((t > mHoHs2 + 800) && (t > LastPkt + 300)) || (t + 600 >= Lim))) {
      PollAt  = MAX (t, 1);
      Poll[0] = 0xFFFFFFFFU;
      Poll[1] = 0;
      Poll[2] = CH_STATUS_TX | BIT31;
      Poll[3] = 0;
      if (RingSend (&Ccism, 0, (UINT8 *)Poll, sizeof (Poll))) {
        mHoPoll = 1;
      }
    }

    if (mRxPkts == LastRx) {
      MicroSecondDelay (1000);
    }
  }

  Log ((mHs2 && !mMdEx) ? C_GREEN : C_RED, "MD S7 RESULT hs2 %u ex %u alive %u notice %u rx %u rpc %u fs %u/%u err %u amms %d t %u", mHs2, mMdEx, mPollAck, mAtEind,
       mRxPkts, mRpcAnswered, mFsOps, mFsPkts, mFsErrs, mAmmsState, t);
  Log (C_WHITE, "  hs2 at t+%u, last packet t+%u, tx-busy %u, files in RAM %u", mHoHs2, LastPkt, mTxBusy, mFcCnt);
  return (BOOLEAN)(mHs2 && !mMdEx);
}

/** 從 KMS_STATE 開頭放 N 個位元組，8 對齊。放不下回 0。 **/
STATIC
UINT32
HoPut (
  IN OUT KMS_STATE  *S,
  IN     UINT32     Cap,
  IN     CONST VOID *Src,
  IN     UINTN      N
  )
{
  UINT32  o;

  o = (S->Bytes + 7) & ~7U;
  if ((o > Cap) || (N > Cap - o)) {
    return 0;
  }

  CopyMem ((UINT8 *)S + o, Src, N);
  S->Bytes = o + (UINT32)N;
  return o;
}

/** 服務狀態整包寫進交接區。 **/
STATIC
BOOLEAN
HoState (
  IN OUT KMH_HEADER  *H
  )
{
  KMS_STATE  *S;
  FS_CACHE   *C;
  FS_HND     *F;
  UINT32     Cap;
  UINT32     i;
  UINT32     o;
  UINT32     z;

  STATIC_ASSERT (FS_SLOTS <= KMS_SLOTS, "slots");
  H->StOff = (H->FsOff + H->FsSize + 0xFFFF) & ~0xFFFFU;
  if (H->StOff + SIZE_1MB > KMH_SIZE) {
    return FALSE;
  }

  Cap = KMH_SIZE - H->StOff;
  S   = (KMS_STATE *)((UINT8 *)H + H->StOff);
  ZeroMem (S, sizeof (*S));
  S->Bytes    = sizeof (*S);
  S->CacheSz  = sizeof (FS_CACHE);
  S->CacheN   = mFcCnt;
  S->HndSz    = sizeof (FS_HND);
  S->HndN     = FS_HANDLES + 1;
  S->EntSz    = sizeof (FS_ENT);
  S->SlotN    = FS_SLOTS;
  S->SlotSz   = FS_BUF_MAX + 16;
  S->CacheOff = HoPut (S, Cap, mFc, mFcCnt * sizeof (FS_CACHE));
  S->HndOff   = HoPut (S, Cap, mFh, (FS_HANDLES + 1) * sizeof (FS_HND));
  if ((S->CacheOff == 0) || (S->HndOff == 0)) {
    return FALSE;
  }

  C = (FS_CACHE *)((UINT8 *)S + S->CacheOff);
  for (i = 0; i < mFcCnt; i++) {
    o = 0;
    if ((mFc[i].Data != NULL) && (mFc[i].Size != 0)) {
      o = HoPut (S, Cap, mFc[i].Data, mFc[i].Size);
      if (o == 0) {
        return FALSE;
      }
    }

    C[i].Data = (UINT8 *)(UINTN)o;
    C[i].Cap  = (o != 0) ? C[i].Size : 0;
    if ((o == 0) && (C[i].IsDir == 0)) {
      C[i].Size = 0;
    }
  }

  F = (FS_HND *)((UINT8 *)S + S->HndOff);
  for (i = 0; i <= FS_HANDLES; i++) {
    o = 0;
    if ((mFh[i].Kind != 0) && (mFh[i].Ents != NULL) && (mFh[i].EntCnt != 0)) {
      o = HoPut (S, Cap, mFh[i].Ents, mFh[i].EntCnt * sizeof (FS_ENT));
      if (o == 0) {
        return FALSE;
      }
    }

    F[i].Ents = (FS_ENT *)(UINTN)o;
  }

  for (i = 0; i < FS_SLOTS; i++) {
    z = HoPut (S, Cap, mFsSlot[i], S->SlotSz);
    if (z == 0) {
      return FALSE;
    }

    if (i == 0) {
      S->SlotOff = z;
      S->SlotSz  = (S->SlotSz + 7) & ~7U;      // 一個接一個，8 對齊
    }

    S->SlotLen[i]  = mFsSlotLen[i];
    S->SlotOpen[i] = mFsSlotOpen[i] ? 1 : 0;
  }

  S->RpcSeq    = mRpcTxSeq;
  S->FsSeq     = mFsTxSeq;
  S->PollSeq   = mHoPoll;
  S->CwH       = (UINT32)mFsCwH;
  S->CrH       = (UINT32)mFsCrH;
  CopyMem (S->CrDe, mFsCrDe, sizeof (S->CrDe));
  S->Opaque    = mFcOpaque;
  S->AmmsState = (UINT32)mAmmsState;
  S->AmmsTotal = mAmmsTotal;
  S->Eind      = mAtEind ? 1 : 0;
  S->Alive     = mPollAck ? 1 : 0;
  S->Hs2Ms     = mHoHs2;
  S->EndMs     = BoxMs ();
  S->Rx        = mRxPkts;
  S->Fs        = mFsOps;
  S->Rpc       = mRpcAnswered;
  S->Magic     = KMS_MAGIC;
  H->StSize    = S->Bytes;
  H->StSum     = KmhSum (S, S->Bytes);
  return TRUE;
}

STATIC
VOID
MdHandOver (
  VOID
  )
{
  STATIC CONST UINT64   Cand[KMH_CAND_N] = KMH_CANDS;
  KMH_HEADER            *H;
  KMF_HEAD              *Fh;
  EFI_PHYSICAL_ADDRESS  Pa;
  ARM_SMC_ARGS          A;
  UINT32                S0;
  UINT32                S1;
  UINT32                i;
  UINT32                T0;
  UINT32                T1;
  UINT32                Rch;

  T0 = BoxMs ();
  Log (C_CYAN, "MD HANDOVER start the modem until it is ready, the Windows driver goes on from there (radio stays off)");
  if (!mHaveInfo || ((mInfo.LdFlag & 1) == 0) || (mTagBuf == NULL) || !mMdOn || !mDrdiOk || (mIoBuf == NULL) || (mSmemNcSz == 0) || (mSmemCSz == 0)) {
    HoGiveUp ("the bootloader did not leave a usable modem");
    return;
  }

  BootStatus (&S0, &S1);
  ZeroMem (&A, sizeof (A));
  A.Arg0 = SIP_CCCI_CONTROL;
  A.Arg1 = MD_POWER_CONFIG;
  A.Arg2 = PC_CHECK_DONE;
  ArmCallSmc (&A);
  if ((S0 != BOOT_PARKED) || (A.Arg0 != 0)) {
    Log (C_YELLOW, "  boot status %08x check %lx", S0, (UINT64)A.Arg0);
    HoGiveUp ("the modem is not parked");
    return;
  }

  Pa = 0;
  for (i = 0; i < KMH_CAND_N; i++) {
    Pa = Cand[i];
    if (!EFI_ERROR (gBS->AllocatePages (AllocateAddress, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (KMH_SIZE), &Pa))) {
      break;
    }
  }

  if (i == KMH_CAND_N) {
    HoGiveUp ("no free block of 80 MB");
    return;
  }

  mHoBase = Pa;
  H       = (KMH_HEADER *)(UINTN)Pa;
  ZeroMem (H, KMH_HDR + 0x10000);
  H->Base      = Pa;
  H->Size      = KMH_SIZE;
  H->Version   = KMH_VERSION;
  H->HdrBytes  = sizeof (KMH_HEADER);
  H->UefiVer   = 0x46;
  H->SmemNc    = mSmemNc;
  H->SmemNcSz  = mSmemNcSz;
  H->SmemC     = mSmemC;
  H->SmemCSz   = mSmemCSz;
  H->BootExp   = mBootExp;
  H->MdRomSize = mMdRomSize;
  H->DpOff     = KMH_HDR + 0x10000;                            // 2 MB 以內開始、64 KB 對齊
  H->DpSize    = DP_MEM_SZ;
  H->TagOff    = KMH_HDR;
  H->TagSize   = mTagSize;
  CopyMem ((UINT8 *)H + H->TagOff, mTagBuf, mTagSize);
  H->TagSum    = KmhSum ((UINT8 *)H + H->TagOff, H->TagSize);

  H->DrdiOff   = H->DpOff + H->DpSize;
  H->DrdiSize  = mDrdiSize;
  if (mDrdiSize > KMH_SIZE - H->DrdiOff - SIZE_16MB) {
    HoGiveUp ("the DRDI part is larger than expected");
    return;
  }

  if (!DiskRead (mDrdiBio, mDrdiOff, (UINT8 *)H + H->DrdiOff, mDrdiSize)) {
    HoGiveUp ("cannot read the DRDI part");
    return;
  }

  H->DrdiSum = KmhSum ((UINT8 *)H + H->DrdiOff, H->DrdiSize);
  BoxKick ();

  H->FsOff = (H->DrdiOff + H->DrdiSize + 0xFFFF) & ~0xFFFFU;
  mHoFs    = (UINT8 *)H + H->FsOff;
  mHoCap   = KMH_SIZE - H->FsOff;
  mHoUsed  = (sizeof (KMF_HEAD) + KMF_MAX * sizeof (KMF_ENT) + 7) & ~7U;
  mHoN     = 0;
  mHoErr   = 0;
  ZeroMem (mHoFs, mHoUsed);
  HoWalk ("\\klimt\\md\\fs", 0);
  if ((mHoErr != 0) || (mHoN < 100)) {
    Log (C_YELLOW, "  %u entries, %u problems", mHoN, mHoErr);
    HoGiveUp ("the copy of the modem's files could not be packed");
    return;
  }

  Fh         = (KMF_HEAD *)mHoFs;
  Fh->Magic  = KMF_MAGIC;
  Fh->Count  = mHoN;
  Fh->Bytes  = mHoUsed;
  H->FsSize  = mHoUsed;
  H->FsCount = mHoN;
  H->FsSum   = KmhSum (mHoFs, H->FsSize);
  BoxKick ();
  Log (C_WHITE, "  packed: %u files and folders %u KB, DRDI %u KB, tags %u B, %u ms", mHoN, H->FsSize >> 10, H->DrdiSize >> 10, H->TagSize, BoxMs () - T0);

  Md8Pmic ("before");
  MdStateRead (mMdSt0);
  mDpGive = mHoBase + H->DpOff;
  if (!HoPrepare ()) {
    HoGiveUp ("the shared memory could not be prepared");
    return;
  }

  BoxKick ();
  mPmicOk0 = mPmicOk;
  if (!MdPowerOff ("handover") || !MdPowerOn ()) {
    HoGiveUp ("the modem's power cycle failed");
    return;
  }

  // 放行，等第一個握手，回答它，服務到就緒
  T1 = BoxMs ();
  A  = CcciSmc (MD_POWER_CONFIG, PC_KERNEL_BOOT_UP, "S5 MD_KERNEL_BOOT_UP");
  Log (C_GREEN, "  let_md_go ret %lx st0 %x st1 %x slave %x", (UINT64)A.Arg0, (UINT32)A.Arg1, (UINT32)A.Arg2, (UINT32)A.Arg3);
  Rch = 0;
  for (i = 1; i <= 200; i++) {
    MicroSecondDelay (10000);
    Rch = MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM);
    if (Rch != 0) {
      break;
    }
  }

  H->GoMs  = T1;
  H->Hs1Ms = BoxMs () - T1;
  BootStatus (&S0, &S1);
  Log ((Rch == (1U << CH_SRAM)) ? C_GREEN : C_RED, "  S6 t+%u ms rch %x boot %08x %x", H->Hs1Ms, Rch, S0, S1);
  if ((Rch != (1U << CH_SRAM)) || (MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + 12) != MD_INIT_CHK_ID)) {
    DpStop ();
    MdPowerOff ("no handshake");               // 沒人會接手：關掉
    HoGiveUp ("the modem did not send its first handshake");
    return;
  }

  if (!HoAnswer (Rch) || !HoServe ()) {
    DpStop ();
    MdPowerOff ("not ready");
    HoGiveUp ("the modem did not get ready");
    return;
  }

  if (!HoState (H)) {
    DpStop ();
    MdPowerOff ("no room");
    HoGiveUp ("the service state does not fit");
    return;
  }

  BootStatus (&S0, &S1);
  ZeroMem ((UINT8 *)H + KMN_OFF, sizeof (KMN_NOTE));
  ((KMN_NOTE *)((UINT8 *)H + KMN_OFF))->Magic = KMN_MAGIC;

  H->DpUp      = mDpUp ? 1 : 0;
  H->DpCg      = mDpCg;
  H->DpCk      = mDpCk;
  H->BootSt[0] = S0;
  H->BootSt[1] = S1;
  H->PwrCon    = MmioRead32 (SPM_MD1_PWR_CON);
  H->PmicOk    = mPmicOk ? 1 : 0;
  H->Magic     = KMH_MAGIC;
  H->HdrSum    = 0;
  H->State     = 0;
  H->HdrSum    = (UINT32)KmhSum (H, sizeof (*H));
  H->State     = KMH_READY;
  WriteBackInvalidateDataCacheRange (H, KMH_SIZE);            // 下行緩衝這時是空的（射頻沒開），寫回不會蓋掉硬體寫的東西
  Barrier ();
  Log (C_GREEN, "MD HANDOVER RESULT ready for Windows at %lx+%x: modem ready, radio off, data path %a, state %u KB, power %08x, %u ms", mHoBase, KMH_SIZE, mDpWhy, H->StSize >> 10, H->PwrCon, BoxMs () - T0);
  HoWatch ();
}

/** 把這個階段佔用的記憶體全部還掉，後面的模組看到的跟沒跑過數據機一樣。 **/
STATIC
VOID
MdRelease (
  VOID
  )
{
  UINT32  i;
  UINT32  Files;
  UINT64  Bytes;

  Files = 0;
  Bytes = 0;
  mFsReq = NULL;
  if (mFh != NULL) {
    for (i = 0; i <= FS_HANDLES; i++) {
      if (mFh[i].Ents != NULL) {
        MdFree (mFh[i].Ents);
      }
    }

    MdFree (mFh);
    mFh = NULL;
  }

  if (mFc != NULL) {
    for (i = 0; i < mFcCnt; i++) {
      if (mFc[i].Data != NULL) {
        Files++;
        Bytes += mFc[i].Cap;
        MdFree (mFc[i].Data);
      }
    }

    MdFree (mFc);
    mFc    = NULL;
    mFcCnt = 0;
  }

  for (i = 0; i < FS_SLOTS; i++) {
    if (mFsSlot[i] != NULL) {
      MdFree (mFsSlot[i]);
      mFsSlot[i] = NULL;
    }
  }

  if (mFsRsp != NULL) {
    MdFree (mFsRsp);
    mFsRsp = NULL;
  }

  if (mFsRoot != NULL) {
    mFsRoot->Close (mFsRoot);
    mFsRoot = NULL;
  }

  if (mIoBuf != NULL) {
    FreePages (mIoBuf, EFI_SIZE_TO_PAGES (DRDI_IOBUF_SIZE));
    mIoBuf = NULL;
  }

  if (mTagBuf != NULL) {
    MdFree (mTagBuf);
    mTagBuf = NULL;
  }

  Log (C_WHITE, "  memory given back: %u files, %lu KB of file data", Files, RShiftU64 (Bytes, 10));
  ArenaDone ();
}

/** NVRAM 副本所在的檔案系統已經掛上了沒有（只看，不印）。 **/
STATIC
BOOLEAN
MdVolReady (
  VOID
  )
{
  EFI_HANDLE                       *H;
  UINTN                            n;
  UINTN                            i;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *Dir;
  BOOLEAN                          Ok;

  Ok = FALSE;
  n  = 0;
  H  = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &n, &H))) {
    return FALSE;
  }

  for (i = 0; (i < n) && !Ok; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) || EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }

    if (!EFI_ERROR (Root->Open (Root, &Dir, L"\\klimt\\md\\fs", EFI_FILE_MODE_READ, 0))) {
      Ok = TRUE;
      Dir->Close (Dir);
    }

    Root->Close (Root);
  }

  gBS->FreePool (H);
  return Ok;
}

// ======================================================================
//  跟數據機服務接在一起的小東西
// ======================================================================

/** AT 通道只等數據機自己送的 "+EIND: 128"（準備好了）；內容不印。 **/
STATIC
VOID
AtRx (
  IN CONST UINT8  *P,
  IN UINT32       N,
  IN UINT32       Tms
  )
{
  STATIC CONST CHAR8  Want[] = "+EIND: 128";
  STATIC UINT32       Hit    = 0;
  UINT32              i;

  for (i = 0; i < N; i++) {
    Hit = (P[i] == (UINT8)Want[Hit]) ? (Hit + 1) : ((P[i] == (UINT8)Want[0]) ? 1 : 0);
    if (Want[Hit] == '\0') {
      Hit     = 0;
      mAtEind = TRUE;
      Log (C_GREEN, "  t+%4u AT channel is ready", Tms);
    }
  }
}

/** 數據機例外：只印種類。 **/
STATIC
VOID
MdExDecode (
  IN CONST SMEM_REG  *Mdss
  )
{
  Log (C_RED, "  EX type/class %08x code %08x pc %08x", MmioRead32 ((UINTN)Mdss->ApPhy + 0x44), MmioRead32 ((UINTN)Mdss->ApPhy + 0x4C),
       MmioRead32 ((UINTN)Mdss->ApPhy + 0x70));
}

// ======================================================================
//  交接之後
// ======================================================================
STATIC EFI_EVENT  mHoTimer = NULL;

/** 看一眼數據機有沒有出錯，記下時間給 Windows 驅動印。Which：0＝定時、1＝開機程式要啟動了、2＝交給 Windows。 **/
STATIC
VOID
HoLook (
  IN UINT32  Which
  )
{
  KMN_NOTE  *N;
  UINT32    Rch;

  if (mHoBase == 0) {
    return;
  }

  N   = (KMN_NOTE *)(UINTN)(mHoBase + KMN_OFF);
  Rch = MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM);
  N->Looks++;
  N->LastMs  = BoxMs ();
  N->LastRch = Rch;
  if (((Rch & BIT16) != 0) && (N->BadMs == 0)) {
    N->BadMs  = N->LastMs;
    N->BadRch = Rch;
  }

  if (Which == 1) {
    N->LdrMs = N->LastMs;
  } else if (Which == 2) {
    N->EbsMs = N->LastMs;
  }

  WriteBackInvalidateDataCacheRange (N, sizeof (*N));
}

STATIC
VOID
EFIAPI
HoTimerCb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  HoLook (0);
}

/** 開機程式要啟動了（見 KlimtQuiet.h）：定時的看停掉。 **/
STATIC
VOID
EFIAPI
HoQuietCb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mHoTimer != NULL) {
    gBS->SetTimer (mHoTimer, TimerCancel, 0);
  }

  HoLook (1);
}

STATIC
VOID
EFIAPI
HoEbsCb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  HoLook (2);
}

STATIC
VOID
HoWatch (
  VOID
  )
{
  STATIC EFI_GUID  Guid = KLIMT_QUIET_EVENT_GUID;
  EFI_EVENT        Ev;

  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, HoTimerCb, NULL, &mHoTimer))) {
    gBS->SetTimer (mHoTimer, TimerPeriodic, 2000000);
  }

  gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, HoQuietCb, NULL, &Guid, &Ev);
  gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_CALLBACK, HoEbsCb, NULL, &Ev);
}

// ======================================================================
//  保險：看門狗＋一小塊重開後還在的記憶體
// ======================================================================
STATIC volatile UINT32  *mNet = NULL;          // Magic、State、Fails、Check
STATIC UINT32           mNetFails = 0;
STATIC BOOLEAN          mNetSkip  = FALSE;

STATIC
VOID
NetPut (
  IN UINT32  State
  )
{
  mNet[3] = 0;
  Barrier ();
  mNet[0] = NET_MAGIC;
  mNet[1] = State;
  mNet[2] = mNetFails;
  Barrier ();
  mNet[3] = ~(NET_MAGIC ^ State ^ (mNetFails << 16));
  Barrier ();
}

/** 讀上一次的結局。FALSE＝這塊記憶體不能用（那就不啟動數據機）。 **/
STATIC
BOOLEAN
NetInit (
  VOID
  )
{
  UINT32  St;

  if (EFI_ERROR (gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&mCpu)) ||
      EFI_ERROR (mCpu->SetMemoryAttributes (mCpu, NET_PA, SIZE_4KB, EFI_MEMORY_WC)))
  {
    return FALSE;
  }

  mNet = (volatile UINT32 *)(UINTN)NET_PA;
  St   = NET_DONE;
  if ((mNet[0] == NET_MAGIC) && (mNet[3] == ~(NET_MAGIC ^ mNet[1] ^ (mNet[2] << 16)))) {
    St        = mNet[1];
    mNetFails = mNet[2];
  }

  if (St == NET_RUNNING) {
    mNetFails++;
  }

  mNetSkip = (BOOLEAN)((St == NET_RUNNING) || (mNetFails >= 2));
  NetPut (mNetSkip ? NET_SKIPPED : NET_DONE);
  return (BOOLEAN)((mNet[0] == NET_MAGIC) && (mNet[2] == mNetFails));
}

/** 武裝看門狗，長度沿用 LK 的設定。FALSE＝沒有看門狗。 **/
STATIC
BOOLEAN
NetArm (
  VOID
  )
{
  UINT32  M;
  UINT32  F;

  M = MmioRead32 (RGU_MODE);
  F = (MmioRead32 (RGU_LENGTH) >> 5) & 0x7FF;  // 單位 512/32768 s；0＝讀不出來，照 LK 的長度
  if ((F != 0) && (F < 0x200)) {
    return FALSE;
  }

  NetPut (NET_RUNNING);
  MmioWrite32 (RGU_RESTART, RGU_RESTART_KEY);
  MmioWrite32 (RGU_MODE, RGU_MODE_KEY | (M & 0xFFFF) | RGU_MODE_EXRST | RGU_MODE_EN);
  MmioWrite32 (RGU_RESTART, RGU_RESTART_KEY);
  mWdtOn = (BOOLEAN)((MmioRead32 (RGU_MODE) & RGU_MODE_EN) != 0);
  return mWdtOn;
}

STATIC
VOID
NetDisarm (
  VOID
  )
{
  UINT32  i;
  UINT32  M;

  for (i = 0; i < 3; i++) {
    M = MmioRead32 (RGU_MODE);
    MmioWrite32 (RGU_MODE, RGU_MODE_KEY | (M & 0xFFFE) | RGU_MODE_EXRST);
    MmioWrite32 (RGU_RESTART, RGU_RESTART_KEY);
    if ((MmioRead32 (RGU_MODE) & RGU_MODE_EN) == 0) {
      break;
    }
  }

  mWdtOn    = FALSE;
  mNetFails = 0;
  NetPut (NET_DONE);
}

// ======================================================================
//  入口
// ======================================================================
STATIC BOOLEAN             mStageRan  = FALSE;
STATIC BOOLEAN             mEod       = FALSE;
STATIC EFI_WAIT_FOR_EVENT  mWfeOrg    = NULL;
STATIC UINT32              mWfeCredit = 0;     // 數據機階段用掉的毫秒數：後面的倒數從這裡扣

STATIC
VOID
MdStage (
  VOID
  )
{
  ZeroMem (&mInfo, sizeof (mInfo));
  Log (C_CYAN, "MD KlimtMdProbeDxe v%a starts the modem at %u ms", MD_PROBE_VER, BoxMs ());
  Md0Fdt ();
  Md1Tags ();
  Md3 ();
  Md4Spm ();
  Md5Ccif ();
  DrdiPrepare ();
  ArenaInit ();
  FsInit ();
  if (!FsCheck ()) {
    Log (C_RED, "MD RESULT modem not started: the copy of its files in \\klimt\\md\\fs is not complete");
  } else {
    MdHandOver ();
  }

  MdRelease ();
  Log (C_CYAN, "MD stage finished at %u ms", BoxMs ());
}

/**
  BdsWaitForSingleEvent 每倒數一秒呼叫一次 WaitForEvent (2, {熱鍵, 計時器})。這時 BDS 只是在等，沒有拿著任何鎖，裝置也都接好了。
  第一次等的時候啟動數據機；用掉的時間從後面幾秒的倒數扣掉。
**/
STATIC
EFI_STATUS
EFIAPI
MdWaitForEvent (
  IN  UINTN      N,
  IN  EFI_EVENT  *Ev,
  OUT UINTN      *Index
  )
{
  EFI_TPL  Old;
  UINT32   T0;

  if ((N != 2) || (Ev == NULL) || (Index == NULL) || !mEod) {
    return mWfeOrg (N, Ev, Index);
  }

  Old = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  gBS->RestoreTPL (Old);
  if (Old != TPL_APPLICATION) {
    return mWfeOrg (N, Ev, Index);
  }

  if (!mStageRan && MdVolReady ()) {
    mStageRan = TRUE;
    T0        = BoxMs ();
    if (!NetInit ()) {
      Log (C_YELLOW, "MD RESULT modem not started: no memory for the safety record");
    } else if (mNetSkip) {
      Log (C_YELLOW, "MD RESULT modem not started: it stopped the phone %u time(s) in a row%a", mNetFails,
           (mNetFails >= 2) ? "; switch the phone off for a minute to try again" : ", next start tries again");
    } else if (!NetArm ()) {
      Log (C_YELLOW, "MD RESULT modem not started: no watchdog");
      NetDisarm ();
    } else {
      Old         = gBS->RaiseTPL (TPL_CALLBACK);
      mStageEndMs = T0 + MD_STAGE_MS;
      MdStage ();
      NetDisarm ();
      gBS->RestoreTPL (Old);
    }

    mWfeCredit = BoxMs () - T0;
  }

  if (mWfeCredit >= 1000) {
    mWfeCredit -= 1000;
    *Index      = EFI_ERROR (gBS->CheckEvent (Ev[0])) ? 1 : 0;   // 1＝這一秒已經過了、0＝按了熱鍵
    return EFI_SUCCESS;
  }

  return mWfeOrg (N, Ev, Index);
}

STATIC
VOID
MdWfeHook (
  IN BOOLEAN  On
  )
{
  EFI_TPL  Old;
  UINT32   Crc;

  Old = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  if (On) {
    mWfeOrg           = gBS->WaitForEvent;
    gBS->WaitForEvent = MdWaitForEvent;
  } else if (gBS->WaitForEvent == MdWaitForEvent) {
    gBS->WaitForEvent = mWfeOrg;
  }

  gBS->Hdr.CRC32 = 0;
  gBS->CalculateCrc32 ((VOID *)gBS, gBS->Hdr.HeaderSize, &Crc);
  gBS->Hdr.CRC32 = Crc;
  gBS->RestoreTPL (Old);
}

STATIC
VOID
EFIAPI
MdEodCb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mEod = TRUE;
}

STATIC
VOID
EFIAPI
MdRtbCb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  STATIC BOOLEAN  Done = FALSE;

  if (!Done) {
    Done = TRUE;
    MdWfeHook (FALSE);
    if (!mStageRan) {
      Log (C_WHITE, "MD modem left alone: no \\klimt\\md\\fs found");
    }
  }
}

EFI_STATUS
EFIAPI
KlimtMdProbeDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_EVENT  Ev;

  mBoxT0 = GetPerformanceCounter ();
  if (EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, MdEodCb, NULL, &gEfiEndOfDxeEventGroupGuid, &Ev)) ||
      EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, MdRtbCb, NULL, &gEfiEventReadyToBootGuid, &Ev)))
  {
    return EFI_OUT_OF_RESOURCES;
  }

  MdWfeHook (TRUE);
  return EFI_SUCCESS;
}
