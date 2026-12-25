// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtBtn_v0_1.c - KMDF + Virtual HID Framework (VHF) physical button &
 * MT6379 rear camera torch driver for Xiaomi 15T Pro "klimt" (MT6991).
 *
 * Root-enumerated (Root\KlimtBtn) with zero UEFI/ACPI DSDT changes:
 *   - Volume Up   (AP GPIO 60 @ 0x1002D210 bit 28, active-LOW) -> HID Consumer Vol+ (0xE9)
 *   - Volume Down (MT6363 SID 0x04 reg 0x001E bit 3, active-LOW) -> HID Consumer Vol- (0xEA)
 *   - Power Key   (MT6363 SID 0x04 reg 0x001E bit 1, active-LOW):
 *       * 1x short press -> HID System Sleep (0x82) when display ON / Wake (0x83) when OFF
 *                           (or Win+L Lock when SleepMode=2)
 *       * 2x short press -> Toggle MT6379 dual-LED rear torch ON/OFF (never triggers Sleep!)
 *       * Long press     -> Ignored (preserves hardware force-reboot hold)
 *   - Synchronizes PMIF SWINF2 (0x1C01A000) via shared named kernel event
 *     \BaseNamedObjects\KlimtPmifSw2Lock so the klimt drivers never collide on it.
 */
#include <ntddk.h>
#include <ntpoapi.h>
#include <wdf.h>
#include <vhf.h>
#include "KlimtBtnCore_v0_1.h"

#define KBTN_DRV_VERSION            0x00010000U  /* 0.1.0 */
#define KBTN_PARAMS_PATH            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\KlimtBtn\\Parameters"

/* Physical addresses (verified on klimt real hardware) */
#define PMIF_PA                     0x1C01A000ULL
#define GPIO_PA                     0x1002D000ULL

/* PMIF Master 0 SWINF2 registers */
#define SWINF2_ACC                  0x880U
#define SWINF2_WDATA                0x884U
#define SWINF2_RDATA                0x894U
#define SWINF2_VLD_CLR              0x8A4U
#define SWINF2_STA                  0x8A8U

/* AP GPIO 60 = Volume Up (DIN 0x200 + 0x10*(60/32) = 0x210, bit 60%32 = 28, active-LOW) */
#define VOLUP_GPIO_DIN_OFF          0x210U
#define VOLUP_GPIO_BIT              (1U << 28)

/* Boot guard clears after 10 s (1000 ticks @ 10 ms) */
#define KBTN_GUARD_CLEAR_TICKS      1000U
#define KBTN_CMD_POLL_TICKS         20U   /* 200 ms */
#define KBTN_DIAG_EVERY_MS          2000ULL

/* Documented Windows GUID_CONSOLE_DISPLAY_STATE {6FE69556-704A-47A0-8F24-C28D936FDA47} */
static const GUID KBTN_GUID_CONSOLE_DISPLAY_STATE = {
    0x6FE69556U, 0x704AU, 0x47A0U,
    { 0x8FU, 0x24U, 0xC2U, 0x8DU, 0x93U, 0x6FU, 0xDAU, 0x47U }
};

/* HID Report Descriptor:
 *   Report ID 1: Consumer Control (Volume Increment 0xE9, Volume Decrement 0xEA)
 *   Report ID 2: Generic Desktop System Control (System Sleep 0x82, System Wake Up 0x83)
 *   Report ID 3: Generic Desktop Keyboard (optional Win+L lock when SleepMode == 2)
 */
