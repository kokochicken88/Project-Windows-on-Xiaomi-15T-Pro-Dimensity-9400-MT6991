/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtVdecHost v0.14 - host side of the MT6991 video decoder (pIMP video decode).

  v0.14: used by two programs that work together.  KlimtVcpDxe (UEFI) starts the two cores before Windows, because the secure
  firmware only accepts that from EL1; KlimtGpu.sys (Windows) then talks to the running firmware.  Between them: VH_HANDOFF.

  The decoder hardware is driven by the phone's own VCP firmware, which the bootloader has already put into memory.  The
  host only (1) asks the secure firmware to switch on its part of the multimedia address unit, (2) releases the two cores,
  (3) exchanges messages with the decode service.

  About (1), new in v0.9: the two cores fetch their program at 0x1_06C00000.  That is no real address.  The secure firmware
  keeps a table that maps it to the block with the program (0xBD200000), but this table only works after the operating
  system has asked for it once with call 0xC2000514 (Android does, about 25 ms before it starts the cores).  Without the
  call the cores read nothing useful and crash at their first instruction: that is what vcp2, vcp3 and vcp8 showed.
  About the decoder's power, new in v0.13: the first run on the phone (vcp10) decoded two pictures correctly and stopped at
  the third.  The firmware switches the second half of the decoder off and on again between pictures; the second power-on
  never finished, and the firmware ends itself after 300 ms.  Android has one thing running that UEFI has not: the hardware
  that answers the decoder's bandwidth requests (0x31A90000).  Every request of the decoder stayed unanswered here.  A second
  possible reason: the firmware had just switched the decoder's main clock off for the first time, and the bus units of both
  halves run from it.  The host now holds the decoder's supply, power domains and clocks with the CPU's own votes, so the
  firmware's votes never really switch anything.  The phone's test of v0.11 showed: it was the bandwidth hardware; it is now
  switched on from the start.
  New in v0.13: 8K ran at 7..20 frames per second because every memory port of the decoder was limited to one request at a
  time.  The firmware raises the limits itself once it has been told the bandwidth rules (IPI 11, see VhRules).
  About the decoder's speed: the firmware asks for a clock level (218 MHz at 575 mV .. 1050 MHz at 950 mV) and the
  MMUP carries it out.  After its start the MMUP does its first change in the order clock, voltage, because it expects a high
  voltage; the host therefore asks for the lowest level first and only then for the highest one.
  This file holds the platform independent part.  It is compiled into KlimtVcpDxe (UEFI), into KlimtGpu.sys (Windows,
  with VH_WINDOWS defined) and into a test program for the PC.  "vcp2" to "vcp13" are the UEFI test builds in which this
  was worked out.  Message formats and the shared data layout: MediaTek's mtk-vcodec and vcp drivers, see NOTICE.md.

  The including file provides:
    UINT32 VhRd (UINT64 A);  VOID VhWr (UINT64 A, UINT32 V);        registers and VCP SRAM
    UINT8  *VhPtr (UINT64 Pa);                                       DRAM (uncached for buffers from VhAlloc)
    UINT64 VhAlloc (UINT64 Len, BOOLEAN VcpVisible);  0 = failed, else CLEARED memory; released by VhFreeAll ()
    VOID   VhFreeAll (VOID);
    UINT64 VhUs (VOID);  VOID VhDelay (UINT32 Us);  VOID VhSync (VOID);
    UINT64 VhSmc (UINT32 Op, UINT32 Arg);                            VCP control call; Arg 1 = normal, 0 = forced
    UINT64 VhMap (UINT32 Cmd, UINT64 *Out);                          address unit call (VH_MAP_*); Out = 3 more results or NULL
    BOOLEAN VhPlaceFirmware (VOID);                                  second attempt only: copies of the images at 0x1_06C00000
    VOID   VhFrameForCpu (UINT64 Pa, UINT64 Len);                    before the CPU reads a decoded frame
    VOID   VhLog (UINT32 Color, CONST CHAR8 *Fmt, ...);              EDK2 format rules
    VOID   VhSave (VOID);                                            everything logged so far goes to disk now
    VOID   VhStep (UINT32 N, CONST CHAR8 *Desc);                     log + save, then step number on the screen
**/
#ifndef KLIMT_VDEC_HOST_H_
#define KLIMT_VDEC_HOST_H_

#define VH_WHITE   0x00FFFFFF
#define VH_CYAN    0x0000FFFF
#define VH_GREEN   0x0000FF00
#define VH_YELLOW  0x00FFFF00
#define VH_RED     0x00FF4040
#define VH_GREY    0x00AAAAAA

#define VH_SRAM           0x31800000ULL
#define VH_CORE0          0x31A0A000ULL          // VCP
#define VH_CORE1          0x31A0D000ULL          // MMUP
#define VH_GPR(n)         (0x40 + 4 * (n))
#define VH_STATUS         0x70
#define VH_PC             0x80
#define VH_LR             0x84
#define VH_SP             0x88
#define VH_T1             0xE0                   // second hardware thread of the VCP: +0x160 pc, +0x164 lr, +0x168 sp
#define VH_MB(n)          (0x31B80000ULL + 0x10000ULL * (n))   // 0..2 VCP, 3..4 MMUP
#define VH_MB_SET         0x100                  // AP -> core
#define VH_MB_RCV         0x10C                  // core -> AP: read = pending, write = clear
#define VH_MMINFRA        0x31A80100ULL          // multimedia bus power votes: +0 state, +4 set, +8 clear, +0x44 bit0 = on
#define VH_COLD0          0x31A70048ULL          // "already started once" flags of the firmware (only read here)
#define VH_COLD1          0x31A7004CULL
#define VH_MMINFRA_AP     0x4U                   // the host's vote
#define VH_BUS_FLAG       0x1C000918ULL          // bit0 = multimedia bus is on (preloader, later MMUP); the secure firmware looks here
#define VH_SECCFG         0x31A70000ULL          // +0 / +4 attributes, +0x80.. set by the release call, +0x490.. address windows
#define VH_UNIT_MODE      0x30810000ULL          // multimedia address unit: +0 modes, +0x204 cache hints
#define VH_DEC_PWR        0x31B5001CULL          // decoder power domains +0, +4, +8: bits 31 and 30 set = on
#define VH_BUS_PROT       0x31B50170ULL          // bus protection of the domains: +0 wanted, +0x40 ready (bit 1 common, 16 first, 17 second half)
#define VH_VOTER          0x31B00000ULL          // vote hardware; +0..+0x7FF is the CPU's own window (every core has its own)
#define VH_PWR_SET        (VH_VOTER + 0x218)     // power domains: VH_PWR_*; +4 = take the vote back
#define VH_PWR_ALL        (VH_VOTER + 0x1410)    // votes of everybody together, +4 change in progress, +0xC done
#define VH_PWR_DONE       (VH_VOTER + 0x141C)
#define VH_PWR_GOES_ON    (VH_VOTER + 0x146C)    // +4 = goes off
#define VH_PWR_REAL       (VH_VOTER + 0x5514)
#define VH_PWR_COMMON     0x200U
#define VH_PWR_FIRST      0x080U
#define VH_PWR_SECOND     0x100U
#define VH_SUP_SET        (VH_VOTER + 0x238)     // supply of the decoder (VMM), switched by the MMUP: bit 0 = CPU, bit 1 = VCP; +4 = take back
#define VH_SUP_ALL        (VH_VOTER + 0x1440)
#define VH_SUP_DONE       (VH_VOTER + 0x144C)
#define VH_SUP_GOES_ON    (VH_VOTER + 0x148C)
#define VH_SUP_ISO        0x31B500C0ULL          // bits 6:4 = 7: the supply is cut off from the decoder
#define VH_BW_HW          0x31A90000ULL          // answers the bandwidth requests; +0 control, the MMUP fills the tables at its start
#define VH_BW_REQ         0x36098000ULL          // request side in the decoder: +0x50 bit 25 first half, bit 22 second half still waiting
#define VH_LARB_SECOND    0x3602E000ULL          // memory ports of the second half; +0x200 + 4 * port = requests that may wait at the same time
#define VH_LARB_FIRST     0x3600D000ULL          // memory ports of the first half
#define VH_RULES          0x0001FC2DU            // bandwidth rules, the value of the phone's device description; bit 0 = the firmware may raise those limits
#define VH_CLK_SEL        0x1000C030ULL          // main clock of the decoder: selector bits 27:24, bit 31 = off
#define VH_CLK_RUNS       0x1000C174ULL          // bit 20: the decoder's main clock is really running
#define VH_CLK_PLLS       0x1000C83CULL          // bit 3: the image PLL is running (source of 1050 MHz; the hardware switches it by itself)
#define VH_CLK_IMGPLL     0x1000CA90ULL          // its setting: bits 21:0 = MHz * 16384 / 26
#define VH_MEM_SWITCH     0x31A04190ULL          // supply switch of the decoder's memories: bit 0 wanted, bit 1 = up, bit 2 = low
#define VH_LEVEL_MASK     0x7F000000U            // clock level votes, same register as the main clock: ones from bit 24 up (level 0 = 01, 5 = 3F)
#define VH_CLK_MAIN       0x1U                   // clock votes: the main clock of both halves and of their bus units
#define VH_CLK_FIRST      0x2U                   // gate of the first half
#define VH_CLK_COMMON     0x4U                   // gate of the common part
#define VH_CLK_SECOND     0x8U                   // gate of the second half
#define VH_CLK_CORE       (VH_CLK_MAIN | VH_CLK_COMMON | VH_CLK_SECOND)      // what the firmware takes back together with the second half
#define VH_CLK_ALL        0xFU
#define VH_MMUP_SRAM      (VH_SRAM + 0x2D000)
#define VH_RSTCTL         0x31BD0000ULL          // written by the secure firmware: +0 / +4 VCP, +8 / +C MMUP released / held
#define VH_LOG_W          (VH_SRAM + 0x5B30C)    // firmware text ring: write index, then read index, then 0x3000 bytes
#define VH_LOG_TXT        (VH_SRAM + 0x5B314)
#define VH_LOG_SIZE       0x3000U

#define VH_OP_VCP_SET     2
#define VH_OP_VCP_REL     3
#define VH_OP_MMUP_SET    5
#define VH_OP_MMUP_REL    6

#define VH_MAP_ON         0                      // switch on the secure half of the multimedia address unit; 0 = done
#define VH_MAP_FAULT      2                      // 4 = an address fault was recorded (address, target, stream), 5 = none
#define VH_MAP_GET        3                      // keep the bus on for the secure firmware: 0 = done, 2 = it thinks the bus is off
#define VH_MAP_PUT        4

#define VH_AREA_SIZE      0x20E000U              // shared data area: +0x2000 properties, +0x3000 decoder share
#define VH_FW_LO          0x106C00000ULL         // the loaders in SRAM fetch from this block (see (1) above)
#define VH_FW_HI          0x107A00000ULL
#define VH_AP_LO          0x140000000ULL         // the cores can only reach host buffers in this window
#define VH_AP_HI          0x1C0000000ULL
#define VH_LOADER_SLACK   48                      // words in 0x20..0x2000 the bootloader may have patched; a wrong image differs in hundreds

//
// decoder share block (field order and widths as the firmware uses them; offsets checked below)
//
typedef struct { UINT64 Bs[64]; UINT32 Rd, Wr, Cnt, Rsv; } VH_RING_BS;
typedef struct { UINT64 Va, Ts; UINT16 Field, FType; UINT32 Flags; } VH_FB_ENT;
typedef struct { VH_FB_ENT E[64]; UINT32 Rd, Wr, Cnt, Rsv; } VH_RING_FB;
typedef struct { UINT32 Change, Mode, MaxW, MaxH, MaxMode; UINT64 Crc, Golden; UINT32 WaitKey, Svp, OpRate, ErrMode, Queued;
                 INT32 Prio, Slices; UINT32 VPeek, LineCount; } VH_DEC_PARAMS;
typedef struct { UINT32 Dpb, Changed; UINT64 BsDma, BsFd, BsNonAcp, FbDma[8], FbFd[8], BsVa, FbVa; UINT32 Planes, Index,
                 ErrMap, ErrCode[4]; UINT64 Ts; } VH_DEC_INFO;
typedef struct { UINT32 W, H, BufW, BufH, FbSize[8], Depth, Layout, Fourcc, Field; } VH_PIC_INFO;
typedef struct { INT32 L, T; UINT32 W, H; } VH_RECT;
typedef struct { UINT32 N, D; } VH_FRAC;
typedef struct { UINT8 Data[128]; UINT32 Size; } VH_HDR10P;
typedef struct { UINT8 B[11]; UINT16 Cll, Fall, Prim[3][2], Wp[2]; UINT32 MaxL, MinL; } VH_HDR10;
typedef struct {
  VH_RING_BS FreeBs; VH_RING_FB FreeFb, DispFb; VH_DEC_PARAMS Par; VH_DEC_INFO Dec; VH_PIC_INFO Pic; UINT32 Color[18];
  VH_RECT Crop; VH_FRAC Tpf; UINT32 Aspect, FixBuf, Interlacing, CodecType;
  UINT8 InputDriven, OutputAsync, LowPw, InGroup, CpuHint; INT8 CrcTxt[256], GoldenTxt[256];
  UINT64 GenDma; INT32 GenFd; UINT32 GenSize; UINT64 MetaDma; INT32 MetaFd; UINT32 MetaSize;
  UINT32 IpiBlocked, FieldSeq; VH_HDR10P H10p; VH_HDR10 H10; UINT8 H10Valid, Trick, Flush; UINT32 CtxId;
  INT32 OpRate, OpRateAd, Prio; UINT32 CodecFmt; INT32 TargetFreq; UINT32 Active;
} VH_VSI;

