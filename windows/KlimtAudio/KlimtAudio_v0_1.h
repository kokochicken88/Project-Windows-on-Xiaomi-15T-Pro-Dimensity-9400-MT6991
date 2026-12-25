// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  KlimtAudio v0.1 - Windows PortCls WaveRT Audio Driver (Speaker + Dual DMIC)
  for Xiaomi 15T Pro "klimt" (MediaTek MT6991 / Dimensity 9400+), pIMP project.

  Hardware sequences ported from UEFI KlimtAudProbeDxe v0.12 (verified on the phone):
    * Speaker path: MT6991 AFE (0x1A110000) DL_24CH -> CONN116/117 -> ETDM_OUT4 ->
      2x SIA9187 smart amps on i2c0 (0x13130000, wrap_w BIT0) at 0x6C (L) and 0x6D (R).
      SRAM ring: 0x1A119000..0x1A11CFFF (16 KB = 2048 frames @ 48 kHz 2ch S32_LE).
      Topckgen 0x1000020C: set BIT16 (APLL2), clear BIT0 (apll12_div_i2sin0).
      Hard software safety ceiling: -6 dBFS default (no smart-PA thermal DSP in Windows).
    * Microphone path: Dual AP-DMIC (top power GPIO14, bottom power GPIO1; pinmux
      GPIO178/179 m1, GPIO23/24 m4, GPIO58 m1) -> AFE ADDA UL0/UL1 -> CM1 ->
      CONN048/049 -> VUL9 DMA.
      SRAM ring: 0x1A11D000..0x1A120FFF (16 KB = 2048 frames @ 48 kHz 2ch S24 in S32).
      Non-overlapping SRAM + refcounted global AFE clocks enable full-duplex playback & capture.
*/

#pragma once

#define _NEW_DELETE_OPERATORS_
#include <portcls.h>
#include <stdunk.h>

#pragma warning(disable:4201)
#pragma warning(disable:4214)

#define KA_VERSION                  0x00000100UL    /* 0.1.0 */
#define KA_TAG                      0x75416C4BUL    /* 'KlAu' */

/* ---------------------------------------------------------------- hardware MMIO bases */
#define KA_PA_CKSYS                 0x10000000ULL
#define KA_PA_GPIO                  0x1002D000ULL
#define KA_PA_I2C0                  0x13130000ULL
#define KA_PA_WRAP_W                0x131B0000ULL
#define KA_PA_AFE                   0x1A110000ULL
#define KA_PA_AFE_SIZE              0x9000UL
#define KA_PA_SRAM                  0x1A119000ULL
#define KA_PA_SRAM_SIZE             0x8000UL        /* 32 KB: [0..16K) Spk, [16K..32K) Mic */
#define KA_PA_SPM                   0x1C004000ULL
#define KA_PA_VLP                   0x1C016000ULL

/* Physical addresses programmed into AFE DMA BASE/END registers */
#define KA_SPK_SRAM_PA              0x1A119000UL
#define KA_SPK_SRAM_END_PA          0x1A11CFFFUL    /* 16 KB = 2048 frames (42.67 ms) */
#define KA_SPK_SRAM_OFF             0x0000UL
#define KA_SPK_RING_FRAMES          2048UL

#define KA_MIC_SRAM_PA              0x1A11D000UL
#define KA_MIC_SRAM_END_PA          0x1A120FFFUL    /* 16 KB = 2048 frames (42.67 ms) */
#define KA_MIC_SRAM_OFF             0x4000UL
#define KA_MIC_RING_FRAMES          2048UL

/* Power domain & clock registers */
#define KA_SPM_AUDIO                0xE4CUL
#define KA_SPM_ADSPINF              0xE58UL
#define KA_SPM_ADSPAO               0xE5CUL

