/** @file
  v6.3（2026-11-12）：Windows 「現場交接」（KLIMT_UFS_WIN_HANDOFF=2，預設）——storufs 從被 SMC 重置過的裝置自己建鏈路，
  在 Windows 下第一筆 UTP 命令就永遠收不到回應；同一顆主控、同一個 4 GB 以上位址、同一筆命令在 UEFI 全部成功（ufsdma v0.1～
  v0.3）。改成 EBS 時「不重置」：等 UTRLDBR／UTMRLDBR 清空 → IE=0、清 IS、UTRIACR=0 → UTRLRSR／UTMRLRSR=0 → 保持
  HCE=1、鏈路 HS-G5、裝置已初始化（NOP／fDeviceInit 已做），交給新的 KlimtUfs.sys（只換清單基址、只送命令）。
  KLIMT_UFS_WIN_HANDOFF=1 仍是 v6.2 的重置流程（給 storufs／klimtufs 用）。
  ——以下為 v6.2 說明——
  v6.2（2026-10-24）：Windows 交接（KLIMT_UFS_WIN_HANDOFF）。Windows 內建 storufs.sys（ACPI\CC_010901，ACPI v0.7 的
  \_SB.UFS0）會自己 HCE=1＋DME_LINKSTARTUP，但不會做 MTK 的 SMC 裝置重置（UP3 實測不做就 link 失敗）。
  → ExitBootServices 時：DeviceReset（SMC 2,0 → HCE=0 → 15 µs → SMC 2,1 → 15 ms）→ VendorPreHce（HostReset＋
  0x140|=0x80＋0x160 調整，＝HceEnable 去掉最後的 HCE=1）→ 停在 HCE=0，交給 storufs。UEFI 開機流程不變。
  v6.1（2026-10-04 全模組審查）：U1 PMC2（最終 gear）失敗時退回 HS-G1B FASTAUTO；U3 DME_SET 失敗次數計數並印在
  PMC 行（uicerr=）；HceEnable／DeviceReset 內 HCE disable 逾時改留紀錄；RTB 摘要計時器失敗時關閉事件。正常路徑行為不變。
  KlimtUfsDxe — MT6991（klimt）UFS 平台驅動，UP4（接上 EDK2 UFS 堆疊的正式版）。

  角色
  ----
    1. 替系統記憶體補 EFI_MEMORY_WC 能力（ArmVirtMemoryInitPeiLib 只宣告 WB，
       NonDiscoverable 的非一致性 DMA 配置緩衝時要 WC 或 UC，否則回 EFI_UNSUPPORTED）。
       只補 WC 不補 UC：ArmPkg 把 UC 對應成 Device 記憶體，ZeroMem/CopyMem 的
       非對齊存取與 DC ZVA 在 Device 記憶體上會 alignment fault；WC＝Normal NC 沒這問題。
    2. 安裝 EDKII_UFS_HC_PLATFORM_PROTOCOL（Version 3，SkipHceReenable／SkipLinkStartup
       都是 TRUE：HCE 啟用與 link startup 由本驅動照 UP3 實機驗證過的順序做）。
       RefClkFreq＝Obsolete：否則 UfsPassThru 會改寫裝置的 bRefClkFreq（持久屬性）。
    3. 以 NonDiscoverableDeviceRegistrationLib 註冊 UFS（MMIO 0x16810000，非一致性 DMA；
       DTS 的 ufshci 節點沒有 dma-coherent）→ NonDiscoverablePciDeviceDxe 產出 PciIo
       → UfsPciHcDxe → UfsPassThruDxe → ScsiBus／ScsiDisk → BlockIo → Partition／Fat。
    4. ReadyToBoot 後 5 秒在螢幕印堆疊摘要（HC／PassThru／BlockIo／分割區／檔案系統）。

  回呼時序（UfsPassThru.c／UfsPassThruHci.c，edk2 2970e569）
  ---------------------------------------------------------
    DriverBindingStart：GetUfsHcInfo → UfsControllerInit
      UfsEnableHostController：PreHce → [SkipHceReenable] → 等 HCE==1 → PostHce
      UfsDeviceDetection：PreLinkStartup → [SkipLinkStartup 直接回成功]
      UfsInitTaskManagementRequestList／UfsInitTransferRequestList
    → UfsExecNopCmds → UfsFinishDeviceInitialization（fDeviceInit）
    → [RefClkFreq 為 Obsolete 故略過] → PostLinkStartup（注意：在 device init 之後）
    → 讀 Unit Descriptor 找啟用的 LU → 安裝 ExtScsiPassThru
    BDS 的 PlatformBootManagerAfterConsole 在非 QEMU 平台一定走 EfiBootManagerConnectAll。

  klimt UFS bring-up（UP3 實機定案，2026-09-24）
  -------------------------------------------
    LK 交接時：HCE=0、兩個電源域開、8 個時脈閘開、refclk 開（0x144=3）。
    必要：SMC(0xC2000276, 2, 0) → HCE=0 → 15 µs → SMC(…, 2, 1) → 15 ms（不做則
    DME_LINKSTARTUP 回 1、IS.UE、DP=0）。之後 host reset（ufscfg_ao 0x148 依序寫
    4/2/1 → 110 µs → 0x14C 依序寫 1/2/4）→ 0x140 |= 0x80 → 0x160[22:8]=0x4530、
    |= BIT25、&= ~BIT28 → HCE=1 → 600 µs → 輪詢 → DME_SET 0xD0A8=0、0x155E=0、
    0xD0A6 &= ~BIT6 → DME_LINKSTARTUP → PWM-G1 單 lane SLOW_AUTO（0x55）。
    M-PHY（0x1680xxxx）絕對不碰：讀一下就整機凍住（UP2）。

  Copyright (c) 2026 Ko_KO_CHICKEN  SPDX-License-Identifier: GPL-2.0-only
**/

#include <PiDxe.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/ScsiPassThruExt.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/UfsHostController.h>
#include <Protocol/UfsHostControllerPlatform.h>
#include <Protocol/KlimtDiag.h>
#include <KlimtQuiet.h>

// ---------------------------------------------------------------------------
//  設定
// ---------------------------------------------------------------------------
#define UFS4_SUMMARY_DELAY_100NS  (5ULL * 10 * 1000 * 1000)   // RTB 後 5 秒
#define UFS4_LINK_TRIES           3
#define UFS4_LINK_ROUNDS          2                         // 第二輪前做一次 SMC 裝置 reset

// ---------------------------------------------------------------------------
//  位址（與 UP3 相同）
// ---------------------------------------------------------------------------
#define UFS_BASE              0x16810000UL
#define UFS_MMIO_SIZE         0x3000UL              // DTS reg 0x2A00，取整到頁
#define UFSCFG_AO_BASE        0x168A0000UL
#define UFSCFG_RST_SET        0x148
#define UFSCFG_RST_CLR        0x14C
#define UFSCFG_CG0_STA        0x104                 // ufsao0：b0 ufshci_ufs、b1 ufshci_aes
#define UFSCFG_CG0_CLR        0x10C
#define UFSCFG_CG1_STA        0x004                 // ufsao1：b0 tx_sym、b1 rx_sym0、b2 rx_sym1、b3 unipro_sys、b4 unipro_sap、b8 phy_sap
#define UFSCFG_CG1_CLR        0x00C
#define UFS_CG0_ALL           (BIT0 | BIT1)
#define UFS_CG1_ALL           (BIT0 | BIT1 | BIT2 | BIT3 | BIT4 | BIT8)
#define SPM_BASE              0x1C004000UL
#define SPM_UFS0_PWR_CON      0xE2C
#define SPM_UFS0_PHY_PWR_CON  0xE30
#define RST_UNIPRO            BIT0
#define RST_CRYPTO            BIT1
#define RST_HCI               BIT2

