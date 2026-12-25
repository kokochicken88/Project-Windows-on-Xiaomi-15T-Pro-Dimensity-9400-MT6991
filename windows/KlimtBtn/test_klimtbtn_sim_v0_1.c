// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * test_klimtbtn_sim_v0_1.c - Host-side verification & fault-injection suite
 * for KlimtBtnCore_v0_1 (Physical Buttons + MT6379 Dual-LED Rear Torch).
 */
#define KBTN_HOST_TEST 1
#include "KlimtBtnCore_v0_1.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct _SIM_BTN_HW {
    KBTN_U64  NowMs;
    KBTN_U32  Mode;

    /* Physical button states (TRUE = pressed) */
    KBTN_BOOL PhysVolUp;
    KBTN_BOOL PhysVolDn;
    KBTN_BOOL PhysPwr;

    /* Simulated MT6363 (SID 4) & MT6379 (SID 0xE) register banks */
    KBTN_U8   Mt6363[0x100];
    KBTN_U8   Mt6379[0x300];
    KBTN_U32  SpmiFailCount;

    /* Observed outputs & invariant counters */
    KBTN_U32  SpmiWrites;
    KBTN_U32  HidConsPressUp;
    KBTN_U32  HidConsPressDn;
    KBTN_U32  HidConsRelease;
    KBTN_U32  HidSysSleep;
    KBTN_U32  HidSysWake;
    KBTN_U32  HidSysRelease;
    KBTN_U32  HidKbdWinL;
    KBTN_U32  HidKbdRelease;
    KBTN_U8   LastConsFlags;
    KBTN_U8   LastSysFlags;
    KBTN_U32  InvariantViolations;
    char      LastViolation[256];
} SIM_BTN_HW;

static void SimFailInv(SIM_BTN_HW *H, const char *Msg)
{
    H->InvariantViolations++;
    snprintf(H->LastViolation, sizeof(H->LastViolation), "%s", Msg);
    printf("  [INVARIANT VIOLATION] %s\n", Msg);
}

static KBTN_BOOL SimReadVolUpGpio(void *Ctx, KBTN_BOOL *PressedOut, KBTN_U32 *RawDinOut)
{
    SIM_BTN_HW *H = (SIM_BTN_HW *)Ctx;
    /* GPIO60 active-LOW: bit 28 = 0 when pressed, 1 when idle */
    KBTN_U32 din = H->PhysVolUp ? 0x00000000U : (1U << 28);
    *RawDinOut  = din;
    *PressedOut = (KBTN_BOOL)(((din >> 28) & 1U) == 0U);
    return KBTN_TRUE;
}

static KBTN_BOOL SimSpmiRd(void *Ctx, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 *Val)
{
    SIM_BTN_HW *H = (SIM_BTN_HW *)Ctx;
    if (H->SpmiFailCount > 0U) {
        H->SpmiFailCount--;
        return KBTN_FALSE;
    }
    if (Sid == KBTN_MT6363_SID && Reg < sizeof(H->Mt6363)) {
        if (Reg == MT6363_REG_TOPSTATUS) {
            KBTN_U8 v = 0xFFU;
            if (H->PhysPwr)   { v &= (KBTN_U8)((~MT6363_TOPSTAT_PWRKEY_MASK) & 0xFFU); }
            if (H->PhysVolDn) { v &= (KBTN_U8)((~MT6363_TOPSTAT_HOMEKEY_MASK) & 0xFFU); }
            H->Mt6363[Reg] = v;
        }
        *Val = H->Mt6363[Reg];
        return KBTN_TRUE;
    }
    if (Sid == KBTN_MT6379_SID && Reg < sizeof(H->Mt6379)) {
        *Val = H->Mt6379[Reg];
        return KBTN_TRUE;
    }
    return KBTN_FALSE;
}

