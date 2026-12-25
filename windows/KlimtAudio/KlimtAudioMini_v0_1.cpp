// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  KlimtAudioMini_v0_1.cpp - PortCls WaveRT & Topology miniports + adapter entry points
  for Xiaomi 15T Pro "klimt" (Speaker: SIA9187 x2, Microphone: Dual DMIC), pIMP project.
*/

#define INITGUID
#include "KlimtAudio_v0_1.h"

UNICODE_STRING gKaRegPath;
static WCHAR   gKaRegPathBuf[256];

/* ---------------------------------------------------------------- shared format validation */
static BOOLEAN KaExtractPcmFormat(
    _In_  PKSDATAFORMAT DataFormat,
    _Out_ PULONG        OutBitsPerSample)
{
    *OutBitsPerSample = 0;
    if (DataFormat == NULL ||
        !IsEqualGUIDAligned(DataFormat->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) ||
        !IsEqualGUIDAligned(DataFormat->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ||
        !IsEqualGUIDAligned(DataFormat->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX))
    {
        return FALSE;
    }
    if (DataFormat->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX)) {
        return FALSE;
    }

    const WAVEFORMATEX *Wfx = &((const KSDATAFORMAT_WAVEFORMATEX *)DataFormat)->WaveFormatEx;
    if (Wfx->nSamplesPerSec != KA_SAMPLE_RATE || Wfx->nChannels != KA_CHANNELS) {
        return FALSE;
    }
    if (Wfx->wBitsPerSample != 16 && Wfx->wBitsPerSample != 32) {
        return FALSE;
    }
    if (Wfx->wFormatTag == WAVE_FORMAT_PCM) {
        *OutBitsPerSample = Wfx->wBitsPerSample;
        return TRUE;
    }
    if (Wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        DataFormat->FormatSize >= sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE))
    {
        const WAVEFORMATEXTENSIBLE *Wfxe = (const WAVEFORMATEXTENSIBLE *)Wfx;
        if (IsEqualGUIDAligned(Wfxe->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            *OutBitsPerSample = Wfx->wBitsPerSample;
            return TRUE;
        }
    }
    return FALSE;
}

/* ============================================================================
   WaveRT Stream (IMiniportWaveRTStreamNotification)
   ============================================================================ */
class CKlimtWaveRTStream : public CUnknown, public IMiniportWaveRTStreamNotification {
public:
    DECLARE_STD_UNKNOWN();
    CKlimtWaveRTStream(_In_opt_ PUNKNOWN OuterUnknown);
    virtual ~CKlimtWaveRTStream();

    NTSTATUS Init(
        _In_ CKlimtAudioHw    *Hw,
        _In_ PPORTWAVERTSTREAM PortStream,
        _In_ BOOLEAN           IsCapture,
        _In_ ULONG             BitsPerSample);

    IMP_IMiniportWaveRTStream;
    IMP_IMiniportWaveRTStreamNotification;

private:
    NTSTATUS AllocBufferCommon(
        _In_  ULONG                NotifCount,
        _In_  ULONG                RequestedSize,
        _Out_ PMDL                *AudioBufferMdl,
        _Out_ ULONG               *ActualSize,
        _Out_ ULONG               *OffsetFromFirstPage,
        _Out_ MEMORY_CACHING_TYPE *CacheType);
    VOID FreeBufferCommon(_In_opt_ PMDL AudioBufferMdl);

    CKlimtAudioHw    *m_Hw;
    PPORTWAVERTSTREAM m_PortStream;
    BOOLEAN           m_IsCapture;
    ULONG             m_BitsPerSample;
    KSSTATE           m_State;
    PMDL              m_Mdl;
    PVOID             m_MappedBase;
    ULONG             m_BufBytes;
};

CKlimtWaveRTStream::CKlimtWaveRTStream(_In_opt_ PUNKNOWN OuterUnknown)
    : CUnknown(OuterUnknown)
{
    m_Hw            = NULL;
    m_PortStream    = NULL;
    m_IsCapture     = FALSE;
    m_BitsPerSample = 16;
    m_State         = KSSTATE_STOP;
    m_Mdl           = NULL;
    m_MappedBase    = NULL;
    m_BufBytes      = 0;
}

