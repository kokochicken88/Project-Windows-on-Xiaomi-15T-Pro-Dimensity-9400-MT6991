// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  KlimtAudioHw_v0_1.cpp - MT6991 AFE, SIA9187 (i2c0), Dual DMIC (GPIO), and
  high-resolution 2 ms WaveRT SRAM pump for Xiaomi 15T Pro "klimt" (pIMP project).
*/

#include "KlimtAudio_v0_1.h"

/* ---------------------------------------------------------------- C++ kernel new/delete */
PVOID __cdecl operator new(_In_ size_t Size, _In_ POOL_TYPE PoolType)
{
    POOL_FLAGS Flags = (PoolType == PagedPool) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED;
    return ExAllocatePool2(Flags, Size, KA_TAG);
}

PVOID __cdecl operator new(_In_ size_t Size, _In_ POOL_TYPE PoolType, _In_ ULONG Tag)
{
    POOL_FLAGS Flags = (PoolType == PagedPool) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED;
    return ExAllocatePool2(Flags, Size, Tag);
}

void __cdecl operator delete(_In_opt_ PVOID Ptr, _In_ size_t Size)
{
    UNREFERENCED_PARAMETER(Size);
    if (Ptr != NULL) {
        ExFreePool(Ptr);
    }
}

/* ---------------------------------------------------------------- MMIO helpers */
static __forceinline ULONG Rd32(volatile UCHAR *Base, ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Off));
}

static __forceinline VOID Wr32(volatile UCHAR *Base, ULONG Off, ULONG Val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Off), Val);
}

static __forceinline UCHAR Rd8(volatile UCHAR *Base, ULONG Off)
{
    return READ_REGISTER_UCHAR((volatile UCHAR *)(Base + Off));
}

static __forceinline VOID Wr8(volatile UCHAR *Base, ULONG Off, UCHAR Val)
{
    WRITE_REGISTER_UCHAR((volatile UCHAR *)(Base + Off), Val);
}

static VOID KaSleepMs(_In_ ULONG Ms)
{
    LARGE_INTEGER T;
    T.QuadPart = -(LONGLONG)Ms * 10000LL;
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &T);
}

static BOOLEAN KaPwrDomainOn(_In_ ULONG V)
{
    return (((V & 0xC0000000UL) == 0xC0000000UL) &&
            ((V & 0x00000005UL) == 0x00000005UL) &&
            ((V & 0x00000002UL) == 0)) ? TRUE : FALSE;
}

/* ---------------------------------------------------------------- MT6991 I2C0 register offsets */
#define I2C_DATA_PORT           0x00UL
#define I2C_INTR_MASK           0x08UL
#define I2C_INTR_STAT           0x0CUL
#define I2C_CONTROL             0x10UL
#define I2C_TRANSFER_LEN        0x14UL
#define I2C_TRANSAC_LEN         0x18UL
#define I2C_DELAY_LEN           0x1CUL
#define I2C_TIMING              0x20UL
#define I2C_START               0x24UL
#define I2C_EXT_CONF            0x28UL
#define I2C_LTIMING             0x2CUL
#define I2C_HS                  0x30UL
#define I2C_IO_CONFIG           0x34UL
#define I2C_FIFO_ADDR_CLR       0x38UL
#define I2C_TRANSFER_LEN_AUX    0x44UL
#define I2C_CLOCK_DIV           0x48UL
#define I2C_SOFTRESET           0x50UL
#define I2C_SLAVE_ADDR          0x94UL

#define I2C_INTR_COMP           (1UL << 0)
#define I2C_INTR_ACKERR         (1UL << 1)
#define I2C_INTR_HS_NACKERR     (1UL << 2)
#define I2C_CONTROL_WR          0x28UL
#define I2C_CONTROL_WRRD        0x38UL

/* ---------------------------------------------------------------- Hardware register tables */
struct KA_REG_W {
    ULONG Off;
    ULONG Val;
};

/* Global AFE registers shared by Speaker & Mic (refcounted) */
static const ULONG gAfeGlobalRegs[8] = {
    0x0000, 0x0004, 0x0008, 0x000C, 0x0010, 0x0014, 0x0060, 0x0098
};

/* Speaker-exclusive AFE registers to save & restore (41 regs, zero overlap with Mic) */
static const ULONG gSpkAfeSaveRegs[41] = {
    0x1584, 0x1588, 0x158C, 0x1594, 0x1598, 0x159C, 0x15A0,
    0x13D4, 0x13D8, 0x13DC, 0x13E0, 0x1694, 0x4644,
    0x2F00, 0x2F08, 0x2F10, 0x2F14, 0x2F18,
    0x2F20, 0x2F28, 0x2F30, 0x2F34, 0x2F38,
    0x4640, 0x2F04, 0x2F24, 0x4620, 0x4624, 0x4630, 0x4634,
    0x13C0, 0x13C4, 0x13C8, 0x13CC, 0x13D0, 0x13E4,
    0x1580, 0x1590, 0x1690, 0x0038, 0x03DC
};

/* Speaker AFE start stage 1 (non-global regs; global TOP/SPM/ENGEN handled by AcquireAfeGlobal) */
static const KA_REG_W gSpkAfeStart1[] = {
    { 0x0038, 0x00000374 }, { 0x03DC, 0xC000000F },
    { 0x13C0, 0x109FF802 }, { 0x13C4, 0x80098465 }, { 0x13C8, 0x0C10C462 },
    { 0x13CC, 0x15F80000 }, { 0x13D0, 0x00A00100 }, { 0x13E4, 0x00001800 },
    { 0x1580, 0x109FF800 }, { 0x1590, 0x0A000445 }, { 0x1690, 0x88B2A008 },
    { 0x4624, KA_SPK_SRAM_PA }, { 0x4634, KA_SPK_SRAM_END_PA }
};

/* Speaker AFE config alignment table (verified against Android playback snapshot) */
static const KA_REG_W gSpkAfeSync[] = {
    { 0x1584, 0x200184C5 }, { 0x1588, 0x04F00406 }, { 0x158C, 0x76543210 }, { 0x1594, 0x00000000 },
    { 0x1598, 0x55555555 }, { 0x159C, 0xAAAAAAAA }, { 0x15A0, 0xFEDCBA98 },
    { 0x13D4, 0x00000000 }, { 0x13D8, 0x55555555 }, { 0x13DC, 0xAAAAAAAA }, { 0x13E0, 0x40004000 },
    { 0x1694, 0x0022A300 }, { 0x4644, 0x00020000 },
    { 0x2F00, 0x00000000 }, { 0x2F08, 0x00000000 }, { 0x2F10, 0x00000000 }, { 0x2F14, 0x00000000 }, { 0x2F18, 0x00000000 },
    { 0x2F20, 0x00000000 }, { 0x2F28, 0x00000000 }, { 0x2F30, 0x00000000 }, { 0x2F34, 0x00000000 }, { 0x2F38, 0x00000000 }
};

/* Speaker AFE start stage 2 (before amp init; ENGEN BIT3 updated separately via UpdateEngenLocked) */
static const KA_REG_W gSpkAfeStart2a[] = {
    { 0x4624, KA_SPK_SRAM_PA }, { 0x4634, KA_SPK_SRAM_END_PA },
    { 0x4620, 0x00000000 }, { 0x4630, 0x00000000 },
    { 0x4640, 0x02330068 }, { 0x4640, 0x02330A68 }, { 0x4640, 0x02330A6A },
    { 0x0038, 0x00000375 }
};

static const KA_REG_W gSpkAfeStart2b[] = {
    { 0x13C0, 0x109FF803 }, { 0x1580, 0x109FF801 }
};

/* Speaker AFE start stage 3 (after amp init, right before DL_24CH_CON0 BIT31) */
static const KA_REG_W gSpkAfeStart3[] = {
    { 0x4640, 0x02330A0A }, { 0x4640, 0x02030A0A },
    { 0x2F04, 0x00400000 }, { 0x2F24, 0x00800000 },
    { 0x4640, 0x02030A6A }, { 0x4640, 0x02330A6A }
};

/* SIA9187 init sequence (33 16-bit big-endian writes; R overrides 0x15=0x8848, 0x16=0x1B10) */
static const USHORT gAmpSeq[][2] = {
    { 0x17, 0x0418 }, { 0x18, 0x1AB3 }, { 0x19, 0x3E28 }, { 0x1A, 0x6C00 }, { 0x1B, 0x83EE }, { 0x1C, 0x8B40 }, { 0x1D, 0xEE80 },
    { 0x1E, 0x8000 }, { 0x20, 0x8122 }, { 0x23, 0x0288 }, { 0x24, 0x4800 }, { 0x25, 0x0800 }, { 0x26, 0x4000 }, { 0x27, 0x0004 },
    { 0x28, 0x2408 }, { 0x29, 0x6000 }, { 0x2A, 0x9664 }, { 0x2B, 0x910A }, { 0x2C, 0x0014 }, { 0x2D, 0x12FC }, { 0x2E, 0xC4BF },
    { 0x2F, 0x0000 }, { 0x30, 0x0000 }, { 0x31, 0x000B }, { 0x77, 0x100C },
    { 0x09, 0xFFFF }, { 0x14, 0x93A8 }, { 0x15, 0x8808 }, { 0x16, 0x101B }, { 0x12, 0x9D60 }, { 0x13, 0x2B84 },
    { 0x17, 0x0418 }, { 0x11, 0x0069 }
};

/* Mic-exclusive AFE registers to save & restore (25 regs, zero overlap with Speaker) */
static const ULONG gMicAfeSaveRegs[25] = {
    0x0BB0, 0x0BD0, 0x0BD4, 0x0BEC, 0x0BF0, 0x0BF4, 0x0BF8, 0x0BFC,
    0x0C50, 0x0C54, 0x0C6C, 0x0C70, 0x0C74, 0x0C78, 0x0C7C, 0x0CD4,
    0x1288, 0x1290, 0x2680, 0x26A0,
    0x4F10, 0x4F14, 0x4F20, 0x4F24, 0x4F30
};

/* MTKAIF/ADDA alignment registers for Mic (9 regs) */
static const KA_REG_W gMicSyncRegs[9] = {
    { 0x1194, 0x00707063 }, { 0x1198, 0x00000730 }, { 0x11F4, 0x00707063 }, { 0x11F8, 0x00000730 },
    { 0x1280, 0x000000B0 }, { 0x1284, 0x000010B0 }, { 0x128C, 0x00E58336 }, { 0x1298, 0xF872F872 },
    { 0x129C, 0xF872F872 }
};

