// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  klimtvdec_core_v0_9_1.h - the video decoder inside KlimtGpu.sys: one decoding session (pIMP).

  KlimtVcpDxe (UEFI) has started the decoder's firmware.  Here a worker thread switches the decoder's power and clock on,
  opens an instance, feeds it with compressed pictures and hands out finished ones; at the end everything is switched off.
  The part that knows the hardware is KlimtVdecHost.h, the same file that ran in the UEFI tests vcp5 .. vcp13.
  This file knows nothing about Windows: the test on the PC runs it against the phone's real decoder firmware.

  The including file provides, besides the functions of KlimtVdecHost.h:
    KvGateEnter / KvGateLeave            one caller at a time (may wait)
    KvSpin / KvUnspin                    short lock for the lists
    KvSet (n) / KvWait (n, ms)           events: KV_EV_WORK for the worker, KV_EV_APP for a waiting caller
    KvThreadStart / KvThreadJoin         runs KvWorker
    KvAttach                             finds and maps VH_HANDOFF; 0 = good, else KV_E_*
    KvCopyIn / KvCopyOut                 caller's memory; FALSE = not valid
    KvForCpu (Pa, Len)                   before the CPU reads what the decoder wrote
    KvTimes                              prepares the clock / timer of the worker
*/
#ifndef KLIMTVDEC_CORE_V0_9_1_H
#define KLIMTVDEC_CORE_V0_9_1_H

#define KV_SLOTS        8
#define KV_SLOT_SIZE    0x400000U                  /* one compressed picture; 8K at 200 Mbit/s stays far below */
#define KV_LOG_SIZE     0x40000U
#define KV_EV_WORK      0
#define KV_EV_APP       1

#define KV_SL_FREE      0
#define KV_SL_FILL      1
#define KV_SL_QUEUED    2
#define KV_SL_BUSY      3                          /* the firmware has it */

#define KV_OWN_DECODER  1                          /* the firmware may still read it */
#define KV_OWN_SHOW     2                          /* finished, waits for RECV */
#define KV_OWN_USER     4                          /* between RECV and RELEASE */

typedef struct {
    UINT32  State, Size;
    UINT64  Pa, Cookie;
    UINT32  Order;
} KV_SLOT;

typedef struct {
    UINT64  Y, C;
    UINT32  Own;
    UINT64  Cookie;
} KV_PIC;

typedef struct {
    /* fixed after KvAttach */
    BOOLEAN     Attached;
    VH_HANDOFF  Ho;
    BOOLEAN     Dead;                              /* firmware hangs or crashed: nothing more until the phone restarts */
    /* session */
    VOID        *Owner;                            /* device that opened it, NULL = none */
    BOOLEAN     Thread;
    volatile UINT32 Stop, WantDrain, WantFlush, Drained;
    volatile UINT32 State;
    UINT32      Codec, Flags, Rate;
    INT32       Error;
    KV_SLOT     Slot[KV_SLOTS];
    UINT32      NextOrder;
    KV_PIC      Pic[VH_MAX_FB];
    UINT32      Pics, PicsWanted, NextPic;
    UINT32      Show[64], ShowRd, ShowWr;          /* finished pictures in display order */
    UINT32      Sent, Started, Shown;
    UINT64      EntropySum;
    UINT32      ClockMhz, PowerUs;
    UINT32      W, H, BufW, BufH, SizeY, SizeC, Depth, Layout, Fourcc;
    BOOLEAN     Header;                            /* picture size known, buffers there */
    UINT64      LastMove;                          /* last time anything came back from the firmware */
    /* log */
    CHAR8       Log[KV_LOG_SIZE];
    volatile UINT32 LogLen;
    UINT32      LogBase;                           /* length of the UEFI part's log at the beginning */
} KV_DEV;

static KV_DEV  gKv;

static VOID KvIdle (UINT64 T0);

/* Called by KvAttach once gKv.Ho is filled in: continue from the state KlimtVcpDxe has left. */
static VOID
KvAdopt (VOID)
{
    ZeroMem (&mVh, sizeof (mVh));
    mVh.Area      = gKv.Ho.Area;
    mVh.ReadyMask = gKv.Ho.ReadyMask;
    mVh.SupBits   = gKv.Ho.SupBits;
    mVh.PwrBits   = gKv.Ho.PwrBits;
    mVh.ClkBits   = gKv.Ho.ClkBits;
    mVh.PwrHeld   = (BOOLEAN)((gKv.Ho.Flags & VH_HO_F_HELD) != 0);
    mVh.BwOn      = (BOOLEAN)((gKv.Ho.Flags & VH_HO_F_BW) != 0);
    mVh.RulesOn   = (BOOLEAN)((gKv.Ho.Flags & VH_HO_F_RULES) != 0);
    mVh.MmupOn    = TRUE;
    mVh.MapOn     = TRUE;
    mVh.Boots     = 1;
    mVh.LogPos    = 0xFFFFFFFF;                        /* = where the firmware writes now */
    gKv.Attached  = TRUE;
}