#ifndef VH_OFFSET
  #define VH_OFFSET(t, f)  __builtin_offsetof (t, f)
#endif
#ifndef VH_IDLE
  #define VH_IDLE(T0)      VhDelay (2)                        // how a wait loop that began at T0 passes the time
#endif
#define VH_CHECK(n, c)  typedef UINT8 Vh_Check_##n[(c) ? 1 : -1]
VH_CHECK (FbEnt, sizeof (VH_FB_ENT) == 24);
VH_CHECK (Params, sizeof (VH_DEC_PARAMS) == 80);
VH_CHECK (Info, sizeof (VH_DEC_INFO) == 216);
VH_CHECK (Dec, VH_OFFSET (VH_VSI, Dec) == 0xE80);
VH_CHECK (BsVa, VH_OFFSET (VH_VSI, Dec.BsVa) == 0xF20);
VH_CHECK (FbVa, VH_OFFSET (VH_VSI, Dec.FbVa) == 0xF28);

typedef struct { INT32 Id; UINT32 Len; UINT8 B[64]; } VH_MSG;

//
// clip container ("KVC1"): UINT32 magic, count; count * VH_CLIP; data offsets are from the start of the container
//
#define VH_CLIP_MAGIC  0x3143564BU
typedef struct { CHAR8 Name[16]; UINT32 Codec, W, H, N, OfsIdx, OfsHash, DataLen, Rsv; } VH_CLIP;   // idx: {ofs,len}; hash: {luma,chroma} UINT64
VH_CHECK (Clip, sizeof (VH_CLIP) == 48);

//
// What KlimtVcpDxe leaves for Windows, inside the reserved block ("pool") at VH_HO_OFS; its text log follows at VH_HO_TEXT.
// The pool begins at a multiple of 16 MB in VH_POOL_FIRST..VH_POOL_LAST and is not in Windows' memory map.
//
#define VH_HO_MAGIC    0x314F48564D494C4BULL                 // "KLIMVHO1"
#define VH_HO_VERSION  1
#define VH_HO_OFS      0x300000U
#define VH_HO_TEXT     0x310000U
#define VH_HO_TEXT_MAX 0x40000U
#define VH_POOL_SIZE   0x08000000U                           // shared data + everything the cores read themselves
#define VH_POOL_FREE   0x00400000U                           // from here on it belongs to Windows
#define VH_POOL_FIRST  0x150000000ULL                        // Windows looks for the block only here: every address in this range
#define VH_POOL_LAST   0x162000000ULL                        // is ordinary memory, behind it lies protected firmware memory
#define VH_HO_F_BW     0x01U                                 // the bandwidth hardware is on
#define VH_HO_F_RULES  0x02U                                 // the VCP has taken the bandwidth rules
#define VH_HO_F_HELD   0x04U                                 // decoder power and clocks could not be given back: still held
#define VH_HO_F_LEVEL  0x08U                                 // clock levels work (tested)
typedef struct {
  UINT64    Magic;
  UINT32    Version, Size;
  UINT32    Sum;                                 // all 32 bit words of this block, with this one as 0, add up to it
  UINT32    Status;                              // 0 = both cores run, else the number of the step that failed
  UINT64    Pool, PoolSize, Area;
  UINT32    Flags, ReadyMask, LogPos, SupBits, PwrBits, ClkBits;
  UINT32    El, Us, Refused, TextLen;            // exception level, time the start took, refused registers, length of the log
  CHAR8     Tag[16];
} VH_HANDOFF;

STATIC UINT32
VhHandoffSum (CONST VH_HANDOFF *H)
{
  CONST UINT32  *W = (CONST UINT32 *)(CONST VOID *)H;
  UINT32        i, S;

  for (i = 0, S = 0x4B564831; i < sizeof (*H) / 4; i++) {
    S += W[i];
  }

  return S;                                      // 0 = the block is complete
}

#define VH_MAX_FB     20
#define VH_MAX_FRAMES 64

typedef struct {
  UINT64     Area;
  UINT32     Inst0, Inst1;                       // firmware instance handle (64-bit, low/high)
  VH_VSI     *Vsi;
  VH_MSG     Last;
  UINT32     LastId;
  UINT32     Codec;
  UINT32     PutFrames;                          // E000 messages
  UINT32     ReadyMask;                          // bit0 MMUP, bit1 VCP
  UINT32     LogPos;
  UINT32     LogMode;                            // 0 = every line, 1 = only lines with a problem / frequency word
  CHAR8      Line[200];
  UINT32     LineLen;
  UINT32     LogLines;
  UINT32     AllocCnt;
  UINT64     AllocBytes;
  BOOLEAN    AllocFail;
  BOOLEAN    RulesOn;                            // the firmware has taken the bandwidth rules
  BOOLEAN    Crashed;
  UINT32     Boots;
  BOOLEAN    MmupOn;                             // released; from then on it keeps running and its memory is never freed
  BOOLEAN    MapOn;                              // the secure firmware has switched its address table on
  UINT32     Tries;                              // starts of the MMUP
  BOOLEAN    Dead;                               // the service must be restarted before the next clip
  UINT32     StepBase;                           // number shown for "open"; +1 header, +2 frames
  UINT32     BoxLogs;                            // unexpected mailbox bits logged so far
  UINT32     SupBits;                            // our votes for the decoder supply
  UINT32     PwrBits;                            // our votes for its power domains
  UINT32     ClkBits;                            // our votes for its clocks: VH_CLK_*
  BOOLEAN    PwrHeld;                            // supply, all three domains and the clocks are on and stay on
  BOOLEAN    Failed;                             // a clip failed in spite of that
  BOOLEAN    LevelSet;                           // the first clock change since the start of the MMUP is done
  BOOLEAN    NoLevel;                            // clock changes do not work: the clips run without them
  BOOLEAN    BwOn;                               // the hardware that answers bandwidth requests is on
  UINT32     BwOld;                              // its control register before
  UINT32     BwLost;                             // "bandwidth request not answered" lines of the firmware in this clip
} VH_STATE;

STATIC VH_STATE  mVh;

STATIC UINT32 VhPack (UINT64 Pa) { return (UINT32)(Pa & 0xFFFFFFF0ULL) | (UINT32)((Pa >> 32) & 0xF); }
STATIC UINT64 VhUnpack (UINT32 V) { return (UINT64)(V & 0xFFFFFFF0U) | ((UINT64)(V & 0xF) << 32); }
STATIC UINT32 VhG32 (CONST UINT8 *P) { return (UINT32)P[0] | ((UINT32)P[1] << 8) | ((UINT32)P[2] << 16) | ((UINT32)P[3] << 24); }
STATIC VOID   VhP32 (UINT8 *P, UINT32 V) { P[0] = (UINT8)V; P[1] = (UINT8)(V >> 8); P[2] = (UINT8)(V >> 16); P[3] = (UINT8)(V >> 24); }
STATIC VOID   VhP64 (UINT8 *P, UINT64 V) { VhP32 (P, (UINT32)V); VhP32 (P + 4, (UINT32)(V >> 32)); }

STATIC BOOLEAN
VhHas (CONST CHAR8 *S, CONST CHAR8 *W)
{
  UINT32  i;

  for ( ; *S != 0; S++) {
    for (i = 0; W[i] != 0; i++) {
      CHAR8  c = S[i];

      if ((c >= 'A') && (c <= 'Z')) {
        c = (CHAR8)(c + 32);
      }

      if (c != W[i]) {
        break;
      }
    }

    if (W[i] == 0) {
      return TRUE;
    }
  }

  return FALSE;
}

/** Copies the new part of the firmware's own text log into our log. **/
STATIC
VOID
VhFwLog (
  VOID
  )
{
  UINT32  W, Word, Have;
  CHAR8   c;

  W = VhRd (VH_LOG_W);
  if (W >= VH_LOG_SIZE) {
    return;                                      // not initialised yet
  }

  Have = 0xFFFFFFFF;
  Word = 0;
  while (mVh.LogPos != W) {
    if ((mVh.LogPos & ~3U) != Have) {
      Have = mVh.LogPos & ~3U;
      Word = VhRd (VH_LOG_TXT + Have);
    }

    c          = (CHAR8)(Word >> (8 * (mVh.LogPos & 3)));
    mVh.LogPos = (mVh.LogPos + 1) % VH_LOG_SIZE;
    if ((c != '\n') && (c != 0)) {
      if ((c >= 32) && (c < 127)) {
        mVh.Line[mVh.LineLen++] = c;
      }

      if (mVh.LineLen < 130) {
        continue;
      }
    }

    if (mVh.LineLen == 0) {
      continue;
    }

    mVh.Line[mVh.LineLen] = 0;
    mVh.LineLen           = 0;
    if (VhHas (mVh.Line, "re-polling_val")) {                // ten of these per power change: they only fill the log
      continue;
    }

    if (VhHas (mVh.Line, "bw timeout")) {
      if (++mVh.BwLost > 6) {
        continue;
      }
    }

    if ((mVh.LogMode == 0) || VhHas (mVh.Line, "err") || VhHas (mVh.Line, "fail") || VhHas (mVh.Line, "timeout") ||
        VhHas (mVh.Line, "assert") || VhHas (mVh.Line, "vdvfs") || VhHas (mVh.Line, "warn"))
    {
      if (!VhHas (mVh.Line, "topology is null") && !VhHas (mVh.Line, "mem_check")) {        // harmless: the bandwidth table is only filled by Android
        if (mVh.LogLines++ < 1600) {
          VhLog (VH_GREY, "FW %a", mVh.Line);
        }
      }
    }
  }
}

STATIC BOOLEAN VhPoll (VOID);

/** One message to the decode service (IPI 0, mailbox 0 words 0..17). **/
STATIC
BOOLEAN
VhSend (
  IN VH_MSG  *M
  )
{
  UINT32  i;
  UINT64  T0;

  T0 = VhUs ();
  while ((VhRd (VH_MB (0) + VH_MB_SET) & 1) != 0) {
    if (VhUs () - T0 > 200000) {
      VhLog (VH_RED, "VH: message %05x not sent, the VCP did not take the previous one", VhG32 (M->B));
      return FALSE;
    }

    VhDelay (5);
  }

  VhWr (VH_MB (0), (UINT32)M->Id);
  VhWr (VH_MB (0) + 4, M->Len);
  for (i = 0; i < 16; i++) {
    VhWr (VH_MB (0) + 8 + 4 * i, VhG32 (M->B + 4 * i));
  }

  VhSync ();
  VhWr (VH_MB (0) + VH_MB_SET, 1);
  return TRUE;
}

STATIC
VOID
VhReply (
  IN OUT VH_MSG  *M,
  IN     INT32   Status,
  IN     UINT32  Len
  )
{
  VhP32 (M->B, VhG32 (M->B) + 0x1000);
  VhP32 (M->B + 16, (UINT32)Status);
  M->Len = Len;
  (VOID)VhSend (M);
}

/** Requests of the firmware are answered here; everything else is kept for VhWait. **/
STATIC
VOID
VhHandle (
  IN VH_MSG  *M
  )
{
  UINT32  Id, Type, Len;
  UINT64  Pa;

  Id = VhG32 (M->B);
  if (Id == 0xC005) {                                       // memory request
    Type = VhG32 (M->B + 24);
    Len  = VhG32 (M->B + 28);
    if (Type == 8) {                                        // the shared part of the data area
      Pa = mVh.Area + 0x3000;
      VhP32 (M->B + 28, 0x78000);
      VhP32 (M->B + 56, VhPack (mVh.Area + 0x2000));
      VhP32 (M->B + 60, VhPack (mVh.Area + 0x2800));
    } else {
      Pa = VhAlloc (Len, (BOOLEAN)(Type == 0));             // type 0: the core itself reads and writes it
      mVh.AllocCnt++;
      mVh.AllocBytes += Len;
      if (Pa == 0) {
        mVh.AllocFail = TRUE;
        VhLog (VH_RED, "VH: no memory for the firmware: type %u, %u bytes", Type, Len);
      }
    }

    VhP64 (M->B + 32, Pa);
    VhP64 (M->B + 40, Pa);
    VhP64 (M->B + 48, 0xAA00000000000000ULL | Pa);
    VhReply (M, (Pa == 0) ? -1 : 0, 64);
    return;
  }

  if (Id == 0xC008) {                                       // "is this codec yours?"
    VhReply (M, ((VhG32 (M->B + 24) == mVh.Codec) && (VhG32 (M->B + 16) == 0)) ? 0 : -1, 40);
    return;
  }

  if (Id == 0xC006) {
    VhReply (M, 0, 64);
    return;
  }

  if ((Id & 0xFF00) == 0xC000) {
    VhReply (M, 0, 40);
    return;
  }

  if (Id == 0xE000) {
    mVh.PutFrames++;
    return;
  }

  CopyMem (&mVh.Last, M, sizeof (*M));
  mVh.LastId = Id;
}