/* Mic AFE start stage 1 (before ENGEN BIT1 enable; uses dedicated non-overlapping SRAM 0x1A11D000..0x1A120FFF) */
static const KA_REG_W gMicAfeStart1[] = {
    { 0x0BD4, 0x7FFF0412 }, { 0x0C54, 0x7FFF0412 }, { 0x0CD4, 0x7FFF0412 },
    { 0x1288, 0x00000052 }, { 0x1290, 0x00000050 },
    { 0x0C6C, 0x00000000 }, { 0x0C70, 0x00003FB8 }, { 0x0C74, 0x3FB80000 }, { 0x0C78, 0x3FB80000 }, { 0x0C7C, 0x0000C048 },
    { 0x0C50, 0x00060400 }, { 0x0C50, 0x04060400 }, { 0x0C50, 0x04060402 }, { 0x0C50, 0x04260402 }, { 0x0C50, 0x04660402 },
    { 0x0C6C, 0x00000000 }, { 0x0C70, 0x00003FB8 }, { 0x0C74, 0x3FB80000 }, { 0x0C78, 0x3FB80000 }, { 0x0C7C, 0x0000C048 },
    { 0x0BEC, 0x00000000 }, { 0x0BF0, 0x00003FB8 }, { 0x0BF4, 0x3FB80000 }, { 0x0BF8, 0x3FB80000 }, { 0x0BFC, 0x0000C048 },
    { 0x0BD0, 0x00060400 }, { 0x0BD0, 0x04060400 }, { 0x0BD0, 0x04060402 }, { 0x0BD0, 0x04260402 }, { 0x0BD0, 0x04660402 },
    { 0x4F14, KA_MIC_SRAM_PA }, { 0x4F24, KA_MIC_SRAM_END_PA },
    { 0x4F10, 0x00000000 }, { 0x4F20, 0x00000000 },
    { 0x4F30, 0x00100A48 }, { 0x4F30, 0x00100A49 }
};

/* Mic AFE start stage 2 (after ENGEN BIT1 enabled) */
static const KA_REG_W gMicAfeStart2[] = {
    { 0x0C54, 0x7FFF0402 }, { 0x0C50, 0x04670402 }, { 0x0C50, 0x04670403 },
    { 0x0BD4, 0x7FFF0402 }, { 0x0BD0, 0x04670402 }, { 0x0BD0, 0x04670403 },
    { 0x0BB0, 0x02120000 }, { 0x0BB0, 0x02120A00 }, { 0x0BB0, 0x02120A04 }, { 0x0BB0, 0x02120A84 },
    { 0x2680, 0x00040000 }, { 0x26A0, 0x00010000 },
    { 0x4F30, 0x00300A49 }, { 0x4F30, 0x00330A49 }
};

/* DMIC GPIOs: interface pins first, then top (GPIO14) + bottom (GPIO1) power high */
struct KA_MIC_PIN {
    ULONG Pin;
    ULONG Mode;
    ULONG OutHigh;
};

static const KA_MIC_PIN gMicPins[7] = {
    { 178, 1, 0 }, { 179, 1, 0 }, { 23, 4, 0 }, { 24, 4, 0 }, { 58, 1, 0 },
    { 14,  0, 1 },
    { 1,   0, 1 }
};

/* ---------------------------------------------------------------- dB -> linear gain lookup tables */
/* 10^(-dB / 20) in Q15 (32768 = 0 dB), 0..60 dB in 1 dB steps (61 entries) */
static const USHORT gAttenDbQ15[61] = {
    32768, 29205, 26029, 23198, 20675, 18427, 16423, 14637, 13045, 11626,
    10362,  9235,  8231,  7336,  6538,  5827,  5193,  4629,  4125,  3677,
     3277,  2920,  2603,  2320,  2068,  1843,  1642,  1464,  1305,  1163,
     1036,   924,   823,   734,   654,   583,   519,   463,   413,   368,
      328,   292,   260,   232,   207,   184,   164,   146,   130,   116,
      104,    92,    82,    73,    65,    58,    52,    46,    41,    37,
       33
};

/* 10^(+dB / 20) in Q8 (256 = 0 dB), 0..30 dB in 1 dB steps (31 entries) */
static const USHORT gBoostDbQ8[31] = {
     256,  287,  322,  362,  406,  455,  511,  573,  643,  721,
     810,  908, 1019, 1143, 1283, 1440, 1615, 1812, 2033, 2282,
    2560, 2872, 3223, 3616, 4057, 4552, 5108, 5731, 6430, 7215,
    8095
};

static ULONG SpkDb16ToQ15(_In_ LONG Db16, _In_ ULONG MaxCapQ15)
{
    LONG  AttenDb;
    ULONG LinQ15;

    if (Db16 <= KA_SPK_VOL_MIN_DB) {
        return 0;
    }
    if (Db16 >= 0) {
        LinQ15 = 32768;
    } else {
        AttenDb = (-Db16 + 32768) / 65536;
        if (AttenDb < 0)  { AttenDb = 0; }
        if (AttenDb > 60) { AttenDb = 60; }
        LinQ15 = (ULONG)gAttenDbQ15[AttenDb];
    }
    /* Apply hard speaker protection ceiling (default -6 dBFS = 16422/32768) */
    return (ULONG)(((ULONGLONG)LinQ15 * (ULONGLONG)MaxCapQ15) / 32768ULL);
}

static ULONG MicDb16ToQ8(_In_ LONG Db16)
{
    LONG BoostDb = (Db16 + 32768) / 65536;
    if (BoostDb < 0)  { BoostDb = 0; }
    if (BoostDb > 30) { BoostDb = 30; }
    return (ULONG)gBoostDbQ8[BoostDb];
}

/* ---------------------------------------------------------------- CKlimtAudioHw construction */
CKlimtAudioHw::CKlimtAudioHw(_In_opt_ PUNKNOWN OuterUnknown)
    : CUnknown(OuterUnknown)
{
    KeInitializeMutex(&m_HwMutex, 0);
    KeInitializeSpinLock(&m_PumpLock);
    m_Mode            = 2;
    m_MaxGainQ15      = KA_DEFAULT_MAX_GAIN_Q15;
    m_SpkVolDb[0]     = KA_SPK_VOL_DEFAULT_DB;
    m_SpkVolDb[1]     = KA_SPK_VOL_DEFAULT_DB;
    m_MicVolDb[0]     = KA_MIC_VOL_DEFAULT_DB;
    m_MicVolDb[1]     = KA_MIC_VOL_DEFAULT_DB;
    m_Spk.IsCapture   = FALSE;
    m_Mic.IsCapture   = TRUE;
    RecalcGainsLocked();
}

CKlimtAudioHw::~CKlimtAudioHw()
{
    Shutdown();
}

STDMETHODIMP_(NTSTATUS) CKlimtAudioHw::NonDelegatingQueryInterface(
    _In_         REFIID  Riid,
    _COM_Outptr_ PVOID  *Object)
{
    if (Object == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (IsEqualGUIDAligned(Riid, IID_IUnknown)) {
        *Object = PVOID(PUNKNOWN(PADAPTERPOWERMANAGEMENT(this)));
    } else if (IsEqualGUIDAligned(Riid, IID_IAdapterPowerManagement)) {
        *Object = PVOID(PADAPTERPOWERMANAGEMENT(this));
    } else {
        *Object = NULL;
        return STATUS_NOINTERFACE;
    }
    PUNKNOWN(*Object)->AddRef();
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- registry & diagnostics */
NTSTATUS CKlimtAudioHw::OpenParamsKey(_Out_ PHANDLE Key)
{
    OBJECT_ATTRIBUTES Oa;
    UNICODE_STRING    Path;
    WCHAR             Buf[300];
    ULONG             Disp;

    *Key = NULL;
    if (gKaRegPath.Length == 0 || gKaRegPath.Length > sizeof(Buf) - 40) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(Buf, sizeof(Buf));
    RtlCopyMemory(Buf, gKaRegPath.Buffer, gKaRegPath.Length);
    RtlCopyMemory((PUCHAR)Buf + gKaRegPath.Length, L"\\Parameters", sizeof(L"\\Parameters"));
    RtlInitUnicodeString(&Path, Buf);
    InitializeObjectAttributes(&Oa, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return ZwCreateKey(Key, KEY_READ | KEY_WRITE, &Oa, 0, NULL, REG_OPTION_NON_VOLATILE, &Disp);
}

VOID CKlimtAudioHw::RegSet(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Val)
{
    UNICODE_STRING N;
    RtlInitUnicodeString(&N, Name);
    (VOID)ZwSetValueKey(Key, &N, 0, REG_DWORD, &Val, sizeof(Val));
}

ULONG CKlimtAudioHw::RegGet(_In_ HANDLE Key, _In_ PCWSTR Name, _In_ ULONG Default)
{
    UNICODE_STRING N;
    UCHAR          Buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buf;
    ULONG          Len = 0;
    ULONG          Val = Default;

    RtlInitUnicodeString(&N, Name);
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &N, KeyValuePartialInformation, Info, sizeof(Buf), &Len))) {
        return Default;
    }
    if (Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG)) {
        return Default;
    }
    RtlCopyMemory(&Val, Info->Data, sizeof(Val));
    return Val;
}

VOID CKlimtAudioHw::ClearGuardRunning()
{
    HANDLE Key;
    if (NT_SUCCESS(OpenParamsKey(&Key))) {
        RegSet(Key, L"GuardRunning", 0);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);
    }
}