// ------------------------------------------------------------------------------------------------ worker

/* Takes everything the firmware returned.  Also runs while the worker waits for an answer. */
static VOID
KvRings (VOID)     /* v0.9.1: the write positions decide what is new.  Only the firmware writes them.  "Cnt" is
                      changed by both sides without a lock; v0.9.0 trusted it, now and then a "+ 1" of the firmware
                      was lost, a picture buffer never came back, and the video stopped with error -7. */
{
    VH_VSI     *V = mVh.Vsi;
    VH_FB_ENT  *E;
    UINT32     Guard, k, Any, Wr;
    UINT64     Bs;

    if (V == NULL) {
        return;
    }

    Any = 0;
    VhSync ();
    KvSpin ();
    Wr = V->FreeBs.Wr % 64;
    VhSync ();
    for (Guard = 0; (V->FreeBs.Rd % 64 != Wr) && (Guard < 64); Guard++) {
        Bs            = V->FreeBs.Bs[V->FreeBs.Rd % 64];
        V->FreeBs.Rd  = (V->FreeBs.Rd + 1) % 64;
        k = (UINT32)(Bs >> 12) & 0xFF;
        if ((k >= 1) && (k <= KV_SLOTS) && (gKv.Slot[k - 1].State == KV_SL_BUSY)) {
            gKv.Slot[k - 1].State = KV_SL_FREE;
        }

        Any = 1;
    }

    Wr = V->DispFb.Wr % 64;
    VhSync ();
    for (Guard = 0; (V->DispFb.Rd % 64 != Wr) && (Guard < 64); Guard++) {
        E             = &V->DispFb.E[V->DispFb.Rd % 64];
        k             = (UINT32)(E->Va >> 12) & 31;
        V->DispFb.Rd  = (V->DispFb.Rd + 1) % 64;
        if (((UINT32)E->Va != 0) && (k < gKv.Pics) && (gKv.ShowWr - gKv.ShowRd < 64)) {
            gKv.Pic[k].Own   |= KV_OWN_SHOW;
            gKv.Pic[k].Cookie = E->Ts;
            gKv.Show[gKv.ShowWr % 64] = k;
            gKv.ShowWr++;
            gKv.Shown++;
        }

        Any = 1;
    }

    Wr = V->FreeFb.Wr % 64;
    VhSync ();
    for (Guard = 0; (V->FreeFb.Rd % 64 != Wr) && (Guard < 64); Guard++) {
        E             = &V->FreeFb.E[V->FreeFb.Rd % 64];
        k             = (UINT32)(E->Va >> 12) & 31;
        V->FreeFb.Rd  = (V->FreeFb.Rd + 1) % 64;
        if (((UINT32)E->Va != 0) && (k < gKv.Pics)) {
            gKv.Pic[k].Own &= ~(UINT32)KV_OWN_DECODER;
        }

        Any = 1;
    }

    if (Any != 0) {
        /* absolute values, so that an update lost against the firmware's own "+ 1" repairs itself next time */
        V->FreeBs.Cnt = (V->FreeBs.Wr - V->FreeBs.Rd) & 63;
        V->DispFb.Cnt = (V->DispFb.Wr - V->DispFb.Rd) & 63;
        V->FreeFb.Cnt = (V->FreeFb.Wr - V->FreeFb.Rd) & 63;
    }

    KvUnspin ();
    VhSync ();
    if (Any != 0) {
        gKv.LastMove = VhUs ();
        KvSet (KV_EV_APP);
    }
}

static VOID
KvFail (INT32 Error)
{
    if (gKv.Error == 0) {
        gKv.Error = Error;
    }

    gKv.State = KV_ST_FAILED;
    if ((Error <= -110) || mVh.Crashed) {
        gKv.Dead = TRUE;                               /* it may still use the buffers: they are never freed */
    }

    VhLog (VH_RED, "KV: video stopped, error %d%a", Error, gKv.Dead ? ", the decoder needs a restart of the phone" : "");
    KvSet (KV_EV_APP);
}

