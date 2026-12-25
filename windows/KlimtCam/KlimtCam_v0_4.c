// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
// CSI PHY setup ported from mtk_cam-seninf-hw_phy_3_0.c, Copyright (c) 2019 MediaTek Inc. (GPL-2.0),
// as published in MiCode/mtkcam-kernel_device_modules, branch bsp-klimt-v-oss.
/*
 * KlimtCam_v0_4.c - Phase 2 Final 4-Lens MIPI CSI-2 RAW10 + AK7317/AK7318 VCM Driver
 * Xiaomi 15T Pro ("klimt", MediaTek MT6991 / Dimensity 9400+) Windows 11 ARM64.
 *
 * v0.4 Upgrades:
 *   - Tele 5x S5KJN5 BayerOrder fixed to hardware-verified GRBG (1) via KlimtCamCore_v0_2.c
 *   - Preserves proven v0.3 AK7317/AK7318 VCM wakeup, live 0x84/0x85 Hall readback, & soft-park
 *
 * Implements:
 *   Phase 1 IOCTLs (preserved):
 *     - IOCTL_KCAM_GET_DIAG      : Read-only platform power/clock/SMMU/PMIC/GPIO snapshot
 *     - IOCTL_KCAM_PROBE_SENSORS : Sequential 4-lens power + Chip ID + VCM + EEPROM header probe
 *     - IOCTL_KCAM_READ_EEPROM   : Full 8-16 KB factory calibration EEPROM dump per lens
 *     - IOCTL_KCAM_TM_TEST       : CAMSYS SENINF_TM -> OUTMUX0 -> CAMSV1 -> DRAM DMA self-test
 *   Phase 2 IOCTLs (live MIPI CSI-2 capture):
 *     - IOCTL_KCAM_STREAM_START  : Power ON CAMSYS + lens, program official sensor init+preview
 *                                  tables, configure MT6991 CSI_PHY_3_0 (C-PHY 3-trio for Wide/Tele,
 *                                  D-PHY 4-lane for Front/Ultra) + OUTMUX0 + CAMSV1, stream ON.
 *     - IOCTL_KCAM_STREAM_GRAB   : Optional AE (shutter/gain) + VCM focus move, grab full-res
 *                                  packed RAW10 frame via CAMSV1 DMA -> METHOD_OUT_DIRECT MDL.
 *     - IOCTL_KCAM_STREAM_STOP   : Cleanly stop sensor, CAMSV1, OUTMUX0, CSI PHY, rails & CAMSYS.
 *
 * Hardware safety invariants:
 *   - Shares \BaseNamedObjects\KlimtPmifSw2Lock with the other klimt drivers for MT6373 SPMI.
 *   - Strict clock/power prerequisite gates checked before touching any peripheral MMIO.
 *   - MT6373 VBUCK8 (1.30 V) always enabled before ET5907MV LDOs and disabled last.
 *   - Tele S5KJN5 AVDD strictly clamped to 2.20 V (ET5907-L7 = 0x64).
 *   - Active streaming session automatically torn down on IRP_MJ_CLOSE, any error,
 *     IRP_MJ_SHUTDOWN, DriverUnload, or before starting another IOCTL.
 */
#include <ntddk.h>
#include <intrin.h>
#define KCAM_DRV_VERSION 0x00040000U
#include "KlimtCamIoctl_v0_2.h"
#include "KlimtCamCore_v0_2.h"
#include "KlimtCamCsiRegs_v0_2.h"
#include "KlimtCamSensorTables_v0_2.h"

C_ASSERT(sizeof(KCAM_FRAME_HDR) == KCAM_FRAME_HDR_BYTES);

/* ---- Physical base addresses (from the phone's live device tree and MiCode bsp-klimt-v-oss) ---- */
#define PA_CKSYS                0x10000000ULL
#define PA_CKSYS2               0x1000C000ULL
#define PA_GPIO                 0x1002D000ULL
#define PA_I2C6                 0x13170000ULL
#define PA_IMP_IIC_WRAP_W       0x131B0000ULL
#define PA_CSI_PORT2_BASE       0x138B0000ULL   /* Port 2..5 at +0x8000 stride; CSI_TOP_1 at +0x0F00 */
#define PA_I2C2                 0x139B0000ULL
#define PA_I2C4                 0x13A30000ULL
#define PA_I2C8                 0x13B30000ULL
#define PA_I2C9_AP              0x13BC0000ULL   /* I2C9 multi-channel AP base = 0x13BB0000 + 0x10000 */
#define PA_IMP_IIC_WRAP_N       0x13C30000ULL
#define PA_HWV_AP               0x14500000ULL
#define PA_VLP_CKSYS            0x1C016000ULL
#define PA_PMIF_M               0x1C01A000ULL

#define PA_MM_SMMU              0x30800000ULL
#define PA_MMINFRA_HWV          0x31A80000ULL
#define PA_MM_HW_CCF            0x31B00000ULL
#define PA_MMPC                 0x31B50000ULL

/* CAMSYS blocks (mapped on demand ONLY after VMM + CAM_VCORE + CAM_MAIN + CSI_RX are ON) */
#define PA_CAM_MAIN_R1A         0x3A000000ULL
#define PA_SMI_LARB14           0x3A002000ULL
#define PA_OUTMUX0              0x3A100000ULL
#define PA_SENINF_TOP           0x3A300000ULL
#define PA_SENINF_ASYNC         0x3A301000ULL
#define PA_SENINF_TM            0x3A302000ULL
#define PA_CAMSV1_BASE          0x3A500000ULL
#define PA_CAMSV1_DMA           0x3A501000ULL
#define PA_CAMSV1_SCQ           0x3A502000ULL
#define PA_CAMSV1_INNER         0x3A508000ULL
#define PA_CAMSV1_INNER_DMA     0x3A509000ULL
#define PA_CAM_VCORE_R1A        0x3C805000ULL

/* Sub-block offsets inside each 0x8000-byte CSI_PORT block (ports 2..5) */
#define CSI_OFS_RXANA_CSIA      0x0000U
#define CSI_OFS_TOP1            0x0F00U   /* Only inside PA_CSI_PORT2_BASE (0x138B0F00) */
#define CSI_OFS_RXANA_CSIB      0x1000U
#define CSI_OFS_DPHY            0x2000U
#define CSI_OFS_CPHY            0x3000U
#define CSI_OFS_MAC_TOP         0x4000U
#define CSI_OFS_MAC_CSIA        0x5000U
#define CSI_OFS_MAC_CSIB        0x6000U
#define CSI_PORT_MAP_SIZE       0x8000U

/* ---- PMIF-M SWINF2 (MT6373 SID 0x05) ---- */
#define SWINF2_ACC              0x880U
#define SWINF2_WDATA            0x884U
#define SWINF2_RDATA            0x894U
#define SWINF2_VLD_CLR          0x8A4U
#define SWINF2_STA              0x8A8U

/* ---- CKSYS / HWV / VLP / CKSYS2 registers ---- */
#define CKSYS_I2C_CFG           0x00C0U
#define CKSYS_I2C_CFG_SET       0x00C4U
#define CKSYS_I2C_CFG_CLR       0x00C8U
#define CKSYS_FENC_MON1         0x0274U
#define I2C_WEST_PDN_BIT        (1U << 23)
#define I2C_WEST_FENC_BIT       (1U << 17)
#define I2C_NORTH_PDN_BIT       (1U << 31)
#define I2C_NORTH_FENC_BIT      (1U << 16)

#define HWV_CG_6_SET            0x0030U
#define HWV_CG_6_CLR            0x0034U
#define HWV_CG_6_DONE           0x2C18U
#define HWV_CG_9_SET            0x0048U
#define HWV_CG_9_CLR            0x004CU
#define HWV_CG_9_DONE           0x2C24U

#define VLP_CLK_CFG_UPDATE      0x0004U
#define VLP_CLK_CFG_4           0x0050U
#define VLP_CLK_CFG_4_SET       0x0054U
#define VLP_CLK_CFG_4_CLR       0x0058U
#define VLP_FENC_MON0           0x039CU

#define CKSYS2_CLK_CFG_UPDATE   0x0004U
#define CKSYS2_CLK_CFG_0        0x0010U
#define CKSYS2_CLK_CFG_0_CLR    0x0018U
#define CKSYS2_CLK_CFG_1        0x0020U
#define CKSYS2_CLK_CFG_1_CLR    0x0028U
#define CKSYS2_CLK_CFG_2        0x0030U
#define CKSYS2_CLK_CFG_2_CLR    0x0038U
#define CKSYS2_FENC_MON0        0x0174U

/* IMP_IIC_WRAP CG registers */
#define IMP_CG_STA              0x0E00U
#define IMP_CG_CLR              0x0E04U
#define IMP_CG_SET              0x0E08U
#define IMPW_BIT_I2C6           (1U << 2)
#define IMPN_BIT_I2C2           (1U << 1)
#define IMPN_BIT_I2C4           (1U << 2)
#define IMPN_BIT_I2C8           (1U << 4)
#define IMPN_BIT_I2C9           (1U << 5)

/* MediaTek mt_i2c_regs_v3 offsets */
#define I2C_DATA_PORT           0x00U
#define I2C_INTR_MASK           0x08U
#define I2C_INTR_STAT           0x0CU
#define I2C_CONTROL             0x10U
#define I2C_TRANSFER_LEN        0x14U
#define I2C_TRANSAC_LEN         0x18U
#define I2C_DELAY_LEN           0x1CU
#define I2C_TIMING              0x20U
#define I2C_START               0x24U
#define I2C_EXT_CONF            0x28U
#define I2C_LTIMING             0x2CU
#define I2C_HS                  0x30U
#define I2C_IO_CONFIG           0x34U
#define I2C_FIFO_ADDR_CLR       0x38U
#define I2C_TRANSFER_LEN_AUX    0x44U
#define I2C_CLOCK_DIV           0x48U
#define I2C_SOFTRESET           0x50U
#define I2C_SLAVE_ADDR          0x94U
#define I2C_INTR_COMP           0x01U
#define I2C_INTR_ACKERR         0x02U
#define I2C_INTR_HS_NACKERR     0x04U

/* MM_HW_CCF (0x31B00000) offsets */
#define MMCCF_CAM_M0_SET        0x0000U
#define MMCCF_CAM_M0_CLR        0x0004U
#define MMCCF_CAM_M0_DONE       0x2C00U
#define MMCCF_CK30_SET          0x00F0U   /* SENINF0..3 */
#define MMCCF_CK30_CLR          0x00F4U
#define MMCCF_CK30_DONE         0x2C78U
#define MMCCF_CK31_SET          0x00F8U   /* SENINF4..5 */
#define MMCCF_CK31_CLR          0x00FCU
#define MMCCF_CK31_DONE         0x2C7CU
#define MMCCF_CK32_SET          0x0100U   /* CAM (b7), CAMTM (b15) */
#define MMCCF_CK32_CLR          0x0104U
#define MMCCF_CK32_DONE         0x2C80U

#define MMCCF_MTCMOS1_SET       0x0218U   /* CAM_MAIN=b20, CAM_VCORE=b21 */
#define MMCCF_MTCMOS1_CLR       0x021CU
#define MMCCF_MTCMOS1_EN        0x1410U
#define MMCCF_MTCMOS1_DONE      0x141CU
#define MMCCF_MTCMOS1_SET_STA   0x146CU
#define MMCCF_MTCMOS1_CLR_STA   0x1470U

#define MMCCF_MTCMOS2_SET       0x0220U   /* CSI_BS_RX=b5, CSI_LS_RX=b6 */
#define MMCCF_MTCMOS2_CLR       0x0224U
#define MMCCF_MTCMOS2_EN        0x1420U
#define MMCCF_MTCMOS2_DONE      0x142CU
#define MMCCF_MTCMOS2_SET_STA   0x1474U
#define MMCCF_MTCMOS2_CLR_STA   0x1478U

#define MMCCF_BK2_SET           0x0238U   /* VMM Buck = b0 */
#define MMCCF_BK2_CLR           0x023CU
#define MMCCF_BK2_EN            0x1440U
#define MMCCF_BK2_DONE          0x144CU
#define MMCCF_BK2_SET_STA       0x148CU
#define MMCCF_BK2_CLR_STA       0x1490U

#define MMCCF_MTCMOS0_EN        0x1400U
#define MMCCF_MTCMOS0_DONE      0x140CU

#define BIT_PD_CAM_MAIN         (1U << 20)
#define BIT_PD_CAM_VCORE        (1U << 21)
#define BIT_PD_CSI_BS_RX        (1U << 5)
#define BIT_PD_CSI_LS_RX        (1U << 6)
#define BIT_PD_VMM_BUCK         (1U << 0)

/* MMPC (0x31B50000) & MMINFRA_HWV (0x31A80000) */
#define MMPC_CAM_MAIN_CTL       0x0050U
#define MMPC_CAM_VCORE_CTL      0x0054U
#define MMPC_PWR_STA            0x0F14U
#define MMPC_PWR_STA2           0x0F18U
#define MMINFRA_HWV_STA         0x0100U
#define MMINFRA_HWV_DONE        0x0144U

/* MM-SMMU (0x30800000) */
#define SMMU_IDR0               0x0000U
#define SMMU_IDR1               0x0004U
#define SMMU_CR0                0x0020U
#define SMMU_CR0ACK             0x0024U
#define SMMU_GBPA               0x0044U

/* CAM_MAIN_R1A (0x3A000000) & CAM_VCORE_R1A (0x3C805000) */
#define CAM_M0_STA              0x0000U
#define CAM_M0_SET              0x0004U
#define CAM_M0_CLR              0x0008U
#define CAM_M1_STA              0x004CU
#define CAM_M1_SET              0x0050U
#define CAM_M1_CLR              0x0054U
#define CAM_M2_INV              0x00C0U
#define CAM_V0_INV              0x002CU
#define CAM_V1_STA              0x00A0U
#define CAM_V1_SET              0x00A4U
#define CAM_V1_CLR              0x00A8U

/* SMI LARB14 (0x3A002000) */
#define LARB_CMD_THRT_CON       0x0024U
#define LARB_SW_FLAG            0x0040U
#define LARB_FORCE_ULTRA        0x0078U
#define LARB_FORCE_PREULTRA     0x007CU
#define LARB_OSTDL_PORT0        0x0200U
#define LARB_NON_SEC_CON0       0x0380U
#define LARB_INT_CMD_THRT_CON   0x0524U
#define LARB_INT_OSTDL_PORT0    0x0700U

/* SENINF_TM / CAMSV1 registers */
#define SENINF_TM_CORE0_CTL     0x0010U
#define SENINF_TM_SIZE          0x0018U
#define SENINF_TM_DUM           0x001CU
#define SENINF_TM_CON0          0x0024U

#define SV_DMA_EN_IMG           0x0040U
#define SV_DCM_DIS              0x007CU
#define SV_SEN_MODE             0x0140U
#define SV_VF_CON               0x0148U
#define SV_PATH_CFG             0x014CU
#define SV_DDR_CFG              0x0150U
#define SV_BW_QOS_CFG           0x0158U
#define SV_FRMSIZE_ST_R         0x0180U
#define SV_FRMSIZE_ST           0x0188U
#define SV_MODULE_DB            0x01B4U
#define SV_GROUP_TAG0           0x01B8U
#define SV_LAST_TAG             0x01C8U
#define SV_FIRST_TAG            0x01CCU
#define SV_SW_CTL               0x01D0U
#define SV_DONE_STATUS_EN       0x0344U
#define SV_DONE_STATUS          0x0348U
#define SV_ERR_STATUS_EN        0x034CU
#define SV_ERR_STATUS           0x0350U
#define SV_SOF_STATUS_EN        0x035CU
#define SV_SOF_STATUS           0x0360U
#define SV_FBC0_TAG1            0x0540U
#define SV_FBC1_TAG1            0x0544U
#define SV_GRAB_PXL_TAG1        0x0548U
#define SV_GRAB_LIN_TAG1        0x054CU
#define SV_FORMAT_TAG1          0x0554U
#define SV_CONFIG_TAG1          0x055CU

#define SVDMA_CON1_IMG          0x0000U
#define SVDMA_CON2_IMG          0x0004U
#define SVDMA_CON3_IMG          0x0008U
#define SVDMA_CON4_IMG          0x000CU
#define SVDMA_SW_RST_CTL        0x0020U
#define SVDMA_DMA_DBG_SEL       0x0090U
#define SVDMA_DMA_DBG_PORT      0x0094U
#define SVDMA_CON1_IMG2         0x00E0U
#define SVDMA_CON2_IMG2         0x00E4U
#define SVDMA_CON3_IMG2         0x00E8U
#define SVDMA_CON4_IMG2         0x00ECU
#define SVDMA_WDMA_BASE_IMG1    0x0200U
#define SVDMA_WDMA_MSB_IMG1     0x0204U
#define SVDMA_WDMA_BASIC_IMG1   0x0210U
#define SVDMA_WDMA_SPECIAL_IMG1 0x0218U
#define SVDMA_WDMA_AXSLC_IMG1   0x0234U

#define SVSCQ_SW_RST_CTL        0x0010U
#define SVSCQ_CQ_EN             0x0100U
#define SVSCQ_CQ_SUB_EN         0x0130U

#define KCAM_CANARY32           0xA55A5AA5U
#define KCAM_CANARY64           0xA55A5AA5A55A5AA5ULL
#define KCAM_SENINF_CK_HZ       312000000ULL

/* ---- Active live MIPI capture session state ---- */
typedef struct _KCAM_STREAM {
    BOOLEAN         Active;
    PFILE_OBJECT    OwnerFile;
    KCAM_U32        LensIdx;
    KCAM_U32        Width;
    KCAM_U32        Height;
    KCAM_U32        Stride;
    KCAM_U32        FrameBytes;
    KCAM_U32        BayerOrder;
    KCAM_U32        CsiPort;
    KCAM_U32        AsyncIdx;
    KCAM_U32        IsCphy;
    KCAM_U32        NumLanes;

    KCAM_U32        CurExpUs;
    KCAM_U32        CurExpLines;
    KCAM_U32        CurFrameLen;
    KCAM_U32        CurGainQ10;
    KCAM_U16        CurGainReg;
    KCAM_U32        CurVcmPos;
    KCAM_U32        FramesGrabbed;

    BOOLEAN         VmmOn;
    BOOLEAN         VcoreOn;
    BOOLEAN         MainOn;
    BOOLEAN         CsiRxOn;
    BOOLEAN         CkOn;
    BOOLEAN         LensPowered;
    BOOLEAN         SensorStreaming;
    BOOLEAN         VcmActive;

    PUCHAR          CamMain;
    PUCHAR          CamVcore;
    PUCHAR          Larb14;
    PUCHAR          Outmux0;
    PUCHAR          SenTop;
    PUCHAR          SenAsync;
    PUCHAR          SvBase;
    PUCHAR          SvDma;
    PUCHAR          SvScq;
    PUCHAR          SvInner;
    PUCHAR          SvInnerDma;
    PUCHAR          CsiTop1Page;    /* 0x138B0000 (0x1000) -> CSI_TOP_1 at +0x0F00 */
    PUCHAR          CsiPortBase;    /* 0x138B0000 + (port-2)*0x8000 (0x8000) */

    PUCHAR          DmaBuf;
    SIZE_T          DmaAllocBytes;
    KCAM_U64        DmaPhysAddr;
} KCAM_STREAM;

/* ---- Driver global state ---- */
typedef struct _KCAM_DRV {
    PDEVICE_OBJECT  DevObj;
    BOOLEAN         SymLinkCreated;
    BOOLEAN         ShutdownReg;
    KMUTEX          IoLock;

    UNICODE_STRING  ParamPath;
    WCHAR           ParamBuf[260];
    ULONG           GuardTrips;
    ULONG           MapFailMask;

    /* Shared cross-driver PMIF SWINF2 lock */
    HANDLE          PmifLockHandle;
    PKEVENT         PmifLockEvt;

    /* Always-on / safe-to-map platform MMIO */
    PUCHAR          Cksys;
    PUCHAR          Cksys2;
    PUCHAR          Gpio;
    PUCHAR          ImpW;
    PUCHAR          ImpN;
    PUCHAR          I2c6;
    PUCHAR          I2c2;
    PUCHAR          I2c4;
    PUCHAR          I2c8;
    PUCHAR          I2c9;
    PUCHAR          HwvAp;
    PUCHAR          VlpCksys;
    PUCHAR          Pmif;
    PUCHAR          MmSmmu;
    PUCHAR          MminfraHwv;
    PUCHAR          MmHwCcf;
    PUCHAR          Mmpc;

    ULONG           SpmiOk;
    ULONG           SpmiErr;
    ULONG           I2cOk;
    ULONG           I2cErr;

    BOOLEAN         I2cNorthVoted;
    BOOLEAN         I2cWestUngated;
    BOOLEAN         AnyRailTouched;
    UCHAR           Et5907EnShadow;

    KCAM_STREAM     Stream;
} KCAM_DRV;

static KCAM_DRV g;

