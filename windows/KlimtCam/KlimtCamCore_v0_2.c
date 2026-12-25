// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
// CSI PHY setup ported from mtk_cam-seninf-hw_phy_3_0.c, Copyright (c) 2019 MediaTek Inc. (GPL-2.0),
// as published in MiCode/mtkcam-kernel_device_modules, branch bsp-klimt-v-oss.
/*
 * KlimtCamCore_v0_2.c - Pure-C hardware voltage math, OEM power sequencing,
 * MT6991 CSI_PHY_3_0 timing/EQ calculator, sensor AE/gain math, and Xiaomi EEPROM
 * (Big-Endian AWB + AF DAC + 17x13 planar LSC) parser.
 */
#include "KlimtCamCore_v0_2.h"

static const KCAM_LENS_SPEC g_LensSpecs[KCAM_LENS_COUNT] = {
    /* 0: Wide 1x - OmniVision OVX9100 (real chip ID reg 0x300A = 0x5650; Xiaomi adds +2 -> 0x5652) */
    {
        KCAM_LENS_WIDE, "Wide_OVX9100",
        2U, 0x10U, 0x300AU, 0x5650U, 0x5652U,
        0x51U, 0x4000U, 0x078CU, 0x0065U, 0x0CU,
        1300U, 1800U,
        3U, KCAM_GPIO_NONE, 2800U,
        KCAM_ET_LDO_NONE, 180U, 1150U,
        2U, 3300U,
        3U, 24U, 196U, 197U, 10U
    },
    /* 1: Front Selfie - Samsung S5KKDS */
    {
        KCAM_LENS_FRONT, "Front_S5KKDS",
        9U, 0x10U, 0x0000U, 0x484FU, 0x484FU,
        0x51U, 0x2000U, 0x078CU, 0x0065U, 0x00U,
        1300U, 1800U,
        5U, KCAM_GPIO_NONE, 2800U,
        1U, KCAM_GPIO_NONE, 1050U,
        KCAM_ET_LDO_NONE, 0U,
        0U, 26U, 79U, 204U, 10U
    },
    /* 2: Ultra-Wide 0.6x - OmniVision OV13B */
    {
        KCAM_LENS_ULTRA, "Ultra_OV13B",
        4U, 0x36U, 0x300BU, 0x0D42U, 0x0D43U,
        0x50U, 0x2000U, 0x078CU, 0x0065U, 0x00U,
        1300U, 1800U,
        KCAM_ET_LDO_NONE, 207U, 2800U,
        0U, KCAM_GPIO_NONE, 1200U,
        KCAM_ET_LDO_NONE, 0U,
        1U, 24U, 80U, 187U, 8U
    },
    /* 3: Telephoto 5x - Samsung S5KJN5 (AVDD strictly 2.20V!) */
    {
        KCAM_LENS_TELE, "Tele_S5KJN5",
        8U, 0x2DU, 0x0000U, 0x38E5U, 0x38E7U,
        0x54U, 0x4000U, 0x0778U, 0x0065U, 0x0CU,
        1300U, 1800U,
        6U, KCAM_GPIO_NONE, 2200U,
        KCAM_ET_LDO_NONE, 181U, 1000U,
        4U, 3300U,
        2U, 24U, 192U, 193U, 10U
    }
};

/* Verified from klimt*_Sensor.c Mode[0] (preview_setting: all clean RAW10 DT=0x2B VC=0!) */
static const KCAM_CAPTURE_MODE g_CaptureModes[KCAM_LENS_COUNT] = {
    /* 0: Wide OVX9100: 4096x3072 (stride=5120), BGGR, C-PHY 3-trio port 4 (async 2), cdr_delay=9 */
    {
        KCAM_LENS_WIDE, 4096U, 3072U, 5120U, 3U,
        75000000U, 900U, 2776U, 65000U,
        1024U, 16320U, 256U, 0U,
        4U, 2U, 1U, 3U, 2232576000ULL,
        1U, 9U, 0U, 0U, 0U, 0U, 0U, 0U, 0U
    },
    /* 1: Front S5KKDS: 3280x2464 (raw=4100 -> 16B aligned stride=4112), GRBG, D-PHY 4-lane port 3 (async 1) */
    {
        KCAM_LENS_FRONT, 3280U, 2464U, 4112U, 1U,
        560400000U, 3712U, 5024U, 65000U,
        1024U, 65536U, 32U, 1U,
        3U, 1U, 0U, 4U, 546000000ULL,
        0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 13U
    },
    /* 2: Ultra OV13B: 4000x3000 (raw=5000 -> 16B aligned stride=5008), BGGR, D-PHY 4-lane port 5 (async 3) */
    {
        KCAM_LENS_ULTRA, 4000U, 3000U, 5008U, 3U,
        112000000U, 1176U, 3174U, 65000U,
        1024U, 15872U, 256U, 0U,
        5U, 3U, 0U, 4U, 448000000ULL,
        0U, 0U, 1U, 1U, 1U, 1U, 0x28U, 0x28U, 0x40U
    },
    /* 3: Tele S5KJN5: 4096x3072 (stride=5120), GRBG (verified on real v0.3 tele_raw10.bin!), C-PHY 3-trio port 2 (async 0), cdr_delay=12 */
    {
        KCAM_LENS_TELE, 4096U, 3072U, 5120U, 1U,
        920000000U, 4784U, 6408U, 65000U,
        1024U, 65536U, 32U, 1U,
        2U, 0U, 1U, 3U, 1824000000ULL,
        1U, 12U, 0U, 0U, 0U, 0U, 0U, 0U, 0U
    }
};