/* Power, clock, instance.  0 = good. */
static INT32
KvStartUp (VOID)
{
    UINT32  i;
    UINT64  T0;
    VH_VSI  *V;

    if ((VhRd (VH_MMINFRA + 0x44) & 1) == 0) {
        VhLog (VH_RED, "KV: the multimedia bus is off (votes %08x)", VhRd (VH_MMINFRA));
        return -20;
    }

    if (VhCrashCheck ()) {
        return -111;
    }

    if (mVh.LogPos == 0xFFFFFFFF) {
        mVh.LogPos = VhRd (VH_LOG_W);
        if (mVh.LogPos >= VH_LOG_SIZE) {
            mVh.LogPos = 0;
        }
    }

    mVh.LineLen  = 0;
    mVh.LogLines = 0;
    mVh.LogMode  = 0;
    mVh.BwLost   = 0;
    mVh.BoxLogs  = 0;
    mVh.AllocFail = FALSE;
    VhKeepPower (FALSE, FALSE);
    if (!mVh.PwrHeld) {
        return -21;
    }

    if (!mVh.NoLevel) {                                /* lowest level first: see KlimtVdecHost.h */
        VhClockTest ();
        if (mVh.Crashed) {
            return -111;
        }
    }

    for (i = 0; i < KV_SLOTS; i++) {
        gKv.Slot[i].Pa = VhAlloc (KV_SLOT_SIZE, TRUE);
        if (gKv.Slot[i].Pa == 0) {
            return -3;
        }
    }

    VhStep (30, "open decoder instance");
    if (!VhOpen (gKv.Codec)) {
        return (mVh.LastId == 0xB000) ? -4 : -110;     /* refused / no answer */
    }

    V = mVh.Vsi;
    if (((gKv.Flags & KV_F_PLAIN) != 0) && (VhSetParam (2, 2) != 0)) {
        VhLog (VH_YELLOW, "KV: plain output refused");
        return -22;
    }

    /* the firmware writes its default plane count after it answered: wait for that, then set ours */
    T0 = VhUs ();
    for (VhSync (); (V->Dec.Planes == 0) && (VhUs () - T0 < 100000); VhSync ()) {
        VhDelay (5);
    }

    VhDelay (200);
    V->Dec.Planes = ((gKv.Flags & KV_F_PLAIN) != 0) ? 2 : 1;
    VhSync ();
    return 0;
}

/* The first compressed picture tells the size; then the picture buffers are made. */
static INT32
KvHeader (KV_SLOT *S, UINT32 Slot)
{
    VH_VSI  *V = mVh.Vsi;
    INT32   r;
    UINT32  i, n;
    UINT64  Y, C;
    CHAR8   Fc[5];

    r = VhStartFrame (S->Pa, S->Size, KV_SLOT_SIZE, Slot, 0, 0, 0);
    if (r < 0) {
        return r;
    }

    VhSync ();
    KvRings ();
    for (i = 0; i < 4; i++) {
        Fc[i] = (CHAR8)(V->Pic.Fourcc >> (8 * i));
        Fc[i] = ((Fc[i] >= 32) && (Fc[i] < 127)) ? Fc[i] : '.';
    }

    Fc[4] = 0;
    VhLog (VH_CYAN, "KV: picture %ux%u, buffer %ux%u, %a, %u bit, %u + %u bytes, needs %u buffers, layout %x", V->Pic.W, V->Pic.H,
        V->Pic.BufW, V->Pic.BufH, Fc, V->Pic.Depth, V->Pic.FbSize[0], V->Pic.FbSize[1], V->Dec.Dpb, V->Pic.Layout);
    if ((V->Pic.W == 0) || (V->Pic.H == 0) || (V->Pic.W > 8192) || (V->Pic.H > 8192) || (V->Pic.FbSize[0] == 0) ||
        (V->Pic.FbSize[0] > 0x10000000U) || (V->Pic.FbSize[1] > 0x10000000U) || (V->Dec.Dpb == 0) || (V->Dec.Dpb > VH_MAX_FB - 1)) {
        return -5;
    }

    if (((V->Pic.Layout & 8) != 0) && (V->Pic.FbSize[1] != 0)) {
        return -9;                                     /* the chroma would be written past the first block */
    }

    if (((gKv.Flags & KV_F_PLAIN) != 0) && ((V->Pic.Layout & 8) != 0)) {
        return -22;
    }

    n = V->Dec.Dpb + 3;
    n = (n > VH_MAX_FB) ? VH_MAX_FB : n;
    gKv.PicsWanted = n;
    for (i = 0; (i < n) && (gKv.Stop == 0); i++) {
        Y = VhAlloc ((UINT64)V->Pic.FbSize[0] + 0x100000, FALSE);
        C = ((Y == 0) || (V->Pic.FbSize[1] == 0)) ? 0 : VhAlloc ((UINT64)V->Pic.FbSize[1] + 0x100000, FALSE);
        if ((Y == 0) || ((V->Pic.FbSize[1] != 0) && (C == 0))) {
            break;
        }

        KvSpin ();
        gKv.Pic[i].Y   = Y;
        gKv.Pic[i].C   = C;
        gKv.Pic[i].Own = 0;
        gKv.Pics       = i + 1;
        KvUnspin ();
    }

    VhLog ((gKv.Pics == n) ? VH_CYAN : VH_YELLOW, "KV: %u of %u picture buffers, first at %lx / %lx; firmware work memory %u KB",
        gKv.Pics, n, gKv.Pic[0].Y, gKv.Pic[0].C, (UINT32)(mVh.AllocBytes >> 10));
    if (gKv.Stop != 0) {
        return 0;
    }

    if ((gKv.Pics < V->Dec.Dpb + 1) || mVh.AllocFail) {
        return -6;
    }

    gKv.W      = V->Pic.W;
    gKv.H      = V->Pic.H;
    gKv.BufW   = V->Pic.BufW;
    gKv.BufH   = V->Pic.BufH;
    gKv.SizeY  = V->Pic.FbSize[0];
    gKv.SizeC  = V->Pic.FbSize[1];
    gKv.Depth  = V->Pic.Depth;
    gKv.Layout = V->Pic.Layout;
    gKv.Fourcc = V->Pic.Fourcc;
    if (!mVh.NoLevel) {
        V->OpRate   = (INT32)gKv.Rate;
        V->OpRateAd = (INT32)gKv.Rate;
        V->Active   = 1;
        VhSync ();
        (VOID)VhSetParam (21, 0);
    }

    mVh.LogMode = 1;                                   /* from here on only lines about problems */
    gKv.Header  = TRUE;
    return 0;
}