/* ---- Low-level MMIO & bitfield helpers ---- */
static ULONG R32(PUCHAR b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static VOID  W32(PUCHAR b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }
static VOID  UsWait(ULONG us) { KeStallExecutionProcessor(us); }

static VOID RmwBits(PUCHAR b, ULONG reg, ULONG mask, ULONG shift, ULONG val)
{
    ULONG cur = R32(b, reg);
    cur = (cur & ~mask) | ((val << shift) & mask);
    W32(b, reg, cur);
}

#define SET_BITS(base, reg, field, val) \
    RmwBits((base), (reg), (field##_MASK), (field##_SHIFT), (ULONG)(val))

static VOID MsSleep(ULONG ms)
{
    LARGE_INTEGER t;
    if (ms == 0U) {
        return;
    }
    t.QuadPart = -(LONGLONG)ms * 10000LL;
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &t);
}

static PUCHAR MapPhys(ULONGLONG pa, SIZE_T sz, ULONG failBit)
{
    PHYSICAL_ADDRESS p;
    PUCHAR v;
    p.QuadPart = (LONGLONG)pa;
    v = (PUCHAR)MmMapIoSpace(p, sz, MmNonCached);
    if (v == NULL) {
        g.MapFailMask |= failBit;
    }
    return v;
}

static VOID UnmapPhys(PUCHAR *p, SIZE_T sz)
{
    if (*p != NULL) {
        MmUnmapIoSpace(*p, sz);
        *p = NULL;
    }
}

/* ---- Registry crash guard ---- */
static BOOLEAN RegReadU32(PCWSTR valName, PULONG outVal)
{
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    UNICODE_STRING vn;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION kv = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    ULONG resLen = 0U;
    NTSTATUS st;

    if (g.ParamPath.Length == 0U) {
        return FALSE;
    }
    InitializeObjectAttributes(&oa, &g.ParamPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwOpenKey(&hKey, KEY_READ, &oa);
    if (!NT_SUCCESS(st)) {
        return FALSE;
    }
    RtlInitUnicodeString(&vn, valName);
    st = ZwQueryValueKey(hKey, &vn, KeyValuePartialInformation, kv, sizeof(buf), &resLen);
    ZwClose(hKey);
    if (!NT_SUCCESS(st) || kv->Type != REG_DWORD || kv->DataLength != sizeof(ULONG)) {
        return FALSE;
    }
    RtlCopyMemory(outVal, kv->Data, sizeof(ULONG));
    return TRUE;
}

static VOID RegWriteU32(PCWSTR valName, ULONG val)
{
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    UNICODE_STRING vn;
    ULONG disp = 0U;
    if (g.ParamPath.Length == 0U) {
        return;
    }
    InitializeObjectAttributes(&oa, &g.ParamPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&hKey, KEY_WRITE, &oa, 0U, NULL, REG_OPTION_NON_VOLATILE, &disp))) {
        return;
    }
    RtlInitUnicodeString(&vn, valName);
    (VOID)ZwSetValueKey(hKey, &vn, 0U, REG_DWORD, &val, sizeof(val));
    ZwClose(hKey);
}

static VOID GuardBegin(VOID) { RegWriteU32(L"GuardRunning", 1U); }
static VOID GuardEnd(VOID)   { RegWriteU32(L"GuardRunning", 0U); }

/* ---- Cross-driver PMIF SWINF2 lock & MT6373 SPMI ---- */
static VOID PmifLockInit(VOID)
{
    UNICODE_STRING name;
    if (g.PmifLockEvt != NULL) {
        return;
    }
    RtlInitUnicodeString(&name, L"\\BaseNamedObjects\\KlimtPmifSw2Lock");
    g.PmifLockEvt = IoCreateSynchronizationEvent(&name, &g.PmifLockHandle);
}

static VOID PmifLockClose(VOID)
{
    if (g.PmifLockHandle != NULL) {
        ZwClose(g.PmifLockHandle);
        g.PmifLockHandle = NULL;
        g.PmifLockEvt = NULL;
    }
}

static BOOLEAN PmifLockAcquire(VOID)
{
    LARGE_INTEGER to;
    if (g.PmifLockEvt == NULL) {
        PmifLockInit();
    }
    if (g.PmifLockEvt == NULL) {
        return FALSE;
    }
    to.QuadPart = -2000000LL;
    return (BOOLEAN)(KeWaitForSingleObject(g.PmifLockEvt, Executive, KernelMode, FALSE, &to) == STATUS_SUCCESS);
}

static VOID PmifLockRelease(BOOLEAN held)
{
    if (held && g.PmifLockEvt != NULL) {
        (VOID)KeSetEvent(g.PmifLockEvt, IO_NO_INCREMENT, FALSE);
    }
}

static BOOLEAN SpmiWaitIdle(VOID)
{
    ULONG i;
    if (g.Pmif == NULL) {
        return FALSE;
    }
    for (i = 0U; i < 10000U; i++) {
        if ((R32(g.Pmif, SWINF2_STA) & 0xEU) == 0U) {
            return TRUE;
        }
        UsWait(2U);
    }
    return FALSE;
}

static BOOLEAN SpmiRdSid(UCHAR sid, USHORT addr, PUCHAR outVal)
{
    ULONG i;
    BOOLEAN held;
    *outVal = 0xEEU;
    if (g.Pmif == NULL) {
        return FALSE;
    }
    held = PmifLockAcquire();
    if (!held) {
        g.SpmiErr++;
        return FALSE;
    }
    if (!SpmiWaitIdle()) {
        PmifLockRelease(held);
        g.SpmiErr++;
        return FALSE;
    }
    W32(g.Pmif, SWINF2_ACC, 0xC0000000U | ((ULONG)sid << 24) | (ULONG)addr);
    for (i = 0U; i < 10000U; i++) {
        if ((R32(g.Pmif, SWINF2_STA) & 0xEU) == 0xCU) {
            *outVal = (UCHAR)(R32(g.Pmif, SWINF2_RDATA) & 0xFFU);
            W32(g.Pmif, SWINF2_VLD_CLR, 1U);
            PmifLockRelease(held);
            g.SpmiOk++;
            return TRUE;
        }
        UsWait(2U);
    }
    W32(g.Pmif, SWINF2_VLD_CLR, 1U);
    PmifLockRelease(held);
    g.SpmiErr++;
    return FALSE;
}

static BOOLEAN SpmiWrSid(UCHAR sid, USHORT addr, UCHAR val)
{
    BOOLEAN held, ok = FALSE;
    if (g.Pmif == NULL) {
        return FALSE;
    }
    held = PmifLockAcquire();
    if (!held) {
        g.SpmiErr++;
        return FALSE;
    }
    if (SpmiWaitIdle()) {
        W32(g.Pmif, SWINF2_WDATA, (ULONG)val);
        W32(g.Pmif, SWINF2_ACC, 0xE0000000U | ((ULONG)sid << 24) | (ULONG)addr);
        if (SpmiWaitIdle()) {
            g.SpmiOk++;
            ok = TRUE;
        } else {
            g.SpmiErr++;
        }
    } else {
        g.SpmiErr++;
    }
    PmifLockRelease(held);
    return ok;
}

static BOOLEAN SpmiRmwSid(UCHAR sid, USHORT addr, UCHAR mask, UCHAR val)
{
    UCHAR cur = 0U;
    if (!SpmiRdSid(sid, addr, &cur)) {
        return FALSE;
    }
    return SpmiWrSid(sid, addr, (UCHAR)((cur & (UCHAR)(~mask)) | (val & mask)));
}

/* ---- GPIO helpers ---- */
static ULONG GpioGetMode(ULONG pin)
{
    ULONG ofs = 0x300U + 0x10U * (pin / 8U);
    ULONG sh  = (pin % 8U) * 4U;
    if (g.Gpio == NULL) {
        return 0U;
    }
    return (R32(g.Gpio, ofs) >> sh) & 0x7U;
}

static VOID GpioSetMode(ULONG pin, ULONG mode)
{
    ULONG ofs = 0x300U + 0x10U * (pin / 8U);
    ULONG sh  = (pin % 8U) * 4U;
    ULONG v;
    if (g.Gpio == NULL) {
        return;
    }
    v = R32(g.Gpio, ofs);
    v &= ~(0x7U << sh);
    v |= ((mode & 0x7U) << sh);
    W32(g.Gpio, ofs, v);
}

static VOID GpioSetOutVal(ULONG pin, BOOLEAN high)
{
    ULONG dirOfs  = 0x000U + 0x10U * (pin / 32U);
    ULONG doutOfs = 0x100U + 0x10U * (pin / 32U);
    ULONG bit     = 1U << (pin % 32U);
    if (g.Gpio == NULL) {
        return;
    }
    GpioSetMode(pin, 0U);
    W32(g.Gpio, doutOfs + (high ? 4U : 8U), bit);
    W32(g.Gpio, dirOfs + 4U, bit);
}

/* ---- I2C upstream clock gates & controller access ---- */
static BOOLEAN I2cWestFencUp(VOID)
{
    return (BOOLEAN)(g.Cksys != NULL && (R32(g.Cksys, CKSYS_FENC_MON1) & I2C_WEST_FENC_BIT) != 0U);
}

static BOOLEAN I2cNorthFencUp(VOID)
{
    return (BOOLEAN)(g.Cksys != NULL && (R32(g.Cksys, CKSYS_FENC_MON1) & I2C_NORTH_FENC_BIT) != 0U);
}

static BOOLEAN EnsureI2cWestUp(VOID)
{
    ULONG i;
    if (g.Cksys == NULL || g.ImpW == NULL) {
        return FALSE;
    }
    if (!I2cWestFencUp()) {
        W32(g.Cksys, CKSYS_I2C_CFG_CLR, I2C_WEST_PDN_BIT);
        g.I2cWestUngated = TRUE;
        for (i = 0U; i < 200U && !I2cWestFencUp(); i++) {
            UsWait(10U);
        }
        if (!I2cWestFencUp()) {
            return FALSE;
        }
    }
    if ((R32(g.ImpW, IMP_CG_STA) & IMPW_BIT_I2C6) != 0U) {
        W32(g.ImpW, IMP_CG_CLR, IMPW_BIT_I2C6);
        for (i = 0U; i < 100U && (R32(g.ImpW, IMP_CG_STA) & IMPW_BIT_I2C6) != 0U; i++) {
            UsWait(10U);
        }
    }
    return (BOOLEAN)((R32(g.ImpW, IMP_CG_STA) & IMPW_BIT_I2C6) == 0U);
}

static BOOLEAN EnsureI2cNorthUp(VOID)
{
    ULONG i;
    if (g.Cksys == NULL || g.HwvAp == NULL || g.ImpN == NULL) {
        return FALSE;
    }
    if (!I2cNorthFencUp()) {
        W32(g.HwvAp, HWV_CG_6_SET, I2C_NORTH_PDN_BIT);
        g.I2cNorthVoted = TRUE;
        for (i = 0U; i < 500U; i++) {
            if ((R32(g.HwvAp, HWV_CG_6_DONE) & I2C_NORTH_PDN_BIT) != 0U && I2cNorthFencUp()) {
                break;
            }
            UsWait(10U);
        }
        if (!I2cNorthFencUp()) {
            W32(g.Cksys, CKSYS_I2C_CFG_CLR, I2C_NORTH_PDN_BIT);
            for (i = 0U; i < 200U && !I2cNorthFencUp(); i++) {
                UsWait(10U);
            }
        }
    }
    return I2cNorthFencUp();
}

static BOOLEAN GetI2cBus(ULONG busId, PUCHAR *outBase, PUCHAR *outCg, ULONG *outCgBit)
{
    switch (busId) {
    case 6U:
        if (!EnsureI2cWestUp() || g.I2c6 == NULL) { return FALSE; }
        *outBase = g.I2c6; *outCg = g.ImpW; *outCgBit = IMPW_BIT_I2C6;
        return TRUE;
    case 2U:
        if (!EnsureI2cNorthUp() || g.I2c2 == NULL) { return FALSE; }
        *outBase = g.I2c2; *outCg = g.ImpN; *outCgBit = IMPN_BIT_I2C2;
        return TRUE;
    case 4U:
        if (!EnsureI2cNorthUp() || g.I2c4 == NULL) { return FALSE; }
        *outBase = g.I2c4; *outCg = g.ImpN; *outCgBit = IMPN_BIT_I2C4;
        return TRUE;
    case 8U:
        if (!EnsureI2cNorthUp() || g.I2c8 == NULL) { return FALSE; }
        *outBase = g.I2c8; *outCg = g.ImpN; *outCgBit = IMPN_BIT_I2C8;
        return TRUE;
    case 9U:
        if (!EnsureI2cNorthUp() || g.I2c9 == NULL) { return FALSE; }
        *outBase = g.I2c9; *outCg = g.ImpN; *outCgBit = IMPN_BIT_I2C9;
        return TRUE;
    default:
        return FALSE;
    }
}

static BOOLEAN PrepareI2cBus(ULONG busId, PUCHAR *outBase, PULONG outTiming)
{
    PUCHAR base = NULL, cg = NULL;
    ULONG cgBit = 0U, i, tim;

    if (!GetI2cBus(busId, &base, &cg, &cgBit)) {
        return FALSE;
    }
    if ((R32(cg, IMP_CG_STA) & cgBit) != 0U) {
        W32(cg, IMP_CG_CLR, cgBit);
        for (i = 0U; i < 100U && (R32(cg, IMP_CG_STA) & cgBit) != 0U; i++) {
            UsWait(10U);
        }
        if ((R32(cg, IMP_CG_STA) & cgBit) != 0U) {
            return FALSE;
        }
    }

    if (busId == 6U) {
        if (GpioGetMode(104U) != 1U) { GpioSetMode(104U, 1U); }
        if (GpioGetMode(105U) != 1U) { GpioSetMode(105U, 1U); }
    } else if (busId == 2U) {
        if (GpioGetMode(188U) != 1U) { GpioSetMode(188U, 1U); }
        if (GpioGetMode(189U) != 1U) { GpioSetMode(189U, 1U); }
    } else if (busId == 4U) {
        if (GpioGetMode(190U) != 1U) { GpioSetMode(190U, 1U); }
        if (GpioGetMode(191U) != 1U) { GpioSetMode(191U, 1U); }
    } else if (busId == 8U) {
        if (GpioGetMode(198U) != 1U) { GpioSetMode(198U, 1U); }
        if (GpioGetMode(199U) != 1U) { GpioSetMode(199U, 1U); }
    } else if (busId == 9U) {
        if (GpioGetMode(202U) != 1U) { GpioSetMode(202U, 1U); }
        if (GpioGetMode(203U) != 1U) { GpioSetMode(203U, 1U); }
    }

    tim = R32(base, I2C_TIMING) & 0xFFFFU;
    if (tim == 0U) {
        W32(base, I2C_SOFTRESET, 1U);
        UsWait(10U);
        W32(base, I2C_CLOCK_DIV, 0x0004U);
        W32(base, I2C_TIMING,    0x0020U);
        W32(base, I2C_LTIMING,   0x0020U);
        W32(base, I2C_HS,        0x8000U);
        W32(base, I2C_EXT_CONF,  0x1801U);
        W32(base, I2C_IO_CONFIG, 0x0003U);
        tim = R32(base, I2C_TIMING) & 0xFFFFU;
    }
    if (outTiming != NULL) {
        *outTiming = tim;
    }
    *outBase = base;
    return (BOOLEAN)(tim != 0U);
}

static BOOLEAN I2cXferRaw(PUCHAR base, UCHAR addr7, const UCHAR *w, ULONG wl, PUCHAR r, ULONG rl)
{
    ULONG i, st = 0U;
    if (base == NULL || (wl == 0U && rl == 0U) || wl > 8U || rl > 8U) {
        g.I2cErr++;
        return FALSE;
    }

    W32(base, I2C_EXT_CONF, 0x1801U);
    W32(base, I2C_DELAY_LEN, 2U);
    W32(base, I2C_IO_CONFIG, 3U);
    W32(base, I2C_INTR_STAT, I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR);
    W32(base, I2C_FIFO_ADDR_CLR, 5U);
    W32(base, I2C_INTR_MASK, R32(base, I2C_INTR_MASK) & 0xFFF8U);

    if (wl > 0U && rl > 0U) {
        W32(base, I2C_CONTROL, 0x38U);
        W32(base, I2C_SLAVE_ADDR, (ULONG)addr7 << 1);
        W32(base, I2C_TRANSFER_LEN, wl);
        W32(base, I2C_TRANSFER_LEN_AUX, rl);
        W32(base, I2C_TRANSAC_LEN, 2U);
        for (i = 0U; i < wl; i++) {
            WRITE_REGISTER_UCHAR((volatile UCHAR *)(base + I2C_DATA_PORT), w[i]);
        }
    } else if (wl > 0U) {
        W32(base, I2C_CONTROL, 0x28U);
        W32(base, I2C_SLAVE_ADDR, (ULONG)addr7 << 1);
        W32(base, I2C_TRANSFER_LEN, wl);
        W32(base, I2C_TRANSFER_LEN_AUX, 0U);
        W32(base, I2C_TRANSAC_LEN, 1U);
        for (i = 0U; i < wl; i++) {
            WRITE_REGISTER_UCHAR((volatile UCHAR *)(base + I2C_DATA_PORT), w[i]);
        }
    } else {
        W32(base, I2C_CONTROL, 0x28U);
        W32(base, I2C_SLAVE_ADDR, ((ULONG)addr7 << 1) | 1U);
        W32(base, I2C_TRANSFER_LEN, rl);
        W32(base, I2C_TRANSFER_LEN_AUX, 0U);
        W32(base, I2C_TRANSAC_LEN, 1U);
    }

    W32(base, I2C_START, 1U);
    for (i = 0U; i < 10000U; i++) {
        st = R32(base, I2C_INTR_STAT);
        if ((st & (I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR | I2C_INTR_COMP)) != 0U) {
            break;
        }
        UsWait(5U);
    }
    W32(base, I2C_INTR_STAT, I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR);
    if ((st & (I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)) != 0U || (st & I2C_INTR_COMP) == 0U) {
        W32(base, I2C_SOFTRESET, 1U);
        UsWait(10U);
        W32(base, I2C_CLOCK_DIV, 0x0004U);
        W32(base, I2C_TIMING,    0x0020U);
        W32(base, I2C_LTIMING,   0x0020U);
        W32(base, I2C_HS,        0x8000U);
        W32(base, I2C_EXT_CONF,  0x1801U);
        W32(base, I2C_IO_CONFIG, 0x0003U);
        g.I2cErr++;
        return FALSE;
    }
    for (i = 0U; i < rl; i++) {
        r[i] = READ_REGISTER_UCHAR((volatile UCHAR *)(base + I2C_DATA_PORT));
    }
    g.I2cOk++;
    return TRUE;
}

static BOOLEAN I2cXferBus(ULONG busId, UCHAR addr7, const UCHAR *w, ULONG wl, PUCHAR r, ULONG rl)
{
    PUCHAR base = NULL;
    if (!PrepareI2cBus(busId, &base, NULL)) {
        g.I2cErr++;
        return FALSE;
    }
    return I2cXferRaw(base, addr7, w, wl, r, rl);
}

static BOOLEAN I2cRdReg8(ULONG busId, UCHAR addr7, UCHAR reg, PUCHAR outVal)
{
    *outVal = 0xEEU;
    return I2cXferBus(busId, addr7, &reg, 1U, outVal, 1U);
}

static BOOLEAN I2cWrReg8(ULONG busId, UCHAR addr7, UCHAR reg, UCHAR val)
{
    UCHAR w[2];
    w[0] = reg;
    w[1] = val;
    return I2cXferBus(busId, addr7, w, 2U, NULL, 0U);
}

static BOOLEAN I2cRdReg16Be16(ULONG busId, UCHAR addr7, USHORT reg16, PUSHORT outVal16)
{
    UCHAR w[2], r[2];
    w[0] = (UCHAR)(reg16 >> 8);
    w[1] = (UCHAR)(reg16 & 0xFFU);
    r[0] = 0U; r[1] = 0U;
    if (!I2cXferBus(busId, addr7, w, 2U, r, 2U)) {
        return FALSE;
    }
    *outVal16 = (USHORT)(((USHORT)r[0] << 8) | (USHORT)r[1]);
    return TRUE;
}

static BOOLEAN I2cWrReg16Val8Raw(PUCHAR base, UCHAR addr7, USHORT reg16, UCHAR val)
{
    UCHAR w[3];
    w[0] = (UCHAR)(reg16 >> 8);
    w[1] = (UCHAR)(reg16 & 0xFFU);
    w[2] = val;
    return I2cXferRaw(base, addr7, w, 3U, NULL, 0U);
}

static BOOLEAN I2cWrReg16Val16Raw(PUCHAR base, UCHAR addr7, USHORT reg16, USHORT val)
{
    UCHAR w[4];
    w[0] = (UCHAR)(reg16 >> 8);
    w[1] = (UCHAR)(reg16 & 0xFFU);
    w[2] = (UCHAR)(val >> 8);
    w[3] = (UCHAR)(val & 0xFFU);
    return I2cXferRaw(base, addr7, w, 4U, NULL, 0U);
}

static BOOLEAN I2cWrReg16Val8(ULONG busId, UCHAR addr7, USHORT reg16, UCHAR val)
{
    PUCHAR base = NULL;
    if (!PrepareI2cBus(busId, &base, NULL)) { return FALSE; }
    return I2cWrReg16Val8Raw(base, addr7, reg16, val);
}

static BOOLEAN I2cWrReg16Val16(ULONG busId, UCHAR addr7, USHORT reg16, USHORT val)
{
    PUCHAR base = NULL;
    if (!PrepareI2cBus(busId, &base, NULL)) { return FALSE; }
    return I2cWrReg16Val16Raw(base, addr7, reg16, val);
}

static BOOLEAN I2cRdEepromChunk(ULONG busId, UCHAR addr7, USHORT off16, PUCHAR dst, ULONG len)
{
    UCHAR w[2];
    w[0] = (UCHAR)(off16 >> 8);
    w[1] = (UCHAR)(off16 & 0xFFU);
    return I2cXferBus(busId, addr7, w, 2U, dst, len);
}

/* Write an official sensor register table (handling KCAM_REG_DELAY_MS delays) */
static VOID WriteSensorTable(ULONG busId, UCHAR addr7, BOOLEAN isData16,
                             const KCAM_REG_PAIR *tbl, ULONG count,
                             KCAM_U32 *outWrites, KCAM_U32 *outErrs)
{
    PUCHAR base = NULL;
    ULONG i;

    if (!PrepareI2cBus(busId, &base, NULL)) {
        *outErrs += count;
        return;
    }

    for (i = 0U; i < count; i++) {
        USHORT r = tbl[i].Reg;
        USHORT v = tbl[i].Val;
        BOOLEAN ok;
        if (r == KCAM_REG_DELAY_MS) {
            MsSleep((ULONG)v);
            continue;
        }
        if (isData16) {
            ok = I2cWrReg16Val16Raw(base, addr7, r, v);
            if (!ok) {
                UsWait(100U);
                ok = I2cWrReg16Val16Raw(base, addr7, r, v);
            }
        } else {
            ok = I2cWrReg16Val8Raw(base, addr7, r, (UCHAR)(v & 0xFFU));
            if (!ok) {
                UsWait(100U);
                ok = I2cWrReg16Val8Raw(base, addr7, r, (UCHAR)(v & 0xFFU));
            }
        }
        if (ok) {
            (*outWrites)++;
        } else {
            (*outErrs)++;
        }
    }
}

/* ---- KCAM_HW_OPS callbacks (exact OEM power & MCLK control) ---- */
static int HwSetMt6373Vbuck8(void *Ctx, int Enable, KCAM_U32 Mv)
{
    KCAM_U8 vosel = 0U;
    UNREFERENCED_PARAMETER(Ctx);
    if (Enable) {
        if (!KcamMt6373Vbuck8MvToReg(Mv, &vosel)) { return 0; }
        if (!SpmiWrSid(MT6373_SID, MT6373_REG_VBUCK8_VOSEL, vosel)) { return 0; }
        if (!SpmiRmwSid(MT6373_SID, MT6373_REG_VBUCK8_EN, 0x01U, 0x01U)) { return 0; }
        return 1;
    } else {
        return SpmiRmwSid(MT6373_SID, MT6373_REG_VBUCK8_EN, 0x01U, 0x00U) ? 1 : 0;
    }
}

static int HwSetMt6373Vrfio18(void *Ctx, int Enable, KCAM_U32 Mv)
{
    KCAM_U8 vosel = 0U;
    UNREFERENCED_PARAMETER(Ctx);
    if (Enable) {
        if (!KcamMt6373Vrfio18MvToReg(Mv, &vosel)) { return 0; }
        if (!SpmiRmwSid(MT6373_SID, MT6373_REG_VRFIO18_AIF_VOC, 0x0FU, 0x00U)) { return 0; }
        if (!SpmiRmwSid(MT6373_SID, MT6373_REG_VRFIO18_AIF_VOS, 0x0FU, vosel)) { return 0; }
        if (!SpmiRmwSid(MT6373_SID, MT6373_REG_VRFIO18_AIF_EN, 0x03U, 0x01U)) { return 0; }
        return 1;
    } else {
        return SpmiRmwSid(MT6373_SID, MT6373_REG_VRFIO18_AIF_EN, 0x01U, 0x00U) ? 1 : 0;
    }
}

static int HwSetEt5907Ldo(void *Ctx, KCAM_U8 LdoOffset, int Enable, KCAM_U32 Mv)
{
    UCHAR curEn = 0U, regVal = 0U;
    UCHAR bit = (UCHAR)(1U << LdoOffset);
    UNREFERENCED_PARAMETER(Ctx);
    if (LdoOffset >= ET5907_MAX_LDO) { return 0; }
    if (!I2cRdReg8(6U, ET5907_I2C_ADDR7, ET5907_REG_ENABLE, &curEn)) { return 0; }
    if (Enable) {
        if (!KcamEt5907MvToReg(LdoOffset, Mv, &regVal)) { return 0; }
        if (!I2cWrReg8(6U, ET5907_I2C_ADDR7, (UCHAR)(ET5907_REG_LDO0 + LdoOffset), regVal)) { return 0; }
        curEn |= bit;
        if (!I2cWrReg8(6U, ET5907_I2C_ADDR7, ET5907_REG_ENABLE, curEn)) { return 0; }
        g.Et5907EnShadow = curEn;
        return 1;
    } else {
        curEn &= (UCHAR)(~bit);
        if (!I2cWrReg8(6U, ET5907_I2C_ADDR7, ET5907_REG_ENABLE, curEn)) { return 0; }
        g.Et5907EnShadow = curEn;
        return 1;
    }
}

static int HwSetGpioOut(void *Ctx, KCAM_U16 Pin, int High)
{
    UNREFERENCED_PARAMETER(Ctx);
    if (g.Gpio == NULL || Pin == KCAM_GPIO_NONE) { return 0; }
    GpioSetOutVal((ULONG)Pin, High ? TRUE : FALSE);
    return 1;
}

static int HwSetMclkPin(void *Ctx, KCAM_U16 Pin, int Enable)
{
    UNREFERENCED_PARAMETER(Ctx);
    if (g.Gpio == NULL) { return 0; }
    if (Enable) {
        GpioSetMode((ULONG)Pin, 1U);
    } else {
        GpioSetOutVal((ULONG)Pin, FALSE);
    }
    return 1;
}

static int HwSetMclkClk(void *Ctx, KCAM_U32 CamtgIdx, int Enable, KCAM_U32 Mhz)
{
    ULONG shift, pdnBit, updBit, fencBit, i;
    KCAM_U32 parentIdx = 0U;
    UNREFERENCED_PARAMETER(Ctx);

    if (g.VlpCksys == NULL || g.HwvAp == NULL || CamtgIdx > 3U) { return 0; }
    shift   = CamtgIdx * 8U;
    pdnBit  = 1U << (shift + 7U);
    updBit  = 1U << (16U + CamtgIdx);
    fencBit = 1U << (15U - CamtgIdx);

    if (Enable) {
        if (!KcamVlpCamtgParentForMhz(Mhz, &parentIdx)) { return 0; }
        W32(g.HwvAp, HWV_CG_9_SET, pdnBit);
        for (i = 0U; i < 300U; i++) {
            if ((R32(g.HwvAp, HWV_CG_9_DONE) & pdnBit) != 0U) { break; }
            UsWait(10U);
        }
        W32(g.VlpCksys, VLP_CLK_CFG_4_CLR, (0xFU << shift) | pdnBit);
        if (parentIdx != 0U) {
            W32(g.VlpCksys, VLP_CLK_CFG_4_SET, (parentIdx & 0xFU) << shift);
        }
        W32(g.VlpCksys, VLP_CLK_CFG_UPDATE, updBit);
        for (i = 0U; i < 300U; i++) {
            if ((R32(g.VlpCksys, VLP_CLK_CFG_UPDATE) & updBit) == 0U &&
                (R32(g.VlpCksys, VLP_FENC_MON0) & fencBit) != 0U) {
                return 1;
            }
            UsWait(10U);
        }
        return ((R32(g.VlpCksys, VLP_CLK_CFG_4) & pdnBit) == 0U) ? 1 : 0;
    } else {
        W32(g.HwvAp, HWV_CG_9_CLR, pdnBit);
        W32(g.VlpCksys, VLP_CLK_CFG_4_SET, pdnBit);
        W32(g.VlpCksys, VLP_CLK_CFG_UPDATE, updBit);
        return 1;
    }
}

static void HwDelayMs(void *Ctx, KCAM_U32 Ms)
{
    UNREFERENCED_PARAMETER(Ctx);
    MsSleep(Ms);
}

static const KCAM_HW_OPS g_HwOps = {
    NULL,
    HwSetMt6373Vbuck8,
    HwSetMt6373Vrfio18,
    HwSetEt5907Ldo,
    HwSetGpioOut,
    HwSetMclkPin,
    HwSetMclkClk,
    HwDelayMs
};

static VOID PowerDownAllCameraRails(VOID)
{
    ULONG i;
    for (i = 0U; i < KCAM_LENS_COUNT; i++) {
        KcamLensPowerOff(&g_HwOps, i);
    }
    if (EnsureI2cWestUp()) {
        (VOID)I2cWrReg8(6U, ET5907_I2C_ADDR7, ET5907_REG_ENABLE, 0x00U);
        g.Et5907EnShadow = 0U;
    }
    (VOID)HwSetMt6373Vrfio18(NULL, 0, 0U);
    (VOID)HwSetMt6373Vbuck8(NULL, 0, 0U);
    g.AnyRailTouched = FALSE;
}

/* ---- MM_HW_CCF & CAMSV1 helpers ---- */
static BOOLEAN MmccfVoteOn(ULONG setOfs, ULONG enOfs, ULONG doneOfs, ULONG setStaOfs, ULONG bit)
{
    ULONG i;
    if (g.MmHwCcf == NULL) { return FALSE; }
    W32(g.MmHwCcf, setOfs, bit);
    for (i = 0U; i < 5000U; i++) {
        if ((R32(g.MmHwCcf, doneOfs) & bit) != 0U &&
            (R32(g.MmHwCcf, setStaOfs) & bit) == 0U &&
            (R32(g.MmHwCcf, enOfs) & bit) != 0U) {
            return TRUE;
        }
        UsWait(10U);
    }
    return (BOOLEAN)((R32(g.MmHwCcf, enOfs) & bit) != 0U);
}

static VOID MmccfVoteOff(ULONG clrOfs, ULONG doneOfs, ULONG clrStaOfs, ULONG bit)
{
    ULONG i;
    if (g.MmHwCcf == NULL) { return; }
    W32(g.MmHwCcf, clrOfs, bit);
    for (i = 0U; i < 5000U; i++) {
        if ((R32(g.MmHwCcf, doneOfs) & bit) != 0U &&
            (R32(g.MmHwCcf, clrStaOfs) & bit) == 0U) {
            return;
        }
        UsWait(10U);
    }
}

static BOOLEAN MmccfClkVote(ULONG setOfs, ULONG doneOfs, ULONG bit)
{
    ULONG i;
    if (g.MmHwCcf == NULL) { return FALSE; }
    W32(g.MmHwCcf, setOfs, bit);
    for (i = 0U; i < 2000U; i++) {
        if ((R32(g.MmHwCcf, doneOfs) & bit) != 0U) {
            return TRUE;
        }
        UsWait(10U);
    }
    return FALSE;
}

static VOID CamsvSwReset(PUCHAR svBase, PUCHAR svDma, PUCHAR svScq)
{
    ULONG i;
    W32(svDma, SVDMA_SW_RST_CTL, 0U);
    W32(svDma, SVDMA_SW_RST_CTL, 1U);
    for (i = 0U; i < 2000U; i++) {
        if ((R32(svDma, SVDMA_SW_RST_CTL) & 2U) != 0U) { break; }
        UsWait(10U);
    }
    W32(svBase, SV_DCM_DIS, 0U);
    W32(svBase, SV_SW_CTL, 0U);
    W32(svBase, SV_SW_CTL, 1U);
    W32(svDma,  SVDMA_SW_RST_CTL, 0U);
    W32(svBase, SV_SW_CTL, 0U);

    W32(svScq, SVSCQ_SW_RST_CTL, 0U);
    W32(svScq, SVSCQ_SW_RST_CTL, 1U);
    for (i = 0U; i < 2000U; i++) {
        if ((R32(svScq, SVSCQ_SW_RST_CTL) & 2U) != 0U) { break; }
        UsWait(10U);
    }
    W32(svScq, SVSCQ_SW_RST_CTL, 0U);
    W32(svScq, SVSCQ_CQ_EN,     R32(svScq, SVSCQ_CQ_EN)     | (1U << 16));
    W32(svScq, SVSCQ_CQ_SUB_EN, R32(svScq, SVSCQ_CQ_SUB_EN) | (1U << 16));
    W32(svScq, SVSCQ_CQ_SUB_EN, R32(svScq, SVSCQ_CQ_SUB_EN) & ~(1U << 16));
    W32(svScq, SVSCQ_CQ_EN,     R32(svScq, SVSCQ_CQ_EN)     & ~(1U << 16));

    for (i = 0U; i < 8U; i++) {
        W32(svBase, SV_GRAB_PXL_TAG1 + 0x40U * i, 0U);
        W32(svBase, SV_GRAB_LIN_TAG1 + 0x40U * i, 0U);
    }
}

static VOID CamsvToggleDb(PUCHAR svBase)
{
    ULONG v = R32(svBase, SV_MODULE_DB);
    W32(svBase, SV_MODULE_DB, (v & ~(1U << 30)) | (1U << 26));
    UsWait(5U);
    W32(svBase, SV_MODULE_DB, (v & ~(1U << 26)) | (1U << 30));
    UsWait(5U);
}

static VOID CamsvToggleTgDb(PUCHAR svBase)
{
    ULONG v = R32(svBase, SV_PATH_CFG);
    W32(svBase, SV_PATH_CFG, v | (1U << 8));
    UsWait(5U);
    W32(svBase, SV_PATH_CFG, v & ~(1U << 8));
    UsWait(5U);
}

static VOID CamsvConfigureRaw10(PUCHAR svBase, PUCHAR svDma, PUCHAR svScq,
                               PUCHAR svInner, PUCHAR svInnerDma,
                               ULONG width, ULONG height, ULONG stride, ULONGLONG dmaPa)
{
    CamsvSwReset(svBase, svDma, svScq);

    W32(svDma, SVDMA_CON3_IMG,  0x86660555U);
    W32(svDma, SVDMA_CON2_IMG,  0x14440333U);
    W32(svDma, SVDMA_CON1_IMG,  0x12220111U);
    W32(svDma, SVDMA_CON4_IMG,  0x81110000U);
    W32(svDma, SVDMA_CON3_IMG2, 0x84000355U);
    W32(svDma, SVDMA_CON2_IMG2, 0x12AB0200U);
    W32(svDma, SVDMA_CON1_IMG2, 0x115600ABU);
    W32(svDma, SVDMA_CON4_IMG2, 0x80AB0000U);

    W32(svBase, SV_DDR_CFG,    0x16U);
    W32(svBase, SV_BW_QOS_CFG, 0x16U);

    W32(svBase, SV_DMA_EN_IMG,    1U);
    W32(svBase, SV_GROUP_TAG0,    1U);
    W32(svBase, SV_FIRST_TAG,     1U);
    W32(svBase, SV_LAST_TAG,      1U);
    W32(svBase, SV_GRAB_PXL_TAG1, (width  << 16));
    W32(svBase, SV_GRAB_LIN_TAG1, (height << 16));
    W32(svBase, SV_FORMAT_TAG1,   1U); /* SV_TG_FMT_RAW10 */
    W32(svBase, SV_CONFIG_TAG1,   0U); /* 8-pix mode */
    W32(svBase, SV_FBC0_TAG1,     (1U << 16) | (1U << 15));

    W32(svDma, SVDMA_WDMA_BASE_IMG1,    (ULONG)(dmaPa & 0xFFFFFFFFULL));
    W32(svDma, SVDMA_WDMA_MSB_IMG1,     (ULONG)(dmaPa >> 32));
    W32(svDma, SVDMA_WDMA_BASIC_IMG1,   (stride << 16) | 0x10U);
    W32(svDma, SVDMA_WDMA_SPECIAL_IMG1, 0U);
    W32(svDma, SVDMA_WDMA_AXSLC_IMG1,   0U);

    CamsvToggleDb(svBase);

    if (R32(svInnerDma, SVDMA_WDMA_BASE_IMG1) != (ULONG)(dmaPa & 0xFFFFFFFFULL)) {
        W32(svInner,    SV_DMA_EN_IMG,          1U);
        W32(svInner,    SV_GROUP_TAG0,          1U);
        W32(svInner,    SV_FIRST_TAG,           1U);
        W32(svInner,    SV_LAST_TAG,            1U);
        W32(svInner,    SV_GRAB_PXL_TAG1,       (width  << 16));
        W32(svInner,    SV_GRAB_LIN_TAG1,       (height << 16));
        W32(svInner,    SV_FORMAT_TAG1,         1U);
        W32(svInner,    SV_CONFIG_TAG1,         0U);
        W32(svInner,    SV_FBC0_TAG1,           (1U << 16) | (1U << 15));
        W32(svInnerDma, SVDMA_WDMA_BASE_IMG1,   (ULONG)(dmaPa & 0xFFFFFFFFULL));
        W32(svInnerDma, SVDMA_WDMA_MSB_IMG1,    (ULONG)(dmaPa >> 32));
        W32(svInnerDma, SVDMA_WDMA_BASIC_IMG1,  (stride << 16) | 0x10U);
    }

    W32(svBase, SV_DONE_STATUS_EN, 0x00010001U);
    W32(svBase, SV_ERR_STATUS_EN,  0xFFFFFFFFU);
    W32(svBase, SV_SOF_STATUS_EN,  0xFFFFFFFFU);
    (VOID)R32(svBase, SV_DONE_STATUS);
    (VOID)R32(svBase, SV_ERR_STATUS);
    (VOID)R32(svBase, SV_SOF_STATUS);
}

static VOID CamsvStopClean(PUCHAR svBase, PUCHAR svDma, PUCHAR svScq)
{
    W32(svBase, SV_DCM_DIS, 1U);
    W32(svBase, SV_DONE_STATUS_EN, 0U);
    W32(svBase, SV_ERR_STATUS_EN,  0U);
    W32(svBase, SV_SOF_STATUS_EN,  0U);
    W32(svBase, SV_SEN_MODE, R32(svBase, SV_SEN_MODE) | (1U << 11));
    W32(svBase, SV_VF_CON,   R32(svBase, SV_VF_CON)   & ~1U);
    CamsvToggleTgDb(svBase);
    W32(svBase, SV_SEN_MODE, R32(svBase, SV_SEN_MODE) & ~1U);
    CamsvSwReset(svBase, svDma, svScq);
    W32(svBase, SV_DMA_EN_IMG, 0U);
    W32(svBase, SV_FBC0_TAG1,  0U);
    CamsvToggleDb(svBase);
}

static VOID ProgramLarb14(PUCHAR larb14)
{
    static const ULONG bwl14[6] = { 0x02U, 0x20U, 0x14U, 0x01U, 0x02U, 0x02U };
    ULONG i;
    W32(larb14, LARB_CMD_THRT_CON,     0x00370256U);
    W32(larb14, LARB_INT_CMD_THRT_CON, 0x00370256U);
    W32(larb14, LARB_SW_FLAG,          0x00000001U);
    W32(larb14, LARB_FORCE_PREULTRA,   0x00000007U);
    W32(larb14, LARB_FORCE_ULTRA,      0x00000030U);
    for (i = 0U; i < 6U; i++) {
        W32(larb14, LARB_OSTDL_PORT0     + 4U * i, bwl14[i]);
        W32(larb14, LARB_INT_OSTDL_PORT0 + 4U * i, bwl14[i]);
    }
}

/* ============================================================================
 * MT6991 CSI_PHY_3_0 Hardware Configuration (port 2..5, D-PHY 4L & C-PHY 3T)
 * Port of MiCode bsp-klimt-v-oss camsys/isp8/cam/mtk_csi_phy_3_0/mtk_cam-seninf-hw_phy_3_0.c
 * ============================================================================ */

static VOID CsiPhyAPowerOn(PUCHAR anaBase, BOOLEAN enable)
{
    SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_L0_T0AB_EQ_OS_CAL_EN, 0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_L1_T1AB_EQ_OS_CAL_EN, 0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_L2_T1BC_EQ_OS_CAL_EN, 0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_XX_T0BC_EQ_OS_CAL_EN, 0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_XX_T0CA_EQ_OS_CAL_EN, 0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_XX_T1CA_EQ_OS_CAL_EN, 0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_0, RG_CSI0_CDPHY_OS_CAL_RSTB, 0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_0, RG_CSI0_BG_LPF_EN, 0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_0, RG_CSI0_BG_CORE_EN, 0U);
    UsWait(200U);

    if (enable) {
        SET_BITS(anaBase, CDPHY_RX_ANA_0, RG_CSI0_BG_CORE_EN, 1U);
        UsWait(30U);
        SET_BITS(anaBase, CDPHY_RX_ANA_0, RG_CSI0_BG_LPF_EN, 1U);
        UsWait(5U);
        SET_BITS(anaBase, CDPHY_RX_ANA_0, RG_CSI0_CDPHY_OS_CAL_RSTB, 1U);
        UsWait(1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_L0_T0AB_EQ_OS_CAL_EN, 1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_L1_T1AB_EQ_OS_CAL_EN, 1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_L2_T1BC_EQ_OS_CAL_EN, 1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_XX_T0BC_EQ_OS_CAL_EN, 1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_XX_T0CA_EQ_OS_CAL_EN, 1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_8, RG_CSI0_XX_T1CA_EQ_OS_CAL_EN, 1U);
        UsWait(1U);
    }
}

