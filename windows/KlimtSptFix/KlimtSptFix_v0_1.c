// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtSptFix_v0_1.c - ARM64 WDM non-PnP kernel driver for Xiaomi 15T Pro (MT6991).
 *
 * Purpose:
 *   - Disarms MT6363 (SPMI SID 0x04) Self-Protection-Timer (SELFWDT reg 0x0A14 bit 0,
 *     0x41 -> 0x40), preventing spontaneous PMIC hard reboots in Windows
 *     ([pmic_check_rst] PMIC Self-Protection-Timer, POFFSTS[0xD]=0x10).
 *   - Publishes full read-only diagnostics (MT6363 SELFWDT/STRUP/VA15/VR_SDN_MODE,
 *     TOPRGU, PMIF-M-MPU) to Registry for live verification.
 *   - Synchronizes PMIF SWINF2 (0x1C01A000) via shared named event
 *     \BaseNamedObjects\KlimtPmifSw2Lock so the klimt drivers never
 *     collide on PMIF SWINF2.
 */
#include <ntddk.h>
#include "KlimtSptCore_v0_1.h"

#define KSPT_DRV_VER                0x00010000U

/* Physical bases (from the phone's live device tree) */
#define PMIF_PA                     0x1C01A000ULL
#define PMIF_SIZE                   0x1000U
#define RGU_PA                      0x1C010000ULL
#define RGU_SIZE                    0x1000U

/* PMIF Master 0 SWINF2 registers */
#define SWINF2_ACC                  0x880U
#define SWINF2_WDATA                0x884U
#define SWINF2_RDATA                0x894U
#define SWINF2_VLD_CLR              0x8A4U
#define SWINF2_STA                  0x8A8U

/* PMIF-M MPU registers (read-only snapshot, NEVER written) */
#define PMIF_MPU_CTRL               0x900U
#define PMIF_MPU_RGN_EN             0x9B0U
#define PMIF_MPU_OTHERS_EN          0xAACU
#define PMIF_MPU_RGN_EN2            0xD30U

/* TOPRGU registers (read-only snapshot, NEVER written) */
#define RGU_MODE                    0x000U
#define RGU_STA                     0x00CU
#define RGU_NONRST_REG              0x020U
#define RGU_NONRST_REG2             0x024U

#define KSPT_POLL_MS                5000U

#define REG_PARAMS_PATH L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\KlimtSptFix\\Parameters"
#define REG_STATUS_PATH L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\KlimtSptFix\\Parameters\\Status"

typedef struct _KSPT_DRV {
    PUCHAR       Pmif;
    PUCHAR       Rgu;
    PKEVENT      PmifLockEvt;
    HANDLE       PmifLockHandle;
    KEVENT       StopEvt;
    PETHREAD     WorkerObj;
    ULONG        Mode;
    ULONG        MapFail;
    ULONG        SpmiOk;
    ULONG        SpmiErr;
    ULONG        LockTimeouts;
    ULONG        GuardTrips;

    /* Read-only SoC snapshots */
    ULONG        MpuCtrl;
    ULONG        MpuRgnEn;
    ULONG        MpuRgnEn2;
    ULONG        MpuOthersEn;
    ULONG        RguMode;
    ULONG        RguSta;
    ULONG        RguNr;
    ULONG        RguNr2;

    KSPT_CORE    Core;
} KSPT_DRV;

static KSPT_DRV g;

static __forceinline ULONG R32(PUCHAR Base, ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Off));
}

static __forceinline VOID W32(PUCHAR Base, ULONG Off, ULONG Val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Off), Val);
}

static VOID SleepMs(ULONG Ms)
{
    LARGE_INTEGER due;
    due.QuadPart = -10000LL * (LONGLONG)Ms;
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &due);
}