static VOID
KvDropQueue (VOID)
{
    UINT32  i;

    KvSpin ();
    for (i = 0; i < KV_SLOTS; i++) {
        if (gKv.Slot[i].State == KV_SL_QUEUED) {
            gKv.Slot[i].State = KV_SL_FREE;
        }
    }

    while (gKv.ShowRd != gKv.ShowWr) {
        gKv.Pic[gKv.Show[gKv.ShowRd % 64]].Own &= ~(UINT32)KV_OWN_SHOW;
        gKv.ShowRd++;
    }

    KvUnspin ();
}

/* Pictures the firmware still works on (first stage done, pixels not yet). */
static BOOLEAN
KvQuiet (UINT32 QuietMs, UINT32 MaxMs)
{
    UINT64  T0 = VhUs ();

    gKv.LastMove = T0;
    while (VhUs () - T0 < (UINT64)MaxMs * 1000) {
        (VOID)VhPoll ();
        KvRings ();
        if (VhUs () - gKv.LastMove > (UINT64)QuietMs * 1000) {
            return TRUE;
        }

        KvIdle (T0);
    }

    return FALSE;
}

static VOID
KvWorker (VOID)
{
    KV_SLOT  *S;
    UINT32   i, k, Best;
    INT32    r;
    UINT64   T0, T1, TWait, TLog;
    BOOLEAN  Opened;

    KvTimes ();
    T0 = VhUs ();
    r  = KvStartUp ();
    Opened      = (BOOLEAN)(mVh.Vsi != NULL);
    gKv.PowerUs = (UINT32)(VhUs () - T0);
    if (r != 0) {
        KvFail (r);
    } else {
        VhLog (VH_GREEN, "KV: decoder ready after %u us", gKv.PowerUs);
        gKv.State = KV_ST_RUNNING;
        KvSet (KV_EV_APP);
    }

    TWait = 0;
    TLog  = VhUs ();
    while ((gKv.Stop == 0) && (gKv.State == KV_ST_RUNNING)) {
        (VOID)VhPoll ();
        KvRings ();
        if (VhUs () - TLog > 4000) {
            TLog = VhUs ();
            VhFwLog ();
            if (VhCrashCheck ()) {
                KvFail (-111);
                break;
            }
        }

        if (gKv.WantFlush != 0) {
            KvDropQueue ();
            r = gKv.Header ? VhReset (0) : 0;
            KvRings ();
            KvDropQueue ();
            gKv.WantFlush = 0;
            gKv.WantDrain = 0;
            gKv.Drained   = 0;
            KvSet (KV_EV_APP);
            VhLog ((r == 0) ? VH_CYAN : VH_RED, "KV: flush, answer %d", r);
            if (r < 0) {
                KvFail (r);
                break;
            }
        }

        /* oldest compressed picture */
        KvSpin ();
        for (i = 0, Best = KV_SLOTS; i < KV_SLOTS; i++) {
            if ((gKv.Slot[i].State == KV_SL_QUEUED) &&
                ((Best == KV_SLOTS) || ((INT32)(gKv.Slot[i].Order - gKv.Slot[Best].Order) < 0))) {
                Best = i;
            }
        }

        KvUnspin ();
        if (Best == KV_SLOTS) {
            TWait = 0;
            if ((gKv.WantDrain != 0) && (gKv.Drained == 0)) {
                r = gKv.Header ? VhReset (1) : 0;      /* pictures that wait for their turn come out now */
                if (r < 0) {
                    KvFail (r);
                    break;
                }

                (VOID)KvQuiet (30, 1000);
                VhLog (VH_CYAN, "KV: end of the video: %u sent, %u started, %u finished", gKv.Sent, gKv.Started, gKv.Shown);
                gKv.WantDrain = 0;
                gKv.Drained   = 1;
                KvSet (KV_EV_APP);
                continue;
            }

            for (i = 0, k = 0; i < KV_SLOTS; i++) {
                k |= (gKv.Slot[i].State == KV_SL_BUSY) ? 1 : 0;
            }

            for (i = 0; i < gKv.Pics; i++) {
                k |= ((gKv.Pic[i].Own & KV_OWN_DECODER) != 0) ? 1 : 0;
            }

            if ((k != 0) && (VhUs () - gKv.LastMove < 100000)) {
                KvIdle (0);                            /* the second stage of the last pictures still runs */
            } else {
                KvWait (KV_EV_WORK, 20);
            }

            continue;
        }

        S = &gKv.Slot[Best];
        if (!gKv.Header) {
            r = KvHeader (S, Best);
            if (r != 0) {
                KvFail (r);
                break;
            }

            KvSpin ();
            S->State = KV_SL_QUEUED;                   /* it was only looked at: now it is decoded */
            KvUnspin ();
            continue;
        }

        /* free picture buffer, in turn, so that a picture stays intact as long as possible */
        KvSpin ();
        for (i = 0, k = gKv.Pics; i < gKv.Pics; i++) {
            if (gKv.Pic[(gKv.NextPic + i) % gKv.Pics].Own == 0) {
                k = (gKv.NextPic + i) % gKv.Pics;
                gKv.Pic[k].Own = KV_OWN_DECODER;
                break;
            }
        }

        KvUnspin ();
        if (k == gKv.Pics) {                           /* the program holds them, or the second stage is behind */
            if (TWait == 0) {
                TWait = VhUs ();
            }

            for (i = 0, r = 0; i < gKv.Pics; i++) {
                r |= ((gKv.Pic[i].Own & (KV_OWN_USER | KV_OWN_SHOW)) != 0) ? 1 : 0;
            }

            if ((r == 0) && (VhUs () - TWait > 2000000)) {
                KvFail (-7);
                break;
            }

            KvIdle (0);
            continue;
        }

        TWait       = 0;
        gKv.NextPic = (k + 1) % gKv.Pics;
        KvSpin ();
        S->State = KV_SL_BUSY;
        KvUnspin ();
        T1 = VhUs ();
        mVh.Vsi->Dec.Changed = 0;
        r  = VhStartFrameTs (S->Pa, S->Size, KV_SLOT_SIZE, Best, k, gKv.Pic[k].Y, gKv.Pic[k].C, S->Cookie);
        gKv.EntropySum += VhUs () - T1;
        gKv.Started++;
        gKv.LastMove = VhUs ();
        if ((gKv.Started & 15) == 8) {
            gKv.ClockMhz = VhMhz (VhRd (VH_CLK_SEL));
        }

        VhSync ();
        if (r != 0) {
            VhLog (VH_RED, "KV: picture %u: answer %d, error map %x codes %x %x %x %x", gKv.Started - 1, r, mVh.Vsi->Dec.ErrMap,
                mVh.Vsi->Dec.ErrCode[0], mVh.Vsi->Dec.ErrCode[1], mVh.Vsi->Dec.ErrCode[2], mVh.Vsi->Dec.ErrCode[3]);
            if (gKv.Error == 0) {
                gKv.Error = r;
            }

            if (r < 0) {
                KvFail (r);
                break;
            }
        }

        if ((mVh.Vsi->Pic.W != gKv.W) || (mVh.Vsi->Pic.H != gKv.H)) {
            VhLog (VH_YELLOW, "KV: the picture size changed to %ux%u, not supported yet", mVh.Vsi->Pic.W, mVh.Vsi->Pic.H);
            KvFail (-23);
            break;
        }
    }

    /* end: also after an error, except when the firmware does not answer any more */
    if (!gKv.Dead) {
        if (Opened) {
            (VOID)KvQuiet (20, 500);
            if (gKv.Header && !mVh.NoLevel) {
                mVh.Vsi->Active = 0;
                VhSync ();
                (VOID)VhSetParam (21, 4);
            }

            VhClose ();
            if (mVh.LastId != 0xB002) {
                VhLog (VH_RED, "KV: the firmware did not close the instance");
                gKv.Dead = TRUE;
            }
        }

        VhFwLog ();
        if (VhCrashCheck ()) {
            gKv.Dead = TRUE;
        }
    }

    if (!gKv.Dead) {
        if (mVh.PwrHeld || (mVh.PwrBits != 0) || (mVh.SupBits != 0)) {
            if (!mVh.NoLevel) {
                (VOID)VhClockLevel (0);
            }

            VhReleasePower (0);
        }
    }

    VhLog (VH_CYAN, "KV: closed");
    if (gKv.State != KV_ST_FAILED) {
        gKv.State = KV_ST_IDLE;
    }

    KvSet (KV_EV_APP);
}

