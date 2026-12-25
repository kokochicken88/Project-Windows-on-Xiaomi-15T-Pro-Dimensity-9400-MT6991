// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
// CSI PHY setup ported from mtk_cam-seninf-hw_phy_3_0.c, Copyright (c) 2019 MediaTek Inc. (GPL-2.0),
// as published in MiCode/mtkcam-kernel_device_modules, branch bsp-klimt-v-oss.
/*
 * KlimtCamCore_v0_2.h - Freestanding pure-C camera hardware math, safety table,
 * OEM power-sequence validator, CSI_PHY_3_0 timing/EQ calculator, sensor AE/gain math,
 * and Xiaomi EEPROM (AWB + 17x13 LSC + AF DAC) parser.
 */
#ifndef KLIMT_CAM_CORE_V0_2_H
#define KLIMT_CAM_CORE_V0_2_H

#include "KlimtCamIoctl_v0_2.h"

/* ---- ET5907MV Camera PMIC (I2C6, 7-bit addr 0x35) ---- */
#define ET5907_I2C_ADDR7            0x35U
#define ET5907_REG_CHIP_ID          0x00U
#define ET5907_REG_ENABLE           0x03U
#define ET5907_REG_LDO0             0x04U
#define ET5907_REG_DISCHARGE        0x10U
#define ET5907_MAX_LDO              7U

/* ---- MT6373 Camera Rails (PMIF-M, SPMI SID 0x05) ---- */
#define MT6373_SID                  0x05U
#define MT6373_REG_SWCID_BASE       0x0008U
#define MT6373_REG_VBUCK8_EN        0x0243U
#define MT6373_REG_VBUCK8_VOSEL     0x0254U
#define MT6373_REG_VRFIO18_AIF_EN   0x1BCDU
#define MT6373_REG_VRFIO18_AIF_VOC  0x1E94U
#define MT6373_REG_VRFIO18_AIF_VOS  0x1E95U

#define KCAM_GPIO_NONE              0xFFFFU
#define KCAM_ET_LDO_NONE            0xFFU

/* Hard per-lens static hardware specification */
typedef struct _KCAM_LENS_SPEC {
    KCAM_U32    LensIdx;
    const char *Name;
    KCAM_U32    I2cBusId;
    KCAM_U8     SensorAddr7;
    KCAM_U16    SensorIdReg;
    KCAM_U16    ExpectedId;
    KCAM_U16    ExpectedIdAlt;
    KCAM_U8     EepromAddr7;
    KCAM_U32    EepromSize;
    KCAM_U32    LscOffset;
    KCAM_U32    RawLsc17x13Offset;  /* 0 if not present; Wide=0x0EF4, Tele=0x0EE0 (BE16 planar 17x13x4) */
    KCAM_U8     VcmAddr7;

    /* Power rails */
    KCAM_U32    Dvdd1Mv;
    KCAM_U32    DovddMv;
    KCAM_U8     AvddEtLdo;
    KCAM_U16    AvddGpio;
    KCAM_U32    AvddMv;             /* Tele strictly 2200 mV! */
    KCAM_U8     DvddEtLdo;
    KCAM_U16    DvddGpio;
    KCAM_U32    DvddMv;
    KCAM_U8     AfvddEtLdo;
    KCAM_U32    AfvddMv;

    /* Clocks & Pins */
    KCAM_U32    CamtgIdx;
    KCAM_U32    MclkMhz;
    KCAM_U16    MclkGpio;
    KCAM_U16    RstGpio;
    KCAM_U32    PostRstDelayMs;
} KCAM_LENS_SPEC;

/* Per-lens MIPI CSI-2 capture mode & OEM CSI_PHY_3_0 parameters */
typedef struct _KCAM_CAPTURE_MODE {
    KCAM_U32 LensIdx;
    KCAM_U32 Width;
    KCAM_U32 Height;
    KCAM_U32 Stride;            /* 16-byte aligned packed RAW10 row stride */
    KCAM_U32 BayerOrder;        /* 0=RGGB, 1=GRBG, 2=GBRG, 3=BGGR */
    KCAM_U32 Pclk;              /* Hz */
    KCAM_U32 LineLength;        /* pixel clocks per line */
    KCAM_U32 MinFrameLength;    /* lines at 30 fps */
    KCAM_U32 MaxFrameLength;    /* max lines */
    KCAM_U32 MinGainQ10;        /* 1024 = 1.0x */
    KCAM_U32 MaxGainQ10;        /* e.g. 15872 (15.5x) or 65536 (64x) */
    KCAM_U32 GainMul;           /* OV=256 (Q8), Samsung=32 (Q5) */
    KCAM_U32 IsData16;          /* 0 = 16-addr/8-data (OV), 1 = 16-addr/16-data (Samsung) */

    /* CSI port & PHY routing (verified from klimt-live.dts + klimt*_Sensor.c) */
    KCAM_U32 CsiPort;           /* 2=Tele, 3=Front, 4=Wide, 5=Ultra */
    KCAM_U32 AsyncIdx;          /* 0=Tele, 1=Front, 2=Wide, 3=Ultra */
    KCAM_U32 IsCphy;            /* 1=C-PHY 3-trio, 0=D-PHY 4-lane */
    KCAM_U32 NumLanes;          /* 3 or 4 */
    KCAM_U64 MipiPixelRate;     /* pixels/sec */

    /* Xiaomi per-lens CSI PHY overrides */
    KCAM_U32 CdrDelayEn;
    KCAM_U32 CdrDelay;
    KCAM_U32 EqEn;
    KCAM_U32 EqBw;
    KCAM_U32 NotFixedTrailSettle;
    KCAM_U32 NotFixedDphySettle;
    KCAM_U32 DphyDataSettle;
    KCAM_U32 DphyClkSettle;
    KCAM_U32 DphyTrail;
} KCAM_CAPTURE_MODE;