// UFSHCI
#define UFS_IS                0x020
#define UFS_HCS               0x030
#define UFS_HCE               0x034
#define UFS_IE                0x024               // v6.3
#define UFS_UTRIACR           0x04C               // v6.3
#define UFS_UTRLDBR           0x058               // v6.3
#define UFS_UTRLRSR           0x060               // v6.3
#define UFS_UTMRLDBR          0x078               // v6.3
#define UFS_UTMRLRSR          0x080               // v6.3
#define UFS_UECPA             0x038
#define UFS_UECDL             0x03C
#define UFS_UECN              0x040
#define UFS_UECT              0x044
#define UFS_UECDME            0x048

// MTK vendor
#define MTK_XOUFS_CTRL        0x140
#define MTK_REFCLK_CTRL       0x144
#define MTK_OPT_CTRL_0        0x160
#define MTK_IP_VER            0x2240

#define HCS_DP                BIT0

#define UIC_DME_GET           0x01
#define UIC_DME_SET           0x02
#define UIC_DME_PEER_GET      0x03
#define UIC_DME_PEER_SET      0x04
#define UIC_DME_LINKSTARTUP   0x16

#define PA_ACTIVETXDATALANES        0x1560
#define PA_TXGEAR                   0x1568
#define PA_PWRMODE                  0x1571
#define PA_ACTIVERXDATALANES        0x1580
#define PA_RXGEAR                   0x1583
#define PA_LOCALVERINFO             0x15A9
#define PA_LOCAL_TX_LCC_ENABLE      0x155E

//
// UP5／UP6：HS 電源模式切換（PMC）。序列逐指令對照 ufs-mediatek-mod-ise.ko
// ufs_mtk_pwr_change_notify @3178～35a4（= ufs_mtk_pre_pwr_change）與
// ufs_mtk_adjust_sync_length @5f0～6a4，全部是標準 UniPro 屬性，不碰 M-PHY、不用 SMC。
//
#ifndef KLIMT_UFS_PMC_STAGE
#define KLIMT_UFS_PMC_STAGE         2          // 1 = UP5：只到 HS-G1B FASTAUTO；2 = UP6：G1B → 最終 Gear FAST
#endif
#define KLIMT_UFS_MAX_GEAR          5          // 主控上限（@31e0 movk x9,#5,lsl#32 → HS-G5）

#define PA_CONNECTEDTXDATALANES     0x1561
#define PA_CONNECTEDRXDATALANES     0x1581
#define PA_TXTERMINATION            0x1569
#define PA_RXTERMINATION            0x1584
#define PA_HSSERIES                 0x156A
#define PA_MAXRXHSGEAR              0x1587
#define PA_TXHSADAPTTYPE            0x15D4
#define PA_PWRMODEUSERDATA0         0x15B0     // 0x15B0～0x15B5
#define DME_LOCALFC0PROTTO          0xD041     // @343c mov w1,#-0x2fbf0000
#define DME_LOCALTC0REPLAYTO        0xD042
#define DME_LOCALAFC0REQTO          0xD043

#define PWR_FAST                    1
#define PWR_FASTAUTO                4
#define PA_HS_MODE_B                2
#define PA_INITIAL_ADAPT            1
#define PA_NO_ADAPT                 3

#define UFS_IS_UE                   BIT2
#define UFS_IS_UPMS                 BIT4       // UIC Power Mode Status
#define HCS_UPMCRS(h)               (((h) >> 8) & 0x7)
#define UPMCRS_PWR_LOCAL            1
#define VS_SAVEPOWERCONTROL         0xD0A6
#define VS_UNIPROPOWERDOWNCONTROL   0xD0A8

#define MTK_SIP_UFS_CONTROL         0xC2000276
#define UFS_MTK_SIP_DEVICE_RESET    0x2
#define UFS_MTK_SIP_MTCMOS_CTRL     0x200

#define C_WHITE   0x00FFFFFF
#define C_GRAY    0x00AAAAAA
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED     0x00FF0000
#define C_CYAN    0x0000FFFF

#define LOG_LINE_MAX     72                         // KlimtDiag 截在 71 字
#define LOG_PENDING_MAX  24
#define UFS_LUN_MAX      8

// ---------------------------------------------------------------------------
//  狀態
// ---------------------------------------------------------------------------
STATIC CONST EFI_GUID  mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL  *mDiag = NULL;

STATIC CHAR8   mPending[LOG_PENDING_MAX][LOG_LINE_MAX];
STATIC UINT32  mPendingColor[LOG_PENDING_MAX];
STATIC UINTN   mPendingCount = 0;

STATIC EFI_HANDLE  mUfsHandle     = NULL;           // NonDiscoverable／PciIo／UfsHc 都在這個 handle
STATIC EFI_HANDLE  mPlatformHandle = NULL;
STATIC EFI_EVENT   mRtbEvent      = NULL;
STATIC EFI_EVENT   mSummaryEvent  = NULL;
STATIC BOOLEAN     mPreHceDone    = FALSE;

STATIC EFI_STATUS EFIAPI  KlimtUfsCallback (
  IN     EFI_HANDLE                            ControllerHandle,
  IN     EDKII_UFS_HC_PLATFORM_CALLBACK_PHASE  CallbackPhase,
  IN OUT VOID                                  *CallbackData
  );

STATIC EDKII_UFS_HC_PLATFORM_PROTOCOL  mUfsHcPlatform = {
  EDKII_UFS_HC_PLATFORM_PROTOCOL_VERSION,          // 3
  NULL,                                            // OverrideHcInfo：不改 CAP/VER
  KlimtUfsCallback,
  EdkiiUfsCardRefClkFreqObsolete,                  // 不碰裝置的 bRefClkFreq
  TRUE,                                            // SkipHceReenable：HCE 由 PreHce 做
  TRUE                                             // SkipLinkStartup：link 由 PreLinkStartup 做
};

// ---------------------------------------------------------------------------
//  螢幕 log（KlimtGopDxe V8.2 的 PrintLine；還沒裝好就先暫存）
// ---------------------------------------------------------------------------
STATIC
EFI_TPL
CurrentTpl (
  VOID
  )
{
  EFI_TPL  Tpl;

  Tpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  gBS->RestoreTPL (Tpl);
  return Tpl;
}

STATIC
BOOLEAN
DiagReady (
  VOID
  )
{
  KLIMT_DIAG_PROTOCOL  *Diag;

  if (mDiag != NULL) {
    return TRUE;
  }

  if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&Diag))) {
    return FALSE;
  }

  if ((Diag->Revision < KLIMT_DIAG_PROTOCOL_REVISION) || (Diag->PrintLine == NULL)) {
    return FALSE;
  }

  mDiag = Diag;
  return TRUE;
}

STATIC
VOID
EFIAPI
UfsLog (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[LOG_LINE_MAX];
  VA_LIST  Args;
  UINTN    Index;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  DEBUG ((DEBUG_INFO, "KlimtUfs: %a\n", Buf));

  if ((CurrentTpl () <= TPL_CALLBACK) && DiagReady ()) {
    for (Index = 0; Index < mPendingCount; Index++) {
      mDiag->PrintLine (mPendingColor[Index], mPending[Index]);
    }

    mPendingCount = 0;
    mDiag->PrintLine (Color, Buf);
    return;
  }

  if (mPendingCount < LOG_PENDING_MAX) {
    CopyMem (mPending[mPendingCount], Buf, sizeof (Buf));
    mPendingColor[mPendingCount] = Color;
    mPendingCount++;
  }
}

// ---------------------------------------------------------------------------
//  暫存器與 SMC
// ---------------------------------------------------------------------------
STATIC
UINT32
Rd (
  IN UINTN  Off
  )
{
  return MmioRead32 (UFS_BASE + Off);
}

STATIC
VOID
Wr (
  IN UINTN   Off,
  IN UINT32  Val
  )
{
  MmioWrite32 (UFS_BASE + Off, Val);
}

/**
  MTK UFS SiP：SMC(0xC2000276, Cmd, Arg)，回傳 a0（0＝成功）。UP3 實測在 GenieZone 下可用。
**/
STATIC UINT32  mUicSetFails = 0;                   // v6.1 U3