// ------------------------------------------------------------------------------------------------ calls

/* Gate held. */
static VOID
KvCloseLocked (VOID)
{
    if (gKv.Thread) {
        gKv.Stop = 1;
        KvSet (KV_EV_WORK);
        KvThreadJoin ();
        gKv.Thread = FALSE;
        gKv.Pics   = 0;
        gKv.Header = FALSE;
        if (!gKv.Dead) {
            VhFreeAll ();                              /* only here: until now the program could still read its pictures */
        }
    }

    gKv.Owner = NULL;
    gKv.State = KV_ST_IDLE;
}

/* The device is destroyed (program ended). */
static VOID
KvDeviceGone (VOID *Dev)
{
    if ((Dev != NULL) && (gKv.Owner == Dev)) {
        KvGateEnter ();
        if (gKv.Owner == Dev) {
            KvCloseLocked ();
        }

        KvGateLeave ();
    }
}

static VOID
KvFill (KV_ESC *E)
{
    UINT32  i, n;

    E->State      = gKv.State;
    E->Error      = gKv.Error;
    E->UefiStatus = gKv.Attached ? gKv.Ho.Status : 0xFFFFFFFFU;
    E->UefiUs     = gKv.Attached ? gKv.Ho.Us : 0;
    E->MaxPacket  = KV_SLOT_SIZE - 0x1000;
    E->Width      = gKv.Header ? gKv.W : 0;
    E->Height     = gKv.Header ? gKv.H : 0;
    E->BufW       = gKv.BufW;
    E->BufH       = gKv.BufH;
    E->SizeY      = gKv.SizeY;
    E->SizeC      = gKv.SizeC;
    E->Depth      = gKv.Depth;
    E->Layout     = gKv.Layout;
    E->Fourcc     = gKv.Fourcc;
    E->Pics       = gKv.Pics;
    E->PicsWanted = gKv.PicsWanted;
    for (i = 0, n = 0; i < KV_SLOTS; i++) {
        n += (gKv.Slot[i].State == KV_SL_QUEUED) ? 1 : 0;
    }

    E->Queued     = n;
    E->Sent       = gKv.Sent;
    E->Started    = gKv.Started;
    E->Shown      = gKv.Shown;
    E->EntropyUs  = (gKv.Started == 0) ? 0 : (UINT32)(gKv.EntropySum / gKv.Started);
    E->ClockMhz   = gKv.ClockMhz;
    E->PowerUs    = gKv.PowerUs;
    E->LogLen     = gKv.LogLen;
}

