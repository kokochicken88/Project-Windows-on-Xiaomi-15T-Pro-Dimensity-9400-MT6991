// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  klimtvdec_v0_9_0.h - KlimtGpu Escape code 5: the phone's hardware video decoder (pIMP).
  Shared by KlimtGpu.sys (kernel) and klimtvdec_test (user mode), so both always agree.

  One video at a time.  Order of calls (D3DKMTEscape on the KlimtGpu adapter, always with the same hDevice):
    OPEN     codec and output format; the driver switches the decoder on in the background
    SEND     one compressed picture ("access unit" / VP9 or AV1 frame); KV_AGAIN = the queue is full, take pictures first
    RECV     one finished picture in display order; KV_AGAIN = none yet
    READ     copies (a part of) a picture that RECV gave out into the caller's memory
    RELEASE  gives the picture back; without that the decoder runs out of buffers and waits
    DRAIN    after the last SEND: the pictures that still wait come out; RECV answers KV_END when all are out
    FLUSH    forget everything that is queued (jump to another place in the video)
    CLOSE    also done by the driver itself when the device is destroyed or the program ends
*/
#ifndef KLIMTVDEC_V0_9_0_H
#define KLIMTVDEC_V0_9_0_H

#define KV_CODE             5U

/* Op (in) */
#define KV_OP_INFO          0U
#define KV_OP_OPEN          1U
#define KV_OP_SEND          2U
#define KV_OP_RECV          3U
#define KV_OP_READ          4U
#define KV_OP_RELEASE       5U
#define KV_OP_DRAIN         6U
#define KV_OP_FLUSH         7U
#define KV_OP_CLOSE         8U
#define KV_OP_LOG           9U

/* Status (out) */
#define KV_OK               0U
#define KV_AGAIN            1U           /* nothing to do right now, ask again */
#define KV_END              2U           /* RECV after DRAIN: that was the last picture */
#define KV_E_NOT_OPEN       10U          /* or opened by another device */
#define KV_E_BUSY           11U          /* another program is using the decoder */
#define KV_E_ARG            12U
#define KV_E_NO_HANDOFF     13U          /* this UEFI image does not start the decoder (KlimtVcpDxe is missing) */
#define KV_E_UEFI           14U          /* KlimtVcpDxe is there but failed, see UefiStatus and the log */
#define KV_E_DEAD           15U          /* the decoder's firmware stopped; it works again after a restart of the phone */
#define KV_E_DECODER        16U          /* this video failed, see Error */
#define KV_E_MEMORY         17U
#define KV_E_USER           18U          /* the caller's memory is not valid */
#define KV_E_OFF            19U          /* switched off: Parameters\VdecMode = 0 */
#define KV_E_TOO_BIG        20U          /* compressed picture larger than MaxPacket */

/* State (out) */
#define KV_ST_IDLE          0U
#define KV_ST_STARTING      1U
#define KV_ST_RUNNING       2U
#define KV_ST_FAILED        3U

/* Codec */
#define KV_H264             1U
#define KV_HEVC             2U
#define KV_VP9              5U
#define KV_AV1              12U

/* Flags */
#define KV_F_PLAIN          1U           /* plain tiles (MM21) that a program can read; without it the decoder's own
                                            compressed format: faster, but only other hardware can read it */

typedef struct _KV_ESC {
    UINT32  Magic, Code, Op, Status;     /* 'KGES', 5, KV_OP_*, KV_* */
    /* in */
    UINT32  Codec, Flags;                /* OPEN */
    UINT32  Rate;                        /* OPEN: pictures per second the clock is chosen for, 0 = 60 */
    UINT32  WaitMs;                      /* SEND, RECV: wait this long at most (the driver allows up to 20) */
    UINT32  Pic;                         /* READ, RELEASE in; RECV out */
    UINT32  Offset;                      /* READ: first byte, chroma starts at SizeY; LOG: first byte */
    UINT32  UserSize;                    /* SEND, READ, LOG in; READ, LOG out: bytes copied */
    UINT32  Rsv0;
    UINT64  UserPtr;                     /* SEND, READ, LOG */
    UINT64  Cookie;                      /* SEND in, RECV out: comes back with the picture that belongs to it */
    /* out, filled by every call */
    UINT32  Version, State;
    INT32   Error;                       /* first error of this video */
    UINT32  UefiStatus, UefiUs;          /* result of KlimtVcpDxe (0 = good) and the time it took */
    UINT32  MaxPacket;
    UINT32  Width, Height;               /* 0 until the first picture was looked at */
    UINT32  BufW, BufH;                  /* size with alignment: BufW = bytes per line of tiles */
    UINT32  SizeY, SizeC;                /* bytes; SizeC 0 = one block */
    UINT32  Depth, Layout, Fourcc;
    UINT32  Pics, PicsWanted;            /* picture buffers the driver has / wanted */
    UINT32  Queued;                      /* compressed pictures that still wait */
    UINT32  Sent, Started, Shown;        /* counters of this video */
    UINT32  EntropyUs;                   /* average time of the first stage */
    UINT32  ClockMhz;                    /* decoder clock at the last picture */
    UINT32  PowerUs;                     /* time from OPEN until the decoder was ready */
    UINT32  LogLen;
    UINT32  Rsv1[3];
} KV_ESC;

#endif
