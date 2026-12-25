// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtBtnCore_v0_1.c - Physical button debounce, gesture state
 * machine (Vol+/Vol- repeat, Power 1x=Sleep/Wake, 2x=Torch, Long=Ignore),
 * and MT6379 dual-LED torch safety engine for Xiaomi 15T Pro "klimt".
 */
#include "KlimtBtnCore_v0_1.h"

#ifdef KBTN_HOST_TEST
#define KBTN_ZERO(ptr, sz)  memset((ptr), 0, (sz))
#else
#define KBTN_ZERO(ptr, sz)  RtlZeroMemory((ptr), (sz))
#endif

static void KbtnEv(KBTN_CORE *C, KBTN_U32 Code, KBTN_U32 Data)
{
    C->Ev[C->EvCount % KBTN_EV_N] = ((Code & 0xFFU) << 24) | (Data & 0x00FFFFFFU);
    C->EvCount++;
}

static KBTN_BOOL KbtnSpmiRd(KBTN_CORE *C, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 *Val)
{
    if (C->Ops.SpmiRd == NULL || !C->Ops.SpmiRd(C->Ops.Ctx, Sid, Reg, Val)) {
        C->SpmiErr++;
        return KBTN_FALSE;
    }
    return KBTN_TRUE;
}

static KBTN_BOOL KbtnSpmiWr(KBTN_CORE *C, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 Val)
{
    /* Hard Mode 1 zero-write guard & hard SID/register whitelist!
     * KlimtBtn is ONLY permitted to write MT6379 FLED torch registers 0x204, 0x207, 0x20E. */
    if (C->Cfg.Mode < KBTN_MODE_ACTIVE) {
        return KBTN_FALSE;
    }
    if (Sid != KBTN_MT6379_SID) {
        return KBTN_FALSE;
    }
    if (Reg != MT6379_REG_FLED1_TORCH_CUR &&
        Reg != MT6379_REG_FLED2_TORCH_CUR &&
        Reg != MT6379_REG_FLED_EN) {
        return KBTN_FALSE;
    }
    /* Hard safety invariant: NEVER set strobe bit 3 (0x08) in FLED_EN! */
    if (Reg == MT6379_REG_FLED_EN && (Val & 0x08U) != 0U) {
        return KBTN_FALSE;
    }
    if (C->Ops.SpmiWr == NULL || !C->Ops.SpmiWr(C->Ops.Ctx, Sid, Reg, Val)) {
        C->SpmiErr++;
        return KBTN_FALSE;
    }
    return KBTN_TRUE;
}

static KBTN_BOOL KbtnSpmiRmw(KBTN_CORE *C, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 Mask, KBTN_U8 Val)
{
    KBTN_U8 cur = 0;
    if (C->Cfg.Mode < KBTN_MODE_ACTIVE) {
        return KBTN_FALSE;
    }
    if (!KbtnSpmiRd(C, Sid, Reg, &cur)) {
        return KBTN_FALSE;
    }
    return KbtnSpmiWr(C, Sid, Reg, (KBTN_U8)((cur & (KBTN_U8)(~Mask)) | (Val & Mask)));
}

void KbtnDefaultCfg(KBTN_CFG *Cfg)
{
    KBTN_ZERO(Cfg, sizeof(*Cfg));
    Cfg->Mode         = KBTN_MODE_ACTIVE;
    Cfg->SleepMode    = KBTN_SLEEP_HID;
    Cfg->TorchMa      = KBTN_TORCH_DEFAULT_MA;
    Cfg->TorchMaxSec  = KBTN_TORCH_DEFAULT_SEC;
    Cfg->DblClickMs   = KBTN_PWR_DBL_WIN_MS;
    Cfg->ShortMaxMs   = KBTN_PWR_SHORT_MAX_MS;
    Cfg->PwrBitMask   = MT6363_TOPSTAT_PWRKEY_MASK;
    Cfg->VolDnBitMask = MT6363_TOPSTAT_HOMEKEY_MASK;
}