static const UCHAR gKlimtBtnHidDesc[] = {
    /* Collection 1 (Report ID 1): Consumer Control */
    0x05, 0x0C,       /* Usage Page (Consumer) */
    0x09, 0x01,       /* Usage (Consumer Control) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x01,       /*   Report ID (1) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x02,       /*   Report Count (2) */
    0x09, 0xE9,       /*   Usage (Volume Increment) */
    0x09, 0xEA,       /*   Usage (Volume Decrement) */
    0x81, 0x02,       /*   Input (Data,Var,Abs) */
    0x95, 0x06,       /*   Report Count (6) */
    0x81, 0x03,       /*   Input (Cnst,Var,Abs) */
    0xC0,             /* End Collection */

    /* Collection 2 (Report ID 2): System Control (Sleep / Wake only - never Power Down!) */
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x80,       /* Usage (System Control) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x02,       /*   Report ID (2) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x02,       /*   Report Count (2) */
    0x09, 0x82,       /*   Usage (System Sleep) */
    0x09, 0x83,       /*   Usage (System Wake Up) */
    0x81, 0x02,       /*   Input (Data,Var,Abs) */
    0x95, 0x06,       /*   Report Count (6) */
    0x81, 0x03,       /*   Input (Cnst,Var,Abs) */
    0xC0,             /* End Collection */

    /* Collection 3 (Report ID 3): Keyboard (optional Win+L Lock mode) */
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x06,       /* Usage (Keyboard) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x03,       /*   Report ID (3) */
    0x05, 0x07,       /*   Usage Page (Keyboard/Keypad) */
    0x19, 0xE0,       /*   Usage Minimum (Left Control) */
    0x29, 0xE7,       /*   Usage Maximum (Right GUI) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x08,       /*   Report Count (8) */
    0x81, 0x02,       /*   Input (Data,Var,Abs) */
    0x75, 0x08,       /*   Report Size (8) */
    0x95, 0x01,       /*   Report Count (1) */
    0x81, 0x03,       /*   Input (Cnst,Var,Abs) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x65,       /*   Logical Maximum (101) */
    0x05, 0x07,       /*   Usage Page (Keyboard/Keypad) */
    0x19, 0x00,       /*   Usage Minimum (0) */
    0x29, 0x65,       /*   Usage Maximum (101) */
    0x75, 0x08,       /*   Report Size (8) */
    0x95, 0x06,       /*   Report Count (6) */
    0x81, 0x00,       /*   Input (Data,Array,Abs) */
    0xC0              /* End Collection */
};

typedef struct _KBTN_CTX {
    WDFDEVICE       Device;
    VHFHANDLE       Vhf;
    PUCHAR          Pmif;
    PUCHAR          Gpio;
    ULONG           MapFail;

    HANDLE          PmifLockHandle;
    PKEVENT         PmifLockEvt;

    PVOID           DispNotifyHandle;
    volatile LONG   DisplayState;

    PKTHREAD        Thread;
    KEVENT          StopEvent;

    KBTN_CFG        Cfg;
    KBTN_CORE       Core;

    ULONG           DrvState;     /* 0=disabled, 1=probe_ro, 2=active, 9=map_fail */
    ULONG           GuardTrips;
    BOOLEAN         GuardCleared;
    ULONG           SpmiOk;
    ULONG           SpmiErr;
    ULONG           CapS3;
    ULONG           CapS4;
    ULONG           CapAoAc;
    ULONGLONG       LastDiagMs;
    ULONG           LastEvCount;
} KBTN_CTX, *PKBTN_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KBTN_CTX, KbtnGetCtx);

DRIVER_INITIALIZE                 DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD         KbtnDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE   KbtnPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE   KbtnReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY           KbtnD0Entry;
EVT_WDF_DEVICE_D0_EXIT            KbtnD0Exit;
KSTART_ROUTINE                    KbtnPollThread;

/* ---------------------------------------------------------------- Low-level MMIO & timing */
static ULONG R32(PUCHAR b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static VOID  W32(PUCHAR b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }

static ULONGLONG KbtnNowMs(VOID)
{
    return KeQueryInterruptTime() / 10000ULL;
}

/* ---------------------------------------------------------------- Registry helpers */
static BOOLEAN RegOpenParams(ACCESS_MASK Access, PHANDLE OutH)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    ULONG disp = 0;

    RtlInitUnicodeString(&path, KBTN_PARAMS_PATH);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if ((Access & KEY_WRITE) != 0U) {
        return NT_SUCCESS(ZwCreateKey(OutH, Access, &oa, 0U, NULL, REG_OPTION_NON_VOLATILE, &disp));
    }
    return NT_SUCCESS(ZwOpenKey(OutH, Access, &oa));
}

static BOOLEAN RegReadDword(HANDLE h, PCWSTR Name, PULONG OutVal)
{
    UNICODE_STRING vn;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16U];
    PKEY_VALUE_PARTIAL_INFORMATION kv = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    ULONG need = 0;

    RtlInitUnicodeString(&vn, Name);
    if (!NT_SUCCESS(ZwQueryValueKey(h, &vn, KeyValuePartialInformation, buf, sizeof(buf), &need))) {
        return FALSE;
    }
    if (kv->Type != REG_DWORD || kv->DataLength != sizeof(ULONG)) {
        return FALSE;
    }
    RtlCopyMemory(OutVal, kv->Data, sizeof(ULONG));
    return TRUE;
}

