// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtUsbC.sys v0.3 (2026-12-25) - Type-C / OTG VBUS manager for klimt (Xiaomi 15T Pro, MT6991) under Windows.
 * v0.3 = v0.1 (2026-11-15) + the named event \BaseNamedObjects\KlimtPmifSw2Lock around every PMIF SWINF2 access, the
 *   same lock KlimtBtn, KlimtSptFix and KlimtCam use. v0.1 had no lock and could collide with them.
 *   (v0.2 patched MediaTek bandwidth words into endpoint contexts afterwards. That had no effect; KlimtXhci does it.)
 *
 * Why: in Windows the xHCI (ACPI USB0, inbox usbxhci) runs, but nobody drives the Type-C side: VBUS comes from the
 * MT6379 OTG boost (SPMI SID 0xE, 0x108 bit0) through the SC858x charge pump (I2C5 @0x6E, mode 6), and only the UEFI
 * driver KlimtUsbDxe knew how to switch it. After ExitBootServices nothing turns VBUS on when a device is plugged in,
 * so mice / keyboards / sticks plugged after boot never get power.
 *
 * What: a legacy (non-PnP) kernel driver, Start=1. One system thread (PASSIVE_LEVEL):
 *   1. waits until xHCI USBCMD.RS has been 1 for 5 s (or 150 s): the cpu3 reattach agent (refresh.S v1.2) writes
 *      0x108 back 2 s after RS 0->1, and both use the PMIF SWINF2 channel - never at the same time;
 *   2. takes the state over from the hardware (0x108 bit0, TCPC role);
 *   3. runs the KlimtUsbDxe V4.4 monitor every 500 ms (attach -> OtgSet(TRUE), detach -> OtgSet(FALSE), DRP
 *      look-for-connection), a straight port of the code proven in UEFI (same registers, same order, same checks);
 *   4. every 50 ms watches USBCMD.RS: if the controller stops (RS 1->0, i.e. a reset is coming) while VBUS is on,
 *      VBUS is cut and given back 2 s after RS=1 again (the vb3-proven fix: a reset with a device attached kills
 *      the USB2 path until replug); if a sink stays attached 6 s without any PORTSC.CCS, VBUS is cycled once
 *      (at most twice per attach).
 * Only these addresses are mapped: PMIF 0x1C01A000, GPIO 0x1002D000 (GPIO93), CKSYS 0x10000000 (read only),
 * I2C5 0x120A0000, its clock gate 0x120C0000, xHCI 0x16700000 (read only).
 * Parameters (HKLM\SYSTEM\CurrentControlSet\Services\KlimtUsbC\Parameters):
 *   Mode (REG_DWORD, optional): 0 = do nothing, 1 = monitor only (no write at all), 2 = full (default).
 *   Diagnostics are written there every 2 s (decode_klimtusbc_v0_3.ps1 explains them).
 */
#include <ntddk.h>

#define KUC_VERSION         0x00000003          /* 0.3 */

/* ---- physical addresses ---- */
#define PMIF_PA             0x1C01A000ULL
#define GPIO_PA             0x1002D000ULL
#define CKSYS_PA            0x10000000ULL
#define I2C5_PA             0x120A0000ULL
#define I2C5CG_PA           0x120C0000ULL
#define XHCI_PA             0x16700000ULL

/* PMIF SWINF2 */
#define SWINF2_ACC          0x880
#define SWINF2_WDATA        0x884
#define SWINF2_RDATA        0x894
#define SWINF2_VLD_CLR      0x8A4
#define SWINF2_STA          0x8A8
#define MT6379_SID          0xEu

/* TCPC (MT6379) */
#define TCPC_ROLE           0x41A
#define TCPC_CC_STATUS      0x41D
#define TCPC_PWR_STATUS     0x41E
#define TCPC_CONTROL        0x419
#define TCPC_PWR_CTRL       0x41C
#define TCPC_COMMAND        0x423
#define TCPC_BASE_VOLT      0x470
#define ROLE_DRP            0x4A
#define CMD_LOOK4CONN       0x99
#define CC_L4C              0x20
#define CC_RESULT_RD        0x10
#define PWR_VBUS_PRESENT    0x04
#define PCTL_VMON_DIS       0x40
#define MT6379_BMCIO        0x490
#define MT6379_491          0x491

/* MT6379 charger */
#define OTG_KEY             0x07
#define OTG_135             0x135
#define OTG_EN              0x108
#define CHG_CTRL_114        0x114
#define CHG_HZ              0x40
#define CHG_BUCK_EN         0x20
#define CHG_EN_BIT          0x10
#define UUG_FULLON          0x08
#define OTG_VSEL            0x11C
#define OTG_VSEL_5V0        0x1A
#define OTG_CSEL            0x11E

/* SC858x charge pump on I2C5 */
#define CP_ADDR             0x6E
#define CP_REG_ID           0x6E
#define CP_ID               0x85
#define CP_REG_CTRL         0x0B
#define CP_ACDRV_USBGATE    0x28
#define CP_REG_MODE         0x0E
#define CP_MODE_OTG         6
#define CP_REG_40           0x40
#define CP_REG_42           0x42
#define CP_REG_7C           0x7C
#define CP_REG_UCP          0x07
#define CP_UCP_DIS          0x80
#define CP_REG_SSTO         0x0D
#define CP_SSTO_MASK        0x78

/* GPIO93 = OVP switch (low = on) */
#define OVP_BIT             (1u << (93 % 32))
#define OVP_DIR             (0x000 + 0x10 * (93 / 32))
#define OVP_DOUT            (0x100 + 0x10 * (93 / 32))
#define OVP_MODE            (0x300 + 0x10 * (93 / 8))
#define OVP_MODE_SHIFT      ((93 % 8) * 4)

/* CKSYS upstream of I2C east (read only check before touching the I2C5 clock gate) */
#define CKSYS_I2C_CFG       0xC0
#define CKSYS_FENC_STA      0x274
#define UP_GATE_BIT         (1u << 15)
#define UP_FENC_BIT         (1u << 18)

/* I2C (MediaTek) */
#define I2C_DATA_PORT       0x00
#define I2C_INTR_MASK       0x08
#define I2C_INTR_STAT       0x0C
#define I2C_CONTROL         0x10
#define I2C_TRANSFER_LEN    0x14
#define I2C_TRANSAC_LEN     0x18
#define I2C_DELAY_LEN       0x1C
#define I2C_TIMING          0x20
#define I2C_START           0x24
#define I2C_EXT_CONF        0x28
#define I2C_IO_CONFIG       0x34
#define I2C_FIFO_ADDR_CLR   0x38
#define I2C_TRANSFER_LEN_AUX 0x44
#define I2C_SOFTRESET       0x50
#define I2C_SLAVE_ADDR      0x94
#define INTR_COMP           0x1u
#define INTR_ACKERR         0x2u
#define INTR_HS_NACKERR     0x4u
#define CG_STA              0xE00
#define CG_CLR              0xE04
#define CG_BIT              0x1u