STATIC
UINTN
MtkUfsSmc (
  IN UINTN  Cmd,
  IN UINTN  Arg
  )
{
  ARM_SMC_ARGS  A;

  ZeroMem (&A, sizeof (A));
  A.Arg0 = MTK_SIP_UFS_CONTROL;
  A.Arg1 = Cmd;
  A.Arg2 = Arg;
  ArmCallSmc (&A);
  return A.Arg0;
}

/**
  SPM PWR_CON 判讀：開＝b31/b30 ACK 皆 1 且 ISO(b1)=0（對照 dmesg 傾印歸納，UP3 實機吻合）。
**/
STATIC
BOOLEAN
PwrOn (
  IN UINT32  V
  )
{
  return (BOOLEAN)((((V >> 30) & 3) == 3) && ((V & BIT1) == 0));
}

STATIC
EFI_STATUS
HceDisable (
  VOID
  )
{
  UINTN  Wait;

  Wr (UFS_HCE, 0);
  for (Wait = 0; Wait < 100; Wait++) {             // 10 ms
    if ((Rd (UFS_HCE) & BIT0) == 0) {
      return EFI_SUCCESS;
    }

    gBS->Stall (100);
  }

  return EFI_TIMEOUT;
}

/**
  ufscfg_ao 的 reset SET／CLR 暫存器對：只寫自己的位元，不做讀改寫。
**/
STATIC
VOID
HostReset (
  VOID
  )
{
  MmioWrite32 (UFSCFG_AO_BASE + UFSCFG_RST_SET, RST_HCI);
  MmioWrite32 (UFSCFG_AO_BASE + UFSCFG_RST_SET, RST_CRYPTO);
  MmioWrite32 (UFSCFG_AO_BASE + UFSCFG_RST_SET, RST_UNIPRO);
  gBS->Stall (110);
  MmioWrite32 (UFSCFG_AO_BASE + UFSCFG_RST_CLR, RST_UNIPRO);
  MmioWrite32 (UFSCFG_AO_BASE + UFSCFG_RST_CLR, RST_CRYPTO);
  MmioWrite32 (UFSCFG_AO_BASE + UFSCFG_RST_CLR, RST_HCI);
  gBS->Stall (110);
}

/**
  v6.2：ufs_mtk_hce_enable_notify(PRE) 的主體（HostReset＋MTK 廠商暫存器，取自 v6.1 HceEnable 原文），不含 HCE=1。
  HceEnable（UEFI 開機）與 Windows 交接（OnUfsExitBoot）共用。
**/
STATIC
VOID
VendorPreHce (
  VOID
  )
{
  UINT32  Ip;
  UINT32  V;

  HostReset ();
  Wr (MTK_XOUFS_CTRL, Rd (MTK_XOUFS_CTRL) | 0x80);

  Ip = Rd (MTK_IP_VER);
  if (Ip >= 0x10450000) {
    V = Rd (MTK_OPT_CTRL_0);
    V = (V & ~(0x7FFFU << 8)) | (0x4530U << 8);
    Wr (MTK_OPT_CTRL_0, V);
  }

  if (Ip >= 0x10460000) {
    Wr (MTK_OPT_CTRL_0, Rd (MTK_OPT_CTRL_0) | BIT25);
    Wr (MTK_OPT_CTRL_0, Rd (MTK_OPT_CTRL_0) & ~(UINT32)BIT28);
  }
}

/**
  ufs_mtk_hce_enable_notify(PRE) 的等效＋HCE=1（v6.2：主體改由 VendorPreHce 提供，行為不變）。
**/
STATIC
EFI_STATUS
HceEnable (
  OUT UINT32  *Ms
  )
{
  UINTN   Wait;

  if (((Rd (UFS_HCE) & BIT0) != 0) && EFI_ERROR (HceDisable ())) {
    UfsLog (C_YELLOW, "UFS4 HCE disable timeout (reset anyway)");   // v6.1：HostReset 仍會清乾淨，但要留紀錄
  }

  VendorPreHce ();                                  // v6.2：主體抽出（內容與 v6.1 相同）
  Wr (UFS_HCE, BIT0);
  gBS->Stall (600);                                 // hba_enable_delay_us
  for (Wait = 0; Wait < 50; Wait++) {
    if ((Rd (UFS_HCE) & BIT0) != 0) {
      *Ms = (UINT32)Wait;
      return EFI_SUCCESS;
    }

    gBS->Stall (1000);
  }

  *Ms = 50;
  return EFI_TIMEOUT;
}

/**
  ufs_mtk_device_reset 的等效：SMC(2,0) → HCE=0 → 15 µs → SMC(2,1) → 15 ms。
**/
STATIC
VOID
DeviceReset (
  OUT UINTN  *R0,
  OUT UINTN  *R1
  )
{
  *R0 = MtkUfsSmc (UFS_MTK_SIP_DEVICE_RESET, 0);
  if (EFI_ERROR (HceDisable ())) {
    UfsLog (C_YELLOW, "UFS4 DEVRST: HCE disable timeout");          // v6.1
  }

  gBS->Stall (15);
  *R1 = MtkUfsSmc (UFS_MTK_SIP_DEVICE_RESET, 1);
  gBS->Stall (15000);
}

// ---------------------------------------------------------------------------
//  UIC（一律走 UfsPassThru 提供的執行器，與 EDK2 的 UIC 狀態保持一致）
// ---------------------------------------------------------------------------
STATIC
EFI_STATUS
UicGet (
  IN  EDKII_UFS_HC_DRIVER_INTERFACE  *Iface,
  IN  UINT16                         Attr,
  OUT UINT32                         *Value
  )
{
  EDKII_UIC_COMMAND  Cmd;
  EFI_STATUS         Status;

  Cmd.Opcode = UIC_DME_GET;
  Cmd.Arg1   = (UINT32)Attr << 16;
  Cmd.Arg2   = 0;
  Cmd.Arg3   = 0;
  Status     = Iface->UfsExecUicCommand (Iface, &Cmd);
  *Value     = EFI_ERROR (Status) ? 0xFFFFFFFF : Cmd.Arg3;
  return Status;
}

STATIC
EFI_STATUS
UicSet (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface,
  IN UINT16                         Attr,
  IN UINT32                         Value
  )
{
  EDKII_UIC_COMMAND  Cmd;
  EFI_STATUS         Status;

  Cmd.Opcode = UIC_DME_SET;
  Cmd.Arg1   = (UINT32)Attr << 16;
  Cmd.Arg2   = 0;                                   // AttrSetType = NORMAL
  Cmd.Arg3   = Value;
  Status     = Iface->UfsExecUicCommand (Iface, &Cmd);
  if (EFI_ERROR (Status)) {
    mUicSetFails++;                                 // v6.1 U3：PMC 前的大量 DME_SET 不再無聲失敗
  }

  return Status;
}

// ---------------------------------------------------------------------------
//  回呼各階段
// ---------------------------------------------------------------------------

/**
  PreHce：電源域 → 時脈閘 → 裝置 reset → MTK HCE 啟用。
**/
STATIC
EFI_STATUS
UicPeerGet (
  IN  EDKII_UFS_HC_DRIVER_INTERFACE  *Iface,
  IN  UINT16                         Attr,
  OUT UINT32                         *Value
  )
{
  EDKII_UIC_COMMAND  Cmd;
  EFI_STATUS         Status;

  Cmd.Opcode = UIC_DME_PEER_GET;
  Cmd.Arg1   = (UINT32)Attr << 16;
  Cmd.Arg2   = 0;
  Cmd.Arg3   = 0;
  Status     = Iface->UfsExecUicCommand (Iface, &Cmd);
  *Value     = EFI_ERROR (Status) ? 0xFFFFFFFF : Cmd.Arg3;
  return Status;
}