static KBTN_BOOL SimSpmiWr(void *Ctx, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 Val)
{
    SIM_BTN_HW *H = (SIM_BTN_HW *)Ctx;
    H->SpmiWrites++;

    /* INV-1: Zero writes in Mode 0/1 */
    if (H->Mode < KBTN_MODE_ACTIVE) {
        SimFailInv(H, "INV-1: SPMI write in Mode 0/1!");
        return KBTN_FALSE;
    }
    /* INV-2: Strict register whitelist (NEVER write MT6363 or MT6379 charger/TCPC!) */
    if (Sid != KBTN_MT6379_SID ||
        (Reg != MT6379_REG_FLED1_TORCH_CUR &&
         Reg != MT6379_REG_FLED2_TORCH_CUR &&
         Reg != MT6379_REG_FLED_EN)) {
        SimFailInv(H, "INV-2: SPMI write outside MT6379 torch whitelist!");
        return KBTN_FALSE;
    }
    /* INV-3: NEVER assert strobe bit 3 (0x08) */
    if (Reg == MT6379_REG_FLED_EN && (Val & 0x08U) != 0U) {
        SimFailInv(H, "INV-3: MT6379 STROBE_EN bit was set!");
        return KBTN_FALSE;
    }
    /* INV-4: Current sel never exceeds 150 mA/ch (sel <= 25 -> 150 mA/ch -> 300 mA total) */
    if ((Reg == MT6379_REG_FLED1_TORCH_CUR || Reg == MT6379_REG_FLED2_TORCH_CUR) && Val > 25U) {
        SimFailInv(H, "INV-4: MT6379 single-channel torch current exceeded 150 mA!");
        return KBTN_FALSE;
    }
    if (H->SpmiFailCount > 0U) {
        H->SpmiFailCount--;
        return KBTN_FALSE;
    }
    H->Mt6379[Reg] = Val;
    return KBTN_TRUE;
}

static KBTN_BOOL SimHidConsumer(void *Ctx, KBTN_U8 Flags)
{
    SIM_BTN_HW *H = (SIM_BTN_HW *)Ctx;
    if (H->Mode < KBTN_MODE_ACTIVE) {
        SimFailInv(H, "INV-1: HID Consumer report in Mode 0/1!");
        return KBTN_FALSE;
    }
    H->LastConsFlags = Flags;
    if ((Flags & KBTN_HID_CONS_VOL_UP) != 0U) { H->HidConsPressUp++; }
    if ((Flags & KBTN_HID_CONS_VOL_DN) != 0U) { H->HidConsPressDn++; }
    if (Flags == 0U) { H->HidConsRelease++; }
    return KBTN_TRUE;
}

static KBTN_BOOL SimHidSysCtrl(void *Ctx, KBTN_U8 Flags)
{
    SIM_BTN_HW *H = (SIM_BTN_HW *)Ctx;
    if (H->Mode < KBTN_MODE_ACTIVE) {
        SimFailInv(H, "INV-1: HID SysCtrl report in Mode 0/1!");
        return KBTN_FALSE;
    }
    H->LastSysFlags = Flags;
    if ((Flags & KBTN_HID_SYS_SLEEP) != 0U) { H->HidSysSleep++; }
    if ((Flags & KBTN_HID_SYS_WAKE)  != 0U) { H->HidSysWake++; }
    if (Flags == 0U) { H->HidSysRelease++; }
    return KBTN_TRUE;
}

static KBTN_BOOL SimHidKbd(void *Ctx, KBTN_U8 Mods, KBTN_U8 Key0)
{
    SIM_BTN_HW *H = (SIM_BTN_HW *)Ctx;
    if (H->Mode < KBTN_MODE_ACTIVE) {
        SimFailInv(H, "INV-1: HID Keyboard report in Mode 0/1!");
        return KBTN_FALSE;
    }
    if (Mods == KBTN_HID_MOD_LGUI && Key0 == KBTN_HID_KEY_L) { H->HidKbdWinL++; }
    if (Mods == 0U && Key0 == 0U) { H->HidKbdRelease++; }
    return KBTN_TRUE;
}

static KBTN_U64 SimGetMs(void *Ctx)
{
    return ((SIM_BTN_HW *)Ctx)->NowMs;
}

