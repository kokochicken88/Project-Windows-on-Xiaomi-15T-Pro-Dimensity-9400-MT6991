// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026-2027 Ko_KO_CHICKEN
/*
 * KlimtModemNet_v0_9.c - the Windows network adapter (NDIS 6.30 miniport) in front of the modem service.
 *
 * 分工：數據機服務是另外一條執行緒（KlimtModem_v0_9.c），跟網路卡的生死無關；網路卡被停用、重新啟用、診斷重設，服務都照常。
 *   送：MiniportSendNetBufferLists 只把框抄進佇列就還給 Windows；主執行緒拿出來分類、送進數據機。
 *   收：主執行緒把封包抄進預先配好的 NBL 交給 Windows，用完由 MiniportReturnNetBufferLists 還回來。
 * 所有 NDIS 通知都從主執行緒發，用兩個 rundown 保護：mRun＝可以交封包（Restart～Pause）、mAlive＝網路卡還在（第一次 Restart～Halt）。
 */
#include "KlimtModemOs_v0_9.h"
#include <ndis.h>
#include "KlimtModemNet_v0_9.h"

#define KN_TAG       'nMlK'
#define KN_FRAME     (ETH_HDR + 2034U)               // 一格接收緩衝
#define KN_RX_N      1024U
#define KN_TXQ_N     512U
#define KN_TX_FRAME  (ETH_HDR + ETH_MTU)
#define KN_SPEED     50000000ULL                     // 報給 Windows 的速度，只影響介面排序

typedef struct _KN_RX {
  struct _KN_RX    *Next;
  NET_BUFFER_LIST  *Nbl;
  MDL              *Mdl;
  UINT8            *Buf;
} KN_RX;

typedef struct {
  UINT16  Len;
  UINT8   B[KN_TX_FRAME];
} KN_TX;

static struct {
  NDIS_HANDLE       Drv;                             // NdisMRegisterMiniportDriver 給的
  NDIS_HANDLE       Ad;                              // 目前的網路卡
  LONG              InUse;                           // 只接受一張
  EX_RUNDOWN_REF    Run;
  EX_RUNDOWN_REF    Alive;
  BOOLEAN           AliveOpen;
  NDIS_HANDLE       Pool;
  KN_RX             *Rx;
  UINT8             *RxMem;
  KSPIN_LOCK        RxLock;
  KN_RX             *Free;
  KSPIN_LOCK        TxLock;
  KN_TX             *Tx;
  ULONG             TxRd;
  ULONG             TxWr;
  volatile LONG     Open;                            // 送出的框收不收（連線好了）
  ULONG             Filter;
  // 只有主執行緒用
  ETH_NET           Eth;
  NET_BUFFER_LIST   *Head;
  NET_BUFFER_LIST   *Tail;
  ULONG             Batch;
  BOOLEAN           WantUp;
  BOOLEAN           ShownUp;
  volatile LONG     Dirty;                           // 網路卡剛啟動：不管有沒有變都要再通知一次
  UINT32            DownAt;
  UINT32            RaAt;
  UINT8             Reply[ETH_REPLY];
  ULONG             Seen[5];
  // 統計
  ULONG64           InPk;
  ULONG64           InBy;
  ULONG64           OutPk;
  ULONG64           OutBy;
  ULONG64           InDrop;
  ULONG64           OutDrop;
  PDEVICE_OBJECT    Ctl;
  NDIS_HANDLE       CtlH;
} n;

static MINIPORT_INITIALIZE                KnInit;
static MINIPORT_HALT                      KnHalt;
static MINIPORT_UNLOAD                    KnUnload;
static MINIPORT_PAUSE                     KnPause;
static MINIPORT_RESTART                   KnRestart;
static MINIPORT_OID_REQUEST               KnOid;
static MINIPORT_CANCEL_OID_REQUEST        KnCancelOid;
static MINIPORT_SEND_NET_BUFFER_LISTS     KnSend;
static MINIPORT_RETURN_NET_BUFFER_LISTS   KnReturn;
static MINIPORT_CANCEL_SEND               KnCancelSend;
static MINIPORT_DEVICE_PNP_EVENT_NOTIFY   KnPnp;
static MINIPORT_SHUTDOWN                  KnShutdown;
static DRIVER_DISPATCH                    KnCtl;

static const NDIS_OID  mOids[] = {
  OID_GEN_SUPPORTED_LIST, OID_GEN_HARDWARE_STATUS, OID_GEN_TRANSMIT_BUFFER_SPACE, OID_GEN_RECEIVE_BUFFER_SPACE,
  OID_GEN_TRANSMIT_BLOCK_SIZE, OID_GEN_RECEIVE_BLOCK_SIZE, OID_GEN_VENDOR_ID, OID_GEN_VENDOR_DESCRIPTION,
  OID_GEN_VENDOR_DRIVER_VERSION, OID_GEN_CURRENT_PACKET_FILTER, OID_GEN_CURRENT_LOOKAHEAD, OID_GEN_MAXIMUM_TOTAL_SIZE,
  OID_GEN_XMIT_OK, OID_GEN_RCV_OK, OID_GEN_STATISTICS, OID_GEN_INTERRUPT_MODERATION,
  OID_802_3_PERMANENT_ADDRESS, OID_802_3_CURRENT_ADDRESS, OID_802_3_MULTICAST_LIST, OID_802_3_MAXIMUM_LIST_SIZE,
  OID_PNP_SET_POWER
};