/* ---------------------------------------------------------------- Registry helpers */
static BOOLEAN RegReadDword(PCWSTR KeyPath, PCWSTR ValName, PULONG OutVal)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING kp, vn;
    HANDLE h = NULL;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8U];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    ULONG resLen = 0U;
    NTSTATUS st;

    RtlInitUnicodeString(&kp, KeyPath);
    InitializeObjectAttributes(&oa, &kp, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwOpenKey(&h, KEY_READ, &oa);
    if (!NT_SUCCESS(st)) {
        return FALSE;
    }

    RtlInitUnicodeString(&vn, ValName);
    st = ZwQueryValueKey(h, &vn, KeyValuePartialInformation, info, sizeof(buf), &resLen);
    ZwClose(h);
    if (!NT_SUCCESS(st) || info->Type != REG_DWORD || info->DataLength < sizeof(ULONG)) {
        return FALSE;
    }
    RtlCopyMemory(OutVal, info->Data, sizeof(ULONG));
    return TRUE;
}

static HANDLE RegOpenOrCreateWrite(PCWSTR KeyPath)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING kp;
    HANDLE h = NULL;
    ULONG disp = 0U;

    RtlInitUnicodeString(&kp, KeyPath);
    InitializeObjectAttributes(&oa, &kp, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&h, KEY_SET_VALUE | KEY_CREATE_SUB_KEY, &oa, 0U, NULL,
                                REG_OPTION_NON_VOLATILE, &disp))) {
        return NULL;
    }
    return h;
}

static VOID RegSetDword(HANDLE h, PCWSTR Name, ULONG Val)
{
    UNICODE_STRING vn;
    RtlInitUnicodeString(&vn, Name);
    (VOID)ZwSetValueKey(h, &vn, 0U, REG_DWORD, &Val, sizeof(Val));
}

/* ---------------------------------------------------------------- Shared PMIF SWINF2 lock */
static BOOLEAN PmifLockInit(VOID)
{
    UNICODE_STRING name;
    if (g.PmifLockEvt != NULL) {
        return TRUE;
    }
    RtlInitUnicodeString(&name, L"\\BaseNamedObjects\\KlimtPmifSw2Lock");
    g.PmifLockEvt = IoCreateSynchronizationEvent(&name, &g.PmifLockHandle);
    return (BOOLEAN)(g.PmifLockEvt != NULL);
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
    if (!PmifLockInit()) {
        return FALSE;
    }
    to.QuadPart = -2000000LL; /* 200 ms timeout */
    if (KeWaitForSingleObject(g.PmifLockEvt, Executive, KernelMode, FALSE, &to) == STATUS_SUCCESS) {
        return TRUE;
    }
    g.LockTimeouts++;
    return FALSE;
}

static VOID PmifLockRelease(VOID)
{
    if (g.PmifLockEvt != NULL) {
        (VOID)KeSetEvent(g.PmifLockEvt, IO_NO_INCREMENT, FALSE);
    }
}

/* ---------------------------------------------------------------- SPMI HAL (PMIF SWINF2) */
static BOOLEAN SpmiWaitIdle(VOID)
{
    ULONG i;
    for (i = 0U; i < 10000U; i++) {
        if ((R32(g.Pmif, SWINF2_STA) & 0xEU) == 0U) {
            return TRUE;
        }
        KeStallExecutionProcessor(2U);
    }
    return FALSE;
}

static KSPT_BOOL HalSpmiRd(void *Ctx, KSPT_U8 Sid, KSPT_U16 Reg, KSPT_U8 *Val)
{
    ULONG i;
    KSPT_BOOL ok = KSPT_FALSE;
    UNREFERENCED_PARAMETER(Ctx);

    *Val = 0xEEU;
    if (g.Pmif == NULL) {
        return KSPT_FALSE;
    }
    if (!PmifLockAcquire()) {
        g.SpmiErr++;
        return KSPT_FALSE;
    }

    if (SpmiWaitIdle()) {
        W32(g.Pmif, SWINF2_ACC, 0xC0000000U | ((ULONG)(Sid & 0x0FU) << 24) | (ULONG)Reg);
        for (i = 0U; i < 10000U; i++) {
            if ((R32(g.Pmif, SWINF2_STA) & 0xEU) == 0xCU) {
                *Val = (KSPT_U8)(R32(g.Pmif, SWINF2_RDATA) & 0xFFU);
                W32(g.Pmif, SWINF2_VLD_CLR, 1U);
                ok = KSPT_TRUE;
                break;
            }
            KeStallExecutionProcessor(2U);
        }
        if (!ok) {
            W32(g.Pmif, SWINF2_VLD_CLR, 1U);
        }
    }
    PmifLockRelease();

    if (ok) { g.SpmiOk++; }
    else    { g.SpmiErr++; }
    return ok;
}