void KbtnClampCfg(KBTN_CFG *Cfg)
{
    if (Cfg->Mode > KBTN_MODE_ACTIVE) {
        Cfg->Mode = KBTN_MODE_ACTIVE;
    }
    if (Cfg->SleepMode != KBTN_SLEEP_HID && Cfg->SleepMode != KBTN_SLEEP_LOCK) {
        Cfg->SleepMode = KBTN_SLEEP_HID;
    }
    if (Cfg->TorchMa < KBTN_TORCH_MIN_MA) {
        Cfg->TorchMa = KBTN_TORCH_MIN_MA;
    }
    if (Cfg->TorchMa > KBTN_TORCH_MAX_MA) {
        Cfg->TorchMa = KBTN_TORCH_MAX_MA;
    }
    if (Cfg->TorchMaxSec < KBTN_TORCH_MIN_SEC) {
        Cfg->TorchMaxSec = KBTN_TORCH_MIN_SEC;
    }
    if (Cfg->TorchMaxSec > KBTN_TORCH_MAX_SEC) {
        Cfg->TorchMaxSec = KBTN_TORCH_MAX_SEC;
    }
    if (Cfg->DblClickMs < 200U) { Cfg->DblClickMs = 200U; }
    if (Cfg->DblClickMs > 700U) { Cfg->DblClickMs = 700U; }
    if (Cfg->ShortMaxMs < 300U) { Cfg->ShortMaxMs = 300U; }
    if (Cfg->ShortMaxMs > 1000U) { Cfg->ShortMaxMs = 1000U; }
    if (Cfg->PwrBitMask == 0U) { Cfg->PwrBitMask = MT6363_TOPSTAT_PWRKEY_MASK; }
    if (Cfg->VolDnBitMask == 0U) { Cfg->VolDnBitMask = MT6363_TOPSTAT_HOMEKEY_MASK; }
}

/* Exact MT6379 torch current calculation (same as the phone's dual-leds-mt6379pmic driver):
 *   - 25..45 mA  : single LED1 (0x204), sel = (mA - 25) / 5
 *   - 50..300 mA : dual LED1 (0x204) + LED2 (0x207), split evenly on 5 mA steps
 */
void KbtnCalcTorchSels(KBTN_U32 ReqMa, KBTN_U8 *Ch1SelOut, KBTN_U8 *Ch2SelOut,
                       KBTN_BOOL *DualOut, KBTN_U32 *ActualMaOut)
{
    KBTN_U32 totalMa = ReqMa;
    if (totalMa < KBTN_TORCH_MIN_MA) { totalMa = KBTN_TORCH_MIN_MA; }
    if (totalMa > KBTN_TORCH_MAX_MA) { totalMa = KBTN_TORCH_MAX_MA; }
    totalMa = (totalMa / 5U) * 5U;
    if (totalMa < KBTN_TORCH_MIN_MA) { totalMa = KBTN_TORCH_MIN_MA; }

    if (totalMa >= 50U) {
        KBTN_U32 ch1Ma = ((totalMa / 2U) / 5U) * 5U;
        KBTN_U32 ch2Ma;
        if (ch1Ma < 25U) { ch1Ma = 25U; }
        ch2Ma = totalMa - ch1Ma;
        if (ch2Ma < 25U) { ch2Ma = 25U; }
        *Ch1SelOut   = (KBTN_U8)((ch1Ma - 25U) / 5U);
        *Ch2SelOut   = (KBTN_U8)((ch2Ma - 25U) / 5U);
        *DualOut     = KBTN_TRUE;
        *ActualMaOut = ch1Ma + ch2Ma;
    } else {
        *Ch1SelOut   = (KBTN_U8)((totalMa - 25U) / 5U);
        *Ch2SelOut   = 0U;
        *DualOut     = KBTN_FALSE;
        *ActualMaOut = totalMa;
    }
}

