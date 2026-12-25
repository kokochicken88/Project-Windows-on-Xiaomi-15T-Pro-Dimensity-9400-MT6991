// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtBtnCore_v0_1.h - Hardware-independent physical button gesture engine
 * and MT6379 dual-LED rear torch controller for Xiaomi 15T Pro "klimt" (MT6991).
 *
 * Verified against klimt's live DTS and hardware register layout:
 *   - Volume Up   (KEY_VOLUMEUP = 0x73)   : AP GPIO 60 (0x1002D210 bit 28, active-LOW)
 *   - Volume Down (KEY_VOLUMEDOWN = 0x72) : MT6363 SPMI SID 0x04 reg 0x001E bit 3 (0x08, active-LOW)
 *   - Power Key   (KEY_POWER = 0x74)      : MT6363 SPMI SID 0x04 reg 0x001E bit 1 (0x02, active-LOW)
 *   - Rear Torch  (Dual FLED1 + FLED2)    : MT6379 SPMI SID 0x0E regs 0x204/0x207/0x20E, fault 0x080..0x082
 */
#ifndef KLIMT_BTN_CORE_V0_1_H
#define KLIMT_BTN_CORE_V0_1_H

#ifdef KBTN_HOST_TEST
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t   KBTN_U8;
typedef uint16_t  KBTN_U16;
typedef uint32_t  KBTN_U32;
typedef uint64_t  KBTN_U64;
typedef uint8_t   KBTN_BOOL;
#define KBTN_TRUE   ((KBTN_BOOL)1)
#define KBTN_FALSE  ((KBTN_BOOL)0)
#else
#include <ntddk.h>
typedef UCHAR     KBTN_U8;
typedef USHORT    KBTN_U16;
typedef ULONG     KBTN_U32;
typedef ULONGLONG KBTN_U64;
typedef BOOLEAN   KBTN_BOOL;
#define KBTN_TRUE   TRUE
#define KBTN_FALSE  FALSE
#endif

#define KBTN_CORE_VERSION           0x00010000U  /* 0.1.0 */

/* Operating modes */
#define KBTN_MODE_DISABLED          0U  /* Zero MMIO access */
#define KBTN_MODE_PROBE_RO          1U  /* Strict zero-write diagnostic probe (no SPMI writes, no HID reports) */
#define KBTN_MODE_ACTIVE            2U  /* Full buttons (Vol+/Vol-/Power Sleep) + double-press Torch */

/* Power button single-short-press sleep actions */
#define KBTN_SLEEP_HID              0U  /* Native HID System Sleep (0x82) / Wake (0x83) */
#define KBTN_SLEEP_LOCK             2U  /* Optional HID Keyboard Win+L Lock fallback */

/* Manual torch commands (written via registry TorchCmd) */
#define KBTN_TORCH_CMD_NONE         0U
#define KBTN_TORCH_CMD_OFF          1U
#define KBTN_TORCH_CMD_ON           2U
#define KBTN_TORCH_CMD_TOGGLE       3U

/* SPMI Slave IDs on PMIF Master 0 (0x1C01A000, SWINF2) */
#define KBTN_MT6363_SID             0x04U
#define KBTN_MT6379_SID             0x0EU

/* MT6363 registers (SID 0x04, read-only) */
#define MT6363_REG_CID0             0x0008U
#define MT6363_REG_CID1             0x0009U
#define MT6363_REG_CID2             0x000AU
#define MT6363_REG_CID3             0x000BU
#define MT6363_REG_TOPSTATUS        0x001EU
#define MT6363_TOPSTAT_PWRKEY_MASK  0x02U   /* bit 1: PWRKEY_DEB (active-LOW: 0=pressed) */
#define MT6363_TOPSTAT_HOMEKEY_MASK 0x08U   /* bit 3: HOMEKEY_DEB / Vol- (active-LOW: 0=pressed) */

/* MT6379 FLED registers (SID 0x0E) */
#define MT6379_REG_DEV_INFO         0x0000U /* expected 0x74 */
#define MT6379_REG_FLED_FLT0        0x0080U /* LVF / VIN_THRO / THERMAL_THRO flags */
#define MT6379_REG_FLED_FLT1        0x0081U /* FLED1/2/3 short flags */
#define MT6379_REG_FLED_FLT2        0x0082U /* FLED open/OVP flags */
#define MT6379_REG_FLED1_TORCH_CUR  0x0204U /* sel = (cur_uA - 25000) / 5000 */
#define MT6379_REG_FLED2_TORCH_CUR  0x0207U /* sel = (cur_uA - 25000) / 5000 */
#define MT6379_REG_FLED_EN          0x020EU /* [4]=TORCH_EN, [3]=STROBE_EN(NEVER SET!), [2]=CH1_EN, [1]=CH2_EN */