/*
 * Second independent layer of hardware write enforcement:
 * ONLY MT6363 (SID 0x04) reg 0x0A14, ONLY when bit 0 is 0, ONLY when Mode >= 2.
 */
static KSPT_BOOL HalSpmiWr(void *Ctx, KSPT_U8 Sid, KSPT_U16 Reg, KSPT_U8 Val)
{
    KSPT_BOOL ok = KSPT_FALSE;
    UNREFERENCED_PARAMETER(Ctx);

    if (g.Pmif == NULL || g.Mode < KSPT_MODE_DISARM) {
        return KSPT_FALSE;
    }
    if (Sid != KSPT_MT6363_SID || Reg != MT6363_REG_SELFWDT) {
        return KSPT_FALSE;
    }
    if ((Val & MT6363_SELFWDT_EN_MASK) != 0U) {
        return KSPT_FALSE;
    }
    if (!PmifLockAcquire()) {
        g.SpmiErr++;
        return KSPT_FALSE;
    }

    if (SpmiWaitIdle()) {
        W32(g.Pmif, SWINF2_WDATA, (ULONG)Val);
        W32(g.Pmif, SWINF2_ACC, 0xE0000000U | ((ULONG)(Sid & 0x0FU) << 24) | (ULONG)Reg);
        if (SpmiWaitIdle()) {
            ok = KSPT_TRUE;
        }
    }
    PmifLockRelease();

    if (ok) { g.SpmiOk++; }
    else    { g.SpmiErr++; }
    return ok;
}