static VOID RegWriteDword(HANDLE h, PCWSTR Name, ULONG Val)
{
    UNICODE_STRING vn;
    RtlInitUnicodeString(&vn, Name);
    (VOID)ZwSetValueKey(h, &vn, 0U, REG_DWORD, &Val, sizeof(Val));
}

/* ---------------------------------------------------------------- Shared PMIF SWINF2 lock */
static VOID PmifLockInit(PKBTN_CTX c)
{
    UNICODE_STRING name;
    if (c->PmifLockEvt != NULL) {
        return;
    }
    RtlInitUnicodeString(&name, L"\\BaseNamedObjects\\KlimtPmifSw2Lock");
    c->PmifLockEvt = IoCreateSynchronizationEvent(&name, &c->PmifLockHandle);
}

static VOID PmifLockClose(PKBTN_CTX c)
{
    if (c->PmifLockHandle != NULL) {
        ZwClose(c->PmifLockHandle);
        c->PmifLockHandle = NULL;
        c->PmifLockEvt = NULL;
    }
}

static BOOLEAN PmifLockAcquire(PKBTN_CTX c)
{
    LARGE_INTEGER to;
    if (c->PmifLockEvt == NULL) {
        PmifLockInit(c);
    }
    if (c->PmifLockEvt == NULL) {
        return FALSE;
    }
    to.QuadPart = -2000000LL; /* 200 ms timeout */
    return (BOOLEAN)(KeWaitForSingleObject(c->PmifLockEvt, Executive, KernelMode, FALSE, &to) == STATUS_SUCCESS);
}

static VOID PmifLockRelease(PKBTN_CTX c, BOOLEAN held)
{
    if (held && c->PmifLockEvt != NULL) {
        (VOID)KeSetEvent(c->PmifLockEvt, IO_NO_INCREMENT, FALSE);
    }
}

/* ---------------------------------------------------------------- SPMI (PMIF SWINF2) */
static BOOLEAN SpmiWaitIdle(PKBTN_CTX c)
{
    ULONG i;
    for (i = 0U; i < 10000U; i++) {
        if ((R32(c->Pmif, SWINF2_STA) & 0xEU) == 0U) {
            return TRUE;
        }
        KeStallExecutionProcessor(2U);
    }
    return FALSE;
}

static KBTN_BOOL HalSpmiRd(void *Ctx, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 *Val)
{
    PKBTN_CTX c = (PKBTN_CTX)Ctx;
    BOOLEAN held;
    ULONG i;
    KBTN_BOOL ok = KBTN_FALSE;

    *Val = 0xEEU;
    if (c->Pmif == NULL) {
        return KBTN_FALSE;
    }

    held = PmifLockAcquire(c);
    if (SpmiWaitIdle(c)) {
        W32(c->Pmif, SWINF2_ACC, 0xC0000000U | ((ULONG)(Sid & 0x0FU) << 24) | (ULONG)Reg);
        for (i = 0U; i < 10000U; i++) {
            if ((R32(c->Pmif, SWINF2_STA) & 0xEU) == 0xCU) {
                *Val = (KBTN_U8)(R32(c->Pmif, SWINF2_RDATA) & 0xFFU);
                W32(c->Pmif, SWINF2_VLD_CLR, 1U);
                ok = KBTN_TRUE;
                break;
            }
            KeStallExecutionProcessor(2U);
        }
        if (!ok) {
            W32(c->Pmif, SWINF2_VLD_CLR, 1U);
        }
    }
    PmifLockRelease(c, held);

    if (ok) { c->SpmiOk++; }
    else    { c->SpmiErr++; }
    return ok;
}