#define KA_CK_I2C_CFG               0x0C0UL
#define KA_CK_CFG_D0                0x0D0UL         /* +4 SET, +8 CLR (bits 7, 15) */
#define KA_CK_CFG_AUD               0x0E0UL
#define KA_CK_AUDDIV_PDN            0x20CUL         /* bit0=i2sin0 PDN, bit16=APLL2 sel */
#define KA_CK_FENC                  0x274UL
#define KA_CK_WEST_GATE_BIT         (1UL << 23)     /* 0 = open */
#define KA_CK_WEST_FENC_BIT         (1UL << 17)     /* 1 = running */

#define KA_VLP_CFG_AUD              0x0A0UL         /* bit31=aud_intbus gate (0=open) */
#define KA_VLP_FENC                 0x3A0UL         /* bit24=aud_intbus FENC (1=on) */

#define KA_WRAP_CG_STA              0xE00UL
#define KA_WRAP_CG_CLR              0xE04UL
#define KA_WRAP_CG_SET              0xE08UL
#define KA_WRAP_I2C0_BIT            (1UL << 0)      /* impw_i2c0 */

/* AFE key register offsets */
#define KA_AFE_TOP0                 0x0000UL
#define KA_AFE_TOP1                 0x0004UL
#define KA_AFE_TOP2                 0x0008UL
#define KA_AFE_TOP3                 0x000CUL
#define KA_AFE_TOP4                 0x0010UL
#define KA_AFE_ENGEN0               0x0014UL        /* bit0=base, bit1=mic, bit3=spk */
#define KA_AFE_APLL2_TUNER          0x0038UL
#define KA_AFE_SPM_REQ              0x0060UL
#define KA_AFE_VLP_RG               0x0098UL
#define KA_AFE_CM1_CON0             0x0BB0UL        /* bit0=CM1 enable */
#define KA_AFE_UL0_CON0             0x0BD0UL
#define KA_AFE_UL1_CON0             0x0C50UL
#define KA_AFE_DL24_CUR             0x462CUL
#define KA_AFE_DL24_CON0            0x4640UL        /* bit31=DL_24CH DMA enable */
#define KA_AFE_VUL9_CUR             0x4F1CUL
#define KA_AFE_VUL9_CON0            0x4F30UL        /* bit28=VUL9 DMA enable */

/* SIA9187 smart amps on i2c0 */
#define KA_AMP_L_ADDR               0x6CU
#define KA_AMP_R_ADDR               0x6DU

/* Audio stream format & safety defaults */
#define KA_SAMPLE_RATE              48000UL
#define KA_CHANNELS                 2UL
#define KA_DEFAULT_MAX_GAIN_Q15     16422UL         /* -6 dBFS hard protection ceiling */
#define KA_HARD_CAP_GAIN_Q15        23197UL         /* -3 dBFS absolute maximum allowed */
#define KA_FADE_FRAMES              240UL           /* 5 ms fade-in ramp */
#define KA_TIMER_PERIOD_100NS       20000LL         /* 2 ms high-resolution timer */
#define KA_MAX_NOTIF_EVENTS         8UL

/* Driver state values for Parameters\State */
#define KA_STATE_INIT               0UL
#define KA_STATE_READY              1UL
#define KA_STATE_MODE0              2UL
#define KA_STATE_MODE1              3UL
#define KA_STATE_NO_POWER           4UL
#define KA_STATE_MAP_FAIL           5UL
#define KA_STATE_GUARD_BLOCKED      6UL
#define KA_STATE_STOPPED            7UL

/* Topology volume limits (KS fixed point: 1 dB = 65536) */
#define KA_SPK_VOL_MIN_DB           (-60L * 65536L)
#define KA_SPK_VOL_MAX_DB           (0L   * 65536L)
#define KA_SPK_VOL_STEP_DB          (32768L)        /* 0.5 dB */
#define KA_SPK_VOL_DEFAULT_DB       (-12L * 65536L)

#define KA_MIC_VOL_MIN_DB           (0L   * 65536L)
#define KA_MIC_VOL_MAX_DB           (30L  * 65536L)
#define KA_MIC_VOL_STEP_DB          (65536L)        /* 1.0 dB */
#define KA_MIC_VOL_DEFAULT_DB       (24L  * 65536L)

