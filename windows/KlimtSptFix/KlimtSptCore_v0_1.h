// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtSptCore_v0_1.h - Pure-C core for MT6363 Self-Protection-Timer (SELFWDT 0x0A14)
 *                       disarm and live PMIC diagnostic snapshot on Xiaomi 15T Pro (MT6991).
 *
 * Background:
 *   - The phone's own boot code clears bit 0 of MT6363 register 0x0A14 (timer off) early in the boot and the EL3
 *     firmware sets it again just before the OS starts (0x40 -> 0x41). Nothing in Windows services the timer.
 *   - The spontaneous hard reboots seen in Windows were logged by the phone as
 *       [PMIC]POFFSTS[0xD]=0x10 -> [pmic_check_rst] PMIC Self-Protection-Timer
 *     with no watchdog, thermal, power-good, over-current or voltage fault.
 *
 * Hard safety invariants:
 *   1. Read-only mode (Mode 1) performs ZERO hardware writes.
 *   2. Active mode (Mode 2) ONLY writes MT6363 (SID 0x04) reg 0x0A14, ONLY after
 *      confirming real MT6363 Chip ID (0x40 0x63 0x30 0x63), and ONLY clears bit 0
 *      (preserving bits [7:1]).
 *   3. If readback after write still shows bit 0 = 1 (e.g., PMIF-M-MPU blocked),
 *      driver latches WriteBlocked=1 and stops issuing further writes.
 *   4. Never touches thermal, OC, OVLO, UVLO, PG, BUCK/LDO, or TOPRGU registers.
 */
#ifndef KLIMT_SPT_CORE_V0_1_H
#define KLIMT_SPT_CORE_V0_1_H

typedef unsigned char  KSPT_U8;
typedef unsigned short KSPT_U16;
typedef unsigned int   KSPT_U32;
typedef unsigned char  KSPT_BOOL;

#define KSPT_FALSE 0U
#define KSPT_TRUE  1U

/* Operating modes */
#define KSPT_MODE_READONLY          1U  /* Read-only snapshot, zero writes */
#define KSPT_MODE_DISARM            2U  /* Disarm MT6363 0x0A14 bit 0 + monitor */

/* Disarm result codes */
#define KSPT_RES_INIT               0U
#define KSPT_RES_READONLY           1U  /* Mode 1: no write attempted */
#define KSPT_RES_ALREADY_OFF        2U  /* 0x0A14 bit 0 was already 0 */
#define KSPT_RES_DISARMED_OK        3U  /* 0x0A14 bit 0 cleared & readback verified */
#define KSPT_RES_WRITE_BLOCKED      4U  /* Write issued, readback still has bit 0 = 1 (MPU?) */
#define KSPT_RES_CHIP_MISMATCH      5U  /* MT6363 Chip ID != 0x40633063: refused write */
#define KSPT_RES_BUS_ERROR          6U  /* SPMI read/write failed */

/* SPMI Slave IDs on PMIF Master 0 (0x1C01A000, SWINF2) */
#define KSPT_MT6363_SID             0x04U
#define KSPT_MT6363_EXPECTED_ID     0x40633063U

/* MT6363 registers (SID 0x04) */
#define MT6363_REG_CID0             0x0008U
#define MT6363_REG_CID1             0x0009U
#define MT6363_REG_CID2             0x000AU
#define MT6363_REG_CID3             0x000BU
#define MT6363_REG_PONSTS           0x000CU
#define MT6363_REG_POFFSTS_L        0x000DU
#define MT6363_REG_POFFSTS_H        0x000EU
#define MT6363_REG_POFFSTS2         0x000FU
#define MT6363_REG_STS_THR_LOC      0x0010U
#define MT6363_REG_TOPSTATUS        0x001EU
#define MT6363_REG_WDTRSTB          0x0139U
#define MT6363_REG_PMRC_EN0         0x0190U
#define MT6363_REG_PMRC_EN1         0x0191U
#define MT6363_REG_VR_SDN_MODE4     0x0218U
#define MT6363_REG_VR_SDN_MODE5     0x0219U
#define MT6363_REG_PWRHOLD          0x0A08U
#define MT6363_REG_BOOT_PHASE       0x0A0DU
#define MT6363_REG_STRUP_CON11      0x0A0EU
#define MT6363_REG_STRUP_CON12      0x0A0FU
#define MT6363_REG_PSC_CON10        0x0A10U
#define MT6363_REG_LP_CNT           0x0A12U
#define MT6363_REG_PSC_STAT13       0x0A13U
#define MT6363_REG_SELFWDT          0x0A14U /* ONLY writable register (bit 0 only!) */
#define MT6363_REG_STRUP_CON4       0x0A1AU
#define MT6363_REG_VA15_CON0        0x1CB1U /* bit 0 = EN, bit 1 = LP_MODE */
#define MT6363_REG_VA15_CON1        0x1CB2U
#define MT6363_REG_VA15_OP_EN       0x1CB5U
#define MT6363_REG_VA15_VOSEL       0x1F24U

#define MT6363_SELFWDT_EN_MASK      0x01U

typedef struct _KSPT_HAL {
    void     *Ctx;
    KSPT_BOOL (*SpmiRd)(void *Ctx, KSPT_U8 Sid, KSPT_U16 Reg, KSPT_U8 *Val);
    KSPT_BOOL (*SpmiWr)(void *Ctx, KSPT_U8 Sid, KSPT_U16 Reg, KSPT_U8 Val);
} KSPT_HAL;

typedef struct _KSPT_CORE {
    KSPT_HAL  Hal;
    KSPT_U32  Mode;
    KSPT_U32  Ticks;
    KSPT_U32  Result;
    KSPT_U32  ChipId;
    KSPT_BOOL ChipIdOk;
    KSPT_BOOL WriteBlocked;
    KSPT_U32  WriteAttempts;
    KSPT_U32  DisarmCount;
    KSPT_U32  RearmSeen;
    KSPT_U32  BusErrors;

    /* Primary SELFWDT tracking */
    KSPT_U8   SelfWdtBefore;
    KSPT_U8   SelfWdtAfter;
    KSPT_U8   SelfWdtNow;
    KSPT_U8   Reserved0;

    /* MT6363 diagnostic snapshot (read-only) */
    KSPT_U8   PonSts;
    KSPT_U16  PoffSts;
    KSPT_U8   PoffSts2;
    KSPT_U8   StsThrLoc;
    KSPT_U8   TopStatus;
    KSPT_U8   WdtRstb;
    KSPT_U8   PmrcEn0;
    KSPT_U8   PmrcEn1;
    KSPT_U16  VrSdnMode45;
    KSPT_U8   PwrHold;
    KSPT_U8   BootPhase;
    KSPT_U8   StrupCon11;
    KSPT_U8   StrupCon12;
    KSPT_U8   PscCon10;
    KSPT_U8   LpCnt;
    KSPT_U8   PscStat13;
    KSPT_U8   StrupCon4;
    KSPT_U8   Va15Con0;
    KSPT_U8   Va15Con1;
    KSPT_U8   Va15OpEn;
    KSPT_U8   Va15Vosel;
} KSPT_CORE;

void KsptCoreInit(KSPT_CORE *C, const KSPT_HAL *Hal, KSPT_U32 Mode);
void KsptCoreStart(KSPT_CORE *C);
void KsptCoreTick(KSPT_CORE *C);

#endif /* KLIMT_SPT_CORE_V0_1_H */