static KBTN_BOOL HalSpmiWr(void *Ctx, KBTN_U8 Sid, KBTN_U16 Reg, KBTN_U8 Val)
{
    PKBTN_CTX c = (PKBTN_CTX)Ctx;
    BOOLEAN held;
    KBTN_BOOL ok = KBTN_FALSE;

    if (c->Pmif == NULL || c->Cfg.Mode < KBTN_MODE_ACTIVE) {
        return KBTN_FALSE;
    }
    /* Second layer of whitelist enforcement inside hardware HAL */
    if (Sid != KBTN_MT6379_SID) {
        return KBTN_FALSE;
    }
    if (Reg != MT6379_REG_FLED1_TORCH_CUR &&
        Reg != MT6379_REG_FLED2_TORCH_CUR &&
        Reg != MT6379_REG_FLED_EN) {
        return KBTN_FALSE;
    }
    if (Reg == MT6379_REG_FLED_EN && (Val & 0x08U) != 0U) {
        return KBTN_FALSE;
    }

    held = PmifLockAcquire(c);
    if (SpmiWaitIdle(c)) {
        W32(c->Pmif, SWINF2_WDATA, (ULONG)Val);
        W32(c->Pmif, SWINF2_ACC, 0xE0000000U | ((ULONG)(Sid & 0x0FU) << 24) | (ULONG)Reg);
        if (SpmiWaitIdle(c)) {
            ok = KBTN_TRUE;
        }
    }
    PmifLockRelease(c, held);

    if (ok) { c->SpmiOk++; }
    else    { c->SpmiErr++; }
    return ok;
}

static KBTN_BOOL HalReadVolUpGpio(void *Ctx, KBTN_BOOL *PressedOut, KBTN_U32 *RawDinOut)
{
    PKBTN_CTX c = (PKBTN_CTX)Ctx;
    ULONG din;
    if (c->Gpio == NULL) {
        *PressedOut = KBTN_FALSE;
        *RawDinOut = 0U;
        return KBTN_FALSE;
    }
    din = R32(c->Gpio, VOLUP_GPIO_DIN_OFF);
    *RawDinOut = din;
    *PressedOut = (KBTN_BOOL)((din & VOLUP_GPIO_BIT) == 0U); /* Active-LOW */
    return KBTN_TRUE;
}

/* ---------------------------------------------------------------- VHF HID report submit */
static KBTN_BOOL HalHidSendConsumer(void *Ctx, KBTN_U8 Flags)
{
    PKBTN_CTX c = (PKBTN_CTX)Ctx;
    UCHAR buf[2];
    HID_XFER_PACKET pkt;

    if (c->Vhf == NULL || c->Cfg.Mode < KBTN_MODE_ACTIVE) {
        return KBTN_FALSE;
    }
    buf[0] = KBTN_HID_REP_CONSUMER;
    buf[1] = (UCHAR)(Flags & 0x03U);
    pkt.reportBuffer    = buf;
    pkt.reportBufferLen = sizeof(buf);
    pkt.reportId        = KBTN_HID_REP_CONSUMER;
    return NT_SUCCESS(VhfReadReportSubmit(c->Vhf, &pkt)) ? KBTN_TRUE : KBTN_FALSE;
}

static KBTN_BOOL HalHidSendSysCtrl(void *Ctx, KBTN_U8 Flags)
{
    PKBTN_CTX c = (PKBTN_CTX)Ctx;
    UCHAR buf[2];
    HID_XFER_PACKET pkt;

    if (c->Vhf == NULL || c->Cfg.Mode < KBTN_MODE_ACTIVE) {
        return KBTN_FALSE;
    }
    buf[0] = KBTN_HID_REP_SYSCTRL;
    buf[1] = (UCHAR)(Flags & 0x03U);
    pkt.reportBuffer    = buf;
    pkt.reportBufferLen = sizeof(buf);
    pkt.reportId        = KBTN_HID_REP_SYSCTRL;
    return NT_SUCCESS(VhfReadReportSubmit(c->Vhf, &pkt)) ? KBTN_TRUE : KBTN_FALSE;
}

static KBTN_BOOL HalHidSendKeyboard(void *Ctx, KBTN_U8 Mods, KBTN_U8 Key0)
{
    PKBTN_CTX c = (PKBTN_CTX)Ctx;
    UCHAR buf[9];
    HID_XFER_PACKET pkt;

    if (c->Vhf == NULL || c->Cfg.Mode < KBTN_MODE_ACTIVE) {
        return KBTN_FALSE;
    }
    RtlZeroMemory(buf, sizeof(buf));
    buf[0] = KBTN_HID_REP_KEYBOARD;
    buf[1] = Mods;
    buf[3] = Key0;
    pkt.reportBuffer    = buf;
    pkt.reportBufferLen = sizeof(buf);
    pkt.reportId        = KBTN_HID_REP_KEYBOARD;
    return NT_SUCCESS(VhfReadReportSubmit(c->Vhf, &pkt)) ? KBTN_TRUE : KBTN_FALSE;
}

