/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtMdProbeDxe v0.8（2026-11-26）——M2f：回應 RPC 0x4014 AMMS_DRDI_CONTROL（從 modem 分割區複製 DRDI），解碼 MD 例外。
  v0.7 實機（md7_log.txt）：DTSI 回 7 之後 MD 送 0x4014（188 B，init：cmd 1 seq 1 ver 3 total 10），v0.7 回 FS_NO_OP →
  MD 進例外（CCIF D2H ch16 EXCEPTION_INIT，MDSS_DBG 例外總覽 MCU 為肇事核），沒有 HS2。
  0x4014 是 userspace RPC，Android 由 /vendor/bin/ccci_rpcd（閉源 v2.00）處理；逆向結果：
    * 啟動時 find_image_from_pt("md1drdi")：依序開 /dev/block/by-name/modem<slot>、md1img<slot>，走 MD 映像標頭鏈
      （magic 0x58881688、+4 dsize、+8 name[32]、+0x34 hdr_size、+0x40 img_list_end、+0x44 align；
       下一個＝目前＋hdr_size＋對齊後 dsize，magic 不對再加 sec_padding＝(4K 對齊餘數)＋0x100 重試），資料在標頭後 0x200；
      mmap /dev/ccci_rpc＝MD_DRDI smem（id 41，0xEE128000，64 KB）
    * cmd 1 init：ver 須 3、total ≤15、每組 start+size ≤ drdi 大小 → out {0, seq, 0, 0, 3, 0, 0}，ret 0
    * cmd 2 copy：每組 {src, dst, len}（間隔 12 B）→ lseek(drdi_off＋src) read 進 smem＋dst → out {0, seq, .., [4]=last?0:0xFF}
    * 回覆＝op|0xFFFF0000、2 個參數：[4]{ret}、[8]{out}；0x4015 SAVE_MD_CAPID 會寫 para 分割區（這裡不寫，只回成功）、
      0x400F SYS_PROPERTY 回空字串、0x4010 SAR 回 0
  v0.8 新增：DR（RTB、放行前）從 GPT 分割區 modem_a／modem_b（再試 md1img_a／_b）唯讀找 md1drdi，優先 md1rom 大小＝LK tag md1img；
    RPC 0x4014／0x4015／0x400F／0x4010 依上；未知 RPC 參數完整傾印；FS（ch 14）封包記錄前 6 個（不回）；
    CCIF ch16 EXCEPTION_INIT → 等 300 ms → 解碼 MDSS_DBG 例外總覽（核名、assert 檔名/行號或 fatal pc/lr）後結束；
    服務 12 s，HS2 後再看 3 s。只寫 MD_DRDI smem 64 KB；分割區全唯讀；NVRAM 不碰。
  ——以下為 v0.7 說明——
  KlimtMdProbeDxe v0.7（2026-11-26）——M2e：CCIF ring 收發＋RPC 服務，等 HS2。
  v0.6 實機（md6_log.txt）：HS1 t+150 ms 到（tail 0x49434343 於 +0x54），runtime replay 0 mismatch，送出後 t+50 ms
  RCHNUM bit1（D2H_RINGQ1）、q01 rx write 0→0x70（一個 112 B 封包＝RPC 請求，佇列 1＝CCCI_RPC），MDCCCI_DBG 出現 'CCCI''GBDE'；
  6 s 內沒有 HS2（boot_status 仍 0x544300F1／0x193）——MD 在等 RPC 回覆。
  v0.7 S7（取代 v0.6 的被動觀察）：送出 runtime data 後跑 10 s 服務迴圈（每 5 ms）：
    * RCHNUM 有位元就 ACK；16 組 normal ring 的 rx（MD→AP）有資料就照 ccci_ringbuf 格式解封包：
      [0xAABBAABB][len][ccci_header＋payload，補到 8 B][0xCCDDEEFF×2]，印 ccci_header 與 payload 前 32 B，推進 rx read
    * channel 32（CCCI_RPC_RX）：照 port_rpc.c rpc_msg_handler 回覆（op_id|=0xFFFF0000、channel 33、data[1]=長度、
      seq/assert 照 ccci_md_inc_tx_seq_num）：
        0x4002 GET_GPIO_NUM → 真機答案表（GPIO_SIM1_HOT_PLUG 44、SIM2_HOT_PLUG 45、SIM1_SIO 136、SIM1_SCLK 134、
               SIM1_SRST 135、SIM2_SIO 133、SIM2_SCLK 131、SIM2_SRST 132；其他名稱 → FS_FUNC_FAIL -5）
        0x400E DTSI_QUERY → md_attr_node：mediatek,md_drdi_rf_set_idx＝7，其他 → 0x0F 填滿（＝真機 0xf0f0f0f）
        其他 op → FS_NO_OP（-1），同 kernel default
      回覆寫進同佇列 tx ring（AP→MD），再發 CCIF H2D_RINGQ1（BUSY/TCHNUM＝1）
    * channel 0（CCCI_CONTROL_RX）data0=0、data1=0 ＝ **HS2** → 標記成功，之後再看 1 s 收工
    * 其他 channel：只記錄
  ——以下為 v0.6 說明——
  KlimtMdProbeDxe v0.6（2026-11-26）——M2d：回應 HS1（runtime data），看 MD 接下來送什麼。
  v0.5 實機（md5_log.txt）：電源循環後 let_md_go 回 0/0/slave 1，t+100 ms boot_status 0x544300F1／0x193，
  t+200 ms CCIF AP RCHNUM bit15（D2H_SRAM）＝HS1，SRAM＝ccci_header（FFFFFFFF 0 0 5555FFFF）＋md_query_ap_feature。
  真機（dmesg）：HS1 7.340 → prepare_runtime_data（AP runtime data 寫進 SMEM RAW_RUNTIME_DATA，MD 端 0x4001E800／0x800）
  → send runtime data（SRAM up_header＋ap_query_md_feature_v2_1，CCIF H2D_SRAM 通道 15）→ MD 經 ccci_rpc 問 GPIO 名稱、
  DT 值（7.348～7.675）→ 7.972 HS2（control message 0x0,0x0）→ READY。
  v0.6 S6：
    a. 輪詢 AP RCHNUM bit15 最多 2 s；讀 SRAM 0x000～0x0EF（dl_header＋md_query_ap_feature）全印；寫 ACK（RCHNUM 低 16 位）
    b. 檢查 header reserved＝0x5555FFFF、head/tail＝0x49434343
    c. AP runtime data＝**真機 ccci_dump 原樣重放**（0x37C B、64 個 feature 項；klimt_ccci_20261126-165007）；
       重放前逐項比對（kernel 規則）：MD 0／2 → 重放須相同；1 → 重放須 0；3／4 → 重放須 1 或 2；任一不符就不送
       （md5 抓到的前 44 個 feature 已在容器對過：全部相容）
    d. 寫 RAW_RUNTIME_DATA（id 14，前 0x800：重放＋補 0）；SRAM 0xF0 up_header＝{0, 0xAC, CCCI_CONTROL_TX=1, 0x5555FFFF}；
       SRAM 0x100 ap_query_md_feature_v2_1（head/tail 0x43434349、feature[1]＝0x10、share 2、ap 0x4001E800/0x800、
       md 0x4001F000/0x800、NC MPU 0x40000000/0x138000、C MPU 0x42000000/0x2160000）；BUSY 第 15 位沒忙才送：
       寫 BUSY＝1<<15、TCHNUM＝15
    e. 觀察 6 s：boot_status、RCHNUM（記下後 ACK）、16 組 normal ring rx/tx 指標變化，有新 rx 資料就印前 48 B
  ——以下為 v0.5 說明——
  KlimtMdProbeDxe v0.5（2026-11-26）——M2c：照 Android 真機 ccci_dump／dmesg 補上「先關 MD 再開 MD」的電源循環。
  真機（klimt_ccci_20261126-165007）md_start_platform：BROM PASS、flag 全 1、boot_status 0x544300F0／0x287（＝我們看到的
  LK 交接狀態）→ **md_cd_power_off**（vmodem 降到 vsram 750 mV、SMC MD_EMI_BUS_SET、MTCMOS OFF＝IFR 匯流排保護＋清 PWR_ON
  ＋EXTB_ISO=3 → PWR_CON 0x02000009、等 4 ms、SMC FLIGHT_MODE_SET(1)、cksys clk_mode |= 0x300）→ power_on（vdigrf 0.7 V、
  clk_mode=0、FLIGHT_MODE_SET(0)、MTCMOS ON → PWR_CON 0x4200000D／EXTB_ISO 0、MD_EMI_BUS_CLEAR、DPSW＋vmodem 0.8 V）→
  let_md_go 回 boot_status 0/0、slave 1 → 約 140 ms 後 HS1（prepare_runtime_data）。md3／md4 少了中間的 OFF→ON，MD 停在 F0。
  v0.5 S4 改為完整電源循環（scpsys_md_power_off／on，mtk-scpsys.c；MD 網域 bp_table：IFR 0x1002C000
  set 0x4／clr 0x8／en 0x0／sta 0xC mask BIT29，set 0x24／clr 0x28／en 0x20／sta 0x2C mask BIT0；開時反序解除；
  MTK_SCPD_REMOVE_MD_RSTB＝不動 RST_B；無 SRAM 位元；ACK 只看 b30）。任何一步逾時：盡量把 MD 開回去並停止（不放行）。
  ——以下為 v0.4 說明——
  KlimtMdProbeDxe v0.4（2026-11-26）——M2b：補上 kernel power_on 的 DPSW 路徑（v0.3 刻意略過的部分）。
  v0.3 實機（md3_log.txt）：S1～S5 全部執行、無當機；let_md_go 回 a0=0、a3（boot_slave）=1，但 5 s 內 boot_status 一直是
  0x544300F0（status_1 在放行前已從 0x287 變 0x285）、CCIF 全 0、SRAM 沒有 MD 開機 trace、MDSS/MDCCCI 全 0 → MD 核心沒在跑。
  DPSW 暫存器 0x21AC0A00 讀到 0x1CC30029（kernel 會先寫 0）。推定缺 DPSW 設定與 Vmodem 0.8 V。
  v0.4 新增（DT power-flow-config 0x10＝MD_DPSW_SETTING 路徑，照 md_sys1_platform.c）：
    P0  MT6363（SPMI 0x1C01A000、SID 4）唯讀：chip id 0x08～0x0B、VBUCK5(vdigrf)/VBUCK6(vmodem) EN 0x240 b5/b6、
        VOSEL 0x251/0x252（buck：mV＝VOSEL×6.25）、WDTDBG 0x1431/0x1432、OP_EN 0x170D/0x178D、VSRAM_MDFE EN 0x243 b5、VOSEL 0x259
    S4a md1_dpsw_pmic_setting_on：VBUCK5 VOSEL＝0x70（0.700 V）
    S4d md_cd_dpsw_setting（EMI bus clear 之後）：0x21AC0000 +0xA00=0、+0x300C=1、+0x300C=0、+0xA20=0、+0x302C=0x341、
        +0xA04=1 → VBUCK6 VOSEL＝0x80（0.800 V）→ 等 100 µs → 讀回 0xA00、WDTDBG
    PMIC 寫入閘門：chip id 某一 byte＝0x63、兩個 buck 都已致能、現值在 0x60～0x98（0.60～0.95 V）、目標與現值差 ≤0x20；
        任一不符 → PMIC 與 DPSW 寫入全部跳過（照 v0.3 走）。SPMI 寫只允許 0x251／0x252 兩個位址（白名單），寫後讀回核對。
    觀察迴圈另外盯 CCIF SRAM 第一個字（MD 開機 trace），有變就印。
  ——以下為 v0.3 說明——
  KlimtMdProbeDxe v0.3（2026-11-26）——klimt（小米 15T Pro／MT6991）蜂巢數據機 M2a：**第一個會寫硬體的版本**。
  照 Android kernel（MiCode bsp-dali-v-oss eccci）的 fsm_routine_start → md_cd_start 順序，把 LK 停在
  boot_status 0x544300F0 的 MD 放行，然後在 UEFI 裡觀察 5 秒，不回應 HS1（M2b 才做）。觀察完 MD 繼續跑（使用者選 A）。

  前情（md1／md2 實機）：LK 已載 MD（modem_info_v2 ld_flag 1、27 tag）、MD1 電源域 ON（PWR_CON 0x4200000D）、
  CHECK_DONE a0=0（BROM PASS）、boot_status 0x544300F0／0x287 不動、CCIF 暫存器全 0、smem／CCIF SRAM 為未初始化殘值。

  v0.3 流程（MD8，RTB 回呼內同步；每個寫入或 SMC 前先印 '>'）：
    前置檢查（任一不符就整段不做，只印原因）：modem_info_v2 ld_flag b0=1、tag 解析成功、PWR_CON ON、
      boot_status_0==0x544300F0、CHECK_DONE a0==0、CCISM_MCU／CCISM_MCU_EXP／MDSS_DBG 三區存在且大小足夠、
      所有要寫的 smem 區都落在 DT 保留區 ap_md_nc_smem／ap_md_c_smem 範圍內
    S1  SMC CCIF_CLK_REQUEST（x1=14）
    S2  清 smem（kernel ccci_md_clear_smem first_boot：ap_md_mem.c 表中沒有 SMF_NCLR_FIRST 的 id 整塊清 0；
        id→區域照 LK tag nc/c_smem_layout，重複 id 取最後一筆＝kernel s_smem_hash_tbl 行為）；
        smem 以 CpuArch SetMemoryAttributes(WC＝Normal-NC) 逐區映射（不映射 NO_MAP 的 MD_CONSYS）
    S3  CCIF 啟動（kernel ccif_start）：CCISM_MCU 清 0 並建 16 組 ring buffer（rx/tx 大小照 up_98 表）、
        CCISM_MCU_EXP 清 0 並建 16 組例外 ring（up_95 表）；AP CCIF SRAM 0x200 清 0；
        hw reset ver 2＝0x14461000+0xF40／+0xF44 寫 1<<0；AP／MD SRAM 清 0；AP SRAM 尾 12 B＝0x7274626E、
        MDSS_DBG MD 端位址（0x40000000+md_offset）、大小
    S4  power_on 後半（DT power-flow-config 0x10）：SMC MD_FLIGHT_MODE_SET(7, 0)；cksys 0x10000000+0 清 b8/b9
        （md1_clk_mod，已清就不寫）；SMC MD_EMI_BUS_CLEAR(17)；讀 MD 端 DPSW 0x21AC0A00（只讀，DPSW 寫入與
        MT6363 vmodem 0.8 V／vdigrf 0.7 V 這版不做——LK 已經走過 MD_LK_SET_DPSW）
    S5  SMC MD_POWER_CONFIG／MD_KERNEL_BOOT_UP(0)＝let_md_go
    S6  觀察 5 s：每 100 ms 查 BOOT_STATUS 與 CCIF AP RCHNUM，有變化就印；1 s／5 s 印 AP SRAM 前 64 B（MD 開機 trace）、
        尾 16 B、CCIF 暫存器、ring 0 控制字、MDSS_DBG／MDCCCI_DBG 前 32 B、各 rx ring write 指標非 0 的佇列
  不碰：NVRAM（nvdata／nvram／protect／persist／proinfo）、PMIC、MD 映像區、DPMAIF、GIC。
  ——v0.2 說明（唯讀部分沿用）——
  MD0 FDT、MD1 tag 複製、MD3 SMC 查詢、MD4 SPM（只等 PWR_ACK＝ON）、MD5 CCIF 讀取同 v0.2；v0.2 的 MD2／MD6 傾印拿掉。
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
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
#include <Protocol/PartitionInfo.h>
#include <Protocol/KlimtDiag.h>