/** Looks at all five mailboxes once.  TRUE when something arrived. **/
STATIC
BOOLEAN
VhPoll (
  VOID
  )
{
  UINT32   m, i, Rcv;
  VH_MSG   Msg;
  BOOLEAN  Any;

  Any = FALSE;
  for (m = 0; m < 5; m++) {
    Rcv = VhRd (VH_MB (m) + VH_MB_RCV);
    if (Rcv == 0) {
      continue;
    }

    Any = TRUE;
    if ((m == 0) && ((Rcv & 0x200) != 0)) {                 // decode service message: IPI 1, words 18..35
      Msg.Id  = (INT32)VhRd (VH_MB (0) + 72);
      Msg.Len = VhRd (VH_MB (0) + 76);
      for (i = 0; i < 16; i++) {
        VhP32 (Msg.B + 4 * i, VhRd (VH_MB (0) + 80 + 4 * i));
      }

      VhWr (VH_MB (0) + VH_MB_RCV, 0x200);
      VhHandle (&Msg);
      Rcv &= ~0x200U;
      if (Rcv == 0) {
        continue;
      }
    }

    if ((m == 4) && ((Rcv & 0x80) != 0)) {
      mVh.ReadyMask |= 1;
    }

    if ((m == 2) && ((Rcv & 0x80) != 0)) {                  // IPI 5, slot word 14
      mVh.ReadyMask |= 2;
    }

    if ((Rcv != 0x80) && (mVh.BoxLogs < 24)) {                // limited: a bit that cannot be cleared must not flood the log
      mVh.BoxLogs++;
      VhLog (VH_CYAN, "VH: mailbox %u bits %08x (words %08x %08x)", m, Rcv, VhRd (VH_MB (m)), VhRd (VH_MB (m) + 4));
    }

    VhWr (VH_MB (m) + VH_MB_RCV, Rcv);
  }

  return Any;
}

STATIC
BOOLEAN
VhCrashCheck (
  VOID
  )
{
  UINT32  H0, H1, M;

  if (!mVh.Crashed) {
    H0 = VhRd (VH_CORE0 + VH_GPR (5));                       // VCP thread 0, VCP thread 1, MMUP: 0x34 = stopped
    H1 = VhRd (VH_CORE0 + VH_GPR (6));
    M  = VhRd (VH_CORE1 + VH_GPR (5));
    if ((H0 == 0x34) || (H1 == 0x34) || (M == 0x34)) {
      mVh.Crashed = TRUE;
      VhLog (VH_RED, "VH: the firmware stopped itself (marks: VCP %x %x, MMUP %x)", H0, H1, M);
    }
  }

  return mVh.Crashed;
}

/** Waits for message Id.  Returns the status field, -110 on timeout, -111 when the firmware crashed. **/
STATIC
INT32
VhWait (
  IN UINT32  Id,
  IN UINT32  Ms
  )
{
  UINT64  T0, TLog;

  T0   = VhUs ();
  TLog = T0;
  for ( ; ; ) {
    if (VhPoll () && (mVh.LastId == Id)) {
      return (INT32)VhG32 (mVh.Last.B + 16);
    }

    if (VhUs () - TLog > 4000) {                            // keep up with the 12 KB text ring
      TLog = VhUs ();
      VhFwLog ();
      if (VhCrashCheck ()) {
        VhDelay (50000);
        VhFwLog ();
        return -111;
      }
    }

    if (VhUs () - T0 > (UINT64)Ms * 1000) {
      VhFwLog ();
      VhLog (VH_RED, "VH: no answer %05x within %u ms (last message %05x)", Id, Ms, mVh.LastId);
      return -110;
    }

    VH_IDLE (T0);
  }
}

STATIC
VOID
VhMsgInit (
  OUT VH_MSG  *M,
  IN  INT32   Id,
  IN  UINT32  Len,
  IN  UINT32  Msg
  )
{
  ZeroMem (M, sizeof (*M));
  M->Id  = Id;
  M->Len = Len;
  VhP32 (M->B, Msg);
  VhP32 (M->B + 4, 1);                                       // context number
  VhP32 (M->B + 8, mVh.Inst0);
  VhP32 (M->B + 12, mVh.Inst1);
  mVh.LastId = 0;
}

STATIC
VOID
VhWords (
  IN CONST CHAR8  *Tag,
  IN UINT64       A,
  IN UINT32       N
  )
{
  UINT32  i, k, v[8];

  for (i = 0; i < N; i += 8) {
    for (k = 0; k < 8; k++) {
      v[k] = (i + k < N) ? VhRd (A + 4 * (i + k)) : 0;
    }

    if ((v[0] | v[1] | v[2] | v[3] | v[4] | v[5] | v[6] | v[7]) != 0) {
      VhLog (VH_GREY, "%a+%03x %08x %08x %08x %08x %08x %08x %08x %08x", Tag, i * 4, v[0], v[1], v[2], v[3], v[4], v[5],
        v[6], v[7]);
    }
  }
}

STATIC
VOID
VhCores (
  VOID
  )
{
  UINT32  c;
  UINT64  B;

  for (c = 0; c < 3; c++) {
    B = (c == 2) ? VH_CORE1 : VH_CORE0;
    if (c == 1) {
      VhLog (VH_CYAN, "VCP thread 1            pc=%08x lr=%08x sp=%08x", VhRd (B + VH_T1 + VH_PC), VhRd (B + VH_T1 + VH_LR),
        VhRd (B + VH_T1 + VH_SP));
      continue;
    }

    VhLog (VH_CYAN, "%a st=%08x pc=%08x lr=%08x sp=%08x gpr1=%08x gpr3=%08x gpr5=%08x gpr6=%08x",
      (c == 0) ? "VCP " : "MMUP", VhRd (B + VH_STATUS), VhRd (B + VH_PC), VhRd (B + VH_LR), VhRd (B + VH_SP),
      VhRd (B + VH_GPR (1)), VhRd (B + VH_GPR (3)), VhRd (B + VH_GPR (5)), VhRd (B + VH_GPR (6)));
  }
}

/** Top of the stack of one hardware thread (its call chain can be read from it on the PC). **/
STATIC
VOID
VhStack (
  IN CONST CHAR8  *Tag,
  IN UINT64       SpReg,
  IN BOOLEAN      Mmup
  )
{
  UINT32  Sp;

  Sp = VhRd (SpReg) & ~15U;
  if (Mmup && (Sp < 0x32E00)) {
    VhWords (Tag, VH_SRAM + 0x2D000 + Sp, 128);              // its private part starts at 0x2D000
  } else if (Sp < 0x5EE00) {
    VhWords (Tag, VH_SRAM + Sp, 128);
  } else {
    VhLog (VH_WHITE, "%a stack pointer %08x is not in SRAM", Tag, Sp);
  }
}

/** Single registers, six per line.  N is a multiple of 6. **/
STATIC
VOID
VhList (
  IN CONST CHAR8   *Tag,
  IN CONST UINT32  *A,
  IN UINT32        N
  )
{
  UINT32  i, k, v[6];

  for (i = 0; i + 6 <= N; i += 6) {
    for (k = 0; k < 6; k++) {
      v[k] = VhRd (A[i + k]);
    }

    VhLog (VH_GREY, "%a %08x=%08x %08x=%08x %08x=%08x %08x=%08x %08x=%08x %08x=%08x", Tag, A[i], v[0], A[i + 1], v[1], A[i + 2],
      v[2], A[i + 3], v[3], A[i + 4], v[4], A[i + 5], v[5]);
  }
}

#ifndef VH_WINDOWS

/**
  The decoder's own registers after a picture that never ended.  The firmware keeps its power and clocks on while it waits,
  and Android reads the same registers in that situation.  Each half is only read when its power domains and its clock are
  on.  Registers that hand out bits when they are read are left out.
**/
STATIC
VOID
VhDecoderRegs (
  VOID
  )
{
  STATIC CONST UINT32  Lat[] = {
    0x360100A4, 0x360100F8, 0x36010108, 0x36010110, 0x36010114, 0x36010118,
    0x3601011C, 0x36010120, 0x36010124, 0x36010128, 0x3601012C, 0x36010130,
    0x36010134, 0x36010138, 0x3601013C, 0x36010854, 0x36010878, 0x36010160,
    0x360110B0, 0x360110B4, 0x360110B8, 0x360110E8, 0x360110EC, 0x360110F4,
    0x360110F8, 0x36011110, 0x36011120, 0x36011124, 0x36011128, 0x3601112C,
    0x3601196C, 0x36011BE4, 0x36015090, 0x360150E0, 0x360150E4, 0x360150E8,
    0x36015120, 0x3601512C, 0x360154B8, 0x3600DF80, 0x3600DF84, 0x3600DF98
  };
  STATIC CONST UINT32  Core[] = {
    0x360250A4, 0x360250F8, 0x36025008, 0x3602500C, 0x36025010, 0x36025014,
    0x36025018, 0x3602501C, 0x36025020, 0x36025024, 0x36025108, 0x36025110,
    0x36025114, 0x36025118, 0x3602511C, 0x36025120, 0x36025124, 0x36025128,
    0x3602512C, 0x36025130, 0x36025134, 0x36025138, 0x3602513C, 0x36025178,
    0x360200EC, 0x360200F4, 0x36020120, 0x36020124, 0x36020128, 0x3602012C,
    0x3602096C, 0x36020BE4, 0x36028090, 0x360280E0, 0x360280E4, 0x360280E8,
    0x36028120, 0x3602812C, 0x36021224, 0x36021228, 0x3602EF90, 0x36098078
  };
  UINT32  p[3], c[2];

  p[0] = VhRd (VH_DEC_PWR);
  p[1] = VhRd (VH_DEC_PWR + 4);
  p[2] = VhRd (VH_DEC_PWR + 8);
  if (((p[0] & p[1] & p[2]) >> 30) != 3) {
    VhLog (VH_WHITE, "decoder power %08x %08x %08x: not all on, its registers are not read", p[0], p[1], p[2]);
    return;
  }

  c[0] = VhRd (0x3600F200);                                  // clock gates of the two halves
  c[1] = VhRd (0x3602F000);
  VhLog (VH_WHITE, "decoder power %08x %08x %08x, clocks: first half %08x, second half %08x", p[0], p[1], p[2], c[0], c[1]);
  VhSave ();
  if ((c[0] & 1) != 0) {
    VhList ("lat ", Lat, ARRAY_SIZE (Lat));
    VhSave ();
  }

  if ((c[1] & 1) != 0) {
    VhList ("core", Core, ARRAY_SIZE (Core));
    VhSave ();
  }
}

#endif

/** The vote hardware and the three power domains of the decoder in two lines. **/
STATIC
VOID
VhPwrState (
  IN CONST CHAR8  *Tag
  )
{
  VhLog (VH_WHITE, "power %a: CPU %08x, all %08x, changing %08x, done %08x, on? %08x, off? %08x, real %08x", Tag, VhRd (VH_PWR_SET),
    VhRd (VH_PWR_ALL), VhRd (VH_PWR_ALL + 4), VhRd (VH_PWR_DONE), VhRd (VH_PWR_GOES_ON), VhRd (VH_PWR_GOES_ON + 4),
    VhRd (VH_PWR_REAL));
  VhLog (VH_WHITE, "power %a: common %08x, first %08x, second %08x, bus protection %08x ready %08x, supply votes %x cut off %02x", Tag,
    VhRd (VH_DEC_PWR + 8), VhRd (VH_DEC_PWR), VhRd (VH_DEC_PWR + 4), VhRd (VH_BUS_PROT), VhRd (VH_BUS_PROT + 0x40),
    VhRd (VH_SUP_ALL), VhRd (VH_SUP_ISO));
  VhLog (VH_WHITE, "power %a: main clock %08x running %u, CPU votes for clocks: main %x first %x common %x second %x", Tag, VhRd (VH_CLK_SEL),
    (VhRd (VH_CLK_RUNS) >> 20) & 1, VhRd (VH_VOTER + 0x100) >> 31, VhRd (VH_VOTER + 0x098), VhRd (VH_VOTER + 0x0A0),
    VhRd (VH_VOTER + 0x088));
}

/** Switches one power domain with the CPU's vote.  TRUE = the vote hardware reported the end of the change. **/
STATIC
BOOLEAN
VhDomain (
  IN  UINT32       Bit,
  IN  CONST CHAR8  *Name,
  IN  BOOLEAN      On,
  IN  UINT32       MaxUs
  )
{
  UINT64   T0;
  UINT32   Us, Done, Going, Real, Pwr;
  BOOLEAN  Ok;
  UINT64   P;

  P  = (Bit == VH_PWR_COMMON) ? VH_DEC_PWR + 8 : (Bit == VH_PWR_FIRST) ? VH_DEC_PWR : VH_DEC_PWR + 4;
  T0 = VhUs ();
  while (((VhRd (VH_PWR_DONE) & Bit) == 0) && (VhUs () - T0 < 3000)) {      // an earlier change is still running
    VhDelay (2);
  }

  VhWr (On ? VH_PWR_SET : VH_PWR_SET + 4, Bit);
  VhSync ();
  mVh.PwrBits = On ? (mVh.PwrBits | Bit) : (mVh.PwrBits & ~Bit);
  T0          = VhUs ();
  Ok          = FALSE;
  do {
    Done  = VhRd (VH_PWR_DONE) & Bit;
    Going = VhRd (On ? VH_PWR_GOES_ON : VH_PWR_GOES_ON + 4) & Bit;
    Real  = VhRd (VH_PWR_REAL) & Bit;
    Ok    = (BOOLEAN)((Done != 0) && (Going == 0) && ((Real != 0) == On) && (((VhRd (VH_PWR_SET) & Bit) != 0) == On));
    Us    = (UINT32)(VhUs () - T0);
    if (Ok) {
      break;
    }

    VhDelay (2);
  } while (Us < MaxUs);

  Pwr = VhRd (P);
  VhLog (Ok ? VH_GREEN : VH_RED, "VH: decoder power, %a %a: %a after %u us (register %08x, votes of all %08x)", Name, On ? "on" : "off",
    Ok ? "done" : "NOT finished", Us, Pwr, VhRd (VH_PWR_ALL));
  return Ok;
}