STATIC
EFI_STATUS
UicPeerSet (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface,
  IN UINT16                         Attr,
  IN UINT32                         Value
  )
{
  EDKII_UIC_COMMAND  Cmd;
  EFI_STATUS         Status;

  Cmd.Opcode = UIC_DME_PEER_SET;
  Cmd.Arg1   = (UINT32)Attr << 16;
  Cmd.Arg2   = 0;
  Cmd.Arg3   = Value;
  Status     = Iface->UfsExecUicCommand (Iface, &Cmd);
  if (EFI_ERROR (Status)) {
    mUicSetFails++;                                 // v6.1 U3：PMC 前的大量 DME_SET 不再無聲失敗
  }

  return Status;
}

//
// ufs_mtk_adjust_sync_length：.rodata+0x44 表 {0x1552,0x1554,0x1556,0x15D0,0x15D6}，
// 本地與裝置端各讀一次，<= 0x47 就設 0x48（@64c cmp #0x47 / b.hi 跳過）。
//
STATIC
VOID
UfsAdjustSyncLength (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface
  )
{
  STATIC CONST UINT16  Attr[5] = { 0x1552, 0x1554, 0x1556, 0x15D0, 0x15D6 };
  UINTN                i;
  UINT32               V;
  UINT32               Fixed;

  Fixed = 0;
  for (i = 0; i < 5; i++) {
    if (!EFI_ERROR (UicGet (Iface, Attr[i], &V)) && (V <= 0x47)) {
      UicSet (Iface, Attr[i], 0x48);
      Fixed |= 1u << i;
    }

    if (!EFI_ERROR (UicPeerGet (Iface, Attr[i], &V)) && (V <= 0x47)) {
      UicPeerSet (Iface, Attr[i], 0x48);
      Fixed |= 0x100u << i;
    }
  }

  UfsLog (C_WHITE, "UFS4 SYNCLEN fixed mask=%04x (lo=local hi=peer)", Fixed);
}

//
// 逾時值（@33ac～3480）：PWRMODEUSERDATA0～5 與 DME_Local* 三個。
//
STATIC
VOID
UfsSetPmcTimeouts (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface
  )
{
  STATIC CONST UINT32  Val[3] = { 0x1FFF, 0xFFFF, 0x7FFF };
  UINTN                i;

  for (i = 0; i < 6; i++) {
    UicSet (Iface, (UINT16)(PA_PWRMODEUSERDATA0 + i), Val[i % 3]);
  }

  UicSet (Iface, DME_LOCALFC0PROTTO,   Val[0]);
  UicSet (Iface, DME_LOCALTC0REPLAYTO, Val[1]);
  UicSet (Iface, DME_LOCALAFC0REQTO,   Val[2]);
}