#define MD_PROBE_VER      "0.8"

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
#define PWR_ON_2ND        BIT3
#define PWR_CLK_DIS       BIT4
#define PWR_ACK           BIT30
#define PWR_ACK_2ND       BIT31

#define CCIF_AP_BASE      0x142C0000UL
#define CCIF_MD_BASE      0x142C1000UL
#define CCIF_3RD_BASE     0x14461000UL
#define CCIF_SRAM_OFS     0x100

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
STATIC EFI_EVENT        mRtbEvent      = NULL;
STATIC BOOLEAN          mRan           = FALSE;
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
  CHAR8    Buf[96];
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

// ======================================================================
//  共用小工具
// ======================================================================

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

// ======================================================================
//  MD0：FDT
// ======================================================================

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

// ======================================================================
//  MD1：LK tag 區
// ======================================================================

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

// ======================================================================
//  MD3：SMC 查詢
// ======================================================================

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
  MicroSecondDelay (200000);
  Md3Smc (PC_BOOT_STATUS, "BOOT_STATUS again");
  Md3Smc (PC_CHECK_DONE, "CHECK_DONE");
  Md3Smc (PC_CHECK_FLAG, "CHECK_FLAG");
}

// ======================================================================
//  MD4：SPM MD1 電源
// ======================================================================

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