static VOID CsiPhyAInitOne(PUCHAR anaBase)
{
    SET_BITS(anaBase, CDPHY_RX_ANA_1,  RG_CSI0_BG_LPRX_VTL_SEL,        0x4U);
    SET_BITS(anaBase, CDPHY_RX_ANA_1,  RG_CSI0_BG_LPRX_VTH_SEL,        0x4U);
    SET_BITS(anaBase, CDPHY_RX_ANA_1,  RG_CSI0_CDPHY_EQ_DES_VREF_SEL,  0x2U);
    SET_BITS(anaBase, CDPHY_RX_ANA_2,  RG_CSI0_BG_ALP_RX_VTL_SEL,      0x4U);
    SET_BITS(anaBase, CDPHY_RX_ANA_2,  RG_CSI0_BG_ALP_RX_VTH_SEL,      0x4U);
    /* MT6991 values */
    SET_BITS(anaBase, CDPHY_RX_ANA_1,  RG_CSI0_BG_VREF_SEL,            0x4U);
    SET_BITS(anaBase, CDPHY_RX_ANA_3,  RG_CSI0_EQ_DES_VREF_SEL,        0x10U);
    SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_BW,            0x1U);
    SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS,            0x1U);
    SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_LATCH_EN,      0x1U);
    SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG0_EN,        0x0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG1_EN,        0x0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR0,           0x0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR1,           0x0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_CDPHY_EQ_OS_IS,         0x1U);

    /* R50 HS termination default (0x10) */
    SET_BITS(anaBase, CDPHY_RX_ANA_2,  RG_CSI0_L0P_T0A_HSRT_CODE,      0x10U);
    SET_BITS(anaBase, CDPHY_RX_ANA_2,  RG_CSI0_L0N_T0B_HSRT_CODE,      0x10U);
    SET_BITS(anaBase, CDPHY_RX_ANA_3,  RG_CSI0_L1P_T0C_HSRT_CODE,      0x10U);
    SET_BITS(anaBase, CDPHY_RX_ANA_3,  RG_CSI0_L1N_T1A_HSRT_CODE,      0x10U);
    SET_BITS(anaBase, CDPHY_RX_ANA_4,  RG_CSI0_L2P_T1B_HSRT_CODE,      0x10U);
    SET_BITS(anaBase, CDPHY_RX_ANA_4,  RG_CSI0_L2N_T1C_HSRT_CODE,      0x10U);

    SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_T0_CDR_FIRST_EDGE_EN, 0x0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_T1_CDR_FIRST_EDGE_EN, 0x0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_2,  RG_CSI0_CPHY_T0_CDR_SELF_CAL_EN,   0x0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_2,  RG_CSI0_CPHY_T1_CDR_SELF_CAL_EN,   0x0U);

    SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CK_DELAY,   0x4U);
    SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CK_DELAY,   0x4U);
    SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_AB_WIDTH,   0x9U);
    SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_BC_WIDTH,   0x9U);
    SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CA_WIDTH,   0x9U);
    SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_AB_WIDTH,   0x9U);
    SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_BC_WIDTH,   0x9U);
    SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CA_WIDTH,   0x9U);
    /* MT6991 disable non-ULPS mode */
    SET_BITS(anaBase, CDPHY_RX_ANA_8,  RG_CSI0_RESERVE,                0x400U);
}