/* ---------------------------------------------------------------- Telemetry publishing */
static VOID PublishStatus(VOID)
{
    HANDLE h = RegOpenOrCreateWrite(REG_STATUS_PATH);
    if (h == NULL) {
        return;
    }
    RegSetDword(h, L"Version",        KSPT_DRV_VER);
    RegSetDword(h, L"Mode",           g.Core.Mode);
    RegSetDword(h, L"Ticks",          g.Core.Ticks);
    RegSetDword(h, L"Result",         g.Core.Result);
    RegSetDword(h, L"ChipId",         g.Core.ChipId);
    RegSetDword(h, L"ChipIdOk",       (ULONG)g.Core.ChipIdOk);
    RegSetDword(h, L"WriteBlocked",   (ULONG)g.Core.WriteBlocked);
    RegSetDword(h, L"WriteAttempts",  g.Core.WriteAttempts);
    RegSetDword(h, L"DisarmCount",    g.Core.DisarmCount);
    RegSetDword(h, L"RearmSeen",      g.Core.RearmSeen);
    RegSetDword(h, L"BusErrors",      g.Core.BusErrors);
    RegSetDword(h, L"SelfWdtBefore",  (ULONG)g.Core.SelfWdtBefore);
    RegSetDword(h, L"SelfWdtAfter",   (ULONG)g.Core.SelfWdtAfter);
    RegSetDword(h, L"SelfWdtNow",     (ULONG)g.Core.SelfWdtNow);

    RegSetDword(h, L"PonSts",         (ULONG)g.Core.PonSts);
    RegSetDword(h, L"PoffSts",        (ULONG)g.Core.PoffSts);
    RegSetDword(h, L"PoffSts2",       (ULONG)g.Core.PoffSts2);
    RegSetDword(h, L"StsThrLoc",      (ULONG)g.Core.StsThrLoc);
    RegSetDword(h, L"TopStatus",      (ULONG)g.Core.TopStatus);
    RegSetDword(h, L"WdtRstb",        (ULONG)g.Core.WdtRstb);
    RegSetDword(h, L"PmrcEn0",        (ULONG)g.Core.PmrcEn0);
    RegSetDword(h, L"PmrcEn1",        (ULONG)g.Core.PmrcEn1);
    RegSetDword(h, L"VrSdnMode45",    (ULONG)g.Core.VrSdnMode45);
    RegSetDword(h, L"PwrHold",        (ULONG)g.Core.PwrHold);
    RegSetDword(h, L"BootPhase",      (ULONG)g.Core.BootPhase);
    RegSetDword(h, L"StrupCon11",     (ULONG)g.Core.StrupCon11);
    RegSetDword(h, L"StrupCon12",     (ULONG)g.Core.StrupCon12);
    RegSetDword(h, L"PscCon10",       (ULONG)g.Core.PscCon10);
    RegSetDword(h, L"LpCnt",          (ULONG)g.Core.LpCnt);
    RegSetDword(h, L"PscStat13",      (ULONG)g.Core.PscStat13);
    RegSetDword(h, L"StrupCon4",      (ULONG)g.Core.StrupCon4);
    RegSetDword(h, L"Va15Con0",       (ULONG)g.Core.Va15Con0);
    RegSetDword(h, L"Va15Con1",       (ULONG)g.Core.Va15Con1);
    RegSetDword(h, L"Va15OpEn",       (ULONG)g.Core.Va15OpEn);
    RegSetDword(h, L"Va15Vosel",      (ULONG)g.Core.Va15Vosel);

    RegSetDword(h, L"MpuCtrl",        g.MpuCtrl);
    RegSetDword(h, L"MpuRgnEn",       g.MpuRgnEn);
    RegSetDword(h, L"MpuRgnEn2",      g.MpuRgnEn2);
    RegSetDword(h, L"MpuOthersEn",    g.MpuOthersEn);
    RegSetDword(h, L"RguMode",        g.RguMode);
    RegSetDword(h, L"RguSta",         g.RguSta);
    RegSetDword(h, L"RguNr",          g.RguNr);
    RegSetDword(h, L"RguNr2",         g.RguNr2);

    RegSetDword(h, L"MapFail",        g.MapFail);
    RegSetDword(h, L"SpmiOk",         g.SpmiOk);
    RegSetDword(h, L"SpmiErr",        g.SpmiErr);
    RegSetDword(h, L"LockTimeouts",   g.LockTimeouts);
    RegSetDword(h, L"GuardTrips",     g.GuardTrips);
    ZwClose(h);
}