CKlimtWaveRTStream::~CKlimtWaveRTStream()
{
    if (m_Hw != NULL) {
        m_Hw->DetachStream(m_IsCapture);
    }
    FreeBufferCommon(m_Mdl);
    if (m_PortStream != NULL) {
        m_PortStream->Release();
        m_PortStream = NULL;
    }
    if (m_Hw != NULL) {
        m_Hw->Release();
        m_Hw = NULL;
    }
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::NonDelegatingQueryInterface(
    _In_         REFIID  Riid,
    _COM_Outptr_ PVOID  *Object)
{
    if (Object == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (IsEqualGUIDAligned(Riid, IID_IUnknown)) {
        *Object = PVOID(PUNKNOWN(PMINIPORTWAVERTSTREAMNOTIFICATION(this)));
    } else if (IsEqualGUIDAligned(Riid, IID_IMiniportWaveRTStream)) {
        *Object = PVOID(PMINIPORTWAVERTSTREAM(this));
    } else if (IsEqualGUIDAligned(Riid, IID_IMiniportWaveRTStreamNotification)) {
        *Object = PVOID(PMINIPORTWAVERTSTREAMNOTIFICATION(this));
    } else {
        *Object = NULL;
        return STATUS_NOINTERFACE;
    }
    PUNKNOWN(*Object)->AddRef();
    return STATUS_SUCCESS;
}

NTSTATUS CKlimtWaveRTStream::Init(
    _In_ CKlimtAudioHw    *Hw,
    _In_ PPORTWAVERTSTREAM PortStream,
    _In_ BOOLEAN           IsCapture,
    _In_ ULONG             BitsPerSample)
{
    m_Hw            = Hw;
    m_PortStream    = PortStream;
    m_IsCapture     = IsCapture;
    m_BitsPerSample = BitsPerSample;
    m_Hw->AddRef();
    m_PortStream->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::SetFormat(_In_ PKSDATAFORMAT DataFormat)
{
    ULONG Bits = 0;
    if (!KaExtractPcmFormat(DataFormat, &Bits)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (m_State == KSSTATE_RUN) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    m_BitsPerSample = Bits;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::SetState(_In_ KSSTATE State)
{
    NTSTATUS St = m_Hw->SetStreamState(m_IsCapture, State);
    if (NT_SUCCESS(St)) {
        m_State = State;
    }
    return St;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::GetPosition(_Out_ PKSAUDIO_POSITION Position)
{
    if (Position == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    m_Hw->GetStreamPosition(m_IsCapture, Position);
    return STATUS_SUCCESS;
}

NTSTATUS CKlimtWaveRTStream::AllocBufferCommon(
    _In_  ULONG                NotifCount,
    _In_  ULONG                RequestedSize,
    _Out_ PMDL                *AudioBufferMdl,
    _Out_ ULONG               *ActualSize,
    _Out_ ULONG               *OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE *CacheType)
{
    ULONG FrameBytes = (m_BitsPerSample / 8UL) * KA_CHANNELS;
    ULONG Align      = (NotifCount > 0) ? (NotifCount * FrameBytes) : FrameBytes;
    ULONG Size       = RequestedSize;

    if (Align == 0) { Align = FrameBytes; }
    if (Size < 1920UL)          { Size = 1920UL; }      /* >= 10 ms @ 48 kHz 16-bit stereo */
    if (Size > 256UL * 1024UL)  { Size = 256UL * 1024UL; }
    Size = ((Size + Align - 1UL) / Align) * Align;

    PHYSICAL_ADDRESS HighAddr;
    HighAddr.QuadPart = (LONGLONG)0xFFFFFFFFFFFFFFFFULL;

    PMDL Mdl = m_PortStream->AllocatePagesForMdl(HighAddr, Size);
    if (Mdl == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    PVOID Base = m_PortStream->MapAllocatedPages(Mdl, MmCached);
    if (Base == NULL) {
        m_PortStream->FreePagesFromMdl(Mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Base, Size);
    m_Mdl        = Mdl;
    m_MappedBase = Base;
    m_BufBytes   = Size;

    (VOID)m_Hw->AttachStream(m_IsCapture, m_BitsPerSample, (PUCHAR)Base, Size, NotifCount);

    *AudioBufferMdl      = Mdl;
    *ActualSize          = Size;
    *OffsetFromFirstPage = 0;
    *CacheType           = MmCached;
    return STATUS_SUCCESS;
}

VOID CKlimtWaveRTStream::FreeBufferCommon(_In_opt_ PMDL AudioBufferMdl)
{
    if (m_Hw != NULL) {
        m_Hw->DetachStream(m_IsCapture);
    }
    if (m_MappedBase != NULL && m_Mdl != NULL) {
        m_PortStream->UnmapAllocatedPages(m_MappedBase, m_Mdl);
        m_MappedBase = NULL;
    }
    if (AudioBufferMdl != NULL) {
        m_PortStream->FreePagesFromMdl(AudioBufferMdl);
        if (AudioBufferMdl == m_Mdl) {
            m_Mdl = NULL;
        }
    } else if (m_Mdl != NULL) {
        m_PortStream->FreePagesFromMdl(m_Mdl);
        m_Mdl = NULL;
    }
    m_BufBytes = 0;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::AllocateAudioBuffer(
    _In_  ULONG                RequestedSize,
    _Out_ PMDL                *AudioBufferMdl,
    _Out_ ULONG               *ActualSize,
    _Out_ ULONG               *OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE *CacheType)
{
    return AllocBufferCommon(0, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CKlimtWaveRTStream::FreeAudioBuffer(
    _In_opt_ PMDL  AudioBufferMdl,
    _In_     ULONG BufferSize)
{
    UNREFERENCED_PARAMETER(BufferSize);
    FreeBufferCommon(AudioBufferMdl);
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::AllocateBufferWithNotification(
    _In_  ULONG                NotificationCount,
    _In_  ULONG                RequestedSize,
    _Out_ PMDL                *AudioBufferMdl,
    _Out_ ULONG               *ActualSize,
    _Out_ ULONG               *OffsetFromFirstPage,
    _Out_ MEMORY_CACHING_TYPE *CacheType)
{
    if (NotificationCount == 0 || NotificationCount > 4) {
        return STATUS_INVALID_PARAMETER;
    }
    return AllocBufferCommon(NotificationCount, RequestedSize, AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

STDMETHODIMP_(VOID) CKlimtWaveRTStream::FreeBufferWithNotification(
    _In_ PMDL  AudioBufferMdl,
    _In_ ULONG BufferSize)
{
    UNREFERENCED_PARAMETER(BufferSize);
    FreeBufferCommon(AudioBufferMdl);
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::RegisterNotificationEvent(_In_ PKEVENT NotificationEvent)
{
    return m_Hw->RegisterNotifEvent(m_IsCapture, NotificationEvent);
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::UnregisterNotificationEvent(_In_ PKEVENT NotificationEvent)
{
    return m_Hw->UnregisterNotifEvent(m_IsCapture, NotificationEvent);
}

STDMETHODIMP_(VOID) CKlimtWaveRTStream::GetHWLatency(_Out_ KSRTAUDIO_HWLATENCY *HwLatency)
{
    if (HwLatency != NULL) {
        ULONG FrameBytes = (m_BitsPerSample / 8UL) * KA_CHANNELS;
        HwLatency->FifoSize     = m_IsCapture ? (192UL * FrameBytes) : (240UL * FrameBytes);
        HwLatency->ChipsetDelay = 0;
        HwLatency->CodecDelay   = 8;
    }
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::GetPositionRegister(_Out_ KSRTAUDIO_HWREGISTER *Register)
{
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRTStream::GetClockRegister(_Out_ KSRTAUDIO_HWREGISTER *Register)
{
    UNREFERENCED_PARAMETER(Register);
    return STATUS_NOT_SUPPORTED;
}

/* ============================================================================
   WaveRT Miniport (IMiniportWaveRT) - Speaker (Render) & Mic (Capture)
   ============================================================================ */
static KSDATARANGE_AUDIO gWaveDataRangePcm16 = {
    {
        sizeof(KSDATARANGE_AUDIO),
        0,
        0,
        0,
        STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
        STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM),
        STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)
    },
    KA_CHANNELS,
    16,
    16,
    KA_SAMPLE_RATE,
    KA_SAMPLE_RATE
};

static PKSDATARANGE gWaveHostRanges[] = {
    (PKSDATARANGE)&gWaveDataRangePcm16
};

static KSDATARANGE gWaveBridgeRange = {
    sizeof(KSDATARANGE),
    0,
    0,
    0,
    STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO),
    STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG),
    STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE)
};

static PKSDATARANGE gWaveBridgeRanges[] = {
    &gWaveBridgeRange
};

/* Speaker WaveRT descriptor: Pin 0 = Host Sink (IN), Pin 1 = Bridge (OUT) */
static PCPIN_DESCRIPTOR gSpkWavePins[] = {
    {
        1, 1, 0, NULL,
        {
            0, NULL, 0, NULL,
            ARRAYSIZE(gWaveHostRanges), gWaveHostRanges,
            KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_SINK,
            &KSCATEGORY_AUDIO, NULL, 0
        }
    },
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            ARRAYSIZE(gWaveBridgeRanges), gWaveBridgeRanges,
            KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_SPEAKER, NULL, 0
        }
    }
};

static PCNODE_DESCRIPTOR gSpkWaveNodes[] = {
    { 0, NULL, &KSNODETYPE_DAC, NULL }
};

static PCCONNECTION_DESCRIPTOR gSpkWaveConns[] = {
    { PCFILTER_NODE, 0, 0, 1 },
    { 0, 0, PCFILTER_NODE, 1 }
};

static PCFILTER_DESCRIPTOR gSpkWaveFilterDesc = {
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR),  ARRAYSIZE(gSpkWavePins),  gSpkWavePins,
    sizeof(PCNODE_DESCRIPTOR), ARRAYSIZE(gSpkWaveNodes), gSpkWaveNodes,
    ARRAYSIZE(gSpkWaveConns),  gSpkWaveConns,
    0, NULL
};

/* Mic WaveRT descriptor: Pin 0 = Bridge (IN), Pin 1 = Host Capture (OUT) */
static PCPIN_DESCRIPTOR gMicWavePins[] = {
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            ARRAYSIZE(gWaveBridgeRanges), gWaveBridgeRanges,
            KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_MICROPHONE, NULL, 0
        }
    },
    {
        1, 1, 0, NULL,
        {
            0, NULL, 0, NULL,
            ARRAYSIZE(gWaveHostRanges), gWaveHostRanges,
            KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_SINK,
            &KSCATEGORY_AUDIO, NULL, 0
        }
    }
};

static PCNODE_DESCRIPTOR gMicWaveNodes[] = {
    { 0, NULL, &KSNODETYPE_ADC, NULL }
};

static PCCONNECTION_DESCRIPTOR gMicWaveConns[] = {
    { PCFILTER_NODE, 0, 0, 1 },
    { 0, 0, PCFILTER_NODE, 1 }
};

static PCFILTER_DESCRIPTOR gMicWaveFilterDesc = {
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR),  ARRAYSIZE(gMicWavePins),  gMicWavePins,
    sizeof(PCNODE_DESCRIPTOR), ARRAYSIZE(gMicWaveNodes), gMicWaveNodes,
    ARRAYSIZE(gMicWaveConns),  gMicWaveConns,
    0, NULL
};

class CKlimtWaveRT : public CUnknown, public IMiniportWaveRT {
public:
    DECLARE_STD_UNKNOWN();
    CKlimtWaveRT(_In_opt_ PUNKNOWN OuterUnknown, _In_ CKlimtAudioHw *Hw, _In_ BOOLEAN IsCapture);
    virtual ~CKlimtWaveRT();

    IMP_IMiniportWaveRT;

private:
    CKlimtAudioHw *m_Hw;
    PPORTWAVERT    m_Port;
    BOOLEAN        m_IsCapture;
};

CKlimtWaveRT::CKlimtWaveRT(_In_opt_ PUNKNOWN OuterUnknown, _In_ CKlimtAudioHw *Hw, _In_ BOOLEAN IsCapture)
    : CUnknown(OuterUnknown), m_Hw(Hw), m_Port(NULL), m_IsCapture(IsCapture)
{
    if (m_Hw != NULL) {
        m_Hw->AddRef();
    }
}

CKlimtWaveRT::~CKlimtWaveRT()
{
    if (m_Port != NULL) {
        m_Port->Release();
        m_Port = NULL;
    }
    if (m_Hw != NULL) {
        m_Hw->Release();
        m_Hw = NULL;
    }
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRT::NonDelegatingQueryInterface(
    _In_         REFIID  Riid,
    _COM_Outptr_ PVOID  *Object)
{
    if (Object == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (IsEqualGUIDAligned(Riid, IID_IUnknown)) {
        *Object = PVOID(PUNKNOWN(PMINIPORTWAVERT(this)));
    } else if (IsEqualGUIDAligned(Riid, IID_IMiniport)) {
        *Object = PVOID(PMINIPORT(this));
    } else if (IsEqualGUIDAligned(Riid, IID_IMiniportWaveRT)) {
        *Object = PVOID(PMINIPORTWAVERT(this));
    } else {
        *Object = NULL;
        return STATUS_NOINTERFACE;
    }
    PUNKNOWN(*Object)->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRT::Init(
    _In_ PUNKNOWN      UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTWAVERT   Port)
{
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (Port == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRT::GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description)
{
    if (Description == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    *Description = m_IsCapture ? &gMicWaveFilterDesc : &gSpkWaveFilterDesc;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRT::DataRangeIntersection(
    _In_  ULONG         PinId,
    _In_  PKSDATARANGE  ClientDataRange,
    _In_  PKSDATARANGE  MyDataRange,
    _In_  ULONG         OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG        ResultantFormatLength)
{
    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(MyDataRange);

    if (ClientDataRange == NULL || ResultantFormatLength == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!IsEqualGUIDAligned(ClientDataRange->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) &&
        !IsEqualGUIDAligned(ClientDataRange->MajorFormat, KSDATAFORMAT_TYPE_WILDCARD))
    {
        return STATUS_NO_MATCH;
    }
    if (!IsEqualGUIDAligned(ClientDataRange->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) &&
        !IsEqualGUIDAligned(ClientDataRange->SubFormat, KSDATAFORMAT_SUBTYPE_WILDCARD))
    {
        return STATUS_NO_MATCH;
    }
    if (!IsEqualGUIDAligned(ClientDataRange->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) &&
        !IsEqualGUIDAligned(ClientDataRange->Specifier, KSDATAFORMAT_SPECIFIER_WILDCARD))
    {
        return STATUS_NO_MATCH;
    }

    if (ClientDataRange->FormatSize >= sizeof(KSDATARANGE_AUDIO)) {
        const KSDATARANGE_AUDIO *R = (const KSDATARANGE_AUDIO *)ClientDataRange;
        if (R->MaximumChannels < KA_CHANNELS ||
            R->MinimumSampleFrequency > KA_SAMPLE_RATE || R->MaximumSampleFrequency < KA_SAMPLE_RATE ||
            R->MinimumBitsPerSample > 16 || R->MaximumBitsPerSample < 16)
        {
            return STATUS_NO_MATCH;
        }
    }

    const ULONG Need = sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
    *ResultantFormatLength = Need;
    if (OutputBufferLength == 0) {
        return STATUS_BUFFER_OVERFLOW;
    }
    if (OutputBufferLength < Need || ResultantFormat == NULL) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    PKSDATAFORMAT_WAVEFORMATEXTENSIBLE Fmt = (PKSDATAFORMAT_WAVEFORMATEXTENSIBLE)ResultantFormat;
    RtlZeroMemory(Fmt, Need);
    Fmt->DataFormat.FormatSize                     = Need;
    Fmt->DataFormat.MajorFormat                    = KSDATAFORMAT_TYPE_AUDIO;
    Fmt->DataFormat.SubFormat                      = KSDATAFORMAT_SUBTYPE_PCM;
    Fmt->DataFormat.Specifier                      = KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    Fmt->WaveFormatExt.Format.wFormatTag           = WAVE_FORMAT_EXTENSIBLE;
    Fmt->WaveFormatExt.Format.nChannels            = KA_CHANNELS;
    Fmt->WaveFormatExt.Format.nSamplesPerSec       = KA_SAMPLE_RATE;
    Fmt->WaveFormatExt.Format.wBitsPerSample       = 16;
    Fmt->WaveFormatExt.Format.nBlockAlign          = (WORD)(KA_CHANNELS * 2);
    Fmt->WaveFormatExt.Format.nAvgBytesPerSec      = KA_SAMPLE_RATE * KA_CHANNELS * 2;
    Fmt->WaveFormatExt.Format.cbSize               = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    Fmt->WaveFormatExt.Samples.wValidBitsPerSample = 16;
    Fmt->WaveFormatExt.dwChannelMask               = KSAUDIO_SPEAKER_STEREO;
    Fmt->WaveFormatExt.SubFormat                   = KSDATAFORMAT_SUBTYPE_PCM;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRT::NewStream(
    _Out_ PMINIPORTWAVERTSTREAM *Stream,
    _In_  PPORTWAVERTSTREAM      PortStream,
    _In_  ULONG                  Pin,
    _In_  BOOLEAN                Capture,
    _In_  PKSDATAFORMAT          DataFormat)
{
    ULONG Bits = 0;

    if (Stream == NULL || PortStream == NULL || DataFormat == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    *Stream = NULL;
    if (Capture != m_IsCapture) {
        return STATUS_INVALID_PARAMETER;
    }
    if ((!m_IsCapture && Pin != 0) || (m_IsCapture && Pin != 1)) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!KaExtractPcmFormat(DataFormat, &Bits)) {
        return STATUS_INVALID_PARAMETER;
    }

    CKlimtWaveRTStream *S = new(NonPagedPoolNx, KA_TAG) CKlimtWaveRTStream(NULL);
    if (S == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    NTSTATUS St = S->Init(m_Hw, PortStream, m_IsCapture, Bits);
    if (!NT_SUCCESS(St)) {
        delete S;
        return St;
    }
    *Stream = PMINIPORTWAVERTSTREAM(S);
    (*Stream)->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtWaveRT::GetDeviceDescription(_Out_ PDEVICE_DESCRIPTION DeviceDescription)
{
    if (DeviceDescription == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    RtlZeroMemory(DeviceDescription, sizeof(*DeviceDescription));
    DeviceDescription->Version           = DEVICE_DESCRIPTION_VERSION;
    DeviceDescription->Master            = TRUE;
    DeviceDescription->ScatterGather     = TRUE;
    DeviceDescription->Dma32BitAddresses = TRUE;
    DeviceDescription->Dma64BitAddresses = TRUE;
    DeviceDescription->InterfaceType     = Internal;
    DeviceDescription->MaximumLength     = 256UL * 1024UL;
    return STATUS_SUCCESS;
}

NTSTATUS CreateKlimtWaveRT(
    _Out_ PUNKNOWN      *Unknown,
    _In_  CKlimtAudioHw *Hw,
    _In_  BOOLEAN        IsCapture)
{
    CKlimtWaveRT *M = new(NonPagedPoolNx, KA_TAG) CKlimtWaveRT(NULL, Hw, IsCapture);
    if (M == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *Unknown = PUNKNOWN(PMINIPORTWAVERT(M));
    (*Unknown)->AddRef();
    return STATUS_SUCCESS;
}

/* ============================================================================
   Topology Miniport (IMiniportTopology) - Volume, Mute & Jack Description
   ============================================================================ */
class CKlimtTopology : public CUnknown, public IMiniportTopology {
public:
    DECLARE_STD_UNKNOWN();
    CKlimtTopology(_In_opt_ PUNKNOWN OuterUnknown, _In_ CKlimtAudioHw *Hw, _In_ BOOLEAN IsCapture);
    virtual ~CKlimtTopology();

    IMP_IMiniportTopology;

    static NTSTATUS PropertyHandlerVolume(_In_ PPCPROPERTY_REQUEST Req);
    static NTSTATUS PropertyHandlerMute(_In_ PPCPROPERTY_REQUEST Req);
    static NTSTATUS PropertyHandlerCpuRes(_In_ PPCPROPERTY_REQUEST Req);
    static NTSTATUS PropertyHandlerJack(_In_ PPCPROPERTY_REQUEST Req);

private:
    CKlimtAudioHw *m_Hw;
    PPORTTOPOLOGY  m_Port;
    BOOLEAN        m_IsCapture;
};

static NTSTATUS KaBasicSupportVolume(_In_ PPCPROPERTY_REQUEST Req, _In_ BOOLEAN IsCapture)
{
    const ULONG FullSize = sizeof(KSPROPERTY_DESCRIPTION) +
                           sizeof(KSPROPERTY_MEMBERSHEADER) +
                           sizeof(KSPROPERTY_STEPPING_LONG);

    if (Req->ValueSize >= FullSize) {
        PKSPROPERTY_DESCRIPTION Desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
        RtlZeroMemory(Desc, FullSize);
        Desc->AccessFlags      = KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
        Desc->DescriptionSize  = FullSize;
        Desc->PropTypeSet.Set  = KSPROPTYPESETID_General;
        Desc->PropTypeSet.Id   = VT_I4;
        Desc->MembersListCount = 1;

        PKSPROPERTY_MEMBERSHEADER Hdr = (PKSPROPERTY_MEMBERSHEADER)(Desc + 1);
        Hdr->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
        Hdr->MembersSize  = sizeof(KSPROPERTY_STEPPING_LONG);
        Hdr->MembersCount = 1;
        Hdr->Flags        = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL | KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_UNIFORM;

        PKSPROPERTY_STEPPING_LONG Step = (PKSPROPERTY_STEPPING_LONG)(Hdr + 1);
        Step->Bounds.SignedMinimum = IsCapture ? KA_MIC_VOL_MIN_DB  : KA_SPK_VOL_MIN_DB;
        Step->Bounds.SignedMaximum = IsCapture ? KA_MIC_VOL_MAX_DB  : KA_SPK_VOL_MAX_DB;
        Step->SteppingDelta        = (ULONG)(IsCapture ? KA_MIC_VOL_STEP_DB : KA_SPK_VOL_STEP_DB);

        Req->ValueSize = FullSize;
        return STATUS_SUCCESS;
    }
    if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION)) {
        PKSPROPERTY_DESCRIPTION Desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
        RtlZeroMemory(Desc, sizeof(*Desc));
        Desc->AccessFlags     = KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
        Desc->DescriptionSize = FullSize;
        Desc->PropTypeSet.Set = KSPROPTYPESETID_General;
        Desc->PropTypeSet.Id  = VT_I4;
        Req->ValueSize        = sizeof(KSPROPERTY_DESCRIPTION);
        return STATUS_SUCCESS;
    }
    if (Req->ValueSize >= sizeof(ULONG)) {
        *(PULONG)Req->Value = KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
        Req->ValueSize      = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    Req->ValueSize = FullSize;
    return STATUS_BUFFER_OVERFLOW;
}

NTSTATUS CKlimtTopology::PropertyHandlerVolume(_In_ PPCPROPERTY_REQUEST Req)
{
    CKlimtTopology *Self = (CKlimtTopology *)PMINIPORTTOPOLOGY(Req->MajorTarget);
    if (Self == NULL || Self->m_Hw == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        return KaBasicSupportVolume(Req, Self->m_IsCapture);
    }
    if (Req->InstanceSize < sizeof(LONG) || Req->Instance == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    LONG Chan = *(PLONG)Req->Instance;
    if (Chan < -1 || Chan > 1) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->ValueSize < sizeof(LONG) || Req->Value == NULL) {
        Req->ValueSize = sizeof(LONG);
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PLONG)Req->Value = Self->m_Hw->GetVolume(Self->m_IsCapture, Chan);
        Req->ValueSize     = sizeof(LONG);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        Self->m_Hw->SetVolume(Self->m_IsCapture, Chan, *(PLONG)Req->Value);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

NTSTATUS CKlimtTopology::PropertyHandlerMute(_In_ PPCPROPERTY_REQUEST Req)
{
    CKlimtTopology *Self = (CKlimtTopology *)PMINIPORTTOPOLOGY(Req->MajorTarget);
    if (Self == NULL || Self->m_Hw == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION)) {
            PKSPROPERTY_DESCRIPTION Desc = (PKSPROPERTY_DESCRIPTION)Req->Value;
            RtlZeroMemory(Desc, sizeof(*Desc));
            Desc->AccessFlags     = KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
            Desc->DescriptionSize = sizeof(KSPROPERTY_DESCRIPTION);
            Desc->PropTypeSet.Set = KSPROPTYPESETID_General;
            Desc->PropTypeSet.Id  = VT_BOOL;
            Req->ValueSize        = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_SUCCESS;
        }
        if (Req->ValueSize >= sizeof(ULONG)) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
            Req->ValueSize      = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (Req->InstanceSize < sizeof(LONG) || Req->Instance == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    LONG Chan = *(PLONG)Req->Instance;
    if (Chan < -1 || Chan > 1) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->ValueSize < sizeof(BOOL) || Req->Value == NULL) {
        Req->ValueSize = sizeof(BOOL);
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        *(PBOOL)Req->Value = Self->m_Hw->GetMute(Self->m_IsCapture, Chan) ? TRUE : FALSE;
        Req->ValueSize     = sizeof(BOOL);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_SET) {
        Self->m_Hw->SetMute(Self->m_IsCapture, Chan, (*(PBOOL)Req->Value != FALSE) ? TRUE : FALSE);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

NTSTATUS CKlimtTopology::PropertyHandlerCpuRes(_In_ PPCPROPERTY_REQUEST Req)
{
    if (Req->Verb & KSPROPERTY_TYPE_GET) {
        if (Req->ValueSize < sizeof(LONG) || Req->Value == NULL) {
            Req->ValueSize = sizeof(LONG);
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(PLONG)Req->Value = KSAUDIO_CPU_RESOURCES_NOT_HOST_CPU;
        Req->ValueSize     = sizeof(LONG);
        return STATUS_SUCCESS;
    }
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG)) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize      = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_OVERFLOW;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

NTSTATUS CKlimtTopology::PropertyHandlerJack(_In_ PPCPROPERTY_REQUEST Req)
{
    CKlimtTopology *Self = (CKlimtTopology *)PMINIPORTTOPOLOGY(Req->MajorTarget);
    if (Self == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (Req->ValueSize >= sizeof(ULONG)) {
            *(PULONG)Req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT;
            Req->ValueSize      = sizeof(ULONG);
            return STATUS_SUCCESS;
        }
        Req->ValueSize = sizeof(ULONG);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (!(Req->Verb & KSPROPERTY_TYPE_GET)) {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    if (Req->InstanceSize < sizeof(ULONG) || Req->Instance == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    ULONG PinId      = *(PULONG)Req->Instance;
    ULONG ExpectPin  = Self->m_IsCapture ? 0UL : 1UL;
    if (PinId != ExpectPin) {
        return STATUS_INVALID_PARAMETER;
    }

    if (Req->PropertyItem->Id == KSPROPERTY_JACK_DESCRIPTION) {
        const ULONG Need = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION);
        if (Req->ValueSize == 0) {
            Req->ValueSize = Need;
            return STATUS_BUFFER_OVERFLOW;
        }
        if (Req->ValueSize < Need || Req->Value == NULL) {
            Req->ValueSize = Need;
            return STATUS_BUFFER_TOO_SMALL;
        }
        PKSMULTIPLE_ITEM    Multi = (PKSMULTIPLE_ITEM)Req->Value;
        PKSJACK_DESCRIPTION Desc  = (PKSJACK_DESCRIPTION)(Multi + 1);
        Multi->Size  = Need;
        Multi->Count = 1;
        RtlZeroMemory(Desc, sizeof(*Desc));
        Desc->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
        Desc->Color          = 0x00000000;
        Desc->ConnectionType = eConnTypeAtapiInternal;
        Desc->GeoLocation    = Self->m_IsCapture ? eGeoLocTop : eGeoLocBottom;
        Desc->GenLocation    = eGenLocPrimaryBox;
        Desc->PortConnection = ePortConnIntegratedDevice;
        Desc->IsConnected    = TRUE;
        Req->ValueSize       = Need;
        return STATUS_SUCCESS;
    }

    if (Req->PropertyItem->Id == KSPROPERTY_JACK_DESCRIPTION2) {
        const ULONG Need = sizeof(KSMULTIPLE_ITEM) + sizeof(KSJACK_DESCRIPTION2);
        if (Req->ValueSize == 0) {
            Req->ValueSize = Need;
            return STATUS_BUFFER_OVERFLOW;
        }
        if (Req->ValueSize < Need || Req->Value == NULL) {
            Req->ValueSize = Need;
            return STATUS_BUFFER_TOO_SMALL;
        }
        PKSMULTIPLE_ITEM     Multi = (PKSMULTIPLE_ITEM)Req->Value;
        PKSJACK_DESCRIPTION2 Desc2 = (PKSJACK_DESCRIPTION2)(Multi + 1);
        Multi->Size  = Need;
        Multi->Count = 1;
        RtlZeroMemory(Desc2, sizeof(*Desc2));
        Desc2->DeviceStateInfo  = 0;
        Desc2->JackCapabilities = 0;
        Req->ValueSize          = Need;
        return STATUS_SUCCESS;
    }

    return STATUS_INVALID_DEVICE_REQUEST;
}

static PCPROPERTY_ITEM gTopoVolProps[] = {
    { &KSPROPSETID_Audio, KSPROPERTY_AUDIO_VOLUMELEVEL,   KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT, CKlimtTopology::PropertyHandlerVolume },
    { &KSPROPSETID_Audio, KSPROPERTY_AUDIO_CPU_RESOURCES, KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT,                       CKlimtTopology::PropertyHandlerCpuRes }
};
DEFINE_PCAUTOMATION_TABLE_PROP(gTopoVolAuto, gTopoVolProps);

static PCPROPERTY_ITEM gTopoMuteProps[] = {
    { &KSPROPSETID_Audio, KSPROPERTY_AUDIO_MUTE,          KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT, CKlimtTopology::PropertyHandlerMute },
    { &KSPROPSETID_Audio, KSPROPERTY_AUDIO_CPU_RESOURCES, KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT,                       CKlimtTopology::PropertyHandlerCpuRes }
};
DEFINE_PCAUTOMATION_TABLE_PROP(gTopoMuteAuto, gTopoMuteProps);

static PCPROPERTY_ITEM gTopoFilterProps[] = {
    { &KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION,  KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT, CKlimtTopology::PropertyHandlerJack },
    { &KSPROPSETID_Jack, KSPROPERTY_JACK_DESCRIPTION2, KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_BASICSUPPORT, CKlimtTopology::PropertyHandlerJack }
};
DEFINE_PCAUTOMATION_TABLE_PROP(gTopoFilterAuto, gTopoFilterProps);

static PCNODE_DESCRIPTOR gTopoNodes[] = {
    { 0, &gTopoVolAuto,  &KSNODETYPE_VOLUME, &KSAUDFNAME_VOLUME_CONTROL },
    { 0, &gTopoMuteAuto, &KSNODETYPE_MUTE,   &KSAUDFNAME_MASTER_MUTE }
};

static PCCONNECTION_DESCRIPTOR gTopoConns[] = {
    { PCFILTER_NODE, 0, 0, 1 },
    { 0, 0, 1, 1 },
    { 1, 0, PCFILTER_NODE, 1 }
};

static PCPIN_DESCRIPTOR gSpkTopoPins[] = {
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            ARRAYSIZE(gWaveBridgeRanges), gWaveBridgeRanges,
            KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_LEGACY_AUDIO_CONNECTOR, NULL, 0
        }
    },
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            ARRAYSIZE(gWaveBridgeRanges), gWaveBridgeRanges,
            KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_SPEAKER, NULL, 0
        }
    }
};

static PCFILTER_DESCRIPTOR gSpkTopoFilterDesc = {
    0, &gTopoFilterAuto,
    sizeof(PCPIN_DESCRIPTOR),  ARRAYSIZE(gSpkTopoPins), gSpkTopoPins,
    sizeof(PCNODE_DESCRIPTOR), ARRAYSIZE(gTopoNodes),   gTopoNodes,
    ARRAYSIZE(gTopoConns),     gTopoConns,
    0, NULL
};

static PCPIN_DESCRIPTOR gMicTopoPins[] = {
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            ARRAYSIZE(gWaveBridgeRanges), gWaveBridgeRanges,
            KSPIN_DATAFLOW_IN, KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_MICROPHONE, NULL, 0
        }
    },
    {
        0, 0, 0, NULL,
        {
            0, NULL, 0, NULL,
            ARRAYSIZE(gWaveBridgeRanges), gWaveBridgeRanges,
            KSPIN_DATAFLOW_OUT, KSPIN_COMMUNICATION_NONE,
            &KSNODETYPE_LEGACY_AUDIO_CONNECTOR, NULL, 0
        }
    }
};

static PCFILTER_DESCRIPTOR gMicTopoFilterDesc = {
    0, &gTopoFilterAuto,
    sizeof(PCPIN_DESCRIPTOR),  ARRAYSIZE(gMicTopoPins), gMicTopoPins,
    sizeof(PCNODE_DESCRIPTOR), ARRAYSIZE(gTopoNodes),   gTopoNodes,
    ARRAYSIZE(gTopoConns),     gTopoConns,
    0, NULL
};

CKlimtTopology::CKlimtTopology(_In_opt_ PUNKNOWN OuterUnknown, _In_ CKlimtAudioHw *Hw, _In_ BOOLEAN IsCapture)
    : CUnknown(OuterUnknown), m_Hw(Hw), m_Port(NULL), m_IsCapture(IsCapture)
{
    if (m_Hw != NULL) {
        m_Hw->AddRef();
    }
}

CKlimtTopology::~CKlimtTopology()
{
    if (m_Port != NULL) {
        m_Port->Release();
        m_Port = NULL;
    }
    if (m_Hw != NULL) {
        m_Hw->Release();
        m_Hw = NULL;
    }
}

STDMETHODIMP_(NTSTATUS) CKlimtTopology::NonDelegatingQueryInterface(
    _In_         REFIID  Riid,
    _COM_Outptr_ PVOID  *Object)
{
    if (Object == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    if (IsEqualGUIDAligned(Riid, IID_IUnknown)) {
        *Object = PVOID(PUNKNOWN(PMINIPORTTOPOLOGY(this)));
    } else if (IsEqualGUIDAligned(Riid, IID_IMiniport)) {
        *Object = PVOID(PMINIPORT(this));
    } else if (IsEqualGUIDAligned(Riid, IID_IMiniportTopology)) {
        *Object = PVOID(PMINIPORTTOPOLOGY(this));
    } else {
        *Object = NULL;
        return STATUS_NOINTERFACE;
    }
    PUNKNOWN(*Object)->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtTopology::Init(
    _In_ PUNKNOWN      UnknownAdapter,
    _In_ PRESOURCELIST ResourceList,
    _In_ PPORTTOPOLOGY Port)
{
    UNREFERENCED_PARAMETER(UnknownAdapter);
    UNREFERENCED_PARAMETER(ResourceList);
    if (Port == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtTopology::GetDescription(_Out_ PPCFILTER_DESCRIPTOR *Description)
{
    if (Description == NULL) {
        return STATUS_INVALID_PARAMETER;
    }
    *Description = m_IsCapture ? &gMicTopoFilterDesc : &gSpkTopoFilterDesc;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS) CKlimtTopology::DataRangeIntersection(
    _In_  ULONG         PinId,
    _In_  PKSDATARANGE  ClientDataRange,
    _In_  PKSDATARANGE  MyDataRange,
    _In_  ULONG         OutputBufferLength,
    _Out_writes_bytes_to_opt_(OutputBufferLength, *ResultantFormatLength) PVOID ResultantFormat,
    _Out_ PULONG        ResultantFormatLength)
{
    UNREFERENCED_PARAMETER(PinId);
    UNREFERENCED_PARAMETER(ClientDataRange);
    UNREFERENCED_PARAMETER(MyDataRange);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(ResultantFormat);
    UNREFERENCED_PARAMETER(ResultantFormatLength);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS CreateKlimtTopology(
    _Out_ PUNKNOWN      *Unknown,
    _In_  CKlimtAudioHw *Hw,
    _In_  BOOLEAN        IsCapture)
{
    CKlimtTopology *M = new(NonPagedPoolNx, KA_TAG) CKlimtTopology(NULL, Hw, IsCapture);
    if (M == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *Unknown = PUNKNOWN(PMINIPORTTOPOLOGY(M));
    (*Unknown)->AddRef();
    return STATUS_SUCCESS;
}

/* ============================================================================
   Adapter StartDevice / AddDevice / DriverEntry
   ============================================================================ */
static NTSTATUS InstallSubdevice(
    _In_  PDEVICE_OBJECT DeviceObject,
    _In_  PIRP           Irp,
    _In_  PCWSTR         Name,
    _In_  REFGUID        PortClassId,
    _In_  PUNKNOWN       MiniportUnknown,
    _In_  PUNKNOWN       AdapterUnknown,
    _In_  PRESOURCELIST  ResourceList,
    _Out_ PUNKNOWN      *OutPortUnknown)
{
    PPORT    Port = NULL;
    NTSTATUS St;

    *OutPortUnknown = NULL;
    St = PcNewPort(&Port, PortClassId);
    if (!NT_SUCCESS(St)) {
        return St;
    }
    St = Port->Init(DeviceObject, Irp, MiniportUnknown, AdapterUnknown, ResourceList);
    if (!NT_SUCCESS(St)) {
        Port->Release();
        return St;
    }
    St = PcRegisterSubdevice(DeviceObject, (PWSTR)Name, Port);
    if (!NT_SUCCESS(St)) {
        Port->Release();
        return St;
    }
    *OutPortUnknown = PUNKNOWN(Port);       /* caller releases */
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI KaStartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP           Irp,
    _In_ PRESOURCELIST  ResourceList)
{
    CKlimtAudioHw *Hw         = NULL;
    PUNKNOWN       UnkAdapter = NULL;
    PUNKNOWN       M_WaveSpk  = NULL, M_TopoSpk = NULL, M_WaveMic = NULL, M_TopoMic = NULL;
    PUNKNOWN       P_WaveSpk  = NULL, P_TopoSpk = NULL, P_WaveMic = NULL, P_TopoMic = NULL;
    NTSTATUS       St;

    Hw = new(NonPagedPoolNx, KA_TAG) CKlimtAudioHw(NULL);
    if (Hw == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    UnkAdapter = PUNKNOWN(PADAPTERPOWERMANAGEMENT(Hw));
    UnkAdapter->AddRef();

    St = Hw->Initialize(DeviceObject);
    if (!NT_SUCCESS(St)) {
        goto Cleanup;
    }

    (VOID)PcRegisterAdapterPowerManagement(UnkAdapter, DeviceObject);

    St = CreateKlimtWaveRT(&M_WaveSpk, Hw, FALSE);
    if (!NT_SUCCESS(St)) { goto Cleanup; }
    St = CreateKlimtTopology(&M_TopoSpk, Hw, FALSE);
    if (!NT_SUCCESS(St)) { goto Cleanup; }
    St = CreateKlimtWaveRT(&M_WaveMic, Hw, TRUE);
    if (!NT_SUCCESS(St)) { goto Cleanup; }
    St = CreateKlimtTopology(&M_TopoMic, Hw, TRUE);
    if (!NT_SUCCESS(St)) { goto Cleanup; }

    St = InstallSubdevice(DeviceObject, Irp, L"WaveSpeaker",     CLSID_PortWaveRT,   M_WaveSpk, UnkAdapter, ResourceList, &P_WaveSpk);
    if (!NT_SUCCESS(St)) { goto Cleanup; }
    St = InstallSubdevice(DeviceObject, Irp, L"TopologySpeaker", CLSID_PortTopology, M_TopoSpk, UnkAdapter, ResourceList, &P_TopoSpk);
    if (!NT_SUCCESS(St)) { goto Cleanup; }
    St = InstallSubdevice(DeviceObject, Irp, L"WaveMic",         CLSID_PortWaveRT,   M_WaveMic, UnkAdapter, ResourceList, &P_WaveMic);
    if (!NT_SUCCESS(St)) { goto Cleanup; }
    St = InstallSubdevice(DeviceObject, Irp, L"TopologyMic",     CLSID_PortTopology, M_TopoMic, UnkAdapter, ResourceList, &P_TopoMic);
    if (!NT_SUCCESS(St)) { goto Cleanup; }

    /* WaveSpeaker Pin 1 (bridge out) -> TopologySpeaker Pin 0 (bridge in) */
    St = PcRegisterPhysicalConnection(DeviceObject, P_WaveSpk, 1, P_TopoSpk, 0);
    if (!NT_SUCCESS(St)) { goto Cleanup; }

    /* TopologyMic Pin 1 (bridge out) -> WaveMic Pin 0 (bridge in) */
    St = PcRegisterPhysicalConnection(DeviceObject, P_TopoMic, 1, P_WaveMic, 0);
    if (!NT_SUCCESS(St)) { goto Cleanup; }

Cleanup:
    if (P_TopoMic)  { P_TopoMic->Release(); }
    if (P_WaveMic)  { P_WaveMic->Release(); }
    if (P_TopoSpk)  { P_TopoSpk->Release(); }
    if (P_WaveSpk)  { P_WaveSpk->Release(); }
    if (M_TopoMic)  { M_TopoMic->Release(); }
    if (M_WaveMic)  { M_WaveMic->Release(); }
    if (M_TopoSpk)  { M_TopoSpk->Release(); }
    if (M_WaveSpk)  { M_WaveSpk->Release(); }
    if (UnkAdapter) { UnkAdapter->Release(); }
    return St;
}

static NTSTATUS NTAPI KaAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    return PcAddAdapterDevice(DriverObject, PhysicalDeviceObject, KaStartDevice, 4, 0);
}

extern "C" DRIVER_INITIALIZE DriverEntry;

extern "C" NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    gKaRegPath.Buffer        = gKaRegPathBuf;
    gKaRegPath.MaximumLength = sizeof(gKaRegPathBuf);
    gKaRegPath.Length        = 0;
    if (RegistryPath != NULL && RegistryPath->Length < sizeof(gKaRegPathBuf)) {
        RtlCopyUnicodeString(&gKaRegPath, RegistryPath);
    }

    return PcInitializeAdapterDriver(DriverObject, RegistryPath, KaAddDevice);
}
