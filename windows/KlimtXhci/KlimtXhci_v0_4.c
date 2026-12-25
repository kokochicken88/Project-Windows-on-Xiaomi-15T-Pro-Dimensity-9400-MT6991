// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  KlimtXhci v0.4 (2026-11-16) - root hub start: the real cause.
  An ETW/WPP boot trace of usbhub3 + ucx01000 (PE v0.30 -XhciTrace, decoded with the public symbols) showed that
  the hub DID send Set Port Power / Get Port Status / Get Hub Status, but UCX completed each one at once with
  STATUS_CANCELLED and the WPP message "Unexpected Request" (ucx01000!RootHub_EvtControlTxHandler). What UCX does
  (OS 10.0.26300, ARM64): for every hub-class request it calls the matching INDIVIDUAL
  callback of UCX_ROOTHUB_CONFIG (ClearHubFeature, ClearPortFeature, GetHubStatus, GetPortStatus, SetHubFeature,
  SetPortFeature, GetPortErrorCount); if that pointer is NULL the request is rejected as "Unexpected". Only requests
  that match none of those seven reach EvtRootHubControlUrb. v0.1..v0.3 used
  UCX_ROOTHUB_CONFIG_INIT_WITH_CONTROL_URB_HANDLER (seven NULLs) -> every hub request was rejected -> hub reset ->
  9 controller resets -> Code 43. UcxRootHubCreate only copies the config (no exclusivity check), so v0.4 sets all
  seven individual callbacks AND EvtRootHubControlUrb to the same handler KxRhControlUrb (it decodes the setup
  packet itself). Nothing else changed.

  KlimtXhci v0.3 (2026-11-16) - root hub start, second try.
  v0.2 on the phone: UCX asked GetInfo, USB2 port info (info size 20), USB3 port info (info size 24 = the _EX layout
  with SuperSpeedPlus speed table), 5 capability queries, then 9 controller resets, never a single root hub URB
  (no interrupt transfer, no control transfer) -> the hub fails while building the root hub from our port info,
  before it talks to the ports. Device Manager: USB Root Hub (USB 3.0) Code 43 "The USB hub failed to reset".
  Our USB3 port (xHCI port 1) said MinorRevision 0x20 = USB 3.2 but gave no speed table. v0.3:
    - the USB3 port is reported as plain USB 3.0 (MinorRevision 0) and, in the _EX layout, SpeedsCount 0;
    - Parameters\NoSsPort = 1 (PE -XhciNoSs) hides the USB3 port completely (NumberOf30Ports 0): the Type-C socket of
      this phone has no SuperSpeed pins, the port can never be used;
    - unknown capability GUIDs answer STATUS_NOT_IMPLEMENTED (known-but-unsupported ones STATUS_NOT_SUPPORTED);
    - event 36 logs each capability answer, event 37 logs NoSsPort.

  KlimtXhci v0.2 (2026-11-16) - fixes the root hub start of v0.1.
  v0.1 on the phone (2026-11-16): HCRST + NoOp OK, events arrive by interrupt (7 of 7), port 2 connect/disconnect seen,
  but the root hub never sent a single control URB and UCX asked for a controller reset 9 times. Most likely cause:
  the root hub interrupt transfer was forwarded to a manual queue of OUR device (WdfRequestForwardToIoQueue), but the
  request belongs to the UCX root hub queue -> the forward fails -> the request was completed with an error -> the hub
  gives up and UCX resets the controller. v0.2 keeps the one pending interrupt transfer itself (marked cancelable)
  instead of forwarding it. More diagnostics: events 31..36 (port info calls, interrupt transfer arrivals / results,
  control URB arrivals, capability queries, reset count), counters RhIntReqs / RhIntFails / CapQueries / Resets.

  KlimtXhci v0.1 (2026-11-15) - own UCX xHCI host controller driver for klimt (Xiaomi 15T Pro, MT6991), Windows on ARM.

  Why: the inbox usbxhci.sys never fills the MediaTek periodic-bandwidth words (endpoint context dword 5/6) when it
  configures an interrupt endpoint, and the MTK xHC caches the context at Configure Endpoint time (KlimtUsbC v0.2
  patched it afterwards: no effect). So mice, keyboards and USB tethering (all need an interrupt endpoint) never work.
  This driver replaces usbxhci for ACPI\PNP0D10 (MMIO 0x16700000, SPI 0x258) and writes dw5/dw6 exactly like the
  working UEFI driver KlimtXhciDxe (KlimtMtkEpBw) in the input context of every Configure Endpoint.

  v0.1 scope (M1..M3 in one go):
    - HCRST, DCBAA + scratchpad, command ring, one event ring (interrupter 0), MSI-less level SPI + a 16 ms poll timer
      as a fallback (diagnostics tell which one delivered the events).
    - Root hub: all xHCI ports reported with their real numbers. USB2 ports work. USB3 ports are reported but kept
      unpowered (PP=0), so a SuperSpeed device falls back to high speed on the USB2 port (SS comes in a later version).
    - Control, bulk and interrupt transfers; one transfer in flight per endpoint (sequential WDF queue per endpoint);
      every transfer goes through a bounce buffer in a common buffer (no cache maintenance problems on a non-coherent
      SoC, ACPI _CCA 0). Isochronous: endpoints are accepted, transfers are rejected.
    - Slot / address / configure / evaluate / reset-endpoint / stop / set-dequeue / reset-device / disable-slot.
    - Hub support (TT fields, hub bit, MTK cs_count for LS/FS behind a TT).
  Safety:
    - Parameters\Mode: 2 = normal (default), 0 = do not start (device shows an error, nothing touched).
    - Boot guard: Parameters\GuardRunning is set when the controller starts and cleared after 30 s of operation
      (also cleared when the device is stopped in order, e.g. at shutdown); if it is still set at the next start (the previous boot died with us running), GuardTrips counts up and at 3
      the driver refuses to start (no crash loop). PE Fix -XhciRestore puts usbxhci back.
  Diagnostics: Services\KlimtXhci\Parameters, written every 2 s (see decode_klimtxhci_v0_1.ps1).

  Build: EWDK, KMDF 1.23, UCX 1.1 headers + ucx01000.lib (build_klimtxhci_v0_1.cmd).
*/

#include <ntddk.h>
#include <wdf.h>
#include <initguid.h>                  /* define the GUID_USB_CAPABILITY_* GUIDs in this file (selectany) */
#include <usb.h>
#include <usbspec.h>
#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(push)
#pragma warning(disable: 4201)      /* nameless struct/union inside the UCX 1.1 headers */
#endif
#include <ucxclass.h>
#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(pop)
#endif

#define KX_VERSION          0x00000004u
#define KX_TAG              'hXlK'

#define KX_MAX_PORTS        16
#define KX_MAX_SLOTS        64
#define KX_RING_TRBS        256u
#define KX_EV_TRBS          256u
#define KX_BIG              0x10000u
#define KX_SMALL            0x1000u
#define KX_POOL_SMALL       160
#define KX_POOL_BIG         48
#define KX_MAX_SCRATCH      64
#define KX_JOBS             128
#define KX_EVLOG            64
#define KX_MAX_COMP         32

/* ---- xHCI registers ---- */
#define CAP_CAPLENGTH       0x00
#define CAP_HCSPARAMS1      0x04
#define CAP_HCSPARAMS2      0x08
#define CAP_HCCPARAMS1      0x10
#define CAP_DBOFF           0x14
#define CAP_RTSOFF          0x18
#define OP_USBCMD           0x00
#define OP_USBSTS           0x04
#define OP_CRCR             0x18
#define OP_DCBAAP           0x30
#define OP_CONFIG           0x38
#define OP_PORTSC(p)        (0x400u + 0x10u * ((p) - 1u))
#define RT_IR0              0x20
#define IR_IMAN             0x00
#define IR_IMOD             0x04
#define IR_ERSTSZ           0x08
#define IR_ERSTBA           0x10
#define IR_ERDP             0x18

#define CMD_RS              0x1u
#define CMD_HCRST           0x2u
#define CMD_INTE            0x4u
#define CMD_HSEE            0x8u
#define STS_HCH             0x1u
#define STS_HSE             0x4u
#define STS_EINT            0x8u
#define STS_PCD             0x10u
#define STS_CNR             0x800u
#define STS_HCE             0x1000u

#define PS_CCS              (1u << 0)
#define PS_PED              (1u << 1)
#define PS_OCA              (1u << 3)
#define PS_PR               (1u << 4)
#define PS_PLS_SHIFT        5
#define PS_PLS_MASK         (0xFu << 5)
#define PS_PP               (1u << 9)
#define PS_SPEED_SHIFT      10
#define PS_LWS              (1u << 16)
#define PS_CSC              (1u << 17)
#define PS_PEC              (1u << 18)
#define PS_WRC              (1u << 19)
#define PS_OCC              (1u << 20)
#define PS_PRC              (1u << 21)
#define PS_PLC              (1u << 22)
#define PS_CEC              (1u << 23)
#define PS_CHANGES          (PS_CSC | PS_PEC | PS_WRC | PS_OCC | PS_PRC | PS_PLC | PS_CEC)
#define PS_KEEP             0x0E00C200u     /* PP, PIC, WCE/WDE/WOE: the only bits written back unchanged */

/* ---- TRBs ---- */
#define TRB_NORMAL          1u
#define TRB_SETUP           2u
#define TRB_DATA            3u
#define TRB_STATUS          4u
#define TRB_LINK            6u
#define TRB_ENABLE_SLOT     9u
#define TRB_DISABLE_SLOT    10u
#define TRB_ADDRESS_DEV     11u
#define TRB_CONFIG_EP       12u
#define TRB_EVAL_CTX        13u
#define TRB_RESET_EP        14u
#define TRB_STOP_EP         15u
#define TRB_SET_DEQ         16u
#define TRB_RESET_DEV       17u
#define TRB_NOOP_CMD        23u
#define TRB_EV_TRANSFER     32u
#define TRB_EV_CMD          33u
#define TRB_EV_PORT         34u
#define TRB_EV_HC           37u
#define TRB_TYPE(t)         ((t) << 10)
#define TRB_C               (1u << 0)
#define TRB_TC              (1u << 1)
#define TRB_ISP             (1u << 2)
#define TRB_IOC             (1u << 5)
#define TRB_IDT             (1u << 6)
#define TRB_BSR             (1u << 9)
#define TRB_DIR_IN          (1u << 16)

#define CC_SUCCESS          1u
#define CC_BABBLE           3u
#define CC_XACT             4u
#define CC_STALL            6u
#define CC_SHORT            13u
#define CC_STOPPED          26u
#define CC_STOPPED_LEN      27u
#define CC_TIMEOUT          0xFFu

#define XS_FULL             1u
#define XS_LOW              2u
#define XS_HIGH             3u
#define XS_SUPER            4u

#define EPT_CTRL            0u
#define EPT_ISO             1u
#define EPT_BULK            2u
#define EPT_INT             3u

/* ---- jobs for the PASSIVE worker thread ---- */
enum {
    J_NONE = 0, J_RH_CTRL, J_DEV_ENABLE, J_DEV_ADDRESS, J_DEV_RESET, J_DEV_DISABLE, J_DEV_UPDATE, J_HUBINFO,
    J_EP_CONFIG, J_EP_RESET, J_EP0_UPDATE, J_EP_CANCEL, J_EP_RECOVER, J_PORT_RESUME
};

typedef struct _KX_BUF {
    WDFCOMMONBUFFER Cb;
    PUCHAR          Va;
    ULONG64         Pa;
    ULONG           Len;
    BOOLEAN         InUse;
} KX_BUF, *PKX_BUF;

typedef struct _KX_RING {
    PKX_BUF Buf;
    ULONG   Enq;
    ULONG   Cycle;
} KX_RING, *PKX_RING;

typedef struct _KX_JOB {
    ULONG       Type;
    WDFREQUEST  Req;
    PVOID       Obj;
    WDFOBJECT   Ref;
    ULONG       Arg;
} KX_JOB;

struct _KX_UDEV;

typedef struct _KX_EP {
    struct _KX_DEV  *Dev;
    struct _KX_UDEV *Udev;
    UCXENDPOINT     Ucx;
    WDFQUEUE        Queue;
    ULONG           Dci;
    UCHAR           Addr;
    UCHAR           Type;
    UCHAR           Interval;
    UCHAR           SsBurst;
    USHORT          MpsRaw;
    USHORT          SsBytesPerInterval;
    BOOLEAN         Enabled;
    KX_RING         Ring;
    PKX_BUF         Bounce;
    /* transfer in flight (dev->Lock) */
    WDFREQUEST      Req;
    PURB            Urb;
    BOOLEAN         IsCtrl;
    BOOLEAN         DirIn;
    BOOLEAN         CancelReq;
    BOOLEAN         Short;
    ULONG           Total;
    ULONG           Done;
    ULONG           Chunk;
    ULONG64         DataTrbPa;
    ULONG64         LastTrbPa;
    ULONG           ErrCc;
} KX_EP, *PKX_EP;

typedef struct _KX_UDEV {
    struct _KX_DEV *Dev;
    UCXUSBDEVICE    Ucx;
    ULONG           Speed;          /* xHCI speed id */
    ULONG           Slot;
    ULONG           RootPort;
    ULONG           Route;
    ULONG           Depth;
    struct _KX_UDEV *TtHub;
    ULONG           TtPort;
    BOOLEAN         IsHub;
    BOOLEAN         Configured;
    ULONG           HubPorts;
    ULONG           HubTtt;
    ULONG           HubTts;
    ULONG           Ep0Mps;
    PKX_BUF         InCtx;
    PKX_BUF         OutCtx;
    PKX_EP          Ep[32];
} KX_UDEV, *PKX_UDEV;

typedef struct _KX_DEV {
    WDFDEVICE       Device;
    UCXCONTROLLER   Ucx;
    UCXROOTHUB      RootHub;
    WDFDMAENABLER   Dma;
    WDFINTERRUPT    Intr;
    WDFSPINLOCK     Lock;
    WDFSPINLOCK     PoolLock;
    WDFTIMER        Poll;
    WDFQUEUE        RhIntQueue;     /* unused since v0.2 (kept for layout) */
    WDFREQUEST      RhIntReq;       /* the pending root hub interrupt transfer (d->Lock) */
    ULONG           RhIntReqs, RhIntFails, CapQueries, Resets, RhCtrlIn, NoSs;
    FAST_MUTEX      CmdMutex;
    KEVENT          CmdDone;
    volatile LONG   HwReady;
    ULONG           Mode;

    PHYSICAL_ADDRESS RegPa;
    SIZE_T          MapLen;
    PUCHAR          Regs;
    PUCHAR          Op;
    PUCHAR          Rt;
    PUCHAR          Db;
    ULONG           CapLen, HcsP1, HcsP2, HccP1, DbOff, RtOff;
    ULONG           MaxSlots, MaxPorts, Csz, Ctx, MaxScratch;
    UCHAR           PortMajor[KX_MAX_PORTS + 1];
    UCHAR           PortMinor[KX_MAX_PORTS + 1];
    UCHAR           PortDepth[KX_MAX_PORTS + 1];
    BOOLEAN         SsPowered[KX_MAX_PORTS + 1];
    BOOLEAN         SuspendChange[KX_MAX_PORTS + 1];
    volatile LONG   RhReported;     /* port-change bits already handed to the hub and not yet cleared */
    ULONG           N2, N3;

    PKX_BUF         Dcbaa;
    PKX_BUF         ScratchArr;
    WDFCOMMONBUFFER ScratchCb[KX_MAX_SCRATCH];
    KX_RING         Cmd;
    PKX_BUF         Ev;
    PKX_BUF         Erst;
    ULONG           EvDeq;
    ULONG           EvCcs;
    BOOLEAN         RingsReady;

    volatile ULONG64 CmdTrbPa;
    volatile ULONG  CmdCc;
    volatile ULONG  CmdSlot;

    PKX_UDEV        SlotDev[256];

    KX_BUF          PoolS[KX_POOL_SMALL];
    KX_BUF          PoolB[KX_POOL_BIG];

    KSPIN_LOCK      JobLock;
    KEVENT          JobEvent;
    KX_JOB          Jobs[KX_JOBS];
    ULONG           JobHead, JobTail;
    PKTHREAD        Worker;
    volatile LONG   WorkerStop;

    /* diagnostics */
    ULONG           State;          /* 0 new, 1 prepared, 2 running, 3 stopped, 8 refused (mode/guard), 9 error */
    ULONG           InitStep, InitSts;
    ULONG           Intrs, PollRuns, PollEvents, Events, Xfers, XferErrs, Cmds, CmdTimeouts, Stray;
    ULONG           RhCtrl, RhInts, PortEvents, Slots, Configs, Cancels, Recovers, Unsupported, PoolFail, JobFull;
    ULONG           LastUsbSts, GuardTrips, AliveSec;
    ULONG           EvLog[KX_EVLOG];
    ULONG           EvCount;
    ULONG           EpLog[8];
    ULONG           EpLogCount;
} KX_DEV, *PKX_DEV;

