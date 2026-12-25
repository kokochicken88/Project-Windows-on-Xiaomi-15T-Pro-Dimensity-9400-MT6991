// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  KlimtBat v0.1 - Windows Battery Miniclass Driver (KMDF 1.15 + battc.sys) for
  Xiaomi 15T Pro "klimt" (MediaTek MT6991 / Dimensity 9400+), pIMP project.

  Hardware facts (verified on the phone with UEFI KlimtBatDxe v0.1):
    * Fuel gauge: TI BQ28Z610 (1S cell, design 5500 mAh) at I2C 7-bit address 0x55 on i2c10.
    * i2c10 controller: MMIO base 0x13190000 (mt_i2c_regs_v3 FIFO polling, 400 kHz).
    * Clock gate: imp_iic_wrap_w 0x131B0000 (STA +0xE00, CLR +0xE04, SET +0xE08, BIT3 = impw_i2c10).
    * Upstream clock: cksys 0x10000000 (CLK_CFG +0x0C0 gate BIT23 == 0 AND FENC +0x274 BIT17 == 1).
    * Pins (diagnostic check only): GPIO101/102 MODE at 0x1002D3C0 [23:20]/[27:24] (expect 1/1).
    * Read-only w.r.t. the fuel gauge (standard 16-bit LE register reads only; never writes
      BQ28Z610 configuration or touches SPMI/PMIF, so zero contention with KlimtUsbC).

  Architecture:
    * Root-enumerated KMDF 1.15 battery miniclass driver (Hardware ID: Root\KlimtBat, Class=Battery),
      requiring zero UEFI/ACPI changes.
    * A single PASSIVE_LEVEL background thread performs all I2C10 polling (every 2 s) and updates
      a cached snapshot under a leaf KSPIN_LOCK.  All six BatteryMini* callbacks read only the
      cached snapshot under the spin lock (no blocking, safe at PASSIVE/APC/DISPATCH).
    * An IO_REMOVE_LOCK guards BatteryClassIoctl / BatteryClassSystemControl / BatteryClassStatusNotify
      against BatteryClassUnload without risking recursion deadlocks.
    * Boot guard (Parameters\GuardRunning, GuardTrips >= 3 refuses start) and Parameters\Mode
      (0 = disabled / no hardware access, 1 = strict read-only / never clears wrap clock gate,
      2 = normal [default]).
*/

#include <ntddk.h>
#include <wdf.h>
#include <wmistr.h>
#include <wmilib.h>
#include <batclass.h>

#pragma warning(disable:4201)
#pragma warning(disable:4214)

#define KB_VERSION              0x00000100UL    /* 0.1.0 */
#define KB_TAG                  0x74426C4BUL    /* 'KlBt' */

/* ---------------------------------------------------------------- hardware addresses & registers */
#define PA_CKSYS                0x10000000ULL
#define PA_GPIO                 0x1002D000ULL
#define PA_I2C10                0x13190000ULL
#define PA_WRAP_W               0x131B0000ULL

#define CKSYS_I2C_CFG           0x0C0UL
#define CKSYS_I2C_FENC          0x274UL
#define CKSYS_WEST_GATE_BIT     (1UL << 23)     /* 0 = open, 1 = gated */
#define CKSYS_WEST_FENC_BIT     (1UL << 17)     /* 1 = running */

#define WRAP_CG_STA             0xE00UL
#define WRAP_CG_CLR             0xE04UL
#define WRAP_CG_SET             0xE08UL
#define WRAP_I2C10_BIT          (1UL << 3)      /* impw_i2c10 */

#define GPIO_PIN101_102_MODE    0x3C0UL         /* [23:20]=GPIO101 SCL10, [27:24]=GPIO102 SDA10 */

/* mt_i2c_regs_v3 offsets (same verified layout as KlimtI2cLib v1.4) */
#define I2C_DATA_PORT           0x00UL
#define I2C_INTR_MASK           0x08UL
#define I2C_INTR_STAT           0x0CUL
#define I2C_CONTROL             0x10UL
#define I2C_TRANSFER_LEN        0x14UL
#define I2C_TRANSAC_LEN         0x18UL
#define I2C_DELAY_LEN           0x1CUL
#define I2C_TIMING              0x20UL
#define I2C_START               0x24UL
#define I2C_EXT_CONF            0x28UL
#define I2C_LTIMING             0x2CUL
#define I2C_HS                  0x30UL
#define I2C_IO_CONFIG           0x34UL
#define I2C_FIFO_ADDR_CLR       0x38UL
#define I2C_TRANSFER_LEN_AUX    0x44UL
#define I2C_CLOCK_DIV           0x48UL
#define I2C_SOFTRESET           0x50UL
#define I2C_SLAVE_ADDR          0x94UL
#define I2C_DEBUGSTAT           0xE4UL
#define I2C_FIFO_STAT           0xF4UL

#define I2C_INTR_COMP           (1UL << 0)
#define I2C_INTR_ACKERR         (1UL << 1)
#define I2C_INTR_HS_NACKERR     (1UL << 2)
#define I2C_CONTROL_WRRD        0x38UL          /* verified LK value on klimt */
#define I2C_CONTROL_WRRD_RS     0x3AUL          /* optional repeated-START override */
#define I2C_POLL_MAX_STEPS      2000UL          /* 2000 * 10 us = 20 ms max per transfer */

/* TI BQ28Z610 standard commands (16-bit little-endian) */
#define BQ_ADDR7                0x55U
#define BQ_CMD_TEMP             0x06U           /* 0.1 K */
#define BQ_CMD_VOLT             0x08U           /* mV */
#define BQ_CMD_BSTAT            0x0AU           /* BatteryStatus */
#define BQ_CMD_CURR             0x0CU           /* mA (signed) */
#define BQ_CMD_RM               0x10U           /* mAh */
#define BQ_CMD_FCC              0x12U           /* mAh */
#define BQ_CMD_AVGI             0x14U           /* mA (signed) */
#define BQ_CMD_TTE              0x16U           /* min */
#define BQ_CMD_TTF              0x18U           /* min */
#define BQ_CMD_CYCLE            0x2AU           /* count */
#define BQ_CMD_RSOC             0x2CU           /* % */
#define BQ_CMD_SOH              0x2EU           /* % */
#define BQ_CMD_CHGV             0x30U           /* mV */
#define BQ_CMD_CHGI             0x32U           /* mA */
#define BQ_CMD_DC               0x3CU           /* mAh */

#define BQ_STAT_DSG             0x0040U         /* 1 = discharging */
#define BQ_STAT_FC              0x0020U         /* 1 = full charged */

/* Cell constants (1S HV Li-ion, DT critical_shutdown_vbat_1s = 0x0D0C = 3340 mV) */
#define KB_DEFAULT_NOMINAL_MV   3900UL
#define KB_FALLBACK_DC_MAH      5500UL
#define KB_CRIT_MV              3340UL
#define KB_POLL_MS              2000UL
#define KB_REG_FLUSH_SEC        10UL
#define KB_GUARD_CLEAR_SEC      30UL