static VOID CsiPhyADphyEq(PUCHAR anaBase, const KCAM_CSI_TIMING *tm)
{
    SET_BITS(anaBase, CDPHY_RX_ASYM_AFIFO_CTRL_0, L0_AFIFO_16BIT_EN, tm->En16BitMode);
    SET_BITS(anaBase, CDPHY_RX_ASYM_AFIFO_CTRL_0, L1_AFIFO_16BIT_EN, tm->En16BitMode);
    SET_BITS(anaBase, CDPHY_RX_ASYM_AFIFO_CTRL_0, L2_AFIFO_16BIT_EN, tm->En16BitMode);
    SET_BITS(anaBase, CDPHY_RX_ANA_3, RG_CSI0_CDPHY_16BIT_SEL,       tm->En16BitMode);

    if (tm->EqTier == 0U) {
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR1,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR0,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG1_EN, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG0_EN, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS,     0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_BW,     0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS_RDC, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_CDPHY_EQ_OS_IS,  0x0U);
    } else if (tm->EqTier == 1U) {
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR1,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR0,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG1_EN, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG0_EN, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS,     0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_BW,     0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS_RDC, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_CDPHY_EQ_OS_IS,  0x0U);
    } else if (tm->EqTier == 2U) {
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR1,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR0,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG1_EN, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG0_EN, 0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS,     0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_BW,     0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS_RDC, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_CDPHY_EQ_OS_IS,  0x0U);
    } else {
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR1,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR0,    0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG1_EN, 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG0_EN, 0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS,     0x2U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_BW,     0x3U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS_RDC, (tm->EqTier == 3U) ? 0x1U : 0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_CDPHY_EQ_OS_IS,  0x1U);
    }
}

static VOID CsiPhyACphyEq(PUCHAR anaBase, const KCAM_CSI_TIMING *tm)
{
    SET_BITS(anaBase, CDPHY_RX_ASYM_AFIFO_CTRL_0, L0_AFIFO_16BIT_EN, tm->En16BitMode);
    SET_BITS(anaBase, CDPHY_RX_ASYM_AFIFO_CTRL_0, L1_AFIFO_16BIT_EN, tm->En16BitMode);
    SET_BITS(anaBase, CDPHY_RX_ASYM_AFIFO_CTRL_0, L2_AFIFO_16BIT_EN, tm->En16BitMode);
    SET_BITS(anaBase, CDPHY_RX_ANA_3, RG_CSI0_CDPHY_16BIT_SEL,       tm->En16BitMode);
    W32(anaBase, CDPHY_RX_ANA_SETTING_0, 0x322U);

    SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_LDO_X26M_EN,          0x0U);
    SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_LDO_LP_EN,            0x1U);
    SET_BITS(anaBase, CDPHY_RX_ANA_3,  RG_CSI0_EQ_DES_VREF_SEL,      0x14U);
    SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_EN,              0x1U);

    if (tm->DataRate < 2500000000ULL) {
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_BW,        0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG0_EN,    0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG1_EN,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR0,       0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR1,       0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_T0_HSMODE_EN,  0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_T1_HSMODE_EN,  0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_AB_WIDTH, 0x9U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_BC_WIDTH, 0x9U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CA_WIDTH, 0x9U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CK_DELAY, 0xAU);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_AB_WIDTH, 0x9U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_BC_WIDTH, 0x9U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CA_WIDTH, 0x9U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CK_DELAY, 0xAU);
        SET_BITS(anaBase, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T0_CDR_SEL_CODE, 0xAU);
        SET_BITS(anaBase, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T1_CDR_SEL_CODE, 0xAU);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS,        0x2U);
        SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_CDPHY_EQ_OS_IS,     0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS_RDC,    0x1U);
    } else if (tm->DataRate < 4500000000ULL) {
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_BW,        0x3U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG0_EN,    0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG1_EN,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR0,       0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR1,       0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_T0_HSMODE_EN,  0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_T1_HSMODE_EN,  0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_AB_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_BC_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CA_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CK_DELAY, 0x6U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_AB_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_BC_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CA_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CK_DELAY, 0x6U);
        SET_BITS(anaBase, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T0_CDR_SEL_CODE, 0x6U);
        SET_BITS(anaBase, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T1_CDR_SEL_CODE, 0x6U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS,        0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_CDPHY_EQ_OS_IS,     0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS_RDC,    0x0U);
    } else {
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_BW,        0x3U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG0_EN,    0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_DG1_EN,    0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR0,       0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_SR1,       0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_T0_HSMODE_EN,  0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_0,  RG_CSI0_CPHY_T1_HSMODE_EN,  0x0U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_AB_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_BC_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CA_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CK_DELAY, 0x2U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_AB_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_BC_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CA_WIDTH, 0x8U);
        SET_BITS(anaBase, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CK_DELAY, 0x2U);
        SET_BITS(anaBase, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T0_CDR_SEL_CODE, 0x2U);
        SET_BITS(anaBase, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T1_CDR_SEL_CODE, 0x2U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS,        0x2U);
        SET_BITS(anaBase, CDPHY_RX_ANA_14, RG_CSI0_CDPHY_EQ_OS_IS,     0x1U);
        SET_BITS(anaBase, CDPHY_RX_ANA_5,  RG_CSI0_CDPHY_EQ_IS_RDC,    0x0U);
    }
}

static VOID ConfigureCsiPhy30AndOutmux(KCAM_STREAM *st, const KCAM_CAPTURE_MODE *m,
                                       const KCAM_CSI_TIMING *tm,
                                       KCAM_U32 *outCkEn, KCAM_U32 *outRstB)
{
    PUCHAR csiTop1  = st->CsiTop1Page + CSI_OFS_TOP1;
    PUCHAR anaA     = st->CsiPortBase + CSI_OFS_RXANA_CSIA;
    PUCHAR anaB     = st->CsiPortBase + CSI_OFS_RXANA_CSIB;
    PUCHAR dphy     = st->CsiPortBase + CSI_OFS_DPHY;
    PUCHAR cphy     = st->CsiPortBase + CSI_OFS_CPHY;
    PUCHAR macTop   = st->CsiPortBase + CSI_OFS_MAC_TOP;
    PUCHAR macCsi   = st->CsiPortBase + CSI_OFS_MAC_CSIA;
    ULONG rstShift  = (m->CsiPort - 2U) * 4U;
    ULONG topRst, asyncCfg;

    /* 1. Reset CSI port in CSI_TOP_1 (active-low SW_RESET_B bits [rstShift+3:rstShift]) */
    *outCkEn = R32(csiTop1, CSI_CSR_TOP_CK_EN);
    topRst   = R32(csiTop1, CSI_CSR_TOP_SW_RESET_B);
    W32(csiTop1, CSI_CSR_TOP_SW_RESET_B, topRst & ~(0xFU << rstShift));
    UsWait(2U);
    W32(csiTop1, CSI_CSR_TOP_SW_RESET_B, topRst | (0xFU << rstShift));
    UsWait(2U);
    *outRstB = R32(csiTop1, CSI_CSR_TOP_SW_RESET_B);

    /* Clear stale MAC & PHY IRQs */
    W32(macCsi, CSIRX_MAC_CSI2_IRQ_STATUS,    0xFFFFFFFFU);
    W32(macCsi, CSIRX_MAC_CSI2_IRQ_G1_STATUS, 0xFFFFFFFFU);
    W32(dphy,   DPHY_RX_IRQ_CLR,              0xFFFFFFFFU);
    W32(cphy,   CPHY_RX_IRQ_CLR,              0x0F0F0000U);

    /* 2. Configure VC0 / DT 0x2B (RAW10) & DT map */
    W32(macCsi, CSIRX_MAC_CSI2_S0_DI_CTRL, 0U);
    W32(macCsi, CSIRX_MAC_CSI2_FORCEDT0,   0U);
    W32(macCsi, CSIRX_MAC_CSI2_FORCEDT1,   0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_R24USERDEF_DT, RG_CSI2_USERDEF_DT_EN,        0x01U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_R24USERDEF_DT, RG_CSI2_RAW24LIKE_USERDEF_DT, 0x27U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_DT1,           RG_CSI2_RAW20_DT,             0x2FU);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_DT0,           RG_CSI2_RAW16_DT,             0x2EU);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_DT0,           RG_CSI2_RAW14_DT,             0x2DU);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_DT0,           RG_CSI2_RAW12_DT,             0x2CU);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_DT0,           RG_CSI2_RAW10_DT,             0x2BU);

    SET_BITS(macCsi, CSIRX_MAC_CSI2_S0_DI_CTRL, RG_CSI2_S0_DT_SEL,             0x2BU);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_S0_DI_CTRL, RG_CSI2_S0_VC_SEL,             0x00U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_S0_DI_CTRL, RG_CSI2_S0_DT_INTERLEAVE_MODE, 0x01U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_S0_DI_CTRL, RG_CSI2_S0_VC_INTERLEAVE_EN,   0x01U);

    /* 3. csirx_phyA_init (both A and B for 4D1C / 3-trio full port) */
    CsiPhyAInitOne(anaA);
    CsiPhyAInitOne(anaB);

    /* 4. csirx_dphy_init (settle, trail, prepare, deskew) */
    SET_BITS(dphy, DPHY_RX_DATA_LANE0_HS_PARAMETER, RG_CDPHY_RX_LD0_TRIO0_HS_SETTLE_PARAMETER, tm->SettleDt);
    SET_BITS(dphy, DPHY_RX_DATA_LANE1_HS_PARAMETER, RG_CDPHY_RX_LD1_TRIO1_HS_SETTLE_PARAMETER, tm->SettleDt);
    SET_BITS(dphy, DPHY_RX_DATA_LANE2_HS_PARAMETER, RG_CDPHY_RX_LD2_TRIO2_HS_SETTLE_PARAMETER, tm->SettleDt);
    SET_BITS(dphy, DPHY_RX_DATA_LANE3_HS_PARAMETER, RG_CDPHY_RX_LD3_TRIO3_HS_SETTLE_PARAMETER, tm->SettleDt);
    SET_BITS(dphy, DPHY_RX_CLOCK_LANE0_HS_PARAMETER, RG_DPHY_RX_LC0_HS_SETTLE_PARAMETER,       tm->SettleCk);
    SET_BITS(dphy, DPHY_RX_CLOCK_LANE1_HS_PARAMETER, RG_DPHY_RX_LC1_HS_SETTLE_PARAMETER,       tm->SettleCk);
    SET_BITS(dphy, DPHY_RX_CLOCK_LANE0_HS_PARAMETER, RG_DPHY_RX_LC0_HS_OPTION,                 0U);

    SET_BITS(dphy, DPHY_RX_DATA_LANE0_HS_PARAMETER, RG_CDPHY_RX_LD0_TRIO0_HS_PREPARE_PARAMETER, 0U);
    SET_BITS(dphy, DPHY_RX_DATA_LANE1_HS_PARAMETER, RG_CDPHY_RX_LD1_TRIO1_HS_PREPARE_PARAMETER, 0U);
    SET_BITS(dphy, DPHY_RX_DATA_LANE2_HS_PARAMETER, RG_CDPHY_RX_LD2_TRIO2_HS_PREPARE_PARAMETER, 0U);
    SET_BITS(dphy, DPHY_RX_DATA_LANE3_HS_PARAMETER, RG_CDPHY_RX_LD3_TRIO3_HS_PREPARE_PARAMETER, 0U);

    SET_BITS(dphy, DPHY_RX_DATA_LANE0_HS_PARAMETER, RG_CDPHY_RX_LD0_TRIO0_HS_TRAIL_PARAMETER, tm->HsTrail);
    SET_BITS(dphy, DPHY_RX_DATA_LANE1_HS_PARAMETER, RG_CDPHY_RX_LD1_TRIO1_HS_TRAIL_PARAMETER, tm->HsTrail);
    SET_BITS(dphy, DPHY_RX_DATA_LANE2_HS_PARAMETER, RG_CDPHY_RX_LD2_TRIO2_HS_TRAIL_PARAMETER, tm->HsTrail);
    SET_BITS(dphy, DPHY_RX_DATA_LANE3_HS_PARAMETER, RG_CDPHY_RX_LD3_TRIO3_HS_TRAIL_PARAMETER, tm->HsTrail);

    if (!m->IsCphy) {
        SET_BITS(dphy, DPHY_RX_DATA_LANE0_HS_PARAMETER, RG_CDPHY_RX_LD0_TRIO0_HS_TRAIL_EN, tm->HsTrailEn);
        SET_BITS(dphy, DPHY_RX_DATA_LANE1_HS_PARAMETER, RG_CDPHY_RX_LD1_TRIO1_HS_TRAIL_EN, tm->HsTrailEn);
        SET_BITS(dphy, DPHY_RX_DATA_LANE2_HS_PARAMETER, RG_CDPHY_RX_LD2_TRIO2_HS_TRAIL_EN, tm->HsTrailEn);
        SET_BITS(dphy, DPHY_RX_DATA_LANE3_HS_PARAMETER, RG_CDPHY_RX_LD3_TRIO3_HS_TRAIL_EN, tm->HsTrailEn);

        SET_BITS(dphy, DPHY_RX_DESKEW_CTRL,       RG_DPHY_RX_DESKEW_EN,        1U);
        SET_BITS(dphy, DPHY_RX_DESKEW_CTRL,       DPHY_RX_DESKEW_LP11_IDLE_EN, 1U);
        SET_BITS(dphy, DPHY_RX_DESKEW_CTRL,       RG_DPHY_RX_DESKEW_ACC_MODE,  0U);
        SET_BITS(dphy, DPHY_RX_DESKEW_LANE0_CTRL, DPHY_RX_DESKEW_L0_DELAY_EN,  0U);
        SET_BITS(dphy, DPHY_RX_DESKEW_LANE1_CTRL, DPHY_RX_DESKEW_L1_DELAY_EN,  0U);
        SET_BITS(dphy, DPHY_RX_DESKEW_LANE2_CTRL, DPHY_RX_DESKEW_L2_DELAY_EN,  0U);
        SET_BITS(dphy, DPHY_RX_DESKEW_LANE3_CTRL, DPHY_RX_DESKEW_L3_DELAY_EN,  0U);

        SET_BITS(dphy, DPHY_RX_DATA_LANE0_HS_PARAMETER,  RG_CDPHY_RX_LD0_TRIO0_HS_PREPARE_EN,  1U);
        SET_BITS(dphy, DPHY_RX_DATA_LANE1_HS_PARAMETER,  RG_CDPHY_RX_LD1_TRIO1_HS_PREPARE_EN,  1U);
        SET_BITS(dphy, DPHY_RX_DATA_LANE2_HS_PARAMETER,  RG_CDPHY_RX_LD2_TRIO2_HS_PREPARE_EN,  1U);
        SET_BITS(dphy, DPHY_RX_DATA_LANE3_HS_PARAMETER,  RG_CDPHY_RX_LD3_TRIO3_HS_PREPARE_EN,  1U);
        SET_BITS(dphy, DPHY_RX_CLOCK_LANE0_HS_PARAMETER, RG_DPHY_RX_LC0_HS_PREPARE_PARAMETER,  0U);
        SET_BITS(dphy, DPHY_RX_CLOCK_LANE0_HS_PARAMETER, RG_DPHY_RX_LC0_HS_PREPARE_EN,         1U);
        SET_BITS(dphy, DPHY_RX_CLOCK_LANE1_HS_PARAMETER, RG_DPHY_RX_LC1_HS_PREPARE_PARAMETER,  0U);
        SET_BITS(dphy, DPHY_RX_CLOCK_LANE1_HS_PARAMETER, RG_DPHY_RX_LC1_HS_PREPARE_EN,         1U);
    } else {
        SET_BITS(dphy, DPHY_RX_DATA_LANE0_HS_PARAMETER,  RG_CDPHY_RX_LD0_TRIO0_HS_TRAIL_EN, 0U);
        SET_BITS(dphy, DPHY_RX_DATA_LANE1_HS_PARAMETER,  RG_CDPHY_RX_LD1_TRIO1_HS_TRAIL_EN, 0U);
        SET_BITS(dphy, DPHY_RX_DATA_LANE2_HS_PARAMETER,  RG_CDPHY_RX_LD2_TRIO2_HS_TRAIL_EN, 0U);
        SET_BITS(dphy, DPHY_RX_DATA_LANE3_HS_PARAMETER,  RG_CDPHY_RX_LD3_TRIO3_HS_TRAIL_EN, 0U);
        SET_BITS(dphy, DPHY_RX_CLOCK_LANE0_HS_PARAMETER, RG_DPHY_RX_LC0_HS_PREPARE_EN,      0U);
        SET_BITS(dphy, DPHY_RX_CLOCK_LANE1_HS_PARAMETER, RG_DPHY_RX_LC1_HS_PREPARE_EN,      0U);
    }

    /* 5. csirx_cphy_init */
    SET_BITS(cphy, CPHY_RX_DETECT_CTRL_POST, RG_CPHY_RX_DATA_VALID_POST_EN, 1U);

    /* 6. csirx_mac_top_setting */
    SET_BITS(macTop, CSIRX_MAC_TOP_CTRL, RG_8PIX_SHARE_16PIX_DATA, 0U);
    if (m->IsCphy) {
        SET_BITS(macTop, CSIRX_MAC_TOP_PHY_CTRL_CSI0, PHY_SENINF_MUX0_DPHY_EN,       0U);
        SET_BITS(macTop, CSIRX_MAC_TOP_PHY_CTRL_CSI0, PHY_SENINF_MUX0_CPHY_EN,       1U);
        SET_BITS(macTop, CSIRX_MAC_TOP_PHY_CTRL_CSI0, RG_PHY_SENINF_MUX0_CPHY_MODE,  0U);
    } else {
        SET_BITS(macTop, CSIRX_MAC_TOP_PHY_CTRL_CSI0, PHY_SENINF_MUX0_CPHY_EN,       0U);
        SET_BITS(macTop, CSIRX_MAC_TOP_PHY_CTRL_CSI0, PHY_SENINF_MUX0_DPHY_EN,       1U);
    }

    /* 7. csirx_mac_csi_setting */
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_CPHY_SEL,           m->IsCphy ? 1U : 0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_8_16_PIXEL_SEL,     0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_ECC_EN,             1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_B2P_EN,             1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_IMG_PACKET_EN,      1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_SPEC_V2P0_SEL,      1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_MULTI_FRAME_VLD_EN, 1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_VS_OUTPUT_MODE,     0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_VS_OUTPUT_LEN_SEL,  0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_VS_1T,              1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_OPT, RG_CSI2_EARLY_VSYNC,        1U);

    SET_BITS(macCsi, CSIRX_MAC_CSI2_RESYNC_MERGE_CTRL, RG_CSI2_RESYNC_CYCLE_CNT,     0x1FU);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_RESYNC_MERGE_CTRL, RG_CSI2_RESYNC_CYCLE_CNT_OPT, 1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_RESYNC_MERGE_CTRL, RG_CSI2_RESYNC_DMY_CYCLE,     0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_RESYNC_MERGE_CTRL, RG_CSI2_RESYNC_DMY_CNT,       0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_RESYNC_MERGE_CTRL, RG_CSI2_RESYNC_DMY_EN,        0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_RESYNC_MERGE_CTRL, RG_CSI2_RESYNC_LRTE_EN,       0U);
    SET_BITS(cphy,   CPHY_RX_CAL_ALP_CTRL,             RG_CPHY_ALP_EN,               0U);

    /* Enable 3 lanes (C-PHY) or 4 lanes (D-PHY) */
    SET_BITS(macCsi, CSIRX_MAC_CSI2_EN, CSI2_LANE0_EN, 1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_EN, CSI2_LANE1_EN, 1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_EN, CSI2_LANE2_EN, 1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_EN, CSI2_LANE3_EN, (m->NumLanes >= 4U) ? 1U : 0U);

    W32(macCsi, CSIRX_MAC_CSI2_IRQ_EN, 0x80000000U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_DBG_CTRL, RG_CSI2_DBG_PACKET_CNT_EN, 1U);

    if (!m->IsCphy) {
        SET_BITS(macCsi, CSIRX_MAC_CSI2_HDR_MODE_0, RG_CSI2_HEADER_MODE, 0U);
        SET_BITS(macCsi, CSIRX_MAC_CSI2_HDR_MODE_0, RG_CSI2_HEADER_LEN,  0U);
    } else {
        static const ULONG hdrLenMap[5] = { 0U, 1U, 2U, 4U, 5U };
        SET_BITS(macCsi, CSIRX_MAC_CSI2_HDR_MODE_0, RG_CSI2_HEADER_MODE, 2U);
        SET_BITS(macCsi, CSIRX_MAC_CSI2_HDR_MODE_0, RG_CSI2_HEADER_LEN,  hdrLenMap[m->NumLanes & 3U]);
    }

    /* MAC v1 Size Checker 0 for VC=0, DT=0x2B (for live receive diagnostics) */
    W32(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_CTRL0,    0U);
    W32(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_EXP0,     0U);
    W32(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_RCV0,     0xFFFFFFFFU);
    W32(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_ERRSIZE0, 0xFFFFFFFFU);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_CTRL0, RG_CSI2_CHK_VC_SEL_SET0, 0U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_CTRL0, RG_CSI2_CHK_DT_SEL_SET0, 0x2BU);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_CTRL0, RG_CSI2_CHK_VC_EN_SET0,  1U);
    SET_BITS(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_CTRL0, RG_CSI2_CHK_DT_EN_SET0,  1U);

    /* 8. SENINF_TOP & SENINF_ASYNC (live MIPI, TESTMDL_SEL=0, DEBUG_EN=1 for asyncIdx) */
    W32(st->SenTop, SENINF_TOP_CTRL,         0x01000000U);
    W32(st->SenTop, SENINF_TOP_ASYNC_CG_EN,  0x0000003FU);
    W32(st->SenTop, SENINF_TOP_OUTMUX_CG_EN, 0x007FFFFFU);
    asyncCfg = R32(st->SenAsync, SENINF_ASYTOP_SENINF_ASYNC_CFG);
    asyncCfg &= ~(1U << m->AsyncIdx);          /* TESTMDL_SEL = 0 (real MIPI CSI!) */
    asyncCfg &= ~(0x3U << (8U + 2U * m->AsyncIdx)); /* MIPI_SPLIT = 0 (full port) */
    asyncCfg |=  (1U << (24U + m->AsyncIdx));  /* DEBUG_EN = 1 */
    W32(st->SenAsync, SENINF_ASYTOP_SENINF_ASYNC_CFG, asyncCfg);

    /* 9. csirx_phyA_setting + csirx_phyA_power_on (portA & portB) */
    if (!m->IsCphy) {
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_CSI0_ASYNC_OPTION,
                 (tm->DataRate < 4000000000ULL) ? 0x4U : 0x0U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_AFIFO_DUMMY_VALID_EN,          0x1U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_AFIFO_DUMMY_VALID_NUM,         0x6U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_AFIFO_DUMMY_VALID_PREPARE_NUM, 0x3U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, AFIFO_DUMMY_VALID_GAP_NUM,        0x0U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, AFIFO_DUMMY_VALID_DESKEW_EN,      0x1U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_SPLIT_EN,                      0x0U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_0, CSR_ASYNC_FIFO_GATING_SEL,        0x2U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_0, DPHY_SYNC_INIT_EXTEND_EN,         0x0U);

        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_CPHY_EN,          0U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_CPHY_EN,          0U);
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L0_CKMODE_EN, 0U);
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L1_CKMODE_EN, 0U);
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L2_CKMODE_EN, 0U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L0_CKMODE_EN, 0U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L1_CKMODE_EN, 0U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L2_CKMODE_EN, 0U);
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L0_CKSEL,     1U);
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L1_CKSEL,     1U);
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L2_CKSEL,     1U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L0_CKSEL,     1U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L1_CKSEL,     1U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L2_CKSEL,     1U);
        /* 4D1C clock is on A-L2 */
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_DPHY_L2_CKMODE_EN, 1U);
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_CPHY_T0_HSMODE_EN, 1U);
        SET_BITS(anaA, CDPHY_RX_ANA_0, RG_CSI0_CPHY_T1_HSMODE_EN, 1U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_CPHY_T0_HSMODE_EN, 1U);
        SET_BITS(anaB, CDPHY_RX_ANA_0, RG_CSI0_CPHY_T1_HSMODE_EN, 1U);
        SET_BITS(anaA, CDPHY_RX_ANA_14, RG_CSI0_LDO_X26M_EN,      0U);
        SET_BITS(anaA, CDPHY_RX_ANA_14, RG_CSI0_LDO_LP_EN,        1U);
        SET_BITS(anaB, CDPHY_RX_ANA_14, RG_CSI0_LDO_X26M_EN,      0U);
        SET_BITS(anaB, CDPHY_RX_ANA_14, RG_CSI0_LDO_LP_EN,        1U);

        CsiPhyADphyEq(anaA, tm);
        CsiPhyADphyEq(anaB, tm);
    } else {
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_CSI0_ASYNC_OPTION,             0xCU);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_AFIFO_DUMMY_VALID_EN,          0x1U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_AFIFO_DUMMY_VALID_NUM,         0x6U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, AFIFO_DUMMY_VALID_GAP_NUM,        0x1U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_AFIFO_DUMMY_VALID_PREPARE_NUM, 0x0U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, AFIFO_DUMMY_VALID_DESKEW_EN,      0x1U);
        SET_BITS(anaA, CDPHY_RX_ANA_SETTING_1, RG_SPLIT_EN,                      0x0U);

        CsiPhyACphyEq(anaA, tm);
        CsiPhyACphyEq(anaB, tm);
    }

    CsiPhyAPowerOn(anaA, TRUE);
    CsiPhyAPowerOn(anaB, TRUE);

    /* 10. csirx_dphy_setting / csirx_cphy_setting */
    if (!m->IsCphy) {
        SET_BITS(dphy, DPHY_RX_LANE_EN, DPHY_RX_LC0_EN, 1U);
        SET_BITS(dphy, DPHY_RX_LANE_EN, DPHY_RX_LC1_EN, 0U);
        SET_BITS(dphy, DPHY_RX_LANE_EN, DPHY_RX_LD0_EN, 1U);
        SET_BITS(dphy, DPHY_RX_LANE_EN, DPHY_RX_LD1_EN, 1U);
        SET_BITS(dphy, DPHY_RX_LANE_EN, DPHY_RX_LD2_EN, 1U);
        SET_BITS(dphy, DPHY_RX_LANE_EN, DPHY_RX_LD3_EN, 1U);

        SET_BITS(dphy, DPHY_RX_LANE_SELECT, RG_DPHY_RX_LC0_SEL, 2U);
        SET_BITS(dphy, DPHY_RX_LANE_SELECT, RG_DPHY_RX_LC1_SEL, 0U);
        SET_BITS(dphy, DPHY_RX_LANE_SELECT, RG_DPHY_RX_LD0_SEL, 1U);
        SET_BITS(dphy, DPHY_RX_LANE_SELECT, RG_DPHY_RX_LD1_SEL, 3U);
        SET_BITS(dphy, DPHY_RX_LANE_SELECT, RG_DPHY_RX_LD2_SEL, 0U);
        SET_BITS(dphy, DPHY_RX_LANE_SELECT, RG_DPHY_RX_LD3_SEL, 4U);

        SET_BITS(anaA, CDPHY_RX_ASYM_AFIFO_CTRL_0, L0_AFIFO_FLUSH_EN, 1U);
        SET_BITS(anaA, CDPHY_RX_ASYM_AFIFO_CTRL_0, L1_AFIFO_FLUSH_EN, 1U);
        SET_BITS(anaB, CDPHY_RX_ASYM_AFIFO_CTRL_0, L0_AFIFO_FLUSH_EN, 1U);
        SET_BITS(anaB, CDPHY_RX_ASYM_AFIFO_CTRL_0, L1_AFIFO_FLUSH_EN, 1U);

        SET_BITS(dphy, DPHY_RX_LANE_SELECT, DPHY_RX_CK_DATA_MUX_EN,  1U);
        SET_BITS(dphy, DPHY_RX_HS_RX_EN_SW, RG_DPHY_PHY_PN_SWAP_EN,  0U);
        SET_BITS(dphy, DPHY_DPHYV21_CTRL,   RG_DPHY_RX_SYNC_METH_SEL, 1U);
        W32(dphy, DPHY_RX_SPARE0, 0xF1U);
        SET_BITS(dphy, DPHY_RX_IRQ_EN, RG_DPHY_RX_ERR_SOT_SYNC_HS_L0_IRQ_EN, 1U);
    } else {
        SET_BITS(cphy, CPHY_RX_CTRL,       CPHY_RX_TR0_LPRX_EN,       1U);
        SET_BITS(cphy, CPHY_RX_CTRL,       CPHY_RX_TR1_LPRX_EN,       1U);
        SET_BITS(cphy, CPHY_RX_CTRL,       CPHY_RX_TR2_LPRX_EN,       1U);
        SET_BITS(cphy, CPHY_VALID_PIPE_EN, CPHY_TRIO0_VALID_PIPE_EN,  1U);
        SET_BITS(cphy, CPHY_VALID_PIPE_EN, CPHY_TRIO1_VALID_PIPE_EN,  1U);
        SET_BITS(cphy, CPHY_VALID_PIPE_EN, CPHY_TRIO2_VALID_PIPE_EN,  1U);
        W32(dphy, DPHY_RX_SPARE0, 0xF1U);
        W32(cphy, CPHY_RX_IRQ_EN, 0x0F0F0000U);
    }

    /* 11. Xiaomi custom per-lens EQ & CDR delay overrides (exact __XIAOMI_CAMERA__) */
    if (m->EqEn != 0U) {
        SET_BITS(anaA, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_BW,     m->EqBw);
        SET_BITS(anaA, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_DG0_EN, 0U);
        SET_BITS(anaA, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_SR0,    0U);
        SET_BITS(anaA, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_DG1_EN, 0U);
        SET_BITS(anaA, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_SR1,    0U);
        SET_BITS(anaB, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_BW,     m->EqBw);
        SET_BITS(anaB, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_DG0_EN, 0U);
        SET_BITS(anaB, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_SR0,    0U);
        SET_BITS(anaB, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_DG1_EN, 0U);
        SET_BITS(anaB, CDPHY_RX_ANA_5, RG_CSI0_CDPHY_EQ_SR1,    0U);
    }
    if (m->IsCphy && m->CdrDelayEn != 0U && m->CdrDelay <= 31U) {
        SET_BITS(anaA, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CK_DELAY, m->CdrDelay);
        SET_BITS(anaA, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T0_CDR_SEL_CODE, m->CdrDelay);
        SET_BITS(anaA, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CK_DELAY, m->CdrDelay);
        SET_BITS(anaA, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T1_CDR_SEL_CODE, m->CdrDelay);
        SET_BITS(anaB, CDPHY_RX_ANA_6,  RG_CSI0_CPHY_T0_CDR_CK_DELAY, m->CdrDelay);
        SET_BITS(anaB, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T0_CDR_SEL_CODE, m->CdrDelay);
        SET_BITS(anaB, CDPHY_RX_ANA_7,  RG_CSI0_CPHY_T1_CDR_CK_DELAY, m->CdrDelay);
        SET_BITS(anaB, CDPHY_RX_ANA_13, RG_CSI0_CPHY_T1_CDR_SEL_CODE, m->CdrDelay);
    }

    /* 12. Configure OUTMUX0 -> route asyncIdx (sen=0, VC=0, DT=0x2B) -> CAMSV1 */
    W32(st->Outmux0, SENINF_OUTMUX_SW_RST, 1U);
    UsWait(2U);
    W32(st->Outmux0, SENINF_OUTMUX_SW_RST, 0U);
    W32(st->Outmux0, SENINF_OUTMUX_IRQ_STATUS, 0xFFFFFFFFU);

    W32(st->Outmux0, SENINF_OUTMUX_SW_CONFIG_MODE,  0U);
    W32(st->Outmux0, SENINF_OUTMUX_PIX_MODE,        0U); /* 8-pix mode */
    W32(st->Outmux0, SENINF_OUTMUX_SOURCE_CONFIG_0, (m->AsyncIdx << 4));
    W32(st->Outmux0, SENINF_OUTMUX_SRC_SEL,         (m->AsyncIdx << 4));
    W32(st->Outmux0, SENINF_OUTMUX_SOURCE_CONFIG_1, 0U); /* TAG0 VC=0 */
    W32(st->Outmux0, SENINF_OUTMUX_TAG_VCDT_FILT_0, 0x002B0001U); /* EN=1, VC=0, DT=0x2B */
    W32(st->Outmux0, SENINF_OUTMUX_TAG_SIZE_0,      ((m->Height - 1U) << 16) | m->Width);
    W32(st->Outmux0, SENINF_OUTMUX_CAM_CFG_RDY,     1U);
    W32(st->Outmux0, SENINF_OUTMUX_SW_CFG_DONE,     1U);
}