typedef struct _KX_CTRL { PKX_DEV Dev; } KX_CTRL;
typedef struct _KX_QCTX { PKX_EP Ep; } KX_QCTX;
typedef struct _KX_RH { PKX_DEV Dev; } KX_RH;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KX_DEV, KxDevGet)
static struct _KX_DEV *gKxDev;      /* one MT6991 xHCI: used by the root hub interrupt cancel routine */
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KX_CTRL, KxCtrlGet)
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KX_RH, KxRhGet)
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KX_UDEV, KxUdevGet)
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KX_EP, KxEpGet)
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KX_QCTX, KxQGet)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD KxDeviceAdd;
EVT_WDF_OBJECT_CONTEXT_CLEANUP KxDeviceCleanup;
EVT_WDF_DEVICE_PREPARE_HARDWARE KxPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE KxReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY KxD0Entry;
EVT_WDF_DEVICE_D0_EXIT KxD0Exit;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL KxIoDeviceControl;
EVT_WDF_INTERRUPT_ISR KxIsr;
EVT_WDF_INTERRUPT_DPC KxDpc;
EVT_WDF_TIMER KxPollTimer;
EVT_UCX_CONTROLLER_QUERY_USB_CAPABILITY KxQueryUsbCapability;
EVT_UCX_CONTROLLER_GET_CURRENT_FRAMENUMBER KxGetFrameNumber;
EVT_UCX_CONTROLLER_USBDEVICE_ADD KxUsbDeviceAdd;
EVT_UCX_CONTROLLER_RESET KxControllerReset;
EVT_UCX_ROOTHUB_CONTROL_URB KxRhControlUrb;
EVT_UCX_ROOTHUB_INTERRUPT_TX KxRhInterruptTx;
EVT_WDF_REQUEST_CANCEL KxRhIntCancel;
EVT_UCX_ROOTHUB_GET_INFO KxRhGetInfo;
EVT_UCX_ROOTHUB_GET_20PORT_INFO KxRhGet20PortInfo;
EVT_UCX_ROOTHUB_GET_30PORT_INFO KxRhGet30PortInfo;
EVT_UCX_USBDEVICE_ENDPOINTS_CONFIGURE KxDevEndpointsConfigure;
EVT_UCX_USBDEVICE_ENABLE KxDevEnable;
EVT_UCX_USBDEVICE_DISABLE KxDevDisable;
EVT_UCX_USBDEVICE_RESET KxDevReset;
EVT_UCX_USBDEVICE_ADDRESS KxDevAddress;
EVT_UCX_USBDEVICE_UPDATE KxDevUpdate;
EVT_UCX_USBDEVICE_HUB_INFO KxDevHubInfo;
EVT_UCX_USBDEVICE_DEFAULT_ENDPOINT_ADD KxDevDefaultEndpointAdd;
EVT_UCX_USBDEVICE_ENDPOINT_ADD KxDevEndpointAdd;
EVT_UCX_ENDPOINT_PURGE KxEpPurge;
EVT_UCX_ENDPOINT_START KxEpStart;
EVT_UCX_ENDPOINT_ABORT KxEpAbort;
EVT_UCX_ENDPOINT_RESET KxEpReset;
EVT_UCX_ENDPOINT_OK_TO_CANCEL_TRANSFERS KxEpOkToCancel;
EVT_UCX_DEFAULT_ENDPOINT_UPDATE KxEp0Update;
EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL KxEpIo;
EVT_WDF_IO_QUEUE_STATE KxPurgeDone;
EVT_WDF_IO_QUEUE_STATE KxAbortDone;
EVT_WDF_REQUEST_CANCEL KxXferCancelRoutine;
EVT_WDF_OBJECT_CONTEXT_CLEANUP KxUdevCleanup;
EVT_WDF_OBJECT_CONTEXT_CLEANUP KxEpCleanup;
KSTART_ROUTINE KxWorker;

/* ======================================================================== basics */

static ULONG Rd(PUCHAR b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static VOID Wr(PUCHAR b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }
static VOID Wr64(PUCHAR b, ULONG o, ULONG64 v)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), (ULONG)v);
    WRITE_REGISTER_ULONG((volatile ULONG *)(b + o + 4), (ULONG)(v >> 32));
}

static VOID KxLog(PKX_DEV d, ULONG code, ULONG data)
{
    ULONG i = (ULONG)InterlockedIncrement((volatile LONG *)&d->EvCount) - 1u;
    d->EvLog[i % KX_EVLOG] = (code << 24) | (data & 0xFFFFFFu);
}

static VOID KxStall(ULONG us)
{
    if (KeGetCurrentIrql() <= APC_LEVEL) {
        LARGE_INTEGER t;
        t.QuadPart = -10LL * (LONGLONG)us;
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    } else {
        KeStallExecutionProcessor(us);
    }
}

/* ======================================================================== common-buffer pool */

static PKX_BUF KxBufGet(PKX_DEV d, BOOLEAN big)
{
    PKX_BUF pool = big ? d->PoolB : d->PoolS;
    ULONG n = big ? KX_POOL_BIG : KX_POOL_SMALL, i;
    ULONG len = big ? KX_BIG : KX_SMALL;
    PKX_BUF hit = NULL;
    WDF_COMMON_BUFFER_CONFIG cfg;
    NTSTATUS st;

    WdfSpinLockAcquire(d->PoolLock);
    for (i = 0; i < n; i++) {
        if (pool[i].Cb != NULL && !pool[i].InUse) { hit = &pool[i]; hit->InUse = TRUE; break; }
    }
    if (hit == NULL) {
        for (i = 0; i < n; i++) {
            if (pool[i].Cb == NULL && !pool[i].InUse) { hit = &pool[i]; hit->InUse = TRUE; break; }
        }
    }
    WdfSpinLockRelease(d->PoolLock);
    if (hit == NULL) {
        d->PoolFail++;
        KxLog(d, 20, big ? 1u : 0u);
        return NULL;
    }
    if (hit->Cb == NULL) {
        if (KeGetCurrentIrql() != PASSIVE_LEVEL) { hit->InUse = FALSE; d->PoolFail++; KxLog(d, 20, 0x10u | (big ? 1u : 0u)); return NULL; }
        WDF_COMMON_BUFFER_CONFIG_INIT(&cfg, big ? 0xFFFFu : 0xFFFu);
        st = WdfCommonBufferCreateWithConfig(d->Dma, len, &cfg, WDF_NO_OBJECT_ATTRIBUTES, &hit->Cb);
        if (!NT_SUCCESS(st)) {
            hit->Cb = NULL;
            hit->InUse = FALSE;
            d->PoolFail++;
            KxLog(d, 20, 0x20u | (big ? 1u : 0u));
            return NULL;
        }
        hit->Va  = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(hit->Cb);
        hit->Pa  = (ULONG64)WdfCommonBufferGetAlignedLogicalAddress(hit->Cb).QuadPart;
        hit->Len = len;
    }
    RtlZeroMemory(hit->Va, hit->Len);
    return hit;
}

static VOID KxBufPut(PKX_DEV d, PKX_BUF b)
{
    if (b == NULL) { return; }
    WdfSpinLockAcquire(d->PoolLock);
    b->InUse = FALSE;
    WdfSpinLockRelease(d->PoolLock);
}

/* ======================================================================== rings */

static VOID KxRingReset(PKX_RING r)
{
    volatile ULONG *t;
    if (r->Buf == NULL) { return; }
    RtlZeroMemory(r->Buf->Va, KX_SMALL);
    t = (volatile ULONG *)(r->Buf->Va + (KX_RING_TRBS - 1u) * 16u);
    t[0] = (ULONG)r->Buf->Pa;
    t[1] = (ULONG)(r->Buf->Pa >> 32);
    t[2] = 0;
    t[3] = TRB_TYPE(TRB_LINK) | TRB_TC;           /* cycle bit set when the ring wraps */
    r->Enq   = 0;
    r->Cycle = 1;
}

static ULONG64 KxRingEnqPa(PKX_RING r) { return r->Buf->Pa + (ULONG64)r->Enq * 16u; }

/* writes one TRB, returns its physical address; d3 without the cycle bit */
static ULONG64 KxRingPut(PKX_RING r, ULONG d0, ULONG d1, ULONG d2, ULONG d3)
{
    volatile ULONG *t = (volatile ULONG *)(r->Buf->Va + r->Enq * 16u);
    ULONG64 pa = KxRingEnqPa(r);
    t[0] = d0;
    t[1] = d1;
    t[2] = d2;
    KeMemoryBarrier();
    t[3] = d3 | (r->Cycle ? TRB_C : 0u);
    r->Enq++;
    if (r->Enq == KX_RING_TRBS - 1u) {
        volatile ULONG *l = (volatile ULONG *)(r->Buf->Va + (KX_RING_TRBS - 1u) * 16u);
        KeMemoryBarrier();
        l[3] = TRB_TYPE(TRB_LINK) | TRB_TC | (r->Cycle ? TRB_C : 0u);
        r->Cycle ^= 1u;
        r->Enq = 0;
    }
    return pa;
}

static VOID KxDoorbell(PKX_DEV d, ULONG slot, ULONG target)
{
    KeMemoryBarrier();
    Wr(d->Db, 4u * slot, target);
}

/* ======================================================================== jobs */

static BOOLEAN KxJobQueue(PKX_DEV d, ULONG type, WDFREQUEST req, PVOID obj, WDFOBJECT ref, ULONG arg)
{
    KIRQL irql;
    BOOLEAN ok = FALSE;
    if (ref != NULL) { WdfObjectReference(ref); }
    KeAcquireSpinLock(&d->JobLock, &irql);
    if (((d->JobTail + 1u) % KX_JOBS) != d->JobHead) {
        KX_JOB *j = &d->Jobs[d->JobTail];
        j->Type = type; j->Req = req; j->Obj = obj; j->Ref = ref; j->Arg = arg;
        d->JobTail = (d->JobTail + 1u) % KX_JOBS;
        ok = TRUE;
    }
    KeReleaseSpinLock(&d->JobLock, irql);
    if (ok) {
        KeSetEvent(&d->JobEvent, IO_NO_INCREMENT, FALSE);
    } else {
        d->JobFull++;
        KxLog(d, 25, type);
        if (ref != NULL) { WdfObjectDereference(ref); }
    }
    return ok;
}

static VOID KxReqArg1(WDFREQUEST req, PVOID *arg)
{
    WDF_REQUEST_PARAMETERS p;
    WDF_REQUEST_PARAMETERS_INIT(&p);
    WdfRequestGetParameters(req, &p);
    *arg = p.Parameters.Others.Arg1;
}

/* ======================================================================== events */

typedef struct _KX_COMP { WDFREQUEST Req; NTSTATUS St; } KX_COMP;

static VOID KxCopyFromClient(PURB urb, BOOLEAN ctrl, ULONG off, PUCHAR dst, ULONG len);
static VOID KxCopyToClient(PURB urb, BOOLEAN ctrl, ULONG off, PUCHAR src, ULONG len);
static VOID KxXferSetUrb(PKX_EP e, USBD_STATUS us, ULONG actual);
static VOID KxStartChunk(PKX_DEV d, PKX_EP e);

static USBD_STATUS KxCcToUsbd(ULONG cc)
{
    switch (cc) {
    case CC_STALL:  return USBD_STATUS_STALL_PID;
    case CC_BABBLE: return USBD_STATUS_BABBLE_DETECTED;
    case CC_XACT:   return USBD_STATUS_DEV_NOT_RESPONDING;
    default:        return USBD_STATUS_INTERNAL_HC_ERROR;
    }
}

/* finish the transfer in flight (dev->Lock held). Returns TRUE and fills c if the request must be completed now. */
static BOOLEAN KxXferFinish(PKX_EP e, USBD_STATUS us, NTSTATUS st, ULONG actual, KX_COMP *c)
{
    WDFREQUEST r = e->Req;
    if (r == NULL) { return FALSE; }
    KxXferSetUrb(e, us, actual);
    if (WdfRequestUnmarkCancelable(r) == STATUS_CANCELLED) {
        return FALSE;                                   /* the cancel routine ran; its job completes the request */
    }
    e->Req = NULL;
    e->Urb = NULL;
    c->Req = r;
    c->St  = st;
    return TRUE;
}

static VOID KxOnTransfer(PKX_DEV d, ULONG d0, ULONG d1, ULONG d2, ULONG d3, KX_COMP *comp, ULONG *nc)
{
    ULONG slot = d3 >> 24, dci = (d3 >> 16) & 0x1Fu, cc = d2 >> 24, resid = d2 & 0xFFFFFFu;
    ULONG64 pa = ((ULONG64)d1 << 32) | d0;
    PKX_UDEV u = (slot < 256) ? d->SlotDev[slot] : NULL;
    PKX_EP e = (u != NULL) ? u->Ep[dci] : NULL;
    ULONG got;

    if (e == NULL || e->Req == NULL) { d->Stray++; return; }
    if (cc == CC_STOPPED || cc == CC_STOPPED_LEN) { return; }
    if (e->IsCtrl) {
        if (pa == e->DataTrbPa && e->DataTrbPa != 0) {
            if (cc == CC_SHORT || cc == CC_SUCCESS) {
                got = (resid <= e->Chunk) ? e->Chunk - resid : 0;
                e->Done  = got;
                e->Short = TRUE;
                return;                                 /* the status stage event follows */
            }
        } else if (pa == e->LastTrbPa && (cc == CC_SUCCESS || cc == CC_SHORT)) {
            got = e->Short ? e->Done : e->Total;
            if (e->DirIn && got != 0) { KxCopyToClient(e->Urb, TRUE, 0, e->Bounce->Va, got); }
            d->Xfers++;
            if (KxXferFinish(e, USBD_STATUS_SUCCESS, STATUS_SUCCESS, got, &comp[*nc])) { (*nc)++; }
            return;
        }
    } else if (pa == e->LastTrbPa && (cc == CC_SUCCESS || cc == CC_SHORT)) {
        got = (resid <= e->Chunk) ? e->Chunk - resid : 0;
        if (e->DirIn && got != 0) { KxCopyToClient(e->Urb, FALSE, e->Done, e->Bounce->Va, got); }
        e->Done += got;
        if (got < e->Chunk || e->Done >= e->Total) {
            d->Xfers++;
            if (KxXferFinish(e, USBD_STATUS_SUCCESS, STATUS_SUCCESS, e->Done, &comp[*nc])) { (*nc)++; }
        } else if (!e->CancelReq) {
            KxStartChunk(d, e);
        }
        return;
    }
    if (cc == CC_SUCCESS || cc == CC_SHORT) { d->Stray++; return; }
    /* error: the endpoint is halted (or in error); recover it on the worker before completing */
    d->XferErrs++;
    KxLog(d, 12, (slot << 16) | (dci << 8) | cc);
    if (e->ErrCc == 0) {
        e->ErrCc = cc;
        KxJobQueue(d, J_EP_RECOVER, NULL, e, e->Ucx, 0);
    }
}

static VOID KxOnPort(PKX_DEV d, ULONG port)
{
    ULONG ps;
    if (port == 0 || port > d->MaxPorts) { return; }
    ps = Rd(d->Op, OP_PORTSC(port));
    d->PortEvents++;
    InterlockedAnd(&d->RhReported, ~(LONG)(1u << port));
    KxLog(d, 5, (port << 16) | (((ps >> 17) & 0x7Fu) << 8) | (((ps >> PS_SPEED_SHIFT) & 0xFu) << 4) | (ps & 3u));
    if (ps & (PS_PLC | PS_CEC)) {
        ULONG pls = (ps & PS_PLS_MASK) >> PS_PLS_SHIFT;
        Wr(d->Op, OP_PORTSC(port), (ps & PS_KEEP) | (ps & (PS_PLC | PS_CEC)));
        if (d->PortMajor[port] != 3 && pls == 15) {
            KxJobQueue(d, J_PORT_RESUME, NULL, NULL, NULL, port);   /* device-initiated resume */
        }
    }
}

static ULONG KxPortChangeMap(PKX_DEV d)
{
    ULONG p, m = 0, ps;
    for (p = 1; p <= d->MaxPorts; p++) {
        ps = Rd(d->Op, OP_PORTSC(p));
        if (d->PortMajor[p] == 3) {
            if (ps & PS_CHANGES) { Wr(d->Op, OP_PORTSC(p), (ps & PS_KEEP) | (ps & PS_CHANGES)); }
            continue;
        }
        if ((ps & (PS_CSC | PS_PEC | PS_OCC | PS_PRC | PS_WRC)) || d->SuspendChange[p]) { m |= 1u << p; }
    }
    return m;
}