/* ---------------------------------------------------------------- HID pulse helpers */
static void KbtnSendCons(KBTN_CORE *C, KBTN_U8 Flags)
{
    if (C->Cfg.Mode < KBTN_MODE_ACTIVE || C->Ops.HidSendConsumer == NULL) {
        return;
    }
    if (C->Ops.HidSendConsumer(C->Ops.Ctx, Flags)) {
        C->HidSent++;
    } else {
        C->HidErr++;
    }
}

static void KbtnSendSys(KBTN_CORE *C, KBTN_U8 Flags)
{
    if (C->Cfg.Mode < KBTN_MODE_ACTIVE || C->Ops.HidSendSysCtrl == NULL) {
        return;
    }
    if (C->Ops.HidSendSysCtrl(C->Ops.Ctx, Flags)) {
        C->HidSent++;
    } else {
        C->HidErr++;
    }
}

static void KbtnSendKbd(KBTN_CORE *C, KBTN_U8 Mods, KBTN_U8 Key0)
{
    if (C->Cfg.Mode < KBTN_MODE_ACTIVE || C->Ops.HidSendKeyboard == NULL) {
        return;
    }
    if (C->Ops.HidSendKeyboard(C->Ops.Ctx, Mods, Key0)) {
        C->HidSent++;
    } else {
        C->HidErr++;
    }
}

static void KbtnPulseConsumer(KBTN_CORE *C, KBTN_U8 Bit, KBTN_U64 NowMs)
{
    C->ConsFlags |= Bit;
    C->ConsRelAtMs = NowMs + KBTN_HID_PULSE_MS;
    KbtnSendCons(C, C->ConsFlags);
}

static void KbtnPulseSysCtrl(KBTN_CORE *C, KBTN_U8 Bit, KBTN_U64 NowMs)
{
    C->SysFlags |= Bit;
    C->SysRelAtMs = NowMs + KBTN_HID_PULSE_MS;
    KbtnSendSys(C, C->SysFlags);
}

static void KbtnPulseWinL(KBTN_CORE *C, KBTN_U64 NowMs)
{
    C->KbdDown = KBTN_TRUE;
    C->KbdRelAtMs = NowMs + 30U;
    KbtnSendKbd(C, KBTN_HID_MOD_LGUI, KBTN_HID_KEY_L);
}

static void KbtnServiceHidAutoRelease(KBTN_CORE *C, KBTN_U64 NowMs)
{
    if (C->ConsFlags != 0U && NowMs >= C->ConsRelAtMs) {
        C->ConsFlags = 0U;
        KbtnSendCons(C, 0U);
    }
    if (C->SysFlags != 0U && NowMs >= C->SysRelAtMs) {
        C->SysFlags = 0U;
        KbtnSendSys(C, 0U);
    }
    if (C->KbdDown && NowMs >= C->KbdRelAtMs) {
        C->KbdDown = KBTN_FALSE;
        KbtnSendKbd(C, 0U, 0U);
    }
}

/* ---------------------------------------------------------------- MT6379 Rear Torch control */
static void KbtnTorchForceOffHardware(KBTN_CORE *C)
{
    KBTN_U32 tries;
    KBTN_U8  rb = 0;
    for (tries = 0U; tries < 3U; tries++) {
        (void)KbtnSpmiRmw(C, KBTN_MT6379_SID, MT6379_REG_FLED_EN, MT6379_FLED_EN_DUAL_MASK, 0x00U);
        if (KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_EN, &rb)) {
            C->LastFledEn = rb;
            if ((rb & MT6379_FLED_EN_DUAL_MASK) == 0U) {
                break;
            }
        }
    }
    C->TorchOn       = KBTN_FALSE;
    C->TorchActualMa = 0U;
}