/* ---- Sensor AE (Exposure / FrameLength / Gain), StreamOn/Off, TestPattern, VCM ---- */
static VOID SensorApplyExposureGain(KCAM_U32 lensIdx, KCAM_U32 expLines, KCAM_U32 frameLen, KCAM_U16 gainReg)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(lensIdx);
    PUCHAR base = NULL;
    if (s == NULL || !PrepareI2cBus(s->I2cBusId, &base, NULL)) {
        return;
    }

    switch (lensIdx) {
    case KCAM_LENS_WIDE: /* OVX9100: 16->8, unshifted 24-bit exp/FL, 16-bit Q8 gain */
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3840U, (UCHAR)((frameLen >> 16) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x380EU, (UCHAR)((frameLen >> 8) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x380FU, (UCHAR)(frameLen & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3500U, (UCHAR)((expLines >> 16) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3501U, (UCHAR)((expLines >> 8) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3502U, (UCHAR)(expLines & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3508U, (UCHAR)((gainReg >> 8) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3509U, (UCHAR)(gainReg & 0xFFU));
        break;

    case KCAM_LENS_ULTRA: /* OV13B: 16->8, group hold 0x3208, auto_extend 0x3822=0x14 */
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3208U, 0x00U);
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3822U, 0x14U);
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x380EU, (UCHAR)((frameLen >> 8) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x380FU, (UCHAR)(frameLen & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3500U, (UCHAR)((expLines >> 16) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3501U, (UCHAR)((expLines >> 8) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3502U, (UCHAR)(expLines & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3508U, (UCHAR)((gainReg >> 8) & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3509U, (UCHAR)(gainReg & 0xFFU));
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3208U, 0x10U);
        (VOID)I2cWrReg16Val8Raw(base, s->SensorAddr7, 0x3208U, 0xA0U);
        break;

    case KCAM_LENS_FRONT: /* S5KKDS: 16->16 BE, group hold 0x0104 (u8) */
    case KCAM_LENS_TELE:  /* S5KJN5: 16->16 BE, group hold 0x0104 (u8) */
        (VOID)I2cWrReg16Val8Raw(base,  s->SensorAddr7, 0x0104U, 0x01U);
        if (lensIdx == KCAM_LENS_TELE) {
            (VOID)I2cWrReg16Val16Raw(base, s->SensorAddr7, 0x0702U, 0x0000U);
            (VOID)I2cWrReg16Val16Raw(base, s->SensorAddr7, 0x0704U, 0x0000U);
        }
        (VOID)I2cWrReg16Val16Raw(base, s->SensorAddr7, 0x0340U, (USHORT)(frameLen & 0xFFFFU));
        (VOID)I2cWrReg16Val16Raw(base, s->SensorAddr7, 0x0202U, (USHORT)(expLines & 0xFFFFU));
        (VOID)I2cWrReg16Val16Raw(base, s->SensorAddr7, 0x0204U, gainReg);
        (VOID)I2cWrReg16Val8Raw(base,  s->SensorAddr7, 0x0104U, 0x00U);
        break;

    default:
        break;
    }
}

static VOID SensorSetStream(KCAM_U32 lensIdx, BOOLEAN on)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(lensIdx);
    KCAM_U32 w = 0U, e = 0U;
    if (s == NULL) { return; }

    if (lensIdx == KCAM_LENS_WIDE) {
        if (on) {
            WriteSensorTable(s->I2cBusId, s->SensorAddr7, FALSE, g_WideStreamOnTbl,
                             ARRAYSIZE(g_WideStreamOnTbl), &w, &e);
        } else {
            WriteSensorTable(s->I2cBusId, s->SensorAddr7, FALSE, g_WideStreamOffTbl,
                             ARRAYSIZE(g_WideStreamOffTbl), &w, &e);
        }
    } else {
        (VOID)I2cWrReg16Val8(s->I2cBusId, s->SensorAddr7, 0x0100U, on ? 0x01U : 0x00U);
    }
}

static VOID SensorSetTestPattern(KCAM_U32 lensIdx, BOOLEAN enable)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(lensIdx);
    if (s == NULL) { return; }
    switch (lensIdx) {
    case KCAM_LENS_WIDE:
        (VOID)I2cWrReg16Val8(s->I2cBusId, s->SensorAddr7, 0x50C1U, enable ? 0x01U : 0x00U);
        (VOID)I2cWrReg16Val8(s->I2cBusId, s->SensorAddr7, 0x50C2U, enable ? 0x01U : 0x00U);
        break;
    case KCAM_LENS_ULTRA:
        (VOID)I2cWrReg16Val8(s->I2cBusId, s->SensorAddr7, 0x5080U, enable ? 0x80U : 0x00U);
        break;
    case KCAM_LENS_FRONT:
        (VOID)I2cWrReg16Val16(s->I2cBusId, s->SensorAddr7, 0x0600U, enable ? 0x0002U : 0x0000U);
        break;
    case KCAM_LENS_TELE:
        (VOID)I2cWrReg16Val16(s->I2cBusId, s->SensorAddr7, 0xFCFCU, 0x4000U);
        (VOID)I2cWrReg16Val16(s->I2cBusId, s->SensorAddr7, 0x0600U, enable ? 0x0002U : 0x0000U);
        break;
    default:
        break;
    }
}

/*
 * Xiaomi AK7317 (Wide) & AK7318 (Tele) VCM control (I2C 7-bit 0x0C)
 * Sequence as used by the phone's own camera software:
 *   Wakeup  : >= 10ms after AFVDD -> {0x02, 0x00} (Active) -> 3ms -> {0x00, 0x7D}, {0x01, 0x00}
 *   Move    : 10-bit DAC (0..1023) -> {0x00, pos >> 2}, {0x01, (pos & 3) << 6} -> 12ms settle
 *   Hall    : read 0x84 (MSB) + 0x85 (LSB)
 *   Standby : soft-park {0x00, 0x7D}, {0x01, 0x00} -> 5ms -> {0x02, 0x40} before AFVDD power-off
 */
static VOID VcmWakeupAk731x(KCAM_STREAM *st, KCAM_U32 lensIdx)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(lensIdx);
    if (s == NULL || s->VcmAddr7 == 0U) { return; }

    /* Ensure >= 10ms elapsed since AFVDD rail came up (PostRstDelayMs + chip ID probe + 5ms) */
    MsSleep(5U);
    if (I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x02U, 0x00U)) {
        MsSleep(3U);
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x00U, 0x7DU);
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x01U, 0x00U);
        MsSleep(5U);
        st->VcmActive = TRUE;
        st->CurVcmPos = 500U;
    }
}

static VOID VcmParkStandby(KCAM_STREAM *st)
{
    const KCAM_LENS_SPEC *s;
    if (!st->VcmActive) { return; }
    s = KcamGetLensSpec(st->LensIdx);
    if (s != NULL && s->VcmAddr7 != 0U) {
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x00U, 0x7DU);
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x01U, 0x00U);
        MsSleep(5U);
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x02U, 0x40U);
        MsSleep(2U);
    }
    st->VcmActive = FALSE;
}

static KCAM_U32 ReadVcmHallRaw(KCAM_U32 lensIdx)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(lensIdx);
    UCHAR msb = 0U, lsb = 0U;
    if (s == NULL || s->VcmAddr7 == 0U) { return 0U; }
    if (I2cRdReg8(s->I2cBusId, s->VcmAddr7, 0x84U, &msb) &&
        I2cRdReg8(s->I2cBusId, s->VcmAddr7, 0x85U, &lsb)) {
        return 0x80000000U | (((KCAM_U32)msb) << 8) | (KCAM_U32)lsb;
    }
    return 0U;
}

static VOID MoveVcm(KCAM_STREAM *st, KCAM_U32 lensIdx, KCAM_U32 mode, KCAM_U32 pos)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(lensIdx);
    if (s == NULL || s->VcmAddr7 == 0U || mode == 0U) { return; }
    if (pos > 1023U) { pos = 1023U; }

    if (mode == 1U) {
        /* AK7317 (Wide) / AK7318 (Tele): 0x02=0x00 (active), 0x00=pos>>2, 0x01=(pos&3)<<6 */
        if (!st->VcmActive) {
            (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x02U, 0x00U);
            MsSleep(3U);
            st->VcmActive = TRUE;
        }
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x00U, (UCHAR)(pos >> 2));
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x01U, (UCHAR)((pos & 3U) << 6));
        MsSleep(12U); /* mechanical settling time for voice-coil closed-loop PID */
    } else if (mode == 2U) {
        /* DW9800 / GT9778 style: 0x02=0x00 (active), 0x03=pos>>8, 0x04=pos&0xFF */
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x02U, 0x00U);
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x03U, (UCHAR)((pos >> 8) & 0x03U));
        (VOID)I2cWrReg8(s->I2cBusId, s->VcmAddr7, 0x04U, (UCHAR)(pos & 0xFFU));
        MsSleep(10U);
    }
}