const KCAM_LENS_SPEC *KcamGetLensSpec(KCAM_U32 LensIdx)
{
    if (LensIdx >= KCAM_LENS_COUNT) { return (const KCAM_LENS_SPEC *)0; }
    return &g_LensSpecs[LensIdx];
}

const KCAM_CAPTURE_MODE *KcamGetCaptureMode(KCAM_U32 LensIdx)
{
    if (LensIdx >= KCAM_LENS_COUNT) { return (const KCAM_CAPTURE_MODE *)0; }
    return &g_CaptureModes[LensIdx];
}

int KcamEt5907MvToReg(KCAM_U8 LdoOffset, KCAM_U32 Mv, KCAM_U8 *OutRegVal)
{
    KCAM_U32 reg;
    if (OutRegVal == (KCAM_U8 *)0 || LdoOffset >= ET5907_MAX_LDO) { return 0; }
    if (LdoOffset < 2U) {
        if (Mv < 600U || Mv > 1800U) { return 0; }
        reg = (Mv - 600U) / 6U;
    } else {
        if (Mv < 1200U || Mv > 3400U) { return 0; }
        reg = (Mv - 1200U) / 10U;
    }
    if (reg > 255U) { return 0; }
    *OutRegVal = (KCAM_U8)reg;
    return 1;
}

int KcamMt6373Vbuck8MvToReg(KCAM_U32 Mv, KCAM_U8 *OutRegVal)
{
    if (OutRegVal == (KCAM_U8 *)0 || Mv < 800U || Mv > 1400U) { return 0; }
    *OutRegVal = (KCAM_U8)((Mv * 1000U) / 12500U);
    return 1;
}

int KcamMt6373Vrfio18MvToReg(KCAM_U32 Mv, KCAM_U8 *OutVosel)
{
    KCAM_U32 idx;
    if (OutVosel == (KCAM_U8 *)0 || Mv < 1700U || Mv > 1900U || ((Mv - 600U) % 100U) != 0U) { return 0; }
    idx = (Mv - 600U) / 100U;
    if (idx > 15U) { return 0; }
    *OutVosel = (KCAM_U8)idx;
    return 1;
}

int KcamVlpCamtgParentForMhz(KCAM_U32 Mhz, KCAM_U32 *OutParentIdx)
{
    if (OutParentIdx == (KCAM_U32 *)0) { return 0; }
    if (Mhz == 26U) { *OutParentIdx = 0U; return 1; }
    if (Mhz == 24U) { *OutParentIdx = 7U; return 1; }
    return 0;
}

static int SetRail(const KCAM_HW_OPS *Ops, KCAM_U8 EtLdo, KCAM_U16 Gpio, int Enable, KCAM_U32 Mv)
{
    if (EtLdo != KCAM_ET_LDO_NONE) { return Ops->SetEt5907Ldo(Ops->Ctx, EtLdo, Enable, Mv); }
    if (Gpio != KCAM_GPIO_NONE)    { return Ops->SetGpioOut(Ops->Ctx, Gpio, Enable ? 1 : 0); }
    return 1;
}