KBTN_BOOL KbtnCoreSetTorch(KBTN_CORE *C, KBTN_BOOL Enable, KBTN_U32 TargetMa)
{
    KBTN_U8   sel1 = 0, sel2 = 0, rb = 0;
    KBTN_BOOL dual = KBTN_FALSE;
    KBTN_U32  actualMa = 0;
    KBTN_U64  now = C->Ops.GetMs(C->Ops.Ctx);

    if (C->Cfg.Mode < KBTN_MODE_ACTIVE) {
        return KBTN_FALSE;
    }

    if (!Enable) {
        KbtnTorchForceOffHardware(C);
        KbtnEv(C, KBTN_EV_TORCH_OFF, 0U);
        return KBTN_TRUE;
    }

    if (TargetMa == 0U) {
        TargetMa = C->Cfg.TorchMa;
    }
    KbtnCalcTorchSels(TargetMa, &sel1, &sel2, &dual, &actualMa);

    /* Never touch strobe bit; program current registers BEFORE enabling FLED_EN! */
    if (dual) {
        if (!KbtnSpmiWr(C, KBTN_MT6379_SID, MT6379_REG_FLED1_TORCH_CUR, sel1) ||
            !KbtnSpmiWr(C, KBTN_MT6379_SID, MT6379_REG_FLED2_TORCH_CUR, sel2) ||
            !KbtnSpmiRmw(C, KBTN_MT6379_SID, MT6379_REG_FLED_EN,
                         MT6379_FLED_EN_DUAL_MASK, MT6379_FLED_EN_DUAL_MASK)) {
            KbtnTorchForceOffHardware(C);
            return KBTN_FALSE;
        }
    } else {
        if (!KbtnSpmiRmw(C, KBTN_MT6379_SID, MT6379_REG_FLED_EN, MT6379_FLED_EN_CH2_MASK, 0x00U) ||
            !KbtnSpmiWr(C, KBTN_MT6379_SID, MT6379_REG_FLED1_TORCH_CUR, sel1) ||
            !KbtnSpmiRmw(C, KBTN_MT6379_SID, MT6379_REG_FLED_EN,
                         MT6379_FLED_EN_CH1_MASK, MT6379_FLED_EN_CH1_MASK)) {
            KbtnTorchForceOffHardware(C);
            return KBTN_FALSE;
        }
    }

    /* Read-back verify enable state */
    if (!KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_EN, &rb)) {
        KbtnTorchForceOffHardware(C);
        return KBTN_FALSE;
    }
    C->LastFledEn = rb;
    {
        KBTN_U8 want = dual ? MT6379_FLED_EN_DUAL_MASK : MT6379_FLED_EN_CH1_MASK;
        if ((rb & want) != want) {
            KbtnTorchForceOffHardware(C);
            return KBTN_FALSE;
        }
    }

    C->TorchOn        = KBTN_TRUE;
    C->TorchActualMa  = actualMa;
    C->TorchCh1Sel    = sel1;
    C->TorchCh2Sel    = sel2;
    C->TorchOnSinceMs = now;
    C->LastFltPollMs  = now;
    C->TorchToggles++;
    KbtnEv(C, KBTN_EV_TORCH_ON, actualMa);
    return KBTN_TRUE;
}

KBTN_BOOL KbtnCoreHandleTorchCmd(KBTN_CORE *C, KBTN_U32 Cmd, KBTN_U32 TargetMa)
{
    if (TargetMa >= KBTN_TORCH_MIN_MA && TargetMa <= KBTN_TORCH_MAX_MA) {
        C->Cfg.TorchMa = TargetMa;
    }
    switch (Cmd) {
    case KBTN_TORCH_CMD_OFF:
        return KbtnCoreSetTorch(C, KBTN_FALSE, 0U);
    case KBTN_TORCH_CMD_ON:
        return KbtnCoreSetTorch(C, KBTN_TRUE, C->Cfg.TorchMa);
    case KBTN_TORCH_CMD_TOGGLE:
        return KbtnCoreSetTorch(C, (KBTN_BOOL)(!C->TorchOn), C->Cfg.TorchMa);
    default:
        return KBTN_FALSE;
    }
}