static UINT32
KvOpen (KV_ESC *E, VOID *Dev)
{
    UINT32  r, i, n;

    if ((Dev == NULL) || ((E->Codec != KV_H264) && (E->Codec != KV_HEVC) && (E->Codec != KV_VP9) && (E->Codec != KV_AV1))) {
        return KV_E_ARG;
    }

    if ((gKv.Owner != NULL) && (gKv.Owner != Dev)) {
        return KV_E_BUSY;
    }

    KvCloseLocked ();
    if (gKv.Dead) {
        return KV_E_DEAD;
    }

    gKv.LogLen = gKv.LogBase;
    r = KvAttach ();
    if (r != KV_OK) {
        return r;
    }

    if (gKv.Ho.Status != 0) {
        return KV_E_UEFI;
    }

    gKv.Stop      = 0;
    gKv.WantDrain = 0;
    gKv.WantFlush = 0;
    gKv.Drained   = 0;
    gKv.Codec     = E->Codec;
    gKv.Flags     = E->Flags;
    gKv.Rate      = ((E->Rate == 0) || (E->Rate > 240)) ? 60 : E->Rate;
    gKv.Error     = 0;
    gKv.NextOrder = 0;
    gKv.Pics      = 0;
    gKv.PicsWanted = 0;
    gKv.NextPic   = 0;
    gKv.ShowRd    = 0;
    gKv.ShowWr    = 0;
    gKv.Sent      = 0;
    gKv.Started   = 0;
    gKv.Shown     = 0;
    gKv.EntropySum = 0;
    gKv.ClockMhz  = 0;
    gKv.PowerUs   = 0;
    gKv.Header    = FALSE;
    gKv.LastMove  = VhUs ();
    ZeroMem (gKv.Slot, sizeof (gKv.Slot));
    ZeroMem (gKv.Pic, sizeof (gKv.Pic));
    for (i = 0, n = 0; i < sizeof (gKv.Ho.Tag); i++) {
        n |= (gKv.Ho.Tag[i] == 0) ? 1 : 0;
    }

    VhLog (VH_WHITE, "KV: open codec %u flags %x rate %u (UEFI part %a, %u ms)", gKv.Codec, gKv.Flags, gKv.Rate, (n != 0) ? gKv.Ho.Tag :
        "?", gKv.Ho.Us / 1000);
    gKv.State = KV_ST_STARTING;
    gKv.Owner = Dev;
    if (!KvThreadStart ()) {
        gKv.Owner = NULL;
        gKv.State = KV_ST_IDLE;
        return KV_E_MEMORY;
    }

    gKv.Thread = TRUE;
    return KV_OK;
}