static VOID KxRhComplete(PKX_DEV d, WDFREQUEST r, ULONG map)
{
    PURB urb;
    PUCHAR buf = NULL;
    ULONG len, i;
    KxReqArg1(r, (PVOID *)&urb);
    len = urb->UrbBulkOrInterruptTransfer.TransferBufferLength;
    if (urb->UrbBulkOrInterruptTransfer.TransferBufferMDL != NULL) {
        buf = (PUCHAR)MmGetSystemAddressForMdlSafe(urb->UrbBulkOrInterruptTransfer.TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute);
    } else {
        buf = (PUCHAR)urb->UrbBulkOrInterruptTransfer.TransferBuffer;
    }
    if (buf != NULL) {
        for (i = 0; i < len; i++) { buf[i] = (i < 4) ? (UCHAR)(map >> (8 * i)) : 0; }
    }
    if (len > (d->MaxPorts + 8u) / 8u) { len = (d->MaxPorts + 8u) / 8u; }
    InterlockedOr(&d->RhReported, (LONG)map);
    urb->UrbBulkOrInterruptTransfer.TransferBufferLength = len;
    urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
    d->RhInts++;
    WdfRequestComplete(r, STATUS_SUCCESS);
}

static VOID KxRhNotify(PKX_DEV d)
{
    WDFREQUEST r;
    ULONG map;
    if (!d->HwReady) { return; }
    map = KxPortChangeMap(d);
    InterlockedAnd(&d->RhReported, (LONG)map);
    if ((map & ~(ULONG)d->RhReported) == 0) { return; }
    WdfSpinLockAcquire(d->Lock);
    r = d->RhIntReq;
    if (r != NULL) {
        if (WdfRequestUnmarkCancelable(r) == STATUS_CANCELLED) {
            r = NULL;                                   /* its cancel routine completes it */
        } else {
            d->RhIntReq = NULL;
        }
    }
    WdfSpinLockRelease(d->Lock);
    if (r != NULL) { KxRhComplete(d, r, map); }
    if (d->RootHub != NULL) { UcxRootHubPortChanged(d->RootHub); }
}

static VOID KxProcessEvents(PKX_DEV d, BOOLEAN fromPoll)
{
    KX_COMP comp[KX_MAX_COMP];
    ULONG nc = 0, n = 0, i;
    BOOLEAN port = FALSE;
    volatile ULONG *t;
    ULONG d0, d1, d2, d3, type;

    if (!d->HwReady || !d->RingsReady) { return; }
    WdfSpinLockAcquire(d->Lock);
    for (;;) {
        if (nc + 2u > KX_MAX_COMP) { break; }
        t = (volatile ULONG *)(d->Ev->Va + d->EvDeq * 16u);
        d3 = t[3];
        if ((d3 & 1u) != d->EvCcs) { break; }
        KeMemoryBarrier();
        d0 = t[0]; d1 = t[1]; d2 = t[2];
        type = (d3 >> 10) & 0x3Fu;
        switch (type) {
        case TRB_EV_TRANSFER:
            KxOnTransfer(d, d0, d1, d2, d3, comp, &nc);
            break;
        case TRB_EV_CMD:
            if ((((ULONG64)d1 << 32) | d0) == d->CmdTrbPa) {
                d->CmdCc = d2 >> 24;
                d->CmdSlot = d3 >> 24;
                d->CmdTrbPa = 0;
                KeSetEvent(&d->CmdDone, IO_NO_INCREMENT, FALSE);
            } else {
                d->Stray++;
            }
            break;
        case TRB_EV_PORT:
            KxOnPort(d, d0 >> 24);
            port = TRUE;
            break;
        case TRB_EV_HC:
            KxLog(d, 22, d2 >> 24);
            break;
        default:
            break;
        }
        n++;
        d->EvDeq++;
        if (d->EvDeq == KX_EV_TRBS) { d->EvDeq = 0; d->EvCcs ^= 1u; }
    }
    if (n != 0) {
        Wr64(d->Rt, RT_IR0 + IR_ERDP, (d->Ev->Pa + (ULONG64)d->EvDeq * 16u) | 0x8u);
        d->Events += n;
        if (fromPoll) { d->PollEvents += n; }
    }
    WdfSpinLockRelease(d->Lock);
    for (i = 0; i < nc; i++) { WdfRequestComplete(comp[i].Req, comp[i].St); }
    if (port) { KxRhNotify(d); }
}

BOOLEAN KxIsr(WDFINTERRUPT Interrupt, ULONG MessageID)
{
    PKX_DEV d = KxDevGet(WdfInterruptGetDevice(Interrupt));
    ULONG sts, iman;
    UNREFERENCED_PARAMETER(MessageID);
    if (!d->HwReady) { return FALSE; }
    sts  = Rd(d->Op, OP_USBSTS);
    iman = Rd(d->Rt, RT_IR0 + IR_IMAN);
    if (!(sts & (STS_EINT | STS_HSE)) && !(iman & 1u)) { return FALSE; }
    Wr(d->Op, OP_USBSTS, sts & (STS_EINT | STS_HSE | STS_PCD));
    Wr(d->Rt, RT_IR0 + IR_IMAN, iman | 3u);
    if (sts & (STS_HSE | STS_HCE)) { d->LastUsbSts = sts; }
    d->Intrs++;
    WdfInterruptQueueDpcForIsr(Interrupt);
    return TRUE;
}

VOID KxDpc(WDFINTERRUPT Interrupt, WDFOBJECT AssociatedObject)
{
    UNREFERENCED_PARAMETER(AssociatedObject);
    KxProcessEvents(KxDevGet(WdfInterruptGetDevice(Interrupt)), FALSE);
}

VOID KxPollTimer(WDFTIMER Timer)
{
    PKX_DEV d = KxDevGet(WdfTimerGetParentObject(Timer));
    d->PollRuns++;
    KxProcessEvents(d, TRUE);
}

/* ======================================================================== commands (PASSIVE) */

static ULONG KxCmd(PKX_DEV d, ULONG d0, ULONG d1, ULONG d2, ULONG d3, PULONG slotOut)
{
    ULONG cc = CC_TIMEOUT, i, type = (d3 >> 10) & 0x3Fu;
    LARGE_INTEGER to;
    KIRQL old;

    if (!d->HwReady) { return CC_TIMEOUT; }
    ExAcquireFastMutex(&d->CmdMutex);
    WdfSpinLockAcquire(d->Lock);
    KeClearEvent(&d->CmdDone);
    d->CmdCc = 0;
    d->CmdTrbPa = KxRingPut(&d->Cmd, d0, d1, d2, d3);
    WdfSpinLockRelease(d->Lock);
    d->Cmds++;
    KxDoorbell(d, 0, 0);
    to.QuadPart = -10000LL * 2;                         /* 2 ms */
    for (i = 0; i < 1500; i++) {                        /* ~3 s */
        if (KeWaitForSingleObject(&d->CmdDone, Executive, KernelMode, FALSE, &to) == STATUS_SUCCESS) {
            cc = d->CmdCc;
            break;
        }
        KeRaiseIrql(DISPATCH_LEVEL, &old);
        KxProcessEvents(d, TRUE);
        KeLowerIrql(old);
        if (!d->HwReady) { break; }
    }
    if (cc == CC_TIMEOUT) {
        d->CmdTimeouts++;
        KxLog(d, 7, type);
        WdfSpinLockAcquire(d->Lock);
        d->CmdTrbPa = 0;
        WdfSpinLockRelease(d->Lock);
    } else if (slotOut != NULL) {
        *slotOut = d->CmdSlot;
    }
    ExReleaseFastMutex(&d->CmdMutex);
    KxLog(d, 6, (type << 16) | ((cc & 0xFFu) << 8) | (d->CmdSlot & 0xFFu));
    return cc;
}

/* ======================================================================== contexts */

static PULONG KxInCtl(PKX_UDEV u) { return (PULONG)u->InCtx->Va; }
static PULONG KxInSlot(PKX_UDEV u) { return (PULONG)(u->InCtx->Va + u->Dev->Ctx); }
static PULONG KxInEp(PKX_UDEV u, ULONG dci) { return (PULONG)(u->InCtx->Va + u->Dev->Ctx * (dci + 1u)); }
static PULONG KxOutSlot(PKX_UDEV u) { return (PULONG)u->OutCtx->Va; }
static PULONG KxOutEp(PKX_UDEV u, ULONG dci) { return (PULONG)(u->OutCtx->Va + u->Dev->Ctx * dci); }

static VOID KxInClear(PKX_UDEV u) { RtlZeroMemory(u->InCtx->Va, u->Dev->Ctx * 33u); }

static ULONG KxMaxDci(PKX_UDEV u)
{
    ULONG i, m = 1;
    for (i = 2; i < 32; i++) { if (u->Ep[i] != NULL && u->Ep[i]->Enabled) { m = i; } }
    return m;
}

static VOID KxFillSlot(PKX_UDEV u, ULONG entries)
{
    PULONG s = KxInSlot(u);
    ULONG ttt = u->HubTtt;
    s[0] = (u->Route & 0xFFFFFu) | (u->Speed << 20) | (entries << 27);
    if (u->IsHub) {
        s[0] |= 1u << 26;
        if (u->Speed == XS_HIGH && u->HubTts > 1) { s[0] |= 1u << 25; }
    }
    s[1] = (u->RootPort & 0xFFu) << 16;
    if (u->IsHub) { s[1] |= (u->HubPorts & 0xFFu) << 24; }
    s[2] = 0;
    if (u->TtHub != NULL && (u->Speed == XS_LOW || u->Speed == XS_FULL)) {
        s[2] = (u->TtHub->Slot & 0xFFu) | ((u->TtPort & 0xFFu) << 8);
        if (u->TtHub->HubTts > 1) { s[0] |= 1u << 25; }
    }
    if (u->IsHub && u->Speed == XS_HIGH) {
        if (ttt > 3) { ttt = (ttt >= 8) ? (ttt / 8u) - 1u : 0u; }
        s[2] |= (ttt & 3u) << 16;
    }
    s[3] = 0;
}

static VOID KxFillEp0(PKX_UDEV u, PKX_EP e)
{
    PULONG c = KxInEp(u, 1);
    ULONG64 deq = KxRingEnqPa(&e->Ring) | (e->Ring.Cycle ? 1u : 0u);
    c[0] = 0;
    c[1] = (3u << 1) | (4u << 3) | ((u->Ep0Mps & 0xFFFFu) << 16);
    c[2] = (ULONG)deq;
    c[3] = (ULONG)(deq >> 32);
    c[4] = 8;
}

static UCHAR KxInterval(ULONG speed, ULONG type, UCHAR b)
{
    ULONG v, i = 0;
    if (type == EPT_CTRL || type == EPT_BULK) { return 0; }
    if (speed == XS_HIGH || speed == XS_SUPER) {
        if (b < 1) { b = 1; }
        if (b > 16) { b = 16; }
        return (UCHAR)(b - 1);
    }
    if (type == EPT_ISO) {
        if (b < 1) { b = 1; }
        if (b > 16) { b = 16; }
        return (UCHAR)(b - 1 + 3);
    }
    v = (b == 0 ? 1u : b) * 8u;
    while ((1u << (i + 1u)) <= v) { i++; }
    if (i < 3) { i = 3; }
    if (i > 10) { i = 10; }
    return (UCHAR)i;
}

/* MTK periodic bandwidth words, identical to KlimtXhciDxe KlimtMtkEpBw (UEFI, proven on this phone) */
static VOID KxMtkBw(PKX_UDEV u, PKX_EP e, PULONG dw5, PULONG dw6)
{
    ULONG cs;
    *dw5 = 0;
    *dw6 = 0;
    if (e->Type != EPT_INT && e->Type != EPT_ISO) { return; }
    if (u->Speed == XS_HIGH) {
        *dw5 = (1u + ((e->MpsRaw >> 11) & 3u)) & 0x7Fu;
    } else if (u->Speed == XS_SUPER) {
        *dw5 = (1u + (e->SsBurst & 3u)) & 0x7Fu;
    } else if (u->TtHub == NULL) {
        *dw5 = 1;
    } else {
        cs = (((ULONG)e->MpsRaw & 0x7FFu) + 187u) / 188u + 2u;
        if (cs > 7) { cs = 7; }
        *dw5 = 1u | (cs << 8);
    }
}

static VOID KxFillEp(PKX_UDEV u, PKX_EP e)
{
    PULONG c = KxInEp(u, e->Dci);
    ULONG mps = e->MpsRaw & 0x7FFu, burst = 0, xt, esit = 0, avg, cerr = 3, dw5, dw6;
    ULONG64 deq;
    BOOLEAN in = (e->Addr & 0x80u) != 0;

    switch (e->Type) {
    case EPT_ISO:  xt = in ? 5u : 1u; cerr = 0; break;
    case EPT_BULK: xt = in ? 6u : 2u; break;
    case EPT_INT:  xt = in ? 7u : 3u; break;
    default:       xt = 4u; break;
    }
    if (u->Speed == XS_HIGH && (e->Type == EPT_INT || e->Type == EPT_ISO)) { burst = (e->MpsRaw >> 11) & 3u; }
    if (u->Speed == XS_SUPER) { burst = e->SsBurst; }
    if (e->Type == EPT_INT || e->Type == EPT_ISO) {
        esit = (u->Speed == XS_SUPER && e->SsBytesPerInterval != 0) ? e->SsBytesPerInterval : mps * (burst + 1u);
    }
    avg = (e->Type == EPT_BULK) ? 3072u : (e->Type == EPT_INT ? (mps < 1024u ? mps : 1024u) : 1024u);
    if (avg == 0) { avg = 8; }
    KxMtkBw(u, e, &dw5, &dw6);
    deq = KxRingEnqPa(&e->Ring) | (e->Ring.Cycle ? 1u : 0u);
    c[0] = ((ULONG)KxInterval(u->Speed, e->Type, e->Interval) << 16) | (((esit >> 16) & 0xFFu) << 24);
    c[1] = (cerr << 1) | (xt << 3) | ((burst & 0xFFu) << 8) | (mps << 16);
    c[2] = (ULONG)deq;
    c[3] = (ULONG)(deq >> 32);
    c[4] = avg | ((esit & 0xFFFFu) << 16);
    c[5] = dw5;
    c[6] = dw6;
    if (u->Dev->EpLogCount < 8) {
        u->Dev->EpLog[u->Dev->EpLogCount++] = (u->Slot << 24) | (e->Dci << 19) | (xt << 16) | (u->Speed << 12) | (((dw5 >> 8) & 7u) << 8) | (dw5 & 0x7Fu);
    }
    KxLog(u->Dev, 11, (u->Slot << 19) | (e->Dci << 14) | (xt << 11) | (dw5 & 0x7FFu));
}

/* ======================================================================== client buffers */

static VOID KxUrbBuf(PURB urb, BOOLEAN ctrl, PVOID *va, PMDL *mdl)
{
    if (ctrl) {
        *va  = urb->UrbControlTransferEx.TransferBuffer;
        *mdl = urb->UrbControlTransferEx.TransferBufferMDL;
    } else {
        *va  = urb->UrbBulkOrInterruptTransfer.TransferBuffer;
        *mdl = urb->UrbBulkOrInterruptTransfer.TransferBufferMDL;
    }
}

static VOID KxCopyMdl(PMDL mdl, ULONG off, PUCHAR mem, ULONG len, BOOLEAN toMdl)
{
    while (mdl != NULL && len != 0) {
        ULONG bc = MmGetMdlByteCount(mdl);
        if (off >= bc) {
            off -= bc;
        } else {
            PUCHAR p = (PUCHAR)MmGetSystemAddressForMdlSafe(mdl, NormalPagePriority | MdlMappingNoExecute);
            ULONG n = bc - off;
            if (n > len) { n = len; }
            if (p == NULL) { return; }
            if (toMdl) { RtlCopyMemory(p + off, mem, n); } else { RtlCopyMemory(mem, p + off, n); }
            mem += n;
            len -= n;
            off = 0;
        }
        mdl = mdl->Next;
    }
}

static VOID KxCopyFromClient(PURB urb, BOOLEAN ctrl, ULONG off, PUCHAR dst, ULONG len)
{
    PVOID va; PMDL mdl;
    KxUrbBuf(urb, ctrl, &va, &mdl);
    if (mdl != NULL) { KxCopyMdl(mdl, off, dst, len, FALSE); }
    else if (va != NULL) { RtlCopyMemory(dst, (PUCHAR)va + off, len); }
}

static VOID KxCopyToClient(PURB urb, BOOLEAN ctrl, ULONG off, PUCHAR src, ULONG len)
{
    PVOID va; PMDL mdl;
    KxUrbBuf(urb, ctrl, &va, &mdl);
    if (mdl != NULL) { KxCopyMdl(mdl, off, src, len, TRUE); }
    else if (va != NULL) { RtlCopyMemory((PUCHAR)va + off, src, len); }
}

