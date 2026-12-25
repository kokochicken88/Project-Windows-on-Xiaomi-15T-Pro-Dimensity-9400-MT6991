// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
 * KlimtCamIoctl_v0_2.h - Shared kernel/user IOCTL interface for KlimtCam v0.2
 * Xiaomi 15T Pro ("klimt", MediaTek MT6991 / Dimensity 9400+) Windows 11 ARM64.
 *
 * Phase 1 IOCTLs preserved: DIAG, PROBE_SENSORS, READ_EEPROM, TM_TEST.
 * Phase 2 IOCTLs added    : STREAM_START, STREAM_GRAB (METHOD_OUT_DIRECT), STREAM_STOP.
 */
#ifndef KLIMT_CAM_IOCTL_V0_2_H
#define KLIMT_CAM_IOCTL_V0_2_H

#ifndef KCAM_DRV_VERSION
#define KCAM_DRV_VERSION                0x00020000U  /* v0.2.0 */
#endif
#define KCAM_DEVICE_NT_NAME             L"\\Device\\KlimtCam"
#define KCAM_DEVICE_DOS_NAME            L"\\DosDevices\\KlimtCam"
#define KCAM_USER_PATH                  L"\\\\.\\KlimtCam"

#define FILE_DEVICE_KLIMTCAM            0x8042U
/* Method 0 = METHOD_BUFFERED, Method 2 = METHOD_OUT_DIRECT */
#define KCAM_CTL(fn)                    (((FILE_DEVICE_KLIMTCAM) << 16) | ((0U) << 14) | ((fn) << 2) | 0U)
#define KCAM_CTL_OUT_DIRECT(fn)         (((FILE_DEVICE_KLIMTCAM) << 16) | ((0U) << 14) | ((fn) << 2) | 2U)

#define IOCTL_KCAM_GET_DIAG             KCAM_CTL(0x801U)
#define IOCTL_KCAM_PROBE_SENSORS        KCAM_CTL(0x802U)
#define IOCTL_KCAM_READ_EEPROM          KCAM_CTL(0x803U)
#define IOCTL_KCAM_TM_TEST              KCAM_CTL(0x804U)

/* Phase 2 live MIPI CSI-2 capture session IOCTLs */
#define IOCTL_KCAM_STREAM_START         KCAM_CTL(0x810U)
#define IOCTL_KCAM_STREAM_GRAB          KCAM_CTL_OUT_DIRECT(0x811U)
#define IOCTL_KCAM_STREAM_STOP          KCAM_CTL(0x812U)

/* Lens indices (matching DTS sensor0..sensor3) */
#define KCAM_LENS_WIDE                  0U  /* OVX9100  4096x3072 RAW10, C-PHY 3-trio, port 4 (async 2) */
#define KCAM_LENS_FRONT                 1U  /* S5KKDS   3280x2464 RAW10, D-PHY 4-lane, port 3 (async 1) */
#define KCAM_LENS_ULTRA                 2U  /* OV13B    4000x3000 RAW10, D-PHY 4-lane, port 5 (async 3) */
#define KCAM_LENS_TELE                  3U  /* S5KJN5   4096x3072 RAW10, C-PHY 3-trio, port 2 (async 0) */
#define KCAM_LENS_COUNT                 4U

#define KCAM_EEPROM_MAX_BYTES           16384U
#define KCAM_TM_WIDTH                   640U
#define KCAM_TM_HEIGHT                  480U
#define KCAM_TM_STRIDE                  800U
#define KCAM_TM_FRAME_BYTES             (KCAM_TM_STRIDE * KCAM_TM_HEIGHT)
#define KCAM_FRAME_HDR_BYTES            256U

typedef unsigned char      KCAM_U8;
typedef unsigned short     KCAM_U16;
typedef unsigned int       KCAM_U32;
typedef unsigned long long KCAM_U64;

/* ---- Stage 1A-0: Read-Only Platform Camera Snapshot ---- */
typedef struct _KCAM_DIAG_OUT {
    KCAM_U32 Version;
    KCAM_U32 MapFailMask;
    KCAM_U32 GuardTrips;

    KCAM_U32 HwccfEn0;
    KCAM_U32 HwccfDone0;
    KCAM_U32 HwccfEn1;
    KCAM_U32 HwccfDone1;
    KCAM_U32 HwccfEn2;
    KCAM_U32 HwccfDone2;
    KCAM_U32 HwccfBk2En;
    KCAM_U32 HwccfBk2Done;
    KCAM_U32 HwccfBk2SetSta;

    KCAM_U32 MmpcPwrSta;
    KCAM_U32 MmpcPwrSta2;
    KCAM_U32 MmpcCamMainCtl;
    KCAM_U32 MmpcCamVcoreCtl;
    KCAM_U32 MminfraHwvSta;
    KCAM_U32 MminfraHwvDone;

    KCAM_U32 SmmuIdr0;
    KCAM_U32 SmmuIdr1;
    KCAM_U32 SmmuCr0;
    KCAM_U32 SmmuCr0Ack;
    KCAM_U32 SmmuGbpa;

    KCAM_U32 CksysI2cCfg;
    KCAM_U32 CksysFenc1;
    KCAM_U32 HwvCg6Done;
    KCAM_U32 HwvCg9Done;
    KCAM_U32 Cksys2Cfg0;
    KCAM_U32 Cksys2Cfg1;
    KCAM_U32 Cksys2Cfg2;
    KCAM_U32 Cksys2Fenc0;
    KCAM_U32 VlpCfg4;
    KCAM_U32 VlpFenc0;

    KCAM_U32 ImpWSta;
    KCAM_U32 ImpNSta;

    KCAM_U32 Mt6373Ok;
    KCAM_U8  Mt6373Cid[4];
    KCAM_U8  Mt6373Vbuck8En;
    KCAM_U8  Mt6373Vbuck8Vosel;
    KCAM_U8  Mt6373Vrfio18En;
    KCAM_U8  Mt6373Vrfio18Vosel;

    KCAM_U32 GpioModeI2c6;
    KCAM_U32 GpioModeI2c24;
    KCAM_U32 GpioModeI2c8;
    KCAM_U32 GpioModeI2c9;
} KCAM_DIAG_OUT;