static UINT32
KvSend (KV_ESC *E)
{
    UINT32   i, n;
    UINT64   T0;
    BOOLEAN  Ok;

    if ((E->UserSize == 0) || (E->UserPtr == 0)) {
        return KV_E_ARG;
    }

    if (E->UserSize > KV_SLOT_SIZE - 0x1000) {
        return KV_E_TOO_BIG;
    }

    T0 = VhUs ();
    for ( ; ; ) {
        if (gKv.State == KV_ST_FAILED) {
            return gKv.Dead ? KV_E_DEAD : KV_E_DECODER;
        }

        i = KV_SLOTS;
        if ((gKv.State == KV_ST_RUNNING) && (gKv.WantDrain == 0) && (gKv.WantFlush == 0)) {
            KvSpin ();
            for (i = 0; i < KV_SLOTS; i++) {
                if (gKv.Slot[i].State == KV_SL_FREE) {
                    gKv.Slot[i].State = KV_SL_FILL;
                    break;
                }
            }

            KvUnspin ();
        }

        if (i < KV_SLOTS) {
            break;
        }

        if (VhUs () - T0 >= (UINT64)E->WaitMs * 1000) {
            return KV_AGAIN;
        }

        KvWait (KV_EV_APP, 5);
    }

    Ok = KvCopyIn (VhPtr (gKv.Slot[i].Pa), E->UserPtr, E->UserSize);
    if (Ok) {
        n = KV_SLOT_SIZE - E->UserSize;
        ZeroMem (VhPtr (gKv.Slot[i].Pa) + E->UserSize, (n > 0x10000) ? 0x10000 : n);      /* the hardware reads a little ahead */
        VhSync ();
    }

    KvSpin ();
    gKv.Slot[i].Size   = E->UserSize;
    gKv.Slot[i].Cookie = E->Cookie;
    gKv.Slot[i].Order  = gKv.NextOrder;
    if (Ok) {
        gKv.NextOrder++;
        gKv.Sent++;
        gKv.Drained = 0;
    }

    gKv.Slot[i].State  = Ok ? KV_SL_QUEUED : KV_SL_FREE;
    KvUnspin ();
    KvSet (KV_EV_WORK);
    return Ok ? KV_OK : KV_E_USER;
}

static UINT32
KvRecv (KV_ESC *E)
{
    UINT32  k;
    UINT64  T0 = VhUs ();

    for ( ; ; ) {
        k = 0xFFFFFFFFU;
        KvSpin ();
        if (gKv.ShowRd != gKv.ShowWr) {
            k = gKv.Show[gKv.ShowRd % 64];
            gKv.ShowRd++;
            gKv.Pic[k].Own = (gKv.Pic[k].Own & ~(UINT32)KV_OWN_SHOW) | KV_OWN_USER;
            E->Cookie      = gKv.Pic[k].Cookie;
        }

        KvUnspin ();
        E->Pic = k;
        if (k != 0xFFFFFFFFU) {
            return KV_OK;
        }

        if (gKv.State == KV_ST_FAILED) {
            return gKv.Dead ? KV_E_DEAD : KV_E_DECODER;
        }

        if (gKv.Drained != 0) {
            KvSpin ();
            k = gKv.ShowWr - gKv.ShowRd;
            KvUnspin ();
            if (k == 0) {
                return KV_END;
            }

            continue;
        }

        if (VhUs () - T0 >= (UINT64)E->WaitMs * 1000) {
            return KV_AGAIN;
        }

        KvWait (KV_EV_APP, 5);
    }
}