// ======================================================================
//  MD5：CCIF（只在 MD 有電時）
// ======================================================================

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


// ======================================================================
//  MD6：tag 解碼（全部只讀 RAM 副本 mTagBuf）
// ======================================================================

#pragma pack(1)
typedef struct {
  UINT32    Offset;
  UINT32    Size;
  UINT32    InfFlag;
  UINT32    AttrFlag;
  UINT64    ApPhy;
} MD_MEM_BLK;                   // ccci_util_md_mem.c struct md_mem_blk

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

typedef struct {
  UINT32    ApOffset;
  UINT32    MdOffset;
  UINT32    Size;
  UINT32    Id;
} NC_SMEM_UPDATE;               // struct nc_smem_update_node
#pragma pack()

STATIC_ASSERT (sizeof (MD_MEM_BLK) == 24, "md_mem_blk");
STATIC_ASSERT (sizeof (RT_SMEM_REGION) == 40, "rt_smem_region_lk_fmt");
STATIC_ASSERT (sizeof (NC_SMEM_UPDATE) == 16, "nc_smem_update_node");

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

// ======================================================================
//  MD8：放行 MD（M2a）
// ======================================================================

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

#define ID_DBM                 0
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


// ---------- DRDI 來源（v0.8）：照 ccci_rpcd＋libccci_util find_image_from_pt，從 modem_<slot> 分割區找 md1drdi ----------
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
STATIC SMEM_REG               mDrdiSmem;
STATIC UINT32                 mAmmsTotal  = 0;      // init 指令給的 total_num
STATIC INT32                  mAmmsState  = -1;     // rpcd 的 copy state：-1 未複製／0 已複製（非最後）／1 完成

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
        mDrdiBio  = Bio;
        mDrdiOff  = Off;
        mDrdiSize = Size;
        mDrdiOk   = TRUE;
        break;
      }

      if (FbBio == NULL) {
        FbBio  = Bio;
        FbOff  = Off;
        FbSize = Size;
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

  Log (C_WHITE, "  AMMS copy seq %u last %u total %u", In[1], In[4], mAmmsTotal);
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

    mAmmsState = (In[4] == 1) ? 1 : 0;
    Log (C_GREEN, "    copy set %2u drdi+%06x -> smem+%05x len %05x ok", i, S, D, L);
  }

  Barrier ();
  FreePool (Tmp);
  Out[0] = (mAmmsState == -1) ? 0xFF : 0;
  return 0;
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
#define RPC_RESP_ID         0xFFFF0000U
#define RPC_MAX_PKT         2048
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
  Free = (Rd > Wr) ? (Rd - Wr - 1) : (TxLen - Wr - 1 + Rd);
  if (Need >= Free) {
    Log (C_RED, "  TX q%u full need %x free %x", Q, Need, Free);
    return FALSE;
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
    Log (C_YELLOW, "  TX q%u CCIF ch busy (data queued)", Q);
    return TRUE;
  }

  MmioWrite32 (CCIF_AP_BASE + CCIF_BUSY, 1u << Q);
  MmioWrite32 (CCIF_AP_BASE + CCIF_TCHNUM, Q);
  return TRUE;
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
    ParamDump (0, Pp[0], Pl[0]);
    V = (UINT32)AmmsCtl (Pp[0], Am);
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), V);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 8);
    CopyMem (mResp + Out + 4, Am, 8);
    Out += 12;
    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    Log (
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
    // QUERY_AP_SYS_PROPERTY：rpcd property_get(key, value, NULL) → 參數 0＝長度、參數 1＝值字串含 NUL；這裡一律「未設定」
    k = (Pl[0] < sizeof (Nm) - 1) ? Pl[0] : (UINT32)(sizeof (Nm) - 1);
    CopyMem (Nm, Pp[0], k);
    Nm[k] = 0;
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 4);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), 0);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + Out), 1);
    WriteUnaligned32 ((UINT32 *)(mResp + Out + 4), 0);
    Out += 8;
    WriteUnaligned32 ((UINT32 *)(mResp + 20), 2);
    Log (C_YELLOW, "  RPC SYS_PROPERTY <%a> -> \"\" (0)", Nm);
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

  for (Guard = 0; Guard < 32; Guard++) {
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

    if (Ch == CH_FS_RX) {
      mFsPkts++;
      if ((mFsPkts <= 6) && (N > 48)) {        // 檔案服務（M3）：先只記錄，不回
        ParamDump (9, mPkt + 48, (N - 48 < 96) ? N - 48 : 96);
      }
    }

    if (Ch == CH_RPC_RX) {
      RpcServe (Ccism, Q, mPkt, N);
    } else if ((Ch == CH_CONTROL_RX) && (ReadUnaligned32 ((UINT32 *)mPkt) == 0) &&
               (ReadUnaligned32 ((UINT32 *)(mPkt + 4)) == 0))
    {
      mHs2 = TRUE;
      Log (C_GREEN, "  *** HS2 received (control 0,0) -> MD READY ***");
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

/**
  MD 例外總覽解碼（mdee_dumper_v6.h ex_overview_t，在 MDSS_DBG 開頭）：
  +0 verno、+4 core_num、+8 main_reson[5]{name[11], is_offender}、+0x44 ex_brief_maininfo_v6
  {u16 ex_type; u8 e_type_format; u8 maincontent_type(0 assert／1 fatal／2 custom); u8 elm; u8 vpe; u8 tc; u8 pad;
   +0x4C union: assert{filepath[256], line, p1, p2, p3, lr}／fatal{code1..3, offender[8], 4×u8, pad[4], status, sp, pc, lr, addr, cause}}
**/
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

STATIC
VOID
Md8Serve (
  IN CONST SMEM_REG  *Ccism,
  IN CONST SMEM_REG  *Mdss
  )
{
  UINT32  t;
  UINT32  i;
  UINT32  Off;
  UINT32  Rch;
  UINT32  S0;
  UINT32  S1;
  UINT32  P0;
  UINT32  P1;
  UINT32  Hs2At;

  Log (C_CYAN, "MD S7 ring/RPC service up to 12 s");
  BootStatus (&P0, &P1);
  Hs2At = 0;
  for (t = 0; t < 2400; t++) {        // 2400 × 5 ms
    Rch = MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM);
    if (Rch != 0) {
      MmioWrite32 (CCIF_AP_BASE + CCIF_ACK, Rch & 0xFFFF);
    }

    if ((Rch & 0xFFFF7F00U) != 0) {   // 佇列 0～7 與 SRAM 15 以外的通道（16＝EXCEPTION_INIT …）
      Log (C_RED, "  t+%4u CCIF rch %x (non-queue channel)", t * 5, Rch);
    }

    if ((Rch & BIT16) != 0) {
      mMdEx = TRUE;
      Log (C_RED, "  t+%4u *** MD EXCEPTION_INIT (D2H ch16) ***", t * 5);
      MicroSecondDelay (300000);
      MdExDecode (Mdss);
      break;
    }

    Off = 0;
    for (i = 0; i < QUEUE_NUM; i++) {
      RingServeQ (Ccism, i, (UINTN)(Ccism->ApPhy + Off), t * 5);
      Off += RBF_CTL_LEN + mRxQ98[i] + mTxQ98[i];
    }

    if ((t % 20) == 0) {
      BootStatus (&S0, &S1);
      if ((S0 != P0) || (S1 != P1)) {
        Log (C_WHITE, "  t+%4u boot %08x %x", t * 5, S0, S1);
        P0 = S0;
        P1 = S1;
      }
    }

    if (mHs2 && (Hs2At == 0)) {
      Hs2At = t;
    }

    if (mHs2 && (t > Hs2At + 600)) {    // HS2 之後再看 3 s（看 FS 請求）
      break;
    }

    MicroSecondDelay (5000);
  }

  Log (
    mHs2 ? C_GREEN : C_YELLOW,
    "MD S7 RESULT hs2 %u ex %u rx %u rpc %u fs %u amms %d boot %08x %x",
    mHs2,
    mMdEx,
    mRxPkts,
    mRpcAnswered,
    mFsPkts,
    mAmmsState,
    P0,
    P1
    );
}

/** 觀察用傾印。 **/
STATIC
VOID
Md8Dump (
  IN CONST CHAR8     *When,
  IN CONST SMEM_REG  *Ccism,
  IN CONST SMEM_REG  *Mdss,
  IN CONST SMEM_REG  *Mdcc
  )
{
  UINT8   Buf[16];
  CHAR8   H[48];
  UINT32  i;
  UINT32  j;
  UINT32  Off;
  UINT32  Len;
  UINTN   B;

  Log (C_CYAN, "  -- dump @%a --", When);
  Log (
    C_WHITE,
    "  ccif ap con %x busy %x start %x",
    MmioRead32 (CCIF_AP_BASE + 0x00),
    MmioRead32 (CCIF_AP_BASE + 0x04),
    MmioRead32 (CCIF_AP_BASE + 0x08)
    );
  Log (
    C_WHITE,
    "  ccif ap tch %x rch %x ack %x",
    MmioRead32 (CCIF_AP_BASE + 0x0C),
    MmioRead32 (CCIF_AP_BASE + 0x10),
    MmioRead32 (CCIF_AP_BASE + 0x14)
    );
  Log (
    C_WHITE,
    "  ccif md con %x busy %x start %x",
    MmioRead32 (CCIF_MD_BASE + 0x00),
    MmioRead32 (CCIF_MD_BASE + 0x04),
    MmioRead32 (CCIF_MD_BASE + 0x08)
    );
  Log (
    C_WHITE,
    "  ccif md tch %x rch %x ack %x",
    MmioRead32 (CCIF_MD_BASE + 0x0C),
    MmioRead32 (CCIF_MD_BASE + 0x10),
    MmioRead32 (CCIF_MD_BASE + 0x14)
    );
  for (j = 0; j < 64; j += 16) {
    for (i = 0; i < 16; i += 4) {
      *(UINT32 *)(Buf + i) = MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + j + i);
    }

    Hex (H, sizeof (H), Buf, 16);
    Log (C_WHITE, "  sram+%02x %a", j, H);
  }

  for (i = 0; i < 16; i += 4) {
    *(UINT32 *)(Buf + i) = MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + CCIF_SRAM_SIZE - 16 + i);
  }

  Hex (H, sizeof (H), Buf, 16);
  Log (C_WHITE, "  sram+1f0 %a", H);

  // 各佇列 ring 控制字（只印有動靜的）
  Off = 0;
  for (i = 0; i < QUEUE_NUM; i++) {
    Len = RBF_CTL_LEN + mRxQ98[i] + mTxQ98[i];
    B   = (UINTN)(Ccism->ApPhy + Off);
    if ((i == 0) || (MmioRead32 (B + 8) != 0) || (MmioRead32 (B + 12) != 0) || (MmioRead32 (B + 20) != 0) ||
        (MmioRead32 (B + 24) != 0) || (MmioRead32 (B) != RBF_HEADER))
    {
      Log (
        C_WHITE,
        "  q%02u hdr %x rx r%x w%x l%x tx r%x w%x l%x",
        i,
        MmioRead32 (B),
        MmioRead32 (B + 8),
        MmioRead32 (B + 12),
        MmioRead32 (B + 16),
        MmioRead32 (B + 20),
        MmioRead32 (B + 24),
        MmioRead32 (B + 28)
        );
    }

    Off += Len;
  }

  for (j = 0; j < 32; j += 16) {
    for (i = 0; i < 16; i += 4) {
      *(UINT32 *)(Buf + i) = MmioRead32 ((UINTN)Mdss->ApPhy + j + i);
    }

    Hex (H, sizeof (H), Buf, 16);
    Log (C_WHITE, "  mdss+%02x %a", j, H);
  }

  for (j = 0; j < 32; j += 16) {
    for (i = 0; i < 16; i += 4) {
      *(UINT32 *)(Buf + i) = MmioRead32 ((UINTN)Mdcc->ApPhy + j + i);
    }

    Hex (H, sizeof (H), Buf, 16);
    Log (C_WHITE, "  mdcc+%02x %a", j, H);
  }
}