static VOID KxXferSetUrb(PKX_EP e, USBD_STATUS us, ULONG actual)
{
    PURB urb = e->Urb;
    if (urb == NULL) { return; }
    urb->UrbHeader.Status = us;
    if (e->IsCtrl) { urb->UrbControlTransferEx.TransferBufferLength = actual; }
    else { urb->UrbBulkOrInterruptTransfer.TransferBufferLength = actual; }
}

/* ======================================================================== transfers */

static VOID KxStartChunk(PKX_DEV d, PKX_EP e)
{
    ULONG n = e->Total - e->Done;
    ULONG d3;
    if (n > e->Bounce->Len) { n = e->Bounce->Len; }
    e->Chunk = n;
    if (!e->DirIn && n != 0) { KxCopyFromClient(e->Urb, FALSE, e->Done, e->Bounce->Va, n); }
    d3 = TRB_TYPE(TRB_NORMAL) | TRB_IOC | (e->DirIn ? TRB_ISP : 0u);
    e->LastTrbPa = KxRingPut(&e->Ring, (ULONG)e->Bounce->Pa, (ULONG)(e->Bounce->Pa >> 32), n & 0x1FFFFu, d3);
    KxDoorbell(d, e->Udev->Slot, e->Dci);
}

VOID KxXferCancelRoutine(WDFREQUEST Request)
{
    WDFQUEUE q = WdfRequestGetIoQueue(Request);
    PKX_EP e = (q != NULL) ? KxQGet(q)->Ep : NULL;
    PKX_DEV d;
    if (e == NULL) { return; }
    d = e->Dev;
    WdfSpinLockAcquire(d->Lock);
    if (e->Req == Request && !e->CancelReq) {
        e->CancelReq = TRUE;
        d->Cancels++;
        KxJobQueue(d, J_EP_CANCEL, NULL, e, e->Ucx, 0);
    }
    WdfSpinLockRelease(d->Lock);
}

static VOID KxFailUrb(WDFREQUEST r, PURB urb, USBD_STATUS us, NTSTATUS st)
{
    if (urb != NULL) { urb->UrbHeader.Status = us; }
    WdfRequestComplete(r, st);
}

VOID KxEpIo(WDFQUEUE Queue, WDFREQUEST Request, size_t OutputBufferLength, size_t InputBufferLength, ULONG IoControlCode)
{
    PKX_EP e = KxQGet(Queue)->Ep;
    PKX_DEV d;
    PURB urb;
    USHORT fn;
    ULONG len, d3;
    PUCHAR setup;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);
    d = e->Dev;
    KxReqArg1(Request, (PVOID *)&urb);
    if (IoControlCode != IOCTL_INTERNAL_USB_SUBMIT_URB || urb == NULL) {
        WdfRequestComplete(Request, STATUS_NOT_SUPPORTED);
        return;
    }
    fn = urb->UrbHeader.Function;
    if (e->Udev == NULL || e->Udev->Slot == 0 || !e->Enabled || !d->HwReady || e->Bounce == NULL) {
        KxFailUrb(Request, urb, USBD_STATUS_INVALID_PIPE_HANDLE, STATUS_UNSUCCESSFUL);
        return;
    }
    if (fn == URB_FUNCTION_CONTROL_TRANSFER || fn == URB_FUNCTION_CONTROL_TRANSFER_EX) {
        if (e->Type != EPT_CTRL) { KxFailUrb(Request, urb, USBD_STATUS_INVALID_PARAMETER, STATUS_INVALID_PARAMETER); return; }
        len = urb->UrbControlTransferEx.TransferBufferLength;
        setup = urb->UrbControlTransferEx.SetupPacket;
        if (len > e->Bounce->Len) { KxFailUrb(Request, urb, USBD_STATUS_BUFFER_OVERRUN, STATUS_INVALID_PARAMETER); return; }
        WdfSpinLockAcquire(d->Lock);
        e->Req = Request; e->Urb = urb; e->IsCtrl = TRUE; e->DirIn = (setup[0] & 0x80u) != 0;
        e->CancelReq = FALSE; e->Short = FALSE; e->Total = len; e->Done = 0; e->Chunk = len; e->ErrCc = 0;
        e->DataTrbPa = 0;
        st = WdfRequestMarkCancelableEx(Request, KxXferCancelRoutine);
        if (!NT_SUCCESS(st)) {
            e->Req = NULL; e->Urb = NULL;
            WdfSpinLockRelease(d->Lock);
            KxFailUrb(Request, urb, USBD_STATUS_CANCELED, STATUS_CANCELLED);
            return;
        }
        if (!e->DirIn && len != 0) { KxCopyFromClient(urb, TRUE, 0, e->Bounce->Va, len); }
        d3 = TRB_TYPE(TRB_SETUP) | TRB_IDT | (len == 0 ? 0u : (e->DirIn ? (3u << 16) : (2u << 16)));
        KxRingPut(&e->Ring, setup[0] | ((ULONG)setup[1] << 8) | ((ULONG)setup[2] << 16) | ((ULONG)setup[3] << 24),
                  setup[4] | ((ULONG)setup[5] << 8) | ((ULONG)setup[6] << 16) | ((ULONG)setup[7] << 24), 8, d3);
        if (len != 0) {
            e->DataTrbPa = KxRingPut(&e->Ring, (ULONG)e->Bounce->Pa, (ULONG)(e->Bounce->Pa >> 32), len,
                                     TRB_TYPE(TRB_DATA) | (e->DirIn ? (TRB_DIR_IN | TRB_ISP) : 0u));
        }
        e->LastTrbPa = KxRingPut(&e->Ring, 0, 0, 0, TRB_TYPE(TRB_STATUS) | TRB_IOC | ((len == 0 || !e->DirIn) ? TRB_DIR_IN : 0u));
        KxDoorbell(d, e->Udev->Slot, e->Dci);
        WdfSpinLockRelease(d->Lock);
        return;
    }
    if (fn == URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER || fn == URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER_USING_CHAINED_MDL) {
        if (e->Type != EPT_BULK && e->Type != EPT_INT) { KxFailUrb(Request, urb, USBD_STATUS_INVALID_PARAMETER, STATUS_INVALID_PARAMETER); return; }
        len = urb->UrbBulkOrInterruptTransfer.TransferBufferLength;
        WdfSpinLockAcquire(d->Lock);
        e->Req = Request; e->Urb = urb; e->IsCtrl = FALSE; e->DirIn = (e->Addr & 0x80u) != 0;
        e->CancelReq = FALSE; e->Short = FALSE; e->Total = len; e->Done = 0; e->ErrCc = 0; e->DataTrbPa = 0;
        st = WdfRequestMarkCancelableEx(Request, KxXferCancelRoutine);
        if (!NT_SUCCESS(st)) {
            e->Req = NULL; e->Urb = NULL;
            WdfSpinLockRelease(d->Lock);
            KxFailUrb(Request, urb, USBD_STATUS_CANCELED, STATUS_CANCELLED);
            return;
        }
        KxStartChunk(d, e);
        WdfSpinLockRelease(d->Lock);
        return;
    }
    d->Unsupported++;
    KxLog(d, 21, fn);
    KxFailUrb(Request, urb, USBD_STATUS_INVALID_URB_FUNCTION, STATUS_NOT_SUPPORTED);
}

/* ======================================================================== endpoint recovery (worker) */

static ULONG KxEpState(PKX_EP e) { return KxOutEp(e->Udev, e->Dci)[0] & 7u; }

static VOID KxEpRecoverHw(PKX_EP e)
{
    PKX_DEV d = e->Dev;
    PKX_UDEV u = e->Udev;
    ULONG s, cc;
    ULONG64 deq;
    if (u == NULL || u->Slot == 0) { return; }
    s = KxEpState(e);
    if (s == 0) { return; }
    if (s == 1) { KxCmd(d, 0, 0, 0, TRB_TYPE(TRB_STOP_EP) | (e->Dci << 16) | (u->Slot << 24), NULL); }
    else if (s == 2) { KxCmd(d, 0, 0, 0, TRB_TYPE(TRB_RESET_EP) | (e->Dci << 16) | (u->Slot << 24), NULL); }
    WdfSpinLockAcquire(d->Lock);
    deq = KxRingEnqPa(&e->Ring) | (e->Ring.Cycle ? 1u : 0u);
    WdfSpinLockRelease(d->Lock);
    cc = KxCmd(d, (ULONG)deq, (ULONG)(deq >> 32), 0, TRB_TYPE(TRB_SET_DEQ) | (e->Dci << 16) | (u->Slot << 24), NULL);
    d->Recovers++;
    KxLog(d, 13, (u->Slot << 16) | (e->Dci << 8) | (s << 4) | (cc & 0xFu));
}

static VOID KxJobRecover(PKX_EP e)
{
    PKX_DEV d = e->Dev;
    KX_COMP c = { 0 };
    BOOLEAN done;
    ULONG cc;
    KxEpRecoverHw(e);
    WdfSpinLockAcquire(d->Lock);
    cc = e->ErrCc;
    e->ErrCc = 0;
    done = KxXferFinish(e, KxCcToUsbd(cc), STATUS_UNSUCCESSFUL, e->Done, &c);
    WdfSpinLockRelease(d->Lock);
    if (done) { WdfRequestComplete(c.Req, c.St); }
}

static VOID KxJobCancel(PKX_EP e)
{
    PKX_DEV d = e->Dev;
    WDFREQUEST r;
    WdfSpinLockAcquire(d->Lock);
    r = (e->CancelReq) ? e->Req : NULL;
    WdfSpinLockRelease(d->Lock);
    if (r == NULL) { return; }
    KxEpRecoverHw(e);
    WdfSpinLockAcquire(d->Lock);
    r = e->Req;
    if (r != NULL) {
        KxXferSetUrb(e, USBD_STATUS_CANCELED, e->Done);
        e->Req = NULL;
        e->Urb = NULL;
    }
    e->CancelReq = FALSE;
    e->ErrCc = 0;
    WdfSpinLockRelease(d->Lock);
    KxLog(d, 14, (e->Udev ? e->Udev->Slot << 16 : 0u) | (e->Dci << 8));
    if (r != NULL) { WdfRequestComplete(r, STATUS_CANCELLED); }
}

/* ======================================================================== device management (worker) */

static NTSTATUS KxConfigEp(PKX_UDEV u, PKX_EP *en, ULONG nen, PKX_EP *dis, ULONG ndis, PULONG ccOut)
{
    PKX_DEV d = u->Dev;
    PULONG ctl;
    ULONG i, maxd, cc;
    if (u->Slot == 0) { return STATUS_INVALID_DEVICE_STATE; }
    KxInClear(u);
    ctl = KxInCtl(u);
    ctl[1] = 1u;                                        /* A0 */
    for (i = 0; i < ndis; i++) { if (dis[i] != NULL && dis[i]->Dci > 1) { ctl[0] |= 1u << dis[i]->Dci; dis[i]->Enabled = FALSE; } }
    for (i = 0; i < nen; i++) {
        PKX_EP e = en[i];
        if (e == NULL || e->Dci < 2) { continue; }
        WdfSpinLockAcquire(d->Lock);
        u->Ep[e->Dci] = e;
        e->Udev = u;
        KxRingReset(&e->Ring);
        WdfSpinLockRelease(d->Lock);
        ctl[1] |= 1u << e->Dci;
        KxFillEp(u, e);
        e->Enabled = TRUE;                              /* provisional, for KxMaxDci */
    }
    maxd = KxMaxDci(u);
    KxFillSlot(u, maxd);
    cc = KxCmd(d, (ULONG)u->InCtx->Pa, (ULONG)(u->InCtx->Pa >> 32), 0, TRB_TYPE(TRB_CONFIG_EP) | (u->Slot << 24), NULL);
    *ccOut = cc;
    d->Configs++;
    KxLog(d, 10, (u->Slot << 16) | (maxd << 8) | (cc & 0xFFu));
    if (cc != CC_SUCCESS) {
        for (i = 0; i < nen; i++) { if (en[i] != NULL) { en[i]->Enabled = FALSE; } }
        return STATUS_UNSUCCESSFUL;
    }
    u->Configured = TRUE;
    WdfSpinLockAcquire(d->Lock);
    for (i = 0; i < ndis; i++) { if (dis[i] != NULL && dis[i]->Dci > 1 && u->Ep[dis[i]->Dci] == dis[i]) { u->Ep[dis[i]->Dci] = NULL; } }
    WdfSpinLockRelease(d->Lock);
    return STATUS_SUCCESS;
}

static VOID KxJobEnable(PKX_DEV d, WDFREQUEST r)
{
    PUSBDEVICE_ENABLE p;
    PKX_UDEV u;
    PKX_EP e0;
    ULONG slot = 0, cc;
    PULONG ctl;
    NTSTATUS st = STATUS_UNSUCCESSFUL;

    KxReqArg1(r, (PVOID *)&p);
    u = KxUdevGet(p->UsbDevice);
    e0 = KxEpGet(p->DefaultEndpoint);
    cc = KxCmd(d, 0, 0, 0, TRB_TYPE(TRB_ENABLE_SLOT), &slot);
    if (cc != CC_SUCCESS || slot == 0 || slot > d->MaxSlots || slot >= 256) {
        p->FailureFlags.InsufficientHardwareResourcesForDevice = 1;
        KxLog(d, 8, 0xFF0000u | (cc & 0xFFu));
        WdfRequestComplete(r, STATUS_INSUFFICIENT_RESOURCES);
        return;
    }
    WdfSpinLockAcquire(d->Lock);
    u->Slot = slot;
    e0->Udev = u;
    u->Ep[1] = e0;
    KxRingReset(&e0->Ring);
    RtlZeroMemory(u->OutCtx->Va, KX_SMALL);
    ((volatile ULONG64 *)d->Dcbaa->Va)[slot] = u->OutCtx->Pa;
    d->SlotDev[slot] = u;
    WdfSpinLockRelease(d->Lock);
    d->Slots++;
    KxLog(d, 8, (slot << 16) | (u->Speed << 8) | (u->RootPort & 0xFFu));
    KxInClear(u);
    ctl = KxInCtl(u);
    ctl[1] = 3u;                                        /* A0 | A1 */
    KxFillSlot(u, 1);
    KxFillEp0(u, e0);
    cc = KxCmd(d, (ULONG)u->InCtx->Pa, (ULONG)(u->InCtx->Pa >> 32), 0, TRB_TYPE(TRB_ADDRESS_DEV) | TRB_BSR | (slot << 24), NULL);
    KxLog(d, 9, (slot << 16) | (0xBBu << 8) | (cc & 0xFFu));
    if (cc == CC_SUCCESS) {
        e0->Enabled = TRUE;
        st = STATUS_SUCCESS;
    } else {
        KxCmd(d, 0, 0, 0, TRB_TYPE(TRB_DISABLE_SLOT) | (slot << 24), NULL);
        WdfSpinLockAcquire(d->Lock);
        d->SlotDev[slot] = NULL;
        ((volatile ULONG64 *)d->Dcbaa->Va)[slot] = 0;
        u->Slot = 0;
        WdfSpinLockRelease(d->Lock);
        p->FailureFlags.InsufficientHardwareResourcesForDefaultEndpoint = 1;
    }
    WdfRequestComplete(r, st);
}