//
// 送出 PA_PWRMODE 並等切換完成。EDK2 的 UfsExecUicCommands 只等 UCCS（命令完成），
// 不等 UPMS；而且它下一次被呼叫時若看到 UCCS 會把整個 IS 寫回清掉——所以必須在發下一道
// UIC 命令之前自己輪詢 IS.UPMS，看 HCS.UPMCRS==PWR_LOCAL，再只 W1C UPMS 這一位。
//
STATIC
EFI_STATUS
UfsChangePwrMode (
  IN  EDKII_UFS_HC_DRIVER_INTERFACE  *Iface,
  IN  UINT32                         Mode,
  OUT UINT32                         *Upmcrs,
  OUT UINT32                         *IsOut
  )
{
  EFI_STATUS  Status;
  UINTN       Wait;
  UINT32      Is;

  *Upmcrs = 0xFF;
  Status  = UicSet (Iface, PA_PWRMODE, Mode);
  if (EFI_ERROR (Status)) {
    *IsOut = Rd (UFS_IS);
    return Status;
  }

  Is = 0;
  for (Wait = 0; Wait < 10000; Wait++) {             // 最多 1 s
    Is = Rd (UFS_IS);
    if ((Is & UFS_IS_UPMS) != 0) {
      break;
    }

    gBS->Stall (100);
  }

  *IsOut = Is;
  if ((Is & UFS_IS_UPMS) == 0) {
    return EFI_TIMEOUT;
  }

  *Upmcrs = HCS_UPMCRS (Rd (UFS_HCS));
  Wr (UFS_IS, UFS_IS_UPMS);
  return (*Upmcrs == UPMCRS_PWR_LOCAL) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

STATIC
VOID
UfsLogLink (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface,
  IN CONST CHAR8                    *Tag
  )
{
  UINT32  Pwr;
  UINT32  Tg;
  UINT32  Rg;
  UINT32  Tl;
  UINT32  Rl;
  UINT32  Hs;

  UicGet (Iface, PA_PWRMODE, &Pwr);
  UicGet (Iface, PA_TXGEAR, &Tg);
  UicGet (Iface, PA_RXGEAR, &Rg);
  UicGet (Iface, PA_ACTIVETXDATALANES, &Tl);
  UicGet (Iface, PA_ACTIVERXDATALANES, &Rl);
  UicGet (Iface, PA_HSSERIES, &Hs);
  UfsLog (C_WHITE, "UFS4 %a PWR=%x G=%u/%u LN=%u/%u RATE=%u", Tag, Pwr, Tg, Rg, Tl, Rl, Hs);
}

/**
  UP5／UP6 主體：能力讀取 → sync length → 第一段 HS-G1B FASTAUTO（廠商 ufs_mtk_pre_pwr_change
  的 pmc_via_fastauto 序列逐項照抄）→（STAGE 2）ADAPT → 第二段最終 Gear FAST
  （= 核心 ufshcd_change_power_mode）。只讀不寫資料；失敗只影響 UEFI 裡讀 UFS。
**/
STATIC
VOID
KlimtUfsPmc (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface
  )
{
  UINT32      ConTx;
  UINT32      ConRx;
  UINT32      MaxRxHost;
  UINT32      MaxRxDev;
  UINT32      GearTx;
  UINT32      GearRx;
  UINT32      Upmcrs;
  UINT32      Is;
  EFI_STATUS  Status;

  UicGet (Iface, PA_CONNECTEDTXDATALANES, &ConTx);
  UicGet (Iface, PA_CONNECTEDRXDATALANES, &ConRx);
  UicGet (Iface, PA_MAXRXHSGEAR, &MaxRxHost);          // 主機能收的最高 HS gear → RX gear
  UicPeerGet (Iface, PA_MAXRXHSGEAR, &MaxRxDev);       // 裝置能收的最高 HS gear → TX gear
  UfsLog (C_CYAN, "UFS4 PMC STAGE=%u CAP conn LN=%u/%u maxHSG host=%u dev=%u",
          KLIMT_UFS_PMC_STAGE, ConTx, ConRx, MaxRxHost, MaxRxDev);

  if ((ConTx == 0) || (ConRx == 0) || (ConTx > 2) || (ConRx > 2) ||
      (MaxRxHost == 0) || (MaxRxDev == 0) || (MaxRxHost > 7) || (MaxRxDev > 7))
  {
    UfsLog (C_RED, "UFS4 PMC skip: capability looks wrong");
    return;
  }

  GearRx = (MaxRxHost < KLIMT_UFS_MAX_GEAR) ? MaxRxHost : KLIMT_UFS_MAX_GEAR;
  GearTx = (MaxRxDev  < KLIMT_UFS_MAX_GEAR) ? MaxRxDev  : KLIMT_UFS_MAX_GEAR;

  UfsAdjustSyncLength (Iface);

  //
  // 第一段：HS-G1 Rate B FASTAUTO（@32e4～348c 順序與值逐項相同）。
  //
  UicSet (Iface, PA_TXTERMINATION, 1);
  UicSet (Iface, PA_TXGEAR, 1);
  UicSet (Iface, PA_RXTERMINATION, 1);
  UicSet (Iface, PA_RXGEAR, 1);
  UicSet (Iface, PA_ACTIVETXDATALANES, ConTx);
  UicSet (Iface, PA_ACTIVERXDATALANES, ConRx);
  UicSet (Iface, PA_HSSERIES, PA_HS_MODE_B);
  UicSet (Iface, PA_TXHSADAPTTYPE, PA_NO_ADAPT);
  UfsSetPmcTimeouts (Iface);
  Status = UfsChangePwrMode (Iface, (PWR_FASTAUTO << 4) | PWR_FASTAUTO, &Upmcrs, &Is);
  UfsLog (EFI_ERROR (Status) ? C_RED : C_GREEN, "UFS4 PMC1 HS-G1B FASTAUTO %r UPMCRS=%u IS=%08x uicerr=%u",
          Status, Upmcrs, Is, mUicSetFails);
  if (EFI_ERROR (Status)) {
    UfsLog (C_RED, "UFS4 PMC1 UEC %x %x %x %x %x",
            Rd (UFS_UECPA), Rd (UFS_UECDL), Rd (UFS_UECN), Rd (UFS_UECT), Rd (UFS_UECDME));
    return;
  }

  UfsLogLink (Iface, "PMC1 NOW");

 #if KLIMT_UFS_PMC_STAGE >= 2
  //
  // 第二段：ufshcd_dme_configure_adapt（@3544；G4 以上 INITIAL_ADAPT，否則 NO_ADAPT）→
  // 核心 ufshcd_change_power_mode：RX 設定、TX 設定、HSSERIES、逾時、PA_PWRMODE=FAST|FAST。
  //
  UicSet (Iface, PA_TXHSADAPTTYPE, (GearTx >= 4) ? PA_INITIAL_ADAPT : PA_NO_ADAPT);
  UicSet (Iface, PA_RXGEAR, GearRx);
  UicSet (Iface, PA_ACTIVERXDATALANES, ConRx);
  UicSet (Iface, PA_RXTERMINATION, 1);
  UicSet (Iface, PA_TXGEAR, GearTx);
  UicSet (Iface, PA_ACTIVETXDATALANES, ConTx);
  UicSet (Iface, PA_TXTERMINATION, 1);
  UicSet (Iface, PA_HSSERIES, PA_HS_MODE_B);
  UfsSetPmcTimeouts (Iface);
  Status = UfsChangePwrMode (Iface, (PWR_FAST << 4) | PWR_FAST, &Upmcrs, &Is);
  UfsLog (EFI_ERROR (Status) ? C_RED : C_GREEN, "UFS4 PMC2 HS-G%u/%u FAST LN=%u/%u %r UPMCRS=%u",
          GearTx, GearRx, ConTx, ConRx, Status, Upmcrs);
  if (EFI_ERROR (Status)) {
    UfsLog (C_RED, "UFS4 PMC2 IS=%08x UEC %x %x %x %x %x uicerr=%u", Is,
            Rd (UFS_UECPA), Rd (UFS_UECDL), Rd (UFS_UECN), Rd (UFS_UECT), Rd (UFS_UECDME), mUicSetFails);
    //
    // v6.1 U1：最終 gear 切換失敗 → 退回已驗證可用的 HS-G1B FASTAUTO，避免連線停在不確定的功率模式。
    //
    UicSet (Iface, PA_TXHSADAPTTYPE, PA_NO_ADAPT);
    UicSet (Iface, PA_TXGEAR, 1);
    UicSet (Iface, PA_RXGEAR, 1);
    UicSet (Iface, PA_ACTIVETXDATALANES, ConTx);
    UicSet (Iface, PA_ACTIVERXDATALANES, ConRx);
    UicSet (Iface, PA_HSSERIES, PA_HS_MODE_B);
    UfsSetPmcTimeouts (Iface);
    Status = UfsChangePwrMode (Iface, (PWR_FASTAUTO << 4) | PWR_FASTAUTO, &Upmcrs, &Is);
    UfsLog (EFI_ERROR (Status) ? C_RED : C_YELLOW, "UFS4 PMC2 fallback HS-G1B FASTAUTO %r UPMCRS=%u", Status, Upmcrs);
  }

 #else
  (VOID)GearTx;
  (VOID)GearRx;
 #endif
}

STATIC
EFI_STATUS
KlimtUfsPreHce (
  VOID
  )
{
  UINT32      Pwr;
  UINT32      PhyPwr;
  UINT32      Cg0;
  UINT32      Cg1;
  UINT32      Ms;
  UINTN       Smc;
  UINTN       R0;
  UINTN       R1;
  EFI_STATUS  Status;

  UfsLog (
    C_CYAN, "UFS4 PREHCE HCE=%x IPV=%08x RC=%x",
    Rd (UFS_HCE), Rd (MTK_IP_VER), Rd (MTK_REFCLK_CTRL)
    );

  Pwr    = MmioRead32 (SPM_BASE + SPM_UFS0_PWR_CON);
  PhyPwr = MmioRead32 (SPM_BASE + SPM_UFS0_PHY_PWR_CON);
  if (!PwrOn (Pwr) || !PwrOn (PhyPwr)) {
    UfsLog (C_YELLOW, "UFS4 PWR OFF %08x/%08x -> MTCMOS SMC(0x200,1)", Pwr, PhyPwr);
    Smc    = MtkUfsSmc (UFS_MTK_SIP_MTCMOS_CTRL, 1);
    gBS->Stall (1000);
    Pwr    = MmioRead32 (SPM_BASE + SPM_UFS0_PWR_CON);
    PhyPwr = MmioRead32 (SPM_BASE + SPM_UFS0_PHY_PWR_CON);
    UfsLog (
      (PwrOn (Pwr) && PwrOn (PhyPwr)) ? C_GREEN : C_RED,
      "UFS4 MTCMOS a0=%lx -> %08x/%08x", (UINT64)Smc, Pwr, PhyPwr
      );
  }

  //
  // 8 個 UFS 時脈閘：寫 CLR 開（Linux 的 clk_prepare_enable 等效；UP3 實測交接時已全開）
  //
  Cg0 = MmioRead32 (UFSCFG_AO_BASE + UFSCFG_CG0_STA);
  Cg1 = MmioRead32 (UFSCFG_AO_BASE + UFSCFG_CG1_STA);
  MmioWrite32 (UFSCFG_AO_BASE + UFSCFG_CG0_CLR, UFS_CG0_ALL);
  MmioWrite32 (UFSCFG_AO_BASE + UFSCFG_CG1_CLR, UFS_CG1_ALL);
  gBS->Stall (10);

  //
  // 裝置 reset 在 HBA enable 之前（Linux ufshcd_init 的順序；UP3 證實不做 link 就起不來）
  //
  DeviceReset (&R0, &R1);

  Status = HceEnable (&Ms);
  UfsLog (
    EFI_ERROR (Status) ? C_RED : C_WHITE,
    "UFS4 CG %x/%x DEVRST %lx/%lx HCE%a%u ms XO=%x",
    Cg0, Cg1, (UINT64)R0, (UINT64)R1, EFI_ERROR (Status) ? " FAIL " : "+", Ms, Rd (MTK_XOUFS_CTRL)
    );

  mPreHceDone = !EFI_ERROR (Status);
  return EFI_ERROR (Status) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}

/**
  一次 link 嘗試：pre-link DME（ufs_mtk_link_startup_notify PRE）→ DME_LINKSTARTUP → 看 HCS.DP。
**/
STATIC
EFI_STATUS
LinkOnce (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface,
  IN UINTN                          Tag
  )
{
  EFI_STATUS         Status;
  EFI_STATUS         S1;
  EFI_STATUS         S2;
  EFI_STATUS         S3;
  UINT32             Ver;
  UINT32             Spc;
  UINT32             Hcs;
  UINT32             Is;
  BOOLEAN            Ok;
  EDKII_UIC_COMMAND  Cmd;

  UicGet (Iface, PA_LOCALVERINFO, &Ver);
  S1 = UicSet (Iface, VS_UNIPROPOWERDOWNCONTROL, 0);
  S2 = UicSet (Iface, PA_LOCAL_TX_LCC_ENABLE, 0);
  S3 = UicGet (Iface, VS_SAVEPOWERCONTROL, &Spc);
  if (!EFI_ERROR (S3)) {
    S3 = UicSet (Iface, VS_SAVEPOWERCONTROL, Spc & ~(UINT32)BIT6);
  }

  Cmd.Opcode = UIC_DME_LINKSTARTUP;
  Cmd.Arg1   = 0;
  Cmd.Arg2   = 0;
  Cmd.Arg3   = 0;
  Status     = Iface->UfsExecUicCommand (Iface, &Cmd);

  Hcs = Rd (UFS_HCS);
  Is  = Rd (UFS_IS);
  Ok  = (BOOLEAN)(!EFI_ERROR (Status) && ((Hcs & HCS_DP) != 0));
  if (Ok) {
    Wr (UFS_IS, Is);                                // 清掉先前失敗留下的 UE 等狀態（W1C）
    Rd (UFS_UECPA);                                 // Linux：link startup 後讀一次清 UECPA
  }

  UfsLog (
    Ok ? C_GREEN : C_YELLOW,
    "UFS4 L%u V%u %x%x%x SPC=%x LS=%a%x HCS=%08x IS=%08x",
    (UINT32)Tag, Ver,
    EFI_ERROR (S1) ? 1 : 0, EFI_ERROR (S2) ? 1 : 0, EFI_ERROR (S3) ? 1 : 0,
    Spc, (Status == EFI_TIMEOUT) ? "TO" : "", Cmd.Arg2 & 0xFF, Hcs, Is
    );
  return Ok ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

/**
  PreLinkStartup：UP3 的 link 迴圈（每輪 3 次；第二輪前做 SMC 裝置 reset）。
  第一次嘗試沿用 PreHce 剛做好的 HCE 狀態，之後每次重做 HceEnable。
**/
STATIC
EFI_STATUS
KlimtUfsPreLinkStartup (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface
  )
{
  UINTN       Round;
  UINTN       Try;
  UINT32      Ms;
  UINTN       R0;
  UINTN       R1;
  EFI_STATUS  Status;

  for (Round = 0; Round < UFS4_LINK_ROUNDS; Round++) {
    for (Try = 1; Try <= UFS4_LINK_TRIES; Try++) {
      if ((Round != 0) || (Try != 1) || !mPreHceDone) {
        Status = HceEnable (&Ms);
        if (EFI_ERROR (Status)) {
          UfsLog (C_RED, "UFS4 L%u HCE FAIL HCE=%x HCS=%08x", (UINT32)(Round * 10 + Try), Rd (UFS_HCE), Rd (UFS_HCS));
          continue;
        }
      }

      if (!EFI_ERROR (LinkOnce (Iface, Round * 10 + Try))) {
        return EFI_SUCCESS;
      }
    }

    if (Round + 1 < UFS4_LINK_ROUNDS) {
      DeviceReset (&R0, &R1);
      UfsLog (C_YELLOW, "UFS4 DEVRST again a0=%lx/%lx", (UINT64)R0, (UINT64)R1);
    }
  }

  UfsLog (
    C_RED, "UFS4 LINK FAIL UEC %x %x %x %x %x",
    Rd (UFS_UECPA), Rd (UFS_UECDL), Rd (UFS_UECN), Rd (UFS_UECT), Rd (UFS_UECDME)
    );
  return EFI_DEVICE_ERROR;
}

/**
  PostLinkStartup：此版 UfsPassThru 在 NOP＋fDeviceInit 之後才呼叫（與 Linux 做 PMC 的
  時機相同）→ UP5／UP6 在這裡切 HS，再印 link 狀態。
**/
STATIC
VOID
KlimtUfsDeviceReady (
  IN EDKII_UFS_HC_DRIVER_INTERFACE  *Iface
  )
{
  UINT32  PwrMode;
  UINT32  TxGear;
  UINT32  RxGear;
  UINT32  TxLanes;
  UINT32  RxLanes;

  KlimtUfsPmc (Iface);                               // UP5／UP6：切 HS

  UicGet (Iface, PA_PWRMODE, &PwrMode);
  UicGet (Iface, PA_TXGEAR, &TxGear);
  UicGet (Iface, PA_RXGEAR, &RxGear);
  UicGet (Iface, PA_ACTIVETXDATALANES, &TxLanes);
  UicGet (Iface, PA_ACTIVERXDATALANES, &RxLanes);
  UfsLog (
    C_GREEN, "UFS4 DEVICE READY PWR=%x G=%u/%u LN=%u/%u HCS=%08x",
    PwrMode, TxGear, RxGear, TxLanes, RxLanes, Rd (UFS_HCS)
    );
}

STATIC
EFI_STATUS
EFIAPI
KlimtUfsCallback (
  IN     EFI_HANDLE                            ControllerHandle,
  IN     EDKII_UFS_HC_PLATFORM_CALLBACK_PHASE  CallbackPhase,
  IN OUT VOID                                  *CallbackData
  )
{
  EDKII_UFS_HC_DRIVER_INTERFACE  *Iface;

  if ((mUfsHandle != NULL) && (ControllerHandle != mUfsHandle)) {
    return EFI_SUCCESS;                             // 不是我們的控制器
  }

  Iface = (EDKII_UFS_HC_DRIVER_INTERFACE *)CallbackData;

  switch (CallbackPhase) {
    case EdkiiUfsHcPreHce:
      return KlimtUfsPreHce ();

    case EdkiiUfsHcPostHce:
      return EFI_SUCCESS;

    case EdkiiUfsHcPreLinkStartup:
      if ((Iface == NULL) || (Iface->UfsExecUicCommand == NULL)) {
        UfsLog (C_RED, "UFS4 PRELINK: no UIC interface");
        return EFI_INVALID_PARAMETER;
      }

      return KlimtUfsPreLinkStartup (Iface);

    case EdkiiUfsHcPostLinkStartup:
      if ((Iface != NULL) && (Iface->UfsExecUicCommand != NULL)) {
        KlimtUfsDeviceReady (Iface);
      }

      return EFI_SUCCESS;                           // UfsPassThru 在此失敗會直接 return、不清資源

    default:
      return EFI_SUCCESS;
  }
}

// ---------------------------------------------------------------------------
//  GCD：替系統記憶體補 WC 能力
// ---------------------------------------------------------------------------
STATIC
VOID
AddWcCapability (
  OUT UINTN  *Done,
  OUT UINTN  *Total
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  *Map;
  UINTN                            Count;
  UINTN                            Index;

  *Done  = 0;
  *Total = 0;
  if (EFI_ERROR (gDS->GetMemorySpaceMap (&Count, &Map))) {
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    if (Map[Index].GcdMemoryType != EfiGcdMemoryTypeSystemMemory) {
      continue;
    }

    (*Total)++;
    if ((Map[Index].Capabilities & EFI_MEMORY_WC) != 0) {
      (*Done)++;
      continue;
    }

    if (!EFI_ERROR (
           gDS->SetMemorySpaceCapabilities (
                  Map[Index].BaseAddress,
                  Map[Index].Length,
                  Map[Index].Capabilities | EFI_MEMORY_WC
                  )
           ))
    {
      (*Done)++;
    }
  }

  FreePool (Map);
}

// ---------------------------------------------------------------------------
//  RTB 摘要：從 BlockIo／PartitionInfo／SimpleFileSystem 反推整條堆疊
// ---------------------------------------------------------------------------

/**
  回傳裝置路徑上 UFS 節點的 LUN（沒有 UFS 節點回 -1）與 HD 節點的分割區編號（沒有回 0）。
**/
STATIC
INTN
ParseUfsPath (
  IN  EFI_DEVICE_PATH_PROTOCOL  *Dp,
  OUT UINT32                    *PartNo
  )
{
  INTN  Lun;

  Lun     = -1;
  *PartNo = 0;
  while (!IsDevicePathEnd (Dp)) {
    if ((DevicePathType (Dp) == MESSAGING_DEVICE_PATH) &&
        (DevicePathSubType (Dp) == MSG_UFS_DP) &&
        (DevicePathNodeLength (Dp) >= sizeof (UFS_DEVICE_PATH)))
    {
      Lun = ((UFS_DEVICE_PATH *)Dp)->Lun;
    } else if ((DevicePathType (Dp) == MEDIA_DEVICE_PATH) &&
               (DevicePathSubType (Dp) == MEDIA_HARDDRIVE_DP) &&
               (DevicePathNodeLength (Dp) >= sizeof (HARDDRIVE_DEVICE_PATH)))
    {
      *PartNo = ((HARDDRIVE_DEVICE_PATH *)Dp)->PartitionNumber;
    }

    Dp = NextDevicePathNode (Dp);
  }

  return Lun;
}

STATIC
VOID
NameToAscii (
  OUT CHAR8         *Out,
  IN  CONST CHAR16  *In,
  IN  UINTN         Max
  )
{
  UINTN  Index;

  for (Index = 0; (Index + 1 < Max) && (In[Index] != 0); Index++) {
    Out[Index] = ((In[Index] >= 0x20) && (In[Index] < 0x7F)) ? (CHAR8)In[Index] : '?';
  }

  Out[Index] = '\0';
}

//
// 讀速實測（RTB 摘要後）：挑最大的 UFS 原始 LU（非分割區），先讀 1 MB；若 < 5 MB/s
// （代表還在 PWM）就停，否則讀滿 16 MB。計時用 ARM 通用計時器（CNTVCT／CNTFRQ）。
//
#ifndef KLIMT_UFS_HOST_MOCK
STATIC UINT64 UfsCnt (VOID) { UINT64 V; __asm__ volatile ("isb\n mrs %0, cntvct_el0" : "=r" (V)); return V; }
STATIC UINT64 UfsFrq (VOID) { UINT64 V; __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (V)); return V; }
#else
STATIC UINT64 UfsCnt (VOID);                     // 主機模型提供
STATIC UINT64 UfsFrq (VOID);
#endif

STATIC
BOOLEAN
IsUfsPath (
  IN EFI_DEVICE_PATH_PROTOCOL  *Dp
  )
{
  while (!IsDevicePathEnd (Dp)) {
    if ((DevicePathType (Dp) == MESSAGING_DEVICE_PATH) && (DevicePathSubType (Dp) == MSG_UFS_DP)) {
      return TRUE;
    }

    Dp = NextDevicePathNode (Dp);
  }

  return FALSE;
}

STATIC
VOID
KlimtUfsSpeedTest (
  VOID
  )
{
  EFI_STATUS             Status;
  EFI_HANDLE             *Handles;
  UINTN                  Count;
  UINTN                  Index;
  EFI_BLOCK_IO_PROTOCOL  *Bio;
  EFI_BLOCK_IO_PROTOCOL  *Best;
  EFI_DEVICE_PATH_PROTOCOL *Dp;
  UINT64                 BestBytes;
  UINT64                 Bytes;
  VOID                   *Buf;
  UINTN                  Chunk;
  UINTN                  Done;
  UINTN                  Want;
  EFI_LBA                Lba;
  UINT64                 T0;
  UINT64                 Ticks;
  UINT64                 Frq;
  UINT64                 Kbps;

  Best      = NULL;
  BestBytes = 0;
  Status    = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&Bio)) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiDevicePathProtocolGuid, (VOID **)&Dp)) ||
        Bio->Media->LogicalPartition || !Bio->Media->MediaPresent || !IsUfsPath (Dp))
    {
      continue;
    }

    Bytes = MultU64x32 (Bio->Media->LastBlock + 1, Bio->Media->BlockSize);
    if (Bytes > BestBytes) {
      BestBytes = Bytes;
      Best      = Bio;
    }
  }

  FreePool (Handles);
  if ((Best == NULL) || (Best->Media->BlockSize == 0) || (SIZE_1MB % Best->Media->BlockSize != 0)) {
    UfsLog (C_YELLOW, "UFS4 SPEED skip: no usable LU");
    return;
  }

  Buf = AllocatePages (EFI_SIZE_TO_PAGES (SIZE_1MB));
  if (Buf == NULL) {
    return;
  }

  Chunk = SIZE_1MB;
  Want  = 1;
  Done  = 0;
  Lba   = 0;
  Frq   = UfsFrq ();
  T0    = UfsCnt ();
  while (Done < Want) {
    Status = Best->ReadBlocks (Best, Best->Media->MediaId, Lba, Chunk, Buf);
    if (EFI_ERROR (Status)) {
      break;
    }

    Done++;
    Lba += Chunk / Best->Media->BlockSize;
    if ((Done == 1) && (Want == 1)) {
      Ticks = UfsCnt () - T0;
      //
      // 1 MB 花超過 200 ms（< 5 MB/s）就不再讀：代表還在 PWM，16 MB 會卡很久。
      //
      Want = ((Frq != 0) && (Ticks < Frq / 5)) ? 16 : 1;
    }
  }

  Ticks = UfsCnt () - T0;
  FreePages (Buf, EFI_SIZE_TO_PAGES (SIZE_1MB));
  if (EFI_ERROR (Status) || (Ticks == 0) || (Frq == 0)) {
    UfsLog (C_RED, "UFS4 SPEED read %r after %u MB", Status, (UINT32)Done);
    return;
  }

  Kbps = (UINT64)Done * 1024 * Frq / Ticks;            // KB/s
  UfsLog (C_GREEN, "UFS4 SPEED %u MB in %u us = %u.%u MB/s (LU %u MB)",
          (UINT32)Done, (UINT32)(Ticks * 1000000 / Frq),
          (UINT32)(Kbps / 1024), (UINT32)((Kbps % 1024) * 10 / 1024), (UINT32)RShiftU64 (BestBytes, 20));
}

