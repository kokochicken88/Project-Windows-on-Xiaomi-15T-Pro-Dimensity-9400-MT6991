// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtUfs.sys v0.7 (2026-11-14) - Storport miniport for the klimt (MT6991) UFS host, ACPI\KLMT0003.
 * v0.7: v0.6 proved the device side is fine (about 1000 MODE SENSE page 3Fh, all GOOD with WP=0; no SCSI error, no
 *   denied command, no write attempted), yet partmgr refuses "attributes disk clear readonly". UFS devices are not
 *   required to implement the Device Identification (83h) or Unit Serial Number (80h) VPD pages, and without them
 *   Windows has no unique ID for the disk. Now:
 *   - INQUIRY VPD 00h from the device is extended with 80h and 83h when the device does not list them;
 *   - INQUIRY VPD 80h / 83h that the device fails (Target Failure or CHECK CONDITION) is answered locally:
 *     80h = the GPT disk GUID as 32 hex characters, 83h = one T10 vendor ID designator (ASCII,
 *     vendor + product from INQUIRY + the same 32 characters). A page the device supports is passed through unchanged.
 *   - every INQUIRY with EVPD is logged: VpdCount, Vpd0..7 = page<<16 | outcome<<8 | length (low 8 bits), outcome
 *     0 good, 1 good+underrun, 2 page 00h extended, 3 other error, 4 synthesized after Target Failure,
 *     5 synthesized after CHECK CONDITION; VpdDev0/1 = the first 8 page codes the device itself listed,
 *     VpdAdded = pages added to 00h (bit0 80h, bit1 83h), VpdSynth, GuidOk.
 * v0.6: WinPE could online LU 2 but it stayed READ-ONLY ("attributes disk clear readonly" failed, no write ever reached
 *   the driver) even with a real GPT disk GUID. One MODE SENSE per boot fails on the device with Target Failure; v0.5
 *   answered it with ILLEGAL REQUEST, and disk.sys decides "writable" from MODE SENSE. Now:
 *   - a MODE SENSE(6/10) that the DEVICE fails with Target Failure is answered locally with a minimal mode parameter
 *     header (no block descriptor, no pages, device-specific byte 0 = not write protected) and GOOD status.
 *     A WP bit that the device itself returns is passed through unchanged.
 *   - every MODE SENSE is logged (MsCount, Ms0..7 = op<<24|page byte<<16|subpage<<8|outcome, MsHdr0..7 = first 4 data
 *     bytes; outcome 0 good, 1 good+underrun, 2 device Target Failure -> synthesized header, 3 other error).
 * v0.5 (before installing Windows on the dual-boot layout: the same UFS holds Android and the whole boot chain, and
 * this phone has no BROM recovery):
 *   - ONLY LU 2 is shown to Windows, as LUN 0 (MaximumNumberOfLogicalUnits 1). LU 0/1 (preloader) are never visible,
 *     so Windows can never offer to "initialize" them. All other LUNs complete INVALID_LUN without a device command.
 *   - SCSI allow-list: reads, INQUIRY, MODE/LOG SENSE, READ CAPACITY, VERIFY, SYNCHRONIZE CACHE, TEST UNIT READY,
 *     REQUEST SENSE and fenced WRITEs go to the device; START STOP UNIT / PREVENT ALLOW are completed locally;
 *     everything else (UNMAP, WRITE SAME, FORMAT UNIT, MODE SELECT, WRITE BUFFER, SECURITY OUT, SANITIZE, ...)
 *     is answered ILLEGAL REQUEST without reaching the device.
 *   - WRITE FENCE: a write is sent only if every block lies inside klimt_esp..klimt_win, i.e. LBA KUFS_FENCE_LO..HI,
 *     and the transfer length equals blocks x 4096. Anything else gets DATA PROTECT / WRITE PROTECTED (07/27/00).
 *     The fence opens only after the self test has read the GPT of LU 2 and found exactly the planned layout
 *     (100 entries; #96 userdata ends before the fence; #98 klimt_esp, #99 klimt_msr, #100 klimt_win at the planned
 *     LBAs; #97 flashinfo after them) and a 4096-byte block size; otherwise the disk is read-only (FenceOk 0).
 *   - write-path self test (KUFS_SELF_WRTEST): one 4 KB pattern block written to LBA KUFS_WRTEST_LBA - the first of the
 *     248 unpartitioned LBAs between klimt_win and flashinfo - then read back and compared (SelfWr*). Android can
 *     check afterwards that exactly this block (and nothing else) changed. Done only when the GPT check passed.
 *   - a RESPONSE UPIU with response != 0 (Target Failure, e.g. MODE SENSE on this LU) is completed as CHECK
 *     CONDITION / ILLEGAL REQUEST, so Windows treats it as "not supported" instead of a device error.
 * v0.4 (after the WinPE run of v0.3: LU 0/1/2 appeared as disks but each was 512 B. The self test, reading into
 * NON-cached memory, got real data - SK hynix HN8T171EJKX151 and LUNs 0,1,2 - while everything Storport received in
 * its own (cached) buffers read back as zeros: INQUIRY of zeros = direct-access disk, READ CAPACITY of zeros = 1 block):
 *   - every data transfer now goes through a per-slot NON-CACHED bounce buffer (128 KB): DATA-IN is DMAed there and
 *     copied by the CPU into the SRB buffer, which is then cleaned to memory with DC CVAC (so a later invalidate by
 *     Windows cannot drop it); DATA-OUT is copied from the SRB buffer into the bounce buffer before the doorbell.
 *     No dependence on how Windows treats this device's DMA coherency. MapBuffers = ALL_INCLUDING_READ_WRITE.
 *   - self test adds READ CAPACITY(10) for every LU the device reports (SelfCapNL / SelfCapNB = last LBA / block size);
 *     LUNs not in the device's REPORT LUNS list are answered INVALID_LUN without a device command (LunMask).
 *   - PRDT byte count rounded up to a DWORD multiple (UFSHCI rule; the bounce buffer has room), EDTL stays exact.
 * v0.3 (after the WinPE run of v0.2: the only SCSI command Storport ever sent was REPORT LUNS to LUN 0, it completed
 * GOOD through the interrupt, then Storport sent just one WMI SRB and no INQUIRY at all -> it saw no LUN):
 *   - self test at initialization, before Storport sends anything: REPORT LUNS (select 00h and 02h) and INQUIRY
 *     LUN 0 issued on slot 31 into a NON-CACHED scratch page, so the registry shows the raw device answer
 *     (Self* values) with no cache-coherency question at all.
 *   - REPORT LUNS from Storport is answered by the miniport with CHECK CONDITION / ILLEGAL REQUEST / INVALID COMMAND
 *     OPERATION CODE (KUFS_FAIL_REPORT_LUNS), which makes Storport fall back to scanning LUN 0..7 with INQUIRY.
 *   - RESPONSE UPIU flags fixed: underflow is 0x20 (U), overflow 0x40 (O) - v0.1/v0.2 tested 0x40 for underflow.
 *   - SRB functions other than EXECUTE_SCSI / reset / flush / shutdown / power / PnP complete INVALID_REQUEST (WMI).
 *   - SeenFunc bitmaps of the SRB functions Storport sent; command trace extended to 24 entries.
 * v0.2 (after the first WinPE run of v0.1: InitCode 0, HceAtStart 1, UtrlRsrNow 1, but DiagUpdates 0):
 *   - diagnostics now come from a kernel system thread (PsCreateSystemThread, PASSIVE_LEVEL) that rewrites the
 *     registry with ZwSetValueKey every 2 s for 5 minutes. In half-duplex mode the Storport extended-timer callback
 *     runs at DIRQL, so v0.1's StorPortQueueWorkItem from it never ran and the values stayed at their init snapshot.
 *   - completion polling fallback: the legacy Storport timer (RequestTimerCall, 10 ms) also reaps finished slots, and
 *     IrqCompleted / PollCompleted / IsrCount show whether the UFS interrupt actually reaches Windows.
 *   - slots are claimed with InterlockedExchangePointer, so the ISR and the poll can never complete one SRB twice;
 *     the Busy bit is set only after the doorbell.
 *   - command trace: the first 8 EXECUTE_SCSI requests as (Lun << 24) | (Cdb0 << 16) | (SrbStatus << 8) | ScsiStatus.
 * rev b (2026-11-12): #include <ntddk.h> before storport.h (the WDK storport.h does not define USHORT/PVOID/...);
 *   checked with clang aarch64-pc-windows-msvc against the real WDK 10.0.16299 km/shared headers: 0 diagnostics.
 * rev c (2026-11-12): HW_INITIALIZATION_DATA.HwFindAdapter is PVOID since Win8 -> MSVC C4152 under /W4 /WX; the
 *   function pointer is now handed over through a union (clang -Wpedantic reproduced the warning, now 0 diagnostics).
 *
 * Why: Microsoft's storufs (patched as klimtufs v1-v3) re-initializes the host and the link from scratch and never
 * gets a single UTP command answered on MediaTek, while the UEFI driver (KlimtUfsDxe) runs the same controller,
 * the same device and the very same command at the very same >4 GB address perfectly (ufsdma v0.1-v0.3).
 * So this driver does NOT touch the link at all: KlimtUfsDxe v6.3 hands the controller over "live" at
 * ExitBootServices (HCE=1, link HS-G5, device initialized, lists stopped, IE=0) and KlimtUfs only
 *   - points UTRLBA/UTMRLBA at its own non-cached lists and sets the run/stop bits,
 *   - turns each SCSI SRB into a UTP COMMAND UPIU + PRDT (the UFS device speaks SCSI itself),
 *   - completes requests from the UTRCS interrupt (OCS + RESPONSE UPIU status + sense).
 * Reset/abort requests clear outstanding slots (UTRLCLR) and complete them with SRB_STATUS_BUS_RESET.
 * Diagnostics: HKLM\SYSTEM\CurrentControlSet\Services\KlimtUfs\Parameters\Device (REG_DWORD), written at passive
 * init and then every 2 s for 5 minutes by a system thread, so the counters are live.
 */
#include <ntddk.h>                              /* storport.h needs the base kernel types (USHORT, PVOID, ...) first */
#include <storport.h>
#include <intrin.h>

/* DC CVAC (clean data cache line by VA to the point of coherency). MSVC: __sys with the WDK ARM64_SYSINSTR encoding. */
#ifndef KUFS_DC_CVAC
#if defined(__clang__) || defined(__GNUC__)
#define KUFS_DC_CVAC(p)     __asm__ volatile("dc cvac, %0" : : "r"(p) : "memory")
#else
#define KUFS_DC_CVAC(p)     ((VOID)__sys(ARM64_SYSINSTR(1, 3, 7, 10, 1), (__int64)(p)))
#endif
#endif

#define KUFS_VERSION        0x00000007          /* 0.7 */
#define KUFS_EXPOSE_LU      2                   /* the only device LU shown to Windows (as LUN 0) */
#define KUFS_BLOCK          4096
#define KUFS_FENCE_LO       39272192ULL         /* #98 klimt_esp first LBA */
#define KUFS_FENCE_HI       64573183ULL         /* #100 klimt_win last LBA */
#define KUFS_ESP_LO         39272192ULL
#define KUFS_ESP_HI         39403263ULL
#define KUFS_MSR_LO         39403264ULL
#define KUFS_MSR_HI         39407359ULL
#define KUFS_WIN_LO         39407360ULL
#define KUFS_WIN_HI         64573183ULL
#define KUFS_FLASHINFO_LO   64573432ULL         /* #97 flashinfo first LBA */
#define KUFS_GPT_ENTRIES    100
#define KUFS_SELF_WRTEST    1                   /* 1: write + read back one block in the unpartitioned gap */
#define KUFS_WRTEST_LBA     64573184ULL         /* first LBA after klimt_win, 248 free LBAs before flashinfo */
/* compile-time: the test block lies strictly between klimt_win and flashinfo (no constant-condition C4127) */
typedef char KUFS_WRTEST_IN_GAP[(KUFS_WRTEST_LBA > KUFS_WIN_HI && KUFS_WRTEST_LBA < KUFS_FLASHINFO_LO) ? 1 : -1];
#define MAX_XFER            0x20000             /* 128 KB: per-slot bounce buffer and Storport MaximumTransferLength */
#define POLL_US             10000               /* completion poll period (legacy Storport timer) */
#define DIAG_PERIOD_100NS   (-20000000LL)       /* 2 s, relative */
#define DIAG_MAX_UPDATES    150                 /* 5 minutes */
#define TRACE_N             24
#define KUFS_FAIL_REPORT_LUNS 1                 /* 1: answer REPORT LUNS with CHECK CONDITION -> Storport scans LUN 0..7 */
#define SELF_SLOT           31
#define SELF_TIMEOUT_US     200000
#define NUTRS               32
#define UCD_STRIDE          0x1000              /* per slot: CMD UPIU @0, RESPONSE @0x200 (512 B), PRDT @0x400 */
#define RSP_OFF             0x200
#define PRDT_OFF            0x400
#define MAX_PRDT            192                 /* UCD room: (0x1000 - 0x400) / 16 */
#define MAX_SG              128                 /* Storport elements: NumberOfPhysicalBreaks 127 */
#define PRDT_MAX_BYTES      0x40000             /* DBC is 18 bits: one PRDT entry covers at most 256 KB */
#define MAX_LUNS            8
#define SCRATCH_OFF         (0x1000 + NUTRS * UCD_STRIDE)   /* one non-cached page for the self test data */
#define UNCACHED_SIZE       (SCRATCH_OFF + 0x1000)          /* +0 UTRL (1 KB), +0x400 UTMRL (1 KB), +0x1000 UCDs, scratch */

/* UFSHCI registers */
#define R_CAP               0x00
#define R_VER               0x08
#define R_IS                0x20
#define R_IE                0x24
#define R_HCS               0x30
#define R_HCE               0x34
#define R_UTRIACR           0x4C
#define R_UTRLBA            0x50
#define R_UTRLBAU           0x54
#define R_UTRLDBR           0x58
#define R_UTRLCLR           0x5C
#define R_UTRLRSR           0x60
#define R_UTMRLBA           0x70
#define R_UTMRLBAU          0x74
#define R_UTMRLDBR          0x78
#define R_UTMRLRSR          0x80

#define IS_UTRCS            0x00000001
#define IS_UE               0x00000004
#define IS_ULLS             0x00000080
#define IS_DFES             0x00000800
#define IS_UTPES            0x00001000
#define IS_HCFES            0x00010000
#define IS_SBFES            0x00020000
#define IE_MASK             (IS_UTRCS | IS_UE | IS_ULLS | IS_DFES | IS_UTPES | IS_HCFES | IS_SBFES)
#define IS_ERRORS           (IE_MASK & ~IS_UTRCS)

typedef struct _KUFS_EXT {
    PUCHAR                  Regs;
    PUCHAR                  Uc;                 /* uncached block (UTRL, UTMRL, UCDs) */
    STOR_PHYSICAL_ADDRESS   UcPa;
    ULONG                   UcLen;
    PVOID volatile          Slot[NUTRS];        /* PSCSI_REQUEST_BLOCK; claimed with InterlockedExchangePointer */
    volatile LONG           Busy;               /* slots in flight (bit per slot) */
    ULONG                   Ready;
    volatile LONG           PollStop;
    /* diagnostics */
    ULONG                   InitCode;           /* 0 ok; 1 no access range; 2 map failed; 3 uncached failed; 4 not live; 5 pa not contiguous */
    ULONG                   Cap, Ver, Hcs0, Hce0, Is0, Ie0;
    ULONG                   Issued, Completed, OcsErrors, ScsiErrors, Resets, ErrIrqs, LastErrIs, LastOcs, LastStatus;
    ULONG                   LastOp;             /* CDB[0] of the last issued command */
    ULONG                   FirstErr;           /* (CDB[0] << 16) | code of the first failure: OCS, 0x100|response, 0x200|status */
    ULONG                   IrqCompleted, PollCompleted, IsrCount, PollTicks, StartIoCalls, LastFunction;
    ULONG                   TraceCount, Trace[TRACE_N];
    ULONG                   SeenFuncLo, SeenFuncHi, RlFailed, LastRspFlags, SelfDone;
    ULONG                   SelfRlSt, SelfRlResid, SelfRl[8];     /* REPORT LUNS select 00h: status word, residual, data */
    ULONG                   SelfRl2St, SelfRl2Resid, SelfRl2[4];  /* REPORT LUNS select 02h (incl. well-known LUs) */
    ULONG                   SelfInqSt, SelfInqResid, SelfInq[8];  /* INQUIRY LUN 0 */
    ULONG                   SelfCap[3][2];                       /* READ CAPACITY(10) of the first 3 LUs: last LBA, block size */
    ULONG                   SelfCapSt;                           /* status word of the last READ CAPACITY */
    ULONG                   LunMask, LunRejected, NumSlots, CacheLine, BounceIn, BounceOut;
    PUCHAR                  Bounce[NUTRS];                       /* non-cached, MAX_XFER each */
    ULONG64                 BouncePa[NUTRS];
    ULONG                   DiagUpdates, DiagThreadStatus;
    volatile LONG           DiagStop;
    /* v0.5 */
    ULONG                   FenceOk, GptCheck, GptRdSt, ExpCapSt, ExpLastLba, ExpBlock;
    ULONG                   FenceAllowed, FenceDenied, FirstDenied, FirstDeniedLba, OpDenied, FirstOpDenied, LocalOps;
    ULONG                   SelfWrSt, SelfWrRdSt, SelfWrCmp, TargetFailures;
    /* v0.6 */
    ULONG                   MsCount, Ms[8], MsHdr[8], MsSynth;
    /* v0.7 */
    UCHAR                   DiskGuid[16];       /* GPT header bytes 56..71 of LU 2 (as stored on disk) */
    ULONG                   GuidOk, VpdCount, Vpd[8], VpdDev[2], VpdAdded, VpdSynth;
} KUFS_EXT, *PKUFS_EXT;

static ULONG Rd(PKUFS_EXT e, ULONG off)
{
    return StorPortReadRegisterUlong(e, (PULONG)(e->Regs + off));
}

static VOID Wr(PKUFS_EXT e, ULONG off, ULONG v)
{
    StorPortWriteRegisterUlong(e, (PULONG)(e->Regs + off), v);
}

static VOID PutBe32(PUCHAR p, ULONG v)
{
    p[0] = (UCHAR)(v >> 24); p[1] = (UCHAR)(v >> 16); p[2] = (UCHAR)(v >> 8); p[3] = (UCHAR)v;
}

static ULONG GetBe32(const UCHAR *p)
{
    return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3];
}