VOID CKlimtAudioHw::WriteDiagnostics(_In_ BOOLEAN Flush)
{
    HANDLE Key;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    if (!NT_SUCCESS(OpenParamsKey(&Key))) {
        return;
    }

    RegSet(Key, L"Version",      KA_VERSION);
    RegSet(Key, L"State",        m_State);
    RegSet(Key, L"ModeUsed",     m_Mode);
    RegSet(Key, L"MaxGainQ15",   m_MaxGainQ15);
    RegSet(Key, L"PwrAudio",     m_PwrAudio);
    RegSet(Key, L"PwrAdspInf",   m_PwrAdspInf);
    RegSet(Key, L"PwrAdspAo",    m_PwrAdspAo);
    RegSet(Key, L"VlpA0",        m_VlpA0);
    RegSet(Key, L"VlpFenc",      m_VlpFenc);
    RegSet(Key, L"I2c0Ok",       m_I2c0Ok);
    RegSet(Key, L"AmpLId",       m_AmpLId);
    RegSet(Key, L"AmpRId",       m_AmpRId);
    RegSet(Key, L"AfeRefCount",  m_AfeRefCount);
    RegSet(Key, L"SpkHwOn",      m_SpkHwOn ? 1UL : 0UL);
    RegSet(Key, L"MicHwOn",      m_MicHwOn ? 1UL : 0UL);
    RegSet(Key, L"SpkStarts",    m_SpkStarts);
    RegSet(Key, L"SpkHwStarts",  m_SpkHwStarts);
    RegSet(Key, L"SpkTicks",     m_SpkTicks);
    RegSet(Key, L"SpkCur",       m_SpkCur);
    RegSet(Key, L"MicStarts",    m_MicStarts);
    RegSet(Key, L"MicHwStarts",  m_MicHwStarts);
    RegSet(Key, L"MicTicks",     m_MicTicks);
    RegSet(Key, L"MicCur",       m_MicCur);
    RegSet(Key, L"MicPeak",      m_MicPeak);
    RegSet(Key, L"SpkGainQ15L",  m_SpkGainQ15[0]);
    RegSet(Key, L"MicGainQ8L",   m_MicGainQ8[0]);
    RegSet(Key, L"LastErr",      m_LastErr);

    if (!m_GuardCleared && m_QpcFreq.QuadPart > 0) {
        LARGE_INTEGER Now = KeQueryPerformanceCounter(NULL);
        if ((Now.QuadPart - m_StartQpc.QuadPart) >= (m_QpcFreq.QuadPart * 30LL)) {
            RegSet(Key, L"GuardRunning", 0);
            RegSet(Key, L"GuardTrips",   0);
            m_GuardCleared = TRUE;
            Flush = TRUE;
        }
    }

    if (Flush) {
        (VOID)ZwFlushKey(Key);
    }
    ZwClose(Key);
}

VOID CKlimtAudioHw::DiagWorkItemThunk(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    CKlimtAudioHw *Self = (CKlimtAudioHw *)Context;
    if (Self != NULL) {
        InterlockedExchange(&Self->m_DiagWorkQueued, 0);
        if (!Self->m_ShuttingDown) {
            Self->WriteDiagnostics(FALSE);
        }
    }
}

VOID CKlimtAudioHw::QueueDiagFlush()
{
    if (m_ShuttingDown || m_DiagWorkItem == NULL) {
        return;
    }
    if (InterlockedCompareExchange(&m_DiagWorkQueued, 1, 0) == 0) {
        IoQueueWorkItem(m_DiagWorkItem, DiagWorkItemThunk, DelayedWorkQueue, this);
    }
}

/* ---------------------------------------------------------------- MMIO mapping */
BOOLEAN CKlimtAudioHw::MapMmio()
{
    PHYSICAL_ADDRESS Pa;

    Pa.QuadPart = (LONGLONG)KA_PA_SPM;    m_Spm   = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)KA_PA_CKSYS;  m_Cksys = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)KA_PA_VLP;    m_Vlp   = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)KA_PA_GPIO;   m_Gpio  = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)KA_PA_WRAP_W; m_WrapW = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)KA_PA_I2C0;   m_I2c0  = (volatile UCHAR *)MmMapIoSpaceEx(Pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)KA_PA_AFE;    m_Afe   = (volatile UCHAR *)MmMapIoSpaceEx(Pa, KA_PA_AFE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    Pa.QuadPart = (LONGLONG)KA_PA_SRAM;   m_Sram  = (volatile UCHAR *)MmMapIoSpaceEx(Pa, KA_PA_SRAM_SIZE, PAGE_READWRITE | PAGE_NOCACHE);

    return (m_Spm && m_Cksys && m_Vlp && m_Gpio && m_WrapW && m_I2c0 && m_Afe && m_Sram) ? TRUE : FALSE;
}

VOID CKlimtAudioHw::UnmapMmio()
{
    if (m_Sram)  { MmUnmapIoSpace((PVOID)m_Sram,  KA_PA_SRAM_SIZE); m_Sram  = NULL; }
    if (m_Afe)   { MmUnmapIoSpace((PVOID)m_Afe,   KA_PA_AFE_SIZE);  m_Afe   = NULL; }
    if (m_I2c0)  { MmUnmapIoSpace((PVOID)m_I2c0,  PAGE_SIZE);       m_I2c0  = NULL; }
    if (m_WrapW) { MmUnmapIoSpace((PVOID)m_WrapW, PAGE_SIZE);       m_WrapW = NULL; }
    if (m_Gpio)  { MmUnmapIoSpace((PVOID)m_Gpio,  PAGE_SIZE);       m_Gpio  = NULL; }
    if (m_Vlp)   { MmUnmapIoSpace((PVOID)m_Vlp,   PAGE_SIZE);       m_Vlp   = NULL; }
    if (m_Cksys) { MmUnmapIoSpace((PVOID)m_Cksys, PAGE_SIZE);       m_Cksys = NULL; }
    if (m_Spm)   { MmUnmapIoSpace((PVOID)m_Spm,   PAGE_SIZE);       m_Spm   = NULL; }
}

BOOLEAN CKlimtAudioHw::CheckAudioPowerOn()
{
    if (!m_Spm || !m_Vlp) {
        return FALSE;
    }
    m_PwrAudio   = Rd32(m_Spm, KA_SPM_AUDIO);
    m_PwrAdspInf = Rd32(m_Spm, KA_SPM_ADSPINF);
    m_PwrAdspAo  = Rd32(m_Spm, KA_SPM_ADSPAO);
    m_VlpA0      = Rd32(m_Vlp, KA_VLP_CFG_AUD);
    m_VlpFenc    = Rd32(m_Vlp, KA_VLP_FENC);

    return (KaPwrDomainOn(m_PwrAudio) &&
            KaPwrDomainOn(m_PwrAdspInf) &&
            KaPwrDomainOn(m_PwrAdspAo) &&
            (((m_VlpA0 >> 31) & 1UL) == 0) &&
            (((m_VlpFenc >> 24) & 1UL) == 1)) ? TRUE : FALSE;
}

/* ---------------------------------------------------------------- MT6991 I2C0 & SIA9187 */
BOOLEAN CKlimtAudioHw::I2c0UpstreamOn()
{
    ULONG Cfg, Fenc;
    if (!m_Cksys) {
        return FALSE;
    }
    Cfg  = Rd32(m_Cksys, KA_CK_I2C_CFG);
    Fenc = Rd32(m_Cksys, KA_CK_FENC);
    return (((Cfg & KA_CK_WEST_GATE_BIT) == 0) && ((Fenc & KA_CK_WEST_FENC_BIT) != 0)) ? TRUE : FALSE;
}

BOOLEAN CKlimtAudioHw::I2c0Prepare()
{
    ULONG Sta, i;

    if (!I2c0UpstreamOn() || !m_WrapW || !m_I2c0) {
        m_I2c0Ok = 0;
        return FALSE;
    }
    Sta = Rd32(m_WrapW, KA_WRAP_CG_STA);
    if ((Sta & KA_WRAP_I2C0_BIT) != 0 && m_Mode >= 2) {
        Wr32(m_WrapW, KA_WRAP_CG_CLR, KA_WRAP_I2C0_BIT);
        for (i = 0; i < 100; i++) {
            Sta = Rd32(m_WrapW, KA_WRAP_CG_STA);
            if ((Sta & KA_WRAP_I2C0_BIT) == 0) {
                break;
            }
            KeStallExecutionProcessor(10);
        }
    }
    if ((Sta & KA_WRAP_I2C0_BIT) != 0) {
        m_I2c0Ok = 0;
        return FALSE;
    }
    m_I2c0Tim  = Rd32(m_I2c0, I2C_TIMING);
    m_I2c0LTim = Rd32(m_I2c0, I2C_LTIMING);
    m_I2c0Hs   = Rd32(m_I2c0, I2C_HS);
    m_I2c0Div  = Rd32(m_I2c0, I2C_CLOCK_DIV);
    m_I2c0Ok   = ((m_I2c0Tim & 0xFFFFUL) != 0) ? 1UL : 0UL;
    return (m_I2c0Ok != 0) ? TRUE : FALSE;
}

