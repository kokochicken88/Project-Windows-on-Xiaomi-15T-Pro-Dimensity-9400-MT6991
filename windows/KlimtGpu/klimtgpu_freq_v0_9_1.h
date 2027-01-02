// SPDX-License-Identifier: GPL-2.0-only OR MIT
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  klimtgpu_freq_v0_9_1.h - KlimtGpu Escape code 4: GPU frequency, read live and set (pIMP).
  Shared by KlimtGpu_v0_9_1.c (kernel) and klimtgpu_info_v0_9_1.c (user mode), so both always agree;
  windows/PanVK has the same file as kgdrm/klimtgpu_freq_v0_9_1.h.
  "Level" = OPP index of the GPU: 0 is the fastest, NumStack-1 the slowest.
*/
#ifndef KLIMTGPU_FREQ_V0_9_1_H
#define KLIMTGPU_FREQ_V0_9_1_H

#define KGF_CODE            4UL

/* Op (in) */
#define KGF_OP_READ         0UL          /* read only */
#define KGF_OP_SET          1UL          /* use level Arg from now on */
#define KGF_OP_ASK          2UL          /* frequency of level Arg (AskGpuKHz / AskStackKHz) */
#define KGF_OP_AUTO         3UL          /* back to the level the driver chooses itself */
#define KGF_OP_MEASURE      4UL          /* count GPU clock cycles for a few ms (CycNowKHz) */

/* Status (out) */
#define KGF_OK              0UL
#define KGF_DOWN            1UL          /* the Mode 2 runtime is not up */
#define KGF_OFF             2UL          /* GpuFreqControl = 0: monitoring only */
#define KGF_NO_ANSWER       3UL          /* GPUEB did not answer the request */
#define KGF_REFUSED         4UL          /* GPUEB answered with an error */
#define KGF_BAD_ARG         5UL
#define KGF_BUSY            6UL          /* called at the wrong IRQL */
#define KGF_NOT_REACHED     7UL          /* GPUEB said "ok", but the level did not change */

#define KGF_NONE            0xFFFFFFFFUL /* level / word not known */
#define KGF_CACHE_VALID     0x100UL
#define KGF_TEMP_BAD        (-274)       /* GPUEB's own "no reading" value */

/* one sample of what GPUEB publishes about the GPU (raw values; a level is an index) */
typedef struct _KG_FREQ_LIVE {
    ULONG OppGpu, OppStack;              /* levels in use */
    ULONG SetGpuKHz, SetStackKHz;        /* what was asked for */
    ULONG OutGpuKHz, OutStackKHz;        /* what the clock really puts out (26000 = asleep) */
    ULONG VGpu, VStack;                  /* mV x 100 */
    ULONG PwrGpuMw, PwrStackMw;          /* GPUEB's estimate for the level in use */
    LONG  TempC;                         /* GPU temperature, KGF_TEMP_BAD = no reading */
    ULONG PowerCount, ActiveCount;
    ULONG DvfsState;                     /* 0 = may change frequency, bit 1 power off, bit 5 asleep */
    ULONG Ceiling, Floor, CeilingBy;     /* limits GPUEB applies itself */
    ULONG WakeWord;                      /* (gpu level << 8) | stack level used at every wake-up */
} KG_FREQ_LIVE;

typedef struct _KG_ESC_FREQ {
    ULONG   Magic, Code, Op, Arg;        /* in: 'KGES', 4, KGF_OP_*, argument */
    ULONG   Status;
    ULONG   Version;
    ULONG   Run;                         /* 1 = Mode 2 runtime up */
    ULONG   Control;                     /* Parameters\GpuFreqControl (1 = on, 0 = monitor only) */
    ULONG   Auto;                        /* 1 = the driver chose the level itself */
    ULONG   NumGpu, NumStack;            /* number of levels */
    ULONG   Want, Cur;                   /* level wanted / level applied (Cur > Want = cooling down) */
    ULONG   MaxStackKHz;                 /* frequency of level 0 */
    ULONG   Commits, CommitErrors, LastCommitRet;
    ULONG   CoolSteps;                   /* times the driver slowed the GPU down because it was hot */
    LONG    MaxTempC;                    /* highest temperature seen since the driver started */
    ULONG   FoundValid;
    ULONG   FoundWord;                   /* wake-up word before the driver changed it */
    ULONG   FoundCycKHz, AfterCycKHz;    /* cycle counter: before / after the driver set the level */
    ULONG   CycNowKHz;
    ULONG   AskGpuKHz, AskStackKHz;      /* KGF_OP_READ, driver v0.9.1 and newer: KGF_CACHE_VALID | GPU cache bits
                                            in use (1 work memory, 2 page-table walks, 4 firmware), and the
                                            number of times the tiler ran out of heap since the driver started */
    ULONG   ThermTrip;                   /* GPUEB thermal words, raw (see the driver) */
    ULONG   ThermLimitLevel;
    ULONG   GpuSubmits, Completions;
    ULONG   Idle;                        /* 1 = no GPU work for a while: slowest level until work comes */
    ULONG   Hot;                         /* extra levels the driver goes down right now because of heat */
    ULONG64 QpcNow, QpcFreq;
    ULONG64 BusyQpc;                     /* total time the GPU had work queued, in QPC ticks */
    KG_FREQ_LIVE Found;                  /* as GPUEB woke the GPU up, before any change */
    KG_FREQ_LIVE Live;                   /* now */
} KG_ESC_FREQ;

#endif