/* ---- Stage 1A: 4-Lens Sensor + ET5907 + VCM + EEPROM Probe ---- */
typedef struct _KCAM_LENS_PROBE {
    KCAM_U32 LensIdx;
    KCAM_U32 PowerOk;
    KCAM_U32 MclkOk;
    KCAM_U32 I2cBusOk;
    KCAM_U32 I2cTiming;
    KCAM_U32 SensorIdReadOk;
    KCAM_U32 SensorId;
    KCAM_U32 ExpectedId;
    KCAM_U32 ExpectedIdAlt;
    KCAM_U32 SensorMatched;
    KCAM_U32 EepromProbeOk;
    KCAM_U8  EepromHdr[16];
    KCAM_U32 VcmProbeOk;
    KCAM_U8  VcmBytes[4];
    KCAM_U32 LastErrStep;
} KCAM_LENS_PROBE;

typedef struct _KCAM_PROBE_OUT {
    KCAM_U32        Version;
    KCAM_U32        Et5907Ok;
    KCAM_U8         Et5907Regs[12];
    KCAM_U32        I2cNorthUpOk;
    KCAM_U32        I2cWestUpOk;
    KCAM_U32        SpmiOk;
    KCAM_U32        SpmiErr;
    KCAM_U32        I2cOk;
    KCAM_U32        I2cErr;
    KCAM_LENS_PROBE Lens[KCAM_LENS_COUNT];
} KCAM_PROBE_OUT;

/* ---- Stage 1A-2: Full Factory EEPROM Dump ---- */
typedef struct _KCAM_EEPROM_IN {
    KCAM_U32 LensIdx;
    KCAM_U32 SizeBytes;
} KCAM_EEPROM_IN;

typedef struct _KCAM_EEPROM_OUT {
    KCAM_U32 LensIdx;
    KCAM_U32 Status;
    KCAM_U32 BytesRead;
    KCAM_U8  Data[KCAM_EEPROM_MAX_BYTES];
} KCAM_EEPROM_OUT;

/* ---- Stage 1B: SENINF_TM -> OUTMUX0 -> CAMSV1 DMA Test ---- */
typedef struct _KCAM_TM_TEST_OUT {
    KCAM_U32 Version;
    KCAM_U32 StageReached;
    KCAM_U32 FailReason;

    KCAM_U32 VmmDone;
    KCAM_U32 CamVcoreDone;
    KCAM_U32 CamMainDone;
    KCAM_U32 CsiRxDone;
    KCAM_U32 MmpcPwrStaAfter;
    KCAM_U32 Cksys2FencAfter;
    KCAM_U32 CamMainCgSta;
    KCAM_U32 CamMainCg1Sta;
    KCAM_U32 CamVcoreCgSta;

    KCAM_U32 Larb14SwFlag;
    KCAM_U32 Larb14Ostdl0;
    KCAM_U32 Larb14Ostdl1;
    KCAM_U32 Larb14NonSec0;
    KCAM_U32 Larb14NonSec1;
    KCAM_U32 SmmuCr0;
    KCAM_U32 SmmuGbpa;

    KCAM_U64 DmaPhysAddr;
    KCAM_U32 CamsvSenMode;
    KCAM_U32 CamsvVfCon;
    KCAM_U32 CamsvSofSta;
    KCAM_U32 CamsvDoneSta;
    KCAM_U32 CamsvErrSta;
    KCAM_U32 CamsvFrmSize;
    KCAM_U32 CamsvFrmSizeR;
    KCAM_U32 CamsvFbc1;
    KCAM_U32 CamsvDmaAddrInner;
    KCAM_U32 CamsvDmaBasicInner;
    KCAM_U32 CamsvFmtInner;
    KCAM_U32 CamsvGrabPxlInner;
    KCAM_U32 CamsvGrabLinInner;
    KCAM_U32 CamsvDmaDbg0;
    KCAM_U32 OutmuxTagVcdt;
    KCAM_U32 SeninfTopCtl;
    KCAM_U32 SeninfTmCtl;
    KCAM_U32 WaitMs;

    KCAM_U32 TotalBytes;
    KCAM_U32 ChangedBytes;
    KCAM_U32 NonZeroBytes;
    KCAM_U32 SampleDwords[16];
    KCAM_U32 FrameBytesCopied;
    KCAM_U8  FrameData[KCAM_TM_FRAME_BYTES];
} KCAM_TM_TEST_OUT;