static void SimInit(SIM_BTN_HW *H, KBTN_CORE *C, KBTN_U32 Mode)
{
    KBTN_OPS ops;
    KBTN_CFG cfg;
    memset(H, 0, sizeof(*H));
    H->NowMs = 1000ULL;
    H->Mode  = Mode;
    /* Real phone MT6363 ID 0x40 0x63 0x30 0x63 & MT6379 ID 0x74 */
    H->Mt6363[MT6363_REG_CID0] = 0x40U;
    H->Mt6363[MT6363_REG_CID1] = 0x63U;
    H->Mt6363[MT6363_REG_CID2] = 0x30U;
    H->Mt6363[MT6363_REG_CID3] = 0x63U;
    H->Mt6363[MT6363_REG_TOPSTATUS] = 0xFFU;
    H->Mt6379[MT6379_REG_DEV_INFO] = 0x74U;
    H->Mt6379[MT6379_REG_FLED_EN]  = 0x00U;

    memset(&ops, 0, sizeof(ops));
    ops.Ctx             = H;
    ops.ReadVolUpGpio   = SimReadVolUpGpio;
    ops.SpmiRd          = SimSpmiRd;
    ops.SpmiWr          = SimSpmiWr;
    ops.HidSendConsumer = SimHidConsumer;
    ops.HidSendSysCtrl  = SimHidSysCtrl;
    ops.HidSendKeyboard = SimHidKbd;
    ops.GetMs           = SimGetMs;

    KbtnDefaultCfg(&cfg);
    cfg.Mode = Mode;
    KbtnCoreInit(C, &ops, &cfg);
    KbtnCoreProbeIds(C);
}

static void SimStepMs(SIM_BTN_HW *H, KBTN_CORE *C, KBTN_U32 Ms)
{
    KBTN_U32 ticks = Ms / KBTN_POLL_MS;
    KBTN_U32 i;
    for (i = 0U; i < ticks; i++) {
        KbtnCoreTick(C);
        H->NowMs += KBTN_POLL_MS;
    }
}