static void KbtnTorchSafetyTick(KBTN_CORE *C, KBTN_U64 NowMs)
{
    KBTN_U64 maxMs;
    if (!C->TorchOn) {
        return;
    }

    /* 1. Hard auto-off safety timer */
    maxMs = (KBTN_U64)C->Cfg.TorchMaxSec * 1000ULL;
    if (NowMs >= C->TorchOnSinceMs && (NowMs - C->TorchOnSinceMs) >= maxMs) {
        C->TorchTimeouts++;
        KbtnEv(C, KBTN_EV_TORCH_TIMEOUT, C->Cfg.TorchMaxSec);
        KbtnTorchForceOffHardware(C);
        return;
    }

    /* 2. Periodic hardware fault/thermal monitor (MT6379 0x080..0x082) every 1s */
    if (NowMs >= C->LastFltPollMs && (NowMs - C->LastFltPollMs) >= KBTN_TORCH_FLT_POLL_MS) {
        KBTN_U8 f0 = 0, f1 = 0, f2 = 0, en = 0;
        C->LastFltPollMs = NowMs;
        if (KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_FLT0, &f0) &&
            KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_FLT1, &f1) &&
            KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_FLT2, &f2)) {
            C->LastFledFlt[0] = f0;
            C->LastFledFlt[1] = f1;
            C->LastFledFlt[2] = f2;
            /* Check LVF / thermal / VIN throttle (f0 bits 7,5,4 = 0xB0) or FLED1/2 short (f1 bits 4,3 = 0x18) */
            if ((f0 & 0xB0U) != 0U || (f1 & 0x18U) != 0U) {
                C->TorchFaults++;
                C->LastFaultReg = ((KBTN_U32)f0 << 16) | ((KBTN_U32)f1 << 8) | (KBTN_U32)f2;
                KbtnEv(C, KBTN_EV_TORCH_FAULT, C->LastFaultReg);
                KbtnTorchForceOffHardware(C);
                return;
            }
        }
        if (KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_EN, &en)) {
            C->LastFledEn = en;
            if ((en & MT6379_FLED_EN_TORCH) == 0U) {
                /* Hardware turned torch off externally */
                C->TorchOn = KBTN_FALSE;
                C->TorchActualMa = 0U;
            }
        }
    }
}

/* ---------------------------------------------------------------- Debounce & Gestures */
static KBTN_BOOL KbtnDebounceStep(KBTN_DEBOUNCE *D, KBTN_BOOL Sample, KBTN_BOOL *EdgeRise, KBTN_BOOL *EdgeFall)
{
    *EdgeRise = KBTN_FALSE;
    *EdgeFall = KBTN_FALSE;

    if (Sample == D->Raw) {
        if (D->SameCount < 255U) {
            D->SameCount++;
        }
    } else {
        D->Raw = Sample;
        D->SameCount = 1U;
    }

    if (D->SameCount >= KBTN_DEBOUNCE_TICKS && D->Stable != D->Raw) {
        D->Stable = D->Raw;
        if (D->Stable) { *EdgeRise = KBTN_TRUE; }
        else           { *EdgeFall = KBTN_TRUE; }
    }
    return D->Stable;
}

static void KbtnProcessVolKey(KBTN_CORE *C, KBTN_VOL_STATE *St, KBTN_BOOL Pressed,
                              KBTN_BOOL Rise, KBTN_U8 ConsBit, KBTN_U32 EvCode,
                              KBTN_U32 *Counter, KBTN_U64 NowMs)
{
    if (Rise) {
        St->Held = KBTN_TRUE;
        St->PressMs = NowMs;
        St->NextRepeatMs = NowMs + KBTN_VOL_REPEAT_DELAY_MS;
        (*Counter)++;
        KbtnEv(C, EvCode, 1U);
        KbtnPulseConsumer(C, ConsBit, NowMs);
    } else if (Pressed && St->Held) {
        if (NowMs >= St->NextRepeatMs) {
            St->NextRepeatMs = NowMs + KBTN_VOL_REPEAT_RATE_MS;
            (*Counter)++;
            KbtnPulseConsumer(C, ConsBit, NowMs);
        }
    } else {
        St->Held = KBTN_FALSE;
    }
}