static VOID Zero(PUCHAR p, ULONG n)
{
    ULONG i;
    for (i = 0; i < n; i++) {
        p[i] = 0;
    }
}

static VOID CleanDcache(PKUFS_EXT e, PVOID Va, ULONG Len)
{
    ULONG_PTR line = e->CacheLine;
    ULONG_PTR p = (ULONG_PTR)Va & ~(line - 1);
    ULONG_PTR end = (ULONG_PTR)Va + Len;

    for (; p < end; p += line) {
        KUFS_DC_CVAC(p);
    }
    __dsb(_ARM64_BARRIER_SY);
}

static PUCHAR Utrd(PKUFS_EXT e, ULONG slot) { return e->Uc + slot * 32; }
static PUCHAR Ucd(PKUFS_EXT e, ULONG slot)  { return e->Uc + 0x1000 + slot * UCD_STRIDE; }
static ULONG64 UcdPa(PKUFS_EXT e, ULONG slot) { return (ULONG64)e->UcPa.QuadPart + 0x1000 + (ULONG64)slot * UCD_STRIDE; }

static BOOLEAN WaitZero(PKUFS_EXT e, ULONG off, ULONG mask, ULONG us)
{
    ULONG t;
    for (t = 0; t < us; t += 10) {
        if ((Rd(e, off) & mask) == 0) {
            return TRUE;
        }
        StorPortStallExecution(10);
    }
    return FALSE;
}

/* ------------------------------------------------------------------------------------------------------------ */