/* xHCI */
#define USBCMD_RS           0x1u
#define PORTSC_CCS          0x1u

/* timing */
#define SUBTICK_MS          50
#define SUBTICKS_PER_TICK   10                  /* monitor tick = 500 ms */
#define WAIT_RS_STABLE_MS   5000
#define WAIT_MAX_MS         150000
#define GATE_RESTORE_MS     2000
#define GATE_MAX_MS         120000
#define NOCCS_TICKS         12                  /* 6 s */
#define NOCCS_MAX_CYCLES    2
#define HOLD_TICKS          20                  /* 10 s */
#define RESTORE_TRY_MAX     20
#define DIAG_EVERY_TICKS    4                   /* 2 s */

/* events (Ev ring: code << 24 | data) */
#define EV_START            1
#define EV_WAITDONE         2
#define EV_ADOPT            3
#define EV_OTGON            4
#define EV_OTGFAIL          5
#define EV_OTGOFF           6
#define EV_DETACH           7
#define EV_ATTACH           8
#define EV_DRP              9
#define EV_GATECUT          10
#define EV_GATEBACK         11
#define EV_VCYCLE           12
#define EV_HOLDEND          13
#define EV_SPMILOST         14
#define EV_CCS              15
#define EV_CP               16
#define EV_MODE             17
#define EV_N                32

typedef struct _KUC {
    PUCHAR      Pmif, Gpio, Cksys, I2c, I2cCg, Xhci;
    ULONG       XhciOp, MaxPorts;
    ULONG       Mode;
    UNICODE_STRING ParamPath;
    WCHAR       ParamBuf[260];
    HANDLE      Thread;
    PVOID       ThreadObj;
    HANDLE      PmifLockHandle;                 /* v0.3 */
    PKEVENT     PmifLockEvt;
    volatile LONG Stop;
    /* state (names as in KlimtUsbDxe V4.4) */
    BOOLEAN     Source, UseDrp, OtgOn, OtgFailed, OtgOffPending, VendorInit, CpOk, UugSet, OvpSaved;
    BOOLEAN     Cp0bSaved, Cp0eSaved, CpInitSaved, CpUcpSaved, Valid108, Changed135;
    UCHAR       Cp0bOrig, Cp0eOrig, Cp40Orig, Cp42Orig, Cp7cOrig, Cp07Orig, Cp0dOrig;
    UCHAR       Saved41c, Saved114, Saved490, Saved108, Saved135;
    ULONG       OvpMode, OvpDir, OvpDout;
    ULONG       Hold, RestoreTries, SpmiBadTicks;
    /* v0.1 Windows additions */
    BOOLEAN     GateCut, PrevRs;
    ULONG       GateRsMs, GateMs, NoCcsTicks, NoCcsCycles;
    /* diagnostics */
    ULONG       State;                          /* 0 init, 1 waiting for xHCI, 2 running, 3 monitor only, 9 stopped (map fail) */
    ULONG       WaitReason, WaitMs, Ticks, SpmiErr, SpmiOk, I2cErr;
    ULONG       OtgOnCount, OtgOffCount, AttachCount, DetachCount, GateCuts, GateBacks, VCycles, RsEdges;
    ULONG       LastCc, LastPw, LastRole, Last108, LastCmd, LastPs[2], CpId, CpUp, MapFail;
    ULONG       EvCount, Ev[EV_N];
} KUC;

static KUC g;