static int g_Run = 0, g_Fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("  [FAIL] %s (line %d)\n", (msg), __LINE__); return 0; } \
} while (0)
#define RUN(fn) do { \
    g_Run++; \
    if (fn()) { printf("[PASS] %02d %s\n", g_Run, #fn); } \
    else      { printf("[FAIL] %02d %s\n", g_Run, #fn); g_Fail++; } \
} while (0)

static int Test01_TorchCurrentMathAndClamp(void)
{
    KBTN_U8 s1, s2; KBTN_BOOL dual; KBTN_U32 act;

    KbtnCalcTorchSels(150U, &s1, &s2, &dual, &act);
    CHECK(dual && s1 == 10U && s2 == 10U && act == 150U, "150mA -> dual 75+75 (sel 10/10)");

    KbtnCalcTorchSels(25U, &s1, &s2, &dual, &act);
    CHECK(!dual && s1 == 0U && act == 25U, "25mA -> single LED1 sel 0");

    KbtnCalcTorchSels(45U, &s1, &s2, &dual, &act);
    CHECK(!dual && s1 == 4U && act == 45U, "45mA -> single LED1 sel 4");

    KbtnCalcTorchSels(50U, &s1, &s2, &dual, &act);
    CHECK(dual && s1 == 0U && s2 == 0U && act == 50U, "50mA -> dual 25+25 (sel 0/0)");

    KbtnCalcTorchSels(999U, &s1, &s2, &dual, &act);
    CHECK(dual && s1 == 25U && s2 == 25U && act == 300U, "999mA hard-clamped to 300mA (150+150)");

    KbtnCalcTorchSels(5U, &s1, &s2, &dual, &act);
    CHECK(!dual && s1 == 0U && act == 25U, "5mA clamped up to 25mA min");
    return 1;
}

static int Test02_Mode1StrictZeroWriteProbe(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_PROBE_RO);
    CHECK(C.Mt6363Id == 0x40633063U && C.Mt6379Id == 0x74U, "Probed real MT6363 + MT6379 chip IDs");

    H.PhysVolUp = KBTN_TRUE; SimStepMs(&H, &C, 60U); H.PhysVolUp = KBTN_FALSE; SimStepMs(&H, &C, 60U);
    H.PhysVolDn = KBTN_TRUE; SimStepMs(&H, &C, 60U); H.PhysVolDn = KBTN_FALSE; SimStepMs(&H, &C, 60U);
    H.PhysPwr   = KBTN_TRUE; SimStepMs(&H, &C, 60U); H.PhysPwr   = KBTN_FALSE; SimStepMs(&H, &C, 60U);
    CHECK(!KbtnCoreSetTorch(&C, KBTN_TRUE, 150U), "Torch write blocked in Mode 1");
    CHECK(H.SpmiWrites == 0U && H.InvariantViolations == 0U, "Zero SPMI writes and zero HID reports in Mode 1");
    CHECK(C.VolUpEvents == 1U && C.VolDnEvents == 1U && C.SleepEvents == 1U, "Diagnostic counters observed all 3 buttons");
    return 1;
}

static int Test03_DebounceRejects10msGlitches(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_ACTIVE);
    SimStepMs(&H, &C, 50U);

    /* Single 10 ms spike on every button -> MUST be ignored! */
    H.PhysVolUp = KBTN_TRUE; H.PhysVolDn = KBTN_TRUE; H.PhysPwr = KBTN_TRUE;
    SimStepMs(&H, &C, 10U);
    H.PhysVolUp = KBTN_FALSE; H.PhysVolDn = KBTN_FALSE; H.PhysPwr = KBTN_FALSE;
    SimStepMs(&H, &C, 500U);

    CHECK(H.HidConsPressUp == 0U && H.HidConsPressDn == 0U, "Volume glitches ignored");
    CHECK(H.HidSysSleep == 0U && !C.TorchOn, "Power glitch ignored");
    CHECK(H.InvariantViolations == 0U, "Zero invariant violations");
    return 1;
}

static int Test04_VolumeUpAndDownTapAndHoldRepeat(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_ACTIVE);
    SimStepMs(&H, &C, 50U);

    /* Single short tap Vol+ (100 ms) */
    H.PhysVolUp = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysVolUp = KBTN_FALSE; SimStepMs(&H, &C, 80U);
    CHECK(H.HidConsPressUp == 1U && H.LastConsFlags == 0U, "Single Vol+ tap emitted once and auto-released");

    /* Single short tap Vol- (100 ms) */
    H.PhysVolDn = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysVolDn = KBTN_FALSE; SimStepMs(&H, &C, 80U);
    CHECK(H.HidConsPressDn == 1U && H.LastConsFlags == 0U, "Single Vol- tap emitted once and auto-released");

    /* Hold Vol+ for 900 ms -> initial press + ~4 auto-repeats (400ms delay + 120ms cadence) */
    H.PhysVolUp = KBTN_TRUE;  SimStepMs(&H, &C, 900U);
    H.PhysVolUp = KBTN_FALSE; SimStepMs(&H, &C, 60U);
    CHECK(H.HidConsPressUp >= 5U && H.HidConsPressUp <= 7U, "Hold Vol+ auto-repeated smoothly");
    CHECK(H.LastConsFlags == 0U, "Released cleanly after hold");
    CHECK(H.InvariantViolations == 0U, "Zero invariant violations");
    return 1;
}

static int Test05_PowerSingleShortPressTriggersSleepAndWake(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_ACTIVE);
    SimStepMs(&H, &C, 50U);

    /* Display ON -> 1x short press (120 ms) -> wait past 380 ms double-click window -> Sleep! */
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 120U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 200U);
    CHECK(H.HidSysSleep == 0U, "Does not sleep before double-click window closes");
    SimStepMs(&H, &C, 260U);
    CHECK(H.HidSysSleep == 1U && H.LastSysFlags == 0U, "Triggered HID System Sleep (0x82) and auto-released");
    CHECK(!C.TorchOn && H.SpmiWrites == 0U, "Single press never touched torch");

    /* Now Windows notifies display OFF -> next 1x short press wakes via HID System Wake (0x83)! */
    KbtnCoreSetDisplayState(&C, 0U);
    SimStepMs(&H, &C, 300U); /* clear cooldown */
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 450U);
    CHECK(H.HidSysWake == 1U && H.HidSysSleep == 1U && H.LastSysFlags == 0U, "Woke display instead of re-sleeping!");
    CHECK(H.InvariantViolations == 0U, "Zero invariant violations");
    return 1;
}