STATIC
VOID
KlimtUfsSummary (
  VOID
  )
{
  EFI_STATUS                   Status;
  VOID                         *Tmp;
  BOOLEAN                      HasHc;
  BOOLEAN                      HasPt;
  EFI_HANDLE                   *Handles;
  UINTN                        Count;
  UINTN                        Index;
  EFI_BLOCK_IO_PROTOCOL        *BlockIo;
  EFI_DEVICE_PATH_PROTOCOL     *Dp;
  EFI_PARTITION_INFO_PROTOCOL  *PartInfo;
  INTN                         Lun;
  UINT32                       PartNo;
  UINTN                        Blk;
  UINTN                        Parts;
  UINTN                        FsAll;
  UINTN                        FsUfs;
  UINT64                       LuMib[UFS_LUN_MAX];
  BOOLEAN                      LuSeen[UFS_LUN_MAX];
  UINTN                        LuParts[UFS_LUN_MAX];
  CHAR8                        Names[3][14];
  INTN                         NameLun;
  INTN                         Best;
  CHAR8                        Line[LOG_LINE_MAX];
  UINTN                        Pos;

  HasHc = (BOOLEAN)!EFI_ERROR (gBS->HandleProtocol (mUfsHandle, &gEdkiiUfsHostControllerProtocolGuid, &Tmp));
  if (!HasHc) {
    //
    // BDS 沒 connect 到就自己來（遞迴，連 ScsiBus／ScsiDisk／Partition 一起）
    //
    Status = gBS->ConnectController (mUfsHandle, NULL, NULL, TRUE);
    UfsLog (C_YELLOW, "UFS4 not connected by BDS -> ConnectController %r", Status);
    HasHc = (BOOLEAN)!EFI_ERROR (gBS->HandleProtocol (mUfsHandle, &gEdkiiUfsHostControllerProtocolGuid, &Tmp));
  }

  HasPt = (BOOLEAN)!EFI_ERROR (gBS->HandleProtocol (mUfsHandle, &gEfiExtScsiPassThruProtocolGuid, &Tmp));

  ZeroMem (LuMib, sizeof (LuMib));
  ZeroMem (LuSeen, sizeof (LuSeen));
  ZeroMem (LuParts, sizeof (LuParts));
  ZeroMem (Names, sizeof (Names));
  NameLun = -1;
  Blk     = 0;
  Parts   = 0;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < Count; Index++) {
      if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiDevicePathProtocolGuid, (VOID **)&Dp)) ||
          EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)))
      {
        continue;
      }

      Lun = ParseUfsPath (Dp, &PartNo);
      if ((Lun < 0) || (Lun >= UFS_LUN_MAX)) {
        continue;
      }

      Blk++;
      if (!BlockIo->Media->LogicalPartition) {
        LuSeen[Lun] = TRUE;
        LuMib[Lun]  = RShiftU64 (MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize), 20);
        continue;
      }

      Parts++;
      LuParts[Lun]++;
      if ((PartNo >= 1) && (PartNo <= 3) &&
          !EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&PartInfo)) &&
          (PartInfo->Type == PARTITION_TYPE_GPT))
      {
        NameToAscii (Names[PartNo - 1], PartInfo->Info.Gpt.PartitionName, sizeof (Names[0]));
        NameLun = Lun;
      }
    }

    FreePool (Handles);
  }

  FsAll = 0;
  FsUfs = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < Count; Index++) {
      FsAll++;
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiDevicePathProtocolGuid, (VOID **)&Dp)) &&
          (ParseUfsPath (Dp, &PartNo) >= 0))
      {
        FsUfs++;
      }
    }

    FreePool (Handles);
  }

  UfsLog (
    (HasHc && HasPt && (Blk != 0)) ? C_GREEN : C_RED,
    "UFS4 STACK HC=%c PT=%c BLK=%u PART=%u FS=%u(UFS %u)",
    HasHc ? 'Y' : 'N', HasPt ? 'Y' : 'N', (UINT32)Blk, (UINT32)Parts, (UINT32)FsAll, (UINT32)FsUfs
    );

  Pos     = 0;
  Line[0] = '\0';
  Best    = -1;
  for (Index = 0; Index < UFS_LUN_MAX; Index++) {
    if (!LuSeen[Index]) {
      continue;
    }

    if ((Best < 0) || (LuMib[Index] > LuMib[Best])) {
      Best = (INTN)Index;
    }

    Pos += AsciiSPrint (Line + Pos, sizeof (Line) - Pos, "LU%u %luM ", (UINT32)Index, LuMib[Index]);
  }

  if (Best >= 0) {
    UfsLog (C_GREEN, "UFS4 %a", Line);
  }

  if (NameLun >= 0) {
    UfsLog (
      C_GREEN, "UFS4 LU%d PART n=%u: %a | %a | %a",
      (INT32)NameLun, (UINT32)LuParts[NameLun], Names[0], Names[1], Names[2]
      );
  } else if (Best >= 0) {
    UfsLog (C_YELLOW, "UFS4 LU%d PART n=%u (no GPT names)", (INT32)Best, (UINT32)LuParts[Best]);
  }

  KlimtUfsSpeedTest ();                              // UP5／UP6：讀速實測
}