static void KbtnTriggerPowerSinglePress(KBTN_CORE *C, KBTN_U64 NowMs)
{
    if (C->DisplayState == 0U) {
        /* Display currently OFF -> wake immediately instead of re-sleeping */
        C->WakeEvents++;
        KbtnEv(C, KBTN_EV_PWR_WAKE, C->DisplayState);
        KbtnPulseSysCtrl(C, KBTN_HID_SYS_WAKE, NowMs);
    } else if (C->Cfg.SleepMode == KBTN_SLEEP_LOCK) {
        C->SleepEvents++;
        KbtnEv(C, KBTN_EV_PWR_LOCK, C->DisplayState);
        KbtnPulseWinL(C, NowMs);
    } else {
        C->SleepEvents++;
        KbtnEv(C, KBTN_EV_PWR_SLEEP, C->DisplayState);
        KbtnPulseSysCtrl(C, KBTN_HID_SYS_SLEEP, NowMs);
    }
}

static void KbtnProcessPowerKey(KBTN_CORE *C, KBTN_BOOL Pressed, KBTN_BOOL Rise,
                                KBTN_BOOL Fall, KBTN_U64 NowMs)
{
    switch (C->PwrSm) {
    case KBTN_PWR_IDLE:
        if (Rise) {
            C->PwrSm = KBTN_PWR_FIRST_DOWN;
            C->PwrStateMs = NowMs;
        }
        break;

    case KBTN_PWR_FIRST_DOWN:
        if (Fall) {
            if (NowMs >= C->PwrStateMs && (NowMs - C->PwrStateMs) <= C->Cfg.ShortMaxMs) {
                C->PwrSm = KBTN_PWR_WAIT_SECOND;
                C->PwrStateMs = NowMs;
            } else {
                C->LongPressIgnored++;
                KbtnEv(C, KBTN_EV_PWR_LONG, (KBTN_U32)(NowMs - C->PwrStateMs));
                C->PwrSm = KBTN_PWR_IDLE;
            }
        } else if (Pressed && NowMs >= C->PwrStateMs && (NowMs - C->PwrStateMs) > C->Cfg.ShortMaxMs) {
            C->LongPressIgnored++;
            KbtnEv(C, KBTN_EV_PWR_LONG, (KBTN_U32)(NowMs - C->PwrStateMs));
            C->PwrSm = KBTN_PWR_LONG_HOLD;
        }
        break;

    case KBTN_PWR_WAIT_SECOND:
        if (Rise) {
            /* 2nd press arrived within double-click window -> wait for short release! */
            C->PwrSm = KBTN_PWR_SECOND_DOWN;
            C->PwrStateMs = NowMs;
        } else if (NowMs >= C->PwrStateMs && (NowMs - C->PwrStateMs) >= C->Cfg.DblClickMs) {
            /* Window expired with only 1 short press -> trigger Sleep / Wake! */
            KbtnTriggerPowerSinglePress(C, NowMs);
            C->PwrSm = KBTN_PWR_COOLDOWN;
            C->PwrStateMs = NowMs;
        }
        break;

    case KBTN_PWR_SECOND_DOWN:
        if (Fall) {
            if (NowMs >= C->PwrStateMs && (NowMs - C->PwrStateMs) <= C->Cfg.ShortMaxMs) {
                /* Confirmed double short press -> toggle Rear Camera Torch! */
                (void)KbtnCoreSetTorch(C, (KBTN_BOOL)(!C->TorchOn), C->Cfg.TorchMa);
                C->PwrSm = KBTN_PWR_COOLDOWN;
                C->PwrStateMs = NowMs;
            } else {
                C->LongPressIgnored++;
                KbtnEv(C, KBTN_EV_PWR_LONG, (KBTN_U32)(NowMs - C->PwrStateMs));
                C->PwrSm = KBTN_PWR_IDLE;
            }
        } else if (Pressed && NowMs >= C->PwrStateMs && (NowMs - C->PwrStateMs) > C->Cfg.ShortMaxMs) {
            C->LongPressIgnored++;
            KbtnEv(C, KBTN_EV_PWR_LONG, (KBTN_U32)(NowMs - C->PwrStateMs));
            C->PwrSm = KBTN_PWR_LONG_HOLD;
        }
        break;

    case KBTN_PWR_LONG_HOLD:
        if (!Pressed) {
            C->PwrSm = KBTN_PWR_IDLE;
        }
        break;

    case KBTN_PWR_COOLDOWN:
        if (!Pressed && NowMs >= C->PwrStateMs && (NowMs - C->PwrStateMs) >= KBTN_PWR_COOLDOWN_MS) {
            C->PwrSm = KBTN_PWR_IDLE;
        }
        break;

    default:
        C->PwrSm = KBTN_PWR_IDLE;
        break;
    }
}

