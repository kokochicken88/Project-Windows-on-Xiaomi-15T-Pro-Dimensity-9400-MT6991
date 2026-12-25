// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtSptCore_v0_1.c - Pure-C MT6363 Self-Protection-Timer (SELFWDT 0x0A14)
 *                       disarm state machine and diagnostic reader.
 */
#include "KlimtSptCore_v0_1.h"

static void ZeroMem(void *Dst, KSPT_U32 Len)
{
    KSPT_U8 *p = (KSPT_U8 *)Dst;
    KSPT_U32 i;
    for (i = 0U; i < Len; i++) {
        p[i] = 0U;
    }
}

static KSPT_BOOL Rd6363(KSPT_CORE *C, KSPT_U16 Reg, KSPT_U8 *Val)
{
    if (C->Hal.SpmiRd == 0) {
        C->BusErrors++;
        return KSPT_FALSE;
    }
    if (!C->Hal.SpmiRd(C->Hal.Ctx, KSPT_MT6363_SID, Reg, Val)) {
        C->BusErrors++;
        return KSPT_FALSE;
    }
    return KSPT_TRUE;
}

/*
 * Hard-enforced single-register, single-bit write gate.
 * ONLY allows clearing bit 0 of MT6363 (SID 0x04) reg 0x0A14,
 * preserving bits [7:1] verbatim (e.g. 0x41 -> 0x40).
 */
static KSPT_BOOL WrSelfWdtClearBit0(KSPT_CORE *C, KSPT_U8 CurVal, KSPT_U8 *ReadbackOut)
{
    KSPT_U8 target;
    KSPT_U8 rb = CurVal;

    *ReadbackOut = CurVal;

    if (C->Mode < KSPT_MODE_DISARM) {
        return KSPT_FALSE;
    }
    if (!C->ChipIdOk || C->WriteBlocked) {
        return KSPT_FALSE;
    }
    if (C->Hal.SpmiWr == 0) {
        C->BusErrors++;
        return KSPT_FALSE;
    }

    target = (KSPT_U8)(CurVal & 0xFEU);
    /* Invariant check: bit 0 must be 0, upper 7 bits identical */
    if ((target & MT6363_SELFWDT_EN_MASK) != 0U ||
        ((target ^ CurVal) & 0xFEU) != 0U) {
        return KSPT_FALSE;
    }

    C->WriteAttempts++;
    if (!C->Hal.SpmiWr(C->Hal.Ctx, KSPT_MT6363_SID, MT6363_REG_SELFWDT, target)) {
        C->BusErrors++;
        return KSPT_FALSE;
    }

    if (!Rd6363(C, MT6363_REG_SELFWDT, &rb)) {
        return KSPT_FALSE;
    }
    *ReadbackOut = rb;

    if ((rb & MT6363_SELFWDT_EN_MASK) == 0U) {
        C->DisarmCount++;
        return KSPT_TRUE;
    }

    /* Hardware rejected/dropped write (e.g. PMIF-M-MPU): stop further write attempts */
    C->WriteBlocked = KSPT_TRUE;
    return KSPT_FALSE;
}

static void ReadFullSnapshot(KSPT_CORE *C)
{
    KSPT_U8 lo = 0U, hi = 0U, v = 0U;

    if (Rd6363(C, MT6363_REG_PONSTS, &v))      { C->PonSts = v; }
    if (Rd6363(C, MT6363_REG_POFFSTS_L, &lo) &&
        Rd6363(C, MT6363_REG_POFFSTS_H, &hi))  { C->PoffSts = (KSPT_U16)(((KSPT_U16)hi << 8) | lo); }
    if (Rd6363(C, MT6363_REG_POFFSTS2, &v))    { C->PoffSts2 = v; }
    if (Rd6363(C, MT6363_REG_STS_THR_LOC, &v)) { C->StsThrLoc = v; }
    if (Rd6363(C, MT6363_REG_TOPSTATUS, &v))   { C->TopStatus = v; }
    if (Rd6363(C, MT6363_REG_WDTRSTB, &v))     { C->WdtRstb = v; }
    if (Rd6363(C, MT6363_REG_PMRC_EN0, &v))    { C->PmrcEn0 = v; }
    if (Rd6363(C, MT6363_REG_PMRC_EN1, &v))    { C->PmrcEn1 = v; }
    if (Rd6363(C, MT6363_REG_VR_SDN_MODE4, &lo) &&
        Rd6363(C, MT6363_REG_VR_SDN_MODE5, &hi)) {
        C->VrSdnMode45 = (KSPT_U16)(((KSPT_U16)hi << 8) | lo);
    }
    if (Rd6363(C, MT6363_REG_PWRHOLD, &v))     { C->PwrHold = v; }
    if (Rd6363(C, MT6363_REG_BOOT_PHASE, &v))  { C->BootPhase = v; }
    if (Rd6363(C, MT6363_REG_STRUP_CON11, &v)) { C->StrupCon11 = v; }
    if (Rd6363(C, MT6363_REG_STRUP_CON12, &v)) { C->StrupCon12 = v; }
    if (Rd6363(C, MT6363_REG_PSC_CON10, &v))   { C->PscCon10 = v; }
    if (Rd6363(C, MT6363_REG_LP_CNT, &v))      { C->LpCnt = v; }
    if (Rd6363(C, MT6363_REG_PSC_STAT13, &v))  { C->PscStat13 = v; }
    if (Rd6363(C, MT6363_REG_STRUP_CON4, &v))  { C->StrupCon4 = v; }
    if (Rd6363(C, MT6363_REG_VA15_CON0, &v))   { C->Va15Con0 = v; }
    if (Rd6363(C, MT6363_REG_VA15_CON1, &v))   { C->Va15Con1 = v; }
    if (Rd6363(C, MT6363_REG_VA15_OP_EN, &v))  { C->Va15OpEn = v; }
    if (Rd6363(C, MT6363_REG_VA15_VOSEL, &v))  { C->Va15Vosel = v; }
}