static KBTN_U64 HalGetMs(void *Ctx)
{
    UNREFERENCED_PARAMETER(Ctx);
    return KbtnNowMs();
}

/* ---------------------------------------------------------------- Display power callback & caps */
static NTSTATUS KbtnDisplayPowerCb(
    _In_ LPCGUID SettingGuid,
    _In_reads_bytes_(ValueLength) PVOID Value,
    _In_ ULONG ValueLength,
    _Inout_opt_ PVOID Context
    )
{
    PKBTN_CTX c = (PKBTN_CTX)Context;
    UNREFERENCED_PARAMETER(SettingGuid);
    if (c != NULL && Value != NULL && ValueLength >= sizeof(ULONG)) {
        ULONG st = *(PULONG)Value;
        InterlockedExchange(&c->DisplayState, (LONG)st);
    }
    return STATUS_SUCCESS;
}

static VOID QuerySystemPowerCaps(PKBTN_CTX c)
{
    SYSTEM_POWER_CAPABILITIES cap;
    RtlZeroMemory(&cap, sizeof(cap));
    if (NT_SUCCESS(ZwPowerInformation(SystemPowerCapabilities, NULL, 0U, &cap, sizeof(cap)))) {
        c->CapS3   = cap.SystemS3 ? 1U : 0U;
        c->CapS4   = cap.SystemS4 ? 1U : 0U;
        c->CapAoAc = cap.AoAc     ? 1U : 0U;
    }
}

/* ---------------------------------------------------------------- Config, guard, & diagnostics */
static VOID LoadConfigAndBootGuard(PKBTN_CTX c)
{
    HANDLE h = NULL;
    ULONG v = 0, running = 0, trips = 0;

    KbtnDefaultCfg(&c->Cfg);
    if (!RegOpenParams(KEY_READ | KEY_WRITE, &h)) {
        return;
    }

    if (RegReadDword(h, L"Mode", &v))         { c->Cfg.Mode = v; }
    if (RegReadDword(h, L"SleepMode", &v))    { c->Cfg.SleepMode = v; }
    if (RegReadDword(h, L"TorchMa", &v))      { c->Cfg.TorchMa = v; }
    if (RegReadDword(h, L"TorchMaxSec", &v))  { c->Cfg.TorchMaxSec = v; }
    if (RegReadDword(h, L"DblClickMs", &v))   { c->Cfg.DblClickMs = v; }
    if (RegReadDword(h, L"ShortMaxMs", &v))   { c->Cfg.ShortMaxMs = v; }
    if (RegReadDword(h, L"PwrBitMask", &v) && v != 0U)   { c->Cfg.PwrBitMask = (KBTN_U8)(v & 0xFFU); }
    if (RegReadDword(h, L"VolDnBitMask", &v) && v != 0U) { c->Cfg.VolDnBitMask = (KBTN_U8)(v & 0xFFU); }
    KbtnClampCfg(&c->Cfg);

    (void)RegReadDword(h, L"GuardRunning", &running);
    (void)RegReadDword(h, L"GuardTrips", &trips);
    if (running != 0U && c->Cfg.Mode != KBTN_MODE_DISABLED) {
        trips++;
        RegWriteDword(h, L"GuardTrips", trips);
        if (trips >= 2U) {
            c->Cfg.Mode = KBTN_MODE_DISABLED;
            RegWriteDword(h, L"Mode", KBTN_MODE_DISABLED);
        }
    }
    c->GuardTrips = trips;
    if (c->Cfg.Mode != KBTN_MODE_DISABLED) {
        RegWriteDword(h, L"GuardRunning", 1U);
    }
    ZwClose(h);
}

static VOID ClearBootGuard(BOOLEAN ResetTrips)
{
    HANDLE h = NULL;
    if (!RegOpenParams(KEY_WRITE, &h)) {
        return;
    }
    RegWriteDword(h, L"GuardRunning", 0U);
    if (ResetTrips) {
        RegWriteDword(h, L"GuardTrips", 0U);
    }
    ZwClose(h);
}