/* ---------------------------------------------------------------- Public lifecycle */
void KbtnCoreInit(KBTN_CORE *C, const KBTN_OPS *Ops, const KBTN_CFG *Cfg)
{
    KBTN_ZERO(C, sizeof(*C));
    C->Ops = *Ops;
    if (Cfg != NULL) {
        C->Cfg = *Cfg;
    } else {
        KbtnDefaultCfg(&C->Cfg);
    }
    KbtnClampCfg(&C->Cfg);
    C->DisplayState = 1U; /* Assume display ON until notified otherwise */
    C->LastTopStatus = 0xFFU;
    KbtnEv(C, KBTN_EV_INIT, ((C->Cfg.Mode & 0xFFU) << 16) | (C->Cfg.TorchMa & 0xFFFFU));
}

void KbtnCoreSetDisplayState(KBTN_CORE *C, KBTN_U32 State)
{
    C->DisplayState = State;
}

void KbtnCoreProbeIds(KBTN_CORE *C)
{
    KBTN_U8 c0 = 0, c1 = 0, c2 = 0, c3 = 0, d79 = 0, fen = 0;
    if (C->Cfg.Mode == KBTN_MODE_DISABLED) {
        return;
    }
    if (KbtnSpmiRd(C, KBTN_MT6363_SID, MT6363_REG_CID0, &c0) &&
        KbtnSpmiRd(C, KBTN_MT6363_SID, MT6363_REG_CID1, &c1) &&
        KbtnSpmiRd(C, KBTN_MT6363_SID, MT6363_REG_CID2, &c2) &&
        KbtnSpmiRd(C, KBTN_MT6363_SID, MT6363_REG_CID3, &c3)) {
        C->Mt6363Id = ((KBTN_U32)c0 << 24) | ((KBTN_U32)c1 << 16) | ((KBTN_U32)c2 << 8) | (KBTN_U32)c3;
    }
    if (KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_DEV_INFO, &d79)) {
        C->Mt6379Id = d79;
    }
    if (KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_EN, &fen)) {
        C->LastFledEn = fen;
    }
    (void)KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_FLT0, &C->LastFledFlt[0]);
    (void)KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_FLT1, &C->LastFledFlt[1]);
    (void)KbtnSpmiRd(C, KBTN_MT6379_SID, MT6379_REG_FLED_FLT2, &C->LastFledFlt[2]);
}