static VOID KxJobAddress(PKX_DEV d, WDFREQUEST r)
{
    PUSBDEVICE_ADDRESS p;
    PKX_UDEV u;
    PKX_EP e0;
    PULONG ctl;
    ULONG cc;
    KxReqArg1(r, (PVOID *)&p);
    u = KxUdevGet(p->UsbDevice);
    e0 = u->Ep[1];
    if (u->Slot == 0 || e0 == NULL) { WdfRequestComplete(r, STATUS_INVALID_DEVICE_STATE); return; }
    WdfSpinLockAcquire(d->Lock);
    KxRingReset(&e0->Ring);
    WdfSpinLockRelease(d->Lock);
    KxInClear(u);
    ctl = KxInCtl(u);
    ctl[1] = 3u;
    KxFillSlot(u, 1);
    KxFillEp0(u, e0);
    cc = KxCmd(d, (ULONG)u->InCtx->Pa, (ULONG)(u->InCtx->Pa >> 32), 0, TRB_TYPE(TRB_ADDRESS_DEV) | (u->Slot << 24), NULL);
    p->Address = KxOutSlot(u)[3] & 0xFFu;
    KxLog(d, 9, (u->Slot << 16) | ((p->Address & 0xFFu) << 8) | (cc & 0xFFu));
    if (cc == CC_SUCCESS) { e0->Enabled = TRUE; }
    WdfRequestComplete(r, cc == CC_SUCCESS ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}

static VOID KxJobReset(PKX_DEV d, WDFREQUEST r)
{
    PUSBDEVICE_RESET p;
    PKX_UDEV u;
    ULONG cc, i;
    KxReqArg1(r, (PVOID *)&p);
    u = KxUdevGet(p->UsbDevice);
    if (u->Slot == 0) { WdfRequestComplete(r, STATUS_SUCCESS); return; }
    cc = KxCmd(d, 0, 0, 0, TRB_TYPE(TRB_RESET_DEV) | (u->Slot << 24), NULL);
    KxLog(d, 16, (u->Slot << 8) | (cc & 0xFFu));
    WdfSpinLockAcquire(d->Lock);
    for (i = 2; i < 32; i++) { if (u->Ep[i] != NULL) { u->Ep[i]->Enabled = FALSE; u->Ep[i] = NULL; } }
    if (p->DefaultEndpoint != NULL) { u->Ep[1] = KxEpGet(p->DefaultEndpoint); u->Ep[1]->Udev = u; }
    WdfSpinLockRelease(d->Lock);
    u->Configured = FALSE;
    WdfRequestComplete(r, STATUS_SUCCESS);
}

static VOID KxJobDisable(PKX_DEV d, WDFREQUEST r)
{
    PUSBDEVICE_DISABLE p;
    PKX_UDEV u;
    ULONG cc = 0, i, slot;
    KxReqArg1(r, (PVOID *)&p);
    u = KxUdevGet(p->UsbDevice);
    slot = u->Slot;
    if (slot != 0) {
        cc = KxCmd(d, 0, 0, 0, TRB_TYPE(TRB_DISABLE_SLOT) | (slot << 24), NULL);
        WdfSpinLockAcquire(d->Lock);
        d->SlotDev[slot] = NULL;
        ((volatile ULONG64 *)d->Dcbaa->Va)[slot] = 0;
        u->Slot = 0;
        for (i = 1; i < 32; i++) { if (u->Ep[i] != NULL) { u->Ep[i]->Enabled = FALSE; } }
        WdfSpinLockRelease(d->Lock);
    }
    u->Configured = FALSE;
    KxLog(d, 17, (slot << 8) | (cc & 0xFFu));
    WdfRequestComplete(r, STATUS_SUCCESS);
}

static VOID KxJobUpdate(PKX_DEV d, WDFREQUEST r)
{
    PUSBDEVICE_UPDATE p;
    PKX_UDEV u;
    UNREFERENCED_PARAMETER(d);
    KxReqArg1(r, (PVOID *)&p);
    u = KxUdevGet(p->UsbDevice);
    if (p->Flags.UpdateIsHub) { u->IsHub = p->IsHub; }
    WdfRequestComplete(r, STATUS_SUCCESS);
}

static VOID KxJobHubInfo(PKX_DEV d, WDFREQUEST r)
{
    PUSBDEVICE_HUB_INFO p;
    PKX_UDEV u;
    ULONG cc = 0;
    KxReqArg1(r, (PVOID *)&p);
    u = KxUdevGet(p->UsbDevice);
    u->IsHub = TRUE;
    u->HubPorts = p->NumberOfPorts;
    u->HubTts = p->NumberOfTTs;
    u->HubTtt = p->TTThinkTime;
    if (u->Configured && u->Slot != 0) { (VOID)KxConfigEp(u, NULL, 0, NULL, 0, &cc); }
    KxLog(d, 18, (u->Slot << 16) | ((u->HubPorts & 0xFFu) << 8) | ((u->HubTts & 0xFu) << 4) | (u->HubTtt & 0xFu));
    WdfRequestComplete(r, STATUS_SUCCESS);
}

static VOID KxJobEpConfig(PKX_DEV d, WDFREQUEST r)
{
    PENDPOINTS_CONFIGURE p;
    PKX_UDEV u;
    PKX_EP en[31], dis[31];
    ULONG nen = 0, ndis = 0, i, cc = 0;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(d);
    KxReqArg1(r, (PVOID *)&p);
    u = KxUdevGet(p->UsbDevice);
    for (i = 0; i < p->EndpointsToEnableCount && nen < 31; i++) { en[nen++] = KxEpGet(p->EndpointsToEnable[i]); }
    for (i = 0; i < p->EndpointsToDisableCount && ndis < 31; i++) { dis[ndis++] = KxEpGet(p->EndpointsToDisable[i]); }
    if (nen == 0 && ndis == 0) { WdfRequestComplete(r, STATUS_SUCCESS); return; }
    st = KxConfigEp(u, en, nen, dis, ndis, &cc);
    if (!NT_SUCCESS(st)) {
        if (cc == 2u || cc == 0x0Bu) { p->FailureFlags.InsufficientHardwareResourcesForEndpoints = 1; }
        else { p->FailureFlags.InsufficientBandwidth = 1; }
    }
    WdfRequestComplete(r, st);
}

static VOID KxJobEpReset(PKX_DEV d, WDFREQUEST r)
{
    PENDPOINT_RESET p;
    PKX_EP e;
    PKX_UDEV u;
    ULONG cc = 0;
    KxReqArg1(r, (PVOID *)&p);
    e = KxEpGet(p->Endpoint);
    u = e->Udev;
    if (u == NULL || u->Slot == 0 || !e->Enabled) { WdfRequestComplete(r, STATUS_SUCCESS); return; }
    if (KxEpState(e) == 2 || (p->Flags & FlagEndpointResetPreserveTransferState) || e->Dci < 2) {
        KxEpRecoverHw(e);
    } else {
        /* not halted: drop + add the endpoint, which also resets the data toggle (like usbxhci does) */
        WdfSpinLockAcquire(d->Lock);
        KxRingReset(&e->Ring);
        WdfSpinLockRelease(d->Lock);
        KxInClear(u);
        KxInCtl(u)[0] = 1u << e->Dci;
        KxInCtl(u)[1] = 1u | (1u << e->Dci);
        KxFillEp(u, e);
        KxFillSlot(u, KxMaxDci(u));
        cc = KxCmd(d, (ULONG)u->InCtx->Pa, (ULONG)(u->InCtx->Pa >> 32), 0, TRB_TYPE(TRB_CONFIG_EP) | (u->Slot << 24), NULL);
        KxLog(d, 13, (u->Slot << 16) | (e->Dci << 8) | 0xC0u | (cc & 0xFu));
    }
    WdfRequestComplete(r, STATUS_SUCCESS);
}

static VOID KxJobEp0Update(PKX_DEV d, WDFREQUEST r)
{
    PDEFAULT_ENDPOINT_UPDATE p;
    PKX_UDEV u;
    PKX_EP e0;
    ULONG cc;
    KxReqArg1(r, (PVOID *)&p);
    u = KxUdevGet(p->UsbDevice);
    e0 = KxEpGet(p->DefaultEndpoint);
    u->Ep0Mps = p->MaxPacketSize;
    if (u->Slot == 0) { WdfRequestComplete(r, STATUS_SUCCESS); return; }
    KxInClear(u);
    KxInCtl(u)[1] = 2u;                                 /* A1 */
    KxFillSlot(u, KxMaxDci(u));
    WdfSpinLockAcquire(d->Lock);
    KxFillEp0(u, e0);
    WdfSpinLockRelease(d->Lock);
    cc = KxCmd(d, (ULONG)u->InCtx->Pa, (ULONG)(u->InCtx->Pa >> 32), 0, TRB_TYPE(TRB_EVAL_CTX) | (u->Slot << 24), NULL);
    KxLog(d, 24, (u->Slot << 16) | (p->MaxPacketSize & 0xFFFFu));
    WdfRequestComplete(r, cc == CC_SUCCESS ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}

/* ======================================================================== root hub */

static VOID KxPortWrite(PKX_DEV d, ULONG port, ULONG set)
{
    ULONG ps = Rd(d->Op, OP_PORTSC(port));
    Wr(d->Op, OP_PORTSC(port), (ps & PS_KEEP) | set);
}

static VOID KxPortLink(PKX_DEV d, ULONG port, ULONG pls)
{
    ULONG ps = Rd(d->Op, OP_PORTSC(port));
    Wr(d->Op, OP_PORTSC(port), (ps & PS_KEEP) | (pls << PS_PLS_SHIFT) | PS_LWS);
}

static VOID KxPortResume(PKX_DEV d, ULONG port)
{
    KxPortLink(d, port, 15);
    KxStall(20000);
    KxPortLink(d, port, 0);
    KxStall(10000);
    d->SuspendChange[port] = TRUE;
}

static ULONG KxPortStatus20(PKX_DEV d, ULONG port)
{
    ULONG ps = Rd(d->Op, OP_PORTSC(port)), s = 0, c = 0, sp = (ps >> PS_SPEED_SHIFT) & 0xFu;
    if (ps & PS_CCS) { s |= 1u << 0; }
    if (ps & PS_PED) { s |= 1u << 1; }
    if (((ps & PS_PLS_MASK) >> PS_PLS_SHIFT) == 3) { s |= 1u << 2; }
    if (ps & PS_OCA) { s |= 1u << 3; }
    if (ps & PS_PR)  { s |= 1u << 4; }
    if (ps & PS_PP)  { s |= 1u << 8; }
    if ((ps & PS_CCS) && sp == XS_LOW)  { s |= 1u << 9; }
    if ((ps & PS_CCS) && sp == XS_HIGH) { s |= 1u << 10; }
    if (ps & PS_CSC) { c |= 1u << 0; }
    if (ps & PS_PEC) { c |= 1u << 1; }
    if (d->SuspendChange[port]) { c |= 1u << 2; }
    if (ps & PS_OCC) { c |= 1u << 3; }
    if (ps & (PS_PRC | PS_WRC)) { c |= 1u << 4; }
    return s | (c << 16);
}

static ULONG KxPortStatus30(PKX_DEV d, ULONG port)
{
    ULONG ps = Rd(d->Op, OP_PORTSC(port)), s = 0;
    /* kept unpowered in v0.1: report "powered, no device, RxDetect" once the hub powered it */
    if (ps & PS_CCS) { s |= 1u << 0; }
    if (ps & PS_OCA) { s |= 1u << 3; }
    if (d->SsPowered[port]) { s |= (1u << 9) | (5u << 5); } else { s |= 4u << 5; }
    return s;
}

static VOID KxJobRhCtrl(PKX_DEV d, WDFREQUEST r)
{
    PURB urb;
    PUCHAR sp, buf = NULL;
    UCHAR rt, rq;
    USHORT wv, wi, wl;
    ULONG len, v = 0, out = 0, port;
    UCHAR desc[16];
    USBD_STATUS us = USBD_STATUS_SUCCESS;

    KxReqArg1(r, (PVOID *)&urb);
    d->RhCtrl++;
    sp = urb->UrbControlTransferEx.SetupPacket;
    rt = sp[0]; rq = sp[1];
    wv = (USHORT)(sp[2] | (sp[3] << 8));
    wi = (USHORT)(sp[4] | (sp[5] << 8));
    wl = (USHORT)(sp[6] | (sp[7] << 8));
    len = urb->UrbControlTransferEx.TransferBufferLength;
    if (len > wl) { len = wl; }
    port = wi & 0xFFu;
    RtlZeroMemory(desc, sizeof(desc));

    if (rt == 0xA3 && rq == USB_REQUEST_GET_STATUS) {
        if (port == 0 || port > d->MaxPorts) { us = USBD_STATUS_STALL_PID; }
        else { v = (d->PortMajor[port] == 3) ? KxPortStatus30(d, port) : KxPortStatus20(d, port); out = 4; }
    } else if (rt == 0xA0 && rq == USB_REQUEST_GET_STATUS) {
        v = 0; out = 4;
    } else if (rt == 0x23 && (rq == USB_REQUEST_SET_FEATURE || rq == USB_REQUEST_CLEAR_FEATURE)) {
        BOOLEAN set = (rq == USB_REQUEST_SET_FEATURE);
        if (port == 0 || port > d->MaxPorts) { us = USBD_STATUS_STALL_PID; }
        else if (d->PortMajor[port] == 3) {
            if (wv == 8) { d->SsPowered[port] = set; }  /* PORT_POWER: remembered only (port stays off in v0.1) */
        } else {
            KxLog(d, 23, (port << 16) | ((wv & 0xFFu) << 8) | (set ? 1u : 0u));
            switch (wv) {
            case 1:  if (!set) { KxPortWrite(d, port, PS_PED); } break;                          /* PORT_ENABLE */
            case 2:  if (set) { KxPortLink(d, port, 3); KxStall(10000); } else { KxPortResume(d, port); } break;
            case 4:  if (set) { KxPortWrite(d, port, PS_PR); } break;                            /* PORT_RESET */
            case 8:  if (set) { KxPortWrite(d, port, PS_PP); }
                     else { ULONG ps = Rd(d->Op, OP_PORTSC(port)); Wr(d->Op, OP_PORTSC(port), (ps & PS_KEEP) & ~PS_PP); }
                     break;
            case 16: if (!set) { KxPortWrite(d, port, PS_CSC); } break;
            case 17: if (!set) { KxPortWrite(d, port, PS_PEC); } break;
            case 18: if (!set) { d->SuspendChange[port] = FALSE; KxPortWrite(d, port, PS_PLC); } break;
            case 19: if (!set) { KxPortWrite(d, port, PS_OCC); } break;
            case 20: if (!set) { KxPortWrite(d, port, PS_PRC | PS_WRC); } break;
            default: break;                                                                      /* indicator, test, ... */
            }
        }
    } else if ((rt == 0x20) && (rq == USB_REQUEST_SET_FEATURE || rq == USB_REQUEST_CLEAR_FEATURE || rq == 12)) {
        /* hub features, SET_HUB_DEPTH: nothing to do */
    } else if (rt == 0xA0 && rq == USB_REQUEST_GET_DESCRIPTOR) {
        if ((wv >> 8) == 0x2A) {
            desc[0] = 12; desc[1] = 0x2A; desc[2] = (UCHAR)d->MaxPorts; desc[3] = 0x09; desc[5] = 10; out = 12;
        } else {
            desc[0] = 9; desc[1] = 0x29; desc[2] = (UCHAR)d->MaxPorts; desc[3] = 0x09; desc[5] = 10; desc[8] = 0xFF; out = 9;
        }
        if (out > len) { out = len; }
    } else if (rt == 0xA3 && rq == 8) {                 /* GET_PORT_ERR_COUNT */
        v = 0; out = 2;
    } else {
        KxLog(d, 15, ((ULONG)rt << 16) | ((ULONG)rq << 8) | (wv & 0xFFu));
        us = USBD_STATUS_STALL_PID;
    }

    if (us == USBD_STATUS_SUCCESS && out != 0) {
        if (desc[0] == 0) { desc[0] = (UCHAR)v; desc[1] = (UCHAR)(v >> 8); desc[2] = (UCHAR)(v >> 16); desc[3] = (UCHAR)(v >> 24); }
        if (out > len) { out = len; }
        if (urb->UrbControlTransferEx.TransferBufferMDL != NULL) {
            buf = (PUCHAR)MmGetSystemAddressForMdlSafe(urb->UrbControlTransferEx.TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute);
        } else {
            buf = (PUCHAR)urb->UrbControlTransferEx.TransferBuffer;
        }
        if (buf != NULL) { RtlCopyMemory(buf, desc, out); } else { out = 0; }
    }
    urb->UrbControlTransferEx.TransferBufferLength = (us == USBD_STATUS_SUCCESS) ? out : 0;
    urb->UrbHeader.Status = us;
    WdfRequestComplete(r, us == USBD_STATUS_SUCCESS ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
    if (rt == 0x23 && port <= d->MaxPorts) {
        InterlockedAnd(&d->RhReported, ~(LONG)(1u << port));
        KxRhNotify(d);                                  /* another change may still be pending on this port */
    }                  /* a cleared change may leave another one pending */
}

VOID KxRhControlUrb(UCXROOTHUB UcxRootHub, WDFREQUEST Request)
{
    PKX_DEV d = KxRhGet(UcxRootHub)->Dev;
    d->RhCtrlIn++;
    if (d->RhCtrlIn <= 12) {
        PURB u0;
        KxReqArg1(Request, (PVOID *)&u0);
        if (u0 != NULL) {
            PUCHAR sp0 = u0->UrbControlTransferEx.SetupPacket;
            KxLog(d, 34, ((ULONG)sp0[0] << 16) | ((ULONG)sp0[1] << 8) | sp0[2]);
        } else {
            KxLog(d, 34, 0xFFFFFFu);
        }
    }
    if (!d->HwReady || !KxJobQueue(d, J_RH_CTRL, Request, NULL, NULL, 0)) {
        PURB urb;
        KxReqArg1(Request, (PVOID *)&urb);
        KxFailUrb(Request, urb, USBD_STATUS_DEVICE_GONE, STATUS_UNSUCCESSFUL);
    }
}

VOID KxRhIntCancel(WDFREQUEST Request)
{
    BOOLEAN mine = FALSE;
    if (gKxDev == NULL) { return; }
    WdfSpinLockAcquire(gKxDev->Lock);
    if (gKxDev->RhIntReq == Request) { gKxDev->RhIntReq = NULL; mine = TRUE; }
    WdfSpinLockRelease(gKxDev->Lock);
    KxLog(gKxDev, 33, 0xCCu);
    if (mine) { WdfRequestComplete(Request, STATUS_CANCELLED); }
}

VOID KxRhInterruptTx(UCXROOTHUB UcxRootHub, WDFREQUEST Request)
{
    PKX_DEV d = KxRhGet(UcxRootHub)->Dev;
    ULONG map = d->HwReady ? KxPortChangeMap(d) : 0;
    WDFREQUEST old = NULL;
    NTSTATUS st;
    d->RhIntReqs++;
    InterlockedAnd(&d->RhReported, (LONG)map);
    if ((map & ~(ULONG)d->RhReported) != 0) { KxLog(d, 33, 0x100u | (map & 0xFFu)); KxRhComplete(d, Request, map); return; }
    WdfSpinLockAcquire(d->Lock);
    if (d->RhIntReq != NULL) {
        old = d->RhIntReq;                              /* should not happen: only one is ever outstanding */
        if (WdfRequestUnmarkCancelable(old) == STATUS_CANCELLED) { old = NULL; }
        d->RhIntReq = NULL;
    }
    st = WdfRequestMarkCancelableEx(Request, KxRhIntCancel);
    if (NT_SUCCESS(st)) { d->RhIntReq = Request; }
    WdfSpinLockRelease(d->Lock);
    if (old != NULL) { d->RhIntFails++; KxLog(d, 33, 0x200u); WdfRequestComplete(old, STATUS_CANCELLED); }
    if (!NT_SUCCESS(st)) { d->RhIntFails++; KxLog(d, 33, 0x300u); WdfRequestComplete(Request, STATUS_CANCELLED); return; }
    if (d->RhIntReqs <= 4) { KxLog(d, 33, d->RhIntReqs & 0xFFu); }
}

VOID KxRhGetInfo(UCXROOTHUB UcxRootHub, WDFREQUEST Request)
{
    PKX_DEV d = KxRhGet(UcxRootHub)->Dev;
    PROOTHUB_INFO ri;
    KxReqArg1(Request, (PVOID *)&ri);
    if (ri == NULL || ri->Size < sizeof(ROOTHUB_INFO)) { KxLog(d, 26, 0xEE0000u | (ri ? (ri->Size & 0xFFFFu) : 0u)); WdfRequestComplete(Request, STATUS_INVALID_PARAMETER); return; }
    ri->ControllerType = ControllerTypeXhci;
    ri->NumberOf20Ports = (USHORT)d->N2;
    ri->NumberOf30Ports = (USHORT)d->N3;
    ri->MaxU1ExitLatency = 0;
    ri->MaxU2ExitLatency = 0;
    KxLog(d, 26, (d->N2 << 8) | d->N3);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

VOID KxRhGet20PortInfo(UCXROOTHUB UcxRootHub, WDFREQUEST Request)
{
    PKX_DEV d = KxRhGet(UcxRootHub)->Dev;
    PROOTHUB_20PORTS_INFO pi;
    ULONG p, i = 0;
    KxReqArg1(Request, (PVOID *)&pi);
    if (pi == NULL || pi->PortInfoArray == NULL) { KxLog(d, 31, 0xEEEEEEu); WdfRequestComplete(Request, STATUS_INVALID_PARAMETER); return; }
    for (p = 1; p <= d->MaxPorts && i < pi->NumberOfPorts; p++) {
        PROOTHUB_20PORT_INFO e;
        if (d->PortMajor[p] == 3) { continue; }
        e = pi->PortInfoArray[i++];
        e->PortNumber = (USHORT)p;
        e->MinorRevision = d->PortMinor[p];
        e->HubDepth = d->PortDepth[p];
        e->Removable = TriStateTrue;
        e->IntegratedHubImplemented = TriStateFalse;
        e->DebugCapable = TriStateFalse;
        e->ControllerUsb20HardwareLpmFlags.AsUchar = 0;
    }
    KxLog(d, 31, ((ULONG)pi->NumberOfPorts << 16) | ((ULONG)pi->PortInfoSize << 4) | (i & 0xFu));
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

VOID KxRhGet30PortInfo(UCXROOTHUB UcxRootHub, WDFREQUEST Request)
{
    PKX_DEV d = KxRhGet(UcxRootHub)->Dev;
    PROOTHUB_30PORTS_INFO pi;
    ULONG p, i = 0;
    KxReqArg1(Request, (PVOID *)&pi);
    if (pi == NULL) { KxLog(d, 32, 0xEEEEEEu); WdfRequestComplete(Request, STATUS_INVALID_PARAMETER); return; }
    for (p = 1; p <= d->MaxPorts && i < pi->NumberOfPorts && pi->PortInfoArray != NULL && !d->NoSs; p++) {
        PROOTHUB_30PORT_INFO e;
        if (d->PortMajor[p] != 3) { continue; }
        e = pi->PortInfoArray[i++];
        e->PortNumber = (USHORT)p;
        e->MinorRevision = 0;                           /* plain USB 3.0: no SuperSpeedPlus speed table needed */
        e->HubDepth = d->PortDepth[p];
        e->Removable = TriStateTrue;
        e->DebugCapable = TriStateFalse;
        if (pi->PortInfoSize >= sizeof(ROOTHUB_30PORT_INFO_EX)) {
            ((PROOTHUB_30PORT_INFO_EX)e)->SpeedsCount = 0;
        }
    }
    KxLog(d, 32, ((ULONG)pi->NumberOfPorts << 16) | ((ULONG)pi->PortInfoSize << 4) | (i & 0xFu));
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/* ======================================================================== UCX controller callbacks */

NTSTATUS KxQueryUsbCapability(UCXCONTROLLER UcxController, PGUID CapabilityType, ULONG OutputBufferLength, PVOID OutputBuffer, PULONG ResultLength)
{
    PKX_DEV d = KxCtrlGet(UcxController)->Dev;
    d->CapQueries++;
    NTSTATUS st = STATUS_NOT_IMPLEMENTED;
    if (CapabilityType != NULL && d->CapQueries <= 12) { KxLog(d, 35, CapabilityType->Data1 & 0xFFFFFFu); }
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(OutputBuffer);
    *ResultLength = 0;
    if (CapabilityType != NULL &&
        (IsEqualGUID(CapabilityType, &GUID_USB_CAPABILITY_CHAINED_MDLS) ||
         IsEqualGUID(CapabilityType, &GUID_USB_CAPABILITY_STATIC_STREAMS) ||
         IsEqualGUID(CapabilityType, &GUID_USB_CAPABILITY_SELECTIVE_SUSPEND) ||
         IsEqualGUID(CapabilityType, &GUID_USB_CAPABILITY_FUNCTION_SUSPEND) ||
         IsEqualGUID(CapabilityType, &GUID_USB_CAPABILITY_HIGH_BANDWIDTH_ISOCH) ||
         IsEqualGUID(CapabilityType, &GUID_USB_CAPABILITY_DEVICE_CONNECTION_HIGH_SPEED_COMPATIBLE) ||
         IsEqualGUID(CapabilityType, &GUID_USB_CAPABILITY_DEVICE_CONNECTION_SUPER_SPEED_COMPATIBLE) ||
         IsEqualGUID(CapabilityType, &GUID_USB_CAPABILITY_CLEAR_TT_BUFFER_ON_ASYNC_TRANSFER_CANCEL))) {
        st = STATUS_NOT_SUPPORTED;
    }
    if (d->CapQueries <= 12) { KxLog(d, 36, (st == STATUS_NOT_SUPPORTED) ? 1u : 2u); }
    return st;
}

NTSTATUS KxGetFrameNumber(UCXCONTROLLER UcxController, PULONG FrameNumber)
{
    PKX_DEV d = KxCtrlGet(UcxController)->Dev;
    *FrameNumber = d->HwReady ? (Rd(d->Rt, 0) & 0x3FFFu) >> 3 : 0;
    return STATUS_SUCCESS;
}

VOID KxControllerReset(UCXCONTROLLER UcxController)
{
    UCX_CONTROLLER_RESET_COMPLETE_INFO i;
    UCX_CONTROLLER_RESET_COMPLETE_INFO_INIT(&i, UcxControllerStatePreserved, TRUE);
    PKX_DEV d = KxCtrlGet(UcxController)->Dev;
    d->Resets++;
    KxLog(d, 27, d->Resets & 0xFFFFFFu);
    UcxControllerResetComplete(UcxController, &i);
}

NTSTATUS KxUsbDeviceAdd(UCXCONTROLLER UcxController, PUCXUSBDEVICE_INFO Info, PUCXUSBDEVICE_INIT UsbDeviceInit)
{
    PKX_DEV d = KxCtrlGet(UcxController)->Dev;
    UCX_USBDEVICE_EVENT_CALLBACKS cb;
    WDF_OBJECT_ATTRIBUTES a;
    UCXUSBDEVICE ud;
    PKX_UDEV u;
    NTSTATUS st;
    ULONG i, depth;

    UCX_USBDEVICE_EVENT_CALLBACKS_INIT(&cb, KxDevEndpointsConfigure, KxDevEnable, KxDevDisable, KxDevReset, KxDevAddress,
                                       KxDevUpdate, KxDevHubInfo, KxDevDefaultEndpointAdd, KxDevEndpointAdd);
    UcxUsbDeviceInitSetEventCallbacks(UsbDeviceInit, &cb);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, KX_UDEV);
    a.EvtCleanupCallback = KxUdevCleanup;
    st = UcxUsbDeviceCreate(UcxController, &UsbDeviceInit, &a, &ud);
    if (!NT_SUCCESS(st)) { KxLog(d, 28, (ULONG)st & 0xFFFFFFu); return st; }
    u = KxUdevGet(ud);
    RtlZeroMemory(u, sizeof(*u));
    u->Dev = d;
    u->Ucx = ud;
    switch (Info->DeviceSpeed) {
    case UsbLowSpeed:   u->Speed = XS_LOW; break;
    case UsbFullSpeed:  u->Speed = XS_FULL; break;
    case UsbHighSpeed:  u->Speed = XS_HIGH; break;
    default:            u->Speed = XS_SUPER; break;
    }
    depth = Info->PortPath.PortPathDepth;
    if (depth > MAX_USB_DEVICE_DEPTH) { depth = MAX_USB_DEVICE_DEPTH; }
    u->Depth = depth;
    u->RootPort = (depth > 0) ? Info->PortPath.PortPath[0] : 0;
    for (i = 1; i < depth; i++) {
        ULONG pn = Info->PortPath.PortPath[i];
        u->Route |= ((pn > 15) ? 15u : pn) << (4u * (i - 1u));
    }
    if (Info->TtHub != NULL) {
        u->TtHub = KxUdevGet(Info->TtHub);
        i = Info->PortPath.TTHubDepth;
        u->TtPort = (i < depth) ? Info->PortPath.PortPath[i] : 0;
    }
    u->Ep0Mps = (u->Speed == XS_SUPER) ? 512u : (u->Speed == XS_HIGH ? 64u : 8u);
    u->InCtx = KxBufGet(d, FALSE);
    u->OutCtx = KxBufGet(d, FALSE);
    if (u->InCtx == NULL || u->OutCtx == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }
    KxLog(d, 29, (u->Speed << 20) | (depth << 16) | ((u->RootPort & 0xFFu) << 8) | (u->Route & 0xFFu));
    return STATUS_SUCCESS;
}

VOID KxUdevCleanup(WDFOBJECT Object)
{
    PKX_UDEV u = KxUdevGet((UCXUSBDEVICE)Object);
    PKX_DEV d = u->Dev;
    if (d == NULL) { return; }
    WdfSpinLockAcquire(d->Lock);
    if (u->Slot != 0 && u->Slot < 256 && d->SlotDev[u->Slot] == u) {
        d->SlotDev[u->Slot] = NULL;
        ((volatile ULONG64 *)d->Dcbaa->Va)[u->Slot] = 0;
    }
    WdfSpinLockRelease(d->Lock);
    KxBufPut(d, u->InCtx);
    KxBufPut(d, u->OutCtx);
    u->InCtx = NULL;
    u->OutCtx = NULL;
}

static NTSTATUS KxEpCreate(PKX_DEV d, UCXUSBDEVICE ud, PUCXENDPOINT_INIT init, BOOLEAN isDefault, PKX_EP *out)
{
    WDF_OBJECT_ATTRIBUTES a, qa;
    WDF_IO_QUEUE_CONFIG qc;
    UCXENDPOINT ue;
    PKX_EP e;
    NTSTATUS st;

    if (isDefault) {
        UCX_DEFAULT_ENDPOINT_EVENT_CALLBACKS cb;
        UCX_DEFAULT_ENDPOINT_EVENT_CALLBACKS_INIT(&cb, KxEpPurge, KxEpStart, KxEpAbort, KxEpOkToCancel, KxEp0Update);
        UcxDefaultEndpointInitSetEventCallbacks(init, &cb);
    } else {
        UCX_ENDPOINT_EVENT_CALLBACKS cb;
        UCX_ENDPOINT_EVENT_CALLBACKS_INIT(&cb, KxEpPurge, KxEpStart, KxEpAbort, KxEpReset, KxEpOkToCancel, NULL, NULL, NULL);
        UcxEndpointInitSetEventCallbacks(init, &cb);
    }
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, KX_EP);
    a.EvtCleanupCallback = KxEpCleanup;
    st = UcxEndpointCreate(ud, &init, &a, &ue);
    if (!NT_SUCCESS(st)) { return st; }
    e = KxEpGet(ue);
    RtlZeroMemory(e, sizeof(*e));
    e->Dev = d;
    e->Udev = KxUdevGet(ud);
    e->Ucx = ue;
    WDF_IO_QUEUE_CONFIG_INIT(&qc, WdfIoQueueDispatchSequential);
    qc.EvtIoInternalDeviceControl = KxEpIo;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&qa, KX_QCTX);
    qa.ParentObject = ue;
    st = WdfIoQueueCreate(d->Device, &qc, &qa, &e->Queue);
    if (!NT_SUCCESS(st)) { return st; }
    KxQGet(e->Queue)->Ep = e;
    UcxEndpointSetWdfIoQueue(ue, e->Queue);
    e->Ring.Buf = KxBufGet(d, FALSE);
    if (e->Ring.Buf == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }
    KxRingReset(&e->Ring);
    *out = e;
    return STATUS_SUCCESS;
}

NTSTATUS KxDevDefaultEndpointAdd(UCXCONTROLLER UcxController, UCXUSBDEVICE UcxUsbDevice, ULONG MaxPacketSize, PUCXENDPOINT_INIT UcxEndpointInit)
{
    PKX_DEV d = KxCtrlGet(UcxController)->Dev;
    PKX_EP e = NULL;
    NTSTATUS st = KxEpCreate(d, UcxUsbDevice, UcxEndpointInit, TRUE, &e);
    if (!NT_SUCCESS(st)) { return st; }
    e->Dci = 1;
    e->Type = EPT_CTRL;
    e->MpsRaw = (USHORT)MaxPacketSize;
    KxUdevGet(UcxUsbDevice)->Ep0Mps = MaxPacketSize;
    e->Bounce = KxBufGet(d, TRUE);
    return (e->Bounce != NULL) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS KxDevEndpointAdd(UCXCONTROLLER UcxController, UCXUSBDEVICE UcxUsbDevice, PUSB_ENDPOINT_DESCRIPTOR Desc, ULONG DescLen,
                          PUSB_SUPERSPEED_ENDPOINT_COMPANION_DESCRIPTOR Ss, PUCXENDPOINT_INIT UcxEndpointInit)
{
    PKX_DEV d = KxCtrlGet(UcxController)->Dev;
    PKX_EP e = NULL;
    NTSTATUS st;
    if (Desc == NULL || DescLen < sizeof(USB_ENDPOINT_DESCRIPTOR)) { return STATUS_INVALID_PARAMETER; }
    st = KxEpCreate(d, UcxUsbDevice, UcxEndpointInit, FALSE, &e);
    if (!NT_SUCCESS(st)) { return st; }
    e->Addr = Desc->bEndpointAddress;
    e->Type = (UCHAR)(Desc->bmAttributes & 3u);
    e->MpsRaw = Desc->wMaxPacketSize;
    e->Interval = Desc->bInterval;
    e->Dci = (ULONG)(Desc->bEndpointAddress & 0xFu) * 2u + ((Desc->bEndpointAddress & 0x80u) ? 1u : 0u);
    if (Ss != NULL) { e->SsBurst = Ss->bMaxBurst; e->SsBytesPerInterval = Ss->wBytesPerInterval; }
    if (e->Type == EPT_BULK || e->Type == EPT_CTRL) { e->Bounce = KxBufGet(d, TRUE); }
    else if (e->Type == EPT_INT) { e->Bounce = KxBufGet(d, FALSE); }
    if (e->Type != EPT_ISO && e->Bounce == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }
    return STATUS_SUCCESS;
}

VOID KxEpCleanup(WDFOBJECT Object)
{
    PKX_EP e = KxEpGet((UCXENDPOINT)Object);
    PKX_DEV d = e->Dev;
    if (d == NULL) { return; }
    WdfSpinLockAcquire(d->Lock);
    if (e->Udev != NULL && e->Dci < 32 && e->Udev->Ep[e->Dci] == e) { e->Udev->Ep[e->Dci] = NULL; }
    WdfSpinLockRelease(d->Lock);
    KxBufPut(d, e->Ring.Buf);
    KxBufPut(d, e->Bounce);
    e->Ring.Buf = NULL;
    e->Bounce = NULL;
}

/* USB device management requests: all go to the worker (they may arrive at DISPATCH_LEVEL) */
#define KX_DEVJOB(fn, jt) \
VOID fn(UCXCONTROLLER UcxController, WDFREQUEST Request) \
{ \
    PKX_DEV d = KxCtrlGet(UcxController)->Dev; \
    if (!d->HwReady || !KxJobQueue(d, jt, Request, NULL, NULL, 0)) { WdfRequestComplete(Request, STATUS_DEVICE_NOT_READY); } \
}
KX_DEVJOB(KxDevEndpointsConfigure, J_EP_CONFIG)
KX_DEVJOB(KxDevEnable, J_DEV_ENABLE)
KX_DEVJOB(KxDevReset, J_DEV_RESET)
KX_DEVJOB(KxDevAddress, J_DEV_ADDRESS)
KX_DEVJOB(KxDevUpdate, J_DEV_UPDATE)
KX_DEVJOB(KxDevHubInfo, J_HUBINFO)
KX_DEVJOB(KxEp0Update, J_EP0_UPDATE)

VOID KxDevDisable(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    PKX_DEV d = KxCtrlGet(UcxController)->Dev;
    if (!d->HwReady || !KxJobQueue(d, J_DEV_DISABLE, Request, NULL, NULL, 0)) { WdfRequestComplete(Request, STATUS_SUCCESS); }
}

VOID KxEpReset(UCXCONTROLLER UcxController, UCXENDPOINT UcxEndpoint, WDFREQUEST Request)
{
    PKX_DEV d = KxCtrlGet(UcxController)->Dev;
    UNREFERENCED_PARAMETER(UcxEndpoint);
    if (!d->HwReady || !KxJobQueue(d, J_EP_RESET, Request, NULL, NULL, 0)) { WdfRequestComplete(Request, STATUS_SUCCESS); }
}

VOID KxPurgeDone(WDFQUEUE Queue, WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Queue);
    UcxEndpointPurgeComplete((UCXENDPOINT)Context);
}

VOID KxAbortDone(WDFQUEUE Queue, WDFCONTEXT Context)
{
    WdfIoQueueStart(Queue);
    UcxEndpointAbortComplete((UCXENDPOINT)Context);
}

VOID KxEpPurge(UCXCONTROLLER UcxController, UCXENDPOINT UcxEndpoint)
{
    UNREFERENCED_PARAMETER(UcxController);
    WdfIoQueuePurge(KxEpGet(UcxEndpoint)->Queue, KxPurgeDone, UcxEndpoint);
}

VOID KxEpStart(UCXCONTROLLER UcxController, UCXENDPOINT UcxEndpoint)
{
    UNREFERENCED_PARAMETER(UcxController);
    WdfIoQueueStart(KxEpGet(UcxEndpoint)->Queue);
}

VOID KxEpAbort(UCXCONTROLLER UcxController, UCXENDPOINT UcxEndpoint)
{
    UNREFERENCED_PARAMETER(UcxController);
    WdfIoQueuePurge(KxEpGet(UcxEndpoint)->Queue, KxAbortDone, UcxEndpoint);
}

VOID KxEpOkToCancel(UCXENDPOINT UcxEndpoint)
{
    UNREFERENCED_PARAMETER(UcxEndpoint);
}

/* ======================================================================== registry diagnostics */

static VOID KxRegName(PWCHAR buf, PCWSTR pre, ULONG n)
{
    ULONG i = 0;
    while (pre[i] != 0 && i < 8) { buf[i] = pre[i]; i++; }
    buf[i++] = (WCHAR)(L'0' + (n / 10u) % 10u);
    buf[i++] = (WCHAR)(L'0' + n % 10u);
    buf[i] = 0;
}

static VOID KxRegPut(WDFKEY k, PCWSTR name, ULONG v)
{
    UNICODE_STRING s;
    RtlInitUnicodeString(&s, name);
    (VOID)WdfRegistryAssignULong(k, &s, v);
}

static ULONG KxRegGet(WDFKEY k, PCWSTR name, ULONG def)
{
    UNICODE_STRING s;
    ULONG v = def;
    RtlInitUnicodeString(&s, name);
    if (!NT_SUCCESS(WdfRegistryQueryULong(k, &s, &v))) { v = def; }
    return v;
}

static VOID KxDiagWrite(PKX_DEV d, BOOLEAN flush)
{
    WDFKEY k;
    WCHAR nm[16];
    ULONG i, n, first;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) { return; }
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &k))) { return; }
    KxRegPut(k, L"Version", KX_VERSION);
    KxRegPut(k, L"State", d->State);
    KxRegPut(k, L"InitStep", d->InitStep);
    KxRegPut(k, L"InitSts", d->InitSts);
    KxRegPut(k, L"MaxSlots", d->MaxSlots);
    KxRegPut(k, L"MaxPorts", d->MaxPorts);
    KxRegPut(k, L"HccParams1", d->HccP1);
    KxRegPut(k, L"Offsets", (d->CapLen << 24) | ((d->RtOff >> 4) << 12) | (d->DbOff >> 4));
    KxRegPut(k, L"Scratch", d->MaxScratch);
    KxRegPut(k, L"Ports20", d->N2);
    KxRegPut(k, L"Ports30", d->N3);
    KxRegPut(k, L"Intrs", d->Intrs);
    KxRegPut(k, L"PollRuns", d->PollRuns);
    KxRegPut(k, L"PollEvents", d->PollEvents);
    KxRegPut(k, L"Events", d->Events);
    KxRegPut(k, L"Xfers", d->Xfers);
    KxRegPut(k, L"XferErrs", d->XferErrs);
    KxRegPut(k, L"Cmds", d->Cmds);
    KxRegPut(k, L"CmdTimeouts", d->CmdTimeouts);
    KxRegPut(k, L"Stray", d->Stray);
    KxRegPut(k, L"RhCtrl", d->RhCtrl);
    KxRegPut(k, L"RhInts", d->RhInts);
    KxRegPut(k, L"PortEvents", d->PortEvents);
    KxRegPut(k, L"SlotsEnabled", d->Slots);
    KxRegPut(k, L"Configs", d->Configs);
    KxRegPut(k, L"Cancels", d->Cancels);
    KxRegPut(k, L"Recovers", d->Recovers);
    KxRegPut(k, L"Unsupported", d->Unsupported);
    KxRegPut(k, L"PoolFail", d->PoolFail);
    KxRegPut(k, L"JobFull", d->JobFull);
    KxRegPut(k, L"LastUsbSts", d->LastUsbSts);
    KxRegPut(k, L"AliveSec", d->AliveSec);
    KxRegPut(k, L"RhIntReqs", d->RhIntReqs);
    KxRegPut(k, L"RhIntFails", d->RhIntFails);
    KxRegPut(k, L"RhCtrlIn", d->RhCtrlIn);
    KxRegPut(k, L"CapQueries", d->CapQueries);
    KxRegPut(k, L"Resets", d->Resets);
    KxRegPut(k, L"NoSsUsed", d->NoSs);
    if (d->Regs != NULL && d->HwReady) {
        KxRegPut(k, L"UsbCmd", Rd(d->Op, OP_USBCMD));
        KxRegPut(k, L"UsbSts", Rd(d->Op, OP_USBSTS));
        for (i = 1; i <= d->MaxPorts && i <= 4; i++) { KxRegName(nm, L"PortSc", i); KxRegPut(k, nm, Rd(d->Op, OP_PORTSC(i))); }
    }
    for (i = 0; i < 8; i++) { KxRegName(nm, L"Ep", i); KxRegPut(k, nm, d->EpLog[i]); }
    n = d->EvCount;
    KxRegPut(k, L"EvCount", n);
    first = (n > 32) ? n - 32 : 0;
    for (i = 0; i < 32; i++) {
        KxRegName(nm, L"Ev", i);
        KxRegPut(k, nm, (first + i < n) ? d->EvLog[(first + i) % KX_EVLOG] : 0u);
    }
    if (flush) { (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(k)); }
    WdfRegistryClose(k);
}