STATIC
VOID
EFIAPI
OnSummaryTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  mSummaryEvent = NULL;
  if (KlimtQuietNow ()) {
    return;
  }

  KlimtUfsSummary ();
}

#define KLIMT_UFS_WIN_HANDOFF  2                  // v6.3：2＝現場交接（不重置，給 KlimtUfs.sys）；1＝v6.2 重置後停在 HCE=0（給 storufs）

#if KLIMT_UFS_WIN_HANDOFF
STATIC EFI_EVENT  mEbsEvent = NULL;

/**
  v6.2：ExitBootServices — 讓 Windows storufs 接手一顆「剛做完 MTK 裝置重置、主控停在 HCE=0、廠商暫存器已設」的 UFS。
  storufs 只會 HCE=1＋DME_LINKSTARTUP；SMC 裝置重置與 MTK 廠商暫存器它不會做。只用 SMC、MMIO 與 Stall，不配置記憶體。
**/
STATIC
VOID
EFIAPI
OnUfsExitBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
#if KLIMT_UFS_WIN_HANDOFF == 2
  UINTN  t;

  for (t = 0; t < 1000; t++) {                      // 最多 100 ms：等 UEFI 自己的請求全部完成
    if ((Rd (UFS_UTRLDBR) == 0) && (Rd (UFS_UTMRLDBR) == 0)) {
      break;
    }

    gBS->Stall (100);
  }

  Wr (UFS_IE, 0);                                   // 不留中斷給 Windows 的驅動
  Wr (UFS_IS, Rd (UFS_IS));                         // 清狀態（W1C）
  Wr (UFS_UTRIACR, 0);                              // 不用中斷聚合
  Wr (UFS_UTRLRSR, 0);                              // 停清單；KlimtUfs.sys 換基址後再 RSR=1
  Wr (UFS_UTMRLRSR, 0);
  UfsLog (((Rd (UFS_HCE) & BIT0) != 0) && ((Rd (UFS_HCS) & 0x0F) == 0x0F) ? C_CYAN : C_RED,
          "UFS4 EBS live handoff: HCE=%u HCS=%08x DBR=%x/%x wait=%ums (KlimtUfs takes over, no reset)",
          Rd (UFS_HCE) & BIT0, Rd (UFS_HCS), Rd (UFS_UTRLDBR), Rd (UFS_UTMRLDBR), (UINT32)(t / 10));
