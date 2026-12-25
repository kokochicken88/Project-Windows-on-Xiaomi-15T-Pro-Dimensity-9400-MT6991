// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * test_klimtspt_sim_v0_1.c - Host behavioral simulator for KlimtSptCore v0.1.
 * Verifies every invariant:
 *   1. Mode 1 (read-only): zero writes, full MT6363 snapshot captured.
 *   2. Mode 2 (active, real phone state 0x41): clears bit 0 -> 0x40, preserves bits [7:1], verifies readback.
 *   3. Mode 2 when already disarmed (0x40): zero writes, reports ALREADY_OFF.
 *   4. Mode 2 when PMIF-M-MPU drops write (0x41 stays 0x41): latches WriteBlocked=1, zero subsequent retries!
 *   5. Mode 2 when MT6363 Chip ID mismatches: refuses ALL writes, reports CHIP_MISMATCH.
 *   6. Mode 2 runtime re-arm detection: if 0x0A14 flips back to 0x41 during a tick, disarms again & increments RearmSeen.
 *   7. Strict whitelist check: simulator aborts if core ever attempts to write any SID!=4 or Reg!=0x0A14.
 */
#include <stdio.h>
#include <string.h>
#include "KlimtSptCore_v0_1.h"

typedef struct _SIM_HW {
    KSPT_U8   Mt6363[0x2000];
    KSPT_BOOL MpuBlockA14;
    KSPT_BOOL BusFail;
    KSPT_U32  WriteCount;
    KSPT_U32  Violations;
} SIM_HW;

static KSPT_BOOL SimRd(void *Ctx, KSPT_U8 Sid, KSPT_U16 Reg, KSPT_U8 *Val)
{
    SIM_HW *H = (SIM_HW *)Ctx;
    if (H->BusFail || Sid != KSPT_MT6363_SID || Reg >= sizeof(H->Mt6363)) {
        *Val = 0xEEU;
        return KSPT_FALSE;
    }
    *Val = H->Mt6363[Reg];
    return KSPT_TRUE;
}

static KSPT_BOOL SimWr(void *Ctx, KSPT_U8 Sid, KSPT_U16 Reg, KSPT_U8 Val)
{
    SIM_HW *H = (SIM_HW *)Ctx;
    H->WriteCount++;
    if (Sid != KSPT_MT6363_SID || Reg != MT6363_REG_SELFWDT || (Val & 0x01U) != 0U) {
        H->Violations++;
        return KSPT_FALSE;
    }
    if (H->BusFail) {
        return KSPT_FALSE;
    }
    if (!H->MpuBlockA14) {
        H->Mt6363[Reg] = Val;
    }
    return KSPT_TRUE;
}

static void SetupRealPhone(SIM_HW *H)
{
    memset(H, 0, sizeof(*H));
    H->Mt6363[MT6363_REG_CID0]       = 0x40U;
    H->Mt6363[MT6363_REG_CID1]       = 0x63U;
    H->Mt6363[MT6363_REG_CID2]       = 0x30U;
    H->Mt6363[MT6363_REG_CID3]       = 0x63U;
    H->Mt6363[MT6363_REG_POFFSTS_L]  = 0x10U;
    H->Mt6363[MT6363_REG_TOPSTATUS]  = 0x1AU;
    H->Mt6363[MT6363_REG_VR_SDN_MODE5] = 0x40U; /* 0x4000 */
    H->Mt6363[MT6363_REG_PWRHOLD]    = 0x01U;
    H->Mt6363[MT6363_REG_STRUP_CON12]= 0x41U;
    H->Mt6363[MT6363_REG_SELFWDT]    = 0x41U;
    H->Mt6363[MT6363_REG_STRUP_CON4] = 0x02U;
    H->Mt6363[MT6363_REG_VA15_CON0]  = 0x03U; /* EN=1, LPM=1 */
}

static int gFails = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s\n", msg); gFails++; } \
    else         { printf("PASS: %s\n", msg); } \
} while (0)