int KcamLensPowerOn(const KCAM_HW_OPS *Ops, KCAM_U32 LensIdx, KCAM_U32 *OutErrStep)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(LensIdx);
    if (Ops == (const KCAM_HW_OPS *)0 || s == (const KCAM_LENS_SPEC *)0) {
        if (OutErrStep) { *OutErrStep = 1U; }
        return 0;
    }
    if (!Ops->SetGpioOut(Ops->Ctx, s->RstGpio, 0)) {
        if (OutErrStep) { *OutErrStep = 10U; }
        goto fail;
    }
    if (!Ops->SetMt6373Vbuck8(Ops->Ctx, 1, s->Dvdd1Mv)) {
        if (OutErrStep) { *OutErrStep = 11U; }
        goto fail;
    }
    Ops->DelayMs(Ops->Ctx, 5U);
    if (s->AfvddEtLdo != KCAM_ET_LDO_NONE) {
        if (!Ops->SetEt5907Ldo(Ops->Ctx, s->AfvddEtLdo, 1, s->AfvddMv)) {
            if (OutErrStep) { *OutErrStep = 12U; }
            goto fail;
        }
        Ops->DelayMs(Ops->Ctx, 1U);
    }
    if (!Ops->SetMt6373Vrfio18(Ops->Ctx, 1, s->DovddMv)) {
        if (OutErrStep) { *OutErrStep = 13U; }
        goto fail;
    }
    Ops->DelayMs(Ops->Ctx, 2U);

    if (LensIdx == KCAM_LENS_WIDE || LensIdx == KCAM_LENS_FRONT) {
        if (!SetRail(Ops, s->DvddEtLdo, s->DvddGpio, 1, s->DvddMv)) {
            if (OutErrStep) { *OutErrStep = 14U; }
            goto fail;
        }
        Ops->DelayMs(Ops->Ctx, 2U);
        if (!SetRail(Ops, s->AvddEtLdo, s->AvddGpio, 1, s->AvddMv)) {
            if (OutErrStep) { *OutErrStep = 15U; }
            goto fail;
        }
        Ops->DelayMs(Ops->Ctx, 2U);
    } else {
        if (!SetRail(Ops, s->AvddEtLdo, s->AvddGpio, 1, s->AvddMv)) {
            if (OutErrStep) { *OutErrStep = 15U; }
            goto fail;
        }
        Ops->DelayMs(Ops->Ctx, 2U);
        if (!SetRail(Ops, s->DvddEtLdo, s->DvddGpio, 1, s->DvddMv)) {
            if (OutErrStep) { *OutErrStep = 14U; }
            goto fail;
        }
        Ops->DelayMs(Ops->Ctx, 2U);
    }

    if (!Ops->SetMclkClk(Ops->Ctx, s->CamtgIdx, 1, s->MclkMhz)) {
        if (OutErrStep) { *OutErrStep = 16U; }
        goto fail;
    }
    if (!Ops->SetMclkPin(Ops->Ctx, s->MclkGpio, 1)) {
        if (OutErrStep) { *OutErrStep = 17U; }
        goto fail;
    }
    Ops->DelayMs(Ops->Ctx, 2U);
    if (!Ops->SetGpioOut(Ops->Ctx, s->RstGpio, 1)) {
        if (OutErrStep) { *OutErrStep = 18U; }
        goto fail;
    }
    Ops->DelayMs(Ops->Ctx, s->PostRstDelayMs);
    if (OutErrStep) { *OutErrStep = 0U; }
    return 1;

fail:
    KcamLensPowerOff(Ops, LensIdx);
    return 0;
}

void KcamLensPowerOff(const KCAM_HW_OPS *Ops, KCAM_U32 LensIdx)
{
    const KCAM_LENS_SPEC *s = KcamGetLensSpec(LensIdx);
    if (Ops == (const KCAM_HW_OPS *)0 || s == (const KCAM_LENS_SPEC *)0) { return; }
    (void)Ops->SetGpioOut(Ops->Ctx, s->RstGpio, 0);
    Ops->DelayMs(Ops->Ctx, 1U);
    (void)Ops->SetMclkPin(Ops->Ctx, s->MclkGpio, 0);
    (void)Ops->SetMclkClk(Ops->Ctx, s->CamtgIdx, 0, s->MclkMhz);
    (void)SetRail(Ops, s->AvddEtLdo, s->AvddGpio, 0, 0U);
    (void)SetRail(Ops, s->DvddEtLdo, s->DvddGpio, 0, 0U);
    if (s->AfvddEtLdo != KCAM_ET_LDO_NONE) {
        (void)Ops->SetEt5907Ldo(Ops->Ctx, s->AfvddEtLdo, 0, 0U);
    }
    (void)Ops->SetMt6373Vrfio18(Ops->Ctx, 0, 0U);
    (void)Ops->SetMt6373Vbuck8(Ops->Ctx, 0, 0U);
    Ops->DelayMs(Ops->Ctx, 2U);
}