static VOID KxGuardSet(ULONG running, ULONG trips)
{
    WDFKEY k;
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &k))) { return; }
    KxRegPut(k, L"GuardRunning", running);
    KxRegPut(k, L"GuardTrips", trips);
    (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(k));
    WdfRegistryClose(k);
}

/* ======================================================================== worker thread */

VOID KxWorker(PVOID Context)
{
    PKX_DEV d = (PKX_DEV)Context;
    LARGE_INTEGER to;
    ULONG64 lastDiag = 0, now, startT = 0;
    ULONG writes = 0;
    BOOLEAN guardCleared = FALSE;
    KIRQL irql;

    to.QuadPart = -10000LL * 500;                       /* 500 ms */
    for (;;) {
        KX_JOB j = { 0 };
        BOOLEAN have = FALSE;
        KeAcquireSpinLock(&d->JobLock, &irql);
        if (d->JobHead != d->JobTail) {
            j = d->Jobs[d->JobHead];
            d->JobHead = (d->JobHead + 1u) % KX_JOBS;
            have = TRUE;
        }
        KeReleaseSpinLock(&d->JobLock, irql);
        if (have) {
            switch (j.Type) {
            case J_RH_CTRL:     KxJobRhCtrl(d, j.Req); break;
            case J_DEV_ENABLE:  KxJobEnable(d, j.Req); break;
            case J_DEV_ADDRESS: KxJobAddress(d, j.Req); break;
            case J_DEV_RESET:   KxJobReset(d, j.Req); break;
            case J_DEV_DISABLE: KxJobDisable(d, j.Req); break;
            case J_DEV_UPDATE:  KxJobUpdate(d, j.Req); break;
            case J_HUBINFO:     KxJobHubInfo(d, j.Req); break;
            case J_EP_CONFIG:   KxJobEpConfig(d, j.Req); break;
            case J_EP_RESET:    KxJobEpReset(d, j.Req); break;
            case J_EP0_UPDATE:  KxJobEp0Update(d, j.Req); break;
            case J_EP_CANCEL:   KxJobCancel((PKX_EP)j.Obj); break;
            case J_EP_RECOVER:  KxJobRecover((PKX_EP)j.Obj); break;
            case J_PORT_RESUME: if (d->HwReady && j.Arg >= 1 && j.Arg <= d->MaxPorts) { KxPortResume(d, j.Arg); KxRhNotify(d); } break;
            default: break;
            }
            if (j.Ref != NULL) { WdfObjectDereference(j.Ref); }
        } else {
            if (d->WorkerStop) { break; }
            (VOID)KeWaitForSingleObject(&d->JobEvent, Executive, KernelMode, FALSE, &to);
        }
        now = KeQueryInterruptTime();
        if (d->State == 2 && startT == 0) { startT = now; }
        if (startT != 0 && d->State == 2) { d->AliveSec = (ULONG)((now - startT) / 10000000ULL); }
        if (now - lastDiag >= 20000000ULL) {            /* every 2 s */
            lastDiag = now;
            writes++;
            KxDiagWrite(d, (writes <= 3) || ((writes % 15u) == 0));
        }
        if (!guardCleared && d->State == 2 && d->AliveSec >= 30) {
            guardCleared = TRUE;
            KxGuardSet(0, 0);
        }
    }
    KxDiagWrite(d, TRUE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ======================================================================== hardware */

static NTSTATUS KxAllocRings(PKX_DEV d)
{
    ULONG i;
    volatile ULONG *e;
    if (d->Dcbaa != NULL) { return STATUS_SUCCESS; }
    d->Dcbaa = KxBufGet(d, FALSE);
    d->Cmd.Buf = KxBufGet(d, FALSE);
    d->Ev = KxBufGet(d, FALSE);
    d->Erst = KxBufGet(d, FALSE);
    if (d->Dcbaa == NULL || d->Cmd.Buf == NULL || d->Ev == NULL || d->Erst == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }
    if (d->MaxScratch != 0) {
        WDF_COMMON_BUFFER_CONFIG cfg;
        d->ScratchArr = KxBufGet(d, FALSE);
        if (d->ScratchArr == NULL) { return STATUS_INSUFFICIENT_RESOURCES; }
        for (i = 0; i < d->MaxScratch && i < KX_MAX_SCRATCH; i++) {
            WDF_COMMON_BUFFER_CONFIG_INIT(&cfg, 0xFFFu);
            if (!NT_SUCCESS(WdfCommonBufferCreateWithConfig(d->Dma, PAGE_SIZE, &cfg, WDF_NO_OBJECT_ATTRIBUTES, &d->ScratchCb[i]))) {
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            RtlZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(d->ScratchCb[i]), PAGE_SIZE);
            ((volatile ULONG64 *)d->ScratchArr->Va)[i] = (ULONG64)WdfCommonBufferGetAlignedLogicalAddress(d->ScratchCb[i]).QuadPart;
        }
    }
    e = (volatile ULONG *)d->Erst->Va;
    e[0] = (ULONG)d->Ev->Pa;
    e[1] = (ULONG)(d->Ev->Pa >> 32);
    e[2] = KX_EV_TRBS;
    e[3] = 0;
    return STATUS_SUCCESS;
}

static VOID KxParseCaps(PKX_DEV d)
{
    ULONG off = ((d->HccP1 >> 16) & 0xFFFFu) << 2, guard = 0, p;
    for (p = 0; p <= KX_MAX_PORTS; p++) { d->PortMajor[p] = 2; d->PortMinor[p] = 0; d->PortDepth[p] = 0; }
    while (off != 0 && off + 16 <= d->MapLen && guard++ < 64) {
        ULONG c0 = Rd(d->Regs, off);
        if ((c0 & 0xFFu) == 1) {                        /* USB legacy support: take OS ownership, no SMIs */
            ULONG t = 0;
            if (c0 & (1u << 16)) {
                Wr(d->Regs, off, c0 | (1u << 24));
                while ((Rd(d->Regs, off) & (1u << 16)) && t++ < 1000) { KxStall(100); }
                if (Rd(d->Regs, off) & (1u << 16)) { Wr(d->Regs, off, (Rd(d->Regs, off) & ~(1u << 16)) | (1u << 24)); }
            } else {
                Wr(d->Regs, off, c0 | (1u << 24));
            }
            Wr(d->Regs, off + 4, 0xE0000000u);
            KxLog(d, 30, (((c0 >> 16) & 0xFFu) << 16) | (((Rd(d->Regs, off) >> 16) & 0xFFu) << 8) | ((t > 0xFFu) ? 0xFFu : t));
        }
        if ((c0 & 0xFFu) == 2) {
            ULONG c2 = Rd(d->Regs, off + 8), first = c2 & 0xFFu, cnt = (c2 >> 8) & 0xFFu, i;
            for (i = 0; i < cnt; i++) {
                p = first + i;
                if (p >= 1 && p <= KX_MAX_PORTS) {
                    d->PortMajor[p] = (UCHAR)(c0 >> 24);
                    d->PortMinor[p] = (UCHAR)(c0 >> 16);
                    d->PortDepth[p] = (UCHAR)((c2 >> 25) & 7u);
                }
            }
            KxLog(d, 4, (first << 16) | (cnt << 12) | ((c0 >> 24) << 8) | ((c0 >> 16) & 0xFFu));
        }
        if (((c0 >> 8) & 0xFFu) == 0) { break; }
        off += ((c0 >> 8) & 0xFFu) << 2;
    }
    d->N2 = 0;
    d->N3 = 0;
    for (p = 1; p <= d->MaxPorts; p++) { if (d->PortMajor[p] == 3) { d->N3++; } else { d->N2++; } }
    if (d->NoSs) { d->N3 = 0; }
    KxLog(d, 37, d->NoSs);
}

NTSTATUS KxPrepareHardware(WDFDEVICE Device, WDFCMRESLIST ResourcesRaw, WDFCMRESLIST ResourcesTranslated)
{
    PKX_DEV d = KxDevGet(Device);
    ULONG i, n, running, trips;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR r, mem = NULL;
    WDF_DMA_ENABLER_CONFIG dc;
    WDFKEY k;
    NTSTATUS st;
    SIZE_T need;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    d->Mode = 2;
    running = 0;
    trips = 0;
    if (NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &k))) {
        d->Mode = KxRegGet(k, L"Mode", 2);
        running = KxRegGet(k, L"GuardRunning", 0);
        d->NoSs = KxRegGet(k, L"NoSsPort", 0);
        trips = KxRegGet(k, L"GuardTrips", 0);
        WdfRegistryClose(k);
    }
    KxLog(d, 1, KX_VERSION);
    if (running != 0) { trips++; KxLog(d, 19, trips); }
    d->GuardTrips = trips;
    if (d->Mode == 0 || trips >= 3) {
        d->State = 8;
        if (running != 0) { KxGuardSet(0, trips); }
        KxDiagWrite(d, TRUE);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    n = WdfCmResourceListGetCount(ResourcesTranslated);
    for (i = 0; i < n; i++) {
        r = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (r != NULL && r->Type == CmResourceTypeMemory && mem == NULL) { mem = r; }
    }
    if (mem == NULL) { d->State = 9; d->InitStep = 1; KxDiagWrite(d, TRUE); return STATUS_DEVICE_CONFIGURATION_ERROR; }
    if (d->Regs == NULL) {
        d->RegPa = mem->u.Memory.Start;
        d->MapLen = mem->u.Memory.Length;
        if (d->MapLen < 0x1000) { d->MapLen = 0x1000; }
        d->Regs = (PUCHAR)MmMapIoSpaceEx(d->RegPa, d->MapLen, PAGE_READWRITE | PAGE_NOCACHE);
        if (d->Regs == NULL) { d->State = 9; d->InitStep = 2; KxDiagWrite(d, TRUE); return STATUS_INSUFFICIENT_RESOURCES; }
    }
    d->CapLen = Rd(d->Regs, CAP_CAPLENGTH) & 0xFFu;
    d->HcsP1 = Rd(d->Regs, CAP_HCSPARAMS1);
    d->HcsP2 = Rd(d->Regs, CAP_HCSPARAMS2);
    d->HccP1 = Rd(d->Regs, CAP_HCCPARAMS1);
    d->DbOff = Rd(d->Regs, CAP_DBOFF) & ~3u;
    d->RtOff = Rd(d->Regs, CAP_RTSOFF) & ~0x1Fu;
    d->MaxSlots = d->HcsP1 & 0xFFu;
    d->MaxPorts = (d->HcsP1 >> 24) & 0xFFu;
    d->Csz = (d->HccP1 >> 2) & 1u;
    d->Ctx = d->Csz ? 64u : 32u;
    d->MaxScratch = (((d->HcsP2 >> 21) & 0x1Fu) << 5) | ((d->HcsP2 >> 27) & 0x1Fu);
    if (d->MaxSlots > KX_MAX_SLOTS) { d->MaxSlots = KX_MAX_SLOTS; }
    if (d->MaxPorts > KX_MAX_PORTS) { d->MaxPorts = KX_MAX_PORTS; }
    KxLog(d, 3, (d->MaxSlots << 16) | (d->MaxPorts << 8) | (d->Csz << 4) | (d->HccP1 & 1u));
    need = d->DbOff + 4u * 256u;
    if (d->RtOff + 0x40u > need) { need = d->RtOff + 0x40u; }
    if (d->CapLen + OP_PORTSC(d->MaxPorts) + 0x10u > need) { need = d->CapLen + OP_PORTSC(d->MaxPorts) + 0x10u; }
    if (need > d->MapLen) {
        PUCHAR big;
        need = (need + 0xFFFu) & ~(SIZE_T)0xFFFu;
        big = (PUCHAR)MmMapIoSpaceEx(d->RegPa, need, PAGE_READWRITE | PAGE_NOCACHE);
        if (big == NULL) { d->State = 9; d->InitStep = 3; KxDiagWrite(d, TRUE); return STATUS_INSUFFICIENT_RESOURCES; }
        MmUnmapIoSpace(d->Regs, d->MapLen);
        d->Regs = big;
        d->MapLen = need;
    }
    d->Op = d->Regs + d->CapLen;
    d->Rt = d->Regs + d->RtOff;
    d->Db = d->Regs + d->DbOff;
    if (d->MaxScratch > KX_MAX_SCRATCH || d->Ctx != 32u) { d->State = 9; d->InitStep = 4; KxDiagWrite(d, TRUE); return STATUS_NOT_SUPPORTED; }
    KxParseCaps(d);
    if (d->Dma == NULL) {
        WDF_DMA_ENABLER_CONFIG_INIT(&dc, WdfDmaProfileScatterGather, KX_BIG);
        st = WdfDmaEnablerCreate(Device, &dc, WDF_NO_OBJECT_ATTRIBUTES, &d->Dma);
        if (!NT_SUCCESS(st)) { d->State = 9; d->InitStep = 5; d->InitSts = (ULONG)st; KxDiagWrite(d, TRUE); return st; }
    }
    st = KxAllocRings(d);
    if (!NT_SUCCESS(st)) { d->State = 9; d->InitStep = 6; d->InitSts = (ULONG)st; KxDiagWrite(d, TRUE); return st; }
    d->State = 1;
    KxGuardSet(1, trips);
    return STATUS_SUCCESS;
}

NTSTATUS KxReleaseHardware(WDFDEVICE Device, WDFCMRESLIST ResourcesTranslated)
{
    PKX_DEV d = KxDevGet(Device);
    UNREFERENCED_PARAMETER(ResourcesTranslated);
    InterlockedExchange(&d->HwReady, 0);
    if (d->Regs != NULL) { MmUnmapIoSpace(d->Regs, d->MapLen); d->Regs = NULL; d->Op = NULL; d->Rt = NULL; d->Db = NULL; }
    return STATUS_SUCCESS;
}

static BOOLEAN KxWait(PKX_DEV d, ULONG reg, ULONG mask, ULONG want, ULONG ms)
{
    ULONG i;
    for (i = 0; i < ms * 10u; i++) {
        if ((Rd(d->Op, reg) & mask) == want) { return TRUE; }
        KxStall(100);
    }
    return FALSE;
}

static NTSTATUS KxHcStart(PKX_DEV d)
{
    ULONG p, ps;
    d->InitStep = 10;
    Wr(d->Op, OP_USBCMD, Rd(d->Op, OP_USBCMD) & ~(CMD_RS | CMD_INTE));
    if (!KxWait(d, OP_USBSTS, STS_HCH, STS_HCH, 100)) { d->InitStep = 11; return STATUS_DEVICE_NOT_READY; }
    Wr(d->Op, OP_USBCMD, CMD_HCRST);
    KxStall(1000);
    if (!KxWait(d, OP_USBCMD, CMD_HCRST, 0, 1000)) { d->InitStep = 12; return STATUS_DEVICE_NOT_READY; }
    if (!KxWait(d, OP_USBSTS, STS_CNR, 0, 1000)) { d->InitStep = 13; return STATUS_DEVICE_NOT_READY; }
    d->InitStep = 14;
    Wr(d->Op, OP_CONFIG, (Rd(d->Op, OP_CONFIG) & ~0xFFu) | d->MaxSlots);
    RtlZeroMemory(d->Dcbaa->Va, KX_SMALL);
    if (d->ScratchArr != NULL) { ((volatile ULONG64 *)d->Dcbaa->Va)[0] = d->ScratchArr->Pa; }
    Wr64(d->Op, OP_DCBAAP, d->Dcbaa->Pa);
    KxRingReset(&d->Cmd);
    Wr64(d->Op, OP_CRCR, d->Cmd.Buf->Pa | 1u);
    RtlZeroMemory(d->Ev->Va, KX_SMALL);
    d->EvDeq = 0;
    d->EvCcs = 1;
    Wr(d->Rt, RT_IR0 + IR_ERSTSZ, 1);
    Wr64(d->Rt, RT_IR0 + IR_ERDP, d->Ev->Pa);
    Wr64(d->Rt, RT_IR0 + IR_ERSTBA, d->Erst->Pa);
    Wr(d->Rt, RT_IR0 + IR_IMOD, 1000);                  /* 250 us */
    Wr(d->Rt, RT_IR0 + IR_IMAN, 3u);
    RtlZeroMemory(d->SlotDev, sizeof(d->SlotDev));
    d->RingsReady = TRUE;
    InterlockedExchange(&d->HwReady, 1);
    Wr(d->Op, OP_USBCMD, CMD_RS | CMD_INTE | CMD_HSEE);
    if (!KxWait(d, OP_USBSTS, STS_HCH, 0, 100)) { d->InitStep = 15; InterlockedExchange(&d->HwReady, 0); return STATUS_DEVICE_NOT_READY; }
    d->InitStep = 16;
    for (p = 1; p <= d->MaxPorts; p++) {
        ps = Rd(d->Op, OP_PORTSC(p));
        if (d->PortMajor[p] == 3) {
            Wr(d->Op, OP_PORTSC(p), ((ps & PS_KEEP) & ~PS_PP) | (ps & PS_CHANGES));     /* SS port off in v0.1 */
        } else {
            Wr(d->Op, OP_PORTSC(p), (ps & PS_KEEP) | PS_PP | (ps & PS_CHANGES));
        }
    }
    KxStall(20000);
    d->InitStep = 17;
    if (KxCmd(d, 0, 0, 0, TRB_TYPE(TRB_NOOP_CMD), NULL) != CC_SUCCESS) { d->InitStep = 18; }
    else { d->InitStep = 19; }
    return STATUS_SUCCESS;
}

NTSTATUS KxD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    PKX_DEV d = KxDevGet(Device);
    NTSTATUS st;
    UNREFERENCED_PARAMETER(PreviousState);
    st = KxHcStart(d);
    d->InitSts = (ULONG)st;
    KxLog(d, 2, (d->InitStep << 16) | ((ULONG)st & 0xFFFFu));
    if (!NT_SUCCESS(st)) { d->State = 9; KxDiagWrite(d, TRUE); return st; }
    d->State = 2;
    WdfTimerStart(d->Poll, WDF_REL_TIMEOUT_IN_MS(16));
    KxDiagWrite(d, TRUE);
    KxRhNotify(d);
    return STATUS_SUCCESS;
}