/* State values written to Parameters\State */
#define KB_STATE_INIT           0UL
#define KB_STATE_RUNNING        1UL
#define KB_STATE_MODE0          2UL
#define KB_STATE_NO_CLOCK       3UL
#define KB_STATE_MAP_FAIL       4UL
#define KB_STATE_GUARD_BLOCKED  5UL
#define KB_STATE_STOPPED        6UL

/* ---------------------------------------------------------------- types */
typedef struct _KB_SAMPLE {
    BOOLEAN Valid;
    USHORT  Temp01K;
    USHORT  VoltMv;
    USHORT  BattStat;
    SHORT   CurrMa;
    USHORT  RmMah;
    USHORT  FccMah;
    SHORT   AvgCurrMa;
    USHORT  TteMin;
    USHORT  TtfMin;
    USHORT  CycleCount;
    USHORT  Rsoc;
    USHORT  Soh;
    USHORT  ChgMv;
    USHORT  ChgMa;
    USHORT  DcMah;

    /* Derived Windows battery class values */
    ULONG   PowerState;
    ULONG   CapMwh;
    ULONG   FccMwh;
    ULONG   DcMwh;
    LONG    RateMw;
} KB_SAMPLE;

typedef struct _KB_DEV_CTX {
    WDFDEVICE           Device;
    PVOID               ClassHandle;
    BOOLEAN             ClassActive;
    BOOLEAN             WmiRegistered;
    IO_REMOVE_LOCK      ClassRemoveLock;
    WMILIB_CONTEXT      WmiLibContext;

    /* MMIO mappings (owned by SelfManagedIoInit/Cleanup) */
    volatile UCHAR     *Cksys;
    volatile UCHAR     *WrapW;
    volatile UCHAR     *Gpio;
    volatile UCHAR     *I2c10;

    /* Configuration */
    ULONG               Mode;
    ULONG               NominalMv;
    ULONG               UseRs;
    ULONG               GuardTrips;

    /* Protected by StateLock (leaf KSPIN_LOCK, safe <= DISPATCH_LEVEL) */
    KSPIN_LOCK          StateLock;
    ULONG               Tag;
    KB_SAMPLE           Sample;
    BOOLEAN             NotifyActive;
    BATTERY_NOTIFY      Notify;

    /* Background poll thread (PASSIVE_LEVEL only) */
    PKTHREAD            PollThread;
    KEVENT              StopEvent;
    KEVENT              WakeEvent;

    /* Diagnostics (written by poll thread, read for registry dump) */
    ULONG               State;
    ULONG               UpOk;
    ULONG               CkCfg;
    ULONG               CkFenc;
    ULONG               WrapCg;
    ULONG               PinMode;
    ULONG               I2cTim;
    ULONG               I2cLTim;
    ULONG               I2cHs;
    ULONG               I2cDiv;
    ULONG               Polls;
    ULONG               ReadOk;
    ULONG               ReadErr;
    ULONG               SanityErr;
    ULONG               Notifies;
    ULONG               LastErrCmd;
    ULONG               LastErrSt;
    ULONG               LastErrIntr;
    ULONG               LastErrFifo;
    ULONG               LastErrDbg;
    ULONG               CritDebounce;
    ULONG               ClassInitSt;
    ULONG               WmiRegSt;
} KB_DEV_CTX, *PKB_DEV_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KB_DEV_CTX, KbGetCtx)

/* ---------------------------------------------------------------- globals */
static UNICODE_STRING   gRegPath;
static WCHAR            gRegPathBuf[256];

/* ---------------------------------------------------------------- prototypes */
DRIVER_INITIALIZE                       DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD        KbEvtDeviceAdd;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT    KbEvtSelfManagedIoInit;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP KbEvtSelfManagedIoCleanup;
static EVT_WDFDEVICE_WDM_IRP_PREPROCESS       KbPreprocessDeviceControl;
static EVT_WDFDEVICE_WDM_IRP_PREPROCESS       KbPreprocessSystemControl;

/* ---------------------------------------------------------------- MMIO helpers */
static __forceinline ULONG Rd32(volatile UCHAR *Base, ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Off));
}

static __forceinline VOID Wr32(volatile UCHAR *Base, ULONG Off, ULONG Val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Off), Val);
}

static __forceinline UCHAR Rd8(volatile UCHAR *Base, ULONG Off)
{
    return READ_REGISTER_UCHAR((volatile UCHAR *)(Base + Off));
}

static __forceinline VOID Wr8(volatile UCHAR *Base, ULONG Off, UCHAR Val)
{
    WRITE_REGISTER_UCHAR((volatile UCHAR *)(Base + Off), Val);
}

static VOID KbSleepMs(ULONG Ms)
{
    LARGE_INTEGER T;

    T.QuadPart = -(LONGLONG)Ms * 10000LL;
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &T);
}

/* ---------------------------------------------------------------- registry helpers (PASSIVE) */
static NTSTATUS KbOpenParams(_Out_ PHANDLE Key)
{
    OBJECT_ATTRIBUTES Oa;
    UNICODE_STRING    Path;
    WCHAR             Buf[300];
    ULONG             Disp;

    *Key = NULL;
    if (gRegPath.Length == 0 || gRegPath.Length > sizeof(Buf) - 40) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(Buf, sizeof(Buf));
    RtlCopyMemory(Buf, gRegPath.Buffer, gRegPath.Length);
    RtlCopyMemory((PUCHAR)Buf + gRegPath.Length, L"\\Parameters", sizeof(L"\\Parameters"));
    RtlInitUnicodeString(&Path, Buf);
    InitializeObjectAttributes(&Oa, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return ZwCreateKey(Key, KEY_READ | KEY_WRITE, &Oa, 0, NULL, REG_OPTION_NON_VOLATILE, &Disp);
}

static VOID KbRegSet(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Val)
{
    UNICODE_STRING N;

    RtlInitUnicodeString(&N, Name);
    (VOID)ZwSetValueKey(Key, &N, 0, REG_DWORD, &Val, sizeof(Val));
}

static ULONG KbRegGet(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Default)
{
    UNICODE_STRING N;
    UCHAR          Buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buf;
    ULONG          Len = 0;
    ULONG          Val = Default;

    RtlInitUnicodeString(&N, Name);
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &N, KeyValuePartialInformation, Info, sizeof(Buf), &Len))) {
        return Default;
    }
    if (Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG)) {
        return Default;
    }
    RtlCopyMemory(&Val, Info->Data, sizeof(Val));
    return Val;
}