// ---------------------------------------------------------------- 主執行緒這一側

VOID
KpNetLink (BOOLEAN Up, UINT32 Ip)
{
  KIRQL  q;

  n.WantUp = Up;
  EthSetIp (&n.Eth, Up ? Ip : 0);
  if (!Up) {
    InterlockedExchange (&n.Open, 0);
    KeAcquireSpinLock (&n.TxLock, &q);
    n.TxRd = n.TxWr;
    KeReleaseSpinLock (&n.TxLock, q);
  }
}

VOID
KpNetV6 (const UINT8 *Ra, UINT32 Len, const UINT8 *Prefix)
{
  n.Eth.RaLen = 0;
  if ((Ra != NULL) && (Len <= sizeof (n.Eth.Ra))) {
    CopyMem (n.Eth.Ra, Ra, Len);
    CopyMem (n.Eth.Pre, Prefix, 8);
    n.Eth.RaLen = Len;
  }
}

/* 一個做好的框（H＝乙太網路標頭，D＝後面的內容）掛到要交出去的串列。 */
static VOID
KnGive (const UINT8 *H, ULONG Hn, const UINT8 *D, ULONG Dn)
{
  KN_RX       *r;
  NET_BUFFER  *nb;
  KIRQL       q;

  if ((n.Filter == 0) || (Hn + Dn > KN_FRAME) || !ExAcquireRundownProtection (&n.Run)) {
    n.InDrop++;
    return;
  }

  KeAcquireSpinLock (&n.RxLock, &q);
  r = n.Free;
  if (r != NULL) {
    n.Free = r->Next;
  }

  KeReleaseSpinLock (&n.RxLock, q);
  if (r == NULL) {
    ExReleaseRundownProtection (&n.Run);
    n.InDrop++;
    return;
  }

  CopyMem (r->Buf, H, Hn);
  if (Dn != 0) {
    CopyMem (r->Buf + Hn, D, Dn);
  }

  nb = NET_BUFFER_LIST_FIRST_NB (r->Nbl);
  NdisAdjustMdlLength (r->Mdl, Hn + Dn);
  NET_BUFFER_FIRST_MDL (nb)          = r->Mdl;
  NET_BUFFER_CURRENT_MDL (nb)        = r->Mdl;
  NET_BUFFER_DATA_OFFSET (nb)        = 0;
  NET_BUFFER_CURRENT_MDL_OFFSET (nb) = 0;
  NET_BUFFER_DATA_LENGTH (nb)        = Hn + Dn;
  NET_BUFFER_LIST_NEXT_NBL (r->Nbl)  = NULL;
  NET_BUFFER_LIST_STATUS (r->Nbl)    = NDIS_STATUS_SUCCESS;
  r->Nbl->SourceHandle               = n.Ad;
  if (n.Tail == NULL) {
    n.Head = r->Nbl;
  } else {
    NET_BUFFER_LIST_NEXT_NBL (n.Tail) = r->Nbl;
  }

  n.Tail = r->Nbl;
  n.Batch++;
  n.InPk++;
  n.InBy += Hn + Dn;
}

VOID
KpNetRx (const UINT8 *P, UINT32 Len)
{
  UINT8  h[ETH_HDR];

  if (!n.ShownUp) {
    return;
  }

  EthHead (h, P);
  if (((P[0] >> 4) == 6) && (P[24] == 0xFF)) {
    h[0] = 0x33;
    h[1] = 0x33;
    CopyMem (h + 2, P + 36, 4);
  }

  KnGive (h, ETH_HDR, P, Len);
  if (n.Batch >= 64) {
    KpNetFlush ();
  }
}

/* 每一個 NBL 都握著一份 mRun，所以在這裡 Pause 不會做完，n.Ad 一定還有效。 */
VOID
KpNetFlush (VOID)
{
  NET_BUFFER_LIST  *l = n.Head;
  ULONG            c = n.Batch;

  if (l == NULL) {
    return;
  }

  n.Head  = NULL;
  n.Tail  = NULL;
  n.Batch = 0;
  KmStep (KMT_RX);
  NdisMIndicateReceiveNetBufferLists (n.Ad, l, NDIS_DEFAULT_PORT_NUMBER, c, 0);
  KmStep (KMT_RX_OK);
}

BOOLEAN
KpNetWaiting (VOID)
{
  return (BOOLEAN)(*(volatile ULONG *)&n.TxRd != *(volatile ULONG *)&n.TxWr);
}

/* 拿下一個要送給數據機的 IP 封包；ARP、DHCP 這些就地回答。 */
UINT32
KpNetTx (UINT8 *P, UINT32 Max)
{
  KN_TX   *t;
  UINT32  Len;
  UINT32  Rn;
  KIRQL   q;

  while (KpNetWaiting ()) {
    KeMemoryBarrier ();
    t   = &n.Tx[n.TxRd % KN_TXQ_N];                  // 只有這裡往前走，寫的人不會動到這一格
    Len = EthFromOs (&n.Eth, t->B, t->Len, n.Reply, &Rn);
    if ((Len != 0) && (Len <= Max)) {
      CopyMem (P, t->B + ETH_HDR, Len);
    } else {
      Len = 0;
    }

    KeAcquireSpinLock (&n.TxLock, &q);
    n.TxRd++;
    KeReleaseSpinLock (&n.TxLock, q);
    if (Rn != 0) {
      KnGive (n.Reply, Rn, NULL, 0);
      KpNetFlush ();
    }

    if (Len != 0) {
      return Len;
    }
  }

  return 0;
}