/** TRUE = the MMUP runs exactly the program whose variables are known here. **/
STATIC
BOOLEAN
VhKnownMmup (
  VOID
  )
{
  return (BOOLEAN)((VhRd (VH_MMUP_SRAM + 0xE208) == 0x2B03C54C) && (VhRd (VH_MMUP_SRAM + 0xE33C) == 0xC54C15FD));
}

/** How many supply users the MMUP counts (its own variable).  -99 = unknown. **/
STATIC
INT32
VhSupplyUsers (
  VOID
  )
{
  INT32  n;

  if (!VhKnownMmup ()) {
    return -99;
  }

  n = (INT32)VhRd (VH_MMUP_SRAM + 0x21C5C);
  return ((n < -8) || (n > 8)) ? -99 : n;
}

/**
  Votes for the decoder supply.  The MMUP switches it on an interrupt and counts the users.  After a restart it counts from
  0 again while the votes are still there: our own vote has to be given again (another free bit if the first one only makes
  up for an old event), and the old vote of the crashed VCP will be subtracted although it was never added.  Then the count
  gets a reserve, so that it never reaches 0 and the supply is not taken away from the running decoder.
**/
STATIC
BOOLEAN
VhKeepSupply (
  IN BOOLEAN  Again
  )
{
  STATIC CONST UINT32  Try[] = { 1, 4 };
  UINT64               T0;
  UINT32               i, Us;
  INT32                n;

  n = 0;
  for (i = 0; i < ARRAY_SIZE (Try); i++) {
    T0 = VhUs ();
    while (((VhRd (VH_SUP_DONE) & Try[i]) == 0) && (VhUs () - T0 < 20000)) {
      VhDelay (5);
    }

    VhWr (VH_SUP_SET, Try[i]);
    VhSync ();
    mVh.SupBits |= Try[i];
    T0           = VhUs ();
    do {
      VhDelay (20);
      Us = (UINT32)(VhUs () - T0);
    } while ((((VhRd (VH_SUP_DONE) & Try[i]) == 0) || ((VhRd (VH_SUP_GOES_ON) & Try[i]) != 0)) && (Us < 100000));

    VhDelay (2000);                                          // the MMUP is still inside its interrupt routine
    n = VhSupplyUsers ();
    VhLog (((Us < 100000) && (n != 0)) ? VH_GREEN : VH_YELLOW, "VH: decoder supply voted on (bit %x): %a after %u us, votes %x, cut off %02x, users %d",
      Try[i], (Us < 100000) ? "done" : "NOT finished", Us, VhRd (VH_SUP_ALL), VhRd (VH_SUP_ISO), n);
    if ((Us >= 100000) || ((VhRd (VH_SUP_SET) & Try[i]) == 0)) {
      return FALSE;
    }

    if ((n == -99) || (n > 0)) {
      break;
    }
  }

  if (Again && (n != -99) && (n < 8) && ((VhRd (VH_SUP_ISO) & 0x70) == 0)) {
    VhWr (VH_MMUP_SRAM + 0x21C5C, 16);
    VhSync ();
    VhLog (VH_WHITE, "VH: MMUP supply count %d -> %d (the VCP's vote from before the crash is not in it)", n,
      (INT32)VhRd (VH_MMUP_SRAM + 0x21C5C));
  }

  return (BOOLEAN)((VhRd (VH_SUP_ISO) & 0x70) != 0x70);
}

/**
  Switches on the hardware that answers the decoder's bandwidth requests, only the half that belongs to the decoder supply.
  Android asks the MMUP for it, which also switches on the half of the display supply; that one could lower the display's
  voltage, so it stays off here.
**/
STATIC
VOID
VhBandwidthOn (
  VOID
  )
{
  if (mVh.BwOn) {
    return;
  }

  mVh.BwOld = VhRd (VH_BW_HW);
  VhWr (VH_BW_HW, 0x0290202B);                               // the two writes of the MMUP when Android asks for it
  VhWr (VH_BW_HW, 0x029000AB);
  VhSync ();
  mVh.BwOn = TRUE;
}

/**
  The CPU's votes for the decoder's clocks.  On: the main clock first; off: the other way round, as the firmware does it.
**/
STATIC
VOID
VhClocks (
  IN UINT32   Which,
  IN BOOLEAN  On
  )
{
  STATIC CONST UINT32  V[4][3] = { { VH_CLK_MAIN, 0x100, 0x80000000 }, { VH_CLK_FIRST, 0x098, 1 }, { VH_CLK_COMMON, 0x0A0, 1 },
                                   { VH_CLK_SECOND, 0x088, 1 } };
  UINT32               i, k, n, Late;

  Late = 0;
  for (n = 0; n < 4; n++) {
    i = On ? n : 3 - n;
    if ((Which & V[i][0]) == 0) {
      continue;
    }

    VhWr (VH_VOTER + V[i][1] + (On ? 0 : 4), V[i][2]);
    VhSync ();
    for (k = 0; (k < 5000) && ((VhRd (VH_VOTER + 0x2C00 + V[i][1] / 2) & V[i][2]) == 0); k++) {
      VhDelay (2);
    }

    if ((k >= 5000) || (((VhRd (VH_VOTER + V[i][1]) & V[i][2]) != 0) != On)) {
      Late |= V[i][0];
    }
  }

  mVh.ClkBits = On ? (mVh.ClkBits | Which) : (mVh.ClkBits & ~Which);
  VhLog ((Late == 0) ? VH_GREEN : VH_RED, "VH: decoder clocks %x %a by the CPU, not finished %x; main clock %08x running %u", Which,
    On ? "held" : "given back", Late, VhRd (VH_CLK_SEL), (VhRd (VH_CLK_RUNS) >> 20) & 1);
}

/** The decoder's main clock in MHz. **/
STATIC
UINT32
VhMhz (
  IN UINT32  Sel
  )
{
  STATIC CONST UINT16  Mhz[16] = { 26, 218, 136, 156, 182, 218, 242, 273, 312, 364, 416, 436, 546, 1050, 0, 0 };

  return Mhz[(Sel >> 24) & 15];
}

/** Clock, its source, the supply switch of the memories, and what the MMUP itself knows about the decoder supply. **/
STATIC
VOID
VhLevelState (
  IN CONST CHAR8  *Tag
  )
{
  UINT32  Sel, a, b;

  Sel = VhRd (VH_CLK_SEL);
  a   = VhKnownMmup () ? VhRd (VH_MMUP_SRAM + 0x2261C) : 0;
  b   = VhKnownMmup () ? VhRd (VH_MMUP_SRAM + 0x22634) : 0;
  VhLog (VH_WHITE, "clock %a: %u MHz (%08x) running %u, image PLL running %u set %08x, memory switch %x, MMUP: level %x, first change done %x, supply %x, switch %x",
    Tag, VhMhz (Sel), Sel, (VhRd (VH_CLK_RUNS) >> 20) & 1, (VhRd (VH_CLK_PLLS) >> 3) & 1, VhRd (VH_CLK_IMGPLL), VhRd (VH_MEM_SWITCH),
    a >> 24, b & 0xFF, (b >> 8) & 0xFF, (b >> 16) & 0xFF);
}

/**
  The CPU's vote for a clock level of the decoder, 0..5.  The vote hardware tells the MMUP, which sets voltage and clock and
  reports done.  FALSE = no answer, or a core has stopped itself.
**/
STATIC
BOOLEAN
VhClockLevel (
  IN UINT32  Level
  )
{
  UINT64   T0;
  UINT32   New, Old, Change, Us;
  BOOLEAN  Ok;

  New    = ((2U << Level) - 1) << 24;
  Old    = VhRd (VH_VOTER + 0x100) & VH_LEVEL_MASK;
  Change = Old ^ New;
  if (Change == 0) {
    return TRUE;
  }

  T0 = VhUs ();
  while (((VhRd (VH_VOTER + 0x2C80) & Change) == 0) && (VhUs () - T0 < 3000)) {       // an earlier change is still running
    VhDelay (5);
  }

  VhWr (VH_VOTER + ((New > Old) ? 0x100 : 0x104), Change);
  VhWr (VH_VOTER + 0x240, 1U << 11);                         // clock 11 of the vote hardware = decoder
  VhSync ();
  T0 = VhUs ();
  do {
    VhDelay (20);
    Us = (UINT32)(VhUs () - T0);
    Ok = (BOOLEAN)((VhRd (VH_VOTER + 0x2C80) & Change) == Change);
  } while (!Ok && (Us < 100000));

  VhDelay (1000);
  VhFwLog ();
  Ok = (BOOLEAN)(!VhCrashCheck () && Ok);
  VhLog (Ok ? VH_GREEN : VH_RED, "VH: decoder clock level %u voted by the CPU: %a after %u us, now %u MHz (votes %08x)", Level,
    Ok ? "done" : "NOT done", Us, VhMhz (VhRd (VH_CLK_SEL)), VhRd (VH_VOTER + 0x100));
  return Ok;
}

/**
  Before the big clips: lowest clock level, then the highest one, which stays voted for.  So the firmware's own requests (down
  and up again around every picture) change nothing while the speed is measured.
  When this does not work the clips run without clock requests, at the clock the bootloader left.
**/
STATIC
VOID
VhClockTest (
  VOID
  )
{
  BOOLEAN  Ok;

  VhStep (48, "ask the MMUP for the decoder's lowest clock, then for the highest");
  VhLevelState ("before");
  Ok = VhClockLevel (0);
  VhLevelState ("lowest");
  if (Ok) {
    Ok = VhClockLevel (5);
    VhLevelState ("highest");
  }

  if (Ok) {
    mVh.LevelSet = TRUE;
  } else {
    VhLog (VH_YELLOW, "VH: clock changes do not work here, the big clips run without them");
    VhWr (VH_VOTER + 0x104, VH_LEVEL_MASK);
    VhSync ();
    mVh.NoLevel = TRUE;
    mVh.Dead    = mVh.Crashed;
  }

  VhSave ();
}

/**
  Supply, then the three power domains, then the clocks, by the CPU's own votes; they stay on until the end of the test.
  That is the state in which the phone decoded its first two pictures.
  Again = a clip has failed before: the second line of defence comes in too, the bandwidth hardware.
  Full  = the MMUP has just been started.
**/
STATIC
VOID
VhKeepPower (
  IN BOOLEAN  Again,
  IN BOOLEAN  Full
  )
{
  STATIC CONST UINT32  Bits[3]  = { VH_PWR_COMMON, VH_PWR_FIRST, VH_PWR_SECOND };
  STATIC CONST CHAR8   *Name[3] = { "common part", "first half", "second half" };
  UINT32               i;
  BOOLEAN              Ok;

  VhStep (28, "the CPU keeps the decoder's power and clocks on");
  VhPwrState ("before");
  if (!mVh.BwOn) {                                           // without it the second power-on of a half never finishes (vcp11)
    VhBandwidthOn ();
    VhDelay (5000);
    VhLog (VH_WHITE, "VH: bandwidth hardware on: control %08x -> %08x", mVh.BwOld, VhRd (VH_BW_HW));
  }

  Ok = (BOOLEAN)((!Full && mVh.PwrHeld) || VhKeepSupply ((BOOLEAN)(Again && Full)));
  if (!Ok) {
    VhLog (VH_RED, "VH: no decoder supply, its power domains are left alone");
  }

  for (i = 0; (i < 3) && Ok; i++) {
    if (((VhRd (VH_PWR_SET) & VhRd (VH_PWR_REAL) & VhRd (VH_PWR_DONE)) & Bits[i]) == 0) {
      Ok = VhDomain (Bits[i], Name[i], TRUE, 50000);
    }
  }

  if (Ok) {
    VhClocks (VH_CLK_ALL, TRUE);
  }

  VhPwrState ("held");
  mVh.PwrHeld = Ok;
  VhLog (Ok ? VH_GREEN : VH_RED, "VH: decoder power %a", Ok ? "is held by the CPU, the firmware cannot switch it off any more" :
    "could not be held, the firmware switches it itself");
  VhFwLog ();
  VhSave ();
}

/** Takes the CPU's votes back: from here on the firmware switches everything itself.  KeepClk = clocks that stay held. **/
STATIC
VOID
VhReleasePower (
  IN UINT32  KeepClk
  )
{
  VhPwrState ("held");
  VhClocks (VH_CLK_ALL & ~KeepClk, FALSE);
  (VOID)VhDomain (VH_PWR_SECOND, "second half", FALSE, 50000);
  (VOID)VhDomain (VH_PWR_FIRST, "first half", FALSE, 50000);
  (VOID)VhDomain (VH_PWR_COMMON, "common part", FALSE, 50000);
  VhWr (VH_SUP_SET + 4, mVh.SupBits);
  VhSync ();
  mVh.SupBits = 0;
  mVh.PwrHeld = FALSE;
  VhDelay (20000);
  VhFwLog ();
  VhPwrState ("released");
  VhSave ();
}