/* ---------------------------------------------------------------- basic I/O */
static ULONG R32(PUCHAR b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static VOID W32(PUCHAR b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }
static VOID UsWait(ULONG us) { KeStallExecutionProcessor(us); }
static VOID MsSleep(ULONG ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -(LONGLONG)ms * 10000;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

static VOID Ev(ULONG code, ULONG data)
{
    g.Ev[g.EvCount % EV_N] = (code << 24) | (data & 0x00FFFFFF);
    g.EvCount++;
}

static BOOLEAN Writes(VOID) { return (BOOLEAN)(g.Mode >= 2); }

/* ---------------------------------------------------------------- SPMI (PMIF SWINF2, shared with other klimt drivers) */
static VOID PmifLockInit(VOID)
{
    UNICODE_STRING name;
    if (g.PmifLockEvt != NULL) {
        return;
    }
    RtlInitUnicodeString(&name, L"\\BaseNamedObjects\\KlimtPmifSw2Lock");
    g.PmifLockEvt = IoCreateSynchronizationEvent(&name, &g.PmifLockHandle);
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
    if (g.PmifLockEvt == NULL) {
        PmifLockInit();
    }
    if (g.PmifLockEvt == NULL) {
        return FALSE;
    }
    to.QuadPart = -2000000LL;                   /* 200 ms */
    return (BOOLEAN)(KeWaitForSingleObject(g.PmifLockEvt, Executive, KernelMode, FALSE, &to) == STATUS_SUCCESS);
}

static VOID PmifLockRelease(BOOLEAN held)
{
    if (held && g.PmifLockEvt != NULL) {
        (VOID)KeSetEvent(g.PmifLockEvt, IO_NO_INCREMENT, FALSE);
    }
}

static BOOLEAN SpmiWaitIdle(VOID)
{
    ULONG i;
    for (i = 0; i < 10000; i++) {
        if ((R32(g.Pmif, SWINF2_STA) & 0xE) == 0) {
            return TRUE;
        }
        UsWait(2);
    }
    return FALSE;
}

/* returns FALSE on timeout; *v is only meaningful on TRUE (never use 0xEE for decisions) */
static BOOLEAN SpmiRdRaw(USHORT a, PUCHAR v)
{
    ULONG i;
    *v = 0xEE;
    if (!SpmiWaitIdle()) {
        g.SpmiErr++;
        return FALSE;
    }
    W32(g.Pmif, SWINF2_ACC, 0xC0000000u | (MT6379_SID << 24) | a);
    for (i = 0; i < 10000; i++) {
        if ((R32(g.Pmif, SWINF2_STA) & 0xE) == 0xC) {
            *v = (UCHAR)(R32(g.Pmif, SWINF2_RDATA) & 0xFF);
            W32(g.Pmif, SWINF2_VLD_CLR, 1);
            g.SpmiOk++;
            return TRUE;
        }
        UsWait(2);
    }
    W32(g.Pmif, SWINF2_VLD_CLR, 1);
    g.SpmiErr++;
    return FALSE;
}

static BOOLEAN SpmiWrRaw(USHORT a, UCHAR v)
{
    if (!Writes()) {
        return FALSE;
    }
    if (!SpmiWaitIdle()) {
        g.SpmiErr++;
        return FALSE;
    }
    W32(g.Pmif, SWINF2_WDATA, v);
    W32(g.Pmif, SWINF2_ACC, 0xE0000000u | (MT6379_SID << 24) | a);
    if (!SpmiWaitIdle()) {
        g.SpmiErr++;
        return FALSE;
    }
    return TRUE;
}

static BOOLEAN SpmiRd(USHORT a, PUCHAR v)
{
    BOOLEAN held = PmifLockAcquire();
    BOOLEAN ok = SpmiRdRaw(a, v);
    PmifLockRelease(held);
    return ok;
}

static BOOLEAN SpmiWr(USHORT a, UCHAR v)
{
    BOOLEAN held, ok;
    if (!Writes()) {
        return FALSE;
    }
    held = PmifLockAcquire();
    ok = SpmiWrRaw(a, v);
    PmifLockRelease(held);
    return ok;
}

static BOOLEAN SpmiRmw(USHORT a, UCHAR mask, UCHAR val)
{
    UCHAR v = 0;
    BOOLEAN held = PmifLockAcquire(), ok = FALSE;
    if (SpmiRdRaw(a, &v)) {
        ok = SpmiWrRaw(a, (UCHAR)((v & (UCHAR)~mask) | (val & mask)));
    }
    PmifLockRelease(held);
    return ok;
}

static ULONG VbusMv(VOID)
{
    UCHAR h, l;
    if (!SpmiRd(TCPC_BASE_VOLT + 1, &h) || !SpmiRd(TCPC_BASE_VOLT, &l)) {
        return 0;
    }
    return ((((ULONG)h << 8) | l) & 0x3FF) * 25;
}

/* ---------------------------------------------------------------- I2C5 (KlimtI2cLib v1.3 port) */
static BOOLEAN I2cAccessible(VOID)
{
    ULONG c = R32(g.Cksys, CKSYS_I2C_CFG), f = R32(g.Cksys, CKSYS_FENC_STA);
    if ((c & UP_GATE_BIT) != 0 || (f & UP_FENC_BIT) == 0) {
        return FALSE;                           /* upstream clock off: do not touch the wrap or the controller */
    }
    return (BOOLEAN)((R32(g.I2cCg, CG_STA) & CG_BIT) == 0);
}

static BOOLEAN I2cPrepare(VOID)
{
    ULONG c = R32(g.Cksys, CKSYS_I2C_CFG), f = R32(g.Cksys, CKSYS_FENC_STA), i;
    g.CpUp = ((c >> 15) & 1u) | (((f >> 18) & 1u) << 1);
    if ((c & UP_GATE_BIT) != 0 || (f & UP_FENC_BIT) == 0) {
        return FALSE;
    }
    if ((R32(g.I2cCg, CG_STA) & CG_BIT) != 0) {
        if (!Writes()) {
            return FALSE;
        }
        W32(g.I2cCg, CG_CLR, CG_BIT);
        for (i = 0; i < 100 && (R32(g.I2cCg, CG_STA) & CG_BIT) != 0; i++) {
            UsWait(10);
        }
        g.CpUp |= 4;                            /* clock gate opened by us */
    }
    if ((R32(g.I2cCg, CG_STA) & CG_BIT) != 0) {
        return FALSE;
    }
    return (BOOLEAN)((R32(g.I2c, I2C_TIMING) & 0xFFFF) != 0);
}

static BOOLEAN I2cXfer(UCHAR addr7, const UCHAR *w, ULONG wl, PUCHAR r, ULONG rl)
{
    ULONG i, st = 0;
    if (wl == 0 || wl > 8 || rl > 8 || !I2cAccessible() || (R32(g.I2c, I2C_TIMING) & 0xFFFF) == 0) {
        g.I2cErr++;
        return FALSE;
    }
    W32(g.I2c, I2C_EXT_CONF, 0x1801);
    W32(g.I2c, I2C_DELAY_LEN, 2);
    W32(g.I2c, I2C_IO_CONFIG, 3);
    W32(g.I2c, I2C_CONTROL, rl != 0 ? 0x38u : 0x28u);
    W32(g.I2c, I2C_SLAVE_ADDR, (ULONG)addr7 << 1);
    W32(g.I2c, I2C_INTR_STAT, INTR_COMP | INTR_ACKERR | INTR_HS_NACKERR);
    W32(g.I2c, I2C_FIFO_ADDR_CLR, 5);
    W32(g.I2c, I2C_INTR_MASK, R32(g.I2c, I2C_INTR_MASK) & 0xFFF8);
    W32(g.I2c, I2C_TRANSFER_LEN, wl);
    W32(g.I2c, I2C_TRANSFER_LEN_AUX, rl);
    W32(g.I2c, I2C_TRANSAC_LEN, rl != 0 ? 2u : 1u);
    for (i = 0; i < wl; i++) {
        WRITE_REGISTER_UCHAR((volatile UCHAR *)(g.I2c + I2C_DATA_PORT), w[i]);
    }
    W32(g.I2c, I2C_START, 1);
    for (i = 0; i < 10000; i++) {
        st = R32(g.I2c, I2C_INTR_STAT);
        if ((st & (INTR_ACKERR | INTR_HS_NACKERR | INTR_COMP)) != 0) {
            break;
        }
        UsWait(10);
    }
    W32(g.I2c, I2C_INTR_STAT, INTR_COMP | INTR_ACKERR | INTR_HS_NACKERR);
    if ((st & (INTR_ACKERR | INTR_HS_NACKERR)) != 0 || (st & INTR_COMP) == 0) {
        W32(g.I2c, I2C_SOFTRESET, 1);
        g.I2cErr++;
        return FALSE;
    }
    for (i = 0; i < rl; i++) {
        r[i] = READ_REGISTER_UCHAR((volatile UCHAR *)(g.I2c + I2C_DATA_PORT));
    }
    return TRUE;
}

static BOOLEAN CpRd(UCHAR reg, PUCHAR v)
{
    *v = 0xEE;
    return I2cXfer(CP_ADDR, &reg, 1, v, 1);
}

static BOOLEAN CpWr(UCHAR reg, UCHAR v)
{
    UCHAR b[2];
    if (!Writes()) {
        return FALSE;
    }
    b[0] = reg;
    b[1] = v;
    return I2cXfer(CP_ADDR, b, 2, NULL, 0);
}

static VOID CpProbe(VOID)
{
    UCHAR id = 0;
    g.CpOk = FALSE;
    if (!I2cPrepare()) {
        Ev(EV_CP, 0xF00000 | g.CpUp);
        return;
    }
    if (!CpRd(CP_REG_ID, &id)) {
        (VOID)CpRd(CP_REG_ID, &id);             /* the library soft-reset the controller: retry once */
    }
    g.CpId = id;
    g.CpOk = (BOOLEAN)(id == CP_ID);
    Ev(EV_CP, ((ULONG)g.CpOk << 8) | id);
}

/* ---------------------------------------------------------------- Type-C / OTG (KlimtUsbDxe V4.4 port) */
static BOOLEAN CcSeesRd(UCHAR cc) { return (BOOLEAN)(((cc & 3) == 2) || (((cc >> 2) & 3) == 2)); }

static ULONG PortsCcs(VOID)
{
    ULONG p, m = 0;
    for (p = 0; p < g.MaxPorts && p < 2; p++) {
        ULONG ps = R32(g.Xhci, g.XhciOp + 0x400 + 0x10 * p);
        g.LastPs[p] = ps;
        if ((ps & PORTSC_CCS) != 0) {
            m |= 1u << p;
        }
    }
    return m;
}

static VOID OvpPathOn(VOID)
{
    ULONG mode = (R32(g.Gpio, OVP_MODE) >> OVP_MODE_SHIFT) & 0xF;
    if (!g.OvpSaved) {
        g.OvpSaved = TRUE;
        g.OvpMode = mode;
        g.OvpDir = (R32(g.Gpio, OVP_DIR) & OVP_BIT) ? 1u : 0u;
        g.OvpDout = (R32(g.Gpio, OVP_DOUT) & OVP_BIT) ? 1u : 0u;
    }
    W32(g.Gpio, OVP_DOUT + 8, OVP_BIT);         /* output low (CLR) first */
    if (mode != 0) {
        W32(g.Gpio, OVP_MODE, R32(g.Gpio, OVP_MODE) & ~(0xFu << OVP_MODE_SHIFT));
    }
    W32(g.Gpio, OVP_DIR + 4, OVP_BIT);          /* direction out (SET) -> low -> OVP switch on */
    UsWait(2000);
}

static VOID OvpPathRestore(VOID)
{
    if (!g.OvpSaved) {
        return;
    }
    W32(g.Gpio, OVP_DOUT + (g.OvpDout ? 4u : 8u), OVP_BIT);
    W32(g.Gpio, OVP_DIR + (g.OvpDir ? 4u : 8u), OVP_BIT);
    if (g.OvpMode != 0) {
        W32(g.Gpio, OVP_MODE, (R32(g.Gpio, OVP_MODE) & ~(0xFu << OVP_MODE_SHIFT)) | (g.OvpMode << OVP_MODE_SHIFT));
    }
    g.OvpSaved = FALSE;
}

/* VBUS seen: TCPC VBUS_PRESENT, TCPC voltage >= 4.4 V, or a connected port */
static BOOLEAN OtgWatch(ULONG ms)
{
    ULONG t;
    UCHAR pw;
    for (t = 0; t <= ms; t += 50) {
        BOOLEAN pwOk = SpmiRd(TCPC_PWR_STATUS, &pw);
        if ((pwOk && (pw & PWR_VBUS_PRESENT) != 0) || VbusMv() >= 4400 || PortsCcs() != 0) {
            return TRUE;
        }
        MsSleep(50);
    }
    return FALSE;
}

static BOOLEAN Otg135(BOOLEAN set, BOOLEAN useFallback, UCHAR fallback)
{
    UCHAR v;
    BOOLEAN ok = SpmiWr(OTG_KEY + 0, 0x69) && SpmiWr(OTG_KEY + 1, 0x96) && SpmiWr(OTG_KEY + 2, 0x63) &&
                 SpmiWr(OTG_KEY + 3, 0x79);
    if (ok) {
        if (SpmiRd(OTG_135, &v)) {
            ok = SpmiWr(OTG_135, set ? (UCHAR)(v | 0x20) : (UCHAR)(v & (UCHAR)~0x20));
        } else if (useFallback) {
            ok = SpmiWr(OTG_135, fallback);
        } else {
            ok = FALSE;
        }
    }
    (VOID)SpmiWr(OTG_KEY, 0);                   /* always lock again */
    return ok;
}

static VOID CpOtgAndroid(VOID)
{
    UCHAR b, e;
    if (!CpRd(CP_REG_CTRL, &b) || !CpRd(CP_REG_MODE, &e)) {
        return;
    }
    if (!g.Cp0bSaved) { g.Cp0bSaved = TRUE; g.Cp0bOrig = b; }
    if (!g.Cp0eSaved) { g.Cp0eSaved = TRUE; g.Cp0eOrig = e; }
    (VOID)CpWr(CP_REG_MODE, (UCHAR)((e & 0xF0) | CP_MODE_OTG));
    (VOID)CpWr(CP_REG_CTRL, (UCHAR)(b | CP_ACDRV_USBGATE));
}

static VOID CpInitExtras(VOID)
{
    UCHAR a, b, c;
    if (!CpRd(CP_REG_40, &a) || !CpRd(CP_REG_42, &b) || !CpRd(CP_REG_7C, &c)) {
        return;
    }
    if (!g.CpInitSaved) { g.CpInitSaved = TRUE; g.Cp40Orig = a; g.Cp42Orig = b; g.Cp7cOrig = c; }
    if (CpWr(CP_REG_40, (UCHAR)(a | 0x80)) && CpWr(CP_REG_42, (UCHAR)(b | 0x02))) {
        (VOID)CpWr(CP_REG_7C, 0x01);
    }
}

static VOID CpUcpDisable(VOID)
{
    UCHAR u, d;
    if (!g.CpOk || !CpRd(CP_REG_UCP, &u) || !CpRd(CP_REG_SSTO, &d)) {
        return;
    }
    if (!g.CpUcpSaved) { g.CpUcpSaved = TRUE; g.Cp07Orig = u; g.Cp0dOrig = d; }
    (VOID)CpWr(CP_REG_UCP, (UCHAR)(u | CP_UCP_DIS));
    (VOID)CpWr(CP_REG_SSTO, (UCHAR)(d & (UCHAR)~CP_SSTO_MASK));
}

static BOOLEAN CpUcpRestore(VOID)
{
    if (g.CpUcpSaved) {
        if (CpWr(CP_REG_UCP, g.Cp07Orig) && CpWr(CP_REG_SSTO, g.Cp0dOrig)) {
            g.CpUcpSaved = FALSE;
        } else {
            return FALSE;
        }
    }
    return TRUE;
}

static BOOLEAN CpRestoreMode(VOID)
{
    if (g.Cp0eSaved) {
        if (!CpWr(CP_REG_MODE, (UCHAR)(g.Cp0eOrig & (UCHAR)~0x08))) {
            return FALSE;
        }
        g.Cp0eSaved = FALSE;
    }
    return TRUE;
}

static BOOLEAN CpRestoreRest(VOID)
{
    BOOLEAN ok = TRUE;
    if (g.Cp0bSaved) {
        if (CpWr(CP_REG_CTRL, g.Cp0bOrig)) g.Cp0bSaved = FALSE; else ok = FALSE;
    }
    if (g.CpInitSaved) {
        if (CpWr(CP_REG_7C, g.Cp7cOrig) && CpWr(CP_REG_42, g.Cp42Orig) && CpWr(CP_REG_40, g.Cp40Orig)) {
            g.CpInitSaved = FALSE;
        } else {
            ok = FALSE;
        }
    }
    return ok;
}

static BOOLEAN TcpcWeAreSource(VOID)
{
    UCHAR r, c;
    if (!SpmiRd(TCPC_ROLE, &r) || !SpmiRd(TCPC_CC_STATUS, &c)) {
        return FALSE;
    }
    if ((r & 0x40) != 0) {
        return (BOOLEAN)(((c & CC_L4C) == 0) && ((c & CC_RESULT_RD) == 0));
    }
    return (BOOLEAN)(((r & 3) == 1) || (((r >> 2) & 3) == 1));
}

static BOOLEAN TcpcSetRole(UCHAR role)
{
    UCHAR rb;
    if (!SpmiWr(TCPC_ROLE, role)) {
        return FALSE;
    }
    return (BOOLEAN)(SpmiRd(TCPC_ROLE, &rb) && rb == role);
}

static VOID TcpcNormalMode(VOID)
{
    UCHAR v;
    if (!SpmiRd(MT6379_BMCIO, &v)) {
        return;
    }
    if (v != 0x03) {
        if (g.Saved490 == 0xFF) {
            g.Saved490 = v;
        }
        (VOID)SpmiWr(MT6379_BMCIO, 0x03);
        UsWait(2000);
    }
}

static VOID TcpcVendorInit(VOID)
{
    ULONG e0 = g.SpmiErr;
    ULONG ok = 1;
    if (g.VendorInit) {
        return;
    }
    ok &= (ULONG)SpmiWr(0x4B1, 0x0A); ok &= (ULONG)SpmiWr(0x4B2, 0x00); ok &= (ULONG)SpmiWr(0x480, 0x74);
    ok &= (ULONG)SpmiWr(0x481, 0x3A); ok &= (ULONG)SpmiWr(0x482, 0x82); ok &= (ULONG)SpmiWr(0x486, 0x36);
    ok &= (ULONG)SpmiWr(0x4AC, 0x3C); ok &= (ULONG)SpmiWr(0x48C, 0x51); ok &= (ULONG)SpmiWr(0x4C8, 0xAA);
    ok &= (ULONG)SpmiRmw(0x4CA, 0x10, 0x10); ok &= (ULONG)SpmiRmw(0x006, 0x10, 0x10);
    ok &= (ULONG)SpmiRmw(TCPC_CONTROL, 0x40, 0x40); ok &= (ULONG)SpmiRmw(0x4BE, 0x40, 0x40);
    ok &= (ULONG)SpmiRmw(TCPC_PWR_CTRL, 0x08, 0x00);
    ok &= (ULONG)SpmiWr(0x4BB, 0xD8);
    ok &= (ULONG)SpmiRmw(0x48F, 0x80, 0x80); ok &= (ULONG)SpmiRmw(0x48F, 0x0F, 0x08); ok &= (ULONG)SpmiRmw(0x48F, 0x20, 0x20);
    UsWait(1000);
    g.VendorInit = (BOOLEAN)(ok != 0 && g.SpmiErr == e0);
}

static VOID DrpLook4(VOID)
{
    (VOID)SpmiRmw(MT6379_491, 0x02, 0x00);
    UsWait(50);
    (VOID)SpmiWr(TCPC_COMMAND, CMD_LOOK4CONN);
}

/* returns 0 ok, 1 HOLD (no VBUS seen yet), >= 0x10 failure code */
static ULONG OtgSet(BOOLEAN on)
{
    UCHAR v, pw;
    BOOLEAN restoreOk, wrOk;

    if (on) {
        if (!SpmiRd(TCPC_PWR_STATUS, &pw)) return 0x11;
        if ((pw & PWR_VBUS_PRESENT) != 0) return 0x12;           /* never drive against external VBUS */
        if (!TcpcWeAreSource()) return 0x13;
        if (SpmiRd(TCPC_PWR_CTRL, &v)) {
            if (g.Saved41c == 0xFF) g.Saved41c = v;
            (VOID)SpmiWr(TCPC_PWR_CTRL, (UCHAR)(v & (UCHAR)~PCTL_VMON_DIS));
        }
        if (!SpmiRd(OTG_VSEL, &v) || v != OTG_VSEL_5V0) {
            (VOID)SpmiWr(OTG_VSEL, OTG_VSEL_5V0);
        }
        if (!SpmiRd(OTG_VSEL, &v) || v != OTG_VSEL_5V0) { (VOID)OtgSet(FALSE); return 0x14; }
        if (SpmiRd(OTG_CSEL, &v)) {
            (VOID)SpmiWr(OTG_CSEL, (UCHAR)((v & (UCHAR)~0x07) | 0x03));
        }
        OvpPathOn();
        if (g.CpOk) {
            CpOtgAndroid();
        }
        if (!SpmiRd(OTG_135, &v)) { (VOID)OtgSet(FALSE); return 0x15; }
        g.Saved135 = v;
        g.Changed135 = TRUE;
        if (!Otg135(FALSE, FALSE, 0)) { (VOID)OtgSet(FALSE); return 0x16; }
        if (!SpmiRd(OTG_EN, &v)) { (VOID)OtgSet(FALSE); return 0x17; }
        g.Saved108 = v;
        g.Valid108 = TRUE;
        if (!SpmiWr(OTG_EN, (UCHAR)(v | 1))) { (VOID)OtgSet(FALSE); return 0x18; }
        g.OtgOn = TRUE;
        g.RestoreTries = 0;
        g.NoCcsTicks = 0;
        if (OtgWatch(300)) { CpUcpDisable(); Ev(EV_OTGON, 0); return 0; }
        if (SpmiRd(CHG_CTRL_114, &v)) {                          /* E1 */
            if (g.Saved114 == 0xFF) g.Saved114 = v;
            (VOID)SpmiWr(CHG_CTRL_114, (UCHAR)((v & (UCHAR)~(CHG_HZ | CHG_EN_BIT)) | CHG_BUCK_EN));
            if (OtgWatch(300)) { CpUcpDisable(); Ev(EV_OTGON, 1); return 0; }
        }
        if (SpmiRd(OTG_EN, &v)) {                                /* E2 */
            (VOID)SpmiWr(OTG_EN, (UCHAR)(v | UUG_FULLON));
            g.UugSet = TRUE;
            if (OtgWatch(300)) { CpUcpDisable(); Ev(EV_OTGON, 2); return 0; }
        }
        if (g.CpOk) {                                            /* E3 */
            CpInitExtras();
            if (OtgWatch(300)) { CpUcpDisable(); Ev(EV_OTGON, 3); return 0; }
        }
        g.Hold = HOLD_TICKS;
        return 1;
    }

    /* off: Android order - charge pump mode first, then the boost, then the rest */
    restoreOk = CpRestoreMode();
    wrOk = TRUE;
    if (SpmiRd(OTG_EN, &v)) {
        wrOk = SpmiWr(OTG_EN, (UCHAR)(v & (UCHAR)~(g.UugSet ? (1 | UUG_FULLON) : 1)));
    } else if (g.Valid108) {
        (VOID)SpmiWr(OTG_EN, (UCHAR)(g.Saved108 & (UCHAR)~1));
    } else {
        wrOk = FALSE;
    }
    if (SpmiRd(OTG_EN, &v) && (v & (g.UugSet ? (1 | UUG_FULLON) : 1)) == 0) {
        g.UugSet = FALSE;
    } else if (g.UugSet) {
        restoreOk = FALSE;
    }
    if (g.Saved114 != 0xFF) {
        if (SpmiWr(CHG_CTRL_114, g.Saved114)) g.Saved114 = 0xFF; else restoreOk = FALSE;
    }
    if (g.Saved41c != 0xFF) {
        if (SpmiWr(TCPC_PWR_CTRL, g.Saved41c)) g.Saved41c = 0xFF; else restoreOk = FALSE;
    }
    if (!CpUcpRestore()) restoreOk = FALSE;
    if (!CpRestoreRest()) restoreOk = FALSE;
    if (g.Changed135 && (g.Saved135 & 0x20) != 0) {
        if (Otg135(TRUE, TRUE, g.Saved135)) g.Changed135 = FALSE; else { wrOk = FALSE; restoreOk = FALSE; }
    } else {
        g.Changed135 = FALSE;
    }
    OvpPathRestore();
    g.Hold = 0;
    g.GateCut = FALSE;
    if (SpmiRd(OTG_EN, &v) && (v & 1) == 0) {
        g.OtgOn = FALSE;
        if (restoreOk) {
            g.OtgOffPending = FALSE;
            g.RestoreTries = 0;
            Ev(EV_OTGOFF, wrOk ? 1u : 0u);
            g.OtgOffCount++;
            return wrOk ? 0u : 0x20u;
        }
        if (++g.RestoreTries >= RESTORE_TRY_MAX) {
            g.OtgOffPending = FALSE;
            g.RestoreTries = 0;
            Ev(EV_OTGOFF, 2);
            return 0x21;
        }
        g.OtgOffPending = TRUE;
        return 0x22;
    }
    g.OtgOffPending = TRUE;
    return 0x23;
}

/* Take over what the UEFI driver left (it is not running any more). */
static VOID AdoptState(VOID)
{
    UCHAR r = 0xEE, o = 0xEE, b, e, u, d;
    BOOLEAN rOk = SpmiRd(TCPC_ROLE, &r), oOk = SpmiRd(OTG_EN, &o);

    g.LastRole = r;
    g.Last108 = o;
    g.Saved41c = g.Saved114 = g.Saved490 = 0xFF;
    if (oOk && (o & 1) != 0) {
        /* VBUS is on (UEFI OtgSet + reattach agent). Original values are unknown: restore to the values measured at
           handover / the Android defaults (CP mode 0, ACDRV/USB gate off, UCP enabled with soft-start 5). */
        g.OtgOn = TRUE;
        g.Source = TRUE;
        g.UseDrp = (BOOLEAN)(rOk && (r & 0x40) != 0);
        g.Saved108 = (UCHAR)(o & (UCHAR)~1);
        g.Valid108 = TRUE;
        g.UugSet = (BOOLEAN)((o & UUG_FULLON) != 0);
        if (g.CpOk) {
            if (CpRd(CP_REG_MODE, &e)) { g.Cp0eSaved = TRUE; g.Cp0eOrig = (UCHAR)(e & 0xF0); }
            if (CpRd(CP_REG_CTRL, &b)) { g.Cp0bSaved = TRUE; g.Cp0bOrig = (UCHAR)(b & (UCHAR)~CP_ACDRV_USBGATE); }
            if (CpRd(CP_REG_UCP, &u) && CpRd(CP_REG_SSTO, &d)) {
                g.CpUcpSaved = TRUE;
                g.Cp07Orig = (UCHAR)(u & (UCHAR)~CP_UCP_DIS);
                g.Cp0dOrig = (UCHAR)((d & (UCHAR)~CP_SSTO_MASK) | (5u << 3));
            }
        }
        Ev(EV_ADOPT, 0x10000 | ((ULONG)r << 8) | o);
    } else if (rOk && ((r & 0x40) != 0 || (r & 0x0F) == 0x05)) {
        g.Source = TRUE;
        g.UseDrp = (BOOLEAN)((r & 0x40) != 0);
        Ev(EV_ADOPT, 0x20000 | ((ULONG)r << 8) | o);
    } else {
        g.Source = FALSE;
        Ev(EV_ADOPT, 0x30000 | ((ULONG)r << 8) | o);
    }
}

/* One monitor tick (500 ms): KlimtUsbDxe V4.4 OnMonitor, HOLD shortened to 10 s, logging -> events. */
static VOID MonitorTick(VOID)
{
    UCHAR cc = 0xEE, pw = 0xEE;
    ULONG st, ccs;

    if (!SpmiRd(TCPC_CC_STATUS, &cc) || !SpmiRd(TCPC_PWR_STATUS, &pw)) {
        g.SpmiBadTicks++;
        if (g.Hold > 0) {
            if (--g.Hold == 0) { (VOID)OtgSet(FALSE); g.OtgFailed = TRUE; Ev(EV_HOLDEND, 1); }
        } else if (g.OtgOn && g.SpmiBadTicks >= 6) {
            (VOID)OtgSet(FALSE);
            g.OtgFailed = TRUE;
            Ev(EV_SPMILOST, g.SpmiBadTicks);
        }
        return;
    }
    g.SpmiBadTicks = 0;
    g.LastCc = cc;
    g.LastPw = pw;
    if (g.Mode < 2) {
        return;                                                  /* monitor only */
    }
    if (g.OtgOffPending) {
        if (OtgSet(FALSE) == 0 && g.UseDrp) {
            if (TcpcSetRole(ROLE_DRP)) {
                DrpLook4();
            }
        }
        return;
    }
    if (g.Hold > 0 && g.OtgOn && CcSeesRd(cc)) {
        if ((pw & PWR_VBUS_PRESENT) != 0 || VbusMv() >= 4400 || PortsCcs() != 0) {
            g.Hold = 0;
            CpUcpDisable();
            Ev(EV_OTGON, 4);
            return;
        }
        if (--g.Hold == 0) {
            (VOID)OtgSet(FALSE);
            g.OtgFailed = TRUE;
            Ev(EV_HOLDEND, 0);
        }
        return;
    }
    if (!g.Source) {
        if ((pw & PWR_VBUS_PRESENT) == 0 && (cc & 0xF) == 0) {   /* external VBUS gone, both CC open -> may host */
            TcpcNormalMode();
            TcpcVendorInit();
            if (!TcpcSetRole(ROLE_DRP)) {
                Ev(EV_DRP, 0xFF);
                return;
            }
            DrpLook4();
            g.Source = TRUE;
            g.UseDrp = TRUE;
            Ev(EV_DRP, ROLE_DRP);
        }
        return;
    }
    if (g.OtgFailed && !CcSeesRd(cc)) {
        g.OtgFailed = FALSE;
    }
    if (g.OtgOn && (!CcSeesRd(cc) || (g.UseDrp && (cc & (CC_L4C | CC_RESULT_RD)) != 0))) {
        g.DetachCount++;
        Ev(EV_DETACH, cc);
        g.NoCcsCycles = 0;
        if (OtgSet(FALSE) != 0) {
            return;                                              /* retried next tick (OtgOffPending) */
        }
        if (g.UseDrp && TcpcSetRole(ROLE_DRP)) {
            DrpLook4();
        }
    } else if (!g.OtgOn && !g.OtgFailed && g.UseDrp && (cc & (CC_L4C | CC_RESULT_RD)) == 0 && CcSeesRd(cc) &&
               (pw & PWR_VBUS_PRESENT) == 0) {
        g.AttachCount++;
        Ev(EV_ATTACH, 0x100 | cc);
        st = OtgSet(TRUE);
        if (st == 0) g.OtgOnCount++; else if (st != 1) Ev(EV_OTGFAIL, st);
    } else if (!g.OtgOn && g.UseDrp && (cc & (CC_L4C | 0xF)) == 0) {
        (VOID)SpmiWr(TCPC_COMMAND, CMD_LOOK4CONN);               /* resolved but open again -> toggle again */
    } else if (!g.OtgOn && !g.OtgFailed && !g.UseDrp && CcSeesRd(cc) && (pw & PWR_VBUS_PRESENT) == 0) {
        g.AttachCount++;
        Ev(EV_ATTACH, cc);
        st = OtgSet(TRUE);
        if (st == 0) g.OtgOnCount++; else if (st != 1) Ev(EV_OTGFAIL, st);
    }

    /* v0.1: sink attached and powered but no port ever connects -> cycle VBUS (at most twice per attach) */
    ccs = PortsCcs();
    if (g.OtgOn && !g.GateCut && g.Hold == 0 && g.PrevRs && CcSeesRd(cc) && ccs == 0) {
        if (++g.NoCcsTicks >= NOCCS_TICKS && g.NoCcsCycles < NOCCS_MAX_CYCLES) {
            UCHAR v;
            g.NoCcsTicks = 0;
            g.NoCcsCycles++;
            if (SpmiRd(OTG_EN, &v) && (v & 1) != 0 && SpmiWr(OTG_EN, (UCHAR)(v & (UCHAR)~1))) {
                MsSleep(1000);
                (VOID)SpmiWr(OTG_EN, v);
                g.VCycles++;
                Ev(EV_VCYCLE, g.NoCcsCycles);
            }
        }
    } else {
        g.NoCcsTicks = 0;
    }
}

/* Every 50 ms: controller stop/restart guard (the vb3 fix, done by us instead of the cpu3 agent). */
static VOID RsGuard(VOID)
{
    ULONG cmd = R32(g.Xhci, g.XhciOp);
    BOOLEAN rs = (BOOLEAN)((cmd & USBCMD_RS) != 0);
    UCHAR v;

    g.LastCmd = cmd;
    if (rs != g.PrevRs) {
        g.RsEdges++;
    }
    if (g.Mode >= 2) {
        if (g.OtgOn && !g.GateCut && g.PrevRs && !rs) {
            if (SpmiRd(OTG_EN, &v) && (v & 1) != 0 && SpmiWr(OTG_EN, (UCHAR)(v & (UCHAR)~1))) {
                g.GateCut = TRUE;
                g.GateRsMs = 0;
                g.GateMs = 0;
                g.GateCuts++;
                Ev(EV_GATECUT, cmd & 0xFFFF);
            }
        } else if (g.GateCut) {
            g.GateMs += SUBTICK_MS;
            g.GateRsMs = rs ? g.GateRsMs + SUBTICK_MS : 0;
            if (g.GateRsMs >= GATE_RESTORE_MS || g.GateMs >= GATE_MAX_MS) {
                if (SpmiRd(OTG_EN, &v) && SpmiWr(OTG_EN, (UCHAR)(v | 1))) {
                    g.GateCut = FALSE;
                    g.NoCcsTicks = 0;
                    g.GateBacks++;
                    Ev(EV_GATEBACK, g.GateMs / 100);
                }
            }
        }
    }
    g.PrevRs = rs;
}

/* ---------------------------------------------------------------- diagnostics (registry) */
static VOID PutDw(HANDLE k, PCWSTR name, ULONG v)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, name);
    (VOID)ZwSetValueKey(k, &n, 0, REG_DWORD, &v, sizeof(v));
}