NTSTATUS CKlimtAudioHw::I2c0WriteRead(
    _In_ UCHAR Addr7,
    _In_reads_(WLen) const UCHAR *WBuf,
    _In_ ULONG WLen,
    _Out_writes_opt_(RLen) UCHAR *RBuf,
    _In_ ULONG RLen)
{
    ULONG i, St = 0;

    if (WBuf == NULL || WLen == 0 || WLen > 8 || RLen > 8 || (RLen > 0 && RBuf == NULL)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!I2c0UpstreamOn() || (Rd32(m_WrapW, KA_WRAP_CG_STA) & KA_WRAP_I2C0_BIT) != 0) {
        return STATUS_DEVICE_NOT_READY;
    }
    if ((Rd32(m_I2c0, I2C_TIMING) & 0xFFFFUL) == 0) {
        return STATUS_DEVICE_NOT_READY;
    }

    Wr32(m_I2c0, I2C_EXT_CONF,         0x1801UL);       /* 400 kHz */
    Wr32(m_I2c0, I2C_DELAY_LEN,        2UL);
    Wr32(m_I2c0, I2C_IO_CONFIG,        3UL);            /* open-drain */
    Wr32(m_I2c0, I2C_CONTROL,          (RLen != 0) ? I2C_CONTROL_WRRD : I2C_CONTROL_WR);
    Wr32(m_I2c0, I2C_SLAVE_ADDR,       (ULONG)Addr7 << 1);
    Wr32(m_I2c0, I2C_INTR_STAT,        I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR);
    Wr32(m_I2c0, I2C_FIFO_ADDR_CLR,    5UL);
    Wr32(m_I2c0, I2C_INTR_MASK,        Rd32(m_I2c0, I2C_INTR_MASK) & 0xFFF8UL);
    Wr32(m_I2c0, I2C_TRANSFER_LEN,     WLen);
    Wr32(m_I2c0, I2C_TRANSFER_LEN_AUX, RLen);
    Wr32(m_I2c0, I2C_TRANSAC_LEN,      (RLen != 0) ? 2UL : 1UL);
    for (i = 0; i < WLen; i++) {
        Wr8(m_I2c0, I2C_DATA_PORT, WBuf[i]);
    }
    Wr32(m_I2c0, I2C_START, 1UL);

    for (i = 0; i < 2000; i++) {
        St = Rd32(m_I2c0, I2C_INTR_STAT);
        if ((St & (I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)) != 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }

    Wr32(m_I2c0, I2C_INTR_STAT, I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR);
    if ((St & (I2C_INTR_COMP | I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)) != I2C_INTR_COMP) {
        Wr32(m_I2c0, I2C_SOFTRESET, 1UL);
        KeStallExecutionProcessor(10);
        if ((Rd32(m_I2c0, I2C_TIMING) & 0xFFFFUL) == 0 && m_I2c0Tim != 0) {
            Wr32(m_I2c0, I2C_CLOCK_DIV, m_I2c0Div);
            Wr32(m_I2c0, I2C_TIMING,    m_I2c0Tim);
            Wr32(m_I2c0, I2C_LTIMING,   m_I2c0LTim);
            Wr32(m_I2c0, I2C_HS,        m_I2c0Hs);
        }
        return ((St & (I2C_INTR_ACKERR | I2C_INTR_HS_NACKERR)) != 0) ? STATUS_IO_DEVICE_ERROR : STATUS_IO_TIMEOUT;
    }

    for (i = 0; i < RLen; i++) {
        RBuf[i] = Rd8(m_I2c0, I2C_DATA_PORT);
    }
    return STATUS_SUCCESS;
}

NTSTATUS CKlimtAudioHw::AmpRead16(_In_ UCHAR Addr7, _In_ UCHAR Reg, _Out_ PUSHORT OutBe)
{
    UCHAR R[2] = { 0, 0 };
    NTSTATUS St = I2c0WriteRead(Addr7, &Reg, 1, R, 2);
    *OutBe = (USHORT)(((USHORT)R[0] << 8) | R[1]);
    return St;
}

NTSTATUS CKlimtAudioHw::AmpWrite16(_In_ UCHAR Addr7, _In_ UCHAR Reg, _In_ USHORT ValBe)
{
    UCHAR W[3];
    W[0] = Reg;
    W[1] = (UCHAR)(ValBe >> 8);
    W[2] = (UCHAR)ValBe;
    return I2c0WriteRead(Addr7, W, 3, NULL, 0);
}

BOOLEAN CKlimtAudioHw::AmpInitChannel(_In_ ULONG Ch)
{
    UCHAR  Addr = (Ch == 0) ? KA_AMP_L_ADDR : KA_AMP_R_ADDR;
    SIZE_T i;

    for (i = 0; i < ARRAYSIZE(gAmpSeq); i++) {
        USHORT Reg = gAmpSeq[i][0];
        USHORT Val = gAmpSeq[i][1];
        if (Ch == 1 && Reg == 0x15) {
            Val = 0x8848;
        } else if (Ch == 1 && Reg == 0x16) {
            Val = 0x1B10;
        }
        if (!NT_SUCCESS(AmpWrite16(Addr, (UCHAR)Reg, Val))) {
            m_LastErr = 0xA000UL | (Ch << 8) | (ULONG)Reg;
            return FALSE;
        }
    }
    return TRUE;
}

VOID CKlimtAudioHw::AmpStopChannel(_In_ ULONG Ch)
{
    if (m_AmpOn[Ch]) {
        (VOID)AmpWrite16((Ch == 0) ? KA_AMP_L_ADDR : KA_AMP_R_ADDR, 0x13, 0x2B81);
        m_AmpOn[Ch] = FALSE;
    }
}

VOID CKlimtAudioHw::ProbeHardwareReadOnly()
{
    USHORT Id = 0;

    (VOID)CheckAudioPowerOn();
    if (I2c0Prepare()) {
        if (NT_SUCCESS(AmpRead16(KA_AMP_L_ADDR, 0x06, &Id))) {
            m_AmpLId = (ULONG)Id;
        }
        Id = 0;
        if (NT_SUCCESS(AmpRead16(KA_AMP_R_ADDR, 0x06, &Id))) {
            m_AmpRId = (ULONG)Id;
        }
    }
}

/* ---------------------------------------------------------------- AFE global & Spk/Mic HW control */
BOOLEAN CKlimtAudioHw::AcquireAfeGlobalLocked()
{
    SIZE_T i;
    ULONG  T0;

    if (m_AfeRefCount > 0) {
        m_AfeRefCount++;
        return TRUE;
    }
    if (!CheckAudioPowerOn()) {
        m_LastErr = 0xE001UL;
        return FALSE;
    }
    for (i = 0; i < ARRAYSIZE(gAfeGlobalRegs); i++) {
        m_AfeGlobalSaved[i] = Rd32(m_Afe, gAfeGlobalRegs[i]);
    }

    /* Enable AFE global clocks BEFORE touching SRAM (mandatory on MT6991) */
    Wr32(m_Afe, KA_AFE_VLP_RG,  0x00000020UL);
    Wr32(m_Afe, KA_AFE_SPM_REQ, 0x00000001UL);
    Wr32(m_Afe, KA_AFE_TOP4,    0x00000000UL);
    Wr32(m_Afe, KA_AFE_TOP0,    0x00000000UL);
    Wr32(m_Afe, KA_AFE_TOP1,    0x00000000UL);
    Wr32(m_Afe, KA_AFE_TOP2,    0x00000000UL);
    Wr32(m_Afe, KA_AFE_TOP3,    0x00000000UL);
    Wr32(m_Afe, KA_AFE_ENGEN0,  0x00000001UL);

    /* Quick SRAM sanity check (only safe after AUDIO_TOP0..4 == 0) */
    Wr32(m_Sram, KA_SPK_SRAM_OFF, 0x5AA5C33CUL);
    T0 = Rd32(m_Sram, KA_SPK_SRAM_OFF);
    Wr32(m_Sram, KA_SPK_SRAM_OFF, 0x00000000UL);
    if (T0 != 0x5AA5C33CUL) {
        m_LastErr = 0xE002UL;
        /* Restore immediately */
        Wr32(m_Afe, KA_AFE_ENGEN0, m_AfeGlobalSaved[5]);
        Wr32(m_Afe, KA_AFE_VLP_RG, m_AfeGlobalSaved[7]);
        for (i = 0; i < 5; i++) {
            Wr32(m_Afe, gAfeGlobalRegs[i], m_AfeGlobalSaved[i]);
        }
        Wr32(m_Afe, KA_AFE_SPM_REQ, m_AfeGlobalSaved[6]);
        return FALSE;
    }

    m_AfeRefCount = 1;
    return TRUE;
}

VOID CKlimtAudioHw::ReleaseAfeGlobalLocked()
{
    SIZE_T i;

    if (m_AfeRefCount == 0) {
        return;
    }
    m_AfeRefCount--;
    if (m_AfeRefCount > 0) {
        UpdateEngenLocked();
        return;
    }

    Wr32(m_Afe, KA_AFE_ENGEN0, 0x00000001UL);
    Wr32(m_Afe, KA_AFE_ENGEN0, 0x00000000UL);
    Wr32(m_Afe, KA_AFE_ENGEN0, m_AfeGlobalSaved[5]);
    Wr32(m_Afe, KA_AFE_VLP_RG, m_AfeGlobalSaved[7]);
    /* Restore AUDIO_TOP gates LAST */
    Wr32(m_Afe, KA_AFE_TOP4,   m_AfeGlobalSaved[4]);
    for (i = 0; i < 4; i++) {
        Wr32(m_Afe, gAfeGlobalRegs[i], m_AfeGlobalSaved[i]);
    }
    Wr32(m_Afe, KA_AFE_SPM_REQ, m_AfeGlobalSaved[6]);
}

VOID CKlimtAudioHw::UpdateEngenLocked()
{
    ULONG Val = 0x00000001UL;
    if (m_SpkHwOn) { Val |= 0x00000008UL; }     /* BIT3: Speaker APLL2 domain */
    if (m_MicHwOn) { Val |= 0x00000002UL; }     /* BIT1: Mic UL domain */
    Wr32(m_Afe, KA_AFE_ENGEN0, Val);
}

BOOLEAN CKlimtAudioHw::StartSpeakerHwLocked()
{
    SIZE_T i;
    ULONG  Pdn, k;

    if (m_SpkHwOn) {
        return TRUE;
    }
    BOOLEAN FirstStart = (m_SpkHwStarts == 0) ? TRUE : FALSE;
    if (FirstStart) {
        HANDLE Key;
        if (NT_SUCCESS(OpenParamsKey(&Key))) {
            RegSet(Key, L"GuardRunning", 1);
            (VOID)ZwFlushKey(Key);
            ZwClose(Key);
        }
    }

    if (!AcquireAfeGlobalLocked()) {
        if (FirstStart) { ClearGuardRunning(); }
        return FALSE;
    }

    for (i = 0; i < ARRAYSIZE(gSpkAfeSaveRegs); i++) {
        m_SpkAfeSaved[i] = Rd32(m_Afe, gSpkAfeSaveRegs[i]);
    }

    m_CkPdnSaved = Rd32(m_Cksys, KA_CK_AUDDIV_PDN);
    Pdn          = (m_CkPdnSaved | (1UL << 16)) & ~(1UL << 0);
    Wr32(m_Cksys, KA_CK_AUDDIV_PDN, Pdn);

    for (i = 0; i < ARRAYSIZE(gSpkAfeStart1); i++) {
        Wr32(m_Afe, gSpkAfeStart1[i].Off, gSpkAfeStart1[i].Val);
    }

    /* Zero Speaker SRAM ring before enabling DMA */
    for (k = 0; k < KA_SPK_RING_FRAMES * 2UL; k++) {
        Wr32(m_Sram, KA_SPK_SRAM_OFF + k * 4UL, 0);
    }

    for (i = 0; i < ARRAYSIZE(gSpkAfeSync); i++) {
        if (Rd32(m_Afe, gSpkAfeSync[i].Off) != gSpkAfeSync[i].Val) {
            Wr32(m_Afe, gSpkAfeSync[i].Off, gSpkAfeSync[i].Val);
        }
    }

    for (i = 0; i < ARRAYSIZE(gSpkAfeStart2a); i++) {
        Wr32(m_Afe, gSpkAfeStart2a[i].Off, gSpkAfeStart2a[i].Val);
    }

    m_SpkHwOn = TRUE;
    UpdateEngenLocked();

    for (i = 0; i < ARRAYSIZE(gSpkAfeStart2b); i++) {
        Wr32(m_Afe, gSpkAfeStart2b[i].Off, gSpkAfeStart2b[i].Val);
    }

    if (I2c0Prepare()) {
        m_AmpOn[0] = AmpInitChannel(0);
        m_AmpOn[1] = AmpInitChannel(1);
    } else {
        m_LastErr = 0xE010UL;
    }

    for (i = 0; i < ARRAYSIZE(gSpkAfeStart3); i++) {
        Wr32(m_Afe, gSpkAfeStart3[i].Off, gSpkAfeStart3[i].Val);
    }

    /* Enable DL_24CH DMA (BIT31) */
    Wr32(m_Afe, KA_AFE_DL24_CON0, Rd32(m_Afe, KA_AFE_DL24_CON0) | (1UL << 31));
    m_SpkHwStarts++;
    if (FirstStart) {
        ClearGuardRunning();
    }
    return TRUE;
}

VOID CKlimtAudioHw::StopSpeakerHwLocked()
{
    SIZE_T i;

    if (!m_SpkHwOn) {
        return;
    }

    /* Mute amps first to avoid pop */
    AmpStopChannel(0);
    AmpStopChannel(1);

    /* Stop DL_24CH DMA & ETDM4 */
    Wr32(m_Afe, KA_AFE_DL24_CON0, Rd32(m_Afe, KA_AFE_DL24_CON0) & ~(1UL << 31));
    Wr32(m_Afe, 0x2F04, 0x00000000UL);
    Wr32(m_Afe, 0x2F24, 0x00000000UL);
    Wr32(m_Afe, 0x13C0, 0x109FF802UL);
    Wr32(m_Afe, 0x1580, 0x109FF800UL);

    m_SpkHwOn = FALSE;
    UpdateEngenLocked();
    Wr32(m_Afe, KA_AFE_APLL2_TUNER, 0x00000374UL);

    for (i = 0; i < ARRAYSIZE(gSpkAfeSaveRegs); i++) {
        Wr32(m_Afe, gSpkAfeSaveRegs[i], m_SpkAfeSaved[i]);
    }
    Wr32(m_Cksys, KA_CK_AUDDIV_PDN, m_CkPdnSaved);

    ReleaseAfeGlobalLocked();
}

VOID CKlimtAudioHw::MicPinsOnLocked()
{
    SIZE_T i;

    if (m_MicPinsActive || !m_Gpio) {
        return;
    }
    for (i = 0; i < ARRAYSIZE(gMicPins); i++) {
        ULONG p    = gMicPins[i].Pin;
        ULONG mOff = 0x300UL + (p / 8UL) * 0x10UL;
        ULONG dOff = 0x000UL + (p / 32UL) * 0x10UL;
        ULONG oOff = 0x100UL + (p / 32UL) * 0x10UL;
        ULONG mSh  = (p % 8UL) * 4UL;
        ULONG bit  = 1UL << (p % 32UL);

        m_MicPinSaved[i][0] = (Rd32(m_Gpio, mOff) >> mSh) & 0xFUL;
        m_MicPinSaved[i][1] = ((Rd32(m_Gpio, dOff) & bit) != 0) ? 1UL : 0UL;
        m_MicPinSaved[i][2] = ((Rd32(m_Gpio, oOff) & bit) != 0) ? 1UL : 0UL;
    }

    for (i = 0; i < ARRAYSIZE(gMicPins); i++) {
        ULONG p    = gMicPins[i].Pin;
        ULONG mOff = 0x300UL + (p / 8UL) * 0x10UL;
        ULONG dOff = 0x000UL + (p / 32UL) * 0x10UL;
        ULONG oOff = 0x100UL + (p / 32UL) * 0x10UL;
        ULONG mSh  = (p % 8UL) * 4UL;
        ULONG bit  = 1UL << (p % 32UL);
        ULONG cur  = Rd32(m_Gpio, mOff);

        Wr32(m_Gpio, mOff, (cur & ~(0xFUL << mSh)) | (gMicPins[i].Mode << mSh));
        if (gMicPins[i].OutHigh != 0) {
            Wr32(m_Gpio, oOff + 4UL, bit);      /* DOUT SET = high */
            Wr32(m_Gpio, dOff + 4UL, bit);      /* DIR SET = output */
        }
    }

    m_MicPinsActive = TRUE;
    KaSleepMs(30);                              /* DMIC power settle */
}

VOID CKlimtAudioHw::MicPinsOffLocked()
{
    SIZE_T i;

    if (!m_MicPinsActive || !m_Gpio) {
        return;
    }
    for (i = ARRAYSIZE(gMicPins); i > 0; i--) {
        ULONG p    = gMicPins[i - 1].Pin;
        ULONG mOff = 0x300UL + (p / 8UL) * 0x10UL;
        ULONG dOff = 0x000UL + (p / 32UL) * 0x10UL;
        ULONG oOff = 0x100UL + (p / 32UL) * 0x10UL;
        ULONG mSh  = (p % 8UL) * 4UL;
        ULONG bit  = 1UL << (p % 32UL);
        ULONG cur;

        Wr32(m_Gpio, oOff + ((m_MicPinSaved[i - 1][2] != 0) ? 4UL : 8UL), bit);
        Wr32(m_Gpio, dOff + ((m_MicPinSaved[i - 1][1] != 0) ? 4UL : 8UL), bit);
        cur = Rd32(m_Gpio, mOff);
        Wr32(m_Gpio, mOff, (cur & ~(0xFUL << mSh)) | (m_MicPinSaved[i - 1][0] << mSh));
    }
    m_MicPinsActive = FALSE;
}

BOOLEAN CKlimtAudioHw::StartMicHwLocked()
{
    SIZE_T i;
    ULONG  k;

    if (m_MicHwOn) {
        return TRUE;
    }
    BOOLEAN FirstStart = (m_MicHwStarts == 0) ? TRUE : FALSE;
    if (FirstStart) {
        HANDLE Key;
        if (NT_SUCCESS(OpenParamsKey(&Key))) {
            RegSet(Key, L"GuardRunning", 1);
            (VOID)ZwFlushKey(Key);
            ZwClose(Key);
        }
    }

    if (!AcquireAfeGlobalLocked()) {
        if (FirstStart) { ClearGuardRunning(); }
        return FALSE;
    }

    for (i = 0; i < ARRAYSIZE(gMicAfeSaveRegs); i++) {
        m_MicAfeSaved[i] = Rd32(m_Afe, gMicAfeSaveRegs[i]);
    }
    for (i = 0; i < ARRAYSIZE(gMicSyncRegs); i++) {
        m_MicSyncSaved[i] = Rd32(m_Afe, gMicSyncRegs[i].Off);
    }

    m_CkD0Saved = Rd32(m_Cksys, KA_CK_CFG_D0);
    MicPinsOnLocked();
    Wr32(m_Cksys, KA_CK_CFG_D0 + 8UL, 0x00008080UL);    /* CLR bits 7, 15 */

    for (i = 0; i < ARRAYSIZE(gMicSyncRegs); i++) {
        if (Rd32(m_Afe, gMicSyncRegs[i].Off) != gMicSyncRegs[i].Val) {
            Wr32(m_Afe, gMicSyncRegs[i].Off, gMicSyncRegs[i].Val);
        }
    }

    for (i = 0; i < ARRAYSIZE(gMicAfeStart1); i++) {
        Wr32(m_Afe, gMicAfeStart1[i].Off, gMicAfeStart1[i].Val);
    }

    m_MicHwOn = TRUE;
    UpdateEngenLocked();

    for (i = 0; i < ARRAYSIZE(gMicAfeStart2); i++) {
        Wr32(m_Afe, gMicAfeStart2[i].Off, gMicAfeStart2[i].Val);
    }

    /* Zero Mic SRAM ring before enabling VUL9 DMA */
    for (k = 0; k < KA_MIC_RING_FRAMES * 2UL; k++) {
        Wr32(m_Sram, KA_MIC_SRAM_OFF + k * 4UL, 0);
    }

    /* Enable CM1 (BIT0) and VUL9 DMA (BIT28) */
    Wr32(m_Afe, KA_AFE_CM1_CON0,  Rd32(m_Afe, KA_AFE_CM1_CON0)  | (1UL << 0));
    Wr32(m_Afe, KA_AFE_VUL9_CON0, Rd32(m_Afe, KA_AFE_VUL9_CON0) | (1UL << 28));
    m_MicHwStarts++;
    if (FirstStart) {
        ClearGuardRunning();
    }
    return TRUE;
}

VOID CKlimtAudioHw::StopMicHwLocked()
{
    SIZE_T i;

    if (!m_MicHwOn) {
        return;
    }

    Wr32(m_Afe, KA_AFE_VUL9_CON0, Rd32(m_Afe, KA_AFE_VUL9_CON0) & ~(1UL << 28));
    Wr32(m_Afe, KA_AFE_CM1_CON0,  Rd32(m_Afe, KA_AFE_CM1_CON0)  & ~(1UL << 0));
    Wr32(m_Afe, KA_AFE_UL0_CON0,  Rd32(m_Afe, KA_AFE_UL0_CON0)  & ~(1UL << 0));
    Wr32(m_Afe, KA_AFE_UL1_CON0,  Rd32(m_Afe, KA_AFE_UL1_CON0)  & ~(1UL << 0));

    m_MicHwOn = FALSE;
    UpdateEngenLocked();

    for (i = 0; i < ARRAYSIZE(gMicSyncRegs); i++) {
        Wr32(m_Afe, gMicSyncRegs[i].Off, m_MicSyncSaved[i]);
    }
    for (i = 0; i < ARRAYSIZE(gMicAfeSaveRegs); i++) {
        Wr32(m_Afe, gMicAfeSaveRegs[i], m_MicAfeSaved[i]);
    }
    if ((m_CkD0Saved & 0x00008080UL) != 0) {
        Wr32(m_Cksys, KA_CK_CFG_D0 + 4UL, m_CkD0Saved & 0x00008080UL);
    }

    MicPinsOffLocked();
    ReleaseAfeGlobalLocked();
}

/* ---------------------------------------------------------------- lifecycle & power */
NTSTATUS CKlimtAudioHw::Initialize(_In_ PDEVICE_OBJECT DeviceObject)
{
    HANDLE Key;
    ULONG  Running = 0, Trips = 0;

    m_DeviceObject = DeviceObject;
    m_StartQpc     = KeQueryPerformanceCounter(&m_QpcFreq);
    m_State        = KA_STATE_INIT;

    m_DiagWorkItem = IoAllocateWorkItem(DeviceObject);
    m_Timer        = ExAllocateTimer(TimerCallbackThunk, this, EX_TIMER_HIGH_RESOLUTION);
    if (m_Timer == NULL) {
        m_Timer = ExAllocateTimer(TimerCallbackThunk, this, 0);
    }
    if (m_Timer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (NT_SUCCESS(OpenParamsKey(&Key))) {
        m_Mode       = RegGet(Key, L"Mode",       2);
        m_MaxGainQ15 = RegGet(Key, L"MaxGainQ15", KA_DEFAULT_MAX_GAIN_Q15);
        Running      = RegGet(Key, L"GuardRunning", 0);
        Trips        = RegGet(Key, L"GuardTrips",   0);

        ULONG MicDefDb = RegGet(Key, L"MicBoostDb", 24);
        if (MicDefDb <= 30) {
            m_MicVolDb[0] = (LONG)MicDefDb * 65536L;
            m_MicVolDb[1] = (LONG)MicDefDb * 65536L;
        }
        if (m_MaxGainQ15 > KA_HARD_CAP_GAIN_Q15) {
            m_MaxGainQ15 = KA_HARD_CAP_GAIN_Q15;
        }
        if (Running != 0) {
            Trips++;
        }
        m_GuardTrips = Trips;
        RegSet(Key, L"GuardTrips",   Trips);
        RegSet(Key, L"GuardRunning", (Trips >= 3UL) ? 0UL : 1UL);
        RegSet(Key, L"Version",      KA_VERSION);
        (VOID)ZwFlushKey(Key);
        ZwClose(Key);

        RecalcGainsLocked();

        if (Trips >= 3UL) {
            m_Mode  = 0;
            m_State = KA_STATE_GUARD_BLOCKED;
            WriteDiagnostics(TRUE);
            return STATUS_SUCCESS;      /* stay alive in virtual Mode 0 so diagnostics are readable */
        }
    }

    if (m_Mode == 0) {
        m_State = KA_STATE_MODE0;
        ClearGuardRunning();
        WriteDiagnostics(TRUE);
        return STATUS_SUCCESS;
    }

    if (!MapMmio()) {
        UnmapMmio();
        m_Mode  = 0;
        m_State = KA_STATE_MAP_FAIL;
        ClearGuardRunning();
        WriteDiagnostics(TRUE);
        return STATUS_SUCCESS;
    }

    ProbeHardwareReadOnly();
    if (m_Mode == 1) {
        m_State = KA_STATE_MODE1;
    } else if (!CheckAudioPowerOn()) {
        m_State = KA_STATE_NO_POWER;
    } else {
        m_State = KA_STATE_READY;
    }
    ClearGuardRunning();

    WriteDiagnostics(TRUE);
    return STATUS_SUCCESS;
}

VOID CKlimtAudioHw::Shutdown()
{
    KIRQL OldIrql;

    if (m_ShuttingDown) {
        return;
    }
    m_ShuttingDown = TRUE;

    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    m_Spk.Running  = FALSE;
    m_Spk.HwActive = FALSE;
    m_Mic.Running  = FALSE;
    m_Mic.HwActive = FALSE;
    m_TimerArmed   = FALSE;
    KeReleaseSpinLock(&m_PumpLock, OldIrql);

    if (m_Timer != NULL) {
        ExDeleteTimer(m_Timer, TRUE, TRUE, NULL);
        m_Timer = NULL;
    }

    KeWaitForSingleObject(&m_HwMutex, Executive, KernelMode, FALSE, NULL);
    StopSpeakerHwLocked();
    StopMicHwLocked();
    KeReleaseMutex(&m_HwMutex, FALSE);

    if (m_DiagWorkItem != NULL) {
        IoFreeWorkItem(m_DiagWorkItem);
        m_DiagWorkItem = NULL;
    }

    UnmapMmio();
    m_State = KA_STATE_STOPPED;
    ClearGuardRunning();
    WriteDiagnostics(TRUE);
}

STDMETHODIMP_(void) CKlimtAudioHw::PowerChangeState(_In_ POWER_STATE NewState)
{
    KIRQL OldIrql;

    if (NewState.DeviceState != PowerDeviceD0) {
        KeAcquireSpinLock(&m_PumpLock, &OldIrql);
        m_Spk.Running  = FALSE;
        m_Spk.HwActive = FALSE;
        m_Mic.Running  = FALSE;
        m_Mic.HwActive = FALSE;
        UpdateTimerStateLocked();
        KeReleaseSpinLock(&m_PumpLock, OldIrql);

        KeWaitForSingleObject(&m_HwMutex, Executive, KernelMode, FALSE, NULL);
        StopSpeakerHwLocked();
        StopMicHwLocked();
        KeReleaseMutex(&m_HwMutex, FALSE);
    }
}

STDMETHODIMP_(NTSTATUS) CKlimtAudioHw::QueryPowerChangeState(_In_ POWER_STATE NewStateQuery)
{
    UNREFERENCED_PARAMETER(NewStateQuery);
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtAudioHw::QueryDeviceCapabilities(
    _Inout_updates_bytes_(sizeof(DEVICE_CAPABILITIES)) PDEVICE_CAPABILITIES Caps)
{
    UNREFERENCED_PARAMETER(Caps);
    return STATUS_SUCCESS;
}

/* ---------------------------------------------------------------- Volume / Mute */
VOID CKlimtAudioHw::RecalcGainsLocked()
{
    for (ULONG c = 0; c < 2; c++) {
        m_SpkGainQ15[c] = m_SpkMute[c] ? 0UL : SpkDb16ToQ15(m_SpkVolDb[c], m_MaxGainQ15);
        m_MicGainQ8[c]  = m_MicMute[c] ? 0UL : MicDb16ToQ8(m_MicVolDb[c]);
    }
}

LONG CKlimtAudioHw::GetVolume(_In_ BOOLEAN IsCapture, _In_ LONG Channel)
{
    KIRQL OldIrql;
    ULONG Idx = (Channel == 1) ? 1UL : 0UL;
    LONG  Val;

    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    Val = IsCapture ? m_MicVolDb[Idx] : m_SpkVolDb[Idx];
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
    return Val;
}

VOID CKlimtAudioHw::SetVolume(_In_ BOOLEAN IsCapture, _In_ LONG Channel, _In_ LONG LevelDb16)
{
    KIRQL OldIrql;
    LONG  MinDb = IsCapture ? KA_MIC_VOL_MIN_DB : KA_SPK_VOL_MIN_DB;
    LONG  MaxDb = IsCapture ? KA_MIC_VOL_MAX_DB : KA_SPK_VOL_MAX_DB;

    if (LevelDb16 < MinDb) { LevelDb16 = MinDb; }
    if (LevelDb16 > MaxDb) { LevelDb16 = MaxDb; }

    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    if (Channel < 0) {
        if (IsCapture) { m_MicVolDb[0] = m_MicVolDb[1] = LevelDb16; }
        else           { m_SpkVolDb[0] = m_SpkVolDb[1] = LevelDb16; }
    } else if (Channel == 0 || Channel == 1) {
        if (IsCapture) { m_MicVolDb[Channel] = LevelDb16; }
        else           { m_SpkVolDb[Channel] = LevelDb16; }
    }
    RecalcGainsLocked();
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
}

BOOLEAN CKlimtAudioHw::GetMute(_In_ BOOLEAN IsCapture, _In_ LONG Channel)
{
    KIRQL   OldIrql;
    ULONG   Idx = (Channel == 1) ? 1UL : 0UL;
    BOOLEAN Val;

    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    Val = IsCapture ? m_MicMute[Idx] : m_SpkMute[Idx];
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
    return Val;
}

VOID CKlimtAudioHw::SetMute(_In_ BOOLEAN IsCapture, _In_ LONG Channel, _In_ BOOLEAN Muted)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    if (Channel < 0) {
        if (IsCapture) { m_MicMute[0] = m_MicMute[1] = Muted; }
        else           { m_SpkMute[0] = m_SpkMute[1] = Muted; }
    } else if (Channel == 0 || Channel == 1) {
        if (IsCapture) { m_MicMute[Channel] = Muted; }
        else           { m_SpkMute[Channel] = Muted; }
    }
    RecalcGainsLocked();
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
}

/* ---------------------------------------------------------------- Stream management */
VOID CKlimtAudioHw::UpdateTimerStateLocked()
{
    BOOLEAN Need = (m_Spk.Running || m_Mic.Running) ? TRUE : FALSE;

    if (m_Timer == NULL || m_ShuttingDown) {
        return;
    }
    if (Need && !m_TimerArmed) {
        EXT_SET_PARAMETERS Params;
        ExInitializeSetTimerParameters(&Params);
        Params.NoWakeTolerance = 0;
        ExSetTimer(m_Timer, -KA_TIMER_PERIOD_100NS, KA_TIMER_PERIOD_100NS, &Params);
        m_TimerArmed = TRUE;
    } else if (!Need && m_TimerArmed) {
        ExCancelTimer(m_Timer, NULL);
        m_TimerArmed = FALSE;
    }
}

NTSTATUS CKlimtAudioHw::AttachStream(
    _In_ BOOLEAN IsCapture,
    _In_ ULONG   BitsPerSample,
    _In_ PUCHAR  RamBuf,
    _In_ ULONG   BufBytes,
    _In_ ULONG   NotifCount)
{
    KIRQL            OldIrql;
    KA_STREAM_STATE *S = IsCapture ? &m_Mic : &m_Spk;
    ULONG            FrameBytes = (BitsPerSample / 8UL) * KA_CHANNELS;
    ULONG            PeriodBytes = (NotifCount > 0 && BufBytes >= NotifCount * FrameBytes) ? (BufBytes / NotifCount) : 0UL;
    ULONG            PeriodFrames = (PeriodBytes > 0) ? (PeriodBytes / FrameBytes) : (BufBytes / (2UL * FrameBytes));
    ULONG            Lead = PeriodFrames / 2UL;

    if (Lead < 192UL) { Lead = 192UL; }         /* >= 4 ms (2x timer period) */
    if (Lead > 384UL) { Lead = 384UL; }         /* <= 8 ms low latency */

    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    S->Attached        = TRUE;
    S->Running         = FALSE;
    S->HwActive        = FALSE;
    S->IsCapture       = IsCapture;
    S->BitsPerSample   = BitsPerSample;
    S->FrameBytes      = FrameBytes;
    S->RamBuf          = RamBuf;
    S->BufBytes        = BufBytes;
    S->NotifCount      = NotifCount;
    S->PeriodBytes     = PeriodBytes;
    S->LeadFrames      = Lead;
    S->LastHwFrame     = 0;
    S->SramWrFrame     = 0;
    S->RamCursorByte   = 0;
    S->LinearPlayBytes = 0;
    S->LinearWriteBytes = 0;
    S->FadePos         = 0;
    S->DcState[0]      = 0;
    S->DcState[1]      = 0;
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
    return STATUS_SUCCESS;
}

VOID CKlimtAudioHw::DetachStream(_In_ BOOLEAN IsCapture)
{
    KIRQL            OldIrql;
    KA_STREAM_STATE *S = IsCapture ? &m_Mic : &m_Spk;

    (VOID)SetStreamState(IsCapture, KSSTATE_STOP);

    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    S->Attached        = FALSE;
    S->RamBuf          = NULL;
    S->BufBytes        = 0;
    S->NotifCount      = 0;
    S->PeriodBytes     = 0;
    S->NotifEventCount = 0;
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
}

NTSTATUS CKlimtAudioHw::SetStreamState(_In_ BOOLEAN IsCapture, _In_ KSSTATE State)
{
    KIRQL            OldIrql;
    KA_STREAM_STATE *S = IsCapture ? &m_Mic : &m_Spk;
    BOOLEAN          HwOk = FALSE;

    if (State == KSSTATE_RUN) {
        KeWaitForSingleObject(&m_HwMutex, Executive, KernelMode, FALSE, NULL);
        if (m_Mode >= 2 && m_Afe != NULL && m_Sram != NULL) {
            HwOk = IsCapture ? StartMicHwLocked() : StartSpeakerHwLocked();
        }
        KeReleaseMutex(&m_HwMutex, FALSE);

        KeAcquireSpinLock(&m_PumpLock, &OldIrql);
        if (!S->Attached || S->RamBuf == NULL || S->BufBytes == 0) {
            KeReleaseSpinLock(&m_PumpLock, OldIrql);
            if (HwOk) {
                KeWaitForSingleObject(&m_HwMutex, Executive, KernelMode, FALSE, NULL);
                if (IsCapture) { StopMicHwLocked(); } else { StopSpeakerHwLocked(); }
                KeReleaseMutex(&m_HwMutex, FALSE);
            }
            return STATUS_INVALID_DEVICE_STATE;
        }

        S->HwActive = HwOk;
        S->Running  = TRUE;
        S->FadePos  = 0;
        S->DcState[0] = 0;
        S->DcState[1] = 0;
        S->QpcStart   = KeQueryPerformanceCounter(&S->QpcFreq);
        S->VirtFramesBase = S->LinearPlayBytes / (ULONG64)S->FrameBytes;

        if (HwOk) {
            if (!IsCapture) {
                ULONG Cur = Rd32(m_Afe, KA_AFE_DL24_CUR);
                ULONG Rd  = (Cur >= KA_SPK_SRAM_PA && Cur <= KA_SPK_SRAM_END_PA) ? ((Cur - KA_SPK_SRAM_PA) / 8UL) : 0UL;
                S->LastHwFrame = Rd;
                S->SramWrFrame = (Rd + 16UL) & (KA_SPK_RING_FRAMES - 1UL);
                S->RamCursorByte = (ULONG)(S->LinearPlayBytes % (ULONG64)S->BufBytes);
                S->LinearWriteBytes = S->LinearPlayBytes;
                m_SpkStarts++;
                /* Prime initial LeadFrames immediately */
                PumpSpeakerLocked();
            } else {
                ULONG Cur = Rd32(m_Afe, KA_AFE_VUL9_CUR);
                ULONG Wr  = (Cur >= KA_MIC_SRAM_PA && Cur <= KA_MIC_SRAM_END_PA) ? ((Cur - KA_MIC_SRAM_PA) / 8UL) : 0UL;
                S->LastHwFrame = Wr;
                S->RamCursorByte = (ULONG)(S->LinearWriteBytes % (ULONG64)S->BufBytes);
                m_MicStarts++;
            }
        } else {
            if (!IsCapture) { m_SpkStarts++; } else { m_MicStarts++; }
        }

        UpdateTimerStateLocked();
        KeReleaseSpinLock(&m_PumpLock, OldIrql);
        WriteDiagnostics(FALSE);
        return STATUS_SUCCESS;
    }

    /* PAUSE / ACQUIRE / STOP: stop pump first under SpinLock so timer never touches stopped HW */
    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    S->Running  = FALSE;
    S->HwActive = FALSE;
    if (State == KSSTATE_STOP || State == KSSTATE_ACQUIRE) {
        S->RamCursorByte    = 0;
        S->LinearPlayBytes  = 0;
        S->LinearWriteBytes = 0;
        S->FadePos          = 0;
        S->DcState[0]       = 0;
        S->DcState[1]       = 0;
    }
    UpdateTimerStateLocked();
    KeReleaseSpinLock(&m_PumpLock, OldIrql);

    KeWaitForSingleObject(&m_HwMutex, Executive, KernelMode, FALSE, NULL);
    if (IsCapture) {
        StopMicHwLocked();
    } else {
        StopSpeakerHwLocked();
    }
    KeReleaseMutex(&m_HwMutex, FALSE);

    WriteDiagnostics(FALSE);
    return STATUS_SUCCESS;
}

VOID CKlimtAudioHw::GetStreamPosition(_In_ BOOLEAN IsCapture, _Out_ PKSAUDIO_POSITION Pos)
{
    KIRQL            OldIrql;
    KA_STREAM_STATE *S = IsCapture ? &m_Mic : &m_Spk;

    RtlZeroMemory(Pos, sizeof(*Pos));
    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    if (S->BufBytes > 0) {
        if (S->Running) {
            if (IsCapture) { PumpMicLocked(); } else { PumpSpeakerLocked(); }
        }
        Pos->PlayOffset  = S->LinearPlayBytes  % (ULONG64)S->BufBytes;
        Pos->WriteOffset = S->LinearWriteBytes % (ULONG64)S->BufBytes;
    }
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
}

NTSTATUS CKlimtAudioHw::RegisterNotifEvent(_In_ BOOLEAN IsCapture, _In_ PKEVENT Event)
{
    KIRQL            OldIrql;
    KA_STREAM_STATE *S = IsCapture ? &m_Mic : &m_Spk;
    NTSTATUS         St = STATUS_INSUFFICIENT_RESOURCES;

    if (Event == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    for (ULONG i = 0; i < S->NotifEventCount; i++) {
        if (S->NotifEvents[i] == Event) {
            KeReleaseSpinLock(&m_PumpLock, OldIrql);
            return STATUS_SUCCESS;
        }
    }
    if (S->NotifEventCount < KA_MAX_NOTIF_EVENTS) {
        S->NotifEvents[S->NotifEventCount++] = Event;
        St = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
    return St;
}

NTSTATUS CKlimtAudioHw::UnregisterNotifEvent(_In_ BOOLEAN IsCapture, _In_ PKEVENT Event)
{
    KIRQL            OldIrql;
    KA_STREAM_STATE *S = IsCapture ? &m_Mic : &m_Spk;
    NTSTATUS         St = STATUS_NOT_FOUND;

    if (Event == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    for (ULONG i = 0; i < S->NotifEventCount; i++) {
        if (S->NotifEvents[i] == Event) {
            for (ULONG j = i + 1; j < S->NotifEventCount; j++) {
                S->NotifEvents[j - 1] = S->NotifEvents[j];
            }
            S->NotifEventCount--;
            S->NotifEvents[S->NotifEventCount] = NULL;
            St = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&m_PumpLock, OldIrql);
    return St;
}

/* ---------------------------------------------------------------- High-res 2 ms audio pump */
VOID CKlimtAudioHw::FireNotificationsLocked(
    _Inout_ KA_STREAM_STATE *S,
    _In_    ULONG64          OldLinear,
    _In_    ULONG64          NewLinear)
{
    if (S->PeriodBytes == 0 || S->NotifEventCount == 0 || NewLinear <= OldLinear) {
        return;
    }
    if ((OldLinear / (ULONG64)S->PeriodBytes) != (NewLinear / (ULONG64)S->PeriodBytes)) {
        for (ULONG i = 0; i < S->NotifEventCount; i++) {
            if (S->NotifEvents[i] != NULL) {
                KeSetEvent(S->NotifEvents[i], IO_NO_INCREMENT, FALSE);
            }
        }
    }
}

VOID CKlimtAudioHw::PumpSpeakerLocked()
{
    KA_STREAM_STATE *S = &m_Spk;
    ULONG64          OldPlay = S->LinearPlayBytes;

    if (!S->Running || S->RamBuf == NULL || S->BufBytes == 0) {
        return;
    }

    if (!S->HwActive) {
        /* Virtual 48 kHz QPC clock (Mode 0/1 or power-off fallback) */
        LARGE_INTEGER Now = KeQueryPerformanceCounter(NULL);
        ULONG64 ElapsedFrames = (S->QpcFreq.QuadPart > 0)
            ? (ULONG64)(((Now.QuadPart - S->QpcStart.QuadPart) * (LONGLONG)KA_SAMPLE_RATE) / S->QpcFreq.QuadPart)
            : 0ULL;
        ULONG64 NewPlay = (S->VirtFramesBase + ElapsedFrames) * (ULONG64)S->FrameBytes;
        if (NewPlay > S->LinearPlayBytes) {
            S->LinearPlayBytes  = NewPlay;
            S->LinearWriteBytes = NewPlay;
            FireNotificationsLocked(S, OldPlay, NewPlay);
        }
        m_SpkTicks++;
        return;
    }

    ULONG Cur = Rd32(m_Afe, KA_AFE_DL24_CUR);
    m_SpkCur  = Cur;
    if (Cur < KA_SPK_SRAM_PA || Cur > KA_SPK_SRAM_END_PA) {
        return;
    }

    ULONG HwRd   = (Cur - KA_SPK_SRAM_PA) / 8UL;
    ULONG Delta  = (HwRd - S->LastHwFrame) & (KA_SPK_RING_FRAMES - 1UL);
    S->LastHwFrame = HwRd;

    if (Delta > 0) {
        S->LinearPlayBytes += (ULONG64)Delta * (ULONG64)S->FrameBytes;
        FireNotificationsLocked(S, OldPlay, S->LinearPlayBytes);
    }

    /* Keep S->LeadFrames (4..8 ms) queued ahead of HwRd in AFE SRAM */
    ULONG Queued = (S->SramWrFrame - HwRd) & (KA_SPK_RING_FRAMES - 1UL);
    if (Queued >= KA_SPK_RING_FRAMES - 64UL) {
        /* Underrun recovery: snap write pointer right ahead of HwRd */
        S->SramWrFrame = (HwRd + 16UL) & (KA_SPK_RING_FRAMES - 1UL);
        Queued = 16UL;
    }

    if (Queued < S->LeadFrames) {
        ULONG Need  = S->LeadFrames - Queued;
        ULONG GainL = m_SpkGainQ15[0];
        ULONG GainR = m_SpkGainQ15[1];

        for (ULONG n = 0; n < Need; n++) {
            LONG L, R;
            if (S->BitsPerSample == 32) {
                const LONG *Src32 = (const LONG *)(S->RamBuf + S->RamCursorByte);
                L = Src32[0] >> 16;
                R = Src32[1] >> 16;
            } else {
                const SHORT *Src16 = (const SHORT *)(S->RamBuf + S->RamCursorByte);
                L = (LONG)Src16[0];
                R = (LONG)Src16[1];
            }

            if (S->FadePos < KA_FADE_FRAMES) {
                L = (L * (LONG)S->FadePos) / (LONG)KA_FADE_FRAMES;
                R = (R * (LONG)S->FadePos) / (LONG)KA_FADE_FRAMES;
                S->FadePos++;
            }

            L = (L * (LONG)GainL) >> 15;
            R = (R * (LONG)GainR) >> 15;

            /* MT6991 DL_24CH S32_LE: 16-bit audio placed in upper 16 bits */
            ULONG OutOff = KA_SPK_SRAM_OFF + S->SramWrFrame * 8UL;
            Wr32(m_Sram, OutOff,       (ULONG)(L << 16));
            Wr32(m_Sram, OutOff + 4UL, (ULONG)(R << 16));

            S->SramWrFrame   = (S->SramWrFrame + 1UL) & (KA_SPK_RING_FRAMES - 1UL);
            S->RamCursorByte += S->FrameBytes;
            if (S->RamCursorByte >= S->BufBytes) {
                S->RamCursorByte -= S->BufBytes;
            }
            S->LinearWriteBytes += (ULONG64)S->FrameBytes;
        }
    }

    m_SpkTicks++;
}

VOID CKlimtAudioHw::PumpMicLocked()
{
    KA_STREAM_STATE *S = &m_Mic;
    ULONG64          OldWr = S->LinearWriteBytes;

    if (!S->Running || S->RamBuf == NULL || S->BufBytes == 0) {
        return;
    }

    if (!S->HwActive) {
        /* Virtual 48 kHz QPC silence fallback */
        LARGE_INTEGER Now = KeQueryPerformanceCounter(NULL);
        ULONG64 ElapsedFrames = (S->QpcFreq.QuadPart > 0)
            ? (ULONG64)(((Now.QuadPart - S->QpcStart.QuadPart) * (LONGLONG)KA_SAMPLE_RATE) / S->QpcFreq.QuadPart)
            : 0ULL;
        ULONG64 NewBytes = (S->VirtFramesBase + ElapsedFrames) * (ULONG64)S->FrameBytes;
        if (NewBytes > S->LinearWriteBytes) {
            ULONG64 DeltaB = NewBytes - S->LinearWriteBytes;
            if (DeltaB > (ULONG64)S->BufBytes) {
                RtlZeroMemory(S->RamBuf, S->BufBytes);
                S->RamCursorByte = (ULONG)(NewBytes % (ULONG64)S->BufBytes);
            } else {
                ULONG Rem = (ULONG)DeltaB;
                while (Rem > 0) {
                    ULONG Chunk = S->BufBytes - S->RamCursorByte;
                    if (Chunk > Rem) { Chunk = Rem; }
                    RtlZeroMemory(S->RamBuf + S->RamCursorByte, Chunk);
                    S->RamCursorByte += Chunk;
                    if (S->RamCursorByte >= S->BufBytes) { S->RamCursorByte = 0; }
                    Rem -= Chunk;
                }
            }
            S->LinearWriteBytes = NewBytes;
            S->LinearPlayBytes  = NewBytes;
            FireNotificationsLocked(S, OldWr, NewBytes);
        }
        m_MicTicks++;
        return;
    }

    ULONG Cur = Rd32(m_Afe, KA_AFE_VUL9_CUR);
    m_MicCur  = Cur;
    if (Cur < KA_MIC_SRAM_PA || Cur > KA_MIC_SRAM_END_PA) {
        return;
    }

    ULONG HwWr      = (Cur - KA_MIC_SRAM_PA) / 8UL;
    ULONG NewFrames = (HwWr - S->LastHwFrame) & (KA_MIC_RING_FRAMES - 1UL);
    if (NewFrames == 0) {
        m_MicTicks++;
        return;
    }
    if (NewFrames > KA_MIC_RING_FRAMES - 64UL) {
        /* Overrun guard: skip stale frames, take latest 512 */
        S->LastHwFrame = (HwWr - 512UL) & (KA_MIC_RING_FRAMES - 1UL);
        NewFrames      = 512UL;
    }

    ULONG GainL = m_MicGainQ8[0];
    ULONG GainR = m_MicGainQ8[1];

    for (ULONG n = 0; n < NewFrames; n++) {
        ULONG InOff = KA_MIC_SRAM_OFF + S->LastHwFrame * 8UL;
        ULONG RawL  = Rd32(m_Sram, InOff);
        ULONG RawR  = Rd32(m_Sram, InOff + 4UL);

        /* Sign-extend S24_LE (bit 23 is sign) */
        LONG S24L = ((LONG)(RawL << 8)) >> 8;
        LONG S24R = ((LONG)(RawR << 8)) >> 8;

        /* Track raw peak amplitude for diagnostics */
        ULONG AbsL = (S24L < 0) ? (ULONG)(-S24L) : (ULONG)S24L;
        ULONG AbsR = (S24R < 0) ? (ULONG)(-S24R) : (ULONG)S24R;
        ULONG Pk   = (AbsL > AbsR) ? AbsL : AbsR;
        if (Pk > m_MicPeak) {
            m_MicPeak = Pk;
        }

        /* Lightweight 1st-order DC blocker (tau ~ 42 ms @ 48 kHz) */
        LONGLONG DiffL = ((LONGLONG)S24L << 8) - S->DcState[0];
        LONGLONG DiffR = ((LONGLONG)S24R << 8) - S->DcState[1];
        S->DcState[0] += (DiffL >> 11);
        S->DcState[1] += (DiffR >> 11);
        LONG AcL = (LONG)(DiffL >> 8);
        LONG AcR = (LONG)(DiffR >> 8);

        /* Convert S24 -> S16 (>> 8) and apply Q8 capture boost */
        LONGLONG OutL = ((LONGLONG)(AcL >> 8) * (LONGLONG)GainL) >> 8;
        LONGLONG OutR = ((LONGLONG)(AcR >> 8) * (LONGLONG)GainR) >> 8;
        if (OutL >  32767LL) { OutL =  32767LL; }
        if (OutL < -32767LL) { OutL = -32767LL; }
        if (OutR >  32767LL) { OutR =  32767LL; }
        if (OutR < -32767LL) { OutR = -32767LL; }

        if (S->BitsPerSample == 32) {
            LONG *Dst32 = (LONG *)(S->RamBuf + S->RamCursorByte);
            Dst32[0] = ((LONG)OutL) << 16;
            Dst32[1] = ((LONG)OutR) << 16;
        } else {
            SHORT *Dst16 = (SHORT *)(S->RamBuf + S->RamCursorByte);
            Dst16[0] = (SHORT)OutL;
            Dst16[1] = (SHORT)OutR;
        }

        S->LastHwFrame   = (S->LastHwFrame + 1UL) & (KA_MIC_RING_FRAMES - 1UL);
        S->RamCursorByte += S->FrameBytes;
        if (S->RamCursorByte >= S->BufBytes) {
            S->RamCursorByte -= S->BufBytes;
        }
        S->LinearWriteBytes += (ULONG64)S->FrameBytes;
    }

    S->LinearPlayBytes = S->LinearWriteBytes;
    FireNotificationsLocked(S, OldWr, S->LinearWriteBytes);
    m_MicTicks++;
}

VOID CKlimtAudioHw::TimerCallbackThunk(_In_ PEX_TIMER Timer, _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Timer);
    CKlimtAudioHw *Self = (CKlimtAudioHw *)Context;
    if (Self != NULL) {
        Self->OnTimerTick();
    }
}

VOID CKlimtAudioHw::OnTimerTick()
{
    KIRQL   OldIrql;
    BOOLEAN FlushDiag = FALSE;

    KeAcquireSpinLock(&m_PumpLock, &OldIrql);
    if (!m_ShuttingDown) {
        if (m_Spk.Running) {
            PumpSpeakerLocked();
        }
        if (m_Mic.Running) {
            PumpMicLocked();
        }
        m_LastDiagTickMs += 2UL;
        if (m_LastDiagTickMs >= 5000UL) {
            m_LastDiagTickMs = 0;
            FlushDiag = TRUE;
        }
    }
    KeReleaseSpinLock(&m_PumpLock, OldIrql);

    if (FlushDiag) {
        QueueDiagFlush();
    }
}