static VOID
KnShow (BOOLEAN Up)
{
  NDIS_STATUS_INDICATION  s;
  NDIS_LINK_STATE         l;

  NdisZeroMemory (&l, sizeof (l));
  l.Header.Type       = NDIS_OBJECT_TYPE_DEFAULT;
  l.Header.Revision   = NDIS_LINK_STATE_REVISION_1;
  l.Header.Size       = NDIS_SIZEOF_LINK_STATE_REVISION_1;
  l.MediaConnectState = Up ? MediaConnectStateConnected : MediaConnectStateDisconnected;
  l.MediaDuplexState  = Up ? MediaDuplexStateFull : MediaDuplexStateUnknown;
  l.XmitLinkSpeed     = Up ? KN_SPEED : NDIS_LINK_SPEED_UNKNOWN;
  l.RcvLinkSpeed      = l.XmitLinkSpeed;
  l.PauseFunctions    = NdisPauseFunctionsUnsupported;
  NdisZeroMemory (&s, sizeof (s));
  s.Header.Type      = NDIS_OBJECT_TYPE_STATUS_INDICATION;
  s.Header.Revision  = NDIS_STATUS_INDICATION_REVISION_1;
  s.Header.Size      = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
  s.SourceHandle     = n.Ad;
  s.StatusCode       = NDIS_STATUS_LINK_STATE;
  s.StatusBuffer     = &l;
  s.StatusBufferSize = sizeof (l);
  NdisMIndicateStatusEx (n.Ad, &s);
}

/* 每一圈叫一次：把連線的變化告訴 Windows。 */
VOID
KpNetPump (UINT32 Tms)
{
  BOOLEAN  Up = n.WantUp;
  UINT32   i;
  UINT32   v[5];

  KpNetFlush ();
  if (((n.Eth.Ip == 0) ? FALSE : Up) && n.ShownUp && (n.Seen[4] != n.Eth.Ip)) {
    Up = FALSE;                                      // 換了位址：先斷、再接，Windows 才會重新問 DHCP
  }

  if (Up && !n.ShownUp && (n.DownAt != 0) && (Tms < n.DownAt + 500)) {
    Up = FALSE;
  }

  if ((Up != n.ShownUp) || (n.Dirty != 0)) {
    InterlockedExchange (&n.Dirty, 0);
    if (ExAcquireRundownProtection (&n.Alive)) {
      KmStep (Up ? KMT_LINK1 : KMT_LINK0);
      KnShow (Up);
      KmStep (Up ? KMT_LINK1_OK : KMT_LINK0_OK);
      ExReleaseRundownProtection (&n.Alive);
      if (Up != n.ShownUp) {
        Log (Up ? 0x0000FF00 : 0x00FFFF00, "  t+%4u NIC the Windows network adapter is %a", Tms, Up ? "CONNECTED" : "disconnected");
      }
    }

    if (Up) {
      n.Seen[4] = n.Eth.Ip;
      n.RaAt    = Tms;
    } else if (n.ShownUp) {
      n.DownAt = MAX (Tms, 1);
    }

    n.ShownUp = Up;
    InterlockedExchange (&n.Open, Up ? 1 : 0);
  }

  if (n.ShownUp && (n.Eth.RaLen != 0) && (Tms >= n.RaAt + 300000)) {
    n.RaAt = Tms;                                    // 網路通告有期限：連線還在就再給一次
    i = EthRa (&n.Eth, n.Reply);
    KnGive (n.Reply, i, NULL, 0);
    KpNetFlush ();
  }

  v[0] = n.Eth.Offer;
  v[1] = n.Eth.Ack;
  v[2] = n.Eth.Nak;
  v[3] = 0;
  for (i = 0; i < 3; i++) {
    if (v[i] != n.Seen[i]) {
      n.Seen[i] = v[i];
      if (v[i] <= 10) {
        Log (0x0000FF00, "  t+%4u NIC DHCP: %a", Tms, (i == 0) ? "Windows asked for an address, offered the operator's" : (i == 1) ? "Windows took the address" : "Windows wanted an old address, told to ask again");
      }
    }
  }
}

VOID
KpNetStats (VOID)
{
  Log (0x0000FFFF, "  NIC in %u (%u KB), out %u (%u KB), not taken in/out %u/%u; arp %u dhcp %u/%u/%u nd %u, kept in the phone %u", (UINT32)n.InPk, (UINT32)(n.InBy >> 10), (UINT32)n.OutPk, (UINT32)(n.OutBy >> 10),
       (UINT32)n.InDrop, (UINT32)n.OutDrop, n.Eth.Arp, n.Eth.Offer, n.Eth.Ack, n.Eth.Nak, n.Eth.Nd, n.Eth.Drop);
}

// ---------------------------------------------------------------- NDIS 這一側

static VOID
KnFreeRx (VOID)
{
  ULONG  i;

  if (n.Rx != NULL) {
    for (i = 0; i < KN_RX_N; i++) {
      if (n.Rx[i].Nbl != NULL) {
        NdisFreeNetBufferList (n.Rx[i].Nbl);
      }

      if (n.Rx[i].Mdl != NULL) {
        NdisFreeMdl (n.Rx[i].Mdl);
      }
    }
  }

  if (n.Pool != NULL) {
    NdisFreeNetBufferListPool (n.Pool);
    n.Pool = NULL;
  }

  MdFree (n.Rx);
  MdFree (n.RxMem);
  n.Rx    = NULL;
  n.RxMem = NULL;
  n.Free  = NULL;
}