#ifndef VH_WINDOWS

/** Everything that tells what the firmware is waiting for.  Every access is guarded; the most important lines first. **/
STATIC
VOID
VhDump (
  VOID
  )
{
  UINT32  i, v[4], h[4], m[4];

  VhCores ();
  for (i = 0; i < 12; i++) {                                 // where do they spend their time?
    v[i & 3] = VhRd (VH_CORE0 + VH_PC);
    h[i & 3] = VhRd (VH_CORE0 + VH_T1 + VH_PC);
    m[i & 3] = VhRd (VH_CORE1 + VH_PC);
    if ((i & 3) == 3) {
      VhLog (VH_WHITE, "pc samples: VCP %x %x %x %x | thread 1 %x %x %x %x | MMUP %x %x %x %x", v[0], v[1], v[2], v[3], h[0],
        h[1], h[2], h[3], m[0], m[1], m[2], m[3]);
    }

    VhDelay (400);
  }

  VhStack ("stk.vcp0", VH_CORE0 + VH_SP, FALSE);
  VhStack ("stk.vcp1", VH_CORE0 + VH_T1 + VH_SP, FALSE);
  VhStack ("stk.mmup", VH_CORE1 + VH_SP, TRUE);
  VhSave ();
  VhWords ("req.vcp ", 0x31A0A020ULL, 8);                    // 26M / infra / mainpll requests and acknowledges
  VhWords ("req.mmup", 0x31A0D020ULL, 8);
  VhWords ("mminfra ", VH_MMINFRA, 20);                      // +0 state, +4 set, +8 clear, +0x44 on
  VhWords ("mtcmos  ", 0x31B50000ULL, 64);                   // +1C/20/24 decoder domains, +84/88/8C bus, +C0 supply isolation
  VhWords ("vote.ap ", 0x31B00200ULL, 18);                   // power / voltage votes of the CPU
  VhWords ("vote.sta", 0x31B01400ULL, 40);                   // done / enabled, +48C / +490 decoder supply on / off is pending
  VhWords ("vote.int", 0x31B01500ULL, 4);
  VhWords ("vote.adr", 0x31B01600ULL, 128);                  // clock address table (0x31B01700 = decoder clock)
  VhWords ("rail.ack", 0x31B05500ULL, 8);
  VhWords ("mmpc.bus", 0x31B50100ULL, 64);                   // +70 bus protection wanted, +B0 ready
  VhSave ();
  VhWords ("clk.main", VH_CLK_SEL, 4);
  VhWords ("clk.runs", VH_CLK_RUNS & ~0xFULL, 8);
  VhLevelState ("dump");
  VhWords ("vote.clk", VH_VOTER + 0x080, 40);                // the CPU's votes: +08 second, +18 first, +20 common, +80 main clock
  VhSave ();
  VhWords ("pmif    ", 0x31A04160ULL, 8);                    // PMIC request
  VhWords ("hwsem   ", 0x31A04000ULL, 8);
  VhSave ();
  VhWords ("mmpc.src", 0x31B51000ULL, 56);                   // what the power controller asks the rest of the chip for
  VhSave ();
  VhWords ("bw.hw   ", VH_BW_HW, 8);
  VhWords ("bw.hw5E0", VH_BW_HW + 0x5E0, 16);
  VhWords ("bw.hw840", VH_BW_HW + 0x840, 8);
  VhWords ("bw.hw980", VH_BW_HW + 0x980, 96);                // totals, then what arrived from every hardware user
  VhSave ();
}

#endif

#ifndef VH_WINDOWS                                           // starting the cores: UEFI only

/** Loads one image of the vcp partition container.  Img = whole container.  Returns NULL when not found. **/
STATIC
CONST UINT8 *
VhFindImage (
  IN  CONST UINT8  *Img,
  IN  UINT32       ImgLen,
  IN  CONST CHAR8  *Name,
  OUT UINT32       *Len
  )
{
  UINT32  O, S, H, A, i, Next;

  O = 0;
  while ((UINT64)O + 0x200 <= ImgLen) {
    if ((VhG32 (Img + O) != 0x58881688) || (VhG32 (Img + O + 48) != 0x58891689)) {
      break;
    }

    S = VhG32 (Img + O + 4);
    H = VhG32 (Img + O + 52);
    A = VhG32 (Img + O + 68);
    if ((H != 0x200) || (S > ImgLen) || ((UINT64)O + H + S > ImgLen)) {
      break;
    }

    if ((A == 0) || ((A & (A - 1)) != 0) || (A > 0x1000)) {
      A = 16;
    }

    for (i = 0; (i < 32) && (Name[i] != 0) && (Img[O + 8 + i] == (UINT8)Name[i]); i++) {
    }

    if ((Name[i] == 0) && (Img[O + 8 + i] == 0)) {
      *Len = S;
      return Img + O + H;
    }

    Next = (O + H + S + A - 1) & ~(A - 1);
    if (Next <= O) {
      break;
    }

    O = Next;
  }

  return NULL;
}

/** Does this container hold the firmware whose loaders are in SRAM now? **/
STATIC
BOOLEAN
VhImageMatches (
  IN CONST UINT8  *Img,
  IN UINT32       ImgLen
  )
{
  CONST UINT8  *P;
  UINT32       Len, i, Bad, Shown, Sram, Part;

  P = VhFindImage (Img, ImgLen, "tinysys-vcp-RV55_A", &Len);
  if ((P == NULL) || (Len < 0x2000)) {
    return FALSE;
  }

  Bad   = 0;
  Shown = 0;
  for (i = 0x20; i < 0x2000; i += 4) {                       // the first 0x20 bytes are the header the bootloader filled in
    Sram = VhRd (VH_SRAM + i);
    Part = VhG32 (P + i);
    if (Sram != Part) {
      Bad++;
      if (Shown < 8) {                                       // these extra words are also bootloader-filled; print them so we learn them
        VhLog (VH_GREY, "VH: loader word +%x: SRAM %08x partition %08x", i, Sram, Part);
        Shown++;
      }
    }
  }

  // A different firmware differs in hundreds of words; a handful are the bootloader's own patched fields (entry, stack, build id).
  VhLog ((Bad <= VH_LOADER_SLACK) ? VH_GREEN : VH_RED, "VH: VCP loader in SRAM vs partition: %u of %u words differ (allow <= %u)",
    Bad, (0x2000 - 0x20) / 4, (UINT32)VH_LOADER_SLACK);
  return (BOOLEAN)(Bad <= VH_LOADER_SLACK);
}

/** Second attempt only: copies the images of the phone's vcp partition to the addresses that the SRAM headers name.
    The block VH_FW_LO..HI is already reserved by the caller. **/
STATIC
BOOLEAN
VhLoadFirmware (
  IN CONST UINT8  *Img,
  IN UINT32       ImgLen
  )
{
  STATIC CONST CHAR8 *CONST  Sn[2] = { "tinysys-vcp-RV55_A", "tinysys-mmup-RV33_A" };
  STATIC CONST CHAR8 *CONST  Dn[2] = { "tinysys-vcp-RV55_A_dram", "tinysys-mmup-RV33_A_dram" };
  UINT32       c, i, k, SLen, DLen, h[8];
  CONST UINT8  *S, *D;
  UINT64       To[3];

  for (c = 0; c < 2; c++) {
    for (i = 0; i < 8; i++) {
      h[i] = VhRd (VH_SRAM + ((c == 0) ? 0 : 0x2D000) + 4 * i);
    }

    S = VhFindImage (Img, ImgLen, Sn[c], &SLen);
    D = VhFindImage (Img, ImgLen, Dn[c], &DLen);
    if ((S == NULL) || (D == NULL) || (SLen != h[4]) || (DLen != h[6])) {
      VhLog (VH_RED, "VH: images missing or sizes differ (%u/%u, %u/%u)", (S == NULL) ? 0 : SLen, h[4], (D == NULL) ? 0 : DLen,
        h[6]);
      return FALSE;
    }

    To[0] = VhUnpack (h[1]);
    To[1] = VhUnpack (h[5]);
    To[2] = VhUnpack (h[7]);
    for (k = 0; k < 3; k++) {
      if ((To[k] < VH_FW_LO) || (To[k] + ((k == 0) ? SLen : DLen) > VH_FW_HI)) {
        VhLog (VH_RED, "VH: target %lx is outside the reserved block", To[k]);
        return FALSE;
      }

      CopyMem (VhPtr (To[k]), (k == 0) ? S : D, (k == 0) ? SLen : DLen);
    }

    VhLog (VH_WHITE, "VH: %a image %x -> %lx, dram part %x -> %lx and %lx", (c == 0) ? "VCP" : "MMUP", SLen, To[0], DLen,
      To[1], To[2]);
  }

  VhSync ();
  return TRUE;
}

/** Share of the words the core has copied from DRAM into its SRAM that are correct (percent). **/
STATIC
UINT32
VhCopyCheck (
  IN UINT32       Core,
  IN CONST UINT8  *Img,
  IN UINT32       ImgLen
  )
{
  CONST UINT8  *P;
  UINT32       Len, i, Ok, N;
  UINT64       B;

  P = (Img == NULL) ? NULL : VhFindImage (Img, ImgLen, (Core == 0) ? "tinysys-vcp-RV55_A" : "tinysys-mmup-RV33_A", &Len);
  if ((P == NULL) || (Len < 0x12000)) {
    return 0;
  }

  B  = VH_SRAM + ((Core == 0) ? 0 : 0x2D000);
  Ok = 0;
  N  = 0;
  for (i = 0x2000; i < 0x12000; i += 64) {                   // code only (data changes while the core runs)
    N++;
    if (VhRd (B + i) == VhG32 (P + i)) {
      Ok++;
    }
  }

  return Ok * 100 / N;
}

/** A core did not start: what did it fetch, how are its address windows set, did the address unit record a fault? **/
STATIC
VOID
VhFetchReport (
  IN UINT32       Core,
  IN CONST UINT8  *Img,
  IN UINT32       ImgLen
  )
{
  STATIC CONST UINT32  At[2][3] = { { 0x2000, 0x5AB0, 0xE100 }, { 0x2000, 0x4E50, 0x15180 } };
  CONST UINT8          *P;
  UINT32               Len, i, k, N, Zero, Ones, Right, v[4], w[4];
  UINT64               B, R, Out[3];

  VhCores ();
  Len  = 0;
  P    = (Img == NULL) ? NULL : VhFindImage (Img, ImgLen, (Core == 0) ? "tinysys-vcp-RV55_A" : "tinysys-mmup-RV33_A", &Len);
  B    = VH_SRAM + ((Core == 0) ? 0 : 0x2D000);
  Zero = Ones = Right = N = 0;
  for (i = 0x2000; i < 0x18000; i += 64) {
    k     = VhRd (B + i);
    N    += 1;
    Zero += (k == 0) ? 1 : 0;
    Ones += (k == 0xFFFFFFFF) ? 1 : 0;
    if ((P != NULL) && (i + 4 <= Len) && (k == VhG32 (P + i))) {
      Right++;
    }
  }

  VhLog (VH_YELLOW, "VH: program the %a fetched: %u of %u samples right, %u zero, %u all ones", (Core == 0) ? "VCP" : "MMUP",
    Right, N, Zero, Ones);
  for (i = 0; i < 3; i++) {
    for (k = 0; k < 4; k++) {
      v[k] = VhRd (B + At[Core][i] + 4 * k);
      w[k] = ((P != NULL) && (At[Core][i] + 16 <= Len)) ? VhG32 (P + At[Core][i] + 4 * k) : 0;
    }

    VhLog (VH_GREY, "fetch   +%05x SRAM %08x %08x %08x %08x, file %08x %08x %08x %08x", At[Core][i], v[0], v[1], v[2], v[3], w[0],
      w[1], w[2], w[3]);
  }

  VhWords ("header  ", B, 24);
  VhWords ("window  ", VH_SECCFG + 0x490, 16);
  VhWords ("seccfg  ", VH_SECCFG, 32);
  VhWords ("secrel  ", VH_SECCFG + 0x80, 24);
  VhWords ("secattr ", VH_SECCFG + 0x1D0, 8);
  VhWords ("rstctl  ", VH_RSTCTL, 16);
  ZeroMem (Out, sizeof (Out));
  R = VhMap (VH_MAP_FAULT, Out);
  VhLog ((R == 4) ? VH_RED : VH_WHITE, "VH: address unit: fault record %lx, address %lx, target %lx, stream %lx", R, Out[0], Out[1],
    Out[2]);
  VhSave ();
}

/**
  Two mode registers of the multimedia address unit.  Android's driver sets them before it asks for the secure table.  As far
  as known they only change how fast it works, so the first attempt leaves them as the bootloader did (the display uses the
  same unit); the second attempt does it like Android.
**/
STATIC
VOID
VhUnitMode (
  IN BOOLEAN  Set
  )
{
  UINT32  M, H;

  M = VhRd (VH_UNIT_MODE);
  H = VhRd (VH_UNIT_MODE + 0x204);
  VhLog (VH_WHITE, "VH: address unit modes %08x, hints %08x (Android 001C0805, 028100E2)", M, H);
  if (Set && ((M | H) != 0)) {
    VhWr (VH_UNIT_MODE, M | 0x001C0805);
    VhWr (VH_UNIT_MODE + 0x204, (H & ~0x1F0U) | 0xE2);
    VhSync ();
    VhLog (VH_WHITE, "VH: now modes %08x, hints %08x", VhRd (VH_UNIT_MODE), VhRd (VH_UNIT_MODE + 0x204));
  }
}