static HANDLE OpenParams(VOID)
{
    OBJECT_ATTRIBUTES oa;
    HANDLE k = NULL;
    ULONG disp;
    InitializeObjectAttributes(&oa, &g.ParamPath, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&k, KEY_ALL_ACCESS, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, &disp))) {
        return NULL;
    }
    return k;
}

static VOID WriteDiag(VOID)
{
    static const PCWSTR EvNames[EV_N] = {
        L"Ev00", L"Ev01", L"Ev02", L"Ev03", L"Ev04", L"Ev05", L"Ev06", L"Ev07", L"Ev08", L"Ev09", L"Ev10",
        L"Ev11", L"Ev12", L"Ev13", L"Ev14", L"Ev15", L"Ev16", L"Ev17", L"Ev18", L"Ev19", L"Ev20", L"Ev21",
        L"Ev22", L"Ev23", L"Ev24", L"Ev25", L"Ev26", L"Ev27", L"Ev28", L"Ev29", L"Ev30", L"Ev31" };
    HANDLE k = OpenParams();
    ULONG i;
    if (k == NULL) {
        return;
    }
    PutDw(k, L"Version", KUC_VERSION);
    PutDw(k, L"ModeUsed", g.Mode);
    PutDw(k, L"State", g.State);
    PutDw(k, L"MapFail", g.MapFail);
    PutDw(k, L"WaitReason", g.WaitReason);
    PutDw(k, L"WaitMs", g.WaitMs);
    PutDw(k, L"Ticks", g.Ticks);
    PutDw(k, L"SpmiOk", g.SpmiOk);
    PutDw(k, L"SpmiErr", g.SpmiErr);
    PutDw(k, L"I2cErr", g.I2cErr);
    PutDw(k, L"CpOk", g.CpOk);
    PutDw(k, L"CpId", g.CpId);
    PutDw(k, L"CpUp", g.CpUp);
    PutDw(k, L"Source", g.Source);
    PutDw(k, L"UseDrp", g.UseDrp);
    PutDw(k, L"OtgOn", g.OtgOn);
    PutDw(k, L"OtgFailed", g.OtgFailed);
    PutDw(k, L"OtgOffPending", g.OtgOffPending);
    PutDw(k, L"GateCut", g.GateCut);
    PutDw(k, L"OtgOnCount", g.OtgOnCount);
    PutDw(k, L"OtgOffCount", g.OtgOffCount);
    PutDw(k, L"AttachCount", g.AttachCount);
    PutDw(k, L"DetachCount", g.DetachCount);
    PutDw(k, L"GateCuts", g.GateCuts);
    PutDw(k, L"GateBacks", g.GateBacks);
    PutDw(k, L"VbusCycles", g.VCycles);
    PutDw(k, L"RsEdges", g.RsEdges);
    PutDw(k, L"LastCc", g.LastCc);
    PutDw(k, L"LastPw", g.LastPw);
    PutDw(k, L"LastRole", g.LastRole);
    PutDw(k, L"Last108", g.Last108);
    PutDw(k, L"LastUsbCmd", g.LastCmd);
    PutDw(k, L"PortSc1", g.LastPs[0]);
    PutDw(k, L"PortSc2", g.LastPs[1]);
    PutDw(k, L"MaxPorts", g.MaxPorts);
    PutDw(k, L"EvCount", g.EvCount);
    for (i = 0; i < EV_N; i++) {
        PutDw(k, EvNames[i], g.Ev[i]);
    }
    ZwClose(k);
}