/* ---------------------------------------------------------------- non-inline kernel C++ new/delete */
PVOID __cdecl operator new(_In_ size_t Size, _In_ POOL_TYPE PoolType);
PVOID __cdecl operator new(_In_ size_t Size, _In_ POOL_TYPE PoolType, _In_ ULONG Tag);
void  __cdecl operator delete(_In_opt_ PVOID Ptr, _In_ size_t Size);

/* ---------------------------------------------------------------- shared globals */
extern UNICODE_STRING gKaRegPath;

/* ---------------------------------------------------------------- stream runtime state */
struct KA_STREAM_STATE {
    BOOLEAN         Attached;
    BOOLEAN         Running;
    BOOLEAN         HwActive;
    BOOLEAN         IsCapture;
    ULONG           BitsPerSample;      /* 16 or 32 */
    ULONG           FrameBytes;         /* 4 (16-bit stereo) or 8 (32-bit stereo) */

    PUCHAR          RamBuf;             /* System-mapped WaveRT cyclic buffer */
    ULONG           BufBytes;           /* Actual cyclic buffer size in bytes */
    ULONG           NotifCount;         /* 0, 1, 2, ... */
    ULONG           PeriodBytes;        /* BufBytes / NotifCount (0 if NotifCount == 0) */
    ULONG           LeadFrames;         /* Playback SRAM lead frames (192..384) */

    /* Ring cursors & linear byte counters (protected by CKlimtAudioHw::m_PumpLock) */
    ULONG           LastHwFrame;        /* Last observed hardware SRAM frame index */
    ULONG           SramWrFrame;        /* Playback next SRAM write frame index */
    ULONG           RamCursorByte;      /* Playback read / Capture write cursor in RamBuf */
    ULONG64         LinearPlayBytes;    /* Cumulative play bytes (for PlayOffset % BufBytes) */
    ULONG64         LinearWriteBytes;   /* Cumulative write bytes (for WriteOffset % BufBytes) */
    ULONG           FadePos;            /* Playback fade-in ramp counter [0..KA_FADE_FRAMES] */

    /* Virtual QPC clock fallback (Mode 0/1 or power-off fallback) */
    LARGE_INTEGER   QpcStart;
    LARGE_INTEGER   QpcFreq;
    ULONG64         VirtFramesBase;

    /* Capture 1st-order DC blocker state (Q8 fixed point) */
    LONGLONG        DcState[2];

    /* Registered WaveRT notification events */
    PKEVENT         NotifEvents[KA_MAX_NOTIF_EVENTS];
    ULONG           NotifEventCount;
};

/* ---------------------------------------------------------------- hardware manager */
class CKlimtAudioHw : public CUnknown, public IAdapterPowerManagement {
public:
    DECLARE_STD_UNKNOWN();
    CKlimtAudioHw(_In_opt_ PUNKNOWN OuterUnknown);
    virtual ~CKlimtAudioHw();

    IMP_IAdapterPowerManagement;

    NTSTATUS Initialize(_In_ PDEVICE_OBJECT DeviceObject);
    VOID     Shutdown();

    /* Stream lifecycle (called at PASSIVE_LEVEL from WaveRT stream) */
    NTSTATUS AttachStream(_In_ BOOLEAN IsCapture, _In_ ULONG BitsPerSample, _In_ PUCHAR RamBuf, _In_ ULONG BufBytes, _In_ ULONG NotifCount);
    VOID     DetachStream(_In_ BOOLEAN IsCapture);
    NTSTATUS SetStreamState(_In_ BOOLEAN IsCapture, _In_ KSSTATE State);
    VOID     GetStreamPosition(_In_ BOOLEAN IsCapture, _Out_ PKSAUDIO_POSITION Pos);
    NTSTATUS RegisterNotifEvent(_In_ BOOLEAN IsCapture, _In_ PKEVENT Event);
    NTSTATUS UnregisterNotifEvent(_In_ BOOLEAN IsCapture, _In_ PKEVENT Event);