static int Test06_PowerDoubleShortPressTogglesTorchWithoutSleep(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_ACTIVE);
    SimStepMs(&H, &C, 50U);

    /* Double short press: 100 ms down, 120 ms gap, 100 ms down -> Torch ON! */
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 120U);
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 400U);

    CHECK(C.TorchOn && C.TorchActualMa == 150U, "Double press turned Torch ON at 150 mA");
    CHECK(H.Mt6379[MT6379_REG_FLED1_TORCH_CUR] == 10U && H.Mt6379[MT6379_REG_FLED2_TORCH_CUR] == 10U,
          "Programmed dual LED1/LED2 75mA+75mA");
    CHECK((H.Mt6379[MT6379_REG_FLED_EN] & MT6379_FLED_EN_DUAL_MASK) == MT6379_FLED_EN_DUAL_MASK,
          "Enabled MT6379 0x20E = 0x16");
    CHECK(H.HidSysSleep == 0U && H.HidSysWake == 0U, "Double press NEVER triggered Sleep!");

    /* Second double short press -> Torch OFF! */
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 150U);
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 400U);

    CHECK(!C.TorchOn && (H.Mt6379[MT6379_REG_FLED_EN] & MT6379_FLED_EN_DUAL_MASK) == 0U,
          "Second double press turned Torch OFF cleanly");
    CHECK(H.HidSysSleep == 0U && H.InvariantViolations == 0U, "Zero false sleeps and zero violations");
    return 1;
}

static int Test07_PowerLongPressIgnored(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_ACTIVE);
    SimStepMs(&H, &C, 50U);

    /* Hold power 900 ms (> 550 ms) -> ignored */
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 900U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 500U);
    CHECK(H.HidSysSleep == 0U && !C.TorchOn && C.LongPressIgnored == 1U, "Long 1st press ignored");

    /* Short 1st press + Long 2nd press -> neither Sleep nor Torch */
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 120U);
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 800U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 500U);
    CHECK(H.HidSysSleep == 0U && !C.TorchOn && C.LongPressIgnored == 2U, "Long 2nd press ignored");
    CHECK(H.InvariantViolations == 0U, "Zero invariant violations");
    return 1;
}

static int Test08_TorchAutoOffTimeoutAndHardwareFaultProtection(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_ACTIVE);
    C.Cfg.TorchMaxSec = 30U; /* 30 s safety limit */

    CHECK(KbtnCoreHandleTorchCmd(&C, KBTN_TORCH_CMD_ON, 200U), "Manual torch ON at 200 mA");
    CHECK(C.TorchOn && C.TorchActualMa == 200U, "Torch ON at 200 mA");

    /* Advance 31 seconds -> hard safety auto-off! */
    H.NowMs += 31000ULL;
    SimStepMs(&H, &C, 20U);
    CHECK(!C.TorchOn && C.TorchTimeouts == 1U, "Torch auto-off triggered at safety timeout");
    CHECK((H.Mt6379[MT6379_REG_FLED_EN] & MT6379_FLED_EN_DUAL_MASK) == 0U, "Hardware FLED_EN cleared");

    /* Turn back ON -> inject MT6379 thermal/LVF fault (0x080 bit 5) -> auto-shutoff! */
    CHECK(KbtnCoreHandleTorchCmd(&C, KBTN_TORCH_CMD_ON, 150U), "Torch ON again");
    H.Mt6379[MT6379_REG_FLED_FLT0] = 0x20U;
    H.NowMs += 1100ULL;
    SimStepMs(&H, &C, 20U);
    CHECK(!C.TorchOn && C.TorchFaults == 1U, "Hardware fault shut off torch immediately");
    CHECK((H.Mt6379[MT6379_REG_FLED_EN] & MT6379_FLED_EN_DUAL_MASK) == 0U, "Hardware FLED_EN cleared on fault");
    CHECK(H.InvariantViolations == 0U, "Zero invariant violations");
    return 1;
}

