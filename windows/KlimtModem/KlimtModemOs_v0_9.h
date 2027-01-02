// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
//
// KlimtModemOs_v0_9.h - the small layer between the modem core (written against UEFI names) and the Windows kernel.
//
#ifndef KLIMT_MODEM_OS_H_
#define KLIMT_MODEM_OS_H_

#include <ntifs.h>
#include <stdarg.h>

#ifndef STATIC
#define STATIC  static
#endif
#ifndef OPTIONAL
#define OPTIONAL
#endif

typedef char       CHAR8;
typedef ULONG_PTR  UINTN;
typedef LONG_PTR   INTN;

#include "klimt_md_handover_v0_3.h"
#include "KlimtModemCtl_v0_9.h"

#define BIT0   0x00000001U
#define BIT1   0x00000002U
#define BIT2   0x00000004U
#define BIT3   0x00000008U
#define BIT4   0x00000010U
#define BIT5   0x00000020U
#define BIT6   0x00000040U
#define BIT7   0x00000080U
#define BIT8   0x00000100U
#define BIT9   0x00000200U
#define BIT10  0x00000400U
#define BIT11  0x00000800U
#define BIT12  0x00001000U
#define BIT13  0x00002000U
#define BIT14  0x00004000U
#define BIT15  0x00008000U
#define BIT16  0x00010000U
#define BIT17  0x00020000U
#define BIT18  0x00040000U
#define BIT19  0x00080000U
#define BIT20  0x00100000U
#define BIT21  0x00200000U
#define BIT22  0x00400000U
#define BIT23  0x00800000U
#define BIT24  0x01000000U
#define BIT25  0x02000000U
#define BIT26  0x04000000U
#define BIT27  0x08000000U
#define BIT28  0x10000000U
#define BIT29  0x20000000U
#define BIT30  0x40000000U
#define BIT31  0x80000000U
#define SIZE_16MB  0x01000000U

#ifndef MAX_INT32
#define MAX_INT32   ((INT32)0x7FFFFFFF)
#endif
#ifndef MAX_UINT32
#define MAX_UINT32  ((UINT32)0xFFFFFFFF)
#endif
#undef MIN
#undef MAX
#define MIN(a, b)  (((a) < (b)) ? (a) : (b))
#define MAX(a, b)  (((a) > (b)) ? (a) : (b))
#undef ARRAY_SIZE
#define ARRAY_SIZE(a)  (sizeof (a) / sizeof ((a)[0]))
#undef STATIC_ASSERT
#define STATIC_ASSERT(e, m)  C_ASSERT (e)

#define LShiftU64(a, n)   ((UINT64)(a) << (n))
#define RShiftU64(a, n)   ((UINT64)(a) >> (n))
#define MultU64x32(a, b)  ((UINT64)(a) * (UINT32)(b))
#define DivU64x32(a, b)   ((UINT64)(a) / (UINT32)(b))

// ARM64 的一般記憶體可以不對齊存取；WC 對映也是一般記憶體
#define ReadUnaligned16(p)      (*(const UINT16 UNALIGNED *)(const VOID *)(p))
#define ReadUnaligned32(p)      (*(const UINT32 UNALIGNED *)(const VOID *)(p))
#define ReadUnaligned64(p)      (*(const UINT64 UNALIGNED *)(const VOID *)(p))
#define WriteUnaligned32(p, v)  (*(UINT32 UNALIGNED *)(VOID *)(p) = (UINT32)(v))
#define WriteUnaligned64(p, v)  (*(UINT64 UNALIGNED *)(VOID *)(p) = (UINT64)(v))

#define CopyMem(d, s, n)  RtlMoveMemory ((d), (s), (SIZE_T)(n))
#define ZeroMem(d, n)     RtlZeroMemory ((d), (SIZE_T)(n))
#define SetMem(d, n, v)   RtlFillMemory ((d), (SIZE_T)(n), (v))

INTN   CompareMem (const VOID *A, const VOID *B, UINTN N);
UINTN  AsciiStrLen (const CHAR8 *S);
UINTN  AsciiStrSize (const CHAR8 *S);
INTN   AsciiStrCmp (const CHAR8 *A, const CHAR8 *B);
INTN   AsciiStrnCmp (const CHAR8 *A, const CHAR8 *B, UINTN N);
INTN   AsciiStriCmp (const CHAR8 *A, const CHAR8 *B);
CHAR8  *AsciiStrStr (const CHAR8 *S, const CHAR8 *Find);
UINTN  AsciiStrDecimalToUintn (const CHAR8 *S);
VOID   AsciiStrCpyS (CHAR8 *D, UINTN Max, const CHAR8 *S);
VOID   AsciiStrnCpyS (CHAR8 *D, UINTN Max, const CHAR8 *S, UINTN N);
UINTN  AsciiVSPrint (CHAR8 *D, UINTN Size, const CHAR8 *F, va_list A);
UINTN  AsciiSPrint (CHAR8 *D, UINTN Size, const CHAR8 *F, ...);