#define MT6379_FLED_EN_TORCH        0x10U
#define MT6379_FLED_EN_CH1          0x04U
#define MT6379_FLED_EN_CH2          0x02U
#define MT6379_FLED_EN_DUAL_MASK    0x16U   /* TORCH_EN | CH1_EN | CH2_EN */
#define MT6379_FLED_EN_CH1_MASK     0x14U   /* TORCH_EN | CH1_EN */
#define MT6379_FLED_EN_CH2_MASK     0x12U   /* TORCH_EN | CH2_EN */

/* Torch hard safety limits (DTS led-max-microamp = 400000 uA = 400 mA) */
#define KBTN_TORCH_MIN_MA           25U
#define KBTN_TORCH_DEFAULT_MA       150U    /* 75 mA x 2 LEDs: bright, cool, gentle */
#define KBTN_TORCH_MAX_MA           300U    /* Hard safety cap (75% of 400 mA DTS max) */
#define KBTN_TORCH_MIN_SEC          30U
#define KBTN_TORCH_DEFAULT_SEC      600U    /* 10 min safety auto-off */
#define KBTN_TORCH_MAX_SEC          1800U   /* 30 min absolute ceiling */

/* Timing constants (ms, at 10 ms tick cadence) */
#define KBTN_POLL_MS                10U
#define KBTN_DEBOUNCE_TICKS         2U      /* 20 ms glitch filter */
#define KBTN_VOL_REPEAT_DELAY_MS    400U
#define KBTN_VOL_REPEAT_RATE_MS     120U
#define KBTN_HID_PULSE_MS           20U
#define KBTN_PWR_SHORT_MAX_MS       550U    /* <= 550 ms = short press; > 550 ms = long press (ignored) */
#define KBTN_PWR_DBL_WIN_MS         380U    /* Max gap after 1st release to accept 2nd press for torch */
#define KBTN_PWR_COOLDOWN_MS        250U
#define KBTN_TORCH_FLT_POLL_MS      1000U

/* HID Report IDs & bitflags */
#define KBTN_HID_REP_CONSUMER       1U
#define KBTN_HID_CONS_VOL_UP        0x01U
#define KBTN_HID_CONS_VOL_DN        0x02U

#define KBTN_HID_REP_SYSCTRL        2U
#define KBTN_HID_SYS_SLEEP          0x01U   /* Usage 0x82: System Sleep */
#define KBTN_HID_SYS_WAKE           0x02U   /* Usage 0x83: System Wake Up */

#define KBTN_HID_REP_KEYBOARD       3U
#define KBTN_HID_MOD_LGUI           0x08U
#define KBTN_HID_KEY_L              0x0FU

/* Event ring codes */
#define KBTN_EV_INIT                1U
#define KBTN_EV_VOL_UP              2U
#define KBTN_EV_VOL_DN              3U
#define KBTN_EV_PWR_SLEEP           4U
#define KBTN_EV_PWR_WAKE            5U
#define KBTN_EV_PWR_LOCK            6U
#define KBTN_EV_PWR_LONG            7U
#define KBTN_EV_TORCH_ON            8U
#define KBTN_EV_TORCH_OFF           9U
#define KBTN_EV_TORCH_TIMEOUT       10U
#define KBTN_EV_TORCH_FAULT         11U
#define KBTN_EV_SHUTDOWN            12U
#define KBTN_EV_N                   32U

/* Power button state machine */
typedef enum _KBTN_PWR_SM {
    KBTN_PWR_IDLE        = 0,
    KBTN_PWR_FIRST_DOWN  = 1,
    KBTN_PWR_WAIT_SECOND = 2,
    KBTN_PWR_SECOND_DOWN = 3,
    KBTN_PWR_LONG_HOLD   = 4,
    KBTN_PWR_COOLDOWN    = 5
} KBTN_PWR_SM;

typedef struct _KBTN_DEBOUNCE {
    KBTN_BOOL Raw;
    KBTN_BOOL Stable;
    KBTN_U8   SameCount;
} KBTN_DEBOUNCE;

typedef struct _KBTN_VOL_STATE {
    KBTN_BOOL Held;
    KBTN_U64  PressMs;
    KBTN_U64  NextRepeatMs;
} KBTN_VOL_STATE;

typedef struct _KBTN_CFG {
    KBTN_U32  Mode;
    KBTN_U32  SleepMode;       /* KBTN_SLEEP_HID (0) or KBTN_SLEEP_LOCK (2) */
    KBTN_U32  TorchMa;         /* 25..300 mA */
    KBTN_U32  TorchMaxSec;     /* 30..1800 s */
    KBTN_U32  DblClickMs;      /* 200..700 ms (default 380) */
    KBTN_U32  ShortMaxMs;      /* 300..1000 ms (default 550) */
    KBTN_U8   PwrBitMask;      /* Default 0x02 (MT6363 0x001E bit 1) */
    KBTN_U8   VolDnBitMask;    /* Default 0x08 (MT6363 0x001E bit 3) */
} KBTN_CFG;