static VOID WriteDiag(PKUFS_EXT e)
{
    static const WCHAR * const N[] = {
        L"KufsVersion", L"Cap", L"Ver", L"IsAtStart", L"IeAtStart", L"HcsAtStart", L"HceAtStart", L"HcsNow",
        L"UtrlRsrNow", L"UtrlDbrNow", L"IsNow", L"BusyNow", L"Resets", L"ErrIrqs", L"LastErrIs", L"OcsErrors",
        L"ScsiErrors", L"LastOcs", L"LastStatus", L"LastRspFlags", L"PollTicks", L"LastFunction",
        L"Trace00", L"Trace01", L"Trace02", L"Trace03", L"Trace04", L"Trace05", L"Trace06", L"Trace07",
        L"Trace08", L"Trace09", L"Trace10", L"Trace11", L"Trace12", L"Trace13", L"Trace14", L"Trace15",
        L"Trace16", L"Trace17", L"Trace18", L"Trace19", L"Trace20", L"Trace21", L"Trace22", L"Trace23",
        L"SelfRl2St", L"SelfRl2Resid", L"SelfRl2_0", L"SelfRl2_1", L"SelfRl2_2", L"SelfRl2_3",
        L"SelfInqSt", L"SelfInqResid", L"SelfInq0", L"SelfInq1", L"SelfInq2", L"SelfInq3", L"SelfInq4", L"SelfInq5",
        L"SelfInq6", L"SelfInq7", L"SelfRlSt", L"SelfRlResid", L"SelfRl0", L"SelfRl1", L"SelfRl2", L"SelfRl3",
        L"SelfRl4", L"SelfRl5", L"SelfRl6", L"SelfRl7", L"SelfDone",
        L"SelfCapSt", L"SelfCap0L", L"SelfCap0B", L"SelfCap1L", L"SelfCap1B", L"SelfCap2L", L"SelfCap2B",
        L"LunMask", L"LunRejected", L"NumSlots", L"CacheLine", L"BounceIn", L"BounceOut",
        L"TraceCount", L"LastOp", L"FirstErr", L"RlFailed", L"SeenFuncLo", L"SeenFuncHi", L"StartIoCalls",
        L"IsrCount", L"IrqCompleted", L"PollCompleted", L"Issued", L"Completed", L"InitCode", L"DiagThread",
        L"DiagUpdates",
        L"FenceOk", L"GptCheck", L"GptRdSt", L"ExpCapSt", L"ExpLastLba", L"ExpBlock", L"FenceAllowed", L"FenceDenied",
        L"FirstDenied", L"FirstDeniedLba", L"OpDenied", L"FirstOpDenied", L"LocalOps", L"SelfWrSt", L"SelfWrRdSt",
        L"SelfWrCmp", L"TargetFailures", L"MsCount", L"MsSynth",
        L"Ms0", L"Ms1", L"Ms2", L"Ms3", L"Ms4", L"Ms5", L"Ms6", L"Ms7",
        L"MsHdr0", L"MsHdr1", L"MsHdr2", L"MsHdr3", L"MsHdr4", L"MsHdr5", L"MsHdr6", L"MsHdr7",
        L"GuidOk", L"VpdCount", L"VpdAdded", L"VpdSynth", L"VpdDev0", L"VpdDev1",
        L"Vpd0", L"Vpd1", L"Vpd2", L"Vpd3", L"Vpd4", L"Vpd5", L"Vpd6", L"Vpd7" };
    ULONG v[sizeof(N) / sizeof(N[0])];
    UNICODE_STRING path, name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG disp, i, k = 0;
    BOOLEAN regs = (BOOLEAN)(e->Regs != NULL);

    v[k++] = KUFS_VERSION;  v[k++] = e->Cap;       v[k++] = e->Ver;       v[k++] = e->Is0;        v[k++] = e->Ie0;
    v[k++] = e->Hcs0;       v[k++] = e->Hce0;      v[k++] = regs ? Rd(e, R_HCS) : 0;
    v[k++] = regs ? Rd(e, R_UTRLRSR) : 0;          v[k++] = regs ? Rd(e, R_UTRLDBR) : 0;
    v[k++] = regs ? Rd(e, R_IS) : 0;               v[k++] = (ULONG)e->Busy;
    v[k++] = e->Resets;     v[k++] = e->ErrIrqs;   v[k++] = e->LastErrIs; v[k++] = e->OcsErrors;
    v[k++] = e->ScsiErrors; v[k++] = e->LastOcs;   v[k++] = e->LastStatus; v[k++] = e->LastRspFlags;
    v[k++] = e->PollTicks;  v[k++] = e->LastFunction;
    for (i = 0; i < TRACE_N; i++) {
        v[k++] = e->Trace[i];
    }
    v[k++] = e->SelfRl2St;  v[k++] = e->SelfRl2Resid;
    for (i = 0; i < 4; i++) {
        v[k++] = e->SelfRl2[i];
    }
    v[k++] = e->SelfInqSt;  v[k++] = e->SelfInqResid;
    for (i = 0; i < 8; i++) {
        v[k++] = e->SelfInq[i];
    }
    v[k++] = e->SelfRlSt;   v[k++] = e->SelfRlResid;
    for (i = 0; i < 8; i++) {
        v[k++] = e->SelfRl[i];
    }
    v[k++] = e->SelfDone;
    v[k++] = e->SelfCapSt;
    for (i = 0; i < 3; i++) {
        v[k++] = e->SelfCap[i][0];
        v[k++] = e->SelfCap[i][1];
    }
    v[k++] = e->LunMask;    v[k++] = e->LunRejected; v[k++] = e->NumSlots; v[k++] = e->CacheLine;
    v[k++] = e->BounceIn;   v[k++] = e->BounceOut;
    v[k++] = e->TraceCount; v[k++] = e->LastOp;    v[k++] = e->FirstErr;  v[k++] = e->RlFailed;
    v[k++] = e->SeenFuncLo; v[k++] = e->SeenFuncHi; v[k++] = e->StartIoCalls;
    v[k++] = e->IsrCount;   v[k++] = e->IrqCompleted; v[k++] = e->PollCompleted; v[k++] = e->Issued;
    v[k++] = e->Completed;  v[k++] = e->InitCode;  v[k++] = e->DiagThreadStatus; v[k++] = e->DiagUpdates;
    v[k++] = e->FenceOk;    v[k++] = e->GptCheck;  v[k++] = e->GptRdSt;   v[k++] = e->ExpCapSt;
    v[k++] = e->ExpLastLba; v[k++] = e->ExpBlock;  v[k++] = e->FenceAllowed; v[k++] = e->FenceDenied;
    v[k++] = e->FirstDenied; v[k++] = e->FirstDeniedLba; v[k++] = e->OpDenied; v[k++] = e->FirstOpDenied;
    v[k++] = e->LocalOps;   v[k++] = e->SelfWrSt;  v[k++] = e->SelfWrRdSt; v[k++] = e->SelfWrCmp; v[k++] = e->TargetFailures;
    v[k++] = e->MsCount;    v[k++] = e->MsSynth;
    for (i = 0; i < 8; i++) v[k++] = e->Ms[i];
    for (i = 0; i < 8; i++) v[k++] = e->MsHdr[i];
    v[k++] = e->GuidOk;     v[k++] = e->VpdCount;  v[k++] = e->VpdAdded;  v[k++] = e->VpdSynth;
    v[k++] = e->VpdDev[0];  v[k++] = e->VpdDev[1];
    for (i = 0; i < 8; i++) v[k++] = e->Vpd[i];

    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\KlimtUfs\\Parameters\\Device");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, &disp))) {
        return;
    }
    for (i = 0; i < k; i++) {
        RtlInitUnicodeString(&name, N[i]);
        (VOID)ZwSetValueKey(key, &name, 0, REG_DWORD, &v[i], (ULONG)sizeof(ULONG));
    }
    ZwClose(key);
}

/* PASSIVE_LEVEL thread: Storport's own timer/work-item path does not work for a half-duplex miniport (see header). */
static VOID DiagThread(PVOID Context)
{
    PKUFS_EXT e = (PKUFS_EXT)Context;
    LARGE_INTEGER delay;
    ULONG i;

    delay.QuadPart = DIAG_PERIOD_100NS;
    for (i = 0; i < DIAG_MAX_UPDATES && e->DiagStop == 0; i++) {
        (VOID)KeDelayExecutionThread(KernelMode, FALSE, &delay);
        if (e->DiagStop != 0) {
            break;
        }
        e->DiagUpdates++;
        WriteDiag(e);
    }
    (VOID)PsTerminateSystemThread(STATUS_SUCCESS);
}

static BOOLEAN KufsPassiveInit(PVOID DevExt)
{
    PKUFS_EXT e = (PKUFS_EXT)DevExt;
    OBJECT_ATTRIBUTES oa;
    HANDLE th;
    NTSTATUS st;

    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, &oa, NULL, NULL, DiagThread, e);
    e->DiagThreadStatus = (ULONG)st;
    if (NT_SUCCESS(st)) {
        ZwClose(th);
    }
    WriteDiag(e);
    return TRUE;
}

/* ------------------------------------------------------------------------------------------------------------ */