static VOID PollLiveCommands(PKBTN_CTX c)
{
    HANDLE h = NULL;
    ULONG cmd = 0, ma = 0, sm = 0;

    if (!RegOpenParams(KEY_READ | KEY_WRITE, &h)) {
        return;
    }
    if (RegReadDword(h, L"SleepMode", &sm) && (sm == KBTN_SLEEP_HID || sm == KBTN_SLEEP_LOCK)) {
        c->Core.Cfg.SleepMode = sm;
        c->Cfg.SleepMode = sm;
    }
    if (RegReadDword(h, L"TorchMa", &ma) && ma >= KBTN_TORCH_MIN_MA && ma <= KBTN_TORCH_MAX_MA) {
        c->Core.Cfg.TorchMa = ma;
        c->Cfg.TorchMa = ma;
    }
    if (RegReadDword(h, L"TorchCmd", &cmd) && cmd != KBTN_TORCH_CMD_NONE) {
        RegWriteDword(h, L"TorchCmd", KBTN_TORCH_CMD_NONE);
        (void)KbtnCoreHandleTorchCmd(&c->Core, cmd, c->Core.Cfg.TorchMa);
    }
    ZwClose(h);
}

static VOID WriteDiag(PKBTN_CTX c)
{
    HANDLE h = NULL;
    UNICODE_STRING vn;
    if (!RegOpenParams(KEY_WRITE, &h)) {
        return;
    }
    RegWriteDword(h, L"DrvVersion",       KBTN_DRV_VERSION);
    RegWriteDword(h, L"DrvState",         c->DrvState);
    RegWriteDword(h, L"ActiveMode",       c->Core.Cfg.Mode);
    RegWriteDword(h, L"ActiveSleepMode",  c->Core.Cfg.SleepMode);
    RegWriteDword(h, L"MapFail",          c->MapFail);
    RegWriteDword(h, L"GuardTrips",       c->GuardTrips);
    RegWriteDword(h, L"Ticks",            c->Core.Ticks);
    RegWriteDword(h, L"SpmiOk",           c->SpmiOk);
    RegWriteDword(h, L"SpmiErr",          c->SpmiErr);
    RegWriteDword(h, L"Mt6363Id",         c->Core.Mt6363Id);
    RegWriteDword(h, L"Mt6379Id",         c->Core.Mt6379Id);
    RegWriteDword(h, L"TopStatus",        c->Core.LastTopStatus);
    RegWriteDword(h, L"GpioDin",          c->Core.LastGpioDin);
    RegWriteDword(h, L"FledEn",           c->Core.LastFledEn);
    RegWriteDword(h, L"FledFlt",          ((ULONG)c->Core.LastFledFlt[0] << 16) |
                                          ((ULONG)c->Core.LastFledFlt[1] << 8) |
                                          (ULONG)c->Core.LastFledFlt[2]);
    RegWriteDword(h, L"DisplayState",     c->Core.DisplayState);
    RegWriteDword(h, L"CapS3",            c->CapS3);
    RegWriteDword(h, L"CapS4",            c->CapS4);
    RegWriteDword(h, L"CapAoAc",          c->CapAoAc);
    RegWriteDword(h, L"TorchOn",          c->Core.TorchOn ? 1U : 0U);
    RegWriteDword(h, L"TorchActualMa",    c->Core.TorchActualMa);
    RegWriteDword(h, L"TorchCfgMa",       c->Core.Cfg.TorchMa);
    RegWriteDword(h, L"TorchMaxSec",      c->Core.Cfg.TorchMaxSec);
    RegWriteDword(h, L"TorchToggles",     c->Core.TorchToggles);
    RegWriteDword(h, L"TorchTimeouts",    c->Core.TorchTimeouts);
    RegWriteDword(h, L"TorchFaults",      c->Core.TorchFaults);
    RegWriteDword(h, L"LastFaultReg",     c->Core.LastFaultReg);
    RegWriteDword(h, L"VolUpEvents",      c->Core.VolUpEvents);
    RegWriteDword(h, L"VolDnEvents",      c->Core.VolDnEvents);
    RegWriteDword(h, L"SleepEvents",      c->Core.SleepEvents);
    RegWriteDword(h, L"WakeEvents",       c->Core.WakeEvents);
    RegWriteDword(h, L"LongPressIgnored", c->Core.LongPressIgnored);
    RegWriteDword(h, L"HidSent",          c->Core.HidSent);
    RegWriteDword(h, L"HidErr",           c->Core.HidErr);
    RegWriteDword(h, L"EvCount",          c->Core.EvCount);

    RtlInitUnicodeString(&vn, L"Events");
    (VOID)ZwSetValueKey(h, &vn, 0U, REG_BINARY, c->Core.Ev, sizeof(c->Core.Ev));
    ZwClose(h);
}