// 位址都是實體位址；對映由 KlimtModem_v0_9.c 管
UINT32   MmioRead32 (UINTN A);
UINT32   MmioWrite32 (UINTN A, UINT32 V);
UINT8    MmioWrite8 (UINTN A, UINT8 V);
UINT64   MmioWrite64 (UINTN A, UINT64 V);
VOID     MicroSecondDelay (UINTN Us);
VOID     Barrier (VOID);
VOID     *MdAlloc (UINTN N);
VOID     *MdZalloc (UINTN N);
VOID     MdFree (VOID *P);
VOID     Log (UINT32 Color, const CHAR8 *F, ...);

UINT32   KpMs (VOID);
BOOLEAN  KpStop (VOID);
VOID     KpState (const CHAR8 *S);
BOOLEAN  KpMap (UINT64 Base, UINT64 Len);
VOID     *KP (UINT64 Pa);
UINT32   KpRandom (VOID);

VOID     KpIdle (UINTN Us);                       // 最多睡這麼久；Windows 有封包要送就提早醒

// 網路卡那一側（KlimtModemNet_v0_9.c）；都只由主執行緒叫
VOID     KpNetLink (BOOLEAN Up, UINT32 Ip);       // Ip＝主機位元組序
VOID     KpNetV6 (const UINT8 *Ra, UINT32 Len, const UINT8 *Prefix);
VOID     KpNetRx (const UINT8 *P, UINT32 Len);    // 一個 IP 封包給 Windows
VOID     KpNetFlush (VOID);
BOOLEAN  KpNetWaiting (VOID);
UINT32   KpNetTx (UINT8 *P, UINT32 Max);          // 拿一個 Windows 要送的 IP 封包；0＝沒有了
VOID     KpNetPump (UINT32 Tms);
VOID     KpNetStats (VOID);

// KlimtModemCtl_v0_9.c：手機上的程式與簡訊檔；都只由主執行緒叫
BOOLEAN  KpSmsSave (UINT32 Kind, const CHAR8 *Hex);       // 收到一則：存到碟上才回 TRUE
BOOLEAN  KpSmsTake (UINT32 *Id, UINT32 *TpduLen, CHAR8 *Hex);
BOOLEAN  KpSmsBusy (VOID);
BOOLEAN  KpCallTake (UINT32 *Id, UINT32 *Act, CHAR8 *Num);   // 撥號、接聽、掛斷、按鍵
BOOLEAN  KpImsWanted (VOID);
VOID     KpCtlStatus (const KMC_STATUS *S);

// KlimtModem_v0_9.c 給網路卡那一側用的
VOID     KmServiceStart (VOID);
VOID     KmStopAll (VOID);
BOOLEAN  KmTaken (VOID);
extern KEVENT  gKmWake;

// KlimtModemEth_v0_9.c：把數據機的純 IP 連線變成 Windows 看得懂的乙太網路
#define ETH_HDR      14U
#define ETH_MTU      1440U
#define ETH_REPLY    1600U
typedef struct {
  UINT32  Ip;                                     // 0＝沒有連線
  UINT32  Gw;
  UINT32  Mask;
  UINT8   Ra[512];
  UINT32  RaLen;
  UINT8   Pre[8];
  UINT32  Arp;
  UINT32  Offer;
  UINT32  Ack;
  UINT32  Nak;
  UINT32  Nd;
  UINT32  Drop;                                   // 不該出去的（廣播、多點傳送、別的來源位址）
} ETH_NET;
extern const UINT8  gEthHost[6];
VOID     EthSetIp (ETH_NET *E, UINT32 Ip);
UINT32   EthFromOs (ETH_NET *E, const UINT8 *F, UINT32 N, UINT8 *R, UINT32 *Rn);
UINT32   EthHead (UINT8 *F, const UINT8 *Ip);
UINT32   EthRa (const ETH_NET *E, UINT8 *R);

// KlimtModemCore_v0_9.c
BOOLEAN  KmAttach (const KMH_HEADER *H, BOOLEAN Deep);
BOOLEAN  KmBoot (VOID);
UINT32   KmRun (UINT32 Mode);

#endif