/* Computed MT6991 CSI_PHY_3_0 parameters for a given lens mode */
typedef struct _KCAM_CSI_TIMING {
    KCAM_U64 DataRate;          /* bps/lane (D-PHY) or sps/trio (C-PHY) */
    KCAM_U32 En16BitMode;       /* 1 if DataRate <= 4.5G, else 0 */
    KCAM_U32 SettleDt;          /* RG_CDPHY_RX_LDx_HS_SETTLE_PARAMETER */
    KCAM_U32 SettleCk;          /* RG_DPHY_RX_LCx_HS_SETTLE_PARAMETER */
    KCAM_U32 HsTrail;           /* RG_CDPHY_RX_LDx_HS_TRAIL_PARAMETER */
    KCAM_U32 HsTrailEn;         /* RG_CDPHY_RX_LDx_HS_TRAIL_EN */
    KCAM_U32 EqTier;            /* 0:<1.5G, 1:<2.5G, 2:<4.5G, 3:<6.5G, 4:>=6.5G */
} KCAM_CSI_TIMING;

/* Decoded Xiaomi factory EEPROM metadata (AWB + AF + 17x13 LSC) */
typedef struct _KCAM_EEPROM_PARSED {
    KCAM_U32 Valid;
    KCAM_U8  VendorId;
    KCAM_U8  Year;
    KCAM_U8  Month;
    KCAM_U8  Day;
    KCAM_U8  LensId;
    KCAM_U8  VcmId;
    KCAM_U8  DriverId;
    KCAM_U8  OisVer;
    KCAM_U8  SensorVer;
    KCAM_U16 UnitR, UnitGr, UnitGb, UnitB;
    KCAM_U16 GoldenR, GoldenGr, GoldenGb, GoldenB;
    KCAM_U32 CalGainR, CalGainG, CalGainB;   /* MTK Q10 (1024 = 1.0) */
    KCAM_U32 FacGainR, FacGainG, FacGainB;
    KCAM_U16 AfInfDac;
    KCAM_U16 AfMidDac;
    KCAM_U16 AfMacDac;
    KCAM_U32 LscValid;
    KCAM_U32 LscMagic0;
    KCAM_U32 RawLsc17x13Valid;
} KCAM_EEPROM_PARSED;

/* Hardware ops abstraction for kernel & simulator */
typedef struct _KCAM_HW_OPS {
    void *Ctx;
    int (*SetMt6373Vbuck8)(void *Ctx, int Enable, KCAM_U32 Mv);
    int (*SetMt6373Vrfio18)(void *Ctx, int Enable, KCAM_U32 Mv);
    int (*SetEt5907Ldo)(void *Ctx, KCAM_U8 LdoOffset, int Enable, KCAM_U32 Mv);
    int (*SetGpioOut)(void *Ctx, KCAM_U16 Pin, int High);
    int (*SetMclkPin)(void *Ctx, KCAM_U16 Pin, int Enable);
    int (*SetMclkClk)(void *Ctx, KCAM_U32 CamtgIdx, int Enable, KCAM_U32 Mhz);
    void (*DelayMs)(void *Ctx, KCAM_U32 Ms);
} KCAM_HW_OPS;

/* Pure-C API */
const KCAM_LENS_SPEC    *KcamGetLensSpec(KCAM_U32 LensIdx);
const KCAM_CAPTURE_MODE *KcamGetCaptureMode(KCAM_U32 LensIdx);

int KcamEt5907MvToReg(KCAM_U8 LdoOffset, KCAM_U32 Mv, KCAM_U8 *OutRegVal);
int KcamMt6373Vbuck8MvToReg(KCAM_U32 Mv, KCAM_U8 *OutRegVal);
int KcamMt6373Vrfio18MvToReg(KCAM_U32 Mv, KCAM_U8 *OutVosel);
int KcamVlpCamtgParentForMhz(KCAM_U32 Mhz, KCAM_U32 *OutParentIdx);

int  KcamLensPowerOn(const KCAM_HW_OPS *Ops, KCAM_U32 LensIdx, KCAM_U32 *OutErrStep);
void KcamLensPowerOff(const KCAM_HW_OPS *Ops, KCAM_U32 LensIdx);

int  KcamComputeCsiTiming(KCAM_U32 LensIdx, KCAM_U64 SeninfClkHz, KCAM_CSI_TIMING *Out);
int  KcamComputeExposure(KCAM_U32 LensIdx, KCAM_U32 ExposureUs, KCAM_U32 *OutLines, KCAM_U32 *OutFrameLen);
int  KcamComputeGainReg(KCAM_U32 LensIdx, KCAM_U32 GainQ10, KCAM_U16 *OutGainReg);

void KcamParseXiaomiEeprom(const KCAM_U8 *Buf, KCAM_U32 Len, KCAM_U32 LscOffset,
                           KCAM_U32 RawLscOffset, KCAM_EEPROM_PARSED *Out);
int  KcamExtractLsc17x13(const KCAM_U8 *Buf, KCAM_U32 Len, KCAM_U32 RawLscOffset,
                         KCAM_U16 OutGrid[4][13][17]);
const char *KcamVendorName(KCAM_U8 VendorId);

void KcamAnalyzeCanaryBuffer(const KCAM_U8 *Buf, KCAM_U32 Len, KCAM_U32 Canary32,
                             KCAM_U32 *OutChangedBytes, KCAM_U32 *OutNonZeroBytes);

#endif /* KLIMT_CAM_CORE_V0_2_H */