static BOOLEAN
KnMakeRx (NDIS_HANDLE Ad)
{
  NET_BUFFER_LIST_POOL_PARAMETERS  p;
  ULONG                            i;
  KN_RX                            *r;

  NdisZeroMemory (&p, sizeof (p));
  p.Header.Type        = NDIS_OBJECT_TYPE_DEFAULT;
  p.Header.Revision    = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
  p.Header.Size        = NDIS_SIZEOF_NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
  p.ProtocolId         = NDIS_PROTOCOL_ID_DEFAULT;
  p.fAllocateNetBuffer = TRUE;
  p.PoolTag            = KN_TAG;
  n.Pool  = NdisAllocateNetBufferListPool (Ad, &p);
  n.Rx    = (KN_RX *)MdZalloc (sizeof (KN_RX) * KN_RX_N);
  n.RxMem = (UINT8 *)MdZalloc ((UINTN)KN_RX_N * KN_FRAME);
  if ((n.Pool == NULL) || (n.Rx == NULL) || (n.RxMem == NULL)) {
    return FALSE;
  }

  for (i = 0; i < KN_RX_N; i++) {
    r      = &n.Rx[i];
    r->Buf = n.RxMem + (UINTN)i * KN_FRAME;
    r->Mdl = NdisAllocateMdl (Ad, r->Buf, KN_FRAME);
    if (r->Mdl == NULL) {
      return FALSE;
    }

    r->Nbl = NdisAllocateNetBufferAndNetBufferList (n.Pool, 0, 0, r->Mdl, 0, KN_FRAME);
    if (r->Nbl == NULL) {
      return FALSE;
    }

    r->Nbl->MiniportReserved[0] = r;
    r->Next = n.Free;
    n.Free  = r;
  }

  return TRUE;
}

static NDIS_STATUS
KnInit (NDIS_HANDLE Ad, NDIS_HANDLE Ctx, PNDIS_MINIPORT_INIT_PARAMETERS Par)
{
  NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES  r;
  NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES       a;
  NDIS_PM_CAPABILITIES                           pm;
  NDIS_STATUS                                    s;

  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (Par);
  if (InterlockedCompareExchange (&n.InUse, 1, 0) != 0) {
    return NDIS_STATUS_RESOURCES;
  }

  KmServiceStart ();                                 // 網路卡不管成不成，數據機都要有人服務
  NdisZeroMemory (&r, sizeof (r));
  r.Header.Type             = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
  r.Header.Revision         = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_2;
  r.Header.Size             = NDIS_SIZEOF_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_2;
  r.MiniportAdapterContext  = (NDIS_HANDLE)&n;
  r.AttributeFlags          = NDIS_MINIPORT_ATTRIBUTES_NDIS_WDM | NDIS_MINIPORT_ATTRIBUTES_NO_HALT_ON_SUSPEND;
  r.InterfaceType           = NdisInterfaceInternal;
  s = NdisMSetMiniportAttributes (Ad, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&r);
  if (s != NDIS_STATUS_SUCCESS) {
    Log (0x00FF4040, "NIC registration attributes refused (%x)", s);
    goto fail;
  }

  NdisZeroMemory (&pm, sizeof (pm));
  pm.Header.Type          = NDIS_OBJECT_TYPE_DEFAULT;
  pm.Header.Revision      = NDIS_PM_CAPABILITIES_REVISION_1;
  pm.Header.Size          = NDIS_SIZEOF_NDIS_PM_CAPABILITIES_REVISION_1;
  pm.MinMagicPacketWakeUp = NdisDeviceStateUnspecified;
  pm.MinPatternWakeUp     = NdisDeviceStateUnspecified;
  pm.MinLinkChangeWakeUp  = NdisDeviceStateUnspecified;
  NdisZeroMemory (&a, sizeof (a));
  a.Header.Type             = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;
  a.Header.Revision         = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_2;
  a.Header.Size             = NDIS_SIZEOF_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_2;
  a.MediaType               = NdisMedium802_3;
  a.PhysicalMediumType      = NdisPhysicalMediumUnspecified;
  a.MtuSize                 = ETH_MTU;
  a.MaxXmitLinkSpeed        = KN_SPEED;
  a.MaxRcvLinkSpeed         = KN_SPEED;
  a.XmitLinkSpeed           = NDIS_LINK_SPEED_UNKNOWN;
  a.RcvLinkSpeed            = NDIS_LINK_SPEED_UNKNOWN;
  a.MediaConnectState       = MediaConnectStateDisconnected;
  a.MediaDuplexState        = MediaDuplexStateUnknown;
  a.LookaheadSize           = ETH_MTU;
  a.MacOptions              = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK;
  a.SupportedPacketFilters  = NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST | NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST | NDIS_PACKET_TYPE_PROMISCUOUS;
  a.MaxMulticastListSize    = 32;
  a.MacAddressLength        = 6;
  CopyMem (a.PermanentMacAddress, gEthHost, 6);
  CopyMem (a.CurrentMacAddress, gEthHost, 6);
  a.PowerManagementCapabilitiesEx = &pm;
  a.AccessType              = NET_IF_ACCESS_BROADCAST;
  a.DirectionType           = NET_IF_DIRECTION_SENDRECEIVE;
  a.ConnectionType          = NET_IF_CONNECTION_DEDICATED;
  a.IfType                  = IF_TYPE_ETHERNET_CSMACD;
  a.IfConnectorPresent      = FALSE;
  a.SupportedStatistics     = NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_RCV | NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_XMIT |
                              NDIS_STATISTICS_FLAGS_VALID_DIRECTED_BYTES_RCV | NDIS_STATISTICS_FLAGS_VALID_DIRECTED_BYTES_XMIT |
                              NDIS_STATISTICS_FLAGS_VALID_BYTES_RCV | NDIS_STATISTICS_FLAGS_VALID_BYTES_XMIT |
                              NDIS_STATISTICS_FLAGS_VALID_RCV_DISCARDS | NDIS_STATISTICS_FLAGS_VALID_RCV_ERROR |
                              NDIS_STATISTICS_FLAGS_VALID_XMIT_DISCARDS | NDIS_STATISTICS_FLAGS_VALID_XMIT_ERROR;
  a.SupportedPauseFunctions = NdisPauseFunctionsUnsupported;
  a.SupportedOidList        = (PNDIS_OID)(ULONG_PTR)mOids;
  a.SupportedOidListLength  = sizeof (mOids);
  s = NdisMSetMiniportAttributes (Ad, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&a);
  if (s != NDIS_STATUS_SUCCESS) {
    Log (0x00FF4040, "NIC general attributes refused (%x)", s);
    goto fail;
  }

  if (!KnMakeRx (Ad)) {
    Log (0x00FF4040, "NIC no memory");
    s = NDIS_STATUS_RESOURCES;
    goto fail;
  }

  n.Filter = 0;
  n.Ad     = Ad;
  Log (0x0000FF00, "NIC the Windows network adapter is ready (MTU %u)", ETH_MTU);
  return NDIS_STATUS_SUCCESS;

fail:
  KnFreeRx ();
  InterlockedExchange (&n.InUse, 0);
  return s;
}