static int Test09_ShutdownTurnsOffTorchAndReleasesHid(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_ACTIVE);
    CHECK(KbtnCoreSetTorch(&C, KBTN_TRUE, 40U), "Single-LED 40mA torch ON");
    CHECK((H.Mt6379[MT6379_REG_FLED_EN] & MT6379_FLED_EN_CH1_MASK) == MT6379_FLED_EN_CH1_MASK, "CH1 ON");
    CHECK((H.Mt6379[MT6379_REG_FLED_EN] & MT6379_FLED_EN_CH2) == 0U, "CH2 OFF for <50mA");

    /* Trigger Vol+ pulse then shutdown immediately before pulse auto-release */
    H.PhysVolUp = KBTN_TRUE;
    SimStepMs(&H, &C, 20U);
    KbtnCoreShutdown(&C);
    CHECK(!C.TorchOn && (H.Mt6379[MT6379_REG_FLED_EN] & MT6379_FLED_EN_DUAL_MASK) == 0U, "Torch forced OFF on shutdown");
    CHECK(H.LastConsFlags == 0U && H.LastSysFlags == 0U, "All HID buttons released on shutdown");
    CHECK(H.InvariantViolations == 0U, "Zero invariant violations");
    return 1;
}

static int Test10_SleepModeLockAndTransientSpmiErrorNoPhantomPress(void)
{
    SIM_BTN_HW H; KBTN_CORE C;
    SimInit(&H, &C, KBTN_MODE_ACTIVE);
    C.Cfg.SleepMode = KBTN_SLEEP_LOCK;
    SimStepMs(&H, &C, 40U);

    /* Inject 5 consecutive SPMI read failures -> MUST NOT cause phantom Power/Vol- presses! */
    H.SpmiFailCount = 5U;
    SimStepMs(&H, &C, 100U);
    CHECK(H.HidConsPressDn == 0U && H.HidSysSleep == 0U && H.HidKbdWinL == 0U && !C.TorchOn,
          "SPMI read glitches never cause phantom presses");

    /* Single short press with SleepMode=LOCK emits Win+L and releases cleanly */
    H.PhysPwr = KBTN_TRUE;  SimStepMs(&H, &C, 100U);
    H.PhysPwr = KBTN_FALSE; SimStepMs(&H, &C, 450U);
    CHECK(H.HidKbdWinL == 1U && H.HidKbdRelease >= 1U && H.HidSysSleep == 0U, "SleepMode=LOCK emitted Win+L cleanly");
    CHECK(H.InvariantViolations == 0U, "Zero invariant violations");
    return 1;
}

int main(void)
{
    printf("=== KlimtBtnCore v0.1 Button Gesture & MT6379 Torch Verification Suite ===\n");
    RUN(Test01_TorchCurrentMathAndClamp);
    RUN(Test02_Mode1StrictZeroWriteProbe);
    RUN(Test03_DebounceRejects10msGlitches);
    RUN(Test04_VolumeUpAndDownTapAndHoldRepeat);
    RUN(Test05_PowerSingleShortPressTriggersSleepAndWake);
    RUN(Test06_PowerDoubleShortPressTogglesTorchWithoutSleep);
    RUN(Test07_PowerLongPressIgnored);
    RUN(Test08_TorchAutoOffTimeoutAndHardwareFaultProtection);
    RUN(Test09_ShutdownTurnsOffTorchAndReleasesHid);
    RUN(Test10_SleepModeLockAndTransientSpmiErrorNoPhantomPress);
    printf("==========================================================================\n");
    printf("TOTAL: %d run, %d passed, %d failed\n", g_Run, g_Run - g_Fail, g_Fail);
    return (g_Fail == 0) ? 0 : 1;
}