static ULONG ReadMode(VOID)
{
    HANDLE k = OpenParams();
    UNICODE_STRING n;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION p = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    ULONG got = 0, mode = 2;
    if (k == NULL) {
        return mode;
    }
    RtlInitUnicodeString(&n, L"Mode");
    if (NT_SUCCESS(ZwQueryValueKey(k, &n, KeyValuePartialInformation, p, sizeof(buf), &got)) &&
        p->Type == REG_DWORD && p->DataLength == sizeof(ULONG)) {
        mode = *(ULONG *)p->Data;
        if (mode > 2) {
            mode = 2;
        }
    }
    ZwClose(k);
    return mode;
}

/* ---------------------------------------------------------------- thread */
static VOID WaitForXhci(VOID)
{
    ULONG ms = 0, rsMs = 0;
    g.State = 1;
    while (g.Stop == 0) {
        BOOLEAN rs = (BOOLEAN)((R32(g.Xhci, g.XhciOp) & USBCMD_RS) != 0);
        rsMs = rs ? rsMs + 100 : 0;
        if (rsMs >= WAIT_RS_STABLE_MS) { g.WaitReason = 1; break; }
        if (ms >= WAIT_MAX_MS) { g.WaitReason = 2; break; }
        if ((ms % 2000) == 0) {
            g.WaitMs = ms;
            WriteDiag();
        }
        MsSleep(100);
        ms += 100;
    }
    g.WaitMs = ms;
    g.PrevRs = (BOOLEAN)((R32(g.Xhci, g.XhciOp) & USBCMD_RS) != 0);
    Ev(EV_WAITDONE, (g.WaitReason << 20) | (ms / 100));
}