static ULONG KufsFindAdapter(PVOID DevExt, PVOID HwContext, PVOID BusInformation, PCHAR ArgumentString,
                             PPORT_CONFIGURATION_INFORMATION Ci, PBOOLEAN Again)
{
    PKUFS_EXT e = (PKUFS_EXT)DevExt;
    PACCESS_RANGE r;
    ULONG len;

    UNREFERENCED_PARAMETER(HwContext);
    UNREFERENCED_PARAMETER(BusInformation);
    UNREFERENCED_PARAMETER(ArgumentString);
    *Again = FALSE;

    if (Ci->NumberOfAccessRanges < 1) {
        e->InitCode = 1;
        return SP_RETURN_NOT_FOUND;
    }
    r = &((*(Ci->AccessRanges))[0]);
    e->Regs = (PUCHAR)StorPortGetDeviceBase(e, Ci->AdapterInterfaceType, Ci->SystemIoBusNumber, r->RangeStart,
                                            r->RangeLength, (BOOLEAN)!r->RangeInMemory);
    if (e->Regs == NULL) {
        e->InitCode = 2;
        return SP_RETURN_NOT_FOUND;
    }
    e->Cap  = Rd(e, R_CAP);
    e->Ver  = Rd(e, R_VER);
    e->Hcs0 = Rd(e, R_HCS);
    e->Hce0 = Rd(e, R_HCE);
    e->Is0  = Rd(e, R_IS);
    e->Ie0  = Rd(e, R_IE);

    Ci->MaximumTransferLength       = MAX_XFER;
    Ci->NumberOfPhysicalBreaks      = MAX_SG - 1;
    Ci->AlignmentMask               = 3;
    Ci->ScatterGather               = TRUE;
    Ci->Master                      = TRUE;
    Ci->CachesData                  = FALSE;
    Ci->Dma32BitAddresses           = TRUE;
    Ci->Dma64BitAddresses           = SCSI_DMA64_MINIPORT_FULL64BIT_SUPPORTED;   /* >4 GB DMA verified (ufsdma v0.2) */
    Ci->MaximumNumberOfTargets      = 1;
    Ci->NumberOfBuses               = 1;
    Ci->MaximumNumberOfLogicalUnits = 1;          /* v0.5: only LUN 0 (= device LU KUFS_EXPOSE_LU) */
    Ci->InitiatorBusId[0]           = 7;
    Ci->SynchronizationModel        = StorSynchronizeHalfDuplex;   /* StartIo runs under the interrupt lock: no race on Busy/Slot */
    Ci->MapBuffers                  = STOR_MAP_ALL_BUFFERS_INCLUDING_READ_WRITE;   /* DataBuffer is a system VA for every I/O */
    Ci->NeedPhysicalAddresses       = TRUE;
    Ci->TaggedQueuing               = TRUE;
    Ci->AutoRequestSense            = TRUE;
    Ci->MultipleRequestPerLu        = TRUE;

    e->Uc = (PUCHAR)StorPortGetUncachedExtension(e, Ci, UNCACHED_SIZE);
    if (e->Uc == NULL) {
        e->InitCode = 3;
        return SP_RETURN_ERROR;
    }
    len = 0;
    e->UcPa = StorPortGetPhysicalAddress(e, NULL, e->Uc, &len);
    e->UcLen = len;
    if (len < UNCACHED_SIZE || (e->UcPa.QuadPart & 0x3FF) != 0) {
        e->InitCode = 5;                             /* must be one physically contiguous, 1 KB aligned block */
        return SP_RETURN_ERROR;
    }
    Zero(e->Uc, UNCACHED_SIZE);

    {   /* cache line size from CTR_EL0.DminLine (words), 64 B if it looks wrong */
        ULONG64 ctr = (ULONG64)_ReadStatusReg(ARM64_SYSREG(3, 3, 0, 0, 1));
        ULONG dline = 4u << ((ULONG)(ctr >> 16) & 0xF);
        e->CacheLine = (dline >= 16 && dline <= 256) ? dline : 64;
    }
    {   /* per-slot non-cached bounce buffers; stop at the first failure and run with what we got */
        PHYSICAL_ADDRESS lo, hi, bnd;
        ULONG i;
        PVOID va;

        lo.QuadPart = 0;
        hi.QuadPart = (LONGLONG)0x0000FFFFFFFFFFFFULL;
        bnd.QuadPart = 0;
        e->NumSlots = 0;
        for (i = 0; i < NUTRS; i++) {
            va = NULL;
            if (StorPortAllocateContiguousMemorySpecifyCacheNode(e, MAX_XFER, lo, hi, bnd, MmNonCached, MM_ANY_NODE_OK, &va)
                    != STOR_STATUS_SUCCESS || va == NULL) {
                break;
            }
            e->Bounce[i] = (PUCHAR)va;
            e->BouncePa[i] = (ULONG64)MmGetPhysicalAddress(va).QuadPart;
            e->NumSlots++;
        }
        if (e->NumSlots == 0) {
            e->InitCode = 6;                         /* no bounce buffer */
            return SP_RETURN_ERROR;
        }
    }
    return SP_RETURN_FOUND;
}

static ULONG ReapDone(PKUFS_EXT e, BOOLEAN FromPoll);

/*
 * One polled command on SELF_SLOT with its data in the non-cached scratch page (no cache maintenance needed).
 * Returns the status word (OCS << 24) | (response << 16) | (SCSI status << 8) | RESPONSE UPIU flags,
 * or 0xFFFFFFFF on timeout (the slot is then cleared with UTRLCLR).
 */
static ULONG SelfIo(PKUFS_EXT e, UCHAR Lun, const UCHAR *Cdb, ULONG CdbLen, ULONG AllocLen, ULONG64 pa, BOOLEAN Out,
                    PULONG Resid)
{
    PUCHAR d = Utrd(e, SELF_SLOT);
    PUCHAR c = Ucd(e, SELF_SLOT);
    PUCHAR rsp = c + RSP_OFF;
    PUCHAR p = c + PRDT_OFF;
    ULONG i, t;

    Zero(c, PRDT_OFF + 16);
    c[0] = 0x01;
    c[1] = Out ? 0x20 : 0x40;                       /* W or R */
    c[2] = Lun;
    c[3] = (UCHAR)SELF_SLOT;
    PutBe32(c + 12, AllocLen);
    for (i = 0; i < CdbLen && i < 16; i++) {
        c[16 + i] = Cdb[i];
    }
    *(PULONG)(p + 0)  = (ULONG)pa;
    *(PULONG)(p + 4)  = (ULONG)(pa >> 32);
    *(PULONG)(p + 8)  = 0;
    *(PULONG)(p + 12) = AllocLen - 1;
    *(PULONG)(d + 0)  = (1u << 28) | ((Out ? 1u : 2u) << 25);   /* CT=UFS, host->device / device->host, no interrupt */
    *(PULONG)(d + 4)  = 0;
    *(PULONG)(d + 8)  = 0x0F;
    *(PULONG)(d + 12) = 0;
    *(PULONG)(d + 16) = (ULONG)UcdPa(e, SELF_SLOT);
    *(PULONG)(d + 20) = (ULONG)(UcdPa(e, SELF_SLOT) >> 32);
    *(PULONG)(d + 24) = ((RSP_OFF / 4) << 16) | ((PRDT_OFF - RSP_OFF) / 4);
    *(PULONG)(d + 28) = ((PRDT_OFF / 4) << 16) | 1;
    __dmb(_ARM64_BARRIER_SY);
    Wr(e, R_UTRLDBR, 1u << SELF_SLOT);
    for (t = 0; t < SELF_TIMEOUT_US; t += 10) {
        if ((Rd(e, R_UTRLDBR) & (1u << SELF_SLOT)) == 0) {
            break;
        }
        StorPortStallExecution(10);
    }
    if (t >= SELF_TIMEOUT_US) {
        Wr(e, R_UTRLCLR, ~(1u << SELF_SLOT));
        *Resid = 0;
        return 0xFFFFFFFF;
    }
    *Resid = GetBe32(rsp + 12);
    return ((ULONG)d[8] << 24) | ((ULONG)rsp[6] << 16) | ((ULONG)rsp[7] << 8) | rsp[1];
}

static ULONG SelfCmd(PKUFS_EXT e, UCHAR Lun, const UCHAR *Cdb, ULONG CdbLen, ULONG AllocLen, ULONG ScrOff, PULONG Resid)
{
    Zero(e->Uc + SCRATCH_OFF + ScrOff, AllocLen);
    return SelfIo(e, Lun, Cdb, CdbLen, AllocLen, (ULONG64)e->UcPa.QuadPart + SCRATCH_OFF + ScrOff, FALSE, Resid);
}

/* --- pure logic begin (also compiled by the host unit test) --- */
static ULONG64 GetLe64(const UCHAR *p)
{
    ULONG64 v = 0;
    int i;
    for (i = 7; i >= 0; i--) {
        v = (v << 8) | p[i];
    }
    return v;
}