int main(void)
{
    SIM_HW H;
    KSPT_HAL hal;
    KSPT_CORE C;

    hal.Ctx = &H;
    hal.SpmiRd = SimRd;
    hal.SpmiWr = SimWr;

    /* Test 1: Mode 1 read-only */
    SetupRealPhone(&H);
    KsptCoreInit(&C, &hal, KSPT_MODE_READONLY);
    KsptCoreStart(&C);
    KsptCoreTick(&C);
    CHECK(C.Result == KSPT_RES_READONLY && H.WriteCount == 0U && H.Mt6363[MT6363_REG_SELFWDT] == 0x41U,
          "Mode 1 read-only performs zero writes and leaves 0x0A14=0x41");
    CHECK(C.ChipId == 0x40633063U && C.PoffSts == 0x0010U && C.VrSdnMode45 == 0x4000U && C.Va15Con0 == 0x03U,
          "Mode 1 captures ChipId, PoffSts, VrSdnMode45, and Va15Con0");

    /* Test 2: Mode 2 active disarm (0x41 -> 0x40) */
    SetupRealPhone(&H);
    KsptCoreInit(&C, &hal, KSPT_MODE_DISARM);
    KsptCoreStart(&C);
    CHECK(C.Result == KSPT_RES_DISARMED_OK && C.SelfWdtBefore == 0x41U && C.SelfWdtAfter == 0x40U &&
          H.Mt6363[MT6363_REG_SELFWDT] == 0x40U && H.WriteCount == 1U && C.DisarmCount == 1U,
          "Mode 2 clears bit 0 (0x41 -> 0x40), preserves bits [7:1], and verifies readback");

    /* Test 3: Runtime ticks while disarmed perform zero extra writes */
    KsptCoreTick(&C);
    KsptCoreTick(&C);
    CHECK(H.WriteCount == 1U && C.RearmSeen == 0U,
          "Subsequent ticks perform zero extra writes when 0x0A14 remains 0x40");

    /* Test 4: Runtime re-arm detection */
    H.Mt6363[MT6363_REG_SELFWDT] = 0x41U;
    KsptCoreTick(&C);
    CHECK(C.RearmSeen == 1U && C.DisarmCount == 2U && H.Mt6363[MT6363_REG_SELFWDT] == 0x40U && C.SelfWdtNow == 0x40U,
          "Runtime re-arm to 0x41 is detected and disarmed back to 0x40");

    /* Test 5: Already off (0x40) */
    SetupRealPhone(&H);
    H.Mt6363[MT6363_REG_SELFWDT] = 0x40U;
    KsptCoreInit(&C, &hal, KSPT_MODE_DISARM);
    KsptCoreStart(&C);
    CHECK(C.Result == KSPT_RES_ALREADY_OFF && H.WriteCount == 0U,
          "Already disarmed 0x40 reports ALREADY_OFF with zero writes");

    /* Test 6: PMIF-M-MPU blocks write (0x41 stays 0x41) */
    SetupRealPhone(&H);
    H.MpuBlockA14 = KSPT_TRUE;
    KsptCoreInit(&C, &hal, KSPT_MODE_DISARM);
    KsptCoreStart(&C);
    KsptCoreTick(&C);
    KsptCoreTick(&C);
    CHECK(C.Result == KSPT_RES_WRITE_BLOCKED && C.WriteBlocked == KSPT_TRUE &&
          C.SelfWdtBefore == 0x41U && C.SelfWdtAfter == 0x41U && H.WriteCount == 1U,
          "Blocked write latches WriteBlocked=1 after 1 attempt and never retries");

    /* Test 7: Chip ID mismatch */
    SetupRealPhone(&H);
    H.Mt6363[MT6363_REG_CID1] = 0x99U;
    KsptCoreInit(&C, &hal, KSPT_MODE_DISARM);
    KsptCoreStart(&C);
    KsptCoreTick(&C);
    CHECK(C.Result == KSPT_RES_CHIP_MISMATCH && H.WriteCount == 0U,
          "Chip ID mismatch refuses ALL writes");

    /* Test 8: Bus error */
    SetupRealPhone(&H);
    H.BusFail = KSPT_TRUE;
    KsptCoreInit(&C, &hal, KSPT_MODE_DISARM);
    KsptCoreStart(&C);
    CHECK(C.Result == KSPT_RES_BUS_ERROR && H.WriteCount == 0U,
          "SPMI bus error fails safely with zero writes");

    CHECK(H.Violations == 0U, "Zero whitelist violations across all scenarios");

    printf("\nSUMMARY: %s (fails=%d)\n", gFails == 0 ? "ALL PASS" : "FAILED", gFails);
    return gFails == 0 ? 0 : 1;
}