    /* Volume / Mute controls (called from Topology miniports at PASSIVE_LEVEL) */
    LONG     GetVolume(_In_ BOOLEAN IsCapture, _In_ LONG Channel);
    VOID     SetVolume(_In_ BOOLEAN IsCapture, _In_ LONG Channel, _In_ LONG LevelDb16);
    BOOLEAN  GetMute(_In_ BOOLEAN IsCapture, _In_ LONG Channel);
    VOID     SetMute(_In_ BOOLEAN IsCapture, _In_ LONG Channel, _In_ BOOLEAN Muted);

    VOID     QueueDiagFlush();

private:
    /* Registry & diagnostics (PASSIVE_LEVEL) */
    NTSTATUS OpenParamsKey(_Out_ PHANDLE Key);
    VOID     RegSet(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Val);
    ULONG    RegGet(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Default);
    VOID     ClearGuardRunning();
    VOID     WriteDiagnostics(_In_ BOOLEAN Flush);

    /* MMIO helpers */
    BOOLEAN  MapMmio();
    VOID     UnmapMmio();
    BOOLEAN  CheckAudioPowerOn();

    /* MT6991 i2c0 & SIA9187 helpers (PASSIVE_LEVEL, under m_HwMutex) */
    BOOLEAN  I2c0UpstreamOn();
    BOOLEAN  I2c0Prepare();
    NTSTATUS I2c0WriteRead(_In_ UCHAR Addr7, _In_reads_(WLen) const UCHAR *WBuf, _In_ ULONG WLen, _Out_writes_opt_(RLen) UCHAR *RBuf, _In_ ULONG RLen);
    NTSTATUS AmpRead16(_In_ UCHAR Addr7, _In_ UCHAR Reg, _Out_ PUSHORT OutBe);
    NTSTATUS AmpWrite16(_In_ UCHAR Addr7, _In_ UCHAR Reg, _In_ USHORT ValBe);
    BOOLEAN  AmpInitChannel(_In_ ULONG Ch);
    VOID     AmpStopChannel(_In_ ULONG Ch);
    VOID     ProbeHardwareReadOnly();

    /* Refcounted AFE global clocks & Speaker / Mic HW sequences (PASSIVE_LEVEL, under m_HwMutex) */
    BOOLEAN  AcquireAfeGlobalLocked();
    VOID     ReleaseAfeGlobalLocked();
    VOID     UpdateEngenLocked();
    BOOLEAN  StartSpeakerHwLocked();
    VOID     StopSpeakerHwLocked();
    VOID     MicPinsOnLocked();
    VOID     MicPinsOffLocked();
    BOOLEAN  StartMicHwLocked();
    VOID     StopMicHwLocked();

    /* Gain calculation */
    VOID     RecalcGainsLocked();

    /* High-res 2 ms timer pump (DISPATCH_LEVEL) */
    static EXT_CALLBACK   TimerCallbackThunk;
    static IO_WORKITEM_ROUTINE DiagWorkItemThunk;
    VOID     OnTimerTick();
    VOID     PumpSpeakerLocked();
    VOID     PumpMicLocked();
    VOID     FireNotificationsLocked(_Inout_ KA_STREAM_STATE *S, _In_ ULONG64 OldLinear, _In_ ULONG64 NewLinear);
    VOID     UpdateTimerStateLocked();

    /* Device & synchronization */
    PDEVICE_OBJECT      m_DeviceObject;
    KMUTEX              m_HwMutex;          /* Serializes HW start/stop & I2C0 at PASSIVE */
    KSPIN_LOCK          m_PumpLock;         /* Protects stream cursors, gains, timer state */
    PEX_TIMER           m_Timer;
    BOOLEAN             m_TimerArmed;
    PIO_WORKITEM        m_DiagWorkItem;
    LONG                m_DiagWorkQueued;
    BOOLEAN             m_ShuttingDown;