static VOID KbWriteDiag(_In_ PKB_DEV_CTX D, _In_ BOOLEAN Flush)
{
    HANDLE    Key;
    KB_SAMPLE S;
    KIRQL     OldIrql;

    if (!NT_SUCCESS(KbOpenParams(&Key))) {
        return;
    }

    KeAcquireSpinLock(&D->StateLock, &OldIrql);
    S = D->Sample;
    KeReleaseSpinLock(&D->StateLock, OldIrql);

    KbRegSet(Key, L"Version",       KB_VERSION);
    KbRegSet(Key, L"State",         D->State);
    KbRegSet(Key, L"ModeUsed",      D->Mode);
    KbRegSet(Key, L"ClassInitSt",   D->ClassInitSt);
    KbRegSet(Key, L"WmiRegSt",      D->WmiRegSt);
    KbRegSet(Key, L"UpOk",          D->UpOk);
    KbRegSet(Key, L"CkCfg",         D->CkCfg);
    KbRegSet(Key, L"CkFenc",        D->CkFenc);
    KbRegSet(Key, L"WrapCg",        D->WrapCg);
    KbRegSet(Key, L"PinMode",       D->PinMode);
    KbRegSet(Key, L"I2cTim",        D->I2cTim);
    KbRegSet(Key, L"I2cDiv",        D->I2cDiv);
    KbRegSet(Key, L"Polls",         D->Polls);
    KbRegSet(Key, L"ReadOk",        D->ReadOk);
    KbRegSet(Key, L"ReadErr",       D->ReadErr);
    KbRegSet(Key, L"SanityErr",     D->SanityErr);
    KbRegSet(Key, L"Notifies",      D->Notifies);
    KbRegSet(Key, L"LastErrCmd",    D->LastErrCmd);
    KbRegSet(Key, L"LastErrSt",     D->LastErrSt);
    KbRegSet(Key, L"LastErrIntr",   D->LastErrIntr);
    KbRegSet(Key, L"LastErrFifo",   D->LastErrFifo);
    KbRegSet(Key, L"LastErrDbg",    D->LastErrDbg);
    KbRegSet(Key, L"Valid",         S.Valid ? 1UL : 0UL);
    KbRegSet(Key, L"Rsoc",          (ULONG)S.Rsoc);
    KbRegSet(Key, L"VoltMv",        (ULONG)S.VoltMv);
    KbRegSet(Key, L"CurrMa",        (ULONG)(LONG)S.CurrMa);
    KbRegSet(Key, L"AvgCurrMa",     (ULONG)(LONG)S.AvgCurrMa);
    KbRegSet(Key, L"Temp01K",       (ULONG)S.Temp01K);
    KbRegSet(Key, L"RmMah",         (ULONG)S.RmMah);
    KbRegSet(Key, L"FccMah",        (ULONG)S.FccMah);
    KbRegSet(Key, L"DcMah",         (ULONG)S.DcMah);
    KbRegSet(Key, L"Soh",           (ULONG)S.Soh);
    KbRegSet(Key, L"CycleCount",    (ULONG)S.CycleCount);
    KbRegSet(Key, L"BattStat",      (ULONG)S.BattStat);
    KbRegSet(Key, L"ChgMv",         (ULONG)S.ChgMv);
    KbRegSet(Key, L"ChgMa",         (ULONG)S.ChgMa);
    KbRegSet(Key, L"PowerState",    S.PowerState);
    KbRegSet(Key, L"CapMwh",        S.CapMwh);
    KbRegSet(Key, L"FccMwh",        S.FccMwh);
    KbRegSet(Key, L"DcMwh",         S.DcMwh);
    KbRegSet(Key, L"RateMw",        (ULONG)S.RateMw);

    if (Flush) {
        (VOID)ZwFlushKey(Key);
    }
    ZwClose(Key);
}

/* ---------------------------------------------------------------- MMIO map/unmap */
static BOOLEAN KbMapMmio(_In_ PKB_DEV_CTX D)
{
    PHYSICAL_ADDRESS Pa;

    Pa.QuadPart = (LONGLONG)PA_CKSYS;
    D->Cksys = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_WRAP_W;
    D->WrapW = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_GPIO;
    D->Gpio  = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)PA_I2C10;
    D->I2c10 = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);

    return (D->Cksys != NULL && D->WrapW != NULL && D->Gpio != NULL && D->I2c10 != NULL) ? TRUE : FALSE;
}

static VOID KbUnmapMmio(_In_ PKB_DEV_CTX D)
{
    if (D->I2c10 != NULL) { MmUnmapIoSpace((PVOID)D->I2c10, PAGE_SIZE); D->I2c10 = NULL; }
    if (D->Gpio  != NULL) { MmUnmapIoSpace((PVOID)D->Gpio,  PAGE_SIZE); D->Gpio  = NULL; }
    if (D->WrapW != NULL) { MmUnmapIoSpace((PVOID)D->WrapW, PAGE_SIZE); D->WrapW = NULL; }
    if (D->Cksys != NULL) { MmUnmapIoSpace((PVOID)D->Cksys, PAGE_SIZE); D->Cksys = NULL; }
}

/* ---------------------------------------------------------------- MT6991 I2C10 FIFO polling */
static BOOLEAN KbI2cUpstreamOn(_In_ PKB_DEV_CTX D)
{
    ULONG Cfg, Fenc;

    if (D->Cksys == NULL) {
        return FALSE;
    }
    Cfg  = Rd32(D->Cksys, CKSYS_I2C_CFG);
    Fenc = Rd32(D->Cksys, CKSYS_I2C_FENC);
    D->CkCfg  = Cfg;
    D->CkFenc = Fenc;
    D->UpOk   = (((Cfg & CKSYS_WEST_GATE_BIT) == 0) && ((Fenc & CKSYS_WEST_FENC_BIT) != 0)) ? 1UL : 0UL;
    return (D->UpOk != 0) ? TRUE : FALSE;
}

static BOOLEAN KbI2cPrepare(_In_ PKB_DEV_CTX D)
{
    ULONG Sta, i;

    if (D->Gpio != NULL) {
        D->PinMode = Rd32(D->Gpio, GPIO_PIN101_102_MODE);
    }
    if (!KbI2cUpstreamOn(D)) {
        return FALSE;                       /* never touch wrap_w or i2c10 without upstream clock */
    }
    Sta = Rd32(D->WrapW, WRAP_CG_STA);
    if ((Sta & WRAP_I2C10_BIT) != 0 && D->Mode >= 2) {
        Wr32(D->WrapW, WRAP_CG_CLR, WRAP_I2C10_BIT);
        for (i = 0; i < 100; i++) {
            Sta = Rd32(D->WrapW, WRAP_CG_STA);
            if ((Sta & WRAP_I2C10_BIT) == 0) {
                break;
            }
            KeStallExecutionProcessor(10);
        }
    }
    D->WrapCg = Sta;
    if ((Sta & WRAP_I2C10_BIT) != 0) {
        return FALSE;
    }
    D->I2cTim  = Rd32(D->I2c10, I2C_TIMING);
    D->I2cLTim = Rd32(D->I2c10, I2C_LTIMING);
    D->I2cHs   = Rd32(D->I2c10, I2C_HS);
    D->I2cDiv  = Rd32(D->I2c10, I2C_CLOCK_DIV);
    return ((D->I2cTim & 0xFFFFUL) != 0) ? TRUE : FALSE;
}