/* Exact settle_formula from mtk_cam-seninf-hw_phy_3_0.c L314 */
static KCAM_U32 SettleFormula(KCAM_U64 settleNs, KCAM_U64 seninfCk)
{
    KCAM_U64 v = settleNs * seninfCk;
    KCAM_U64 cyc = (v / 1000000000ULL) + ((v % 1000000000ULL) ? 1ULL : 0ULL);
    return (cyc > 6ULL) ? (KCAM_U32)(cyc - 6ULL) : 1U;
}

int KcamComputeCsiTiming(KCAM_U32 LensIdx, KCAM_U64 SeninfClkHz, KCAM_CSI_TIMING *Out)
{
    const KCAM_CAPTURE_MODE *m = KcamGetCaptureMode(LensIdx);
    KCAM_U64 rate;
    if (m == (const KCAM_CAPTURE_MODE *)0 || Out == (KCAM_CSI_TIMING *)0 || SeninfClkHz == 0ULL) {
        return 0;
    }
    if (m->IsCphy) {
        rate = (m->MipiPixelRate * 10ULL * 7ULL) / ((KCAM_U64)m->NumLanes * 16ULL);
    } else {
        rate = (m->MipiPixelRate * 10ULL) / (KCAM_U64)m->NumLanes;
    }
    Out->DataRate    = rate;
    Out->En16BitMode = (rate > 4500000000ULL) ? 0U : 1U;

    if (rate < 1500000000ULL)      { Out->EqTier = 0U; }
    else if (rate < 2500000000ULL) { Out->EqTier = 1U; }
    else if (rate < 4500000000ULL) { Out->EqTier = 2U; }
    else if (rate < 6500000000ULL) { Out->EqTier = 3U; }
    else                           { Out->EqTier = 4U; }

    if (m->IsCphy) {
        Out->SettleDt  = SettleFormula(70ULL, SeninfClkHz); /* CPHY_SETTLE_DEF = 70 ns */
        Out->SettleCk  = Out->SettleDt;
        Out->HsTrail   = 0U;
        Out->HsTrailEn = 0U;
    } else {
        if (m->NotFixedDphySettle) {
            Out->SettleDt = m->DphyDataSettle ? m->DphyDataSettle : SettleFormula(100ULL, SeninfClkHz);
            Out->SettleCk = m->DphyClkSettle  ? m->DphyClkSettle  : 0U;
        } else {
            Out->SettleDt = SettleFormula(100ULL, SeninfClkHz); /* DPHY_SETTLE_DEF = 100 ns */
            Out->SettleCk = 0U;
        }
        if (m->NotFixedTrailSettle) {
            Out->HsTrail   = m->DphyTrail;
            Out->HsTrailEn = (m->DphyTrail != 0U) ? 1U : 0U;
        } else {
            Out->HsTrail   = 0U;
            Out->HsTrailEn = 0U;
        }
    }
    return 1;
}

int KcamComputeExposure(KCAM_U32 LensIdx, KCAM_U32 ExposureUs, KCAM_U32 *OutLines, KCAM_U32 *OutFrameLen)
{
    const KCAM_CAPTURE_MODE *m = KcamGetCaptureMode(LensIdx);
    KCAM_U64 lines64;
    KCAM_U32 lines, fl;
    if (m == (const KCAM_CAPTURE_MODE *)0 || OutLines == (KCAM_U32 *)0 || OutFrameLen == (KCAM_U32 *)0) {
        return 0;
    }
    if (ExposureUs < 100U)    { ExposureUs = 100U; }
    if (ExposureUs > 250000U) { ExposureUs = 250000U; }

    /* lines = (ExposureUs * Pclk) / (1e6 * LineLength) */
    lines64 = ((KCAM_U64)ExposureUs * (KCAM_U64)m->Pclk) / (1000000ULL * (KCAM_U64)m->LineLength);
    if (lines64 < 8ULL) { lines64 = 8ULL; }
    if (lines64 > (KCAM_U64)(m->MaxFrameLength - 32U)) {
        lines64 = (KCAM_U64)(m->MaxFrameLength - 32U);
    }
    lines = (KCAM_U32)lines64;
    /* Keep even for Bayer/Quad-Bayer alignment */
    lines &= ~1U;
    if (lines < 8U) { lines = 8U; }

    fl = m->MinFrameLength;
    if (lines + 32U > fl) {
        fl = (lines + 32U) & ~1U;
    }
    if (fl > m->MaxFrameLength) { fl = m->MaxFrameLength; }

    *OutLines    = lines;
    *OutFrameLen = fl;
    return 1;
}