/* ---- Phase 2: Live MIPI CSI-2 Capture Session ---- */
typedef struct _KCAM_STREAM_START_IN {
    KCAM_U32 LensIdx;
    KCAM_U32 Flags;         /* bit 0 = enable sensor built-in color bar test pattern (debug) */
} KCAM_STREAM_START_IN;

typedef struct _KCAM_STREAM_START_OUT {
    KCAM_U32 Version;
    KCAM_U32 Status;        /* 0 = OK, else milestone/error code */
    KCAM_U32 StageReached;
    KCAM_U32 LensIdx;
    KCAM_U32 Width;
    KCAM_U32 Height;
    KCAM_U32 Stride;
    KCAM_U32 FrameBytes;
    KCAM_U32 BayerOrder;    /* 0=RGGB, 1=GRBG, 2=GBRG, 3=BGGR */
    KCAM_U32 CsiPort;
    KCAM_U32 AsyncIdx;
    KCAM_U32 IsCphy;
    KCAM_U32 NumLanes;
    KCAM_U64 DmaPhysAddr;
    KCAM_U32 SensorId;
    KCAM_U32 SensorInitWrites;
    KCAM_U32 SensorInitErrs;
    KCAM_U32 Cksys2Fenc0;
    KCAM_U32 CsiTopCkEn;
    KCAM_U32 CsiTopRstB;
    KCAM_U32 VcmProbeOk;
    KCAM_U8  VcmRegs[16];   /* single-byte readback of VCM 0x0C regs 0x00..0x0F */
} KCAM_STREAM_START_OUT;

typedef struct _KCAM_STREAM_GRAB_IN {
    KCAM_U32 ExposureUs;     /* 0 = keep current, else 100..250000 us */
    KCAM_U32 AnalogGainQ10;  /* 0 = keep current, else 1024 (1x) .. 65536 (64x) */
    KCAM_U32 VcmMode;        /* 0 = no move, 1 = AK7377/AW86017 (0x00/0x01), 2 = DW9800 (0x03/0x04) */
    KCAM_U32 VcmPos;         /* 0..1023 DAC */
    KCAM_U32 SkipFrames;     /* 0..5 frames to discard after exposure/VCM update */
    KCAM_U32 TimeoutMs;      /* 0 = default 800 ms */
} KCAM_STREAM_GRAB_IN;

/* Placed at byte offset 0..255 of the METHOD_OUT_DIRECT output buffer; RAW10 follows at offset 256 */
typedef struct _KCAM_FRAME_HDR {
    KCAM_U32 Magic;          /* 0x4D41434B 'KCAM' */
    KCAM_U32 Status;         /* 0 = OK (frame captured), else error code */
    KCAM_U32 LensIdx;
    KCAM_U32 Width;
    KCAM_U32 Height;
    KCAM_U32 Stride;
    KCAM_U32 FrameBytes;
    KCAM_U32 BayerOrder;

    KCAM_U32 ExposureUs;
    KCAM_U32 ExposureLines;
    KCAM_U32 FrameLength;
    KCAM_U32 AnalogGainQ10;
    KCAM_U32 GainReg;
    KCAM_U32 VcmPos;
    KCAM_U32 WaitMs;
    KCAM_U32 FramesGrabbed;

    KCAM_U32 ChangedBytes;
    KCAM_U32 NonZeroBytes;
    KCAM_U32 CamsvDoneSta;
    KCAM_U32 CamsvSofSta;
    KCAM_U32 CamsvErrSta;
    KCAM_U32 CamsvFrmSizeR;
    KCAM_U32 CamsvFbc1;
    KCAM_U32 CamsvDmaAddrInner;

    KCAM_U32 Csi2IrqSta;
    KCAM_U32 Csi2IrqG1Sta;
    KCAM_U32 Csi2PktCnt;
    KCAM_U32 Csi2LineFrm;
    KCAM_U32 Csi2PktSta;
    KCAM_U32 OutmuxDbg0;
    KCAM_U32 OutmuxIrqSta;
    KCAM_U32 AsyncIrqSta;

    KCAM_U32 RxAnaAd0;
    KCAM_U32 RxAnaAd1;
    KCAM_U32 RxAnaAdHs0;
    KCAM_U32 MacSizeRcv0;
    KCAM_U32 SampleDwords[8];
    KCAM_U32 VcmHallRaw;     /* bit 31 = valid, bits 15..0 = raw AK7317/AK7318 Hall 0x84/0x85 */
    KCAM_U32 Reserved[19];
} KCAM_FRAME_HDR;

#endif /* KLIMT_CAM_IOCTL_V0_2_H */