static NTSTATUS KbI2cReadWordOnce(_In_ PKB_DEV_CTX D, _In_ UCHAR Cmd, _Out_ PUSHORT OutVal)
{
    ULONG St = 0;
    ULONG i;
    UCHAR Lo, Hi;
    ULONG Ctrl;

    *OutVal = 0;
    if (!KbI2cUpstreamOn(D)) {
        return STATUS_DEVICE_NOT_READY;
    }
    if ((Rd32(D->WrapW, WRAP_CG_STA) & WRAP_I2C10_BIT) != 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    if ((Rd32(D->I2c10, I2C_TIMING) & 0xFFFFUL) == 0) {
        return STATUS_DEVICE_NOT_READY;
    }

    Ctrl = (D->UseRs != 0) ? I2C_CONTROL_WRRD_RS : I2C_CONTROL_WRRD;

    Wr32(D->I2c10, I2C_EXT_CONF,         0x1801UL);         /* 400 kHz */
    Wr32(D->I2c10, I2C_DELAY_LEN,        2UL);
    Wr32(D->I2c10, I2C_IO_CONFIG,        3UL);              /* open-drain */
    Wr32(D->I2c10, I2C_CONTROL,          Ctrl);
    Wr32(D->I2c10, I2C_SLAVE_ADDR,       (ULONG)BQ_ADDR7 << 1);
    Wr32(D->I2c10, I2C_INTR_STAT,        I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR);
    Wr32(D->I2c10, I2C_FIFO_ADDR_CLR,    5UL);
    Wr32(D->I2c10, I2C_INTR_MASK,        Rd32(D->I2c10, I2C_INTR_MASK) & 0xFFF8UL);
    Wr32(D->I2c10, I2C_TRANSFER_LEN,     1UL);
    Wr32(D->I2c10, I2C_TRANSFER_LEN_AUX, 2UL);
    Wr32(D->I2c10, I2C_TRANSAC_LEN,      2UL);
    Wr8(D->I2c10,  I2C_DATA_PORT,        Cmd);
    Wr32(D->I2c10, I2C_START,            1UL);

    for (i = 0; i < I2C_POLL_MAX_STEPS; i++) {
        St = Rd32(D->I2c10, I2C_INTR_STAT);
        if ((St & (I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)) != 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }

    if ((St & (I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)) != I2C_INTR_COMP) {
        D->LastErrCmd  = (ULONG)Cmd;
        D->LastErrIntr = St;
        D->LastErrFifo = Rd32(D->I2c10, I2C_FIFO_STAT);
        D->LastErrDbg  = Rd32(D->I2c10, I2C_DEBUGSTAT);
        Wr32(D->I2c10, I2C_INTR_STAT, I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR);
        Wr32(D->I2c10, I2C_SOFTRESET, 1UL);
        KeStallExecutionProcessor(10);
        if ((Rd32(D->I2c10, I2C_TIMING) & 0xFFFFUL) == 0 && D->I2cTim != 0) {
            Wr32(D->I2c10, I2C_CLOCK_DIV, D->I2cDiv);
            Wr32(D->I2c10, I2C_TIMING,    D->I2cTim);
            Wr32(D->I2c10, I2C_LTIMING,   D->I2cLTim);
            Wr32(D->I2c10, I2C_HS,        D->I2cHs);
        }
        if ((St & (I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)) != 0) {
            D->LastErrSt = (ULONG)STATUS_IO_DEVICE_ERROR;
            return STATUS_IO_DEVICE_ERROR;
        }
        D->LastErrSt = (ULONG)STATUS_IO_TIMEOUT;
        return STATUS_IO_TIMEOUT;
    }

    Wr32(D->I2c10, I2C_INTR_STAT, I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR);
    Lo = Rd8(D->I2c10, I2C_DATA_PORT);
    Hi = Rd8(D->I2c10, I2C_DATA_PORT);
    *OutVal = (USHORT)((USHORT)Lo | ((USHORT)Hi << 8));
    return STATUS_SUCCESS;
}

static NTSTATUS KbBqRead16(_In_ PKB_DEV_CTX D, _In_ UCHAR Cmd, _Out_ PUSHORT OutVal)
{
    NTSTATUS St;

    St = KbI2cReadWordOnce(D, Cmd, OutVal);
    if (!NT_SUCCESS(St) && St != STATUS_DEVICE_NOT_READY) {
        KbSleepMs(5);
        St = KbI2cReadWordOnce(D, Cmd, OutVal);
    }
    return St;
}

/* ---------------------------------------------------------------- BQ28Z610 sampling & unit mapping */
static BOOLEAN KbSampleOnce(_In_ PKB_DEV_CTX D, _Out_ KB_SAMPLE *Out)
{
    static const UCHAR Cmds[] = {
        BQ_CMD_TEMP, BQ_CMD_VOLT, BQ_CMD_BSTAT, BQ_CMD_CURR,
        BQ_CMD_RM,   BQ_CMD_FCC,  BQ_CMD_AVGI,  BQ_CMD_TTE,
        BQ_CMD_TTF,  BQ_CMD_CYCLE,BQ_CMD_RSOC,  BQ_CMD_SOH,
        BQ_CMD_CHGV, BQ_CMD_CHGI, BQ_CMD_DC
    };
    USHORT  V[15];
    SIZE_T  i;
    ULONG   DcMah, FccMah, RmMah;
    ULONG   DcMwh, FccMwh, CapMwh;
    ULONG   PowerState;
    LONG    CurrMa, AvgMa, RateMw;
    BOOLEAN Sane;

    C_ASSERT(ARRAYSIZE(Cmds) == ARRAYSIZE(V));
    RtlZeroMemory(Out, sizeof(*Out));
    for (i = 0; i < ARRAYSIZE(Cmds); i++) {
        if (!NT_SUCCESS(KbBqRead16(D, Cmds[i], &V[i]))) {
            D->ReadErr++;
            return FALSE;
        }
    }

    /* Sanity check: 2.5 V..4.7 V, RSOC 0..100 %, temp -40..+100 C (2332..3732 0.1K), FCC <= 20 Ah */
    Sane = (V[1] >= 2500 && V[1] <= 4700 &&
            V[10] <= 100 &&
            V[0] >= 2332 && V[0] <= 3732 &&
            V[5] <= 20000 && V[14] <= 20000) ? TRUE : FALSE;
    if (!Sane) {
        D->SanityErr++;
        return FALSE;
    }

    Out->Valid      = TRUE;
    Out->Temp01K    = V[0];
    Out->VoltMv     = V[1];
    Out->BattStat   = V[2];
    Out->CurrMa     = (SHORT)V[3];
    Out->RmMah      = V[4];
    Out->FccMah     = V[5];
    Out->AvgCurrMa  = (SHORT)V[6];
    Out->TteMin     = V[7];
    Out->TtfMin     = V[8];
    Out->CycleCount = V[9];
    Out->Rsoc       = V[10];
    Out->Soh        = V[11];
    Out->ChgMv      = V[12];
    Out->ChgMa      = V[13];
    Out->DcMah      = V[14];

    DcMah  = (Out->DcMah  != 0) ? (ULONG)Out->DcMah  : KB_FALLBACK_DC_MAH;
    FccMah = (Out->FccMah != 0) ? (ULONG)Out->FccMah : DcMah;
    RmMah  = (ULONG)Out->RmMah;
    if (RmMah > FccMah) {
        RmMah = FccMah;
    }

    DcMwh  = (ULONG)(((ULONGLONG)DcMah  * (ULONGLONG)D->NominalMv) / 1000ULL);
    FccMwh = (ULONG)(((ULONGLONG)FccMah * (ULONGLONG)D->NominalMv) / 1000ULL);
    CapMwh = (ULONG)(((ULONGLONG)RmMah  * (ULONGLONG)D->NominalMv) / 1000ULL);
    if (CapMwh > FccMwh) {
        CapMwh = FccMwh;
    }

    CurrMa = (LONG)Out->CurrMa;
    AvgMa  = (LONG)Out->AvgCurrMa;

    /* Keep PowerState and signed RateMw strictly consistent per Windows BATTERY_STATUS rules */
    if (CurrMa > 5) {
        PowerState = BATTERY_POWER_ON_LINE | BATTERY_CHARGING;
        RateMw     = (LONG)(((LONGLONG)CurrMa * (LONGLONG)Out->VoltMv) / 1000LL);
        if (RateMw < 0) {
            RateMw = 0;
        }
    } else if (CurrMa < -5) {
        PowerState = BATTERY_DISCHARGING;
        RateMw     = (LONG)(((LONGLONG)CurrMa * (LONGLONG)Out->VoltMv) / 1000LL);
        if (RateMw > 0) {
            RateMw = 0;
        }
    } else {
        if ((Out->BattStat & BQ_STAT_DSG) == 0 || (Out->BattStat & BQ_STAT_FC) != 0) {
            PowerState = BATTERY_POWER_ON_LINE;
            RateMw     = 0;
        } else {
            PowerState = BATTERY_DISCHARGING;
            RateMw     = (AvgMa < 0) ? (LONG)(((LONGLONG)AvgMa * (LONGLONG)Out->VoltMv) / 1000LL) : 0;
            if (RateMw > 0) {
                RateMw = 0;
            }
        }
    }

    /* Require 3 consecutive samples before asserting BATTERY_CRITICAL */
    if ((PowerState & BATTERY_DISCHARGING) != 0 &&
        (ULONG)Out->VoltMv <= KB_CRIT_MV && (ULONG)Out->Rsoc <= 3UL) {
        if (D->CritDebounce < 3UL) {
            D->CritDebounce++;
        }
        if (D->CritDebounce >= 3UL) {
            PowerState |= BATTERY_CRITICAL;
        }
    } else {
        D->CritDebounce = 0;
    }

    Out->PowerState = PowerState;
    Out->CapMwh     = CapMwh;
    Out->FccMwh     = FccMwh;
    Out->DcMwh      = DcMwh;
    Out->RateMw     = RateMw;

    D->ReadOk++;
    return TRUE;
}

/* ---------------------------------------------------------------- Battery Miniclass callbacks */
static NTSTATUS KbQueryTag(_In_ PVOID Context, _Out_ PULONG BatteryTag)
{
    PKB_DEV_CTX D = (PKB_DEV_CTX)Context;
    KIRQL       OldIrql;
    ULONG       Tag;

    if (D == NULL || BatteryTag == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&D->StateLock, &OldIrql);
    Tag = D->Tag;
    KeReleaseSpinLock(&D->StateLock, OldIrql);

    *BatteryTag = Tag;
    return (Tag != BATTERY_TAG_INVALID) ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS KbQueryInformation(
    _In_      PVOID                          Context,
    _In_      ULONG                          BatteryTag,
    _In_      BATTERY_QUERY_INFORMATION_LEVEL Level,
    _In_      LONG                           AtRate,
    _Out_opt_ PVOID                          Buffer,
    _In_      ULONG                          BufferLength,
    _Out_     PULONG                         ReturnedLength)
{
    PKB_DEV_CTX D = (PKB_DEV_CTX)Context;
    KIRQL       OldIrql;
    ULONG       Tag;
    KB_SAMPLE   S;

    BATTERY_INFORMATION     Info;
    BATTERY_REPORTING_SCALE Scale;
    ULONG                   UlongVal;
    const VOID             *Src = NULL;
    ULONG                   Len = 0;

    static const WCHAR DevName[]  = L"BQ28Z610";
    static const WCHAR MfgName[]  = L"Xiaomi / TI";
    static const WCHAR Serial[]   = L"KLIMT-1S-5500";
    static const WCHAR UniqueId[] = L"KLIMT-BQ28Z610-0";

    if (D == NULL || ReturnedLength == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    *ReturnedLength = 0;

    KeAcquireSpinLock(&D->StateLock, &OldIrql);
    Tag = D->Tag;
    S   = D->Sample;
    KeReleaseSpinLock(&D->StateLock, OldIrql);

    if (BatteryTag == BATTERY_TAG_INVALID || BatteryTag != Tag || !S.Valid) {
        return STATUS_NO_SUCH_DEVICE;
    }

    switch (Level) {
    case BatteryInformation:
        RtlZeroMemory(&Info, sizeof(Info));
        Info.Capabilities        = BATTERY_SYSTEM_BATTERY;
        Info.Technology          = 1;           /* secondary (rechargeable) */
        Info.Chemistry[0]        = 'L';
        Info.Chemistry[1]        = 'I';
        Info.Chemistry[2]        = 'O';
        Info.Chemistry[3]        = 'N';
        Info.DesignedCapacity    = S.DcMwh;
        Info.FullChargedCapacity = S.FccMwh;
        Info.DefaultAlert1       = S.DcMwh / 20;    /* 5% */
        Info.DefaultAlert2       = S.DcMwh / 10;    /* 10% */
        Info.CriticalBias        = 0;
        Info.CycleCount          = (ULONG)S.CycleCount;
        Src = &Info;
        Len = sizeof(Info);
        break;

    case BatteryGranularityInformation:
        Scale.Granularity = 4;                  /* ~1 mAh at 3.9 V */
        Scale.Capacity    = S.FccMwh;
        Src = &Scale;
        Len = sizeof(Scale);
        break;

    case BatteryTemperature:
        UlongVal = (ULONG)S.Temp01K;            /* BQ28Z610 0x06 is already 0.1 K */
        Src = &UlongVal;
        Len = sizeof(UlongVal);
        break;

    case BatteryEstimatedTime: {
        LONG DrainMw = 0;

        UlongVal = BATTERY_UNKNOWN_TIME;
        if (AtRate == (LONG)BATTERY_UNKNOWN_RATE) {
            DrainMw = 0;
        } else if (AtRate < 0) {
            DrainMw = -AtRate;
        } else if (AtRate == 0 && (S.PowerState & BATTERY_DISCHARGING) != 0 && S.RateMw < 0) {
            DrainMw = -S.RateMw;
        }
        if (DrainMw > 0) {
            ULONGLONG Sec = ((ULONGLONG)S.CapMwh * 3600ULL) / (ULONGLONG)DrainMw;
            if (Sec > 0xFFFFFFFEULL) {
                Sec = 0xFFFFFFFEULL;
            }
            UlongVal = (ULONG)Sec;
        }
        Src = &UlongVal;
        Len = sizeof(UlongVal);
        break;
    }

    case BatteryDeviceName:
        Src = DevName;
        Len = sizeof(DevName);
        break;

    case BatteryManufactureName:
        Src = MfgName;
        Len = sizeof(MfgName);
        break;

    case BatterySerialNumber:
        Src = Serial;
        Len = sizeof(Serial);
        break;

    case BatteryUniqueID:
        Src = UniqueId;
        Len = sizeof(UniqueId);
        break;

    default:
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    *ReturnedLength = Len;
    if (Buffer == NULL || BufferLength < Len) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    RtlCopyMemory(Buffer, Src, Len);
    return STATUS_SUCCESS;
}

static NTSTATUS KbSetInformation(
    _In_ PVOID                         Context,
    _In_ ULONG                         BatteryTag,
    _In_ BATTERY_SET_INFORMATION_LEVEL Level,
    _In_opt_ PVOID                     Buffer)
{
    PKB_DEV_CTX D = (PKB_DEV_CTX)Context;
    KIRQL       OldIrql;
    ULONG       Tag;

    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Buffer);

    if (D == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&D->StateLock, &OldIrql);
    Tag = D->Tag;
    KeReleaseSpinLock(&D->StateLock, OldIrql);

    if (BatteryTag == BATTERY_TAG_INVALID || BatteryTag != Tag) {
        return STATUS_NO_SUCH_DEVICE;
    }
    return STATUS_INVALID_DEVICE_REQUEST;       /* read-only gauge driver */
}

static NTSTATUS KbQueryStatus(
    _In_  PVOID           Context,
    _In_  ULONG           BatteryTag,
    _Out_ PBATTERY_STATUS BatteryStatus)
{
    PKB_DEV_CTX D = (PKB_DEV_CTX)Context;
    KIRQL       OldIrql;
    ULONG       Tag;
    KB_SAMPLE   S;

    if (D == NULL || BatteryStatus == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&D->StateLock, &OldIrql);
    Tag = D->Tag;
    S   = D->Sample;
    KeReleaseSpinLock(&D->StateLock, OldIrql);

    if (BatteryTag == BATTERY_TAG_INVALID || BatteryTag != Tag || !S.Valid) {
        return STATUS_NO_SUCH_DEVICE;
    }

    BatteryStatus->PowerState = S.PowerState;
    BatteryStatus->Capacity   = S.CapMwh;
    BatteryStatus->Voltage    = (ULONG)S.VoltMv;
    BatteryStatus->Rate       = S.RateMw;
    return STATUS_SUCCESS;
}

static BOOLEAN KbNotifyTriggeredLocked(_In_ PKB_DEV_CTX D)
{
    if (!D->NotifyActive || !D->Sample.Valid) {
        return FALSE;
    }
    if (D->Sample.PowerState != D->Notify.PowerState) {
        return TRUE;
    }
    if (D->Sample.CapMwh < D->Notify.LowCapacity || D->Sample.CapMwh > D->Notify.HighCapacity) {
        return TRUE;
    }
    return FALSE;
}

static NTSTATUS KbSetStatusNotify(
    _In_ PVOID           Context,
    _In_ ULONG           BatteryTag,
    _In_ PBATTERY_NOTIFY BatteryNotify)
{
    PKB_DEV_CTX D = (PKB_DEV_CTX)Context;
    KIRQL       OldIrql;
    ULONG       Tag;
    BOOLEAN     Immediate = FALSE;

    if (D == NULL || BatteryNotify == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&D->StateLock, &OldIrql);
    Tag = D->Tag;
    if (BatteryTag != BATTERY_TAG_INVALID && BatteryTag == Tag) {
        D->Notify       = *BatteryNotify;
        D->NotifyActive = TRUE;
        Immediate       = KbNotifyTriggeredLocked(D);
    }
    KeReleaseSpinLock(&D->StateLock, OldIrql);

    if (BatteryTag == BATTERY_TAG_INVALID || BatteryTag != Tag) {
        return STATUS_NO_SUCH_DEVICE;
    }
    if (Immediate) {
        KeSetEvent(&D->WakeEvent, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS KbDisableStatusNotify(_In_ PVOID Context)
{
    PKB_DEV_CTX D = (PKB_DEV_CTX)Context;
    KIRQL       OldIrql;

    if (D == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&D->StateLock, &OldIrql);
    D->NotifyActive = FALSE;
    KeReleaseSpinLock(&D->StateLock, OldIrql);
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- WMI callbacks */
static NTSTATUS KbWmiQueryRegInfo(
    _In_  PDEVICE_OBJECT   DeviceObject,
    _Out_ PULONG           RegFlags,
    _Out_ PUNICODE_STRING  InstanceName,
    _Out_ PUNICODE_STRING *RegistryPath,
    _Out_ PUNICODE_STRING  MofResourceName,
    _Out_ PDEVICE_OBJECT  *Pdo)
{
    WDFDEVICE Device;

    UNREFERENCED_PARAMETER(InstanceName);
    UNREFERENCED_PARAMETER(MofResourceName);

    Device    = WdfWdmDeviceGetWdfDeviceHandle(DeviceObject);
    *RegFlags = WMIREG_FLAG_INSTANCE_PDO;
    if (RegistryPath != NULL) {
        *RegistryPath = &gRegPath;
    }
    if (Pdo != NULL) {
        *Pdo = WdfDeviceWdmGetPhysicalDevice(Device);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS KbWmiQueryDataBlock(
    _Inout_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP           Irp,
    _In_    ULONG          GuidIndex,
    _In_    ULONG          InstanceIndex,
    _In_    ULONG          InstanceCount,
    _Out_opt_ PULONG       InstanceLengthArray,
    _In_    ULONG          BufferAvail,
    _Out_opt_ PUCHAR       Buffer)
{
    WDFDEVICE   Device = WdfWdmDeviceGetWdfDeviceHandle(DeviceObject);
    PKB_DEV_CTX D      = KbGetCtx(Device);
    NTSTATUS    St     = STATUS_WMI_GUID_NOT_FOUND;

    UNREFERENCED_PARAMETER(InstanceIndex);
    UNREFERENCED_PARAMETER(InstanceCount);

    if (D != NULL && D->ClassHandle != NULL) {
        St = BatteryClassQueryWmiDataBlock(
            D->ClassHandle,
            DeviceObject,
            Irp,
            GuidIndex,
            InstanceLengthArray,
            BufferAvail,
            Buffer);
    }
    if (St == STATUS_WMI_GUID_NOT_FOUND) {
        St = WmiCompleteRequest(DeviceObject, Irp, STATUS_WMI_GUID_NOT_FOUND, 0, IO_NO_INCREMENT);
    }
    return St;
}

/* ---------------------------------------------------------------- WDM IRP preprocess */
static NTSTATUS KbPreprocessDeviceControl(_In_ WDFDEVICE Device, _Inout_ PIRP Irp)
{
    PKB_DEV_CTX D  = KbGetCtx(Device);
    NTSTATUS    St = STATUS_NOT_SUPPORTED;

    if (D != NULL && NT_SUCCESS(IoAcquireRemoveLock(&D->ClassRemoveLock, Irp))) {
        if (D->ClassHandle != NULL) {
            St = BatteryClassIoctl(D->ClassHandle, Irp);
        }
        IoReleaseRemoveLock(&D->ClassRemoveLock, Irp);
    }

    if (St == STATUS_NOT_SUPPORTED) {
        IoSkipCurrentIrpStackLocation(Irp);
        St = WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
    }
    return St;
}

static NTSTATUS KbPreprocessSystemControl(_In_ WDFDEVICE Device, _Inout_ PIRP Irp)
{
    PKB_DEV_CTX            D    = KbGetCtx(Device);
    SYSCTL_IRP_DISPOSITION Disp = IrpForward;
    NTSTATUS               St   = STATUS_SUCCESS;

    if (D != NULL && NT_SUCCESS(IoAcquireRemoveLock(&D->ClassRemoveLock, Irp))) {
        if (D->ClassHandle != NULL) {
            St = BatteryClassSystemControl(
                D->ClassHandle,
                &D->WmiLibContext,
                WdfDeviceWdmGetDeviceObject(Device),
                Irp,
                &Disp);
        }
        IoReleaseRemoveLock(&D->ClassRemoveLock, Irp);
    }

    switch (Disp) {
    case IrpProcessed:
        return St;
    case IrpNotCompleted:
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return St;
    case IrpForward:
    case IrpNotWmi:
    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
    }
}

/* ---------------------------------------------------------------- background poll thread */
static VOID KbPollThread(_In_ PVOID Context)
{
    PKB_DEV_CTX   D = (PKB_DEV_CTX)Context;
    PVOID         WaitObjs[2];
    LARGE_INTEGER Timeout;
    ULONG         ElapsedMs        = 0;
    ULONG         LastFlushMs      = 0;
    BOOLEAN       GuardCleared     = FALSE;
    BOOLEAN       FirstDiagWritten = FALSE;

    WaitObjs[0] = &D->StopEvent;
    WaitObjs[1] = &D->WakeEvent;

    for (;;) {
        KB_SAMPLE Fresh;
        BOOLEAN   GotSample;
        BOOLEAN   ShouldNotify = FALSE;
        KIRQL     OldIrql;
        NTSTATUS  WaitSt;

        D->Polls++;
        GotSample = KbSampleOnce(D, &Fresh);
        if (GotSample) {
            KeAcquireSpinLock(&D->StateLock, &OldIrql);
            if (D->Tag == BATTERY_TAG_INVALID) {
                D->Tag       = 1;
                ShouldNotify = TRUE;
            }
            D->Sample = Fresh;
            if (KbNotifyTriggeredLocked(D)) {
                ShouldNotify = TRUE;
            }
            KeReleaseSpinLock(&D->StateLock, OldIrql);
        } else {
            KeAcquireSpinLock(&D->StateLock, &OldIrql);
            if (KbNotifyTriggeredLocked(D)) {
                ShouldNotify = TRUE;
            }
            KeReleaseSpinLock(&D->StateLock, OldIrql);
        }

        if (ShouldNotify && NT_SUCCESS(IoAcquireRemoveLock(&D->ClassRemoveLock, &D->StopEvent))) {
            if (D->ClassHandle != NULL) {
                (VOID)BatteryClassStatusNotify(D->ClassHandle);
                D->Notifies++;
            }
            IoReleaseRemoveLock(&D->ClassRemoveLock, &D->StopEvent);
        }

        if (!GuardCleared && ElapsedMs >= KB_GUARD_CLEAR_SEC * 1000UL) {
            HANDLE Key;
            if (NT_SUCCESS(KbOpenParams(&Key))) {
                KbRegSet(Key, L"GuardRunning", 0);
                KbRegSet(Key, L"GuardTrips",   0);
                (VOID)ZwFlushKey(Key);
                ZwClose(Key);
            }
            GuardCleared = TRUE;
        }

        if (!FirstDiagWritten || (ElapsedMs - LastFlushMs) >= KB_REG_FLUSH_SEC * 1000UL) {
            KbWriteDiag(D, FirstDiagWritten ? FALSE : TRUE);
            FirstDiagWritten = TRUE;
            LastFlushMs      = ElapsedMs;
        }

        Timeout.QuadPart = -(LONGLONG)KB_POLL_MS * 10000LL;
        WaitSt = KeWaitForMultipleObjects(2, WaitObjs, WaitAny, Executive, KernelMode, FALSE, &Timeout, NULL);
        if (WaitSt == STATUS_WAIT_0) {
            break;                              /* StopEvent signaled */
        }
        if (WaitSt == STATUS_WAIT_1) {
            KeClearEvent(&D->WakeEvent);        /* immediate notify check (with 250 ms anti-spin) */
            KbSleepMs(250);
            ElapsedMs += 250;
            continue;
        }
        ElapsedMs += KB_POLL_MS;
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID KbClearGuardRunning(VOID)
{
    HANDLE Key;

    if (NT_SUCCESS(KbOpenParams(&Key))) {
        KbRegSet(Key, L"GuardRunning", 0);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);
    }
}

/* ---------------------------------------------------------------- KMDF PnP/SelfManagedIo */
static NTSTATUS KbEvtSelfManagedIoInit(_In_ WDFDEVICE Device)
{
    PKB_DEV_CTX                D = KbGetCtx(Device);
    HANDLE                     Key;
    ULONG                      Running = 0, Trips = 0;
    BATTERY_MINIPORT_INFO_V1_1 BattInfo;
    KB_SAMPLE                  InitSample;
    OBJECT_ATTRIBUTES          Oa;
    HANDLE                     Th = NULL;
    NTSTATUS                   St;

    D->Mode      = 2;
    D->NominalMv = KB_DEFAULT_NOMINAL_MV;
    D->UseRs     = 0;
    D->State     = KB_STATE_INIT;

    if (NT_SUCCESS(KbOpenParams(&Key))) {
        D->Mode      = KbRegGet(Key, L"Mode",      2);
        D->NominalMv = KbRegGet(Key, L"NominalMv", KB_DEFAULT_NOMINAL_MV);
        D->UseRs     = KbRegGet(Key, L"UseRs",     0);
        Running      = KbRegGet(Key, L"GuardRunning", 0);
        Trips        = KbRegGet(Key, L"GuardTrips",   0);

        if (D->NominalMv < 3000UL || D->NominalMv > 4500UL) {
            D->NominalMv = KB_DEFAULT_NOMINAL_MV;
        }
        if (Running != 0) {
            Trips++;
        }
        D->GuardTrips = Trips;
        KbRegSet(Key, L"GuardTrips",   Trips);
        KbRegSet(Key, L"GuardRunning", (Trips >= 3UL) ? 0UL : 1UL);
        KbRegSet(Key, L"Version",      KB_VERSION);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);

        if (Trips >= 3UL) {
            D->State = KB_STATE_GUARD_BLOCKED;
            KbWriteDiag(D, TRUE);
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
    }

    if (D->Mode == 0) {
        D->State = KB_STATE_MODE0;
        KbClearGuardRunning();
        KbWriteDiag(D, TRUE);
        return STATUS_SUCCESS;
    }

    if (!KbMapMmio(D)) {
        D->State = KB_STATE_MAP_FAIL;
        KbUnmapMmio(D);
        KbClearGuardRunning();
        KbWriteDiag(D, TRUE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (!KbI2cPrepare(D)) {
        D->State = KB_STATE_NO_CLOCK;
        KbUnmapMmio(D);
        KbClearGuardRunning();
        KbWriteDiag(D, TRUE);
        return STATUS_DEVICE_NOT_READY;
    }

    /* Take first sample before registering with battc.sys so QueryTag/QueryStatus succeed immediately */
    if (KbSampleOnce(D, &InitSample)) {
        KIRQL OldIrql;
        KeAcquireSpinLock(&D->StateLock, &OldIrql);
        D->Sample = InitSample;
        D->Tag    = 1;
        KeReleaseSpinLock(&D->StateLock, OldIrql);
    }

    RtlZeroMemory(&BattInfo, sizeof(BattInfo));
    BattInfo.MajorVersion        = BATTERY_CLASS_MAJOR_VERSION;
    BattInfo.MinorVersion        = BATTERY_CLASS_MINOR_VERSION_1;
    BattInfo.Context             = D;
    BattInfo.QueryTag            = KbQueryTag;
    BattInfo.QueryInformation    = KbQueryInformation;
    BattInfo.SetInformation      = KbSetInformation;
    BattInfo.QueryStatus         = KbQueryStatus;
    BattInfo.SetStatusNotify     = KbSetStatusNotify;
    BattInfo.DisableStatusNotify = KbDisableStatusNotify;
    BattInfo.Pdo                 = WdfDeviceWdmGetPhysicalDevice(Device);
    BattInfo.DeviceName          = NULL;
    BattInfo.Fdo                 = WdfDeviceWdmGetDeviceObject(Device);

    St = BatteryClassInitializeDevice((PBATTERY_MINIPORT_INFO)&BattInfo, &D->ClassHandle);
    D->ClassInitSt = (ULONG)St;
    if (!NT_SUCCESS(St)) {
        IoReleaseRemoveLockAndWait(&D->ClassRemoveLock, D);
        D->ClassHandle = NULL;
        KbUnmapMmio(D);
        KbClearGuardRunning();
        KbWriteDiag(D, TRUE);
        return St;
    }
    D->ClassActive = TRUE;

    St = IoWMIRegistrationControl(WdfDeviceWdmGetDeviceObject(Device), WMIREG_ACTION_REGISTER);
    D->WmiRegSt = (ULONG)St;
    if (NT_SUCCESS(St)) {
        D->WmiRegistered = TRUE;
    }

    D->State = KB_STATE_RUNNING;

    KeClearEvent(&D->StopEvent);
    KeClearEvent(&D->WakeEvent);
    InitializeObjectAttributes(&Oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    St = PsCreateSystemThread(&Th, THREAD_ALL_ACCESS, &Oa, NULL, NULL, KbPollThread, D);
    if (NT_SUCCESS(St)) {
        St = ObReferenceObjectByHandle(Th, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&D->PollThread, NULL);
        ZwClose(Th);
        if (!NT_SUCCESS(St)) {
            D->PollThread = NULL;
        }
    }

    KbWriteDiag(D, TRUE);
    return STATUS_SUCCESS;
}

static VOID KbEvtSelfManagedIoCleanup(_In_ WDFDEVICE Device)
{
    PKB_DEV_CTX D = KbGetCtx(Device);
    HANDLE      Key;

    if (D == NULL) {
        return;
    }
    if (D->PollThread != NULL) {
        KeSetEvent(&D->StopEvent, IO_NO_INCREMENT, FALSE);
        (VOID)KeWaitForSingleObject(D->PollThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(D->PollThread);
        D->PollThread = NULL;
    }
    if (D->WmiRegistered) {
        (VOID)IoWMIRegistrationControl(WdfDeviceWdmGetDeviceObject(Device), WMIREG_ACTION_DEREGISTER);
        D->WmiRegistered = FALSE;
    }
    if (D->ClassActive) {
        IoReleaseRemoveLockAndWait(&D->ClassRemoveLock, D);
        D->ClassActive = FALSE;
        if (D->ClassHandle != NULL) {
            (VOID)BatteryClassUnload(D->ClassHandle);
            D->ClassHandle = NULL;
        }
    }
    KbUnmapMmio(D);
    D->State = KB_STATE_STOPPED;
    if (NT_SUCCESS(KbOpenParams(&Key))) {
        KbRegSet(Key, L"GuardRunning", 0);
        KbRegSet(Key, L"GuardTrips",   0);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);
    }
    KbWriteDiag(D, TRUE);
}

static NTSTATUS KbEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS PnpCb;
    WDF_OBJECT_ATTRIBUTES        Attr;
    WDFDEVICE                    Device;
    PKB_DEV_CTX                  D;
    NTSTATUS                     St;

    UNREFERENCED_PARAMETER(Driver);

    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_BATTERY);

    St = WdfDeviceInitAssignWdmIrpPreprocessCallback(
        DeviceInit, KbPreprocessDeviceControl, IRP_MJ_DEVICE_CONTROL, NULL, 0);
    if (!NT_SUCCESS(St)) {
        return St;
    }
    St = WdfDeviceInitAssignWdmIrpPreprocessCallback(
        DeviceInit, KbPreprocessSystemControl, IRP_MJ_SYSTEM_CONTROL, NULL, 0);
    if (!NT_SUCCESS(St)) {
        return St;
    }

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpCb);
    PnpCb.EvtDeviceSelfManagedIoInit    = KbEvtSelfManagedIoInit;
    PnpCb.EvtDeviceSelfManagedIoCleanup = KbEvtSelfManagedIoCleanup;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &PnpCb);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attr, KB_DEV_CTX);
    St = WdfDeviceCreate(&DeviceInit, &Attr, &Device);
    if (!NT_SUCCESS(St)) {
        return St;
    }

    D = KbGetCtx(Device);
    RtlZeroMemory(D, sizeof(*D));
    D->Device = Device;
    D->Tag    = BATTERY_TAG_INVALID;
    KeInitializeSpinLock(&D->StateLock);
    KeInitializeEvent(&D->StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&D->WakeEvent, NotificationEvent, FALSE);

    /* Initialize remove lock right at device creation so early WMI/IOCTL IRPs are always safe */
    IoInitializeRemoveLock(&D->ClassRemoveLock, KB_TAG, 0, 0);
    St = IoAcquireRemoveLock(&D->ClassRemoveLock, D);
    if (!NT_SUCCESS(St)) {
        return St;
    }

    D->WmiLibContext.GuidCount         = 0;
    D->WmiLibContext.GuidList          = NULL;
    D->WmiLibContext.QueryWmiRegInfo   = KbWmiQueryRegInfo;
    D->WmiLibContext.QueryWmiDataBlock = KbWmiQueryDataBlock;

    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    gRegPath.Buffer        = gRegPathBuf;
    gRegPath.MaximumLength = sizeof(gRegPathBuf);
    gRegPath.Length        = 0;
    if (RegistryPath != NULL && RegistryPath->Length < sizeof(gRegPathBuf)) {
        RtlCopyUnicodeString(&gRegPath, RegistryPath);
    }

    WDF_DRIVER_CONFIG_INIT(&Config, KbEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