/* ---- Stop & clean up any active live streaming session ---- */
static VOID StopStreamInternal(VOID)
{
    KCAM_STREAM *st = &g.Stream;

    if (!st->Active && !st->VmmOn && !st->LensPowered && st->DmaBuf == NULL) {
        return;
    }

    /* 1. Stop sensor stream first */
    if (st->SensorStreaming) {
        SensorSetStream(st->LensIdx, FALSE);
        MsSleep(5U);
        st->SensorStreaming = FALSE;
    }

    /* 2. Stop CAMSV1 & OUTMUX0 */
    if (st->SvBase != NULL && st->SvDma != NULL && st->SvScq != NULL) {
        CamsvStopClean(st->SvBase, st->SvDma, st->SvScq);
    }
    if (st->Outmux0 != NULL) {
        W32(st->Outmux0, SENINF_OUTMUX_TAG_VCDT_FILT_0, 0U);
        W32(st->Outmux0, SENINF_OUTMUX_SW_RST, 1U);
        UsWait(2U);
        W32(st->Outmux0, SENINF_OUTMUX_SW_RST, 0U);
    }

    /* 3. Power off CSI PHY analog */
    if (st->CsiPortBase != NULL) {
        CsiPhyAPowerOn(st->CsiPortBase + CSI_OFS_RXANA_CSIA, FALSE);
        CsiPhyAPowerOn(st->CsiPortBase + CSI_OFS_RXANA_CSIB, FALSE);
    }

    /* 4. Soft-park AK7317/AK7318 VCM to standby BEFORE cutting AFVDD, then power down rails */
    if (st->LensPowered) {
        VcmParkStandby(st);
        PowerDownAllCameraRails();
        st->LensPowered = FALSE;
    }

    /* 5. Unmap CAMSYS & CSI MMIO BEFORE cutting CAMSYS power */
    UnmapPhys(&st->CsiPortBase, CSI_PORT_MAP_SIZE);
    UnmapPhys(&st->CsiTop1Page, 0x1000U);
    UnmapPhys(&st->SvInnerDma,  0x1000U);
    UnmapPhys(&st->SvInner,     0x1000U);
    UnmapPhys(&st->SvScq,       0x1000U);
    UnmapPhys(&st->SvDma,       0x1000U);
    UnmapPhys(&st->SvBase,      0x1000U);
    UnmapPhys(&st->SenAsync,    0x1000U);
    UnmapPhys(&st->SenTop,      0x1000U);
    UnmapPhys(&st->Outmux0,     0x1000U);
    UnmapPhys(&st->Larb14,      0x1000U);
    UnmapPhys(&st->CamVcore,    0x1000U);
    UnmapPhys(&st->CamMain,     0x1000U);

    /* 6. Release MM_HW_CCF clocks & power domains in strict reverse order */
    if (st->CkOn && g.MmHwCcf != NULL) {
        ULONG m0Clr = (1U << 0) | (1U << 1) | (1U << 3) | (1U << 4) |
                      (1U << 9) | (1U << 10) | (1U << 11) |
                      (1U << 16) | (1U << 17) | (1U << 18) | (1U << 19) | (1U << 27);
        W32(g.MmHwCcf, MMCCF_CAM_M0_CLR, m0Clr);
        W32(g.MmHwCcf, MMCCF_CK30_CLR, 0x80808080U);
        W32(g.MmHwCcf, MMCCF_CK31_CLR, 0x00008080U);
        W32(g.MmHwCcf, MMCCF_CK32_CLR, 0x00008080U);
        st->CkOn = FALSE;
    }
    if (st->CsiRxOn) {
        MmccfVoteOff(MMCCF_MTCMOS2_CLR, MMCCF_MTCMOS2_DONE, MMCCF_MTCMOS2_CLR_STA,
                     BIT_PD_CSI_BS_RX | BIT_PD_CSI_LS_RX);
        st->CsiRxOn = FALSE;
    }
    if (st->MainOn) {
        MmccfVoteOff(MMCCF_MTCMOS1_CLR, MMCCF_MTCMOS1_DONE, MMCCF_MTCMOS1_CLR_STA, BIT_PD_CAM_MAIN);
        st->MainOn = FALSE;
    }
    if (st->VcoreOn) {
        MmccfVoteOff(MMCCF_MTCMOS1_CLR, MMCCF_MTCMOS1_DONE, MMCCF_MTCMOS1_CLR_STA, BIT_PD_CAM_VCORE);
        st->VcoreOn = FALSE;
    }
    if (st->VmmOn) {
        MmccfVoteOff(MMCCF_BK2_CLR, MMCCF_BK2_DONE, MMCCF_BK2_CLR_STA, BIT_PD_VMM_BUCK);
        st->VmmOn = FALSE;
    }

    /* 7. Free contiguous DMA buffer */
    if (st->DmaBuf != NULL) {
        MmFreeContiguousMemorySpecifyCache(st->DmaBuf, st->DmaAllocBytes, MmNonCached);
        st->DmaBuf = NULL;
        st->DmaAllocBytes = 0U;
    }

    st->Active    = FALSE;
    st->OwnerFile = NULL;
    GuardEnd();
}

/* ============================================================================
 * Phase 2 IOCTL Handlers: STREAM_START / STREAM_GRAB / STREAM_STOP
 * ============================================================================ */
static VOID DoStreamStart(PFILE_OBJECT ownerFile, const KCAM_STREAM_START_IN *in,
                          KCAM_STREAM_START_OUT *out)
{
    const KCAM_LENS_SPEC    *s = KcamGetLensSpec(in->LensIdx);
    const KCAM_CAPTURE_MODE *m = KcamGetCaptureMode(in->LensIdx);
    KCAM_STREAM             *st = &g.Stream;
    KCAM_CSI_TIMING          tm;
    KCAM_U32                 errStep = 0U;
    PHYSICAL_ADDRESS         lowPa, highPa, boundPa, dmaPa;
    PUCHAR                   i2cBase = NULL;
    USHORT                   chipId = 0U;
    ULONG                    m0Mask, m1Mask, r;

    RtlZeroMemory(out, sizeof(*out));
    out->Version = KCAM_DRV_VERSION;
    out->LensIdx = in->LensIdx;

    /* Always cleanly stop any previous stream first */
    StopStreamInternal();

    if (s == NULL || m == NULL) {
        out->Status = 1U;
        return;
    }
    if (g.MmHwCcf == NULL || g.Cksys2 == NULL || g.MmSmmu == NULL) {
        out->Status = 2U;
        return;
    }

    RtlZeroMemory(st, sizeof(*st));
    st->OwnerFile  = ownerFile;
    st->LensIdx    = m->LensIdx;
    st->Width      = m->Width;
    st->Height     = m->Height;
    st->Stride     = m->Stride;
    st->FrameBytes = m->Stride * m->Height;
    st->BayerOrder = m->BayerOrder;
    st->CsiPort    = m->CsiPort;
    st->AsyncIdx   = m->AsyncIdx;
    st->IsCphy     = m->IsCphy;
    st->NumLanes   = m->NumLanes;

    out->Width      = st->Width;
    out->Height     = st->Height;
    out->Stride     = st->Stride;
    out->FrameBytes = st->FrameBytes;
    out->BayerOrder = st->BayerOrder;
    out->CsiPort    = st->CsiPort;
    out->AsyncIdx   = st->AsyncIdx;
    out->IsCphy     = st->IsCphy;
    out->NumLanes   = st->NumLanes;

    GuardBegin();

    /* Stage 1: Allocate contiguous non-cached DMA buffer (<4 GB preferred, <64 GB fallback) */
    st->DmaAllocBytes = ((SIZE_T)st->FrameBytes + 0xFFFU) & ~((SIZE_T)0xFFFU);
    lowPa.QuadPart    = 0LL;
    highPa.QuadPart   = 0xFFFFFFFFLL;
    boundPa.QuadPart  = 0LL;
    st->DmaBuf = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(
        st->DmaAllocBytes, lowPa, highPa, boundPa, MmNonCached);
    if (st->DmaBuf == NULL) {
        highPa.QuadPart = 0x0FFFFFFFFFLL; /* 36-bit PA supported by WDMA_MSB_IMG1 */
        st->DmaBuf = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(
            st->DmaAllocBytes, lowPa, highPa, boundPa, MmNonCached);
    }
    if (st->DmaBuf == NULL) {
        out->Status = 10U;
        goto fail;
    }
    dmaPa = MmGetPhysicalAddress(st->DmaBuf);
    st->DmaPhysAddr  = (KCAM_U64)dmaPa.QuadPart;
    out->DmaPhysAddr = st->DmaPhysAddr;
    out->StageReached = 1U;

    /* Stage 2: Verify MM-SMMU bypass */
    if ((R32(g.MmSmmu, SMMU_CR0) & 1U) != 0U) {
        out->Status = 11U;
        goto fail;
    }
    out->StageReached = 2U;

    /* Stage 3: Power ON VMM Buck -> CAM_VCORE -> CAM_MAIN -> CSI_BS/LS_RX */
    st->VmmOn = MmccfVoteOn(MMCCF_BK2_SET, MMCCF_BK2_EN, MMCCF_BK2_DONE, MMCCF_BK2_SET_STA, BIT_PD_VMM_BUCK);
    if (!st->VmmOn) { out->Status = 12U; goto fail; }
    MsSleep(2U);

    st->VcoreOn = MmccfVoteOn(MMCCF_MTCMOS1_SET, MMCCF_MTCMOS1_EN, MMCCF_MTCMOS1_DONE, MMCCF_MTCMOS1_SET_STA, BIT_PD_CAM_VCORE);
    if (!st->VcoreOn) { out->Status = 13U; goto fail; }
    MsSleep(1U);

    st->MainOn = MmccfVoteOn(MMCCF_MTCMOS1_SET, MMCCF_MTCMOS1_EN, MMCCF_MTCMOS1_DONE, MMCCF_MTCMOS1_SET_STA, BIT_PD_CAM_MAIN);
    if (!st->MainOn) { out->Status = 14U; goto fail; }
    MsSleep(1U);

    st->CsiRxOn = MmccfVoteOn(MMCCF_MTCMOS2_SET, MMCCF_MTCMOS2_EN, MMCCF_MTCMOS2_DONE, MMCCF_MTCMOS2_SET_STA,
                              BIT_PD_CSI_BS_RX | BIT_PD_CSI_LS_RX);
    if (!st->CsiRxOn) { out->Status = 15U; goto fail; }
    MsSleep(1U);
    out->StageReached = 3U;

    /* Stage 4: Enable ALL SENINF0..5 + CAM + CAMTM clocks */
    (VOID)MmccfClkVote(MMCCF_CK30_SET, MMCCF_CK30_DONE, 0x80808080U);
    (VOID)MmccfClkVote(MMCCF_CK31_SET, MMCCF_CK31_DONE, 0x00008080U);
    (VOID)MmccfClkVote(MMCCF_CK32_SET, MMCCF_CK32_DONE, 0x00008080U);
    if ((R32(g.Cksys2, CKSYS2_FENC_MON0) & 0xFCC00000U) != 0xFCC00000U) {
        W32(g.Cksys2, CKSYS2_CLK_CFG_0_CLR, 0x80808080U);
        W32(g.Cksys2, CKSYS2_CLK_CFG_1_CLR, 0x00008080U);
        W32(g.Cksys2, CKSYS2_CLK_CFG_2_CLR, 0x00008080U);
        W32(g.Cksys2, CKSYS2_CLK_CFG_UPDATE, 0x0000033FU);
        MsSleep(1U);
    }
    st->CkOn = TRUE;
    out->Cksys2Fenc0 = R32(g.Cksys2, CKSYS2_FENC_MON0);
    if ((out->Cksys2Fenc0 & ((1U << (31U - m->CsiPort)) | (1U << 23))) == 0U) {
        out->Status = 16U;
        goto fail;
    }
    out->StageReached = 4U;

    /* Stage 5: Map CAMSYS + CSI_TOP_1 + CSI_PORT blocks */
    st->CamMain     = MapPhys(PA_CAM_MAIN_R1A,     0x1000U, 0U);
    st->CamVcore    = MapPhys(PA_CAM_VCORE_R1A,    0x1000U, 0U);
    st->Larb14      = MapPhys(PA_SMI_LARB14,       0x1000U, 0U);
    st->Outmux0     = MapPhys(PA_OUTMUX0,          0x1000U, 0U);
    st->SenTop      = MapPhys(PA_SENINF_TOP,       0x1000U, 0U);
    st->SenAsync    = MapPhys(PA_SENINF_ASYNC,     0x1000U, 0U);
    st->SvBase      = MapPhys(PA_CAMSV1_BASE,      0x1000U, 0U);
    st->SvDma       = MapPhys(PA_CAMSV1_DMA,       0x1000U, 0U);
    st->SvScq       = MapPhys(PA_CAMSV1_SCQ,       0x1000U, 0U);
    st->SvInner     = MapPhys(PA_CAMSV1_INNER,     0x1000U, 0U);
    st->SvInnerDma  = MapPhys(PA_CAMSV1_INNER_DMA, 0x1000U, 0U);
    st->CsiTop1Page = MapPhys(PA_CSI_PORT2_BASE,   0x1000U, 0U);
    st->CsiPortBase = MapPhys(PA_CSI_PORT2_BASE + (ULONGLONG)(m->CsiPort - 2U) * 0x8000ULL,
                              CSI_PORT_MAP_SIZE, 0U);
    if (st->CamMain == NULL || st->CamVcore == NULL || st->Larb14 == NULL ||
        st->Outmux0 == NULL || st->SenTop == NULL || st->SenAsync == NULL ||
        st->SvBase == NULL || st->SvDma == NULL || st->SvScq == NULL ||
        st->SvInner == NULL || st->SvInnerDma == NULL ||
        st->CsiTop1Page == NULL || st->CsiPortBase == NULL) {
        out->Status = 17U;
        goto fail;
    }

    /* Ungate CAM_VCORE & CAM_MAIN CGs + configure SMI LARB14 */
    W32(st->CamVcore, CAM_V0_INV, R32(st->CamVcore, CAM_V0_INV) | 0x3U);
    W32(st->CamVcore, CAM_V1_CLR, 0x3U);
    m0Mask = (1U << 0) | (1U << 1) | (1U << 3) | (1U << 4) |
             (1U << 9) | (1U << 10) | (1U << 11) |
             (1U << 16) | (1U << 17) | (1U << 18) | (1U << 19) | (1U << 27);
    (VOID)MmccfClkVote(MMCCF_CAM_M0_SET, MMCCF_CAM_M0_DONE, m0Mask);
    W32(st->CamMain, CAM_M0_CLR, m0Mask);
    m1Mask = (1U << 0) | (1U << 5);
    W32(st->CamMain, CAM_M1_CLR, m1Mask);
    W32(st->CamMain, CAM_M2_INV, R32(st->CamMain, CAM_M2_INV) | 0x27U);
    UsWait(20U);
    ProgramLarb14(st->Larb14);
    out->StageReached = 5U;

    /* Stage 6: Power ON camera sensor rails + MCLK + RST & verify I2C Chip ID */
    if (!EnsureI2cWestUp() || !EnsureI2cNorthUp()) {
        out->Status = 18U;
        goto fail;
    }
    g.AnyRailTouched = TRUE;
    st->LensPowered  = TRUE;
    if (!KcamLensPowerOn(&g_HwOps, m->LensIdx, &errStep)) {
        out->Status = 20U + errStep;
        goto fail;
    }
    if (!PrepareI2cBus(s->I2cBusId, &i2cBase, NULL)) {
        out->Status = 40U;
        goto fail;
    }
    if (!I2cRdReg16Be16(s->I2cBusId, s->SensorAddr7, s->SensorIdReg, &chipId)) {
        out->Status = 41U;
        goto fail;
    }
    out->SensorId = (KCAM_U32)chipId;
    if (chipId != s->ExpectedId && chipId != s->ExpectedIdAlt) {
        out->Status = 42U;
        goto fail;
    }

    /* Wake up AK7317 (Wide) / AK7318 (Tele) VCM into Active mode and read back regs 0x00..0x0F */
    if (s->VcmAddr7 != 0U) {
        ULONG okCnt = 0U;
        VcmWakeupAk731x(st, m->LensIdx);
        for (r = 0U; r < 16U; r++) {
            if (I2cRdReg8(s->I2cBusId, s->VcmAddr7, (UCHAR)r, &out->VcmRegs[r])) {
                okCnt++;
            } else {
                out->VcmRegs[r] = 0xFFU;
            }
        }
        out->VcmProbeOk = (okCnt > 0U) ? 1U : 0U;
    }
    out->StageReached = 6U;

    /* Stage 7: Write official OEM Init + Preview register tables to sensor */
    switch (m->LensIdx) {
    case KCAM_LENS_WIDE:
        WriteSensorTable(s->I2cBusId, s->SensorAddr7, FALSE, g_WideInitTbl,
                         ARRAYSIZE(g_WideInitTbl), &out->SensorInitWrites, &out->SensorInitErrs);
        WriteSensorTable(s->I2cBusId, s->SensorAddr7, FALSE, g_WidePrevTbl,
                         ARRAYSIZE(g_WidePrevTbl), &out->SensorInitWrites, &out->SensorInitErrs);
        break;
    case KCAM_LENS_FRONT:
        WriteSensorTable(s->I2cBusId, s->SensorAddr7, TRUE, g_FrontInitTbl,
                         ARRAYSIZE(g_FrontInitTbl), &out->SensorInitWrites, &out->SensorInitErrs);
        WriteSensorTable(s->I2cBusId, s->SensorAddr7, TRUE, g_FrontPrevTbl,
                         ARRAYSIZE(g_FrontPrevTbl), &out->SensorInitWrites, &out->SensorInitErrs);
        break;
    case KCAM_LENS_ULTRA:
        WriteSensorTable(s->I2cBusId, s->SensorAddr7, FALSE, g_UltraInitTbl,
                         ARRAYSIZE(g_UltraInitTbl), &out->SensorInitWrites, &out->SensorInitErrs);
        WriteSensorTable(s->I2cBusId, s->SensorAddr7, FALSE, g_UltraPrevTbl,
                         ARRAYSIZE(g_UltraPrevTbl), &out->SensorInitWrites, &out->SensorInitErrs);
        break;
    case KCAM_LENS_TELE:
        WriteSensorTable(s->I2cBusId, s->SensorAddr7, TRUE, g_TeleInitTbl,
                         ARRAYSIZE(g_TeleInitTbl), &out->SensorInitWrites, &out->SensorInitErrs);
        WriteSensorTable(s->I2cBusId, s->SensorAddr7, TRUE, g_TelePrevTbl,
                         ARRAYSIZE(g_TelePrevTbl), &out->SensorInitWrites, &out->SensorInitErrs);
        break;
    default:
        out->Status = 43U;
        goto fail;
    }
    if (out->SensorInitWrites == 0U || out->SensorInitErrs > 16U) {
        out->Status = 44U;
        goto fail;
    }

    /* Apply sensible initial exposure (~20 ms, 2.0x gain) so first frame is immediately usable */
    st->CurExpUs   = 20000U;
    st->CurGainQ10 = 2048U;
    (VOID)KcamComputeExposure(m->LensIdx, st->CurExpUs, &st->CurExpLines, &st->CurFrameLen);
    (VOID)KcamComputeGainReg(m->LensIdx, st->CurGainQ10, &st->CurGainReg);
    SensorApplyExposureGain(m->LensIdx, st->CurExpLines, st->CurFrameLen, st->CurGainReg);

    if ((in->Flags & 1U) != 0U) {
        SensorSetTestPattern(m->LensIdx, TRUE);
    }
    out->StageReached = 7U;

    /* Stage 8: Configure CSI_PHY_3_0 + OUTMUX0 + CAMSV1 BEFORE Sensor Stream ON */
    if (!KcamComputeCsiTiming(m->LensIdx, KCAM_SENINF_CK_HZ, &tm)) {
        out->Status = 45U;
        goto fail;
    }
    ConfigureCsiPhy30AndOutmux(st, m, &tm, &out->CsiTopCkEn, &out->CsiTopRstB);

    CamsvConfigureRaw10(st->SvBase, st->SvDma, st->SvScq, st->SvInner, st->SvInnerDma,
                        st->Width, st->Height, st->Stride, st->DmaPhysAddr);
    W32(st->SvBase, SV_SEN_MODE, R32(st->SvBase, SV_SEN_MODE) | 1U);
    W32(st->SvBase, SV_VF_CON,   R32(st->SvBase, SV_VF_CON)   | 1U);
    CamsvToggleTgDb(st->SvBase);
    out->StageReached = 8U;

    /* Stage 9: Stream ON the camera sensor! */
    SensorSetStream(m->LensIdx, TRUE);
    st->SensorStreaming = TRUE;
    MsSleep(15U);

    st->Active        = TRUE;
    out->StageReached = 9U;
    out->Status       = 0U;
    return;

fail:
    StopStreamInternal();
}