NTSTATUS KxD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    PKX_DEV d = KxDevGet(Device);
    UNREFERENCED_PARAMETER(TargetState);
    WdfTimerStop(d->Poll, TRUE);
    InterlockedExchange(&d->HwReady, 0);
    if (d->Op != NULL) {
        Wr(d->Op, OP_USBCMD, Rd(d->Op, OP_USBCMD) & ~(CMD_RS | CMD_INTE));
        (VOID)KxWait(d, OP_USBSTS, STS_HCH, STS_HCH, 100);
    }
    d->RingsReady = FALSE;
    d->State = 3;
    KxGuardSet(0, 0);                                   /* orderly stop (shutdown / disable): not a crash */
    KeSetEvent(&d->CmdDone, IO_NO_INCREMENT, FALSE);
    KxDiagWrite(d, TRUE);
    return STATUS_SUCCESS;
}

/* ======================================================================== device add */

VOID KxIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutputBufferLength, size_t InputBufferLength, ULONG IoControlCode)
{
    if (!UcxIoDeviceControl(WdfIoQueueGetDevice(Queue), Request, OutputBufferLength, InputBufferLength, IoControlCode)) {
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
    }
}

VOID KxDeviceCleanup(WDFOBJECT Object)
{
    PKX_DEV d = KxDevGet((WDFDEVICE)Object);
    if (d->Worker != NULL) {
        InterlockedExchange(&d->WorkerStop, 1);
        KeSetEvent(&d->JobEvent, IO_NO_INCREMENT, FALSE);
        (VOID)KeWaitForSingleObject(d->Worker, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(d->Worker);
        d->Worker = NULL;
    }
}

NTSTATUS KxDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES a;
    WDFDEVICE dev;
    PKX_DEV d;
    NTSTATUS st;
    WDF_INTERRUPT_CONFIG ic;
    WDF_TIMER_CONFIG tc;
    WDF_IO_QUEUE_CONFIG qc;
    UCX_CONTROLLER_CONFIG cc;
    UCX_ROOTHUB_CONFIG rc;
    UCXCONTROLLER ucx;
    UCXROOTHUB rh;
    HANDLE th;
    CHAR vid[] = "KLMT", did[] = "6991", rev[] = "1";

    UNREFERENCED_PARAMETER(Driver);
    st = UcxInitializeDeviceInit(DeviceInit);
    if (!NT_SUCCESS(st)) { return st; }
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = KxPrepareHardware;
    pnp.EvtDeviceReleaseHardware = KxReleaseHardware;
    pnp.EvtDeviceD0Entry = KxD0Entry;
    pnp.EvtDeviceD0Exit = KxD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, KX_DEV);
    a.EvtCleanupCallback = KxDeviceCleanup;
    st = WdfDeviceCreate(&DeviceInit, &a, &dev);
    if (!NT_SUCCESS(st)) { return st; }
    d = KxDevGet(dev);
    d->Device = dev;
    gKxDev = d;
    ExInitializeFastMutex(&d->CmdMutex);
    KeInitializeEvent(&d->CmdDone, NotificationEvent, FALSE);
    KeInitializeEvent(&d->JobEvent, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&d->JobLock);
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = dev;
    st = WdfSpinLockCreate(&a, &d->Lock);
    if (!NT_SUCCESS(st)) { return st; }
    st = WdfSpinLockCreate(&a, &d->PoolLock);
    if (!NT_SUCCESS(st)) { return st; }

    WDF_INTERRUPT_CONFIG_INIT(&ic, KxIsr, KxDpc);
    st = WdfInterruptCreate(dev, &ic, WDF_NO_OBJECT_ATTRIBUTES, &d->Intr);
    if (!NT_SUCCESS(st)) { return st; }

    WDF_TIMER_CONFIG_INIT_PERIODIC(&tc, KxPollTimer, 16);
    WDF_OBJECT_ATTRIBUTES_INIT(&a);
    a.ParentObject = dev;
    st = WdfTimerCreate(&tc, &a, &d->Poll);
    if (!NT_SUCCESS(st)) { return st; }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchParallel);
    qc.EvtIoDeviceControl = KxIoDeviceControl;
    st = WdfIoQueueCreate(dev, &qc, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(st)) { return st; }

    WDF_IO_QUEUE_CONFIG_INIT(&qc, WdfIoQueueDispatchManual);
    st = WdfIoQueueCreate(dev, &qc, WDF_NO_OBJECT_ATTRIBUTES, &d->RhIntQueue);
    if (!NT_SUCCESS(st)) { return st; }

    UCX_CONTROLLER_CONFIG_INIT(&cc, "KlimtXhci");
    cc.EvtControllerQueryUsbCapability = KxQueryUsbCapability;
    cc.EvtControllerGetCurrentFrameNumber = KxGetFrameNumber;
    cc.EvtControllerUsbDeviceAdd = KxUsbDeviceAdd;
    cc.EvtControllerReset = KxControllerReset;
    UCX_CONTROLLER_CONFIG_SET_ACPI_INFO(&cc, vid, did, rev);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, KX_CTRL);
    st = UcxControllerCreate(dev, &cc, &a, &ucx);
    if (!NT_SUCCESS(st)) { return st; }
    KxCtrlGet(ucx)->Dev = d;
    d->Ucx = ucx;

    /* v0.4: UCX routes the seven standard hub requests ONLY to the individual callbacks (NULL -> "Unexpected
       Request", STATUS_CANCELLED); EvtRootHubControlUrb only gets the rest. Same handler for all of them. */
    UCX_ROOTHUB_CONFIG_INIT(&rc, KxRhControlUrb, KxRhControlUrb, KxRhControlUrb, KxRhControlUrb, KxRhControlUrb,
                            KxRhControlUrb, KxRhControlUrb, KxRhInterruptTx, KxRhGetInfo, KxRhGet20PortInfo, KxRhGet30PortInfo);
    rc.EvtRootHubControlUrb = KxRhControlUrb;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a, KX_RH);
    st = UcxRootHubCreate(ucx, &rc, &a, &rh);
    if (!NT_SUCCESS(st)) { return st; }
    KxRhGet(rh)->Dev = d;
    d->RootHub = rh;

    st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, KxWorker, d);
    if (!NT_SUCCESS(st)) { return st; }
    st = ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&d->Worker, NULL);
    ZwClose(th);
    if (!NT_SUCCESS(st)) { d->Worker = NULL; return st; }
    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG c;
    WDF_DRIVER_CONFIG_INIT(&c, KxDeviceAdd);
    c.DriverPoolTag = KX_TAG;
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &c, WDF_NO_HANDLE);
}