/**
  Asks the secure firmware to switch on its half of the multimedia address unit (see the top of this file).
  It refuses when it thinks the multimedia bus is off, and it answers the same number (2) when the table is on already.
**/
STATIC
BOOLEAN
VhMapOn (
  VOID
  )
{
  UINT64  R, G;
  UINT32  Flag, On, Try;

  for (Try = 0; Try < 2; Try++) {
    Flag = VhRd (VH_BUS_FLAG);
    On   = VhRd (VH_MMINFRA + 0x44);
    VhLog (VH_WHITE, "VH: multimedia bus: flags %08x %08x, on %x, votes %08x, hardware votes %08x", Flag, VhRd (VH_BUS_FLAG + 4), On,
      VhRd (VH_MMINFRA), VhRd (VH_MMINFRA + 0x30));
    R = VhMap (VH_MAP_ON, NULL);
    if (R == 0) {
      VhLog (VH_GREEN, "VH: the secure firmware switched its address table on");
      mVh.MapOn = TRUE;
      return TRUE;
    }

    G = VhMap (VH_MAP_GET, NULL);
    if (G == 0) {
      (VOID)VhMap (VH_MAP_PUT, NULL);
      VhLog (VH_YELLOW, "VH: address table call answered %lx, the bus is usable: the table is on already, or its setup failed", R);
      mVh.MapOn = TRUE;
      return TRUE;
    }

    VhLog (VH_RED, "VH: address table call answered %lx, bus request %lx", R, G);
    if ((Try != 0) || ((On & 1) == 0) || ((Flag & 1) != 0)) {
      break;
    }

    VhWr (VH_BUS_FLAG, Flag | 1);                            // the bus is on, only the copy of that flag is missing
  }

  return FALSE;
}

/** Holds the VCP in reset.  FALSE = refused, it may still run. **/
STATIC
BOOLEAN
VhStop (
  VOID
  )
{
  UINT64  A;

  A = VhSmc (VH_OP_VCP_SET, 1);
  if (A != 0) {
    VhLog (VH_YELLOW, "VH: VCP reset call answered %lx, trying the forced one", A);
    A = VhSmc (VH_OP_VCP_SET, 0);
  }

  VhDelay (20000);                                           // a decoder job that is still running ends in this time
  if (A != 0) {
    VhLog (VH_RED, "VH: VCP reset call refused (%lx)", A);
    return FALSE;
  }

  return TRUE;
}

/**
  Holds an MMUP in reset that did NOT start or that has stopped itself (mark 34).  A running one is never stopped (Android
  does not do that either).  The secure firmware allows the reset when the core's register 5 is 0 or 34; the reset call
  itself leaves a 1 there.
**/
STATIC
BOOLEAN
VhMmupReset (
  VOID
  )
{
  UINT64  R;

  VhWr (VH_CORE1 + VH_GPR (5), 0);
  VhSync ();
  R = VhSmc (VH_OP_MMUP_SET, 1);
  VhWr (VH_CORE1 + VH_GPR (5), 0);
  if (R != 0) {
    VhLog (VH_RED, "VH: MMUP reset call refused (%lx)", R);
    return FALSE;
  }

  mVh.MmupOn = FALSE;
  return TRUE;
}

/**
  Both cores mark in their SRAM that they sleep.  When a core that has started once comes out of reset and finds that mark,
  it does not start: it wakes up and waits for the other core.  Before a restart the mark is therefore cleared.  Its place is
  taken from the core's own first instructions (auipc t0 / lw t0), so it also fits another firmware build.
**/
STATIC
VOID
VhForgetSleep (
  IN UINT32  Core
  )
{
  UINT64  B;
  UINT8   Code[48];
  UINT32  i, w1, w2, At, Old;

  if ((VhRd ((Core == 0) ? VH_COLD1 : VH_COLD0) & 2) == 0) {
    return;                                                  // never started: it does not look at the mark
  }

  B = VH_SRAM + ((Core == 0) ? 0 : 0x2D000);
  for (i = 0; i < sizeof (Code); i += 4) {
    VhP32 (Code + i, VhRd (B + 0x80 + i));
  }

  for (i = 0; i + 8 <= sizeof (Code); i += 2) {
    w1 = VhG32 (Code + i);
    w2 = VhG32 (Code + i + 4);
    if (((w1 & 0xFFF) != 0x297) || ((w2 & 0xFFFFF) != 0x2A283)) {
      continue;
    }

    At = 0x80 + i + (w1 & 0xFFFFF000U) + (w2 >> 20) - (((w2 >> 31) != 0) ? 0x1000U : 0);
    if ((At < 0x2000) || (At >= ((Core == 0) ? 0x2D000U : 0x33000U)) || ((At & 3) != 0)) {
      break;
    }

    Old = VhRd (B + At);
    if (Old != 0) {
      VhWr (B + At, 0);
      VhSync ();
    }

    VhLog (VH_WHITE, "VH: %a sleep mark at %05x: %x%a", (Core == 0) ? "VCP" : "MMUP", At, Old, (Old == 0) ? "" :
      (VhRd (B + At) == 0) ? ", cleared" : ", could NOT be cleared");
    return;
  }

  VhLog (VH_YELLOW, "VH: %a sleep mark not found, the restart may fail", (Core == 0) ? "VCP" : "MMUP");
}

/** Core 1 = MMUP (first), core 0 = VCP. **/
STATIC
BOOLEAN
VhStart (
  IN UINT32  Core
  )
{
  UINT64  B, T0;
  UINT32  Bit;

  B   = (Core == 0) ? VH_CORE0 : VH_CORE1;
  Bit = (Core == 0) ? 2 : 1;
  VhWr (B + VH_GPR (1), VhPack (mVh.Area));
  VhWr (B + VH_GPR (2), VH_AREA_SIZE);
  VhWr (B + VH_GPR (3), VhPack (mVh.Area + ((Core == 0) ? 0x20D000 : 0x8D000)));
  if (Core == 1) {
    //
    // Once it runs, the MMUP switches the multimedia bus off when nobody votes for it.  The display needs that bus, so
    // the host votes first (as the Android kernel does) and keeps its vote.
    //
    VhWr (VH_MMINFRA + 4, VH_MMINFRA_AP);
  }

  VhForgetSleep (Core);
  VhSync ();
  T0 = VhUs ();
  if (VhSmc ((Core == 0) ? VH_OP_VCP_REL : VH_OP_MMUP_REL, 1) != 0) {
    VhLog (VH_RED, "VH: release call refused");
    mVh.Dead = TRUE;
    return FALSE;
  }

  if (Core == 1) {
    mVh.MmupOn = TRUE;
    mVh.Tries++;
  }

  while (((mVh.ReadyMask & Bit) == 0) && (VhUs () - T0 < 1000000)) {
    (VOID)VhPoll ();
    if (((mVh.ReadyMask & Bit) == 0) && VhCrashCheck ()) {
      break;
    }

    VhDelay (10);
  }

  VhLog (((mVh.ReadyMask & Bit) != 0) ? VH_GREEN : VH_RED, "VH: %a %a after %u us", (Core == 0) ? "VCP" : "MMUP",
    ((mVh.ReadyMask & Bit) != 0) ? "is READY" : "did not report ready", (UINT32)(VhUs () - T0));
  if ((mVh.ReadyMask & Bit) == 0) {
    mVh.Dead = TRUE;
    VhSave ();
    VhDelay (50000);
    VhFwLog ();                                              // its own words about what stopped it
    return FALSE;
  }

  if (Core == 1) {
    T0 = VhUs ();
    while (((VhRd (VH_MMINFRA) & VH_MMINFRA_AP) == 0 || (VhRd (VH_MMINFRA + 0x44) & 1) == 0) && (VhUs () - T0 < 100000)) {
      VhDelay (10);
    }

    VhLog (((VhRd (VH_MMINFRA) & VH_MMINFRA_AP) != 0) ? VH_GREEN : VH_RED, "VH: multimedia bus kept on: votes %08x, on %x",
      VhRd (VH_MMINFRA), VhRd (VH_MMINFRA + 0x44));
    VhStep (24, "MMUP runs, multimedia bus voted on");
  }

  return TRUE;
}

/** Registers, mailboxes and shared data as the firmware expects them at a start. **/
STATIC
VOID
VhClean (
  IN BOOLEAN  Both
  )
{
  UINT32  m;

  if (Both) {
    mVh.LogPos  = 0;
    mVh.LineLen = 0;
    VhWr (VH_LOG_W, 0);                                      // the firmware sets this up again
    VhWr (VH_CORE1 + VH_GPR (5), 0);                         // old assert marks
  }

  mVh.Crashed = FALSE;
  mVh.Vsi     = NULL;
  VhWr (VH_CORE0 + VH_GPR (5), 0);
  VhWr (VH_CORE0 + VH_GPR (6), 0);
  for (m = 0; m < (Both ? 5U : 3U); m++) {
    VhWr (VH_MB (m) + VH_MB_RCV, 0xFFFFFFFF);
  }

  if (Both) {
    ZeroMem (VhPtr (mVh.Area), VH_AREA_SIZE);
  } else {
    ZeroMem (VhPtr (mVh.Area + 0x2000), 0x79000);            // the decoder's share only; the MMUP uses the rest
  }
}

#endif

/** Requests that may wait at the same time, per memory port.  Only while the CPU holds power and clocks. **/
STATIC
VOID
VhLimits (
  OUT UINT32  *V
  )
{
  UINT32  i;

  for (i = 0; i < 16; i++) {
    V[i] = VhRd (((i < 8) ? VH_LARB_FIRST : VH_LARB_SECOND - 32) + 0x200 + 4 * i);
  }
}

STATIC
VOID
VhLimitsLog (
  IN CONST CHAR8   *When,
  IN CONST UINT32  *V
  )
{
  VhLog (VH_WHITE, "VH: memory ports, requests at the same time (%a): first half %u %u %u %u %u %u %u %u, second half %u %u %u %u %u %u %u %u",
    When, V[0] & 127, V[1] & 127, V[2] & 127, V[3] & 127, V[4] & 127, V[5] & 127, V[6] & 127, V[7] & 127, V[8] & 127, V[9] & 127,
    V[10] & 127, V[11] & 127, V[12] & 127, V[13] & 127, V[14] & 127, V[15] & 127);
}

#ifndef VH_WINDOWS

/**
  Tells the VCP the bandwidth rules (IPI 11, mailbox 1), as Android does after every start of the VCP.  Without them every
  memory port of the decoder stays at one request at a time.  Block at Area + 0: +0 log, +4 rules, +0xC wanted, +0x10 done.
**/
STATIC
VOID
VhRules (
  VOID
  )
{
  UINT8   *B;
  UINT64  T0;
  UINT32  V[16];

  VhStep (29, "tell the VCP the bandwidth rules");
  mVh.RulesOn = FALSE;
  if (mVh.PwrHeld) {
    VhLimits (V);
    VhLimitsLog ("before", V);
    VhSave ();
  }

  B = VhPtr (mVh.Area);
  ZeroMem (B, 0x100);
  VhP32 (B + 4, VH_RULES);
  VhP32 (B + 0xC, 1);
  VhSync ();
  if ((VhRd (VH_MB (1) + VH_MB_SET) & 1) != 0) {
    VhLog (VH_YELLOW, "VH: mailbox 1 is busy, bandwidth rules not sent");
    return;
  }

  VhWr (VH_MB (1), (UINT32)(mVh.Area >> 32) << 16);          // function 0 = start
  VhWr (VH_MB (1) + 4, (UINT32)mVh.Area);
  VhSync ();
  VhWr (VH_MB (1) + VH_MB_SET, 1);
  T0 = VhUs ();
  do {
    (VOID)VhPoll ();
    VhDelay (20);
    VhSync ();
    mVh.RulesOn = (BOOLEAN)((VhG32 (B + 0x10) & 1) != 0);
  } while (!mVh.RulesOn && !mVh.Crashed && (VhUs () - T0 < 500000));

  VhLog (mVh.RulesOn ? VH_GREEN : VH_RED, "VH: bandwidth rules %05x %a after %u us", VH_RULES, mVh.RulesOn ? "taken by the VCP" :
    "NOT answered", (UINT32)(VhUs () - T0));
  VhDelay (2000);
  VhFwLog ();
  VhSave ();
}

/** First start: both cores.  After a failed clip: only the VCP while the MMUP still runs, both when it has stopped too (a
    crash of the VCP stops the MMUP as well: seen on the phone with vcp10).
    Img = the phone's vcp partition for the comparison, may be NULL. **/