static ULONG GetLe32(const UCHAR *p)
{
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

/* name compare: GPT UTF-16LE name against ASCII */
static BOOLEAN NameIs(const UCHAR *e, const char *n)
{
    ULONG i;
    for (i = 0; i < 36; i++) {
        UCHAR lo = e[56 + 2 * i], hi = e[57 + 2 * i];
        if (hi != 0 || lo != (UCHAR)n[i]) {
            return FALSE;
        }
        if (n[i] == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

/*
 * buf = LBA 1..5 of LU 2 (5 x 4096 B: header, then entries 1..128 of the array starting at LBA 2).
 * Returns 0 when the layout is exactly the planned dual-boot GPT, otherwise the number of the first failed check.
 */
static ULONG CheckGpt(const UCHAR *buf, ULONG64 lastLba)
{
    const UCHAR *h = buf;
    const UCHAR *a = buf + KUFS_BLOCK;
    const UCHAR *u, *f, *es, *ms, *ws;
    static const char sig[8] = { 'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T' };
    ULONG i;

    for (i = 0; i < 8; i++) {
        if (h[i] != (UCHAR)sig[i]) return 1;
    }
    if (GetLe64(h + 24) != 1 || GetLe64(h + 32) != lastLba) return 2;        /* my LBA 1, backup at the last LBA */
    if (GetLe64(h + 72) != 2) return 3;                                      /* entry array at LBA 2 */
    if (GetLe32(h + 80) != KUFS_GPT_ENTRIES || GetLe32(h + 84) != 128) return 4;
    u  = a + 95 * 128;                                                       /* #96  */
    f  = a + 96 * 128;                                                       /* #97  */
    es = a + 97 * 128;                                                       /* #98  */
    ms = a + 98 * 128;                                                       /* #99  */
    ws = a + 99 * 128;                                                       /* #100 */
    if (!NameIs(u, "userdata") || GetLe64(u + 40) >= KUFS_FENCE_LO) return 5;
    if (!NameIs(f, "flashinfo") || GetLe64(f + 32) != KUFS_FLASHINFO_LO) return 6;
    if (!NameIs(es, "klimt_esp") || GetLe64(es + 32) != KUFS_ESP_LO || GetLe64(es + 40) != KUFS_ESP_HI) return 7;
    if (!NameIs(ms, "klimt_msr") || GetLe64(ms + 32) != KUFS_MSR_LO || GetLe64(ms + 40) != KUFS_MSR_HI) return 8;
    if (!NameIs(ws, "klimt_win") || GetLe64(ws + 32) != KUFS_WIN_LO || GetLe64(ws + 40) != KUFS_WIN_HI) return 9;
    return 0;
}

/* SCSI command classes */
#define OPC_DENY    0       /* answered ILLEGAL REQUEST locally */
#define OPC_PASS    1       /* sent to the device */
#define OPC_WRITE   2       /* sent only if inside the fence */
#define OPC_LOCAL   3       /* completed locally with GOOD */

static ULONG OpClass(UCHAR op)
{
    switch (op) {
    case 0x00: case 0x03: case 0x12: case 0x1A: case 0x5A: case 0x4D: case 0x25: case 0x9E: case 0xA3:
    case 0x08: case 0x28: case 0xA8: case 0x88:                  /* READ 6/10/12/16 */
    case 0x2F: case 0xAF: case 0x8F:                             /* VERIFY 10/12/16 */
    case 0x35: case 0x91:                                        /* SYNCHRONIZE CACHE 10/16 */
        return OPC_PASS;
    case 0x0A: case 0x2A: case 0xAA: case 0x8A:                  /* WRITE 6/10/12/16 */
    case 0x2E: case 0xAE: case 0x8E:                             /* WRITE AND VERIFY 10/12/16 */
        return OPC_WRITE;
    case 0x1B: case 0x1E:                                        /* START STOP UNIT, PREVENT ALLOW MEDIUM REMOVAL */
        return OPC_LOCAL;
    default:
        return OPC_DENY;
    }
}

/* Block range of a write CDB. FALSE if the CDB is not a write we understand. */
static BOOLEAN WriteRange(const UCHAR *c, ULONG cdbLen, ULONG64 *lba, ULONG64 *cnt)
{
    switch (c[0]) {
    case 0x0A:
        if (cdbLen < 6) return FALSE;
        *lba = ((ULONG64)(c[1] & 0x1F) << 16) | ((ULONG64)c[2] << 8) | c[3];
        *cnt = c[4] ? c[4] : 256;
        return TRUE;
    case 0x2A: case 0x2E:
        if (cdbLen < 10) return FALSE;
        *lba = GetBe32(c + 2);
        *cnt = ((ULONG)c[7] << 8) | c[8];
        return TRUE;
    case 0xAA: case 0xAE:
        if (cdbLen < 12) return FALSE;
        *lba = GetBe32(c + 2);
        *cnt = GetBe32(c + 6);
        return TRUE;
    case 0x8A: case 0x8E:
        if (cdbLen < 16) return FALSE;
        *lba = ((ULONG64)GetBe32(c + 2) << 32) | GetBe32(c + 6);
        *cnt = GetBe32(c + 10);
        return TRUE;
    default:
        return FALSE;
    }
}

/* TRUE only if [lba, lba+cnt) lies inside the fence and the transfer is exactly cnt blocks */
static BOOLEAN WriteAllowed(ULONG fenceOk, const UCHAR *c, ULONG cdbLen, ULONG xferLen, ULONG64 *lbaOut)
{
    ULONG64 lba = 0, cnt = 0;

    *lbaOut = 0;
    if (!fenceOk || !WriteRange(c, cdbLen, &lba, &cnt)) return FALSE;
    *lbaOut = lba;
    if (cnt == 0 || lba < KUFS_FENCE_LO || lba > KUFS_FENCE_HI) return FALSE;
    if (cnt > KUFS_FENCE_HI - lba + 1) return FALSE;
    if ((ULONG64)xferLen != cnt * KUFS_BLOCK) return FALSE;
    return TRUE;
}
/* v0.7: INQUIRY VPD helpers */
static const char HexU[] = "0123456789ABCDEF";

/* 32 upper-case hex characters of the 16 GUID bytes */
static VOID GuidHex(const UCHAR *g, PUCHAR out)
{
    ULONG i;
    for (i = 0; i < 16; i++) {
        out[i * 2] = (UCHAR)HexU[g[i] >> 4];
        out[i * 2 + 1] = (UCHAR)HexU[g[i] & 15];
    }
}

/* Build VPD page 80h or 83h into out (at most cap bytes). Returns the number of bytes written, 0 if not handled.
   vp24 = vendor (8) + product (16) from the standard INQUIRY data, bytes 8..31. */
static ULONG VpdBuild(UCHAR page, const UCHAR *guid, const UCHAR *vp24, PUCHAR out, ULONG cap)
{
    UCHAR t[4 + 4 + 24 + 32];
    ULONG n, i;

    for (i = 0; i < sizeof(t); i++) {
        t[i] = 0;
    }
    t[1] = page;
    if (page == 0x80) {
        GuidHex(guid, t + 4);
        n = 4 + 32;
    } else if (page == 0x83) {
        t[4] = 0x02;                                /* protocol 0, code set 2 = ASCII */
        t[5] = 0x01;                                /* PIV 0, association 0 = logical unit, type 1 = T10 vendor ID */
        t[7] = 24 + 32;                             /* designator length */
        for (i = 0; i < 24; i++) {
            t[8 + i] = (vp24[i] >= 0x20 && vp24[i] < 0x7F) ? vp24[i] : (UCHAR)' ';
        }
        GuidHex(guid, t + 8 + 24);
        n = 4 + 4 + 24 + 32;
    } else {
        return 0;
    }
    t[2] = (UCHAR)((n - 4) >> 8);
    t[3] = (UCHAR)(n - 4);
    if (n > cap) {
        n = cap;
    }
    for (i = 0; i < n; i++) {
        out[i] = t[i];
    }
    return n;
}

/* VPD page 00h as returned by the device (got bytes in buf, room for cap bytes): add 80h and 83h if missing,
   keeping the list sorted. Returns the new length; *added = bit0 80h added, bit1 83h added. */
static ULONG VpdAddPages(PUCHAR buf, ULONG got, ULONG cap, ULONG *added)
{
    static const UCHAR Want[2] = { 0x80, 0x83 };
    ULONG n, i, j, w, len;

    *added = 0;
    if (got < 4 || buf[1] != 0x00) {
        return got;
    }
    n = ((ULONG)buf[2] << 8) | buf[3];
    if (n > got - 4) {
        n = got - 4;                                /* only what we actually have */
    }
    for (w = 0; w < 2; w++) {
        BOOLEAN have = FALSE;
        for (i = 0; i < n; i++) {
            if (buf[4 + i] == Want[w]) {
                have = TRUE;
            }
        }
        if (have || 4 + n + 1 > cap || n >= 255) {
            continue;
        }
        for (i = 0; i < n && buf[4 + i] < Want[w]; i++) {
        }
        for (j = n; j > i; j--) {
            buf[4 + j] = buf[4 + j - 1];
        }
        buf[4 + i] = Want[w];
        n++;
        *added |= 1u << w;
    }
    buf[2] = (UCHAR)(n >> 8);
    buf[3] = (UCHAR)n;
    len = 4 + n;
    return len;
}
/* --- pure logic end --- */

/* GPT check, READ CAPACITY of the exposed LU and the write-path self test (polled, before Storport starts). */
static VOID SelfTestV5(PKUFS_EXT e)
{
    static const UCHAR Cap10[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    UCHAR rd[10] = { 0x28, 0, 0, 0, 0, 1, 0, 0, 5, 0 };             /* READ(10) LBA 1, 5 blocks */
    UCHAR cdb[10];
    PUCHAR scr = e->Uc + SCRATCH_OFF;
    PUCHAR b;
    ULONG resid, i;
    ULONG64 pa;

    e->FenceOk = 0;
    e->GptCheck = 0xFF;
    if ((e->LunMask & (1u << KUFS_EXPOSE_LU)) == 0 || e->NumSlots == 0) {
        e->GptCheck = 0xF0;
        return;
    }
    e->ExpCapSt = SelfCmd(e, KUFS_EXPOSE_LU, Cap10, 10, 8, 0x400, &resid);
    e->ExpLastLba = GetBe32(scr + 0x400);
    e->ExpBlock = GetBe32(scr + 0x404);
    if (e->ExpCapSt != 0 || e->ExpBlock != KUFS_BLOCK || e->ExpLastLba == 0xFFFFFFFF) {
        e->GptCheck = 0xF1;
        return;
    }
    b = e->Bounce[0];                                                /* non-cached, 128 KB, not in use yet */
    pa = e->BouncePa[0];
    Zero(b, 5 * KUFS_BLOCK);
    e->GptRdSt = SelfIo(e, KUFS_EXPOSE_LU, rd, 10, 5 * KUFS_BLOCK, pa, FALSE, &resid);
    if (e->GptRdSt != 0) {
        e->GptCheck = 0xF2;
        return;
    }
    for (i = 0; i < 16; i++) {                                       /* v0.7: disk GUID = unique ID source */
        e->DiskGuid[i] = b[56 + i];
        if (b[56 + i] != 0) {
            e->GuidOk = 1;
        }
    }
    if (b[0] != 'E' || b[1] != 'F' || b[2] != 'I') {
        e->GuidOk = 0;
    }
    e->GptCheck = CheckGpt(b, (ULONG64)e->ExpLastLba);
    if (e->GptCheck != 0) {
        return;                                                      /* layout not as planned: stay read-only */
    }
    e->FenceOk = 1;

#if KUFS_SELF_WRTEST
    {
        PUCHAR w = b + 0x8000, r = b + 0x9000;
        static const char tag[] = "KLIMTUFS v0.5 WRITE TEST LBA 64573184";
        for (i = 0; i < KUFS_BLOCK; i++) {
            w[i] = (UCHAR)(i * 7 + 0x5A);
        }
        for (i = 0; i < sizeof(tag); i++) {
            w[i] = (UCHAR)tag[i];
        }
        PutBe32(w + 0xFFC, 0x4B554653);                              /* 'KUFS' trailer */
        Zero(r, KUFS_BLOCK);
        cdb[0] = 0x2A; cdb[1] = 0; PutBe32(cdb + 2, (ULONG)KUFS_WRTEST_LBA); cdb[6] = 0; cdb[7] = 0; cdb[8] = 1; cdb[9] = 0;
        e->SelfWrSt = SelfIo(e, KUFS_EXPOSE_LU, cdb, 10, KUFS_BLOCK, pa + 0x8000, TRUE, &resid);
        cdb[0] = 0x28;
        e->SelfWrRdSt = SelfIo(e, KUFS_EXPOSE_LU, cdb, 10, KUFS_BLOCK, pa + 0x9000, FALSE, &resid);
        e->SelfWrCmp = 0;
        for (i = 0; i < KUFS_BLOCK; i++) {
            if (w[i] != r[i]) {
                e->SelfWrCmp = i + 1;                                /* first mismatching byte + 1 */
                break;
            }
        }
        if (e->SelfWrSt != 0 || e->SelfWrRdSt != 0) {
            e->SelfWrCmp = 0xFFFFFFFF;
        }
    }
#else
    UNREFERENCED_PARAMETER(cdb);
#endif
}

static VOID SelfTest(PKUFS_EXT e)
{
    static const UCHAR RepLuns0[12] = { 0xA0, 0, 0x00, 0, 0, 0, 0, 0, 0x01, 0x00, 0, 0 };   /* select 00h, 256 B */
    static const UCHAR RepLuns2[12] = { 0xA0, 0, 0x02, 0, 0, 0, 0, 0, 0x01, 0x00, 0, 0 };   /* select 02h, 256 B */
    static const UCHAR Inq[6]       = { 0x12, 0, 0, 0, 36, 0 };                            /* INQUIRY, 36 B */
    PUCHAR scr = e->Uc + SCRATCH_OFF;
    ULONG i;

    e->SelfRlSt = SelfCmd(e, 0, RepLuns0, 12, 256, 0x000, &e->SelfRlResid);
    for (i = 0; i < 8; i++) {
        e->SelfRl[i] = GetBe32(scr + 0x000 + i * 4);
    }
    e->SelfRl2St = SelfCmd(e, 0, RepLuns2, 12, 256, 0x100, &e->SelfRl2Resid);
    for (i = 0; i < 4; i++) {
        e->SelfRl2[i] = GetBe32(scr + 0x100 + i * 4);
    }
    e->SelfInqSt = SelfCmd(e, 0, Inq, 6, 36, 0x200, &e->SelfInqResid);
    for (i = 0; i < 8; i++) {
        e->SelfInq[i] = GetBe32(scr + 0x200 + i * 4);
    }
    /* LUN mask from the select-00h list: peripheral-device addressing entries (byte 0 bits 7:6 = 00) */
    e->LunMask = 0;
    if (e->SelfRlSt != 0xFFFFFFFF && (e->SelfRlSt >> 16) == 0) {
        ULONG len = GetBe32(scr), off;
        if (len > 248) {
            len = 248;
        }
        for (off = 8; off + 8 <= 8 + len; off += 8) {
            if ((scr[off] & 0xC0) == 0 && scr[off + 1] < MAX_LUNS) {
                e->LunMask |= 1u << scr[off + 1];
            }
        }
    }
    {   /* READ CAPACITY(10) of the first 3 LUs in the mask */
        static const UCHAR Cap10[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        ULONG lun, n = 0, resid;
        for (lun = 0; lun < MAX_LUNS && n < 3; lun++) {
            if ((e->LunMask & (1u << lun)) == 0) {
                continue;
            }
            e->SelfCapSt = SelfCmd(e, (UCHAR)lun, Cap10, 10, 8, 0x300 + n * 0x40, &resid);
            e->SelfCap[n][0] = GetBe32(scr + 0x300 + n * 0x40);
            e->SelfCap[n][1] = GetBe32(scr + 0x300 + n * 0x40 + 4);
            n++;
        }
    }
    SelfTestV5(e);
    Zero(Utrd(e, SELF_SLOT), 32);
    Wr(e, R_IS, Rd(e, R_IS));
    e->SelfDone = 1;
}

/* Legacy Storport timer (half-duplex: synchronized with the ISR). Reaps finished slots even without an interrupt. */
static VOID KufsPollTimer(PVOID DevExt)
{
    PKUFS_EXT e = (PKUFS_EXT)DevExt;

    if (e->PollStop != 0) {
        return;
    }
    e->PollTicks++;
    if (e->Ready && e->Busy != 0) {
        (VOID)ReapDone(e, TRUE);
    }
    StorPortNotification(RequestTimerCall, e, KufsPollTimer, (ULONG)POLL_US);
}

static BOOLEAN HwSetup(PKUFS_EXT e)
{
    ULONG64 utrl = (ULONG64)e->UcPa.QuadPart;
    ULONG64 utmrl = utrl + 0x400;
    ULONG hcs = Rd(e, R_HCS);

    if ((Rd(e, R_HCE) & 1) == 0 || (hcs & 0x0F) != 0x0F) {
        e->InitCode = 4;                            /* not a live handoff (needs KlimtUfsDxe v6.3, mode 2) */
        return FALSE;
    }
    (VOID)WaitZero(e, R_UTRLDBR, 0xFFFFFFFF, 100000);
    (VOID)WaitZero(e, R_UTMRLDBR, 0xFF, 100000);
    Wr(e, R_IE, 0);
    Wr(e, R_IS, Rd(e, R_IS));
    Wr(e, R_UTRIACR, 0);
    Wr(e, R_UTRLRSR, 0);
    Wr(e, R_UTMRLRSR, 0);
    StorPortStallExecution(10);
    Wr(e, R_UTRLBA, (ULONG)utrl);
    Wr(e, R_UTRLBAU, (ULONG)(utrl >> 32));
    Wr(e, R_UTMRLBA, (ULONG)utmrl);
    Wr(e, R_UTMRLBAU, (ULONG)(utmrl >> 32));
    Wr(e, R_UTRLRSR, 1);
    Wr(e, R_UTMRLRSR, 1);
    if (!e->SelfDone) {
        SelfTest(e);                                /* IE is still 0: polled, before Storport sends anything */
    }
    e->Busy = 0;
    e->Ready = 1;
    e->InitCode = 0;
    Wr(e, R_IE, IE_MASK);
    e->PollStop = 0;
    StorPortNotification(RequestTimerCall, e, KufsPollTimer, (ULONG)POLL_US);
    return TRUE;
}

static BOOLEAN KufsInitialize(PVOID DevExt)
{
    PKUFS_EXT e = (PKUFS_EXT)DevExt;
    BOOLEAN ok = HwSetup(e);

    (VOID)StorPortEnablePassiveInitialization(e, KufsPassiveInit);    /* registry diagnostics, also on failure */
    return ok;
}

/* ------------------------------------------------------------------------------------------------------------ */

static VOID Complete(PKUFS_EXT e, PSCSI_REQUEST_BLOCK Srb, UCHAR Status)
{
    Srb->SrbStatus = Status;
    if (Srb->Function == SRB_FUNCTION_EXECUTE_SCSI && e->TraceCount < TRACE_N) {
        e->Trace[e->TraceCount++] = ((ULONG)Srb->Lun << 24) | ((ULONG)Srb->Cdb[0] << 16) | ((ULONG)Status << 8) | Srb->ScsiStatus;
    }
    StorPortNotification(RequestComplete, e, Srb);
}

/* CHECK CONDITION with fixed-format sense: key / ASC (ASCQ 0). 05/20 invalid opcode, 05/24 invalid field, 07/27 write protected */
static UCHAR SenseReply(PSCSI_REQUEST_BLOCK Srb, UCHAR Key, UCHAR Asc)
{
    PUCHAR sb = (PUCHAR)Srb->SenseInfoBuffer;
    ULONG i;

    Srb->ScsiStatus = 0x02;
    Srb->DataTransferLength = 0;
    if (sb == NULL || Srb->SenseInfoBufferLength < 14) {
        return SRB_STATUS_ERROR;
    }
    for (i = 0; i < Srb->SenseInfoBufferLength && i < 18; i++) {
        sb[i] = 0;
    }
    sb[0] = 0x70;                                   /* current error, fixed format */
    sb[2] = Key;
    sb[7] = 0x0A;                                   /* additional sense length */
    sb[12] = Asc;
    Srb->SenseInfoBufferLength = (UCHAR)((Srb->SenseInfoBufferLength < 18) ? Srb->SenseInfoBufferLength : 18);
    return SRB_STATUS_ERROR | SRB_STATUS_AUTOSENSE_VALID;
}

/* v0.6: MODE SENSE log (first 8 per boot) */
static VOID MsLog(PKUFS_EXT e, PSCSI_REQUEST_BLOCK Srb, ULONG outcome, const UCHAR *data, ULONG len)
{
    ULONG n = e->MsCount;
    e->MsCount++;
    if (n >= 8) {
        return;
    }
    e->Ms[n] = ((ULONG)Srb->Cdb[0] << 24) | ((ULONG)Srb->Cdb[2] << 16) | ((ULONG)Srb->Cdb[3] << 8) | outcome;
    e->MsHdr[n] = (data != NULL && len >= 4) ? GetBe32(data) : 0xFFFFFFFF;
}

/* v0.6: minimal mode parameter header for a MODE SENSE the device rejected (WP = 0, no block descriptors, no pages) */
static BOOLEAN ModeSenseSynth(PKUFS_EXT e, PSCSI_REQUEST_BLOCK Srb)
{
    PUCHAR b = (PUCHAR)Srb->DataBuffer;
    ULONG hl = (Srb->Cdb[0] == 0x5A) ? 8 : 4, i;

    if (b == NULL || Srb->DataTransferLength < hl || (Srb->SrbFlags & SRB_FLAGS_DATA_IN) == 0) {
        return FALSE;
    }
    for (i = 0; i < hl; i++) {
        b[i] = 0;
    }
    if (hl == 8) {
        b[1] = 6;                                   /* MODE DATA LENGTH = 8 - 2 */
    } else {
        b[0] = 3;                                   /* MODE DATA LENGTH = 4 - 1 */
    }
    CleanDcache(e, b, hl);
    Srb->DataTransferLength = hl;
    Srb->ScsiStatus = 0;
    e->MsSynth++;
    return TRUE;
}

/* v0.7 */
static BOOLEAN IsInqVpd(PSCSI_REQUEST_BLOCK Srb)
{
    return (BOOLEAN)(Srb->Cdb[0] == 0x12 && Srb->CdbLength >= 6 && (Srb->Cdb[1] & 0x01) != 0);
}

static ULONG InqAlloc(PSCSI_REQUEST_BLOCK Srb)
{
    ULONG a = ((ULONG)Srb->Cdb[3] << 8) | Srb->Cdb[4];
    return (a < Srb->DataTransferLength) ? a : Srb->DataTransferLength;
}

static VOID VpdLog(PKUFS_EXT e, PSCSI_REQUEST_BLOCK Srb, ULONG outcome, ULONG len)
{
    ULONG n = e->VpdCount;
    e->VpdCount++;
    if (n < 8) {
        e->Vpd[n] = ((ULONG)Srb->Cdb[2] << 16) | (outcome << 8) | (len & 0xFF);
    }
}

/* Answer VPD 80h / 83h locally (device failed it). TRUE = Srb->DataTransferLength set, caller completes. */
static BOOLEAN VpdSynthSrb(PKUFS_EXT e, PSCSI_REQUEST_BLOCK Srb, ULONG outcome)
{
    UCHAR vp[24];
    ULONG i, n;
    PUCHAR b = (PUCHAR)Srb->DataBuffer;

    if (!IsInqVpd(Srb) || (Srb->Cdb[2] != 0x80 && Srb->Cdb[2] != 0x83) || b == NULL ||
        (Srb->SrbFlags & SRB_FLAGS_DATA_IN) == 0 || InqAlloc(Srb) < 4) {
        return FALSE;
    }
    for (i = 0; i < 24; i++) {
        vp[i] = (UCHAR)(e->SelfInq[2 + i / 4] >> (24 - 8 * (i % 4)));
    }
    n = VpdBuild(Srb->Cdb[2], e->DiskGuid, vp, b, InqAlloc(Srb));
    if (n == 0) {
        return FALSE;
    }
    CleanDcache(e, b, n);
    Srb->DataTransferLength = n;
    Srb->ScsiStatus = 0;
    Srb->SenseInfoBufferLength = 0;
    e->VpdSynth++;
    VpdLog(e, Srb, outcome, n);
    return TRUE;
}

static VOID FinishSlot(PKUFS_EXT e, ULONG slot, PSCSI_REQUEST_BLOCK Srb)
{
    PUCHAR d = Utrd(e, slot);
    PUCHAR rsp = Ucd(e, slot) + RSP_OFF;
    ULONG ocs = d[8];
    ULONG resid, senseLen, copy, i;

    e->Completed++;
    if (ocs != 0) {
        e->OcsErrors++;
        e->LastOcs = ocs;
        if (e->FirstErr == 0) e->FirstErr = ((ULONG)Srb->Cdb[0] << 16) | ocs;
        Complete(e, Srb, SRB_STATUS_ERROR);
        return;
    }
    if (rsp[0] != 0x21 || rsp[6] != 0) {            /* not a RESPONSE UPIU or target failure */
        e->LastOcs = 0x100 | rsp[6];
        if (e->FirstErr == 0) e->FirstErr = ((ULONG)Srb->Cdb[0] << 16) | 0x100 | rsp[6];
        if (rsp[0] == 0x21) {                       /* v0.5: Target Failure -> ILLEGAL REQUEST ("not supported") */
            e->TargetFailures++;
            if (VpdSynthSrb(e, Srb, 4)) {                                                   /* v0.7 */
                Complete(e, Srb, SRB_STATUS_SUCCESS);
                return;
            }
            if (IsInqVpd(Srb)) VpdLog(e, Srb, 3, 0);
            if ((Srb->Cdb[0] == 0x5A || Srb->Cdb[0] == 0x1A) && ModeSenseSynth(e, Srb)) {   /* v0.6 */
                MsLog(e, Srb, 2, (const UCHAR *)Srb->DataBuffer, Srb->DataTransferLength);
                Complete(e, Srb, SRB_STATUS_SUCCESS);
                return;
            }
            if (Srb->Cdb[0] == 0x5A || Srb->Cdb[0] == 0x1A) MsLog(e, Srb, 3, NULL, 0);
            Complete(e, Srb, SenseReply(Srb, 0x05, 0x24));
            return;
        }
        Complete(e, Srb, SRB_STATUS_ERROR);
        return;
    }
    Srb->ScsiStatus = rsp[7];
    e->LastRspFlags = rsp[1];
    if (rsp[7] == 0) {                              /* GOOD */
        ULONG got = Srb->DataTransferLength;
        BOOLEAN under = FALSE;
        resid = GetBe32(rsp + 12);
        if ((rsp[1] & 0x20) && resid != 0 && resid <= Srb->DataTransferLength) {   /* U = underflow (0x20) */
            got -= resid;
            under = TRUE;
        }
        if ((Srb->SrbFlags & SRB_FLAGS_DATA_IN) && got != 0 && Srb->DataBuffer != NULL) {
            RtlCopyMemory(Srb->DataBuffer, e->Bounce[slot], got);   /* non-cached bounce -> SRB buffer */
            CleanDcache(e, Srb->DataBuffer, got);                    /* to memory, survives any invalidate */
            e->BounceIn++;
        }
        if (IsInqVpd(Srb) && (Srb->SrbFlags & SRB_FLAGS_DATA_IN) && Srb->DataBuffer != NULL) {   /* v0.7 */
            PUCHAR b = (PUCHAR)Srb->DataBuffer;
            ULONG outcome = under ? 1 : 0;
            if (Srb->Cdb[2] == 0x00 && got >= 4) {
                ULONG k, added = 0, nl;
                if (e->VpdCount == 0 || (e->VpdDev[0] == 0 && e->VpdDev[1] == 0)) {
                    for (k = 0; k < 8; k++) {
                        UCHAR pc = (UCHAR)((4 + k < got && k < (((ULONG)b[2] << 8) | b[3])) ? b[4 + k] : 0);
                        e->VpdDev[k / 4] |= (ULONG)pc << (24 - 8 * (k % 4));
                    }
                }
                nl = VpdAddPages(b, got, InqAlloc(Srb), &added);
                if (added != 0) {
                    e->VpdAdded |= added;
                    CleanDcache(e, b, nl);
                    got = nl;
                    under = (BOOLEAN)(got < Srb->DataTransferLength);
                    outcome = 2;
                }
            }
            VpdLog(e, Srb, outcome, got);
        }
        if (Srb->Cdb[0] == 0x5A || Srb->Cdb[0] == 0x1A) {   /* v0.6: log what the device returned (WP bit etc.) */
            MsLog(e, Srb, under ? 1 : 0, (Srb->SrbFlags & SRB_FLAGS_DATA_IN) ? (const UCHAR *)Srb->DataBuffer : NULL, got);
        }
        if (under) {
            Srb->DataTransferLength = got;
            Complete(e, Srb, SRB_STATUS_DATA_OVERRUN);
            return;
        }
        Complete(e, Srb, SRB_STATUS_SUCCESS);
        return;
    }
    if (rsp[7] == 0x02 && VpdSynthSrb(e, Srb, 5)) {   /* v0.7: device has no VPD 80h/83h */
        Complete(e, Srb, SRB_STATUS_SUCCESS);
        return;
    }
    if (IsInqVpd(Srb)) VpdLog(e, Srb, 3, 0);
    if (Srb->Cdb[0] == 0x5A || Srb->Cdb[0] == 0x1A) MsLog(e, Srb, 3, NULL, 0);
    e->ScsiErrors++;
    e->LastStatus = rsp[7];
    if (e->FirstErr == 0) e->FirstErr = ((ULONG)Srb->Cdb[0] << 16) | 0x200 | rsp[7];
    if (rsp[7] == 0x02 && Srb->SenseInfoBuffer != NULL && Srb->SenseInfoBufferLength != 0) {   /* CHECK CONDITION */
        senseLen = ((ULONG)rsp[32] << 8) | rsp[33];
        if (senseLen > 18 + 0x80) {
            senseLen = 18;
        }
        copy = (senseLen < Srb->SenseInfoBufferLength) ? senseLen : Srb->SenseInfoBufferLength;
        for (i = 0; i < copy; i++) {
            ((PUCHAR)Srb->SenseInfoBuffer)[i] = rsp[34 + i];
        }
        Srb->SenseInfoBufferLength = (UCHAR)copy;
        Complete(e, Srb, SRB_STATUS_ERROR | SRB_STATUS_AUTOSENSE_VALID);
        return;
    }
    Complete(e, Srb, SRB_STATUS_ERROR);
}

/* Reap every slot whose doorbell bit the controller cleared. Each SRB is claimed exactly once (ISR or poll). */
static ULONG ReapDone(PKUFS_EXT e, BOOLEAN FromPoll)
{
    ULONG busy = (ULONG)e->Busy;
    ULONG done, slot, n = 0;
    PSCSI_REQUEST_BLOCK s;

    if (busy == 0) {
        return 0;
    }
    done = busy & ~Rd(e, R_UTRLDBR);
    for (slot = 0; slot < NUTRS && done != 0; slot++) {
        if ((done & (1u << slot)) == 0) {
            continue;
        }
        done &= ~(1u << slot);
        s = (PSCSI_REQUEST_BLOCK)InterlockedExchangePointer(&e->Slot[slot], NULL);
        if (s == NULL) {
            continue;
        }
        (VOID)InterlockedAnd(&e->Busy, (LONG)~(1u << slot));
        FinishSlot(e, slot, s);
        if (FromPoll) {
            e->PollCompleted++;
        } else {
            e->IrqCompleted++;
        }
        n++;
    }
    return n;
}

/* Abort everything in flight: clear the slots in the controller, complete each SRB we own with BUS_RESET. */
static VOID AbortAll(PKUFS_EXT e)
{
    ULONG slot, busy = (ULONG)e->Busy;
    PSCSI_REQUEST_BLOCK s;

    if (busy == 0) {
        return;
    }
    Wr(e, R_UTRLCLR, ~busy);                        /* writing 0 to a bit aborts that slot */
    (VOID)WaitZero(e, R_UTRLDBR, busy, 10000);
    for (slot = 0; slot < NUTRS; slot++) {
        s = (PSCSI_REQUEST_BLOCK)InterlockedExchangePointer(&e->Slot[slot], NULL);
        if (s != NULL) {
            Complete(e, s, SRB_STATUS_BUS_RESET);
        }
    }
    (VOID)InterlockedExchange(&e->Busy, 0);
}

static UCHAR IllegalOpcode(PSCSI_REQUEST_BLOCK Srb)
{
    return SenseReply(Srb, 0x05, 0x20);             /* ILLEGAL REQUEST / INVALID COMMAND OPERATION CODE */
}

static UCHAR StartScsi(PKUFS_EXT e, PSCSI_REQUEST_BLOCK Srb)
{
    ULONG slot, i, dd, flags, n, len;
    PUCHAR d, c;

    if (!e->Ready) {
        return SRB_STATUS_NO_HBA;
    }
    if (Srb->PathId != 0 || Srb->TargetId != 0) {
        return SRB_STATUS_SELECTION_TIMEOUT;
    }
    if (Srb->Lun != 0 || (e->LunMask & (1u << KUFS_EXPOSE_LU)) == 0) {   /* v0.5: Windows LUN 0 = device LU 2 only */
        e->LunRejected++;
        return SRB_STATUS_INVALID_LUN;
    }
    if (KUFS_FAIL_REPORT_LUNS && Srb->Cdb[0] == 0xA0) {   /* REPORT LUNS: make Storport scan with INQUIRY */
        e->RlFailed++;
        return IllegalOpcode(Srb);
    }
    {   /* v0.5: allow-list and write fence */
        ULONG cls = OpClass(Srb->Cdb[0]);
        ULONG64 wlba;
        if (cls == OPC_LOCAL) {
            e->LocalOps++;
            Srb->DataTransferLength = 0;
            Srb->ScsiStatus = 0;
            return SRB_STATUS_SUCCESS;
        }
        if (cls == OPC_DENY) {
            e->OpDenied++;
            if (e->FirstOpDenied == 0) e->FirstOpDenied = 0x100 | Srb->Cdb[0];
            return IllegalOpcode(Srb);
        }
        if (cls == OPC_WRITE) {
            if (!WriteAllowed(e->FenceOk, Srb->Cdb, Srb->CdbLength, Srb->DataTransferLength, &wlba)) {
                e->FenceDenied++;
                if (e->FirstDenied == 0) {
                    e->FirstDenied = 0x100 | Srb->Cdb[0];
                    e->FirstDeniedLba = (ULONG)wlba;
                }
                return SenseReply(Srb, 0x07, 0x27);   /* DATA PROTECT / WRITE PROTECTED */
            }
            e->FenceAllowed++;
        }
    }
    len = Srb->DataTransferLength;
    if (len > MAX_XFER || (len != 0 && Srb->DataBuffer == NULL)) {
        return SRB_STATUS_INVALID_REQUEST;
    }
    for (slot = 0; slot < e->NumSlots; slot++) {
        if ((((ULONG)e->Busy) & (1u << slot)) == 0 && e->Slot[slot] == NULL) {
            break;
        }
    }
    if (slot == e->NumSlots) {
        return SRB_STATUS_BUSY;
    }

    if (Srb->SrbFlags & SRB_FLAGS_DATA_IN) {
        dd = 2; flags = 0x40;                       /* device -> host, R */
    } else if (Srb->SrbFlags & SRB_FLAGS_DATA_OUT) {
        dd = 1; flags = 0x20;                       /* host -> device, W */
    } else {
        dd = 0; flags = 0;
    }
    if (Srb->DataTransferLength == 0) {
        dd = 0; flags = 0;
    }

    c = Ucd(e, slot);
    Zero(c, PRDT_OFF);                              /* command + response areas */
    c[0] = 0x01;                                    /* COMMAND UPIU */
    c[1] = (UCHAR)flags;                            /* task attribute 0 = simple */
    c[2] = (UCHAR)KUFS_EXPOSE_LU;                   /* v0.5: Windows LUN 0 -> device LU 2 */
    c[3] = (UCHAR)slot;                             /* task tag */
    PutBe32(c + 12, Srb->DataTransferLength);       /* expected data transfer length */
    for (i = 0; i < Srb->CdbLength && i < 16; i++) {
        c[16 + i] = Srb->Cdb[i];
    }
    n = 0;
    if (dd != 0) {                                  /* one PRDT entry: the slot's non-cached bounce buffer */
        PUCHAR p = c + PRDT_OFF;
        if (dd == 1) {
            RtlCopyMemory(e->Bounce[slot], Srb->DataBuffer, len);   /* DATA-OUT: CPU copy, no cache question */
            e->BounceOut++;
        }
        *(PULONG)(p + 0)  = (ULONG)e->BouncePa[slot];
        *(PULONG)(p + 4)  = (ULONG)(e->BouncePa[slot] >> 32);
        *(PULONG)(p + 8)  = 0;
        *(PULONG)(p + 12) = ((len + 3) & ~3u) - 1;  /* DBC: DWORD granularity (bounce has room); EDTL stays exact */
        n = 1;
    }

    d = Utrd(e, slot);
    *(PULONG)(d + 0)  = (1u << 28) | (dd << 25) | (1u << 24);           /* CT=UFS, DD, I=1 */
    *(PULONG)(d + 4)  = 0;
    *(PULONG)(d + 8)  = 0x0F;                                           /* OCS: invalid until done */
    *(PULONG)(d + 12) = 0;
    *(PULONG)(d + 16) = (ULONG)UcdPa(e, slot);
    *(PULONG)(d + 20) = (ULONG)(UcdPa(e, slot) >> 32);
    *(PULONG)(d + 24) = ((RSP_OFF / 4) << 16) | ((PRDT_OFF - RSP_OFF) / 4);   /* RUO | RUL (DWORDs) */
    *(PULONG)(d + 28) = ((PRDT_OFF / 4) << 16) | n;                     /* PRDTO | PRDTL */

    e->Slot[slot] = Srb;
    e->Issued++;
    e->LastOp = Srb->Cdb[0];
    __dmb(_ARM64_BARRIER_SY);                       /* descriptors visible before the doorbell */
    Wr(e, R_UTRLDBR, 1u << slot);
    (VOID)InterlockedOr(&e->Busy, (LONG)(1u << slot));   /* after the doorbell: a reaper never sees a half-built slot */
    return SRB_STATUS_PENDING;
}

static BOOLEAN KufsStartIo(PVOID DevExt, PSCSI_REQUEST_BLOCK Srb)
{
    PKUFS_EXT e = (PKUFS_EXT)DevExt;
    UCHAR st;

    e->StartIoCalls++;
    e->LastFunction = Srb->Function;
    if (Srb->Function < 32) {
        e->SeenFuncLo |= 1u << Srb->Function;
    } else if (Srb->Function < 64) {
        e->SeenFuncHi |= 1u << (Srb->Function - 32);
    }
    switch (Srb->Function) {
    case SRB_FUNCTION_EXECUTE_SCSI:
        st = StartScsi(e, Srb);
        if (st != SRB_STATUS_PENDING) {
            Complete(e, Srb, st);
        }
        break;
    case SRB_FUNCTION_RESET_BUS:
    case SRB_FUNCTION_RESET_DEVICE:
    case SRB_FUNCTION_RESET_LOGICAL_UNIT:
    case SRB_FUNCTION_ABORT_COMMAND:
        e->Resets++;
        AbortAll(e);                                /* the reset SRB itself is not in a slot */
        Complete(e, Srb, SRB_STATUS_SUCCESS);
        break;
    case SRB_FUNCTION_FLUSH:
    case SRB_FUNCTION_SHUTDOWN:
    case SRB_FUNCTION_POWER:
    case SRB_FUNCTION_PNP:
        Complete(e, Srb, SRB_STATUS_SUCCESS);       /* nothing to do */
        break;
    default:
        Complete(e, Srb, SRB_STATUS_INVALID_REQUEST);   /* WMI, IO_CONTROL, ...: not supported */
        break;
    }
    return TRUE;
}

static BOOLEAN KufsInterrupt(PVOID DevExt)
{
    PKUFS_EXT e = (PKUFS_EXT)DevExt;
    ULONG is;

    if (e->Regs == NULL) {
        return FALSE;
    }
    is = Rd(e, R_IS);
    if ((is & IE_MASK) == 0) {
        return FALSE;
    }
    Wr(e, R_IS, is);                                /* W1C */
    e->IsrCount++;
    if (is & IS_ERRORS) {
        e->ErrIrqs++;
        e->LastErrIs = is;
    }
    (VOID)ReapDone(e, FALSE);
    return TRUE;
}

static BOOLEAN KufsResetBus(PVOID DevExt, ULONG PathId)
{
    PKUFS_EXT e = (PKUFS_EXT)DevExt;

    UNREFERENCED_PARAMETER(PathId);
    e->Resets++;
    AbortAll(e);
    return TRUE;
}

static SCSI_ADAPTER_CONTROL_STATUS KufsAdapterControl(PVOID DevExt, SCSI_ADAPTER_CONTROL_TYPE Ct, PVOID Param)
{
    PKUFS_EXT e = (PKUFS_EXT)DevExt;
    PSCSI_SUPPORTED_CONTROL_TYPE_LIST l;

    switch (Ct) {
    case ScsiQuerySupportedControlTypes:
        l = (PSCSI_SUPPORTED_CONTROL_TYPE_LIST)Param;
        if (l->MaxControlType > ScsiQuerySupportedControlTypes) l->SupportedTypeList[ScsiQuerySupportedControlTypes] = TRUE;
        if (l->MaxControlType > ScsiStopAdapter)                l->SupportedTypeList[ScsiStopAdapter] = TRUE;
        if (l->MaxControlType > ScsiRestartAdapter)             l->SupportedTypeList[ScsiRestartAdapter] = TRUE;
        return ScsiAdapterControlSuccess;
    case ScsiStopAdapter:                           /* keep the link: only stop our use of it */
        e->DiagStop = 1;
        e->PollStop = 1;
        if (e->Regs != NULL) {
            Wr(e, R_IE, 0);
            e->Ready = 0;
        }
        return ScsiAdapterControlSuccess;
    case ScsiRestartAdapter:
        return HwSetup(e) ? ScsiAdapterControlSuccess : ScsiAdapterControlUnsuccessful;
    default:
        return ScsiAdapterControlUnsuccessful;
    }
}

ULONG DriverEntry(PVOID DriverObject, PVOID RegistryPath);

ULONG DriverEntry(PVOID DriverObject, PVOID RegistryPath)
{
    HW_INITIALIZATION_DATA h;
    union {                                         /* since Win8 HwFindAdapter is a PVOID (physical or virtual    */
        PHW_FIND_ADAPTER Fn;                        /* miniport); assigning a function pointer to it is C4152 under */
        PVOID            Ptr;                       /* /W4 /WX, so hand it over through a union: no conversion.     */
    } fa;

    RtlZeroMemory(&h, sizeof(h));
    fa.Ptr = NULL;
    fa.Fn  = KufsFindAdapter;
    h.HwInitializationDataSize = (ULONG)sizeof(HW_INITIALIZATION_DATA);
    h.AdapterInterfaceType     = ACPIBus;          /* same as storufs (0x11) */
    h.HwInitialize             = KufsInitialize;
    h.HwStartIo                = KufsStartIo;
    h.HwInterrupt              = KufsInterrupt;
    h.HwFindAdapter            = fa.Ptr;
    h.HwResetBus               = KufsResetBus;
    h.HwAdapterControl         = KufsAdapterControl;
    h.DeviceExtensionSize      = (ULONG)sizeof(KUFS_EXT);
    h.NumberOfAccessRanges     = 1;
    h.MapBuffers               = STOR_MAP_ALL_BUFFERS_INCLUDING_READ_WRITE;
    h.NeedPhysicalAddresses    = TRUE;
    h.TaggedQueuing            = TRUE;
    h.AutoRequestSense         = TRUE;
    h.MultipleRequestPerLu     = TRUE;
    return StorPortInitialize(DriverObject, RegistryPath, &h, NULL);
}