/* ---------------------------------------------------------------- Worker thread */
static VOID WorkerMain(PVOID Context)
{
    PHYSICAL_ADDRESS pa;
    KSPT_HAL hal;
    LARGE_INTEGER waitTo;
    ULONG retry;
    HANDLE hp;
    UNREFERENCED_PARAMETER(Context);

    /* Wait until \BaseNamedObjects is ready during early system start */
    for (retry = 0U; retry < 20U; retry++) {
        if (PmifLockInit()) {
            break;
        }
        waitTo.QuadPart = -5000000LL; /* 500 ms */
        if (KeWaitForSingleObject(&g.StopEvt, Executive, KernelMode, FALSE, &waitTo) == STATUS_SUCCESS) {
            PsTerminateSystemThread(STATUS_SUCCESS);
            return;
        }
    }

    pa.QuadPart = (LONGLONG)PMIF_PA;
    g.Pmif = (PUCHAR)MmMapIoSpaceEx(pa, PMIF_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (g.Pmif == NULL) {
        g.MapFail |= 1U;
    }

    pa.QuadPart = (LONGLONG)RGU_PA;
    g.Rgu = (PUCHAR)MmMapIoSpaceEx(pa, RGU_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    if (g.Rgu == NULL) {
        g.MapFail |= 2U;
    }

    /* Capture read-only PMIF-M-MPU & TOPRGU snapshots */
    if (g.Pmif != NULL) {
        g.MpuCtrl     = R32(g.Pmif, PMIF_MPU_CTRL);
        g.MpuRgnEn    = R32(g.Pmif, PMIF_MPU_RGN_EN);
        g.MpuRgnEn2   = R32(g.Pmif, PMIF_MPU_RGN_EN2);
        g.MpuOthersEn = R32(g.Pmif, PMIF_MPU_OTHERS_EN);
    }
    if (g.Rgu != NULL) {
        g.RguMode = R32(g.Rgu, RGU_MODE);
        g.RguSta  = R32(g.Rgu, RGU_STA);
        g.RguNr   = R32(g.Rgu, RGU_NONRST_REG);
        g.RguNr2  = R32(g.Rgu, RGU_NONRST_REG2);
    }

    hal.Ctx    = NULL;
    hal.SpmiRd = HalSpmiRd;
    hal.SpmiWr = HalSpmiWr;
    KsptCoreInit(&g.Core, &hal, g.Mode);

    if (g.Pmif != NULL) {
        KsptCoreStart(&g.Core);
    }
    PublishStatus();

    /* Clear boot crash-guard once initial probe + disarm completed safely */
    hp = RegOpenOrCreateWrite(REG_PARAMS_PATH);
    if (hp != NULL) {
        RegSetDword(hp, L"GuardRunning", 0U);
        ZwClose(hp);
    }

    for (;;) {
        waitTo.QuadPart = -10000LL * (LONGLONG)KSPT_POLL_MS;
        if (KeWaitForSingleObject(&g.StopEvt, Executive, KernelMode, FALSE, &waitTo) == STATUS_SUCCESS) {
            break;
        }
        if (g.Pmif != NULL) {
            KsptCoreTick(&g.Core);
            PublishStatus();
        }
    }

    if (g.Rgu != NULL) {
        MmUnmapIoSpace(g.Rgu, RGU_SIZE);
        g.Rgu = NULL;
    }
    if (g.Pmif != NULL) {
        MmUnmapIoSpace(g.Pmif, PMIF_SIZE);
        g.Pmif = NULL;
    }
    PmifLockClose();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID DriverUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    KeSetEvent(&g.StopEvt, IO_NO_INCREMENT, FALSE);
    if (g.WorkerObj != NULL) {
        (VOID)KeWaitForSingleObject(g.WorkerObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g.WorkerObj);
        g.WorkerObj = NULL;
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    HANDLE th = NULL;
    HANDLE hp;
    ULONG mode = KSPT_MODE_DISARM;
    ULONG guardRunning = 0U;
    ULONG guardTrips = 0U;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(RegistryPath);

    RtlZeroMemory(&g, sizeof(g));
    KeInitializeEvent(&g.StopEvt, NotificationEvent, FALSE);

    if (RegReadDword(REG_PARAMS_PATH, L"Mode", &mode)) {
        if (mode != KSPT_MODE_READONLY && mode != KSPT_MODE_DISARM) {
            mode = KSPT_MODE_DISARM;
        }
    }
    (VOID)RegReadDword(REG_PARAMS_PATH, L"GuardRunning", &guardRunning);
    (VOID)RegReadDword(REG_PARAMS_PATH, L"GuardTrips", &guardTrips);

    if (guardRunning != 0U) {
        guardTrips++;
        mode = KSPT_MODE_READONLY;
    }
    g.Mode = mode;
    g.GuardTrips = guardTrips;

    hp = RegOpenOrCreateWrite(REG_PARAMS_PATH);
    if (hp != NULL) {
        RegSetDword(hp, L"GuardRunning", 1U);
        RegSetDword(hp, L"GuardTrips", guardTrips);
        ZwClose(hp);
    }

    DriverObject->DriverUnload = DriverUnload;

    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, WorkerMain, NULL);
    if (!NT_SUCCESS(st)) {
        SleepMs(1U);
        return st;
    }

    st = ObReferenceObjectByHandle(th, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&g.WorkerObj, NULL);
    ZwClose(th);
    if (!NT_SUCCESS(st)) {
        g.WorkerObj = NULL;
        KeSetEvent(&g.StopEvt, IO_NO_INCREMENT, FALSE);
        return st;
    }

    return STATUS_SUCCESS;
}