#else
  UINTN  R0;
  UINTN  R1;

  DeviceReset (&R0, &R1);                           // SMC 2,0 → HCE=0 → 15 µs → SMC 2,1 → 15 ms
  VendorPreHce ();                                  // HostReset＋0x140／0x160，停在 HCE=0
  UfsLog (((R0 == 0) && (R1 == 0)) ? C_CYAN : C_RED, "UFS4 EBS handoff: DEVRST %lx/%lx HCE=%u (storufs takes over)", R0, R1,
          Rd (UFS_HCE) & BIT0);
#endif
}
#endif

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);                          // 只處理第一次 ReadyToBoot
  mRtbEvent = NULL;

  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnSummaryTimer, NULL, &mSummaryEvent)) &&
      EFI_ERROR (gBS->SetTimer (mSummaryEvent, TimerRelative, UFS4_SUMMARY_DELAY_100NS)))
  {
    gBS->CloseEvent (mSummaryEvent);                // v6.1：計時器沒起來就不留事件
    mSummaryEvent = NULL;
  }
}

// ---------------------------------------------------------------------------
//  進入點
// ---------------------------------------------------------------------------
EFI_STATUS
EFIAPI
KlimtUfsDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINTN       WcDone;
  UINTN       WcTotal;

  KlimtQuietInit ();
  AddWcCapability (&WcDone, &WcTotal);

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mPlatformHandle,
                  &gEdkiiUfsHcPlatformProtocolGuid,
                  &mUfsHcPlatform,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    UfsLog (C_RED, "UFS4 DRV platform protocol %r", Status);
    return Status;
  }

  Status = RegisterNonDiscoverableMmioDevice (
             NonDiscoverableDeviceTypeUfs,
             NonDiscoverableDeviceDmaTypeNonCoherent,
             NULL,
             &mUfsHandle,
             1,
             (UINTN)UFS_BASE,
             (UINTN)UFS_MMIO_SIZE
             );

  UfsLog (
    (!EFI_ERROR (Status) && (WcDone == WcTotal)) ? C_CYAN : C_RED,
    "UFS4 DRV V6.2 GCD-WC %u/%u REG %r handoff=%u",
    (UINT32)WcDone, (UINT32)WcTotal, Status, (UINT32)KLIMT_UFS_WIN_HANDOFF
    );
  if (EFI_ERROR (Status)) {
    gBS->UninstallMultipleProtocolInterfaces (mPlatformHandle, &gEdkiiUfsHcPlatformProtocolGuid, &mUfsHcPlatform, NULL);
    return Status;
  }

#if KLIMT_UFS_WIN_HANDOFF
  (VOID)gBS->CreateEvent (EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, OnUfsExitBoot, NULL, &mEbsEvent);   // v6.2
#endif

  (VOID)gBS->CreateEventEx (                        // v6.1：失敗只少了 RTB 摘要（診斷用），不影響 UFS 功能
         EVT_NOTIFY_SIGNAL,
         TPL_CALLBACK,
         OnReadyToBoot,
         NULL,
         &gEfiEventReadyToBootGuid,
         &mRtbEvent
         );
  return EFI_SUCCESS;
}