static UINT32
KvRead (KV_ESC *E)
{
    UINT64  Pa;
    UINT32  Len, Part, Done, Ofs;

    Len         = E->UserSize;
    E->UserSize = 0;
    if ((E->Pic >= gKv.Pics) || ((gKv.Pic[E->Pic].Own & KV_OWN_USER) == 0) || (E->Offset >= gKv.SizeY + gKv.SizeC)) {
        return KV_E_ARG;
    }

    if (Len > gKv.SizeY + gKv.SizeC - E->Offset) {
        Len = gKv.SizeY + gKv.SizeC - E->Offset;
    }

    for (Done = 0; Done < Len; Done += Part) {
        Ofs = E->Offset + Done;
        if (Ofs < gKv.SizeY) {
            Pa   = gKv.Pic[E->Pic].Y + Ofs;
            Part = gKv.SizeY - Ofs;
        } else {
            Pa   = gKv.Pic[E->Pic].C + (Ofs - gKv.SizeY);
            Part = gKv.SizeY + gKv.SizeC - Ofs;
        }

        if (Part > Len - Done) {
            Part = Len - Done;
        }

        KvForCpu (Pa, Part);
        if (!KvCopyOut (E->UserPtr + Done, VhPtr (Pa), Part)) {
            return KV_E_USER;
        }
    }

    E->UserSize = Done;
    return KV_OK;
}

static UINT32
KvRelease (KV_ESC *E)
{
    if ((E->Pic >= gKv.Pics) || ((gKv.Pic[E->Pic].Own & KV_OWN_USER) == 0)) {
        return KV_E_ARG;
    }

    KvSpin ();
    gKv.Pic[E->Pic].Own &= ~(UINT32)KV_OWN_USER;
    KvUnspin ();
    KvSet (KV_EV_WORK);
    return KV_OK;
}

static UINT32
KvLogRead (KV_ESC *E)
{
    UINT32  n = gKv.LogLen, Len = E->UserSize;

    E->UserSize = 0;
    if (E->Offset > n) {
        return KV_E_ARG;
    }

    if (Len > n - E->Offset) {
        Len = n - E->Offset;
    }

    if ((Len != 0) && !KvCopyOut (E->UserPtr, gKv.Log + E->Offset, Len)) {
        return KV_E_USER;
    }

    E->UserSize = Len;
    return KV_OK;
}

/* One Escape call.  Dev = the caller's device.  The gate is held for the whole call: calls of one program take turns. */
static VOID
KvCall (KV_ESC *E, VOID *Dev)
{
    UINT32  r;

    if (E->WaitMs > 20) {
        E->WaitMs = 20;
    }

    KvGateEnter ();
    if (E->Op == KV_OP_INFO) {
        r = gKv.Dead ? KV_E_DEAD : KvAttach ();
        if ((r == KV_OK) && (gKv.Ho.Status != 0)) {
            r = KV_E_UEFI;
        }
    } else if (E->Op == KV_OP_LOG) {
        r = KvLogRead (E);
    } else if (E->Op == KV_OP_OPEN) {
        r = KvOpen (E, Dev);
    } else if ((Dev == NULL) || (gKv.Owner != Dev)) {
        r = KV_E_NOT_OPEN;
    } else {
        switch (E->Op) {
            case KV_OP_SEND:
                r = KvSend (E);
                break;
            case KV_OP_RECV:
                r = KvRecv (E);
                break;
            case KV_OP_READ:
                r = KvRead (E);
                break;
            case KV_OP_RELEASE:
                r = KvRelease (E);
                break;
            case KV_OP_DRAIN:
                if (gKv.Drained == 0) {
                    gKv.WantDrain = 1;
                    KvSet (KV_EV_WORK);
                }

                r = KV_OK;
                break;
            case KV_OP_FLUSH:
                gKv.WantFlush = 1;
                KvSet (KV_EV_WORK);
                r = KV_OK;
                break;
            case KV_OP_CLOSE:
                KvCloseLocked ();
                r = KV_OK;
                break;
            default:
                r = KV_E_ARG;
                break;
        }
    }

    KvFill (E);
    E->Status = r;
    KvGateLeave ();
}

#endif