int KcamComputeGainReg(KCAM_U32 LensIdx, KCAM_U32 GainQ10, KCAM_U16 *OutGainReg)
{
    const KCAM_CAPTURE_MODE *m = KcamGetCaptureMode(LensIdx);
    KCAM_U32 g, reg;
    if (m == (const KCAM_CAPTURE_MODE *)0 || OutGainReg == (KCAM_U16 *)0) { return 0; }
    g = GainQ10;
    if (g < m->MinGainQ10) { g = m->MinGainQ10; }
    if (g > m->MaxGainQ10) { g = m->MaxGainQ10; }
    /* Exact get_gain2reg(): OV = gain * 256 / 1024; Samsung = gain * 32 / 1024 */
    reg = (g * m->GainMul + 512U) / 1024U;
    if (reg < m->GainMul) { reg = m->GainMul; }
    if (reg > 0xFFFFU)    { reg = 0xFFFFU; }
    *OutGainReg = (KCAM_U16)reg;
    return 1;
}

static KCAM_U16 RdBe16(const KCAM_U8 *p)
{
    return (KCAM_U16)(((KCAM_U16)p[0] << 8) | (KCAM_U16)p[1]);
}

static KCAM_U32 RdLe32(const KCAM_U8 *p)
{
    return (KCAM_U32)p[0] | ((KCAM_U32)p[1] << 8) | ((KCAM_U32)p[2] << 16) | ((KCAM_U32)p[3] << 24);
}

/* Exact parser verified against all 4 real Xiaomi 15T Pro EEPROM dumps */
void KcamParseXiaomiEeprom(const KCAM_U8 *Buf, KCAM_U32 Len, KCAM_U32 LscOffset,
                           KCAM_U32 RawLscOffset, KCAM_EEPROM_PARSED *Out)
{
    KCAM_U32 i;
    KCAM_U8 *raw = (KCAM_U8 *)Out;
    if (Out == (KCAM_EEPROM_PARSED *)0) { return; }
    for (i = 0U; i < (KCAM_U32)sizeof(*Out); i++) { raw[i] = 0U; }
    if (Buf == (const KCAM_U8 *)0 || Len < 0x0764U) { return; }

    Out->VendorId  = Buf[0x01U];
    Out->Year      = Buf[0x02U];
    Out->Month     = Buf[0x03U];
    Out->Day       = Buf[0x04U];
    Out->LensId    = Buf[0x08U];
    Out->VcmId     = Buf[0x09U];
    Out->DriverId  = Buf[0x0AU];
    Out->OisVer    = Buf[0x0BU];
    Out->SensorVer = Buf[0x0CU];
    if (Out->VendorId != 0x00U && Out->VendorId != 0xFFU) {
        Out->Valid = 1U;
    }

    /* AF Infinity / Middle / Macro DAC codes @ 0x004B..0x0050 (BE16, Wide/Tele verified) */
    if (Len >= 0x0052U && Buf[0x0045U] == 0x00U && Buf[0x0046U] == 0x02U) {
        Out->AfInfDac = RdBe16(Buf + 0x004BU);
        Out->AfMidDac = RdBe16(Buf + 0x004DU);
        Out->AfMacDac = RdBe16(Buf + 0x004FU);
    }

    /* Factory 2A AWB Gain @ 0x0754..0x0763: Big-Endian uint16 (Unit R,Gr,Gb,B; Golden R,Gr,Gb,B) */
    Out->UnitR    = RdBe16(Buf + 0x0754U);
    Out->UnitGr   = RdBe16(Buf + 0x0756U);
    Out->UnitGb   = RdBe16(Buf + 0x0758U);
    Out->UnitB    = RdBe16(Buf + 0x075AU);
    Out->GoldenR  = RdBe16(Buf + 0x075CU);
    Out->GoldenGr = RdBe16(Buf + 0x075EU);
    Out->GoldenGb = RdBe16(Buf + 0x0760U);
    Out->GoldenB  = RdBe16(Buf + 0x0762U);

    if (Out->UnitR > 0U && Out->UnitB > 0U && (Out->UnitGr + Out->UnitGb) > 0U) {
        KCAM_U32 gAvg = ((KCAM_U32)Out->UnitGr + (KCAM_U32)Out->UnitGb) / 2U;
        Out->CalGainR = (1024U * gAvg + (Out->UnitR / 2U)) / Out->UnitR;
        Out->CalGainG = 1024U;
        Out->CalGainB = (1024U * gAvg + (Out->UnitB / 2U)) / Out->UnitB;
    }
    if (Out->GoldenR > 0U && Out->GoldenB > 0U && (Out->GoldenGr + Out->GoldenGb) > 0U) {
        KCAM_U32 gAvg = ((KCAM_U32)Out->GoldenGr + (KCAM_U32)Out->GoldenGb) / 2U;
        Out->FacGainR = (1024U * gAvg + (Out->GoldenR / 2U)) / Out->GoldenR;
        Out->FacGainG = 1024U;
        Out->FacGainB = (1024U * gAvg + (Out->GoldenB / 2U)) / Out->GoldenB;
    }

    if (LscOffset > 0U && (LscOffset + 4U) <= Len) {
        Out->LscMagic0 = RdLe32(Buf + LscOffset);
        if (Out->LscMagic0 != 0U && Out->LscMagic0 != 0xFFFFFFFFU) {
            Out->LscValid = 1U;
        }
    }
    if (RawLscOffset > 0U && (RawLscOffset + 17U * 13U * 4U * 2U) <= Len) {
        /* Interleaved [13][17][4] BE16 optical response table (center ~1023, corners ~150..600) */
        KCAM_U16 c0  = RdBe16(Buf + RawLscOffset);
        KCAM_U16 mid = RdBe16(Buf + RawLscOffset + (6U * 17U + 8U) * 4U * 2U);
        if (c0 >= 100U && c0 <= 1024U && mid >= 512U && mid <= 1024U && mid >= c0) {
            Out->RawLsc17x13Valid = 1U;
        }
    }
}