static NTSTATUS DoStreamGrab(const KCAM_STREAM_GRAB_IN *in, PVOID outBuf, ULONG outLen,
                             ULONG_PTR *outInfo)
{
    KCAM_STREAM    *st = &g.Stream;
    KCAM_FRAME_HDR *hdr;
    PUCHAR          macCsi, anaA;
    ULONG           timeoutMs, skipCnt, f, i;
    ULONG           reqBytes = KCAM_FRAME_HDR_BYTES + st->FrameBytes;
    BOOLEAN         updatedSensor = FALSE;

    *outInfo = 0U;
    if (outBuf == NULL || outLen < KCAM_FRAME_HDR_BYTES) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    hdr = (KCAM_FRAME_HDR *)outBuf;
    RtlZeroMemory(hdr, KCAM_FRAME_HDR_BYTES);
    hdr->Magic = 0x4D41434BU; /* 'KCAM' */

    if (!st->Active || st->DmaBuf == NULL) {
        hdr->Status = 1U;
        *outInfo = KCAM_FRAME_HDR_BYTES;
        return STATUS_SUCCESS;
    }
    if (outLen < reqBytes) {
        hdr->Status = 2U;
        *outInfo = KCAM_FRAME_HDR_BYTES;
        return STATUS_BUFFER_TOO_SMALL;
    }

    /* 1. Apply optional AE / gain update */
    if (in->ExposureUs != 0U || in->AnalogGainQ10 != 0U) {
        KCAM_U32 expUs   = (in->ExposureUs != 0U)    ? in->ExposureUs    : st->CurExpUs;
        KCAM_U32 gainQ10 = (in->AnalogGainQ10 != 0U) ? in->AnalogGainQ10 : st->CurGainQ10;
        if (KcamComputeExposure(st->LensIdx, expUs, &st->CurExpLines, &st->CurFrameLen) &&
            KcamComputeGainReg(st->LensIdx, gainQ10, &st->CurGainReg)) {
            st->CurExpUs   = expUs;
            st->CurGainQ10 = gainQ10;
            SensorApplyExposureGain(st->LensIdx, st->CurExpLines, st->CurFrameLen, st->CurGainReg);
            updatedSensor = TRUE;
        }
    }

    /* 2. Apply optional VCM move */
    if (in->VcmMode != 0U) {
        MoveVcm(st, st->LensIdx, in->VcmMode, in->VcmPos);
        st->CurVcmPos = in->VcmPos;
        updatedSensor = TRUE;
    }

    timeoutMs = (in->TimeoutMs != 0U) ? in->TimeoutMs : 800U;
    if (timeoutMs < 100U)  { timeoutMs = 100U; }
    if (timeoutMs > 5000U) { timeoutMs = 5000U; }

    skipCnt = in->SkipFrames;
    if (skipCnt > 5U) { skipCnt = 5U; }
    if (updatedSensor && skipCnt == 0U) {
        skipCnt = 1U; /* wait at least 1 frame for sensor I2C shadow latch */
    }

    macCsi = st->CsiPortBase + CSI_OFS_MAC_CSIA;
    anaA   = st->CsiPortBase + CSI_OFS_RXANA_CSIA;

    /* 3. Discard requested skip frames cleanly via FBC completions */
    for (f = 0U; f < skipCnt; f++) {
        (VOID)R32(st->SvBase, SV_DONE_STATUS);
        (VOID)R32(st->SvBase, SV_SOF_STATUS);
        W32(st->SvBase, SV_FBC0_TAG1, (1U << 16) | (1U << 15) | (1U << 7));
        for (i = 0U; i < timeoutMs / 2U; i++) {
            MsSleep(2U);
            if ((R32(st->SvBase, SV_DONE_STATUS) & 0x00010001U) != 0U) {
                break;
            }
        }
    }

    /* 4. Fill DMA buffer with 64-bit canary pattern & clear all status flags */
    {
        volatile ULONGLONG *p64 = (volatile ULONGLONG *)st->DmaBuf;
        ULONG cnt64 = st->FrameBytes / 8U;
        for (i = 0U; i < cnt64; i++) {
            p64[i] = KCAM_CANARY64;
        }
    }
    KeMemoryBarrier();

    (VOID)R32(st->SvBase, SV_DONE_STATUS);
    (VOID)R32(st->SvBase, SV_SOF_STATUS);
    (VOID)R32(st->SvBase, SV_ERR_STATUS);
    W32(macCsi, CSIRX_MAC_CSI2_IRQ_STATUS,    0xFFFFFFFFU);
    W32(macCsi, CSIRX_MAC_CSI2_IRQ_G1_STATUS, 0xFFFFFFFFU);
    W32(st->Outmux0, SENINF_OUTMUX_IRQ_STATUS, 0xFFFFFFFFU);

    /* 5. Enqueue 1 frame into CAMSV1 FBC and wait for PASS1_DONE */
    W32(st->SvBase, SV_FBC0_TAG1, (1U << 16) | (1U << 15) | (1U << 7));

    for (i = 0U; i < timeoutMs / 2U; i++) {
        ULONG dSta, sSta, eSta;
        MsSleep(2U);
        hdr->WaitMs = (i + 1U) * 2U;
        dSta = R32(st->SvBase, SV_DONE_STATUS);
        sSta = R32(st->SvBase, SV_SOF_STATUS);
        eSta = R32(st->SvBase, SV_ERR_STATUS);
        hdr->CamsvDoneSta |= dSta;
        hdr->CamsvSofSta  |= sSta;
        hdr->CamsvErrSta  |= eSta;
        if ((hdr->CamsvDoneSta & 0x00010001U) != 0U) {
            break;
        }
    }

    /* 6. Snapshot full CSI-2 + OUTMUX0 + CAMSV1 telemetry */
    hdr->LensIdx           = st->LensIdx;
    hdr->Width             = st->Width;
    hdr->Height            = st->Height;
    hdr->Stride            = st->Stride;
    hdr->FrameBytes        = st->FrameBytes;
    hdr->BayerOrder        = st->BayerOrder;
    hdr->ExposureUs        = st->CurExpUs;
    hdr->ExposureLines     = st->CurExpLines;
    hdr->FrameLength       = st->CurFrameLen;
    hdr->AnalogGainQ10     = st->CurGainQ10;
    hdr->GainReg           = st->CurGainReg;
    hdr->VcmPos            = st->CurVcmPos;
    hdr->VcmHallRaw        = ReadVcmHallRaw(st->LensIdx);

    hdr->CamsvFrmSizeR     = R32(st->SvInner,    SV_FRMSIZE_ST_R);
    hdr->CamsvFbc1         = R32(st->SvInner,    SV_FBC1_TAG1);
    hdr->CamsvDmaAddrInner = R32(st->SvInnerDma, SVDMA_WDMA_BASE_IMG1);

    hdr->Csi2IrqSta        = R32(macCsi, CSIRX_MAC_CSI2_IRQ_STATUS);
    hdr->Csi2IrqG1Sta      = R32(macCsi, CSIRX_MAC_CSI2_IRQ_G1_STATUS);
    hdr->Csi2PktCnt        = R32(macCsi, CSIRX_MAC_CSI2_PACKET_CNT_STATUS);
    hdr->Csi2LineFrm       = R32(macCsi, CSIRX_MAC_CSI2_LINE_FRAME_NUM);
    hdr->Csi2PktSta        = R32(macCsi, CSIRX_MAC_CSI2_PACKET_STATUS);
    hdr->MacSizeRcv0       = R32(macCsi, CSIRX_MAC_CSI2_SIZE_CHK_RCV0);

    hdr->OutmuxDbg0        = R32(st->Outmux0, SENINF_OUTMUX_PATH_DBG_PORT_0);
    hdr->OutmuxIrqSta      = R32(st->Outmux0, SENINF_OUTMUX_IRQ_STATUS);
    hdr->AsyncIrqSta       = R32(st->SenTop,  SENINF_TOP_ASYNC_OVERRUN_IRQ_STATUS);

    hdr->RxAnaAd0          = R32(anaA, CDPHY_RX_ANA_AD_0);
    hdr->RxAnaAd1          = R32(anaA, CDPHY_RX_ANA_AD_1);
    hdr->RxAnaAdHs0        = R32(anaA, CDPHY_RX_ANA_AD_HS_0);

    KeMemoryBarrier();
    KcamAnalyzeCanaryBuffer(st->DmaBuf, st->FrameBytes, KCAM_CANARY32,
                            &hdr->ChangedBytes, &hdr->NonZeroBytes);
    for (i = 0U; i < 8U; i++) {
        hdr->SampleDwords[i] = ((const volatile ULONG *)st->DmaBuf)[i];
    }

    if (hdr->ChangedBytes > 0U) {
        st->FramesGrabbed++;
        hdr->FramesGrabbed = st->FramesGrabbed;
        hdr->Status = 0U;
        RtlCopyMemory((PUCHAR)outBuf + KCAM_FRAME_HDR_BYTES, st->DmaBuf, st->FrameBytes);
        *outInfo = reqBytes;
    } else {
        hdr->FramesGrabbed = st->FramesGrabbed;
        hdr->Status = 100U; /* timeout / no DMA write */
        *outInfo = KCAM_FRAME_HDR_BYTES;
    }
    return STATUS_SUCCESS;
}

/* ============================================================================
 * Phase 1 IOCTL Handlers (Preserved 100% compatible)
 * ============================================================================ */
static VOID DoGetDiag(KCAM_DIAG_OUT *out)
{
    ULONG i;
    RtlZeroMemory(out, sizeof(*out));
    out->Version     = KCAM_DRV_VERSION;
    out->MapFailMask = g.MapFailMask;
    out->GuardTrips  = g.GuardTrips;

    if (g.MmHwCcf != NULL) {
        out->HwccfEn0       = R32(g.MmHwCcf, MMCCF_MTCMOS0_EN);
        out->HwccfDone0     = R32(g.MmHwCcf, MMCCF_MTCMOS0_DONE);
        out->HwccfEn1       = R32(g.MmHwCcf, MMCCF_MTCMOS1_EN);
        out->HwccfDone1     = R32(g.MmHwCcf, MMCCF_MTCMOS1_DONE);
        out->HwccfEn2       = R32(g.MmHwCcf, MMCCF_MTCMOS2_EN);
        out->HwccfDone2     = R32(g.MmHwCcf, MMCCF_MTCMOS2_DONE);
        out->HwccfBk2En     = R32(g.MmHwCcf, MMCCF_BK2_EN);
        out->HwccfBk2Done   = R32(g.MmHwCcf, MMCCF_BK2_DONE);
        out->HwccfBk2SetSta = R32(g.MmHwCcf, MMCCF_BK2_SET_STA);
    }
    if (g.Mmpc != NULL) {
        out->MmpcPwrSta      = R32(g.Mmpc, MMPC_PWR_STA);
        out->MmpcPwrSta2     = R32(g.Mmpc, MMPC_PWR_STA2);
        out->MmpcCamMainCtl  = R32(g.Mmpc, MMPC_CAM_MAIN_CTL);
        out->MmpcCamVcoreCtl = R32(g.Mmpc, MMPC_CAM_VCORE_CTL);
    }
    if (g.MminfraHwv != NULL) {
        out->MminfraHwvSta  = R32(g.MminfraHwv, MMINFRA_HWV_STA);
        out->MminfraHwvDone = R32(g.MminfraHwv, MMINFRA_HWV_DONE);
    }
    if (g.MmSmmu != NULL) {
        out->SmmuIdr0   = R32(g.MmSmmu, SMMU_IDR0);
        out->SmmuIdr1   = R32(g.MmSmmu, SMMU_IDR1);
        out->SmmuCr0    = R32(g.MmSmmu, SMMU_CR0);
        out->SmmuCr0Ack = R32(g.MmSmmu, SMMU_CR0ACK);
        out->SmmuGbpa   = R32(g.MmSmmu, SMMU_GBPA);
    }
    if (g.Cksys != NULL) {
        out->CksysI2cCfg = R32(g.Cksys, CKSYS_I2C_CFG);
        out->CksysFenc1  = R32(g.Cksys, CKSYS_FENC_MON1);
    }
    if (g.HwvAp != NULL) {
        out->HwvCg6Done = R32(g.HwvAp, HWV_CG_6_DONE);
        out->HwvCg9Done = R32(g.HwvAp, HWV_CG_9_DONE);
    }
    if (g.Cksys2 != NULL) {
        out->Cksys2Cfg0  = R32(g.Cksys2, CKSYS2_CLK_CFG_0);
        out->Cksys2Cfg1  = R32(g.Cksys2, CKSYS2_CLK_CFG_1);
        out->Cksys2Cfg2  = R32(g.Cksys2, CKSYS2_CLK_CFG_2);
        out->Cksys2Fenc0 = R32(g.Cksys2, CKSYS2_FENC_MON0);
    }
    if (g.VlpCksys != NULL) {
        out->VlpCfg4  = R32(g.VlpCksys, VLP_CLK_CFG_4);
        out->VlpFenc0 = R32(g.VlpCksys, VLP_FENC_MON0);
    }

    out->ImpWSta = (I2cWestFencUp() && g.ImpW != NULL)  ? R32(g.ImpW, IMP_CG_STA) : 0xFFFFFFFFU;
    out->ImpNSta = (I2cNorthFencUp() && g.ImpN != NULL) ? R32(g.ImpN, IMP_CG_STA) : 0xFFFFFFFFU;

    {
        BOOLEAN ok = TRUE;
        for (i = 0U; i < 4U; i++) {
            if (!SpmiRdSid(MT6373_SID, (USHORT)(MT6373_REG_SWCID_BASE + i), &out->Mt6373Cid[i])) {
                ok = FALSE;
            }
        }
        if (ok) {
            (VOID)SpmiRdSid(MT6373_SID, MT6373_REG_VBUCK8_EN,       &out->Mt6373Vbuck8En);
            (VOID)SpmiRdSid(MT6373_SID, MT6373_REG_VBUCK8_VOSEL,    &out->Mt6373Vbuck8Vosel);
            (VOID)SpmiRdSid(MT6373_SID, MT6373_REG_VRFIO18_AIF_EN,  &out->Mt6373Vrfio18En);
            (VOID)SpmiRdSid(MT6373_SID, MT6373_REG_VRFIO18_AIF_VOS, &out->Mt6373Vrfio18Vosel);
            out->Mt6373Ok = 1U;
        }
    }

    if (g.Gpio != NULL) {
        out->GpioModeI2c6  = R32(g.Gpio, 0x3D0U);
        out->GpioModeI2c24 = R32(g.Gpio, 0x470U);
        out->GpioModeI2c8  = R32(g.Gpio, 0x480U);
        out->GpioModeI2c9  = R32(g.Gpio, 0x490U);
    }
}

static VOID DoProbeSensors(KCAM_PROBE_OUT *out)
{
    ULONG i, r;
    StopStreamInternal();
    RtlZeroMemory(out, sizeof(*out));
    out->Version = KCAM_DRV_VERSION;

    GuardBegin();
    out->I2cWestUpOk  = EnsureI2cWestUp()  ? 1U : 0U;
    out->I2cNorthUpOk = EnsureI2cNorthUp() ? 1U : 0U;

    if (out->I2cWestUpOk) {
        BOOLEAN etOk = TRUE;
        for (r = 0U; r < 12U; r++) {
            if (!I2cRdReg8(6U, ET5907_I2C_ADDR7, (UCHAR)r, &out->Et5907Regs[r])) {
                etOk = FALSE;
                break;
            }
        }
        out->Et5907Ok = etOk ? 1U : 0U;
    }

    for (i = 0U; i < KCAM_LENS_COUNT; i++) {
        const KCAM_LENS_SPEC *s = KcamGetLensSpec(i);
        KCAM_LENS_PROBE *lp = &out->Lens[i];
        KCAM_U32 errStep = 0U;
        PUCHAR i2cBase = NULL;
        ULONG timing = 0U;
        USHORT chipId = 0U;

        lp->LensIdx       = i;
        lp->ExpectedId    = s->ExpectedId;
        lp->ExpectedIdAlt = s->ExpectedIdAlt;

        if (!out->Et5907Ok || !out->I2cNorthUpOk) {
            lp->LastErrStep = 2U;
            continue;
        }

        g.AnyRailTouched = TRUE;
        if (!KcamLensPowerOn(&g_HwOps, i, &errStep)) {
            lp->LastErrStep = errStep;
            continue;
        }
        lp->PowerOk = 1U;
        lp->MclkOk  = 1U;

        if (PrepareI2cBus(s->I2cBusId, &i2cBase, &timing)) {
            lp->I2cBusOk  = 1U;
            lp->I2cTiming = timing;

            if (I2cRdReg16Be16(s->I2cBusId, s->SensorAddr7, s->SensorIdReg, &chipId)) {
                lp->SensorIdReadOk = 1U;
                lp->SensorId       = (KCAM_U32)chipId;
                if (chipId == s->ExpectedId || chipId == s->ExpectedIdAlt) {
                    lp->SensorMatched = 1U;
                }
            } else {
                lp->LastErrStep = 20U;
            }

            if (I2cRdEepromChunk(s->I2cBusId, s->EepromAddr7, 0x0000U, &lp->EepromHdr[0], 8U) &&
                I2cRdEepromChunk(s->I2cBusId, s->EepromAddr7, 0x0008U, &lp->EepromHdr[8], 8U)) {
                lp->EepromProbeOk = 1U;
            }

            if (s->VcmAddr7 != 0U) {
                ULONG k, vOk = 0U;
                for (k = 0U; k < 4U; k++) {
                    if (I2cRdReg8(s->I2cBusId, s->VcmAddr7, (UCHAR)k, &lp->VcmBytes[k])) {
                        vOk++;
                    }
                }
                lp->VcmProbeOk = (vOk > 0U) ? 1U : 0U;
            }
        } else {
            lp->LastErrStep = 19U;
        }

        KcamLensPowerOff(&g_HwOps, i);
        MsSleep(5U);
    }

    PowerDownAllCameraRails();
    out->SpmiOk  = g.SpmiOk;
    out->SpmiErr = g.SpmiErr;
    out->I2cOk   = g.I2cOk;
    out->I2cErr  = g.I2cErr;
    GuardEnd();
}

static VOID DoReadEeprom(const KCAM_EEPROM_IN *in, KCAM_EEPROM_OUT *out)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(in->LensIdx);
    ULONG wantBytes, off, chunk;
    KCAM_U32 errStep = 0U;
    PUCHAR i2cBase = NULL;

    StopStreamInternal();
    RtlZeroMemory(out, sizeof(*out));
    out->LensIdx = in->LensIdx;

    if (s == NULL) {
        out->Status = 1U;
        return;
    }
    wantBytes = in->SizeBytes;
    if (wantBytes == 0U || wantBytes > s->EepromSize) { wantBytes = s->EepromSize; }
    if (wantBytes > KCAM_EEPROM_MAX_BYTES) { wantBytes = KCAM_EEPROM_MAX_BYTES; }

    GuardBegin();
    if (!EnsureI2cWestUp() || !EnsureI2cNorthUp()) {
        out->Status = 2U;
        GuardEnd();
        return;
    }
    g.AnyRailTouched = TRUE;
    if (!KcamLensPowerOn(&g_HwOps, in->LensIdx, &errStep)) {
        out->Status = errStep;
        PowerDownAllCameraRails();
        GuardEnd();
        return;
    }
    if (!PrepareI2cBus(s->I2cBusId, &i2cBase, NULL)) {
        out->Status = 19U;
        PowerDownAllCameraRails();
        GuardEnd();
        return;
    }

    for (off = 0U; off < wantBytes; off += chunk) {
        chunk = wantBytes - off;
        if (chunk > 8U) { chunk = 8U; }
        if (!I2cRdEepromChunk(s->I2cBusId, s->EepromAddr7, (USHORT)off, out->Data + off, chunk)) {
            MsSleep(1U);
            if (!I2cRdEepromChunk(s->I2cBusId, s->EepromAddr7, (USHORT)off, out->Data + off, chunk)) {
                out->Status = 30U;
                break;
            }
        }
        out->BytesRead = off + chunk;
    }

    PowerDownAllCameraRails();
    GuardEnd();
}