    /* MMIO virtual pointers */
    volatile UCHAR     *m_Spm;
    volatile UCHAR     *m_Cksys;
    volatile UCHAR     *m_Vlp;
    volatile UCHAR     *m_Gpio;
    volatile UCHAR     *m_WrapW;
    volatile UCHAR     *m_I2c0;
    volatile UCHAR     *m_Afe;
    volatile UCHAR     *m_Sram;

    /* Configuration */
    ULONG               m_Mode;             /* 0=virtual, 1=probe-only+virtual, 2=live HW */
    ULONG               m_MaxGainQ15;       /* Hard speaker cap (default 16422 = -6 dBFS) */
    ULONG               m_GuardTrips;
    BOOLEAN             m_GuardCleared;
    LARGE_INTEGER       m_StartQpc;
    LARGE_INTEGER       m_QpcFreq;
    ULONG               m_LastDiagTickMs;

    /* Refcounted AFE & stream HW state (protected by m_HwMutex) */
    ULONG               m_AfeRefCount;
    BOOLEAN             m_SpkHwOn;
    BOOLEAN             m_MicHwOn;
    BOOLEAN             m_AmpOn[2];
    BOOLEAN             m_MicPinsActive;
    ULONG               m_I2c0Tim;
    ULONG               m_I2c0LTim;
    ULONG               m_I2c0Hs;
    ULONG               m_I2c0Div;

    ULONG               m_AfeGlobalSaved[8];    /* 0x00,0x04,0x08,0x0C,0x10,0x14,0x60,0x98 */
    ULONG               m_SpkAfeSaved[41];      /* Speaker-exclusive AFE regs */
    ULONG               m_CkPdnSaved;
    ULONG               m_MicAfeSaved[25];      /* Mic-exclusive AFE regs */
    ULONG               m_MicSyncSaved[9];      /* MTKAIF/ADDA sync regs */
    ULONG               m_CkD0Saved;
    ULONG               m_MicPinSaved[7][3];    /* Mode, Dir, Dout for 7 DMIC GPIOs */

    /* Stream runtime states (protected by m_PumpLock) */
    KA_STREAM_STATE     m_Spk;
    KA_STREAM_STATE     m_Mic;

    /* Volume / mute settings (protected by m_PumpLock) */
    LONG                m_SpkVolDb[2];          /* 1/65536 dB */
    BOOLEAN             m_SpkMute[2];
    ULONG               m_SpkGainQ15[2];        /* Effective linear Q15 (with -6 dBFS cap) */

    LONG                m_MicVolDb[2];          /* 1/65536 dB */
    BOOLEAN             m_MicMute[2];
    ULONG               m_MicGainQ8[2];         /* Effective linear Q8 (256 = 1.0x) */

    /* Diagnostics (written under m_HwMutex or m_PumpLock, flushed to registry at PASSIVE) */
    ULONG               m_State;
    ULONG               m_PwrAudio;
    ULONG               m_PwrAdspInf;
    ULONG               m_PwrAdspAo;
    ULONG               m_VlpA0;
    ULONG               m_VlpFenc;
    ULONG               m_I2c0Ok;
    ULONG               m_AmpLId;
    ULONG               m_AmpRId;
    ULONG               m_SpkStarts;
    ULONG               m_SpkHwStarts;
    ULONG               m_SpkTicks;
    ULONG               m_SpkCur;
    ULONG               m_MicStarts;
    ULONG               m_MicHwStarts;
    ULONG               m_MicTicks;
    ULONG               m_MicCur;
    ULONG               m_MicPeak;
    ULONG               m_LastErr;
};

/* ---------------------------------------------------------------- miniport factories */
NTSTATUS CreateKlimtWaveRT(
    _Out_ PUNKNOWN      *Unknown,
    _In_  CKlimtAudioHw *Hw,
    _In_  BOOLEAN        IsCapture);

NTSTATUS CreateKlimtTopology(
    _Out_ PUNKNOWN      *Unknown,
    _In_  CKlimtAudioHw *Hw,
    _In_  BOOLEAN        IsCapture);