/* 網路卡停用或移除：數據機服務不停。 */
static VOID
KnHalt (NDIS_HANDLE Ctx, NDIS_HALT_ACTION Act)
{
  UNREFERENCED_PARAMETER (Ctx);
  if (n.AliveOpen) {
    ExWaitForRundownProtectionRelease (&n.Alive);
    ExRundownCompleted (&n.Alive);
    n.AliveOpen = FALSE;
  }

  n.Ad = NULL;
  KnFreeRx ();
  Log (0x00FFFF00, "NIC the Windows network adapter was stopped (%u)", (UINT32)Act);
  InterlockedExchange (&n.InUse, 0);
}

static NDIS_STATUS
KnPause (NDIS_HANDLE Ctx, PNDIS_MINIPORT_PAUSE_PARAMETERS Par)
{
  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (Par);
  ExWaitForRundownProtectionRelease (&n.Run);        // 等 Windows 把封包都還回來
  ExRundownCompleted (&n.Run);
  return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS
KnRestart (NDIS_HANDLE Ctx, PNDIS_MINIPORT_RESTART_PARAMETERS Par)
{
  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (Par);
  if (!n.AliveOpen) {
    n.AliveOpen = TRUE;
    ExReInitializeRundownProtection (&n.Alive);      // 從這裡起主執行緒可以對它發通知
  }

  ExReInitializeRundownProtection (&n.Run);
  InterlockedExchange (&n.Dirty, 1);                 // 主執行緒下一圈把目前的連線狀態再說一次
  return NDIS_STATUS_SUCCESS;
}

static BOOLEAN
KnCopy (NET_BUFFER *nb, UINT8 *D, ULONG Len)
{
  MDL    *m = NET_BUFFER_CURRENT_MDL (nb);
  ULONG  o = NET_BUFFER_CURRENT_MDL_OFFSET (nb);
  ULONG  c;
  UINT8  *v;

  while ((Len != 0) && (m != NULL)) {
    c = MmGetMdlByteCount (m);
    if (c > o) {
      v = (UINT8 *)MmGetSystemAddressForMdlSafe (m, NormalPagePriority | MdlMappingNoExecute);
      if (v == NULL) {
        return FALSE;
      }

      c -= o;
      c  = MIN (c, Len);
      CopyMem (D, v + o, c);
      D   += c;
      Len -= c;
      o    = 0;
    } else {
      o -= c;
    }

    m = m->Next;
  }

  return (BOOLEAN)(Len == 0);
}

static VOID
KnSend (NDIS_HANDLE Ctx, PNET_BUFFER_LIST List, NDIS_PORT_NUMBER Port, ULONG Flags)
{
  NET_BUFFER_LIST  *l;
  NET_BUFFER       *nb;
  KN_TX            *t;
  ULONG            Len;
  ULONG            Any = 0;
  KIRQL            q;
  NDIS_STATUS      s;

  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (Port);
  KeAcquireSpinLock (&n.TxLock, &q);
  for (l = List; l != NULL; l = NET_BUFFER_LIST_NEXT_NBL (l)) {
    s = NDIS_STATUS_SUCCESS;
    for (nb = NET_BUFFER_LIST_FIRST_NB (l); nb != NULL; nb = NET_BUFFER_NEXT_NB (nb)) {
      Len = NET_BUFFER_DATA_LENGTH (nb);
      if (n.Open == 0) {
        s = NDIS_STATUS_MEDIA_DISCONNECTED;
      } else if ((Len < ETH_HDR) || (Len > KN_TX_FRAME)) {
        s = NDIS_STATUS_INVALID_LENGTH;
      } else if (n.TxWr - n.TxRd >= KN_TXQ_N) {
        s = NDIS_STATUS_RESOURCES;
      } else {
        t = &n.Tx[n.TxWr % KN_TXQ_N];
        if (KnCopy (nb, t->B, Len)) {
          t->Len = (UINT16)Len;
          KeMemoryBarrier ();
          n.TxWr++;
          n.OutPk++;
          n.OutBy += Len;
          Any++;
          continue;
        }

        s = NDIS_STATUS_RESOURCES;
      }

      n.OutDrop++;
    }

    NET_BUFFER_LIST_STATUS (l) = s;
  }

  KeReleaseSpinLock (&n.TxLock, q);
  if (Any != 0) {
    KeSetEvent (&gKmWake, IO_NO_INCREMENT, FALSE);
  }

  NdisMSendNetBufferListsComplete (n.Ad, List, ((Flags & NDIS_SEND_FLAGS_DISPATCH_LEVEL) != 0) ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

static VOID
KnReturn (NDIS_HANDLE Ctx, PNET_BUFFER_LIST List, ULONG Flags)
{
  NET_BUFFER_LIST  *x;
  KN_RX            *r;
  KIRQL            q;

  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (Flags);
  for ( ; List != NULL; List = x) {
    x = NET_BUFFER_LIST_NEXT_NBL (List);
    NET_BUFFER_LIST_NEXT_NBL (List) = NULL;
    r = (KN_RX *)List->MiniportReserved[0];
    KeAcquireSpinLock (&n.RxLock, &q);
    r->Next = n.Free;
    n.Free  = r;
    KeReleaseSpinLock (&n.RxLock, q);
    ExReleaseRundownProtection (&n.Run);
  }
}

static NDIS_STATUS
KnQuery (PNDIS_OID_REQUEST q)
{
  static const char      Vendor[] = "klimt WoA";
  NDIS_STATISTICS_INFO   st;
  ULONG                  u = 0;
  ULONG64                w = 0;
  const VOID             *p = &u;
  ULONG                  len = sizeof (u);
  VOID                   *buf = q->DATA.QUERY_INFORMATION.InformationBuffer;
  ULONG                  max = q->DATA.QUERY_INFORMATION.InformationBufferLength;

  switch (q->DATA.QUERY_INFORMATION.Oid) {
    case OID_GEN_SUPPORTED_LIST:
      p   = mOids;
      len = sizeof (mOids);
      break;
    case OID_GEN_HARDWARE_STATUS:
      u = (ULONG)NdisHardwareStatusReady;
      break;
    case OID_GEN_TRANSMIT_BUFFER_SPACE:
      u = KN_TXQ_N * KN_TX_FRAME;
      break;
    case OID_GEN_RECEIVE_BUFFER_SPACE:
      u = KN_RX_N * KN_FRAME;
      break;
    case OID_GEN_TRANSMIT_BLOCK_SIZE:
    case OID_GEN_RECEIVE_BLOCK_SIZE:
    case OID_GEN_MAXIMUM_TOTAL_SIZE:
      u = KN_TX_FRAME;
      break;
    case OID_GEN_CURRENT_LOOKAHEAD:
      u = ETH_MTU;
      break;
    case OID_GEN_VENDOR_ID:
      u = 0x00FFFFFF;
      break;
    case OID_GEN_VENDOR_DESCRIPTION:
      p   = Vendor;
      len = sizeof (Vendor);
      break;
    case OID_GEN_VENDOR_DRIVER_VERSION:
      u = 0x00000005;
      break;
    case OID_GEN_CURRENT_PACKET_FILTER:
      u = n.Filter;
      break;
    case OID_802_3_PERMANENT_ADDRESS:
    case OID_802_3_CURRENT_ADDRESS:
      p   = gEthHost;
      len = 6;
      break;
    case OID_802_3_MAXIMUM_LIST_SIZE:
      u = 32;
      break;
    case OID_802_3_MULTICAST_LIST:
      len = 0;
      break;
    case OID_GEN_XMIT_OK:
    case OID_GEN_RCV_OK:
      w   = (q->DATA.QUERY_INFORMATION.Oid == OID_GEN_XMIT_OK) ? n.OutPk : n.InPk;
      u   = (ULONG)w;
      if (max >= sizeof (w)) {
        p   = &w;
        len = sizeof (w);
      }

      break;
    case OID_GEN_STATISTICS:
      NdisZeroMemory (&st, sizeof (st));
      st.Header.Type          = NDIS_OBJECT_TYPE_DEFAULT;
      st.Header.Revision      = NDIS_STATISTICS_INFO_REVISION_1;
      st.Header.Size          = NDIS_SIZEOF_STATISTICS_INFO_REVISION_1;
      st.SupportedStatistics  = NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_RCV | NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_XMIT |
                                NDIS_STATISTICS_FLAGS_VALID_DIRECTED_BYTES_RCV | NDIS_STATISTICS_FLAGS_VALID_DIRECTED_BYTES_XMIT |
                                NDIS_STATISTICS_FLAGS_VALID_BYTES_RCV | NDIS_STATISTICS_FLAGS_VALID_BYTES_XMIT |
                                NDIS_STATISTICS_FLAGS_VALID_RCV_DISCARDS | NDIS_STATISTICS_FLAGS_VALID_RCV_ERROR |
                                NDIS_STATISTICS_FLAGS_VALID_XMIT_DISCARDS | NDIS_STATISTICS_FLAGS_VALID_XMIT_ERROR;
      st.ifInDiscards         = n.InDrop;
      st.ifHCInOctets         = n.InBy;
      st.ifHCInUcastPkts      = n.InPk;
      st.ifHCInUcastOctets    = n.InBy;
      st.ifHCOutOctets        = n.OutBy;
      st.ifHCOutUcastPkts     = n.OutPk;
      st.ifHCOutUcastOctets   = n.OutBy;
      st.ifOutDiscards        = n.OutDrop;
      p   = &st;
      len = NDIS_SIZEOF_STATISTICS_INFO_REVISION_1;
      break;
    case OID_GEN_INTERRUPT_MODERATION: {
      NDIS_INTERRUPT_MODERATION_PARAMETERS  *m = (NDIS_INTERRUPT_MODERATION_PARAMETERS *)buf;

      len = NDIS_SIZEOF_INTERRUPT_MODERATION_PARAMETERS_REVISION_1;
      if (max < len) {
        q->DATA.QUERY_INFORMATION.BytesNeeded = len;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
      }

      NdisZeroMemory (m, len);
      m->Header.Type         = NDIS_OBJECT_TYPE_DEFAULT;
      m->Header.Revision     = NDIS_INTERRUPT_MODERATION_PARAMETERS_REVISION_1;
      m->Header.Size         = NDIS_SIZEOF_INTERRUPT_MODERATION_PARAMETERS_REVISION_1;
      m->InterruptModeration = NdisInterruptModerationNotSupported;
      q->DATA.QUERY_INFORMATION.BytesWritten = len;
      return NDIS_STATUS_SUCCESS;
    }

    default:
      return NDIS_STATUS_NOT_SUPPORTED;
  }

  if (max < len) {
    q->DATA.QUERY_INFORMATION.BytesNeeded  = len;
    q->DATA.QUERY_INFORMATION.BytesWritten = 0;
    return NDIS_STATUS_BUFFER_TOO_SHORT;
  }

  if (len != 0) {
    CopyMem (buf, p, len);
  }

  q->DATA.QUERY_INFORMATION.BytesWritten = len;
  return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS
KnSet (PNDIS_OID_REQUEST q)
{
  const VOID  *buf = q->DATA.SET_INFORMATION.InformationBuffer;
  ULONG       len = q->DATA.SET_INFORMATION.InformationBufferLength;

  switch (q->DATA.SET_INFORMATION.Oid) {
    case OID_GEN_CURRENT_PACKET_FILTER:
      if (len < sizeof (ULONG)) {
        q->DATA.SET_INFORMATION.BytesNeeded = sizeof (ULONG);
        return NDIS_STATUS_INVALID_LENGTH;
      }

      n.Filter = *(const ULONG UNALIGNED *)buf;
      break;
    case OID_802_3_MULTICAST_LIST:
      if ((len % 6) != 0) {
        return NDIS_STATUS_INVALID_LENGTH;
      }

      if (len > 32 * 6) {
        return NDIS_STATUS_MULTICAST_FULL;
      }

      break;                                         // 多點傳送的都交上去，不用真的過濾
    case OID_GEN_CURRENT_LOOKAHEAD:
    case OID_GEN_INTERRUPT_MODERATION:
    case OID_PNP_SET_POWER:                          // 數據機要一直有人服務：睡眠時服務照常
      break;
    default:
      return NDIS_STATUS_NOT_SUPPORTED;
  }

  q->DATA.SET_INFORMATION.BytesRead = len;
  return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS
KnOid (NDIS_HANDLE Ctx, PNDIS_OID_REQUEST Req)
{
  UNREFERENCED_PARAMETER (Ctx);
  switch (Req->RequestType) {
    case NdisRequestQueryInformation:
    case NdisRequestQueryStatistics:
      return KnQuery (Req);
    case NdisRequestSetInformation:
      return KnSet (Req);
    default:
      return NDIS_STATUS_NOT_SUPPORTED;
  }
}

static VOID
KnCancelOid (NDIS_HANDLE Ctx, PVOID Id)
{
  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (Id);
}

static VOID
KnCancelSend (NDIS_HANDLE Ctx, PVOID Id)
{
  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (Id);
}

static VOID
KnPnp (NDIS_HANDLE Ctx, PNET_DEVICE_PNP_EVENT Ev)
{
  UNREFERENCED_PARAMETER (Ctx);
  UNREFERENCED_PARAMETER (Ev);
}

/* 關機：射頻要先關好。關機通知（KnCtl）通常已經先做完了，這裡再確認一次。 */
static VOID
KnShutdown (NDIS_HANDLE Ctx, NDIS_SHUTDOWN_ACTION Act)
{
  UNREFERENCED_PARAMETER (Ctx);
  if ((Act == NdisShutdownPowerOff) && (KeGetCurrentIrql () == PASSIVE_LEVEL)) {
    Log (0x0000FFFF, "Windows is shutting down (network adapter)");
    KmStopAll ();
  }
}

static NTSTATUS
KnCtl (PDEVICE_OBJECT Dev, PIRP Irp)
{
  PIO_STACK_LOCATION  sp = IoGetCurrentIrpStackLocation (Irp);

  UNREFERENCED_PARAMETER (Dev);
  if (sp->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
    return KcIoctl (Irp);
  }

  if (sp->MajorFunction == IRP_MJ_SHUTDOWN) {
    Log (0x0000FFFF, "Windows is shutting down (shutdown notice)");
    KmStopAll ();
  }

  Irp->IoStatus.Status      = STATUS_SUCCESS;
  Irp->IoStatus.Information = 0;
  IoCompleteRequest (Irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

/* 收關機通知，也讓手機上的簡訊程式問狀態、交簡訊。只有系統與系統管理員打得開。 */
static VOID
KnMakeCtl (VOID)
{
  NDIS_DEVICE_OBJECT_ATTRIBUTES  a;
  UNICODE_STRING                 name;
  UNICODE_STRING                 link;
  UNICODE_STRING                 sddl;
  PDRIVER_DISPATCH               d[IRP_MJ_MAXIMUM_FUNCTION + 1];

  NdisZeroMemory (d, sizeof (d));
  d[IRP_MJ_CREATE]   = KnCtl;
  d[IRP_MJ_CLEANUP]  = KnCtl;
  d[IRP_MJ_CLOSE]    = KnCtl;
  d[IRP_MJ_SHUTDOWN] = KnCtl;
  d[IRP_MJ_DEVICE_CONTROL] = KnCtl;
  RtlInitUnicodeString (&name, L"\\Device\\KlimtModemCtl");
  RtlInitUnicodeString (&link, L"\\DosDevices\\KlimtModemCtl");
  NdisZeroMemory (&a, sizeof (a));
  a.Header.Type     = NDIS_OBJECT_TYPE_DEVICE_OBJECT_ATTRIBUTES;
  a.Header.Revision = NDIS_DEVICE_OBJECT_ATTRIBUTES_REVISION_1;
  a.Header.Size     = NDIS_SIZEOF_DEVICE_OBJECT_ATTRIBUTES_REVISION_1;
  a.DeviceName      = &name;
  a.SymbolicName    = &link;                         // 一定要給（文件與微軟範例都有）；v0.4 漏了，很可能就是藍屏的原因
  a.MajorFunctions  = d;
  RtlInitUnicodeString (&sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
  a.DefaultSDDLString = &sddl;
  KmStep (KMT_CTL);
  if (NdisRegisterDeviceEx (n.Drv, &a, &n.Ctl, &n.CtlH) != NDIS_STATUS_SUCCESS) {
    n.Ctl  = NULL;
    n.CtlH = NULL;
    Log (0x00FFFF00, "NIC no control device");
    return;
  }

  KmStep (KMT_SHUT);
  if (!NT_SUCCESS (IoRegisterShutdownNotification (n.Ctl))) {
    Log (0x00FFFF00, "NIC no shutdown notice from Windows");
  }
}

/* 數據機接手之後叫一次。從這裡起驅動不會被卸下，所以控制裝置也不用收。 */
VOID
KnPin (VOID)
{
  KnMakeCtl ();
}

static VOID
KnUnload (PDRIVER_OBJECT Drv)
{
  UNREFERENCED_PARAMETER (Drv);
  KmUnload ();
  if (n.Drv != NULL) {
    NdisMDeregisterMiniportDriver (n.Drv);
    n.Drv = NULL;
  }

  MdFree (n.Tx);
  n.Tx = NULL;
}

NTSTATUS
KnRegister (PDRIVER_OBJECT Drv, PUNICODE_STRING Path)
{
  NDIS_MINIPORT_DRIVER_CHARACTERISTICS  c;
  NDIS_STATUS                           s;

  KeInitializeSpinLock (&n.RxLock);
  KeInitializeSpinLock (&n.TxLock);
  ExInitializeRundownProtection (&n.Run);            // 一開始都是關著的
  ExWaitForRundownProtectionRelease (&n.Run);
  ExRundownCompleted (&n.Run);
  ExInitializeRundownProtection (&n.Alive);
  ExWaitForRundownProtectionRelease (&n.Alive);
  ExRundownCompleted (&n.Alive);
  n.Tx = (KN_TX *)MdZalloc (sizeof (KN_TX) * KN_TXQ_N);
  if (n.Tx == NULL) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  NdisZeroMemory (&c, sizeof (c));
  c.Header.Type                 = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
  c.Header.Revision             = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
  c.Header.Size                 = NDIS_SIZEOF_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
  c.MajorNdisVersion            = 6;
  c.MinorNdisVersion            = 30;
  c.MajorDriverVersion          = 0;
  c.MinorDriverVersion          = 9;
  c.InitializeHandlerEx         = KnInit;
  c.HaltHandlerEx               = KnHalt;
  c.UnloadHandler               = KnUnload;
  c.PauseHandler                = KnPause;
  c.RestartHandler              = KnRestart;
  c.OidRequestHandler           = KnOid;
  c.SendNetBufferListsHandler   = KnSend;
  c.ReturnNetBufferListsHandler = KnReturn;
  c.CancelSendHandler           = KnCancelSend;
  c.DevicePnPEventNotifyHandler = KnPnp;
  c.ShutdownHandlerEx           = KnShutdown;
  c.CancelOidRequestHandler     = KnCancelOid;
  s = NdisMRegisterMiniportDriver (Drv, Path, NULL, &c, &n.Drv);
  if (s != NDIS_STATUS_SUCCESS) {
    MdFree (n.Tx);
    n.Tx = NULL;
  }

  return s;
}