/* ---------------------------------------------------------------- Polling Thread (10 ms) */
VOID KbtnPollThread(_In_ PVOID Context)
{
    PKBTN_CTX c = (PKBTN_CTX)Context;
    LARGE_INTEGER delay;

    PmifLockInit(c);
    KbtnCoreProbeIds(&c->Core);
    c->DrvState = (c->Core.Cfg.Mode == KBTN_MODE_PROBE_RO) ? 1U : 2U;
    c->LastDiagMs = KbtnNowMs();
    c->LastEvCount = c->Core.EvCount;
    WriteDiag(c);

    for (;;) {
        KbtnCoreSetDisplayState(&c->Core, (KBTN_U32)InterlockedCompareExchange(&c->DisplayState, 0, 0));
        KbtnCoreTick(&c->Core);

        if ((c->Core.Ticks % KBTN_CMD_POLL_TICKS) == 0U) {
            PollLiveCommands(c);
        }

        if (!c->GuardCleared && c->Core.Ticks >= KBTN_GUARD_CLEAR_TICKS) {
            c->GuardCleared = TRUE;
            ClearBootGuard(TRUE);
        }

        {
            ULONGLONG now = KbtnNowMs();
            if (c->Core.EvCount != c->LastEvCount || (now - c->LastDiagMs) >= KBTN_DIAG_EVERY_MS) {
                c->LastEvCount = c->Core.EvCount;
                c->LastDiagMs = now;
                WriteDiag(c);
            }
        }

        delay.QuadPart = -10000LL * (LONGLONG)KBTN_POLL_MS;
        if (KeWaitForSingleObject(&c->StopEvent, Executive, KernelMode, FALSE, &delay) == STATUS_SUCCESS) {
            break;
        }
    }

    KbtnCoreShutdown(&c->Core);
    ClearBootGuard(FALSE);
    WriteDiag(c);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---------------------------------------------------------------- WDF PnP / Power lifecycle */
static PUCHAR MapPa(ULONG64 Pa)
{
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)Pa;
    return (PUCHAR)MmMapIoSpaceEx(p, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
}

NTSTATUS KbtnPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PKBTN_CTX c = KbtnGetCtx(Device);
    VHF_CONFIG vcfg;
    NTSTATUS s;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    LoadConfigAndBootGuard(c);
    QuerySystemPowerCaps(c);
    InterlockedExchange(&c->DisplayState, 1);

    if (c->Cfg.Mode == KBTN_MODE_DISABLED) {
        c->DrvState = 0U;
        WriteDiag(c);
        return STATUS_SUCCESS;
    }

    c->Pmif = MapPa(PMIF_PA);
    c->Gpio = MapPa(GPIO_PA);
    c->MapFail = ((c->Pmif == NULL) ? 1U : 0U) | ((c->Gpio == NULL) ? 2U : 0U);
    if (c->MapFail != 0U) {
        c->DrvState = 9U;
        ClearBootGuard(FALSE);
        WriteDiag(c);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    VHF_CONFIG_INIT(&vcfg, WdfDeviceWdmGetDeviceObject(Device),
                    (USHORT)sizeof(gKlimtBtnHidDesc), (PUCHAR)gKlimtBtnHidDesc);
    vcfg.VhfClientContext = c;
    vcfg.VendorID         = 0x2717U;  /* Xiaomi */
    vcfg.ProductID        = 0x6991U;  /* klimt MT6991 Buttons */
    vcfg.VersionNumber    = 0x0001U;

    s = VhfCreate(&vcfg, &c->Vhf);
    if (!NT_SUCCESS(s)) {
        return s;
    }
    s = VhfStart(c->Vhf);
    if (!NT_SUCCESS(s)) {
        VhfDelete(c->Vhf, TRUE);
        c->Vhf = NULL;
        return s;
    }
    return STATUS_SUCCESS;
}

NTSTATUS KbtnReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PKBTN_CTX c = KbtnGetCtx(Device);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (c->Vhf != NULL) {
        VhfDelete(c->Vhf, TRUE);
        c->Vhf = NULL;
    }
    if (c->Pmif != NULL) {
        MmUnmapIoSpace(c->Pmif, PAGE_SIZE);
        c->Pmif = NULL;
    }
    if (c->Gpio != NULL) {
        MmUnmapIoSpace(c->Gpio, PAGE_SIZE);
        c->Gpio = NULL;
    }
    PmifLockClose(c);
    return STATUS_SUCCESS;
}