typedef struct _KBTN_OPS {
    void       *Ctx;
    KBTN_BOOL (*ReadVolUpGpio)(void *Ctx, KBTN_BOOL *PressedOut, KBTN_U32 *RawDinOut);
    KBTN_BOOL (*SpmiRd)(void *Ctx, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 *Val);
    KBTN_BOOL (*SpmiWr)(void *Ctx, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 Val);
    KBTN_BOOL (*HidSendConsumer)(void *Ctx, KBTN_U8 Flags);
    KBTN_BOOL (*HidSendSysCtrl)(void *Ctx, KBTN_U8 Flags);
    KBTN_BOOL (*HidSendKeyboard)(void *Ctx, KBTN_U8 Modifiers, KBTN_U8 Key0);
    KBTN_U64  (*GetMs)(void *Ctx);
} KBTN_OPS;

typedef struct _KBTN_CORE {
    KBTN_OPS       Ops;
    KBTN_CFG       Cfg;

    /* Hardware identity & live register snapshot */
    KBTN_U32       Mt6363Id;
    KBTN_U8        Mt6379Id;
    KBTN_U8        LastTopStatus;
    KBTN_U32       LastGpioDin;
    KBTN_U8        LastFledEn;
    KBTN_U8        LastFledFlt[3];
    KBTN_U32       DisplayState;   /* 0=OFF, 1=ON, 2=DIMMED (default 1) */

    /* Button debounce & repeat states */
    KBTN_DEBOUNCE  DbVolUp;
    KBTN_DEBOUNCE  DbVolDn;
    KBTN_DEBOUNCE  DbPwr;
    KBTN_VOL_STATE VolUpSt;
    KBTN_VOL_STATE VolDnSt;

    /* Active HID pulse timers (auto-release after KBTN_HID_PULSE_MS) */
    KBTN_U8        ConsFlags;
    KBTN_U64       ConsRelAtMs;
    KBTN_U8        SysFlags;
    KBTN_U64       SysRelAtMs;
    KBTN_BOOL      KbdDown;
    KBTN_U64       KbdRelAtMs;

    /* Power button gesture state machine */
    KBTN_PWR_SM    PwrSm;
    KBTN_U64       PwrStateMs;

    /* Rear camera torch state */
    KBTN_BOOL      TorchOn;
    KBTN_U32       TorchActualMa;
    KBTN_U8        TorchCh1Sel;
    KBTN_U8        TorchCh2Sel;
    KBTN_U64       TorchOnSinceMs;
    KBTN_U64       LastFltPollMs;
    KBTN_U32       TorchToggles;
    KBTN_U32       TorchTimeouts;
    KBTN_U32       TorchFaults;
    KBTN_U32       LastFaultReg;

    /* Counters & event ring */
    KBTN_U32       Ticks;
    KBTN_U32       SpmiErr;
    KBTN_U32       VolUpEvents;
    KBTN_U32       VolDnEvents;
    KBTN_U32       SleepEvents;
    KBTN_U32       WakeEvents;
    KBTN_U32       LongPressIgnored;
    KBTN_U32       HidSent;
    KBTN_U32       HidErr;
    KBTN_U32       EvCount;
    KBTN_U32       Ev[KBTN_EV_N];
} KBTN_CORE;

void      KbtnDefaultCfg(KBTN_CFG *Cfg);
void      KbtnClampCfg(KBTN_CFG *Cfg);
void      KbtnCoreInit(KBTN_CORE *C, const KBTN_OPS *Ops, const KBTN_CFG *Cfg);
void      KbtnCoreSetDisplayState(KBTN_CORE *C, KBTN_U32 State);
void      KbtnCoreProbeIds(KBTN_CORE *C);
void      KbtnCoreTick(KBTN_CORE *C);
KBTN_BOOL KbtnCoreSetTorch(KBTN_CORE *C, KBTN_BOOL Enable, KBTN_U32 TargetMa);
KBTN_BOOL KbtnCoreHandleTorchCmd(KBTN_CORE *C, KBTN_U32 Cmd, KBTN_U32 TargetMa);
void      KbtnCoreShutdown(KBTN_CORE *C);

/* Pure math helper for MT6379 FLED current encoding (directly unit-tested) */
void      KbtnCalcTorchSels(KBTN_U32 ReqMa, KBTN_U8 *Ch1SelOut, KBTN_U8 *Ch2SelOut,
                            KBTN_BOOL *DualOut, KBTN_U32 *ActualMaOut);

#endif /* KLIMT_BTN_CORE_V0_1_H */