int KcamExtractLsc17x13(const KCAM_U8 *Buf, KCAM_U32 Len, KCAM_U32 RawLscOffset,
                        KCAM_U16 OutGrid[4][13][17])
{
    KCAM_U32 ch, r, c;
    if (Buf == (const KCAM_U8 *)0 || RawLscOffset == 0U ||
        (RawLscOffset + 17U * 13U * 4U * 2U) > Len) {
        return 0;
    }
    for (r = 0U; r < 13U; r++) {
        for (c = 0U; c < 17U; c++) {
            KCAM_U32 ptBase = RawLscOffset + (r * 17U + c) * 4U * 2U;
            for (ch = 0U; ch < 4U; ch++) {
                KCAM_U16 v = RdBe16(Buf + ptBase + ch * 2U);
                if (v < 80U || v > 1024U) { return 0; }
                OutGrid[ch][r][c] = v;
            }
        }
    }
    return 1;
}

const char *KcamVendorName(KCAM_U8 VendorId)
{
    switch (VendorId) {
    case 0x01U: return "SUNNY";
    case 0x03U: return "SEMCO";
    case 0x06U: return "QTECH";
    case 0x07U: return "OFILM";
    case 0x10U: return "AAC";
    default:    return "UNKNOWN";
    }
}

void KcamAnalyzeCanaryBuffer(const KCAM_U8 *Buf, KCAM_U32 Len, KCAM_U32 Canary32,
                             KCAM_U32 *OutChangedBytes, KCAM_U32 *OutNonZeroBytes)
{
    KCAM_U32 i, changed = 0U, nz = 0U;
    KCAM_U8 cbytes[4];
    cbytes[0] = (KCAM_U8)(Canary32 & 0xFFU);
    cbytes[1] = (KCAM_U8)((Canary32 >> 8) & 0xFFU);
    cbytes[2] = (KCAM_U8)((Canary32 >> 16) & 0xFFU);
    cbytes[3] = (KCAM_U8)((Canary32 >> 24) & 0xFFU);
    if (Buf != (const KCAM_U8 *)0) {
        for (i = 0U; i < Len; i++) {
            KCAM_U8 b = Buf[i];
            if (b != cbytes[i & 3U]) { changed++; }
            if (b != 0U)             { nz++; }
        }
    }
    if (OutChangedBytes) { *OutChangedBytes = changed; }
    if (OutNonZeroBytes) { *OutNonZeroBytes = nz; }
}