STATIC
BOOLEAN
VhBoot (
  IN CONST UINT8  *Img,
  IN UINT32       ImgLen
  )
{
  UINT32   i, h[8];
  BOOLEAN  First, Full;

  First = (BOOLEAN)!mVh.MmupOn;
  Full  = (BOOLEAN)(First || (VhRd (VH_CORE1 + VH_GPR (5)) == 0x34));
  if (mVh.PwrHeld) {
    mVh.Failed = TRUE;                                       // holding power and clocks was not enough
  }

  if (First) {
    VhStep (12, "ask the secure firmware to switch on its address table");
    VhUnitMode (FALSE);
    (VOID)VhMapOn ();
  }

  VhStep (20, First ? "reset both cores" : Full ? "reset both cores, the MMUP has stopped too" : "reset the VCP, the MMUP keeps running");
  mVh.Dead      = TRUE;                                      // until it has started
  mVh.ReadyMask = Full ? 0 : 1;
  if (!VhStop () || (Full && !VhMmupReset ())) {
    return FALSE;
  }

  if (Full && (mVh.SupBits != 0)) {                          // the new MMUP counts from 0: our supply votes come again after its start
    VhWr (VH_SUP_SET + 4, mVh.SupBits);
    VhSync ();
    mVh.SupBits = 0;
  }

  if (Full) {                                                // it also starts with "no level yet": the first change comes again
    VhWr (VH_VOTER + 0x104, VH_LEVEL_MASK);
    VhSync ();
    mVh.LevelSet = FALSE;
  }

  mVh.Boots++;
  VhClean (Full);
  if (Full) {
    for (i = 0; i < 8; i++) {
      h[i] = VhRd (VH_SRAM + 0x2D000 + 4 * i);
    }

    VhLog (VH_CYAN, "VH: header MMUP %08x %08x %08x %08x %08x %08x %08x %08x", h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7]);
    VhStep (22, "release MMUP");
    if (!VhStart (1)) {
      VhFetchReport (1, Img, ImgLen);
      if (!First) {
        return FALSE;
      }

      VhStep (25, "second attempt: MMUP reset, unit modes and address table like Android, program also at the plain address");
      if (!VhMmupReset ()) {
        return FALSE;
      }

      VhClean (TRUE);
      mVh.MapOn = FALSE;
      VhUnitMode (TRUE);
      (VOID)VhMapOn ();
      (VOID)VhPlaceFirmware ();
      VhStep (26, "release MMUP again");
      if (!VhStart (1)) {
        VhFetchReport (1, Img, ImgLen);
        return FALSE;
      }
    }

    VhDelay (5000);
    VhFwLog ();
    if (Img != NULL) {
      VhLog (VH_CYAN, "VH: code the MMUP fetched from DRAM: %u%% correct", VhCopyCheck (1, Img, ImgLen));
    }
  }

  if (First) {                                               // before anything of the decoder is switched on
    VhWords ("mtcmos  ", 0x31B50000ULL, 64);
    VhWords ("vote.sta", 0x31B01400ULL, 40);
  }

  VhStep (23, "release VCP");
  if (!VhStart (0)) {
    VhFetchReport (0, Img, ImgLen);
    return FALSE;
  }

  VhDelay (10000);
  VhFwLog ();
  if (Img != NULL) {
    VhLog (VH_CYAN, "VH: code the VCP fetched from DRAM: %u%% correct", VhCopyCheck (0, Img, ImgLen));
  }

  VhCores ();
  VhSave ();
  VhKeepPower ((BOOLEAN)(mVh.Boots > 1), Full);
  mVh.Dead = FALSE;
  VhRules ();
  if (mVh.Crashed) {
    mVh.Dead = TRUE;
    return FALSE;
  }

  return TRUE;
}

#endif

STATIC
INT32
VhSetParam (
  IN UINT32  Id,
  IN UINT32  Value
  )
{
  VH_MSG  M;

  VhMsgInit (&M, 1, 64, 0xA004);
  VhP32 (M.B + 16, Id);
  VhP32 (M.B + 24, Value);
  if (!VhSend (&M)) {
    return -1;
  }

  return VhWait (0xB004, 500);
}

STATIC
BOOLEAN
VhOpen (
  IN UINT32  Codec
  )
{
  VH_MSG  M;
  INT32   r;
  UINT32  View;

  mVh.Codec      = Codec;
  mVh.Inst0      = 0x22220000;
  mVh.Inst1      = 0x11110000;
  mVh.Vsi        = NULL;
  mVh.PutFrames  = 0;
  mVh.AllocCnt   = 0;
  mVh.AllocBytes = 0;
  VhMsgInit (&M, 1, 24, 0xA000);
  if (!VhSend (&M)) {
    return FALSE;
  }

  r = VhWait (0xB000, 1000);
  if (r != 0) {
    VhLog (VH_RED, "VH: decoder instance refused, status %d", r);
    return FALSE;
  }

  mVh.Inst0 = VhG32 (mVh.Last.B + 24);
  mVh.Inst1 = VhG32 (mVh.Last.B + 28);
  View      = (mVh.Inst0 & 0x0FFFFFFF) - ((UINT32)(mVh.Area + 0x3000) & 0x0FFFFFFF);
  if (View > 0x78000 - sizeof (VH_VSI)) {
    VhLog (VH_RED, "VH: unexpected instance handle %08x%08x", mVh.Inst1, mVh.Inst0);
    return FALSE;
  }

  mVh.Vsi = (VH_VSI *)(VOID *)VhPtr (mVh.Area + 0x3000 + View);
  return TRUE;
}

STATIC
VOID
VhClose (
  VOID
  )
{
  VH_MSG  M;

  if (mVh.Vsi != NULL) {
    VhMsgInit (&M, 1, 16, 0xA002);
    if (VhSend (&M)) {
      (VOID)VhWait (0xB002, 1000);
    }

    mVh.Vsi = NULL;
  }
}

/** Reset message.  Type 0 = forget everything and return all buffers, 1 = show the pictures that still wait. **/
STATIC
INT32
VhReset (
  IN UINT32  Type
  )
{
  VH_MSG  M;

  VhMsgInit (&M, 1, 24, 0xA003);
  VhP32 (M.B + 16, Type);
  if (!VhSend (&M)) {
    return -1;
  }

  return VhWait (0xB003, 2000);
}

/** Starts one frame; returns after the entropy stage (the pixel stage continues in the background). **/
STATIC
INT32
VhStartFrameTs (
  IN UINT64  Bs,
  IN UINT32  Size,
  IN UINT32  BufLen,
  IN UINT32  Frame,
  IN UINT32  Fb,
  IN UINT64  Y,
  IN UINT64  C,
  IN UINT64  Ts
  )
{
  VH_MSG       M;
  VH_DEC_INFO  *D;

  D           = &mVh.Vsi->Dec;
  D->BsVa     = 0x5555000000001000ULL + 0x1000ULL * Frame;
  D->BsDma    = Bs;
  D->BsNonAcp = Bs;
  D->FbDma[0] = Y;
  D->FbDma[1] = C;
  D->FbVa     = (Y == 0) ? 0 : (0x6666000000000010ULL + 0x1000ULL * Fb);     // the low word must not be zero
  D->Index    = (Y == 0) ? 0xFF : Fb;
  D->Ts       = Ts;
  mVh.Vsi->GenFd   = -1;
  mVh.Vsi->GenSize = 0;
  VhSync ();
  VhMsgInit (&M, 1, 40, 0xA001);
  VhP32 (M.B + 16, Size);
  VhP32 (M.B + 20, BufLen);
  if (!VhSend (&M)) {
    return -1;
  }

  return VhWait (0xB001, 1500);
}

STATIC INT32
VhStartFrame (UINT64 Bs, UINT32 Size, UINT32 BufLen, UINT32 Frame, UINT32 Fb, UINT64 Y, UINT64 C)
{
  return VhStartFrameTs (Bs, Size, BufLen, Frame, Fb, Y, C, 1000 + (UINT64)Frame);
}

//
// Hash of the visible part of a decoded frame.  Format MM21: luma tiles 16 x 32, chroma (CbCr interleaved) tiles
// 16 bytes x 16 rows, tiles in raster order.  Ofs = byte position of (x, y) for a plane with tile height Th.
//
STATIC UINT64
VhTile (UINT32 X, UINT32 Y, UINT32 Stride, UINT32 Th)
{
  return (UINT64)(Y / Th) * Stride * Th + (UINT64)(X / 16) * 16 * Th + (Y % Th) * 16 + (X % 16);
}

STATIC
UINT64
VhHashPlane (
  IN CONST UINT8  *P,
  IN UINT32       W,
  IN UINT32       H,
  IN UINT32       Stride,
  IN UINT32       Th
  )
{
  UINT64  h;
  UINT32  x, y;

  h = 0x9E3779B97F4A7C15ULL;
  for (y = 0; y < H; y++) {
    for (x = 0; x + 16 <= W; x += 16) {
      CONST UINT64  *Q = (CONST UINT64 *)(CONST VOID *)(P + VhTile (x, y, Stride, Th));

      h  = (h ^ Q[0]) * 0xFF51AFD7ED558CCDULL;
      h ^= h >> 32;
      h  = (h ^ Q[1]) * 0xC4CEB9FE1A85EC53ULL;
      h ^= h >> 29;
    }
  }

  return h;
}

#ifdef VH_CLIP_TEST                                          // the clip test of vcp5 .. vcp13

typedef struct {
  UINT32    Frames;                              // frames started without error
  UINT32    Shown;                               // frames the firmware released for display
  UINT32    Checked, Right;                      // compared with the PC decoder / identical
  UINT32    EntropyUsAvg, EntropyUsMax;
  UINT32    TotalUs;                             // first start .. last frame out
  UINT32    Fps10;                               // frames per second * 10
  UINT32    FreqHint;
  INT32     Error;
  UINT64    ShowY, ShowC;                        // one finished frame (valid until VhFreeAll); BadFrame: a wrong one
  UINT32    BadFrame;                            // 0xFFFFFFFF = none
  UINT32    BufW, BufH, SizeY, SizeC;
} VH_RESULT;

#define VH_LAY_TWO   2
#define VH_LAY_ONE   1
#define VH_GUARD     0x100000U                               // guard area behind every picture buffer
#define VH_GUARD_W   0x5AC3967E5AC3967EULL

/** Picture buffer with a pattern behind it: shows whether the hardware writes past the end. **/
STATIC
UINT64
VhPicBuf (
  IN UINT64  Size
  )
{
  UINT64           B;
  volatile UINT64  *G;
  UINT32           i;

  Size = (Size + 0xFFFFF) & ~0xFFFFFULL;
  B    = VhAlloc (Size + VH_GUARD, FALSE);
  if (B != 0) {
    G = (volatile UINT64 *)VhPtr (B + Size);
    for (i = 0; i < VH_GUARD / 8; i++) {
      G[i] = VH_GUARD_W;
    }

    WriteBackInvalidateDataCacheRange ((VOID *)VhPtr (B + Size), VH_GUARD);      // into memory, the decoder sees no cache
  }

  return B;
}

/** Bytes changed behind a picture buffer (counted in steps of 8). **/
STATIC
UINT32
VhPicGuard (
  IN UINT64  B,
  IN UINT64  Size
  )
{
  volatile UINT64  *G;
  UINT32           i, Bad;

  Size = (Size + 0xFFFFF) & ~0xFFFFFULL;
  VhFrameForCpu (B + Size, VH_GUARD);
  G    = (volatile UINT64 *)VhPtr (B + Size);
  for (i = 0, Bad = 0; i < VH_GUARD / 8; i++) {
    Bad += (G[i] != VH_GUARD_W) ? 8 : 0;
  }

  return Bad;
}

/** Takes everything the firmware returned.  Owned[k]: bit0 = busy. **/
STATIC
VOID
VhRings (
  IN OUT UINT8      *Owned,
  IN OUT VH_RESULT  *R
  )
{
  VH_VSI     *V;
  VH_FB_ENT  *E;
  UINT32     Guard;

  V = mVh.Vsi;
  VhSync ();
  for (Guard = 0; (V->FreeBs.Cnt != 0) && (Guard < 64); Guard++) {
    V->FreeBs.Rd = (V->FreeBs.Rd + 1) % 64;
    V->FreeBs.Cnt--;
  }

  for (Guard = 0; (V->DispFb.Cnt != 0) && (Guard < 64); Guard++) {
    E             = &V->DispFb.E[V->DispFb.Rd % 64];
    V->DispFb.Rd  = (V->DispFb.Rd + 1) % 64;
    V->DispFb.Cnt--;
    R->Shown++;
  }

  for (Guard = 0; (V->FreeFb.Cnt != 0) && (Guard < 64); Guard++) {
    E             = &V->FreeFb.E[V->FreeFb.Rd % 64];
    Owned[(E->Va >> 12) & 31] &= (UINT8)~1U;
    V->FreeFb.Rd  = (V->FreeFb.Rd + 1) % 64;
    V->FreeFb.Cnt--;
  }

  VhSync ();
}