STATIC
VOID
Md8Boot (
  VOID
  )
{
  SMEM_REG      Ccism;
  SMEM_REG      Exp;
  SMEM_REG      Mdss;
  SMEM_REG      Mdcc;
  SMEM_REG      R;
  ARM_SMC_ARGS  A;
  UINT32        S0;
  UINT32        S1;
  UINT32        P0;
  UINT32        P1;
  UINT32        Rch;
  UINT32        PRch;
  UINT32        Need;
  UINT32        Used;
  UINT32        i;
  UINT32        t;
  UINT32        Ck;
  UINT32        Cleared;

  Log (C_CYAN, "MD8 release MD (M2a, writes hardware)");

  // ---------- 前置檢查 ----------
  if (!mHaveInfo || ((mInfo.LdFlag & 1) == 0) || (mTagBuf == NULL)) {
    Log (C_YELLOW, "  skip: LK did not load MD or no tag copy");
    return;
  }

  if (!mMdOn) {
    Log (C_YELLOW, "  skip: MD power domain not ON");
    return;
  }

  BootStatus (&S0, &S1);
  if (S0 != BOOT_PARKED) {
    Log (C_YELLOW, "  skip: boot_status %08x != parked %08x", S0, BOOT_PARKED);
    return;
  }

  ZeroMem (&A, sizeof (A));
  A.Arg0 = SIP_CCCI_CONTROL;
  A.Arg1 = MD_POWER_CONFIG;
  A.Arg2 = PC_CHECK_DONE;
  ArmCallSmc (&A);
  if (A.Arg0 != 0) {
    Log (C_YELLOW, "  skip: CHECK_DONE a0 %lx (BROM not passed)", (UINT64)A.Arg0);
    return;
  }

  if ((mSmemNcSz == 0) || (mSmemCSz == 0)) {
    Log (C_YELLOW, "  skip: smem rsv size unknown (nc %lx c %lx)", mSmemNcSz, mSmemCSz);
    return;
  }

  FindSmem (ID_CCISM_MCU, &Ccism);
  FindSmem (ID_CCISM_MCU_EXP, &Exp);
  FindSmem (ID_MDSS_DBG, &Mdss);
  FindSmem (ID_MDCCCI_DBG, &Mdcc);
  Need = 0;
  for (i = 0; i < QUEUE_NUM; i++) {
    Need += RBF_CTL_LEN + mRxQ98[i] + mTxQ98[i];
  }

  Used = 0;
  for (i = 0; i < QUEUE_NUM; i++) {
    Used += RBF_CTL_LEN + 2 * mExpQ95[i];
  }

  Log (
    C_WHITE,
    "  ccism %lx+%x need %x  exp %lx+%x need %x",
    Ccism.ApPhy,
    Ccism.Size,
    Need,
    Exp.ApPhy,
    Exp.Size,
    Used
    );
  Log (C_WHITE, "  mdss %lx+%x md %x  mdcc %lx+%x", Mdss.ApPhy, Mdss.Size, Mdss.MdOffset, Mdcc.ApPhy, Mdcc.Size);
  if (!Ccism.Found || !Exp.Found || !Mdss.Found || !Mdcc.Found || (Ccism.Size < Need) || (Exp.Size < Used) ||
      !InSmem (&Ccism) || !InSmem (&Exp) || !InSmem (&Mdss) || !InSmem (&Mdcc) || (Mdss.Size < 32) || (Mdcc.Size < 32))
  {
    Log (C_YELLOW, "  skip: CCISM/MDSS layout check failed");
    return;
  }

  // 映射：NC 整塊（無 NO_MAP 區）、C 只映射要清的區
  Log (C_WHITE, "> map NC smem %lx+%lx WC", mSmemNc, mSmemNcSz);
  if (!MapWc (mSmemNc, mSmemNcSz)) {
    Log (C_YELLOW, "  skip: map failed");
    return;
  }

  Log (C_GREEN, "  preconditions OK (parked F0, BROM pass, layout sane)");
  Md8Pmic ("before");

  // ---------- S1 ----------
  CcciSmc (CCCI_SEC_CCIF_CLK_REQ, 0, "S1 CCIF_CLK_REQUEST");

  // ---------- S2 清 smem ----------
  Cleared = 0;
  for (t = 0; t < ARRAY_SIZE (mClearIds); t++) {
    FindSmem (mClearIds[t], &R);
    if (!R.Found || (R.Size == 0)) {
      continue;
    }

    if (!InSmem (&R) || (R.Flags & BIT3)) {     // 超出保留區或 NO_MAP：不碰
      Log (C_YELLOW, "  S2 id %d %lx+%x not cleared (range/flags %x)", mClearIds[t], R.ApPhy, R.Size, R.Flags);
      continue;
    }

    if (R.IsC) {
      Log (C_WHITE, "> S2 map C id %d %lx+%x", mClearIds[t], R.ApPhy, R.Size);
      if (!MapWc (R.ApPhy, R.Size)) {
        continue;
      }
    }

    Zero32 (R.ApPhy, R.Size);
    Cleared += R.Size;
    Log (C_WHITE, "  S2 clr id %2d %lx+%x", mClearIds[t], R.ApPhy, R.Size);
  }

  Barrier ();
  Log (C_WHITE, "  S2 cleared %x bytes total", Cleared);

  // ---------- S3 CCIF 啟動 ----------
  Log (C_WHITE, "> S3 rings");
  Zero32 (Ccism.ApPhy, Ccism.Size);
  Used = BuildRings (Ccism.ApPhy, Ccism.Size, mRxQ98, mTxQ98);
  Zero32 (Exp.ApPhy, Exp.Size);
  Need = BuildRings (Exp.ApPhy, Exp.Size, mExpQ95, mExpQ95);
  Barrier ();
  Log (C_WHITE, "  S3 normal rings %x B, exp rings %x B", Used, Need);
  if ((Used == 0) || (Need == 0)) {
    Log (C_RED, "  S3 ring build failed -> stop before releasing MD");
    return;
  }

  Log (C_WHITE, "> S3 CCIF sram reset + hw reset");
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
  Log (
    C_WHITE,
    "  S3 sram tail %08x %08x %08x rch %x",
    MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + CCIF_SRAM_SIZE - 12),
    MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + CCIF_SRAM_SIZE - 8),
    MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + CCIF_SRAM_SIZE - 4),
    MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM)
    );

  // ---------- S4 電源循環（真機 md_start_platform → md_cd_power_off → md_cd_power_on） ----------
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

    return;
  }

  MicroSecondDelay (4000);                                  // gen99：MTCMOS off 後等 4 ms
  CcciSmc (CCCI_SEC_FLIGHT_MODE, 1, "S4 OFF FLIGHT_MODE_SET on");
  Log (C_WHITE, "> S4 OFF cksys clk_mode |= 0x300");
  Ck = MmioRead32 (CKSYS_CLK_MODE);
  MmioWrite32 (CKSYS_CLK_MODE, Ck | BIT8 | BIT9);
  Log (C_WHITE, "  S4 OFF clk_mode %08x -> %08x", Ck, MmioRead32 (CKSYS_CLK_MODE));
  BootStatus (&P0, &P1);
  Log (C_WHITE, "  S4 OFF done: boot %08x %x", P0, P1);

  // ON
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

    return;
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

  // ---------- S5 let_md_go ----------
  BootStatus (&P0, &P1);
  Log (C_WHITE, "  before go: boot %08x %x", P0, P1);
  A = CcciSmc (MD_POWER_CONFIG, PC_KERNEL_BOOT_UP, "S5 MD_KERNEL_BOOT_UP");
  Log (C_GREEN, "  let_md_go ret %lx st0 %x st1 %x slave %x", (UINT64)A.Arg0, (UINT32)A.Arg1, (UINT32)A.Arg2, (UINT32)A.Arg3);

  // ---------- S6 等 HS1 ----------
  Rch  = 0;
  PRch = 0;
  for (i = 1; i <= 200; i++) {
    MicroSecondDelay (10000);
    Rch = MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM);
    if ((Rch & (1u << CH_SRAM)) != 0) {
      break;
    }
  }

  BootStatus (&S0, &S1);
  Log ((Rch & (1u << CH_SRAM)) ? C_GREEN : C_RED, "  S6 t+%u ms rch %x boot %08x %x", i * 10, Rch, S0, S1);
  if ((Rch & (1u << CH_SRAM)) == 0) {
    Md8Dump ("noHS1", &Ccism, &Mdss, &Mdcc);
    Log (C_YELLOW, "MD8 RESULT no HS1 within 2 s");
    return;
  }

  // a. 讀 SRAM 0x00～0xEF 進 RAM 並印
  for (i = 0; i < 0xF0; i += 4) {
    *(UINT32 *)(mHs1 + i) = MmioRead32 (CCIF_AP_BASE + CCIF_SRAM_OFS + i);
  }

  MmioWrite32 (CCIF_AP_BASE + CCIF_ACK, Rch & 0xFFFF);
  for (i = 0; i < 0xF0; i += 16) {
    CHAR8  Hh[48];

    Hex (Hh, sizeof (Hh), mHs1 + i, 16);
    Log (C_WHITE, "  HS1 %03x %a", i, Hh);
  }

  Log (C_WHITE, "  S6 ack -> rch %x", MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM));

  // b. 格式檢查
  if ((ReadUnaligned32 ((UINT32 *)(mHs1 + 12)) != MD_INIT_CHK_ID) ||
      (ReadUnaligned32 ((UINT32 *)(mHs1 + 16)) != MD_FEATURE_PATTERN) ||
      (ReadUnaligned32 ((UINT32 *)(mHs1 + 16 + 4 + 64)) != MD_FEATURE_PATTERN))
  {
    Log (C_RED, "  S6 HS1 format unexpected -> stop");
    return;
  }

  // c. 比對重放資料
  Need = RtCheck (mHs1 + 20);
  Log (Need ? C_RED : C_GREEN, "  S6 runtime replay check: %u mismatch", Need);
  FindSmem (ID_RUNTIME_DATA, &R);
  if ((Need != 0) || !R.Found || (R.Size < RT_AP_SIZE) || !InSmem (&R) || ((0x40000000 + R.MdOffset) != 0x4001E800)) {
    Log (C_RED, "  S6 stop: mismatch or runtime region %lx+%x md %x", R.ApPhy, R.Size, R.MdOffset);
    return;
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
    return;
  }

  MmioWrite32 (CCIF_AP_BASE + CCIF_BUSY, 1u << CH_SRAM);
  MmioWrite32 (CCIF_AP_BASE + CCIF_TCHNUM, CH_SRAM);
  Log (
    C_GREEN,
    "  S6 runtime data sent: busy %x start %x",
    MmioRead32 (CCIF_AP_BASE + CCIF_BUSY),
    MmioRead32 (CCIF_AP_BASE + CCIF_START)
    );

  // e. S7 ring／RPC 服務
  Md8Serve (&Ccism, &Mdss);
  BootStatus (&P0, &P1);
  PRch = MmioRead32 (CCIF_AP_BASE + CCIF_RCHNUM);
  Md8Dump ("end", &Ccism, &Mdss, &Mdcc);

  Md8Pmic ("after");
  Log (
    (P0 == mBootExp) ? C_GREEN : C_YELLOW,
    "MD8 RESULT boot %08x %x (exp %08x) last rch %x",
    P0,
    P1,
    mBootExp,
    PRch
    );
}

// ======================================================================
//  入口
// ======================================================================

STATIC
VOID
EFIAPI
MdRtbCb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mRan) {
    return;
  }

  mRan = TRUE;
  ZeroMem (&mInfo, sizeof (mInfo));
  Log (C_CYAN, "MD KlimtMdProbeDxe v%a (M2f: RPC + AMMS DRDI + EX decode)", MD_PROBE_VER);
  Md0Fdt ();
  Md1Tags ();
  Md3 ();
  Md4Spm ();
  Md5Ccif ();
  Log (C_WHITE, "  nc_n %x c_n %x", TagU32 ("nc_smem_layout_num"), TagU32 ("c_smem_layout_num"));
  DrdiPrepare ();
  Md8Boot ();
}

EFI_STATUS
EFIAPI
KlimtMdProbeDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  return gBS->CreateEventEx (
                EVT_NOTIFY_SIGNAL,
                TPL_CALLBACK,
                MdRtbCb,
                NULL,
                &gEfiEventReadyToBootGuid,
                &mRtbEvent
                );
}