void KbtnCoreTick(KBTN_CORE *C)
{
    KBTN_BOOL rawVolUp = KBTN_FALSE;
    KBTN_BOOL rawVolDn = KBTN_FALSE;
    KBTN_BOOL rawPwr   = KBTN_FALSE;
    KBTN_U32  rawDin   = 0;
    KBTN_U8   topStat  = 0xFFU;
    KBTN_BOOL vuRise, vuFall, vdRise, vdFall, pRise, pFall;
    KBTN_BOOL vuSt, vdSt, pSt;
    KBTN_U64  now;

    C->Ticks++;
    if (C->Cfg.Mode == KBTN_MODE_DISABLED) {
        return;
    }

    now = C->Ops.GetMs(C->Ops.Ctx);

    /* 1. Read AP GPIO 60 (Volume Up, active-LOW) */
    if (C->Ops.ReadVolUpGpio != NULL && C->Ops.ReadVolUpGpio(C->Ops.Ctx, &rawVolUp, &rawDin)) {
        C->LastGpioDin = rawDin;
    }

    /* 2. Read MT6363 TOPSTATUS (0x001E: bit 1 = Power, bit 3 = Vol Down, both active-LOW) */
    if (KbtnSpmiRd(C, KBTN_MT6363_SID, MT6363_REG_TOPSTATUS, &topStat)) {
        C->LastTopStatus = topStat;
        rawPwr   = (KBTN_BOOL)((topStat & C->Cfg.PwrBitMask) == 0U);
        rawVolDn = (KBTN_BOOL)((topStat & C->Cfg.VolDnBitMask) == 0U);
    } else {
        /* On transient SPMI read failure, preserve previous stable state (never phantom-press!) */
        rawPwr   = C->DbPwr.Stable;
        rawVolDn = C->DbVolDn.Stable;
    }

    /* 3. Debounce all 3 buttons independently */
    vuSt = KbtnDebounceStep(&C->DbVolUp, rawVolUp, &vuRise, &vuFall);
    vdSt = KbtnDebounceStep(&C->DbVolDn, rawVolDn, &vdRise, &vdFall);
    pSt  = KbtnDebounceStep(&C->DbPwr,   rawPwr,   &pRise,  &pFall);

    /* Mode 1 strict read-only diagnostic probe: observe debounced transitions, ZERO writes / HID */
    if (C->Cfg.Mode <= KBTN_MODE_PROBE_RO) {
        if (vuRise) { C->VolUpEvents++; KbtnEv(C, KBTN_EV_VOL_UP, 0U); }
        if (vdRise) { C->VolDnEvents++; KbtnEv(C, KBTN_EV_VOL_DN, 0U); }
        if (pRise)  { C->SleepEvents++; KbtnEv(C, KBTN_EV_PWR_SLEEP, 0U); }
        return;
    }

    /* 4. Service HID auto-release pulse timers */
    KbtnServiceHidAutoRelease(C, now);

    /* 5. Process Volume Up & Volume Down (instant press + hold repeat) */
    KbtnProcessVolKey(C, &C->VolUpSt, vuSt, vuRise, KBTN_HID_CONS_VOL_UP,
                      KBTN_EV_VOL_UP, &C->VolUpEvents, now);
    KbtnProcessVolKey(C, &C->VolDnSt, vdSt, vdRise, KBTN_HID_CONS_VOL_DN,
                      KBTN_EV_VOL_DN, &C->VolDnEvents, now);

    /* 6. Process Power Button (1x short = Sleep/Wake, 2x short = Torch, long = Ignore) */
    KbtnProcessPowerKey(C, pSt, pRise, pFall, now);

    /* 7. Torch safety timeout & hardware fault monitor */
    KbtnTorchSafetyTick(C, now);
}

void KbtnCoreShutdown(KBTN_CORE *C)
{
    KbtnEv(C, KBTN_EV_SHUTDOWN, C->TorchOn ? 1U : 0U);
    if (C->Cfg.Mode < KBTN_MODE_ACTIVE) {
        return;
    }
    /* Always release any held HID report */
    if (C->ConsFlags != 0U) {
        C->ConsFlags = 0U;
        KbtnSendCons(C, 0U);
    }
    if (C->SysFlags != 0U) {
        C->SysFlags = 0U;
        KbtnSendSys(C, 0U);
    }
    if (C->KbdDown) {
        C->KbdDown = KBTN_FALSE;
        KbtnSendKbd(C, 0U, 0U);
    }
    /* Guaranteed torch OFF on unload / shutdown / D0Exit */
    if (C->TorchOn || (C->LastFledEn & MT6379_FLED_EN_TORCH) != 0U) {
        KbtnTorchForceOffHardware(C);
    }
}