NTSTATUS KbtnD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState
    )
{
    PKBTN_CTX c = KbtnGetCtx(Device);
    KBTN_OPS ops;
    HANDLE th = NULL;
    OBJECT_ATTRIBUTES oa;
    NTSTATUS s;

    UNREFERENCED_PARAMETER(PreviousState);

    if (c->Cfg.Mode == KBTN_MODE_DISABLED || c->MapFail != 0U) {
        return STATUS_SUCCESS;
    }

    RtlZeroMemory(&ops, sizeof(ops));
    ops.Ctx             = c;
    ops.ReadVolUpGpio   = HalReadVolUpGpio;
    ops.SpmiRd          = HalSpmiRd;
    ops.SpmiWr          = HalSpmiWr;
    ops.HidSendConsumer = HalHidSendConsumer;
    ops.HidSendSysCtrl  = HalHidSendSysCtrl;
    ops.HidSendKeyboard = HalHidSendKeyboard;
    ops.GetMs           = HalGetMs;
    KbtnCoreInit(&c->Core, &ops, &c->Cfg);

    (VOID)PoRegisterPowerSettingCallback(
        WdfDeviceWdmGetDeviceObject(Device),
        &KBTN_GUID_CONSOLE_DISPLAY_STATE,
        KbtnDisplayPowerCb,
        c,
        &c->DispNotifyHandle);

    KeClearEvent(&c->StopEvent);
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    s = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, &oa, NULL, NULL, KbtnPollThread, c);
    if (!NT_SUCCESS(s)) {
        if (c->DispNotifyHandle != NULL) {
            (VOID)PoUnregisterPowerSettingCallback(c->DispNotifyHandle);
            c->DispNotifyHandle = NULL;
        }
        return s;
    }

    s = ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&c->Thread, NULL);
    if (!NT_SUCCESS(s)) {
        KeSetEvent(&c->StopEvent, IO_NO_INCREMENT, FALSE);
        ZwClose(th);
        c->Thread = NULL;
        return s;
    }
    ZwClose(th);
    return STATUS_SUCCESS;
}

NTSTATUS KbtnD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState
    )
{
    PKBTN_CTX c = KbtnGetCtx(Device);
    UNREFERENCED_PARAMETER(TargetState);

    KeSetEvent(&c->StopEvent, IO_NO_INCREMENT, FALSE);
    if (c->Thread != NULL) {
        (VOID)KeWaitForSingleObject(c->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->Thread);
        c->Thread = NULL;
    }
    if (c->DispNotifyHandle != NULL) {
        (VOID)PoUnregisterPowerSettingCallback(c->DispNotifyHandle);
        c->DispNotifyHandle = NULL;
    }
    return STATUS_SUCCESS;
}

NTSTATUS KbtnDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDFDEVICE dev;
    PKBTN_CTX c;
    NTSTATUS s;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = KbtnPrepareHardware;
    pnp.EvtDeviceReleaseHardware = KbtnReleaseHardware;
    pnp.EvtDeviceD0Entry         = KbtnD0Entry;
    pnp.EvtDeviceD0Exit          = KbtnD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, KBTN_CTX);
    s = WdfDeviceCreate(&DeviceInit, &attr, &dev);
    if (!NT_SUCCESS(s)) {
        return s;
    }

    c = KbtnGetCtx(dev);
    RtlZeroMemory(c, sizeof(*c));
    c->Device = dev;
    KeInitializeEvent(&c->StopEvent, NotificationEvent, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, KbtnDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