static VOID DoTmTest(KCAM_TM_TEST_OUT *out)
{
    BOOLEAN vmmOn = FALSE, vcoreOn = FALSE, mainOn = FALSE, csiOn = FALSE, ckOn = FALSE;
    PUCHAR camMain = NULL, camVcore = NULL, larb14 = NULL;
    PUCHAR outmux0 = NULL, senTop = NULL, senAsync = NULL, senTm = NULL;
    PUCHAR svBase = NULL, svDma = NULL, svScq = NULL, svInner = NULL, svInnerDma = NULL;
    PUCHAR dmaBuf = NULL;
    SIZE_T dmaAllocBytes = (KCAM_TM_FRAME_BYTES + 0xFFFU) & ~((SIZE_T)0xFFFU);
    PHYSICAL_ADDRESS lowPa, highPa, boundPa, dmaPa;
    ULONG i, m0Mask, m1Mask;

    StopStreamInternal();
    RtlZeroMemory(out, sizeof(*out));
    out->Version    = KCAM_DRV_VERSION;
    out->TotalBytes = KCAM_TM_FRAME_BYTES;

    if (g.MmHwCcf == NULL || g.Cksys2 == NULL || g.MmSmmu == NULL) {
        out->FailReason = 1U;
        return;
    }

    GuardBegin();

    lowPa.QuadPart = 0LL; highPa.QuadPart = 0xFFFFFFFFLL; boundPa.QuadPart = 0LL;
    dmaBuf = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(
        dmaAllocBytes, lowPa, highPa, boundPa, MmNonCached);
    if (dmaBuf == NULL) { out->FailReason = 2U; goto cleanup; }
    dmaPa = MmGetPhysicalAddress(dmaBuf);
    out->DmaPhysAddr = (KCAM_U64)dmaPa.QuadPart;
    for (i = 0U; i < KCAM_TM_FRAME_BYTES / 4U; i++) {
        ((volatile ULONG *)dmaBuf)[i] = KCAM_CANARY32;
    }
    KeMemoryBarrier();
    out->StageReached = 1U;

    out->SmmuCr0  = R32(g.MmSmmu, SMMU_CR0);
    out->SmmuGbpa = R32(g.MmSmmu, SMMU_GBPA);
    if ((out->SmmuCr0 & 1U) != 0U) { out->FailReason = 3U; goto cleanup; }
    out->StageReached = 2U;

    vmmOn = MmccfVoteOn(MMCCF_BK2_SET, MMCCF_BK2_EN, MMCCF_BK2_DONE, MMCCF_BK2_SET_STA, BIT_PD_VMM_BUCK);
    out->VmmDone = vmmOn ? 1U : 0U;
    if (!vmmOn) { out->FailReason = 10U; goto cleanup; }
    MsSleep(2U);
    out->StageReached = 3U;

    vcoreOn = MmccfVoteOn(MMCCF_MTCMOS1_SET, MMCCF_MTCMOS1_EN, MMCCF_MTCMOS1_DONE, MMCCF_MTCMOS1_SET_STA, BIT_PD_CAM_VCORE);
    out->CamVcoreDone = vcoreOn ? 1U : 0U;
    if (!vcoreOn) { out->FailReason = 11U; goto cleanup; }
    MsSleep(1U);

    mainOn = MmccfVoteOn(MMCCF_MTCMOS1_SET, MMCCF_MTCMOS1_EN, MMCCF_MTCMOS1_DONE, MMCCF_MTCMOS1_SET_STA, BIT_PD_CAM_MAIN);
    out->CamMainDone = mainOn ? 1U : 0U;
    if (!mainOn) { out->FailReason = 12U; goto cleanup; }
    MsSleep(1U);

    csiOn = MmccfVoteOn(MMCCF_MTCMOS2_SET, MMCCF_MTCMOS2_EN, MMCCF_MTCMOS2_DONE, MMCCF_MTCMOS2_SET_STA,
                        BIT_PD_CSI_BS_RX | BIT_PD_CSI_LS_RX);
    out->CsiRxDone = csiOn ? 1U : 0U;
    if (g.Mmpc != NULL) { out->MmpcPwrStaAfter = R32(g.Mmpc, MMPC_PWR_STA); }
    out->StageReached = 4U;

    (VOID)MmccfClkVote(MMCCF_CK30_SET, MMCCF_CK30_DONE, (1U << 7));
    (VOID)MmccfClkVote(MMCCF_CK32_SET, MMCCF_CK32_DONE, (1U << 7) | (1U << 15));
    if ((R32(g.Cksys2, CKSYS2_FENC_MON0) & ((1U << 31) | (1U << 23) | (1U << 22))) !=
        ((1U << 31) | (1U << 23) | (1U << 22))) {
        W32(g.Cksys2, CKSYS2_CLK_CFG_0_CLR, (1U << 7));
        W32(g.Cksys2, CKSYS2_CLK_CFG_2_CLR, (1U << 7) | (1U << 15));
        W32(g.Cksys2, CKSYS2_CLK_CFG_UPDATE, (1U << 0) | (1U << 8) | (1U << 9));
        MsSleep(1U);
    }
    ckOn = TRUE;
    out->Cksys2FencAfter = R32(g.Cksys2, CKSYS2_FENC_MON0);
    if ((out->Cksys2FencAfter & ((1U << 31) | (1U << 23) | (1U << 22))) == 0U) {
        out->FailReason = 13U;
        goto cleanup;
    }
    out->StageReached = 5U;

    camMain    = MapPhys(PA_CAM_MAIN_R1A,     0x1000U, 0U);
    camVcore   = MapPhys(PA_CAM_VCORE_R1A,    0x1000U, 0U);
    larb14     = MapPhys(PA_SMI_LARB14,       0x1000U, 0U);
    outmux0    = MapPhys(PA_OUTMUX0,          0x1000U, 0U);
    senTop     = MapPhys(PA_SENINF_TOP,       0x1000U, 0U);
    senAsync   = MapPhys(PA_SENINF_ASYNC,     0x1000U, 0U);
    senTm      = MapPhys(PA_SENINF_TM,        0x1000U, 0U);
    svBase     = MapPhys(PA_CAMSV1_BASE,      0x1000U, 0U);
    svDma      = MapPhys(PA_CAMSV1_DMA,       0x1000U, 0U);
    svScq      = MapPhys(PA_CAMSV1_SCQ,       0x1000U, 0U);
    svInner    = MapPhys(PA_CAMSV1_INNER,     0x1000U, 0U);
    svInnerDma = MapPhys(PA_CAMSV1_INNER_DMA, 0x1000U, 0U);
    if (camMain == NULL || camVcore == NULL || larb14 == NULL || outmux0 == NULL ||
        senTop == NULL || senAsync == NULL || senTm == NULL || svBase == NULL ||
        svDma == NULL || svScq == NULL || svInner == NULL || svInnerDma == NULL) {
        out->FailReason = 14U;
        goto cleanup;
    }
    out->StageReached = 6U;

    W32(camVcore, CAM_V0_INV, R32(camVcore, CAM_V0_INV) | 0x3U);
    W32(camVcore, CAM_V1_CLR, 0x3U);
    out->CamVcoreCgSta = R32(camVcore, CAM_V1_STA);

    m0Mask = (1U << 0) | (1U << 1) | (1U << 3) | (1U << 4) |
             (1U << 9) | (1U << 10) | (1U << 11) |
             (1U << 16) | (1U << 17) | (1U << 18) | (1U << 19) | (1U << 27);
    (VOID)MmccfClkVote(MMCCF_CAM_M0_SET, MMCCF_CAM_M0_DONE, m0Mask);
    W32(camMain, CAM_M0_CLR, m0Mask);
    m1Mask = (1U << 0) | (1U << 5);
    W32(camMain, CAM_M1_CLR, m1Mask);
    W32(camMain, CAM_M2_INV, R32(camMain, CAM_M2_INV) | 0x27U);
    UsWait(20U);

    out->CamMainCgSta  = R32(camMain, CAM_M0_STA);
    out->CamMainCg1Sta = R32(camMain, CAM_M1_STA);
    out->StageReached  = 7U;

    ProgramLarb14(larb14);
    out->Larb14SwFlag  = R32(larb14, LARB_SW_FLAG);
    out->Larb14Ostdl0  = R32(larb14, LARB_OSTDL_PORT0);
    out->Larb14Ostdl1  = R32(larb14, LARB_OSTDL_PORT0 + 4U);
    out->Larb14NonSec0 = R32(larb14, LARB_NON_SEC_CON0);
    out->Larb14NonSec1 = R32(larb14, LARB_NON_SEC_CON0 + 4U);
    out->StageReached  = 8U;

    CamsvConfigureRaw10(svBase, svDma, svScq, svInner, svInnerDma,
                        KCAM_TM_WIDTH, KCAM_TM_HEIGHT, KCAM_TM_STRIDE, (ULONGLONG)dmaPa.QuadPart);
    W32(svBase, SV_FBC0_TAG1, (1U << 16) | (1U << 15) | (1U << 7));
    W32(svBase, SV_SEN_MODE, R32(svBase, SV_SEN_MODE) | 1U);
    W32(svBase, SV_VF_CON,   R32(svBase, SV_VF_CON)   | 1U);
    CamsvToggleTgDb(svBase);
    out->StageReached = 9U;

    W32(senTop,   SENINF_TOP_CTRL,             0x01000000U);
    W32(senTop,   SENINF_TOP_ASYNC_CG_EN,      0x0000003FU);
    W32(senTop,   SENINF_TOP_OUTMUX_CG_EN,     0x007FFFFFU);
    W32(senAsync, SENINF_ASYTOP_SENINF_ASYNC_CFG, 0x00000001U);

    W32(outmux0,  SENINF_OUTMUX_PIX_MODE,        0U);
    W32(outmux0,  SENINF_OUTMUX_SOURCE_CONFIG_0, 0U);
    W32(outmux0,  SENINF_OUTMUX_SRC_SEL,         0U);
    W32(outmux0,  SENINF_OUTMUX_TAG_VCDT_FILT_0, 0x002B0001U);
    W32(outmux0,  SENINF_OUTMUX_SOURCE_CONFIG_1, 0U);
    W32(outmux0,  SENINF_OUTMUX_CAM_CFG_RDY,     1U);
    W32(outmux0,  SENINF_OUTMUX_SW_CFG_DONE,     1U);

    W32(senTm, SENINF_TM_SIZE,      (KCAM_TM_HEIGHT << 16) | (KCAM_TM_WIDTH >> 1));
    W32(senTm, SENINF_TM_DUM,       (0x1000U << 16) | 0x0400U);
    W32(senTm, SENINF_TM_CON0,      0x0000002BU);
    W32(senTm, SENINF_TM_CORE0_CTL, (0x0FU << 16) | 0x0801U);

    for (i = 0U; i < 200U; i++) {
        ULONG dSta, sSta, eSta;
        MsSleep(2U);
        out->WaitMs = (i + 1U) * 2U;
        dSta = R32(svBase, SV_DONE_STATUS);
        sSta = R32(svBase, SV_SOF_STATUS);
        eSta = R32(svBase, SV_ERR_STATUS);
        out->CamsvDoneSta |= dSta;
        out->CamsvSofSta  |= sSta;
        out->CamsvErrSta  |= eSta;
        if ((out->CamsvDoneSta & 0x00010001U) != 0U) {
            break;
        }
    }

    out->CamsvSenMode       = R32(svBase,     SV_SEN_MODE);
    out->CamsvVfCon         = R32(svBase,     SV_VF_CON);
    out->CamsvFrmSize       = R32(svInner,    SV_FRMSIZE_ST);
    out->CamsvFrmSizeR      = R32(svInner,    SV_FRMSIZE_ST_R);
    out->CamsvFbc1          = R32(svInner,    SV_FBC1_TAG1);
    out->CamsvDmaAddrInner  = R32(svInnerDma, SVDMA_WDMA_BASE_IMG1);
    out->CamsvDmaBasicInner = R32(svInnerDma, SVDMA_WDMA_BASIC_IMG1);
    out->CamsvFmtInner      = R32(svInner,    SV_FORMAT_TAG1);
    out->CamsvGrabPxlInner  = R32(svInner,    SV_GRAB_PXL_TAG1);
    out->CamsvGrabLinInner  = R32(svInner,    SV_GRAB_LIN_TAG1);
    W32(svDma, SVDMA_DMA_DBG_SEL, 0U);
    out->CamsvDmaDbg0       = R32(svDma,      SVDMA_DMA_DBG_PORT);
    out->OutmuxTagVcdt      = R32(outmux0,    SENINF_OUTMUX_TAG_VCDT_FILT_0);
    out->SeninfTopCtl       = R32(senTop,     SENINF_TOP_CTRL);
    out->SeninfTmCtl        = R32(senTm,      SENINF_TM_CORE0_CTL);

    W32(senTm, SENINF_TM_CORE0_CTL, 0U);
    CamsvStopClean(svBase, svDma, svScq);

    KeMemoryBarrier();
    KcamAnalyzeCanaryBuffer(dmaBuf, KCAM_TM_FRAME_BYTES, KCAM_CANARY32,
                            &out->ChangedBytes, &out->NonZeroBytes);
    for (i = 0U; i < 16U; i++) {
        out->SampleDwords[i] = ((const volatile ULONG *)dmaBuf)[i];
    }
    RtlCopyMemory(out->FrameData, dmaBuf, KCAM_TM_FRAME_BYTES);
    out->FrameBytesCopied = KCAM_TM_FRAME_BYTES;
    out->StageReached     = 10U;
    out->FailReason       = (out->ChangedBytes > 0U) ? 0U : 100U;

cleanup:
    UnmapPhys(&svInnerDma, 0x1000U);
    UnmapPhys(&svInner,    0x1000U);
    UnmapPhys(&svScq,      0x1000U);
    UnmapPhys(&svDma,      0x1000U);
    UnmapPhys(&svBase,     0x1000U);
    UnmapPhys(&senTm,      0x1000U);
    UnmapPhys(&senAsync,   0x1000U);
    UnmapPhys(&senTop,     0x1000U);
    UnmapPhys(&outmux0,    0x1000U);
    UnmapPhys(&larb14,     0x1000U);
    UnmapPhys(&camVcore,   0x1000U);
    UnmapPhys(&camMain,    0x1000U);

    if (ckOn && g.MmHwCcf != NULL) {
        ULONG m0Clr = (1U << 0) | (1U << 1) | (1U << 3) | (1U << 4) |
                      (1U << 9) | (1U << 10) | (1U << 11) |
                      (1U << 16) | (1U << 17) | (1U << 18) | (1U << 19) | (1U << 27);
        W32(g.MmHwCcf, MMCCF_CAM_M0_CLR, m0Clr);
        W32(g.MmHwCcf, MMCCF_CK30_CLR, (1U << 7));
        W32(g.MmHwCcf, MMCCF_CK32_CLR, (1U << 7) | (1U << 15));
    }
    if (csiOn) {
        MmccfVoteOff(MMCCF_MTCMOS2_CLR, MMCCF_MTCMOS2_DONE, MMCCF_MTCMOS2_CLR_STA,
                     BIT_PD_CSI_BS_RX | BIT_PD_CSI_LS_RX);
    }
    if (mainOn) {
        MmccfVoteOff(MMCCF_MTCMOS1_CLR, MMCCF_MTCMOS1_DONE, MMCCF_MTCMOS1_CLR_STA, BIT_PD_CAM_MAIN);
    }
    if (vcoreOn) {
        MmccfVoteOff(MMCCF_MTCMOS1_CLR, MMCCF_MTCMOS1_DONE, MMCCF_MTCMOS1_CLR_STA, BIT_PD_CAM_VCORE);
    }
    if (vmmOn) {
        MmccfVoteOff(MMCCF_BK2_CLR, MMCCF_BK2_DONE, MMCCF_BK2_CLR_STA, BIT_PD_VMM_BUCK);
    }
    if (dmaBuf != NULL) {
        MmFreeContiguousMemorySpecifyCache(dmaBuf, dmaAllocBytes, MmNonCached);
    }
    GuardEnd();
}

/* ---- WDM Dispatch Routines ---- */
static NTSTATUS KcamDispatchCreate(PDEVICE_OBJECT DevObj, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DevObj);
    Irp->IoStatus.Status      = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0U;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS KcamDispatchClose(PDEVICE_OBJECT DevObj, PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    UNREFERENCED_PARAMETER(DevObj);

    KeWaitForSingleObject(&g.IoLock, Executive, KernelMode, FALSE, NULL);
    if (g.Stream.Active && g.Stream.OwnerFile == sp->FileObject) {
        StopStreamInternal();
    }
    KeReleaseMutex(&g.IoLock, FALSE);

    Irp->IoStatus.Status      = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0U;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS KcamDispatchShutdown(PDEVICE_OBJECT DevObj, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DevObj);
    KeWaitForSingleObject(&g.IoLock, Executive, KernelMode, FALSE, NULL);
    StopStreamInternal();
    if (g.AnyRailTouched) {
        PowerDownAllCameraRails();
    }
    KeReleaseMutex(&g.IoLock, FALSE);

    Irp->IoStatus.Status      = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0U;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS KcamDispatchIoctl(PDEVICE_OBJECT DevObj, PIRP Irp)
{
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code   = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen  = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf    = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS st  = STATUS_SUCCESS;
    ULONG_PTR info = 0U;

    UNREFERENCED_PARAMETER(DevObj);

    KeWaitForSingleObject(&g.IoLock, Executive, KernelMode, FALSE, NULL);

    switch (code) {
    case IOCTL_KCAM_GET_DIAG:
        if (buf == NULL || outLen < sizeof(KCAM_DIAG_OUT)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            DoGetDiag((KCAM_DIAG_OUT *)buf);
            info = sizeof(KCAM_DIAG_OUT);
        }
        break;

    case IOCTL_KCAM_PROBE_SENSORS:
        if (buf == NULL || outLen < sizeof(KCAM_PROBE_OUT)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            DoProbeSensors((KCAM_PROBE_OUT *)buf);
            info = sizeof(KCAM_PROBE_OUT);
        }
        break;

    case IOCTL_KCAM_READ_EEPROM:
        if (buf == NULL || inLen < sizeof(KCAM_EEPROM_IN) || outLen < sizeof(KCAM_EEPROM_OUT)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            KCAM_EEPROM_IN req;
            RtlCopyMemory(&req, buf, sizeof(req));
            DoReadEeprom(&req, (KCAM_EEPROM_OUT *)buf);
            info = sizeof(KCAM_EEPROM_OUT);
        }
        break;

    case IOCTL_KCAM_TM_TEST:
        if (buf == NULL || outLen < sizeof(KCAM_TM_TEST_OUT)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            DoTmTest((KCAM_TM_TEST_OUT *)buf);
            info = sizeof(KCAM_TM_TEST_OUT);
        }
        break;

    case IOCTL_KCAM_STREAM_START:
        if (buf == NULL || inLen < sizeof(KCAM_STREAM_START_IN) || outLen < sizeof(KCAM_STREAM_START_OUT)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            KCAM_STREAM_START_IN req;
            RtlCopyMemory(&req, buf, sizeof(req));
            DoStreamStart(sp->FileObject, &req, (KCAM_STREAM_START_OUT *)buf);
            info = sizeof(KCAM_STREAM_START_OUT);
        }
        break;

    case IOCTL_KCAM_STREAM_GRAB:
        if (buf == NULL || inLen < sizeof(KCAM_STREAM_GRAB_IN) || Irp->MdlAddress == NULL) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            PVOID outSys = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
            if (outSys == NULL) {
                st = STATUS_INSUFFICIENT_RESOURCES;
            } else {
                st = DoStreamGrab((const KCAM_STREAM_GRAB_IN *)buf, outSys, outLen, &info);
            }
        }
        break;

    case IOCTL_KCAM_STREAM_STOP:
        StopStreamInternal();
        info = 0U;
        break;

    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    KeReleaseMutex(&g.IoLock, FALSE);

    Irp->IoStatus.Status      = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static VOID KcamCleanupResources(VOID)
{
    UNICODE_STRING dosName;

    StopStreamInternal();
    if (g.AnyRailTouched) {
        PowerDownAllCameraRails();
    }

    if (g.I2cNorthVoted && g.HwvAp != NULL) {
        W32(g.HwvAp, HWV_CG_6_CLR, I2C_NORTH_PDN_BIT);
        g.I2cNorthVoted = FALSE;
    }

    UnmapPhys(&g.Mmpc,       0x1000U);
    UnmapPhys(&g.MmHwCcf,    0x3000U);
    UnmapPhys(&g.MminfraHwv, 0x1000U);
    UnmapPhys(&g.MmSmmu,     0x1000U);
    UnmapPhys(&g.Pmif,       0x1000U);
    UnmapPhys(&g.VlpCksys,   0x1000U);
    UnmapPhys(&g.HwvAp,      0x3000U);
    UnmapPhys(&g.I2c9,       0x1000U);
    UnmapPhys(&g.I2c8,       0x1000U);
    UnmapPhys(&g.I2c4,       0x1000U);
    UnmapPhys(&g.I2c2,       0x1000U);
    UnmapPhys(&g.I2c6,       0x1000U);
    UnmapPhys(&g.ImpN,       0x1000U);
    UnmapPhys(&g.ImpW,       0x1000U);
    UnmapPhys(&g.Gpio,       0x1000U);
    UnmapPhys(&g.Cksys2,     0x1000U);
    UnmapPhys(&g.Cksys,      0x1000U);

    PmifLockClose();

    if (g.ShutdownReg && g.DevObj != NULL) {
        IoUnregisterShutdownNotification(g.DevObj);
        g.ShutdownReg = FALSE;
    }
    if (g.SymLinkCreated) {
        RtlInitUnicodeString(&dosName, KCAM_DEVICE_DOS_NAME);
        (VOID)IoDeleteSymbolicLink(&dosName);
        g.SymLinkCreated = FALSE;
    }
    if (g.DevObj != NULL) {
        IoDeleteDevice(g.DevObj);
        g.DevObj = NULL;
    }
}

static VOID KcamUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    KcamCleanupResources();
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING devName, dosName;
    NTSTATUS st;
    ULONG prevGuard = 0U, trips = 0U;

    RtlZeroMemory(&g, sizeof(g));
    KeInitializeMutex(&g.IoLock, 0U);

    if (RegistryPath != NULL && RegistryPath->Buffer != NULL) {
        static const WCHAR suffix[] = L"\\Parameters";
        USHORT maxBytes = (USHORT)(sizeof(g.ParamBuf) - sizeof(WCHAR));
        if (RegistryPath->Length + sizeof(suffix) - sizeof(WCHAR) <= maxBytes) {
            RtlCopyMemory(g.ParamBuf, RegistryPath->Buffer, RegistryPath->Length);
            RtlCopyMemory((PUCHAR)g.ParamBuf + RegistryPath->Length, suffix, sizeof(suffix));
            g.ParamPath.Buffer        = g.ParamBuf;
            g.ParamPath.Length        = (USHORT)(RegistryPath->Length + sizeof(suffix) - sizeof(WCHAR));
            g.ParamPath.MaximumLength = sizeof(g.ParamBuf);
        }
    }

    (VOID)RegReadU32(L"GuardTrips", &trips);
    if (RegReadU32(L"GuardRunning", &prevGuard) && prevGuard != 0U) {
        trips++;
        RegWriteU32(L"GuardTrips", trips);
        RegWriteU32(L"GuardRunning", 0U);
    }
    g.GuardTrips = trips;

    RtlInitUnicodeString(&devName, KCAM_DEVICE_NT_NAME);
    RtlInitUnicodeString(&dosName, KCAM_DEVICE_DOS_NAME);
    st = IoCreateDevice(DriverObject, 0U, &devName, FILE_DEVICE_KLIMTCAM, 0U, FALSE, &g.DevObj);
    if (!NT_SUCCESS(st)) {
        return st;
    }
    st = IoCreateSymbolicLink(&dosName, &devName);
    if (!NT_SUCCESS(st)) {
        IoDeleteDevice(g.DevObj);
        g.DevObj = NULL;
        return st;
    }
    g.SymLinkCreated = TRUE;

    if (NT_SUCCESS(IoRegisterShutdownNotification(g.DevObj))) {
        g.ShutdownReg = TRUE;
    }

    PmifLockInit();

    g.Cksys      = MapPhys(PA_CKSYS,          0x1000U, (1U << 0));
    g.Cksys2     = MapPhys(PA_CKSYS2,         0x1000U, (1U << 1));
    g.Gpio       = MapPhys(PA_GPIO,           0x1000U, (1U << 2));
    g.ImpW       = MapPhys(PA_IMP_IIC_WRAP_W, 0x1000U, (1U << 3));
    g.ImpN       = MapPhys(PA_IMP_IIC_WRAP_N, 0x1000U, (1U << 4));
    g.I2c6       = MapPhys(PA_I2C6,           0x1000U, (1U << 5));
    g.I2c2       = MapPhys(PA_I2C2,           0x1000U, (1U << 6));
    g.I2c4       = MapPhys(PA_I2C4,           0x1000U, (1U << 7));
    g.I2c8       = MapPhys(PA_I2C8,           0x1000U, (1U << 8));
    g.I2c9       = MapPhys(PA_I2C9_AP,        0x1000U, (1U << 9));
    g.HwvAp      = MapPhys(PA_HWV_AP,         0x3000U, (1U << 10));
    g.VlpCksys   = MapPhys(PA_VLP_CKSYS,      0x1000U, (1U << 11));
    g.Pmif       = MapPhys(PA_PMIF_M,         0x1000U, (1U << 12));
    g.MmSmmu     = MapPhys(PA_MM_SMMU,        0x1000U, (1U << 13));
    g.MminfraHwv = MapPhys(PA_MMINFRA_HWV,    0x1000U, (1U << 14));
    g.MmHwCcf    = MapPhys(PA_MM_HW_CCF,      0x3000U, (1U << 15));
    g.Mmpc       = MapPhys(PA_MMPC,           0x1000U, (1U << 16));

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = KcamDispatchCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = KcamDispatchClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = KcamDispatchIoctl;
    DriverObject->MajorFunction[IRP_MJ_SHUTDOWN]       = KcamDispatchShutdown;
    DriverObject->DriverUnload                         = KcamUnload;

    return STATUS_SUCCESS;
}