void KsptCoreInit(KSPT_CORE *C, const KSPT_HAL *Hal, KSPT_U32 Mode)
{
    ZeroMem(C, (KSPT_U32)sizeof(*C));
    if (Hal != 0) {
        C->Hal = *Hal;
    }
    C->Mode = (Mode == KSPT_MODE_READONLY) ? KSPT_MODE_READONLY : KSPT_MODE_DISARM;
    C->Result = KSPT_RES_INIT;
}

void KsptCoreStart(KSPT_CORE *C)
{
    KSPT_U8 c0 = 0U, c1 = 0U, c2 = 0U, c3 = 0U;
    KSPT_U8 swdt = 0U, rb = 0U;

    /* 1. Verify MT6363 Chip ID before any write */
    if (!Rd6363(C, MT6363_REG_CID0, &c0) ||
        !Rd6363(C, MT6363_REG_CID1, &c1) ||
        !Rd6363(C, MT6363_REG_CID2, &c2) ||
        !Rd6363(C, MT6363_REG_CID3, &c3)) {
        C->Result = KSPT_RES_BUS_ERROR;
        return;
    }

    C->ChipId = ((KSPT_U32)c0 << 24) | ((KSPT_U32)c1 << 16) |
                ((KSPT_U32)c2 << 8)  | (KSPT_U32)c3;
    C->ChipIdOk = (C->ChipId == KSPT_MT6363_EXPECTED_ID) ? KSPT_TRUE : KSPT_FALSE;

    /* 2. Capture full read-only diagnostic snapshot */
    ReadFullSnapshot(C);

    /* 3. Read current SELFWDT (0x0A14) */
    if (!Rd6363(C, MT6363_REG_SELFWDT, &swdt)) {
        C->Result = KSPT_RES_BUS_ERROR;
        return;
    }
    C->SelfWdtBefore = swdt;
    C->SelfWdtAfter  = swdt;
    C->SelfWdtNow    = swdt;

    if (!C->ChipIdOk) {
        C->Result = KSPT_RES_CHIP_MISMATCH;
        return;
    }

    if (C->Mode < KSPT_MODE_DISARM) {
        C->Result = KSPT_RES_READONLY;
        return;
    }

    if ((swdt & MT6363_SELFWDT_EN_MASK) == 0U) {
        C->Result = KSPT_RES_ALREADY_OFF;
        return;
    }

    /* 4. Clear bit 0 and verify readback */
    if (WrSelfWdtClearBit0(C, swdt, &rb)) {
        C->SelfWdtAfter = rb;
        C->SelfWdtNow   = rb;
        C->Result       = KSPT_RES_DISARMED_OK;
    } else {
        C->SelfWdtAfter = rb;
        C->SelfWdtNow   = rb;
        C->Result = C->WriteBlocked ? KSPT_RES_WRITE_BLOCKED : KSPT_RES_BUS_ERROR;
    }
}

void KsptCoreTick(KSPT_CORE *C)
{
    KSPT_U8 v = 0U, rb = 0U;

    C->Ticks++;

    /* Lightweight read-only telemetry refresh */
    if (Rd6363(C, MT6363_REG_TOPSTATUS, &v))  { C->TopStatus = v; }
    if (Rd6363(C, MT6363_REG_PMRC_EN0, &v))   { C->PmrcEn0 = v; }
    if (Rd6363(C, MT6363_REG_PMRC_EN1, &v))   { C->PmrcEn1 = v; }
    if (Rd6363(C, MT6363_REG_VA15_CON0, &v))  { C->Va15Con0 = v; }
    if (Rd6363(C, MT6363_REG_VA15_OP_EN, &v)) { C->Va15OpEn = v; }

    if (!Rd6363(C, MT6363_REG_SELFWDT, &v)) {
        return;
    }
    C->SelfWdtNow = v;

    /* If something re-armed SELFWDT bit 0 during runtime, disarm it again */
    if (C->Mode >= KSPT_MODE_DISARM && C->ChipIdOk && !C->WriteBlocked &&
        (v & MT6363_SELFWDT_EN_MASK) != 0U) {
        C->RearmSeen++;
        if (WrSelfWdtClearBit0(C, v, &rb)) {
            C->SelfWdtNow = rb;
            C->Result     = KSPT_RES_DISARMED_OK;
        } else {
            C->SelfWdtNow = rb;
            if (C->WriteBlocked) {
                C->Result = KSPT_RES_WRITE_BLOCKED;
            }
        }
    }
}