/**
  Decodes one clip.
  Tiled = 1: plain MM21 output, compared with the PC decoder.  Tiled = 0: the firmware's own (compressed) format,
  timing only.  OpRate != 0: ask the firmware for the clock that this many frames per second need.
  Layout: VH_LAY_ONE = one buffer for the whole picture (what the compressed format is meant to use),
  VH_LAY_TWO = two buffers (plain output)
  Two buffers for the compressed format are WRONG: the hardware puts the chroma directly behind the luma in any case.
**/
STATIC
VOID
VhClip (
  IN  CONST UINT8  *Box,
  IN  UINT32       Which,
  IN  BOOLEAN      Tiled,
  IN  UINT32       OpRate,
  IN  UINT32       Layout,
  OUT VH_RESULT    *R
  )
{
  CONST VH_CLIP  *K;
  CONST UINT8    *Idx, *Hash;
  VH_VSI         *V;
  UINT64         Bs[VH_MAX_FRAMES], FbY[VH_MAX_FB], FbC[VH_MAX_FB], T0, T1, Tw, Hy, Hc, Wy, Wc;
  UINT32         BsLen, n, i, k, NFb, Need, Us, Sum, Holder[VH_MAX_FB], LastShown, Next, Sel, Lim[16], Each[VH_MAX_FRAMES];
  UINT8          Owned[32];
  INT32          r;
  CHAR8          Fc[5];

  ZeroMem (R, sizeof (*R));
  R->BadFrame = 0xFFFFFFFF;
  Sel         = 0;
  mVh.BwLost  = 0;
  ZeroMem (Owned, sizeof (Owned));
  ZeroMem (Lim, sizeof (Lim));
  ZeroMem (Each, sizeof (Each));
  K    = (CONST VH_CLIP *)(CONST VOID *)(Box + 8) + Which;
  Idx  = Box + K->OfsIdx;
  Hash = Box + K->OfsHash;
  VhLog (VH_WHITE, "---- clip %a: %u x %u, %u frames, %a output, frame rate request %u", K->Name, K->W, K->H, K->N,
    Tiled ? "plain" : "compressed", OpRate);
  if (K->N > VH_MAX_FRAMES) {
    R->Error = -2;
    return;
  }

  BsLen = 0x10000;                                           // one size for all: the firmware expects a fixed buffer size
  for (n = 0; n < K->N; n++) {
    if (((VhG32 (Idx + 8 * n + 4) + 0x1FFF) & ~0xFFFU) > BsLen) {
      BsLen = (VhG32 (Idx + 8 * n + 4) + 0x1FFF) & ~0xFFFU;
    }
  }

  for (n = 0; n < K->N; n++) {                               // every frame in its own aligned buffer the cores can read
    Bs[n] = VhAlloc (BsLen, TRUE);
    if (Bs[n] == 0) {
      VhLog (VH_RED, "VH: no memory for the bitstream");
      R->Error = -3;
      return;
    }

    CopyMem (VhPtr (Bs[n]), Box + VhG32 (Idx + 8 * n), VhG32 (Idx + 8 * n + 4));
    ZeroMem (VhPtr (Bs[n]) + VhG32 (Idx + 8 * n + 4), BsLen - VhG32 (Idx + 8 * n + 4));
  }

  VhStep (mVh.StepBase, "open decoder instance");
  if (!VhOpen (K->Codec)) {
    R->Error = -4;
    mVh.Dead = TRUE;
    return;
  }

  V = mVh.Vsi;
  if (Tiled && (VhSetParam (2, 2) != 0)) {
    VhLog (VH_YELLOW, "VH: output format request refused");
  }

  VhStep (mVh.StepBase + 1, "decode header");
  //
  // The firmware answers "open" first and writes its default (1) into the plane count afterwards.  Up to v0.12 the driver
  // did not wait for that: which value won was a matter of luck.
  //
  T0 = VhUs ();
  for (VhSync (); (V->Dec.Planes == 0) && (VhUs () - T0 < 100000); VhSync ()) {
    VhDelay (5);
  }

  T1 = VhUs () - T0;
  n  = V->Dec.Planes;
  VhDelay (200);
  V->Dec.Planes = (Layout == VH_LAY_ONE) ? 1 : 2;
  VhSync ();
  VhLog (VH_CYAN, "VH: plane count of the firmware %u after %u us, set to %u", n, (UINT32)T1, V->Dec.Planes);
  r             = VhStartFrame (Bs[0], VhG32 (Idx + 4), BsLen, 0, 0, 0, 0);     // header only: tells the buffer sizes
  if (r < 0) {
    R->Error = r;
    goto Done;
  }

  VhSync ();
  Fc[0] = (CHAR8)V->Pic.Fourcc;
  Fc[1] = (CHAR8)(V->Pic.Fourcc >> 8);
  Fc[2] = (CHAR8)(V->Pic.Fourcc >> 16);
  Fc[3] = (CHAR8)(V->Pic.Fourcc >> 24);
  Fc[4] = 0;
  VhLog (VH_CYAN, "VH: picture %ux%u, buffer %ux%u, %a, %u bit, planes %u: %u + %u bytes, needs %u buffers, layout %x", V->Pic.W,
    V->Pic.H, V->Pic.BufW, V->Pic.BufH, Fc, V->Pic.Depth, V->Dec.Planes, V->Pic.FbSize[0], V->Pic.FbSize[1], V->Dec.Dpb,
    V->Pic.Layout);
  if ((V->Pic.W != K->W) || (V->Pic.H != K->H) || (V->Pic.FbSize[0] == 0) || (V->Dec.Dpb > 17)) {
    R->Error = -5;
    goto Done;
  }

  if (((V->Pic.Layout & 8) != 0) && (V->Pic.FbSize[1] != 0)) {
    VhLog (VH_RED, "VH: compressed format with two buffers: not started, it would write past the first one");
    R->Error = -9;
    goto Done;
  }

  R->BufW  = V->Pic.BufW;
  R->BufH  = V->Pic.BufH;
  R->SizeY = V->Pic.FbSize[0];
  R->SizeC = V->Pic.FbSize[1];
  Need     = V->Dec.Dpb + 3;
  for (NFb = 0; NFb < Need; NFb++) {
    FbY[NFb] = VhPicBuf (R->SizeY);
    FbC[NFb] = (R->SizeC == 0) ? 0 : VhPicBuf (R->SizeC);
    if ((FbY[NFb] == 0) || ((R->SizeC != 0) && (FbC[NFb] == 0))) {
      break;
    }

    Holder[NFb] = 0xFFFFFFFF;
  }

  VhLog ((NFb == Need) ? VH_CYAN : VH_YELLOW, "VH: %u of %u frame buffers, first at %lx / %lx; the firmware asked for %u work buffers, %u KB",
    NFb, Need, FbY[0], FbC[0], mVh.AllocCnt, (UINT32)(mVh.AllocBytes >> 10));
  if (NFb < V->Dec.Dpb + 1) {
    R->Error = -6;
    goto Done;
  }

  if (OpRate != 0) {                                         // clock request
    V->OpRate   = (INT32)OpRate;
    V->OpRateAd = (INT32)OpRate;
    V->Active   = 1;
    VhSync ();
    r = VhSetParam (21, 0);
    VhSync ();
    R->FreqHint = (UINT32)V->TargetFreq;
    VhLog (VH_CYAN, "VH: clock request %a, target %u Hz", (r == 0) ? "taken" : "refused", R->FreqHint);
  }

  VhStep (mVh.StepBase + 2, "decode frames");
  Sum  = 0;
  Next = 0;
  T0   = VhUs ();
  for (n = 0; n < K->N; n++) {
    Tw = VhUs ();
    for ( ; ; ) {
      VhRings (Owned, R);
      for (i = 0, k = NFb; i < NFb; i++) {                   // round robin, so that as many frames as possible stay intact
        if (Owned[(Next + i) % NFb] == 0) {
          k = (Next + i) % NFb;
          break;
        }
      }

      if ((k < NFb) || (VhUs () - Tw > 1000000)) {
        break;
      }

      (VOID)VhPoll ();
      VhDelay (5);
    }

    if (k == NFb) {
      VhLog (VH_RED, "VH: frame %u: no buffer came back", n);
      R->Error = -7;
      break;
    }

    Next      = (k + 1) % NFb;
    Owned[k]  = 1;
    Holder[k] = n;
    T1        = VhUs ();
    r         = VhStartFrame (Bs[n], VhG32 (Idx + 8 * n + 4), BsLen, n, k, FbY[k], FbC[k]);
    Us        = (UINT32)(VhUs () - T1);
    if (r != 0) {
      VhLog (VH_RED, "VH: frame %u: status %d, error map %x codes %x %x %x %x", n, r, V->Dec.ErrMap, V->Dec.ErrCode[0],
        V->Dec.ErrCode[1], V->Dec.ErrCode[2], V->Dec.ErrCode[3]);
      R->Error = r;
      if (r <= -110) {
        break;
      }
    }

    if (n == K->N / 2) {
      Sel = VhRd (VH_CLK_SEL);
      if (mVh.PwrHeld) {
        VhLimits (Lim);
      }
    }

    Each[n] = Us;
    R->Frames++;
    Sum += Us;
    if (Us > R->EntropyUsMax) {
      R->EntropyUsMax = Us;
    }
  }

  //
  // the pixel stage of the last frames still runs: wait until as many "frame out" messages came as frames were started
  //
  Tw        = VhUs ();
  LastShown = R->Shown;
  while ((mVh.PutFrames < R->Frames) && (VhUs () - Tw < 500000)) {
    (VOID)VhPoll ();
    VhRings (Owned, R);
    if (R->Shown != LastShown) {
      LastShown = R->Shown;
      Tw        = VhUs ();
    }

    VhDelay (5);
  }

  R->TotalUs = (UINT32)(VhUs () - T0);
  VhRings (Owned, R);
  if (R->Frames != 0) {
    R->EntropyUsAvg = Sum / R->Frames;
    R->Fps10        = (UINT32)((UINT64)R->Frames * 10000000 / ((R->TotalUs == 0) ? 1 : R->TotalUs));
  }

  if ((R->Error == 0) && (R->Shown < R->Frames)) {           // the firmware drops frames after an error without telling
    R->Error = -8;
  }

  VhDelay (3000);
  VhFwLog ();
  if (Tiled && (V->Pic.Depth == 8) && (R->SizeC != 0)) {     // compare the frames whose buffers were not reused
    for (k = 0; (k < NFb) && (R->Frames != 0); k++) {
      n = Holder[k];
      if (n == 0xFFFFFFFF) {
        continue;
      }

      VhFrameForCpu (FbY[k], R->SizeY);
      VhFrameForCpu (FbC[k], R->SizeC);
      Hy = VhHashPlane (VhPtr (FbY[k]), K->W, K->H, R->BufW, 32);
      Hc = VhHashPlane (VhPtr (FbC[k]), K->W, K->H / 2, R->BufW, 16);
      Wy = VhG32 (Hash + 16 * n) | ((UINT64)VhG32 (Hash + 16 * n + 4) << 32);
      Wc = VhG32 (Hash + 16 * n + 8) | ((UINT64)VhG32 (Hash + 16 * n + 12) << 32);
      R->Checked++;
      if ((Hy == Wy) && (Hc == Wc)) {
        R->Right++;
        if (R->BadFrame == 0xFFFFFFFF) {
          R->ShowY = FbY[k];
          R->ShowC = FbC[k];
        }
      } else {
        CONST UINT8  *P = VhPtr (FbY[k]);
        CONST UINT8  *Q = VhPtr (FbC[k]);

        if (R->BadFrame == 0xFFFFFFFF) {
          R->BadFrame = n;
          R->ShowY    = FbY[k];
          R->ShowC    = FbC[k];
        }

        VhLog (VH_YELLOW, "VH: frame %u differs: luma %a, chroma %a; first bytes Y %02x %02x %02x %02x %02x %02x %02x %02x C %02x %02x %02x %02x",
          n, (Hy == Wy) ? "same" : "DIFFERENT", (Hc == Wc) ? "same" : "DIFFERENT", P[0], P[1], P[2], P[3], P[4], P[5], P[6],
          P[7], Q[0], Q[1], Q[2], Q[3]);
      }
    }
  }

  for (i = 0, k = 0, n = 0; i < NFb; i++) {
    k += VhPicGuard (FbY[i], R->SizeY);
    n += (R->SizeC == 0) ? 0 : VhPicGuard (FbC[i], R->SizeC);
  }

  VhLog (((k | n) == 0) ? VH_CYAN : VH_RED, "VH: bytes written past the end of the picture buffers: %u luma, %u chroma", k, n);
  i = R->TotalUs / ((R->Frames == 0) ? 1 : R->Frames);
  VhLog ((R->Error == 0) && (!Tiled || ((R->Checked != 0) && (R->Right == R->Checked))) ? VH_GREEN : VH_YELLOW,
    "RESULT %a %a: %u/%u frames, identical %u/%u, %u.%u ms = %u.%u fps | shown %u, entropy avg %u max %u us", K->Name,
    Tiled ? "plain" : "compressed", R->Frames, K->N, R->Right, R->Checked, i / 1000, (i % 1000) / 100, R->Fps10 / 10,
    R->Fps10 % 10, R->Shown, R->EntropyUsAvg, R->EntropyUsMax);
  VhLog (VH_CYAN, "VH: decoder clock in the middle of the clip %u MHz (selector %08x), bandwidth requests without an answer: %u",
    VhMhz (Sel), Sel, mVh.BwLost);
  VhLimitsLog ("middle of the clip", Lim);
  VhLog (VH_WHITE, "VH: entropy time of the first frames %u %u %u %u %u %u %u %u %u %u %u %u us", Each[0], Each[1], Each[2], Each[3],
    Each[4], Each[5], Each[6], Each[7], Each[8], Each[9], Each[10], Each[11]);

Done:
  if ((R->Error <= -110) || mVh.Crashed) {
    VhLog (VH_YELLOW, "VH: clip %a stopped with %d", K->Name, R->Error);
    mVh.Dead = TRUE;                                         // the service may hang: no further messages, restart it
    return;
  }

  if (R->Error != 0) {
    VhLog (VH_YELLOW, "VH: clip %a ended with %d", K->Name, R->Error);
  }

  if (OpRate != 0) {
    V->Active = 0;
    VhSync ();
    (VOID)VhSetParam (21, 4);
  }

  VhClose ();
  VhFwLog ();
}

#endif

#endif