static VOID KucThread(PVOID ctx)
{
    ULONG sub = 0;
    UNREFERENCED_PARAMETER(ctx);

    Ev(EV_START, KUC_VERSION);
    Ev(EV_MODE, g.Mode);
    WriteDiag();
    WaitForXhci();
    if (g.Stop == 0) {
        CpProbe();
        AdoptState();
        g.State = (g.Mode >= 2) ? 2u : 3u;
        WriteDiag();
    }
    while (g.Stop == 0) {
        RsGuard();
        if (++sub >= SUBTICKS_PER_TICK) {
            ULONG before = PortsCcs(), after;
            sub = 0;
            g.Ticks++;
            MonitorTick();
            after = PortsCcs();
            if (before != after) {
                Ev(EV_CCS, after);
            }
            if ((g.Ticks % DIAG_EVERY_TICKS) == 0) {
                WriteDiag();
            }
        }
        MsSleep(SUBTICK_MS);
    }
    WriteDiag();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---------------------------------------------------------------- driver */
static PUCHAR MapPa(ULONG64 pa)
{
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)pa;
    return (PUCHAR)MmMapIoSpaceEx(p, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
}

static VOID UnmapAll(VOID)
{
    PUCHAR *m[6];
    ULONG i;
    m[0] = &g.Pmif; m[1] = &g.Gpio; m[2] = &g.Cksys; m[3] = &g.I2c; m[4] = &g.I2cCg; m[5] = &g.Xhci;
    for (i = 0; i < 6; i++) {
        if (*m[i] != NULL) {
            MmUnmapIoSpace(*m[i], PAGE_SIZE);
            *m[i] = NULL;
        }
    }
}

DRIVER_UNLOAD KucUnload;
VOID KucUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    InterlockedExchange(&g.Stop, 1);
    if (g.ThreadObj != NULL) {
        (VOID)KeWaitForSingleObject(g.ThreadObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g.ThreadObj);
        g.ThreadObj = NULL;
    }
    UnmapAll();
    PmifLockClose();
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NTSTATUS s;
    OBJECT_ATTRIBUTES oa;
    static const WCHAR Suffix[] = L"\\Parameters";

    RtlZeroMemory(&g, sizeof(g));
    g.Saved41c = g.Saved114 = g.Saved490 = 0xFF;
    g.ParamPath.Buffer = g.ParamBuf;
    g.ParamPath.MaximumLength = sizeof(g.ParamBuf);
    if (RegistryPath->Length + sizeof(Suffix) > sizeof(g.ParamBuf)) {
        return STATUS_NAME_TOO_LONG;
    }
    RtlCopyUnicodeString(&g.ParamPath, RegistryPath);
    (VOID)RtlAppendUnicodeToString(&g.ParamPath, Suffix);
    DriverObject->DriverUnload = KucUnload;

    g.Mode = ReadMode();
    if (g.Mode == 0) {
        g.State = 0;
        WriteDiag();
        return STATUS_SUCCESS;                                   /* loaded, does nothing */
    }
    g.Pmif = MapPa(PMIF_PA);
    g.Gpio = MapPa(GPIO_PA);
    g.Cksys = MapPa(CKSYS_PA);
    g.I2c = MapPa(I2C5_PA);
    g.I2cCg = MapPa(I2C5CG_PA);
    g.Xhci = MapPa(XHCI_PA);
    g.MapFail = (g.Pmif == NULL ? 1u : 0u) | (g.Gpio == NULL ? 2u : 0u) | (g.Cksys == NULL ? 4u : 0u) |
                (g.I2c == NULL ? 8u : 0u) | (g.I2cCg == NULL ? 16u : 0u) | (g.Xhci == NULL ? 32u : 0u);
    if (g.MapFail != 0) {
        g.State = 9;
        WriteDiag();
        UnmapAll();
        return STATUS_SUCCESS;                                   /* stay loaded so the diagnostics can be read */
    }
    g.XhciOp = R32(g.Xhci, 0) & 0xFF;                            /* CAPLENGTH */
    g.MaxPorts = (R32(g.Xhci, 4) >> 24) & 0xFF;                  /* HCSPARAMS1 */
    if (g.XhciOp < 0x20 || g.XhciOp > 0x100) {
        g.XhciOp = 0x20;
    }
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    s = PsCreateSystemThread(&g.Thread, THREAD_ALL_ACCESS, &oa, NULL, NULL, KucThread, NULL);
    if (!NT_SUCCESS(s)) {
        UnmapAll();
        return s;
    }
    (VOID)ObReferenceObjectByHandle(g.Thread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, &g.ThreadObj, NULL);
    ZwClose(g.Thread);
    return STATUS_SUCCESS;
}
