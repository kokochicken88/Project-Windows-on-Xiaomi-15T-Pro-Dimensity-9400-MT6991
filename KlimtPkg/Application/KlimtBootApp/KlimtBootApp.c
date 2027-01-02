/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtBootApp v0.10（2027-01-01）——修 Overclock 頁與 X925 時脈量測。開機核心改成 A720 之後，「measured」量到的一直是
    A720，所以不管要求多少都不會動。現在由 ApBridgeDxe 的 MeasureClock() 把 X925 開起來、用它自己的週期計數器量。
    選好頻率就立刻套用並量測；選 Off 立刻回到表上的頻率；重新開機與關機前不再寫超頻值。

  KlimtBootApp v0.8（2026-12-27）——多核心。CPU 頁加「CPU Cores」（全部／只用 X925）、X4 與 A720 的最高頻率、
    「Test all cores now」（只測不開機，逐顆印啟動時間與實測 MHz）。開作業系統之前呼叫 ApBridgeDxe 的 Prepare()：逐顆實測，
    通過的才在 MADT 啟用，結果同步到 DSDT 的 CPUn（旗標頁）與 SMBIOS 的啟用核心數；失敗就是單核照開。CPU 頁也顯示上一次
    開 Windows 時副核心有沒有通過（重開機後記憶體還在才有）。setup.ini 多 cores、d0_max_mhz（A720）、d1_max_mhz（X4），
    不認得的鍵存檔時原樣保留。其餘同 v0.7。

  KlimtBootApp v0.7（2026-12-08）——Boot Menu 加「Speaker / Microphone Test」頁（取代 KlimtAudProbeDxe 的音量＋觸發）：
    播放 \klimt.wav（給愛麗絲；沒有就 1 kHz）、1 kHz 測試音、錄 3 秒再播出、音量 0～10、停止。經 KLIMT_AUDIO_PROTOCOL rev 2
    （KlimtAudProbeDxe v0.13）。音訊引擎在開機約 6 秒（ReadyToBoot＋6 s）後才就緒，之前顯示 "not ready yet"。其餘同 v0.6。

  KlimtBootApp v0.6（2026-12-08）——pIMP Boot Menu / Setup（藍底白字的 Legacy／伺服器 BIOS 風格）。

  每次開機都顯示 5 秒（可調 0～30 s）：倒數到 0 就照預設開機；任何一顆鍵按下就停倒數、留在選單。
  操作：音量＋／音量－＝上下移動，電源鍵（短按）＝執行／改值；改值時跳出選擇框，同樣用音量鍵挑、電源鍵確定。
  按鍵：音量＋＝AP GPIO60（DIN 0x1002D210 bit28，低＝按下）；音量－／電源＝MT6363（SPMI SID 4）reg 0x001E
        bit3／bit1（低＝按下），PMIF SWINF2 0x1C01A000（與 KlimtMdProbeDxe 同款讀法）。
  畫面：直接用 GOP Blt，在 1280x2772 畫 3 倍 8x19 字（53 欄 x 48 列），整頁先在記憶體畫好再一次送出。
  頁面：Main（開機目標）／CPU／Overclock（實驗）／Diagnostics（即時硬體數值）／Setup（除錯模式、倒數、開機等待）。
  設定檔：UFS ESP（有 \EFI\Microsoft\Boot\bootmgfw.efi 的非 USB 檔案系統）的 \klimt\setup.ini（key=value）；
          找不到／壞掉就用預設值。超頻值只在本次開機有效，**永不存檔**（避免開不了機的循環）。
  除錯模式：KlimtDiag SetMode（KlimtGopDxe V9.6）——關＝螢幕 log 與隨身碟 log.txt 都不做；開＝V9.5 行為。
  CPU：X925 FDVFS 請求 0x0C22041C ← ceil(kHz / 26000)（先驗 0x0C2C2034 == 0xABCD0001）；實測頻率用相依 ADD 鏈
       計時（generic timer 13 MHz），8 個相依 add／圈。
  交給 Windows：揮發性 UEFI 變數 KlimtSetup（BS|RT）＝{版本, 模式, 最高 MHz, 實際請求值}，給 KlimtCpuFreq v0.2 讀。
  開機：沿用 v0.5——USB 有 \EFI\BOOT\BOOTAA64.EFI 就開 USB；否則至少等「開機等待」秒數（預設 20，從本程式啟動算，
        選單時間也算在內）再自己開 UFS 的 bootmgfw.efi，失敗每 10 s 重試（約 180 s）。

  Original v0.5 header follows.

  KlimtBootApp v0.5（2026-11-18）——自己從 UFS 開 Windows，失敗就隔 10 s 重試並記錄時間點。
  （v0.2～v0.5 歷程見 v0.5 原始碼 KlimtBootApp_v0_5.c。）
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/BlockIo.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/KlimtDiag.h>
#include <Protocol/KlimtAudio.h>
#include <Protocol/ApBridge.h>
#include <IndustryStandard/SmBios.h>
#include <KlimtFlagPage.h>
#include "KlimtGopFont.h"
#include "LoaderGuard.h"
#define KLIMT_QUIET_SENDER
#include <KlimtQuiet.h>

#define APP_VERSION      "0.10"

#ifdef KLIMT_HOST_SIM             // Linux host simulation only (tests/), never in the firmware build
UINT64  HostSimCnt (VOID);
VOID    HostSimSpin (UINT64 *N, UINT64 *X);
#endif

// ------------------------------------------------------------------ boot (from v0.5)
#define BOOT_FILE        L"\\EFI\\BOOT\\BOOTAA64.EFI"
#define WIN_FILE         L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"
#define SHELL_GUID       { 0x7C04A583, 0x9E3E, 0x4F1C, { 0xAD, 0x65, 0xE0, 0x52, 0x68, 0xD0, 0xB4, 0xD1 } }
#define POLL_US          500000
#define USB_WAIT_S       12
#define NOFILE_EXTRA     4
#define RETRY_S          2
#define MAX_TRIES        18

#define C_RED     0x00FF4040
#define C_WHITE   0x00FFFFFF
#define C_CYAN    0x0000FFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00

// ------------------------------------------------------------------ hardware
#define GPIO_DIN_60      0x1002D210UL         // DIN bank 1 (GPIO32..63)
#define GPIO_BIT_60      BIT28
#define PMIF_BASE        0x1C01A000UL
#define SWINF2_ACC       0x880
#define SWINF2_RDATA     0x894
#define SWINF2_VLD_CLR   0x8A4
#define SWINF2_STA       0x8A8
#define MT6363_SID       4
#define MT6363_TOPSTATUS 0x001E
#define TOP_PWRKEY       BIT1                 // 0 = pressed
#define TOP_VOLDN        BIT3                 // 0 = pressed (HOMEKEY)
#define FDVFS_MAGIC_REG  0x0C2C2034UL
#define FDVFS_MAGIC      0xABCD0001u
#define FDVFS_CPU7_REQ   0x0C22041CUL         // 0x0C220400 + 7 * 4
#define FDVFS_REQ_BASE   0x0C220400UL         // one request per core
#define DOM_BASE(d)      (0x0C2C0F20UL + (d) * 0x120UL)   // cpufreq-hw domains: 0 = A720 cpu0-3, 1 = X4 cpu4-6, 2 = X925 cpu7
#define DOM_ENABLE       0x84
#ifndef CORE_MIN_MHZ
#define CORE_MIN_MHZ     0                    // 0 = speed is only shown: with the MMU off a Cortex-X4 waits for memory at
                                              // every instruction and measures 36 "MHz", whatever its clock does
#endif
#ifndef KLIMT_GICR_BASE
#define KLIMT_GICR_BASE  0x0C440000ULL
#endif
//
// Early stop screens of Windows are four numbers in the top left corner, right under the round corner of the glass.
// Tell Windows that the screen starts this many lines further down. The marks of ApBridgeDxe stay visible above it.
//
#ifndef PICTURE_DOWN
#define PICTURE_DOWN     0                    // 0 = off, 200 for looking at a stop screen
#endif
#ifndef CORE_MARKS
#define CORE_MARKS       AP_BRIDGE_FLAG_MARKS // green squares while the system starts its cores; 0 = none
#endif
#define A720_DEFAULT_MHZ 2000                 // all clusters at their maximum share one power budget: the X925 loses
#define X4_DEFAULT_MHZ   2600
#define D2_BASE          0x0C2C1160UL         // cpufreq-hw domain 2 (X925): LUT +0x00, ENABLE +0x84, HW_STATE +0x8C
#define D2_LUT_N         30
#define FDVFS_UNIT_KHZ   26000

// ------------------------------------------------------------------ screen
#define SCALE      3
#define CW         (KLIMT_FONT_WIDTH * SCALE)    // 24
#define CH         (KLIMT_FONT_HEIGHT * SCALE)   // 57
#define LINE_H     (CH + 6)                       // 63
#define TOP_Y      24
#define COLS       52
#define ROWS       43

// Phoenix/Award-style palette
#define P_BG       0x000000AA   // blue
#define P_FG       0x00C0C0C0   // light grey text
#define P_HI       0x00FFFFFF   // white (titles, values)
#define P_SEL_BG   0x00C0C0C0   // selection bar
#define P_SEL_FG   0x000000AA
#define P_HDR_BG   0x0000AAAA   // cyan title bar
#define P_HDR_FG   0x00000000
#define P_HELP     0x00FFFF55   // yellow help
#define P_WARN     0x00FF5555
#define P_OK       0x0055FF55
#define P_BOX_BG   0x00AA0000   // red picker box (classic)

typedef struct {
  UINT32  Debug;          // 0/1
  UINT32  MenuTimeout;    // s, 0..30
  UINT32  BootWait;       // s, 5..60 (min time before UFS Windows boot, counted from app start)
  UINT32  DefaultBoot;    // 0 = USB stick if present else Windows, 1 = always Windows (UFS)
  UINT32  CpuMode;        // 0 = fixed, 1 = Windows governor (KlimtCpuFreq)
  UINT32  CpuMaxMhz;      // a D2 LUT value
  UINT32  Cores;          // 0 = all cores that pass the test, 1 = X925 only
  UINT32  ClusterMhz[2];  // [0] A720, [1] X4: values of their LUTs
} KLIMT_SETUP;

typedef struct {          // volatile UEFI variable for Windows (KlimtCpuFreq v0.2)
  UINT32  Version;        // 1
  UINT32  CpuMode;
  UINT32  CpuMaxMhz;
  UINT32  FdvfsValue;     // value actually written to 0x0C22041C (OC included)
  UINT32  MeasuredMhz;
  UINT32  Debug;
} KLIMT_SETUP_VAR;

STATIC CONST EFI_GUID  mKlimtSetupVarGuid = { 0x6B1D4C2E, 0x5A37, 0x4E90, { 0x8F, 0x21, 0x3C, 0x7A, 0x9E, 0x04, 0xB6, 0x15 } };
STATIC CONST EFI_GUID  mKlimtDiagGuid     = KLIMT_DIAG_PROTOCOL_GUID;
STATIC CONST EFI_GUID  mShellFileGuid     = SHELL_GUID;

STATIC KLIMT_DIAG_PROTOCOL           *mDiag  = NULL;
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  *mGop   = NULL;
STATIC EFI_GRAPHICS_OUTPUT_BLT_PIXEL *mFb    = NULL;    // off-screen page
STATIC UINTN                         mW, mH;
STATIC KLIMT_SETUP                   mSet;
STATIC BOOLEAN                       mSetLoaded;
STATIC CHAR8                         mSetNote[48];
STATIC UINT32                        mLut[D2_LUT_N];
STATIC UINTN                         mLutN;
STATIC UINT32                        mClLut[2][D2_LUT_N];  // [0] A720, [1] X4
STATIC UINTN                         mClLutN[2];
STATIC CHAR8                         mKeep[512];      // lines of setup.ini that this version does not know
STATIC AP_BRIDGE_PROTOCOL            *mBridge = NULL;
STATIC CONST EFI_GUID                mBridgeGuid   = AP_BRIDGE_PROTOCOL_GUID;
STATIC CONST EFI_GUID                mFlagPageGuid = KLIMT_FLAG_PAGE_GUID;
STATIC CONST EFI_GUID                mSmbios3Guid  = { 0xf2fd1544, 0x9794, 0x4a2c, { 0x99, 0x2e, 0xe5, 0xbb, 0xcf, 0x20, 0xe3, 0x94 } };
STATIC UINT32                        mOcValue;        // 0 = off; else FDVFS units (session only)
STATIC UINT32                        mLastWritten;    // FDVFS value last written by us
STATIC UINT32                        mMeasured;       // MHz of the X925, 0 = not measured
STATIC UINT32                        mBootMhz;        // MHz of the core that runs UEFI
STATIC UINT64                        mStartCnt;
STATIC UINT64                        mCntFrq;
STATIC EFI_HANDLE                    mImage;
STATIC KLIMT_AUDIO_PROTOCOL          *mAud = NULL;
STATIC CONST EFI_GUID                mKlimtAudioGuid = KLIMT_AUDIO_PROTOCOL_GUID;

STATIC
KLIMT_AUDIO_PROTOCOL *
Aud (
  VOID
  )
{
  if (mAud == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtAudioGuid, NULL, (VOID **)&mAud)) ||
        (mAud->Revision < KLIMT_AUDIO_PROTOCOL_REVISION))
    {
      mAud = NULL;
    }
  }

  return mAud;
}

// =================================================================== log
STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[96];
  VA_LIST  Args;

  if (mDiag == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag))) {
      mDiag = NULL;
      return;
    }
  }

  if ((mDiag->Revision < 0x00080002) || (mDiag->PrintLine == NULL)) {
    return;
  }

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  mDiag->PrintLine (Color, Buf);
}

STATIC
VOID
DiagMode (
  IN UINT32  Mode
  )
{
  if (mDiag == NULL) {
    (VOID)gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag);
  }

  if ((mDiag != NULL) && (mDiag->Revision >= 0x00090006) && (mDiag->SetMode != NULL)) {
    (VOID)mDiag->SetMode (Mode);
  }
}

// =================================================================== timer
STATIC
UINT64
Cnt (
  VOID
  )
{
  UINT64  T;

 #ifdef KLIMT_HOST_SIM
  T = HostSimCnt ();
 #else
  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (T) : : "memory");
 #endif
  return T;
}

STATIC
UINT32
SecondsSinceStart (
  VOID
  )
{
  return (UINT32)((Cnt () - mStartCnt) / mCntFrq);
}

/** 8 dependent ADDs per loop -> ~8 cycles per iteration on any core. Returns MHz. **/
STATIC
UINT32
MeasureMhz (
  VOID
  )
{
  UINT64  T0;
  UINT64  T1;
  UINT64  N;
  UINT64  X;
  UINT64  Best;
  UINTN   Run;

  Best = 0;
  for (Run = 0; Run < 3; Run++) {
    N  = 400000;
    X  = 0;
    T0 = Cnt ();
 #ifdef KLIMT_HOST_SIM
    HostSimSpin (&N, &X);
 #else
    __asm__ volatile (
      "1:\n"
      "add %1, %1, #1\n add %1, %1, #1\n add %1, %1, #1\n add %1, %1, #1\n"
      "add %1, %1, #1\n add %1, %1, #1\n add %1, %1, #1\n add %1, %1, #1\n"
      "subs %0, %0, #1\n"
      "b.ne 1b\n"
      : "+r" (N), "+r" (X) : : "cc");
 #endif
    T1 = Cnt ();
    if (T1 > T0) {
      // cycles = 400000 * 8; MHz = cycles / (ticks / frq) / 1e6
      X = (3200000ULL * mCntFrq) / ((T1 - T0) * 1000000ULL);
      if (X > Best) {
        Best = X;
      }
    }
  }

  return (UINT32)Best;
}

// =================================================================== keys
STATIC
BOOLEAN
SpmiRead6363 (
  IN  UINT16  Addr,
  OUT UINT8   *Value
  )
{
  UINTN  Wait;

  *Value = 0xFF;
  for (Wait = 0; Wait < 10000; Wait++) {
    if ((MmioRead32 (PMIF_BASE + SWINF2_STA) & 0xE) == 0) {
      break;
    }

    gBS->Stall (2);
  }

  if (Wait == 10000) {
    return FALSE;
  }

  MmioWrite32 (PMIF_BASE + SWINF2_ACC, 0xC0000000u | ((UINT32)MT6363_SID << 24) | Addr);
  for (Wait = 0; Wait < 10000; Wait++) {
    if ((MmioRead32 (PMIF_BASE + SWINF2_STA) & 0xE) == 0xC) {
      *Value = (UINT8)(MmioRead32 (PMIF_BASE + SWINF2_RDATA) & 0xFF);
      MmioWrite32 (PMIF_BASE + SWINF2_VLD_CLR, 1);
      return TRUE;
    }

    gBS->Stall (2);
  }

  MmioWrite32 (PMIF_BASE + SWINF2_VLD_CLR, 1);
  return FALSE;
}

#define K_UP    1
#define K_DOWN  2
#define K_PWR   4

STATIC UINT8   mTopRaw   = 0xFF;
STATIC BOOLEAN mSpmiOk   = FALSE;
STATIC UINT32  mGpioRaw  = 0;

STATIC
UINT32
KeysNow (
  VOID
  )
{
  UINT32  K;
  UINT8   V;

  K        = 0;
  mGpioRaw = MmioRead32 (GPIO_DIN_60);
  if ((mGpioRaw & GPIO_BIT_60) == 0) {
    K |= K_UP;
  }

  mSpmiOk = SpmiRead6363 (MT6363_TOPSTATUS, &V);
  if (mSpmiOk) {
    mTopRaw = V;
    if ((V & TOP_VOLDN) == 0) {
      K |= K_DOWN;
    }

    if ((V & TOP_PWRKEY) == 0) {
      K |= K_PWR;
    }
  }

  return K;
}

STATIC UINT32  mHeld      = 0;     // debounced state
STATIC UINT64  mRepeatAt  = 0;

/**
  Returns one key event (K_UP/K_DOWN/K_PWR) or 0. Up/down auto-repeat while held (400 ms, then 120 ms).
  Power fires on release (short press); a press longer than 3 s is ignored (hardware reset hold).
**/
STATIC UINT64  mPwrDownAt = 0;

STATIC
UINT32
KeyEvent (
  VOID
  )
{
  UINT32  Now;
  UINT32  Pressed;
  UINT32  Released;
  UINT64  T;

  Now      = KeysNow ();
  Pressed  = Now & ~mHeld;
  Released = mHeld & ~Now;
  mHeld    = Now;
  T        = Cnt ();
  if ((Pressed & K_PWR) != 0) {
    mPwrDownAt = T;
  }

  if ((Released & K_PWR) != 0) {
    if ((T - mPwrDownAt) < 3 * mCntFrq) {
      return K_PWR;
    }
  }

  if ((Pressed & K_UP) != 0) {
    mRepeatAt = T + (mCntFrq * 400) / 1000;
    return K_UP;
  }

  if ((Pressed & K_DOWN) != 0) {
    mRepeatAt = T + (mCntFrq * 400) / 1000;
    return K_DOWN;
  }

  if (((Now & (K_UP | K_DOWN)) != 0) && (T >= mRepeatAt)) {
    mRepeatAt = T + (mCntFrq * 120) / 1000;
    return ((Now & K_UP) != 0) ? K_UP : K_DOWN;
  }

  return 0;
}

// =================================================================== drawing
STATIC
VOID
Fill (
  IN UINTN   X,
  IN UINTN   Y,
  IN UINTN   W,
  IN UINTN   H,
  IN UINT32  Rgb
  )
{
  UINTN                          r;
  UINTN                          c;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  P;

  P.Blue     = (UINT8)(Rgb & 0xFF);
  P.Green    = (UINT8)((Rgb >> 8) & 0xFF);
  P.Red      = (UINT8)((Rgb >> 16) & 0xFF);
  P.Reserved = 0;
  if (X >= mW || Y >= mH) {
    return;
  }

  if (X + W > mW) {
    W = mW - X;
  }

  if (Y + H > mH) {
    H = mH - Y;
  }

  for (r = 0; r < H; r++) {
    for (c = 0; c < W; c++) {
      mFb[(Y + r) * mW + X + c] = P;
    }
  }
}

STATIC
VOID
Text (
  IN UINTN        Col,
  IN UINTN        Row,
  IN UINT32       Fg,
  IN UINT32       Bg,
  IN CONST CHAR8  *Str
  )
{
  UINTN  i;
  UINTN  gr;
  UINTN  b;
  UINT8  Chr;
  UINT8  Bits;
  UINTN  X0;
  UINTN  Y0;

  Y0 = TOP_Y + Row * LINE_H;
  for (i = 0; Str[i] != '\0' && Col + i < COLS + 1; i++) {
    X0  = 8 + (Col + i) * CW;
    Fill (X0, Y0, CW, LINE_H, Bg);
    Chr = (UINT8)Str[i];
    if ((Chr < KLIMT_FONT_FIRST_CHAR) || (Chr > KLIMT_FONT_LAST_CHAR) || (Chr == ' ')) {
      continue;
    }

    for (gr = 0; gr < KLIMT_FONT_HEIGHT; gr++) {
      Bits = gKlimtFont8x19[(Chr - KLIMT_FONT_FIRST_CHAR) * KLIMT_FONT_HEIGHT + gr];
      for (b = 0; b < 8; b++) {
        if ((Bits & (0x80 >> b)) != 0) {
          Fill (X0 + b * SCALE, Y0 + 3 + gr * SCALE, SCALE, SCALE, Fg);
        }
      }
    }
  }
}

STATIC
VOID
TextF (
  IN UINTN        Col,
  IN UINTN        Row,
  IN UINT32       Fg,
  IN UINT32       Bg,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[COLS + 8];
  VA_LIST  Args;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  Text (Col, Row, Fg, Bg, Buf);
}

/** Full-width row (padded) **/
STATIC
VOID
Bar (
  IN UINTN        Row,
  IN UINT32       Fg,
  IN UINT32       Bg,
  IN CONST CHAR8  *Str
  )
{
  CHAR8  Buf[COLS + 2];
  UINTN  n;

  SetMem (Buf, COLS, ' ');
  Buf[COLS] = '\0';
  n = AsciiStrLen (Str);
  if (n > COLS) {
    n = COLS;
  }

  CopyMem (Buf, Str, n);
  Text (0, Row, Fg, Bg, Buf);
}

STATIC
VOID
Present (
  VOID
  )
{
  if (mGop != NULL) {
    (VOID)mGop->Blt (mGop, mFb, EfiBltBufferToVideo, 0, 0, 0, 0, mW, mH, 0);
  }
}

STATIC
VOID
ClearPage (
  IN CONST CHAR8  *Tab
  )
{
  CHAR8  T[COLS + 2];

  Fill (0, 0, mW, mH, P_BG);
  Bar (0, P_HDR_FG, P_HDR_BG, "        pIMP Setup Utility  -  klimt (MT6991)");
  AsciiSPrint (T, sizeof (T), " %a", Tab);
  Bar (1, P_HI, P_BG, T);
  Bar (2, P_FG, P_BG, "----------------------------------------------------");
  Bar (ROWS - 4, P_FG, P_BG, "----------------------------------------------------");
  Bar (ROWS - 3, P_HELP, P_BG, " Vol+/Vol- : Select Item     Power : Enter/Change");
  Bar (ROWS - 2, P_HELP, P_BG, " Boot Menu v" APP_VERSION "    Hold Power >8 s = hard reset");
}

// =================================================================== settings
/** The LUT value of the A720 (0) or X4 (1) cluster that is closest to Mhz from below. **/
STATIC
UINT32
ClusterLutValue (
  IN UINTN   Cluster,
  IN UINT32  Mhz
  )
{
  UINTN  i;

  for (i = 0; i < mClLutN[Cluster]; i++) {
    if (mClLut[Cluster][i] <= Mhz) {
      return mClLut[Cluster][i];
    }
  }

  return mClLut[Cluster][mClLutN[Cluster] - 1];
}

STATIC
VOID
SetDefaults (
  VOID
  )
{
  mSet.Debug       = 0;
  mSet.MenuTimeout = 5;
  mSet.BootWait    = 20;
  mSet.DefaultBoot = 0;
  mSet.CpuMode     = 1;
  mSet.CpuMaxMhz   = (mLutN > 0) ? mLut[0] : 3730;
  mSet.Cores       = 0;
  mSet.ClusterMhz[0] = ClusterLutValue (0, A720_DEFAULT_MHZ);
  mSet.ClusterMhz[1] = ClusterLutValue (1, X4_DEFAULT_MHZ);
}

STATIC
BOOLEAN
LutHas (
  IN UINT32  Mhz
  )
{
  UINTN  i;

  for (i = 0; i < mLutN; i++) {
    if (mLut[i] == Mhz) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
ReadLut (
  VOID
  )
{
  UINTN   i;
  UINTN   d;
  UINT32  V;

  STATIC CONST UINT32  Builtin[D2_LUT_N] = {
    3730, 3600, 3500, 3400, 3300, 3200, 3100, 3000, 2900, 2800, 2700, 2600, 2500, 2400, 2300,
    2200, 2100, 2000, 1900, 1800, 1700, 1600, 1500, 1400, 1300, 1200, 1100, 1000, 900, 798
  };
  STATIC CONST UINT32  BuiltinCl[2][8] = {
    { 2400, 2200, 2000, 1800, 1600, 1400, 1200, 1000 },
    { 3300, 3000, 2800, 2600, 2400, 2000, 1600, 1200 }
  };

  mLutN = 0;
  for (i = 0; i < D2_LUT_N; i++) {
    V = MmioRead32 (D2_BASE + i * 4) & 0xFFF;
    if ((V < 300) || (V > 4000) || ((mLutN > 0) && (V >= mLut[mLutN - 1]))) {
      break;
    }

    mLut[mLutN++] = V;
  }

  if (mLutN < 8) {
    CopyMem (mLut, Builtin, sizeof (Builtin));
    mLutN = D2_LUT_N;
  }

  for (d = 0; d < 2; d++) {
    mClLutN[d] = 0;
    for (i = 0; i < D2_LUT_N; i++) {
      V = MmioRead32 (DOM_BASE (d) + i * 4) & 0xFFF;
      if ((V < 300) || (V > 4000) || ((mClLutN[d] > 0) && (V >= mClLut[d][mClLutN[d] - 1]))) {
        break;
      }

      mClLut[d][mClLutN[d]++] = V;
    }

    if (mClLutN[d] < 4) {
      CopyMem (mClLut[d], BuiltinCl[d], sizeof (BuiltinCl[d]));
      mClLutN[d] = 8;
    }
  }
}

/** UFS ESP root (non-USB fs with bootmgfw.efi) **/
STATIC
BOOLEAN
IsUsbPath (
  IN EFI_DEVICE_PATH_PROTOCOL  *Dp
  )
{
  while (!IsDevicePathEnd (Dp)) {
    if ((DevicePathType (Dp) == MESSAGING_DEVICE_PATH) &&
        ((DevicePathSubType (Dp) == MSG_USB_DP) || (DevicePathSubType (Dp) == MSG_USB_CLASS_DP) ||
         (DevicePathSubType (Dp) == MSG_USB_WWID_DP)))
    {
      return TRUE;
    }

    Dp = NextDevicePathNode (Dp);
  }

  return FALSE;
}

STATIC
EFI_HANDLE
FindUfsWindows (
  OUT UINTN  *FsCount,
  OUT UINTN  *Hits
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            i;
  EFI_HANDLE                       Found;
  EFI_DEVICE_PATH_PROTOCOL         *Dp;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;

  *FsCount = 0;
  *Hits    = 0;
  Found    = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return NULL;
  }

  *FsCount = Count;
  for (i = 0; i < Count; i++) {
    Dp = DevicePathFromHandle (Handles[i]);
    if ((Dp == NULL) || IsUsbPath (Dp) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
    {
      continue;
    }

    if (!EFI_ERROR (Root->Open (Root, &File, WIN_FILE, EFI_FILE_MODE_READ, 0))) {
      File->Close (File);
      (*Hits)++;
      if (Found == NULL) {
        Found = Handles[i];
      }
    }

    Root->Close (Root);
  }

  FreePool (Handles);
  return Found;
}

STATIC
EFI_HANDLE
FindUsbBootFile (
  OUT UINTN  *FsCount,
  OUT UINTN  *UsbFsCount
  )
{
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            i;
  EFI_HANDLE                       Found;
  EFI_DEVICE_PATH_PROTOCOL         *Dp;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;

  *FsCount    = 0;
  *UsbFsCount = 0;
  Found       = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    return NULL;
  }

  *FsCount = Count;
  for (i = 0; (i < Count) && (Found == NULL); i++) {
    Dp = DevicePathFromHandle (Handles[i]);
    if ((Dp == NULL) || !IsUsbPath (Dp)) {
      continue;
    }

    (*UsbFsCount)++;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
    {
      continue;
    }

    if (!EFI_ERROR (Root->Open (Root, &File, BOOT_FILE, EFI_FILE_MODE_READ, 0))) {
      File->Close (File);
      Found = Handles[i];
    }

    Root->Close (Root);
  }

  FreePool (Handles);
  return Found;
}

STATIC
EFI_FILE_PROTOCOL *
OpenEspRoot (
  VOID
  )
{
  EFI_HANDLE                       H;
  UINTN                            Fs;
  UINTN                            Hits;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_FILE_PROTOCOL                *Root;

  H = FindUfsWindows (&Fs, &Hits);
  if ((H == NULL) || EFI_ERROR (gBS->HandleProtocol (H, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)) ||
      EFI_ERROR (Sfs->OpenVolume (Sfs, &Root)))
  {
    return NULL;
  }

  return Root;
}

STATIC
UINT32
ParseU32 (
  IN CONST CHAR8  *P
  )
{
  UINT32  V;

  V = 0;
  while ((*P >= '0') && (*P <= '9')) {
    V = V * 10 + (UINT32)(*P - '0');
    if (V > 100000) {
      return 0xFFFFFFFF;
    }

    P++;
  }

  return V;
}

STATIC
VOID
ApplyKey (
  IN CONST CHAR8  *K,
  IN UINT32       V
  )
{
  if (V == 0xFFFFFFFF) {
    return;
  }

  if (AsciiStrCmp (K, "debug") == 0) {
    mSet.Debug = (V != 0) ? 1 : 0;
  } else if (AsciiStrCmp (K, "menu_timeout") == 0) {
    mSet.MenuTimeout = (V <= 30) ? V : 5;
  } else if (AsciiStrCmp (K, "boot_wait") == 0) {
    mSet.BootWait = ((V >= 5) && (V <= 60)) ? V : 20;
  } else if (AsciiStrCmp (K, "default_boot") == 0) {
    mSet.DefaultBoot = (V <= 1) ? V : 0;
  } else if (AsciiStrCmp (K, "cpu_mode") == 0) {
    mSet.CpuMode = (V <= 1) ? V : 1;
  } else if (AsciiStrCmp (K, "cpu_max_mhz") == 0) {
    if (LutHas (V)) {
      mSet.CpuMaxMhz = V;
    }
  } else if (AsciiStrCmp (K, "cores") == 0) {
    mSet.Cores = ((V == 1) || (V == 4)) ? V : 0;
  } else if (AsciiStrCmp (K, "d0_max_mhz") == 0) {
    mSet.ClusterMhz[0] = ClusterLutValue (0, V);
  } else if (AsciiStrCmp (K, "d1_max_mhz") == 0) {
    mSet.ClusterMhz[1] = ClusterLutValue (1, V);
  }
}

STATIC
BOOLEAN
KnownKey (
  IN CONST CHAR8  *K
  )
{
  STATIC CONST CHAR8  *Keys[] = {
    "debug", "menu_timeout", "boot_wait", "default_boot", "cpu_mode", "cpu_max_mhz", "cores", "d0_max_mhz", "d1_max_mhz"
  };
  UINTN  i;

  for (i = 0; i < ARRAY_SIZE (Keys); i++) {
    if (AsciiStrCmp (K, Keys[i]) == 0) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
LoadSettings (
  VOID
  )
{
  EFI_FILE_PROTOCOL  *Root;
  EFI_FILE_PROTOCOL  *F;
  CHAR8              *Buf;
  UINTN              Size;
  UINTN              i;
  CHAR8              *Line;
  CHAR8              *Eq;

  SetDefaults ();
  mKeep[0]   = '\0';
  mSetLoaded = FALSE;
  Root       = OpenEspRoot ();
  if (Root == NULL) {
    AsciiStrCpyS (mSetNote, sizeof (mSetNote), "no UFS ESP - defaults");
    return;
  }

  if (EFI_ERROR (Root->Open (Root, &F, L"\\klimt\\setup.ini", EFI_FILE_MODE_READ, 0))) {
    AsciiStrCpyS (mSetNote, sizeof (mSetNote), "no setup.ini - defaults");
    Root->Close (Root);
    return;
  }

  Buf  = AllocateZeroPool (4097);
  Size = 4096;
  if ((Buf != NULL) && !EFI_ERROR (F->Read (F, &Size, Buf))) {
    Buf[Size] = '\0';
    Line      = Buf;
    for (i = 0; i <= Size; i++) {
      if ((Buf[i] == '\n') || (Buf[i] == '\r') || (Buf[i] == '\0')) {
        Buf[i] = '\0';
        Eq     = Line;
        while ((*Eq != '\0') && (*Eq != '=')) {
          Eq++;
        }

        if ((*Eq == '=') && (*Line != '#')) {
          *Eq = '\0';
          if (KnownKey (Line)) {
            ApplyKey (Line, ParseU32 (Eq + 1));
          } else if (AsciiStrLen (mKeep) + AsciiStrLen (Line) + AsciiStrLen (Eq + 1) + 4 < sizeof (mKeep)) {
            AsciiStrCatS (mKeep, sizeof (mKeep), Line);
            AsciiStrCatS (mKeep, sizeof (mKeep), "=");
            AsciiStrCatS (mKeep, sizeof (mKeep), Eq + 1);
            AsciiStrCatS (mKeep, sizeof (mKeep), "\r\n");
          }
        }

        Line = &Buf[i + 1];
      }
    }

    mSetLoaded = TRUE;
    AsciiStrCpyS (mSetNote, sizeof (mSetNote), "\\klimt\\setup.ini loaded");
  } else {
    AsciiStrCpyS (mSetNote, sizeof (mSetNote), "setup.ini read error - defaults");
  }

  if (Buf != NULL) {
    FreePool (Buf);
  }

  F->Close (F);
  Root->Close (Root);
}

STATIC
EFI_STATUS
SaveSettings (
  VOID
  )
{
  EFI_FILE_PROTOCOL  *Root;
  EFI_FILE_PROTOCOL  *Dir;
  EFI_FILE_PROTOCOL  *F;
  EFI_STATUS         Status;
  CHAR8              Buf[1024];
  UINTN              Size;

  Root = OpenEspRoot ();
  if (Root == NULL) {
    return EFI_NOT_FOUND;
  }

  Status = Root->Open (Root, &Dir, L"\\klimt", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                 EFI_FILE_DIRECTORY);
  if (!EFI_ERROR (Status)) {
    Dir->Close (Dir);
  }

  // delete + create = no stale tail from a longer old file
  if (!EFI_ERROR (Root->Open (Root, &F, L"\\klimt\\setup.ini", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
    (VOID)F->Delete (F);
  }

  Status = Root->Open (Root, &F, L"\\klimt\\setup.ini", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
  if (EFI_ERROR (Status)) {
    Root->Close (Root);
    return Status;
  }

  Size = AsciiSPrint (Buf, sizeof (Buf),
           "# pIMP Boot Menu settings (KlimtBootApp v" APP_VERSION "). Overclock is never saved.\r\n"
           "debug=%u\r\nmenu_timeout=%u\r\nboot_wait=%u\r\ndefault_boot=%u\r\ncpu_mode=%u\r\ncpu_max_mhz=%u\r\n"
           "cores=%u\r\nd0_max_mhz=%u\r\nd1_max_mhz=%u\r\n%a",
           mSet.Debug, mSet.MenuTimeout, mSet.BootWait, mSet.DefaultBoot, mSet.CpuMode, mSet.CpuMaxMhz, mSet.Cores,
           mSet.ClusterMhz[0], mSet.ClusterMhz[1], mKeep);
  Status = F->Write (F, &Size, Buf);
  if (!EFI_ERROR (Status)) {
    Status = F->Flush (F);
  }

  F->Close (F);
  Root->Close (Root);
  return Status;
}

// =================================================================== CPU
STATIC
BOOLEAN
FdvfsOk (
  VOID
  )
{
  return (BOOLEAN)(MmioRead32 (FDVFS_MAGIC_REG) == FDVFS_MAGIC);
}

STATIC
UINT32
MhzToFdvfs (
  IN UINT32  Mhz
  )
{
  return (Mhz * 1000 + FDVFS_UNIT_KHZ - 1) / FDVFS_UNIT_KHZ;
}

STATIC
UINT32
SessionFdvfs (
  VOID
  )
{
  return (mOcValue != 0) ? mOcValue : MhzToFdvfs (mSet.CpuMaxMhz);
}

// =================================================================== cores
STATIC CHAR8   mCoreLine[COLS + 2] = "not tested yet";
STATIC UINT32  mCoreColor          = P_FG;

STATIC
CONST AP_BRIDGE_REPORT *
CoreReport (
  VOID
  )
{
  if ((mBridge == NULL) && EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mBridgeGuid, NULL, (VOID **)&mBridge))) {
    mBridge = NULL;
    return NULL;
  }

  return mBridge->GetReport (mBridge);
}

STATIC
CONST CHAR8 *
CoreName (
  IN UINT64  Mpidr
  )
{
  UINT32  Cpu;

  Cpu = (UINT32)(Mpidr >> 8) & 0xFF;
  return (Cpu <= 3) ? "A720" : ((Cpu <= 6) ? "X4  " : "X925");
}

STATIC
CONST CHAR8 *
CoreStatus (
  IN AP_CORE_STATUS  Status
  )
{
  STATIC CONST CHAR8  *Names[] = {
    "running UEFI", "ok", "not used", "in use", "does not start", "does not stop", "too slow", "no context"
  };

  return ((UINTN)Status < ARRAY_SIZE (Names)) ? Names[Status] : "?";
}

/** Clock requests for the A720 and X4 clusters. The vendor driver enables a domain first, then one request per core. **/
STATIC
VOID
ClusterRequest (
  VOID
  )
{
  UINTN  Cpu;
  UINTN  d;

  if (!FdvfsOk ()) {
    return;
  }

  for (d = 0; d < 2; d++) {
    MmioWrite32 (DOM_BASE (d) + DOM_ENABLE, MmioRead32 (DOM_BASE (d) + DOM_ENABLE) | 1);
  }

  for (Cpu = 0; Cpu <= 6; Cpu++) {
    MmioWrite32 (FDVFS_REQ_BASE + 4 * Cpu, MhzToFdvfs (mSet.ClusterMhz[(Cpu <= 3) ? 0 : 1]));
  }

  gBS->Stall (20000);
}

/** SMBIOS type 4: number of enabled cores and threads (the table has no checksum over its contents). **/
STATIC
VOID
SmbiosCores (
  IN UINT8  Enabled
  )
{
  SMBIOS_TABLE_3_0_ENTRY_POINT  *Ep;
  SMBIOS_TABLE_TYPE4            *T4;
  UINT8                         *p;
  UINT8                         *End;
  UINTN                         i;

  Ep = NULL;
  for (i = 0; i < gST->NumberOfTableEntries; i++) {
    if (CompareGuid (&gST->ConfigurationTable[i].VendorGuid, &mSmbios3Guid)) {
      Ep = gST->ConfigurationTable[i].VendorTable;
    }
  }

  if ((Ep == NULL) || (CompareMem (Ep->AnchorString, "_SM3_", 5) != 0)) {
    return;
  }

  p   = (UINT8 *)(UINTN)Ep->TableAddress;
  End = p + Ep->TableMaximumSize;
  while ((p + 4 <= End) && (p[1] >= 4) && (p[0] != 127)) {
    if ((p[0] == 4) && (p[1] >= OFFSET_OF (SMBIOS_TABLE_TYPE4, ThreadCount2) + 2)) {
      T4                   = (SMBIOS_TABLE_TYPE4 *)p;
      T4->EnabledCoreCount = Enabled;
      WriteUnaligned16 (&T4->EnabledCoreCount2, Enabled);
      if (p[1] >= OFFSET_OF (SMBIOS_TABLE_TYPE4, ThreadEnabled) + 2) {
        WriteUnaligned16 (&T4->ThreadEnabled, Enabled);
      }
    }

    for (p += p[1]; (p + 2 <= End) && ((p[0] != 0) || (p[1] != 0)); p++) {
    }

    p += 2;
  }
}

STATIC
CONST CHAR8 *
CoresText (
  VOID
  )
{
  return (mSet.Cores == 0) ? "All 8" : (mSet.Cores == 4) ? "First 4" : "1 core";
}

STATIC
UINT64
BootMpidr (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, mpidr_el1" : "=r" (V));
  return V;
}

/** Event counters of the performance monitors of this core. **/
STATIC
UINT32
BootPmuCounters (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, pmcr_el0" : "=r" (V));
  return (UINT32)(V >> 11) & 0x1F;
}

/** See PICTURE_DOWN. **/
STATIC
VOID
LowerPicture (
  IN BOOLEAN  Down
  )
{
  STATIC BOOLEAN                        IsDown;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE     *Mode;
  UINTN                                 Bytes;

  if ((PICTURE_DOWN == 0) || (Down == IsDown) || (mGop == NULL) || (mGop->Mode == NULL) || (mGop->Mode->Info == NULL) ||
      (mGop->Mode->FrameBufferBase == 0) || (mGop->Mode->Info->VerticalResolution <= 2 * PICTURE_DOWN))
  {
    return;
  }

  Mode   = mGop->Mode;
  Bytes  = (UINTN)PICTURE_DOWN * Mode->Info->PixelsPerScanLine * 4;
  IsDown = Down;
  if (Down) {
    Mode->FrameBufferBase          += Bytes;
    Mode->FrameBufferSize          -= Bytes;
    Mode->Info->VerticalResolution -= PICTURE_DOWN;
  } else {
    Mode->FrameBufferBase          -= Bytes;
    Mode->FrameBufferSize          += Bytes;
    Mode->Info->VerticalResolution += PICTURE_DOWN;
  }

  Log (C_WHITE, "BOOT picture at %lx, %u lines", Mode->FrameBufferBase, Mode->Info->VerticalResolution);
}

/**
  Test the cores and make them ready for the operating system: MADT (ApBridgeDxe), DSDT (flag page), SMBIOS.
  Whatever goes wrong here ends in the boot core alone, as before v0.8.
**/
STATIC
VOID
PrepareCores (
  VOID
  )
{
  CONST AP_BRIDGE_REPORT  *R;
  CONST AP_CORE_REPORT    *C;
  EFI_STATUS              Status;
  UINT32                  Mask;
  UINTN                   i;

  R = CoreReport ();
  if (R == NULL) {
    AsciiStrCpyS (mCoreLine, sizeof (mCoreLine), "1 core (no ApBridgeDxe in this image)");
    mCoreColor = P_WARN;
    Log (C_YELLOW, "CORES %a", mCoreLine);
    return;
  }

  if (R->Last.Valid && !R->Last.LeftUefi) {
    Log (C_WHITE, "CORES last time: cores tested, no system took over");
  }

  if (R->Last.Valid && R->Last.LeftUefi) {          // log lines: 76 characters at most
    CHAR8  Times[COLS + 2];
    UINTN  Len;

    Log ((R->Last.Passed == R->Last.Expected) ? C_GREEN : C_YELLOW,
         "CORES last start: %u of %u through, asked %x came %x, state %u way %u ebs %u", R->Last.Passed, R->Last.Expected,
         R->Last.Asked, R->Last.Came, R->Last.State, R->Last.How, R->Last.LeftUefi);
    Len = 0;
    for (i = 0; i < AP_BRIDGE_CORES; i++) {
      if ((R->Last.Came & (1U << i)) != 0) {
        Len += AsciiSPrint (Times + Len, sizeof (Times) - Len, " %u:%u", (UINT32)i, R->Last.CameUs[i]);
        if (Len > 36) {
          Log (C_WHITE, "CORES last through at us:%a", Times);
          Len = 0;
        }
      }
    }

    if (Len != 0) {
      Log (C_WHITE, "CORES last through at us:%a", Times);
    }

    Log (C_WHITE, "CORES last start: seen %u ms, set %u ns, first +%u ns, last %u ms", R->Last.SeenMs, R->Last.PatchNs,
         R->Last.FirstNs, R->Last.LastMs);
    Log (C_WHITE, "CORES last entry %lx: %08x %08x %08x %08x", R->Last.Entry, R->Last.Insn[0], R->Last.Insn[1], R->Last.Insn[2],
         R->Last.Insn[3]);
  }

  if (mSet.Cores != 1) {
    ClusterRequest ();
  }

  Status = mBridge->Prepare (mBridge, mSet.Cores, CORE_MIN_MHZ,
                             (mSet.Debug ? CORE_MARKS : 0) | AP_BRIDGE_FLAG_NO_FALLBACK);
  Mask   = 1;
  for (i = 0; i < R->Cores; i++) {
    C = &R->Core[i];
    if ((C->Status == ApCoreGood) && (C->Uid < 32)) {
      Mask |= 1U << C->Uid;
    }

    if (C->Status == ApCoreBoot) {
      Log (C_GREEN, "CORES cpu%u %a uid%u runs UEFI", (UINT32)(C->Mpidr >> 8) & 0xFF, CoreName (C->Mpidr), C->Uid);
      continue;
    }

    Log ((C->Status <= ApCoreLeftOut) ? C_GREEN : C_YELLOW,
         "CORES cpu%u %a uid%u %a, on %u off %u us, %u MHz, pmu %u, x0 %a, psci %d", (UINT32)(C->Mpidr >> 8) & 0xFF, CoreName (C->Mpidr),
         C->Uid, CoreStatus (C->Status), C->StartUs, C->OffUs, C->Mhz, C->PmuCounters, C->KeepsContext ? "kept" : "lost", C->Psci);
    if (C->Stage != 0) {
      Log (C_YELLOW, "CORES   stage %c start %u arrived %u, CPU_OFF x%u ret %d, aff %d", C->Stage, C->Starts, C->Arrived,
           C->OffTries, C->OffError, C->Affinity);
      if (C->Status == ApCoreNotOffAgain) {
        UINTN  Rd = KLIMT_GICR_BASE + ((UINTN)(C->Mpidr >> 8) & 0xFF) * 0x20000;

        Log (C_YELLOW, "CORES   GICR wake %x pend %08x act %08x en %08x", MmioRead32 (Rd + 0x14), MmioRead32 (Rd + 0x10200),
             MmioRead32 (Rd + 0x10300), MmioRead32 (Rd + 0x10100));
      }
    }
  }

  if (EFI_ERROR (Status) || (R->Mode == ApModeOff)) {
    Mask = 1;
  }

  for (i = 0; i < gST->NumberOfTableEntries; i++) {
    if (CompareGuid (&gST->ConfigurationTable[i].VendorGuid, &mFlagPageGuid)) {
      *(volatile UINT32 *)((UINT8 *)gST->ConfigurationTable[i].VendorTable + KLIMT_FLAG_CPUS) = Mask;
    }
  }

  SmbiosCores ((UINT8)(EFI_ERROR (Status) ? 1 : R->ForOs));
  if (!EFI_ERROR (Status) && (R->Mode == ApModeBridge)) {
    AsciiSPrint (mCoreLine, sizeof (mCoreLine), "%u of %u cores ready (cpu%u watches)", R->ForOs, R->Cores,
                 (UINT32)(R->Core[R->Watcher].Mpidr >> 8) & 0xFF);
  } else {
    AsciiSPrint (mCoreLine, sizeof (mCoreLine), "%u core(s): %a", R->ForOs, (R->Why != NULL) ? R->Why : R->Text);
  }

  mCoreColor = (!EFI_ERROR (Status) && ((R->ForOs == R->Cores) || (mSet.Cores != 0))) ? P_OK : P_WARN;
  Log ((mCoreColor == P_OK) ? C_GREEN : C_YELLOW, "CORES %a", mCoreLine);
  Log (C_CYAN, "CORES %r, mode %u: %a", Status, (UINT32)R->Mode, R->Text);
  if (R->Why != NULL) {
    Log (C_YELLOW, "CORES why one core: %a", R->Why);
  }

  Log (C_CYAN, "CORES seen %u set %u ns, first +%u us, free %u us, fb %u, %u ms", R->SpottedNs, R->PatchNs,
       R->FirstNs / 1000, R->FreeUs, R->Fallback, R->TestMs);
  Log (C_CYAN, "CORES block %lx, RAM %lx-%lx", R->Block, R->RamLo, R->RamHi);
}

// =================================================================== pages
typedef enum {
  PgMain, PgCpu, PgOc, PgDiag, PgSetup, PgAudio
} PAGE;

typedef enum {
  ActNone, ActBootWin, ActBootUsb, ActShell, ActReboot, ActPowerOff, ActSaveExit
} ACTION;

STATIC BOOLEAN  mDirtySet = FALSE;
STATIC CHAR8    mStatus[COLS + 2];
STATIC UINT32   mStatusColor = P_HI;

STATIC
VOID
SetStatus (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  VA_LIST  Args;

  VA_START (Args, Fmt);
  AsciiVSPrint (mStatus, sizeof (mStatus), Fmt, Args);
  VA_END (Args);
  mStatusColor = Color;
}

STATIC
BOOLEAN
BootIsX925 (
  VOID
  )
{
  return (BOOLEAN)(((BootMpidr () >> 8) & 0xFF) == 7);
}

/**
  The clock of the X925, 0 = it cannot be measured. It is normally off while this menu runs: ApBridgeDxe starts it,
  lets it count its own cycles and switches it off again.
**/
STATIC
UINT32
MeasureX925 (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT32      Mhz;

  if (BootIsX925 ()) {
    gBS->Stall (30000);
    return MeasureMhz ();
  }

  if ((CoreReport () == NULL) || (mBridge->Revision < 0x00010001)) {
    return 0;
  }

  Status = mBridge->MeasureClock (mBridge, 0x700, 50000, &Mhz);
  AsciiStrCpyS (mCoreLine, sizeof (mCoreLine), "not tested yet");
  mCoreColor = P_FG;
  Log (EFI_ERROR (Status) ? C_YELLOW : C_CYAN, "MENU X925 request %u, measured on cpu7: %u MHz (%r)", mLastWritten, Mhz, Status);
  return EFI_ERROR (Status) ? 0 : Mhz;
}

/** Write the X925 request; Value in FDVFS units. It stays in force when the core is switched on later. **/
STATIC
VOID
CpuRequest (
  IN UINT32  Value
  )
{
  if (!FdvfsOk ()) {
    return;
  }

  MmioWrite32 (D2_BASE + 0x84, MmioRead32 (D2_BASE + 0x84) | 1);   // ENABLE (as vendor cpu_init; ACPI v0.10 did it)
  MmioWrite32 (FDVFS_CPU7_REQ, Value);
  mLastWritten = Value;
}

/** Request, measure, and say what came out of it. **/
STATIC
VOID
ApplyAndMeasure (
  IN UINT32  Value
  )
{
  if (!FdvfsOk ()) {
    mMeasured = 0;
    SetStatus (P_WARN, " no clock control (FDVFS magic missing)");
    return;
  }

  CpuRequest (Value);
  mMeasured = MeasureX925 ();
  if (mMeasured == 0) {
    SetStatus (P_WARN, " %u MHz requested, X925 could not be measured", Value * 26);
  } else if (mMeasured + 60 < Value * 26) {
    SetStatus (P_WARN, " %u MHz requested -> %u MHz (held back)", Value * 26, mMeasured);
  } else {
    SetStatus (P_OK, " %u MHz requested -> %u MHz measured", Value * 26, mMeasured);
  }
}

/** generic picker in a red box; returns chosen index or -1 **/
STATIC
INTN
Pick (
  IN CONST CHAR8  *Title,
  IN CHAR8        Items[][24],
  IN UINTN        Count,
  IN UINTN        Cur
  )
{
  UINTN   Top;
  UINTN   Vis;
  UINTN   i;
  UINTN   Row0;
  UINT32  K;
  CHAR8   Line[30];

  Vis  = (Count < 14) ? Count : 14;
  Top  = (Cur >= Vis) ? Cur - Vis + 1 : 0;
  Row0 = 10;
  for ( ; ; ) {
    Fill (8 + 13 * CW, TOP_Y + (Row0 - 1) * LINE_H, 26 * CW, (Vis + 3) * LINE_H, P_BOX_BG);
    TextF (14, Row0 - 1, P_HI, P_BOX_BG, "[ %a ]", Title);
    for (i = 0; i < Vis; i++) {
      AsciiSPrint (Line, sizeof (Line), " %-22a ", Items[Top + i]);
      Text (14, Row0 + i, (Top + i == Cur) ? P_BOX_BG : P_HI, (Top + i == Cur) ? P_HI : P_BOX_BG, Line);
    }

    TextF (14, Row0 + Vis + 1, P_HELP, P_BOX_BG, "%a", (Count > Vis) ? " (scroll)  Power=OK" : " Power=OK");
    Present ();
    do {
      gBS->Stall (20000);
      K = KeyEvent ();
    } while (K == 0);

    if (K == K_UP) {
      Cur = (Cur == 0) ? Count - 1 : Cur - 1;
    } else if (K == K_DOWN) {
      Cur = (Cur + 1) % Count;
    } else {
      return (INTN)Cur;
    }

    if (Cur < Top) {
      Top = Cur;
    } else if (Cur >= Top + Vis) {
      Top = Cur - Vis + 1;
    }
  }
}

STATIC
BOOLEAN
PickYesNo (
  IN CONST CHAR8  *Title,
  IN BOOLEAN      Cur
  )
{
  CHAR8  It[2][24];

  AsciiStrCpyS (It[0], 24, "No");
  AsciiStrCpyS (It[1], 24, "Yes");
  return (BOOLEAN)(Pick (Title, It, 2, Cur ? 1 : 0) == 1);
}

// --- item lists per page: label + value text, built every redraw
#define MAX_ITEMS  16
STATIC CHAR8   mLbl[MAX_ITEMS][COLS + 2];
STATIC UINTN   mN;
STATIC UINTN   mUsbFs;
STATIC BOOLEAN mUsbBoot;

STATIC
VOID
Item (
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  VA_LIST  Args;

  if (mN >= MAX_ITEMS) {
    return;
  }

  VA_START (Args, Fmt);
  AsciiVSPrint (mLbl[mN], sizeof (mLbl[0]), Fmt, Args);
  VA_END (Args);
  mN++;
}

STATIC
VOID
BuildItems (
  IN PAGE  Pg
  )
{
  mN = 0;
  switch (Pg) {
    case PgMain:
      Item ("Boot Windows (UFS)");
      Item ("Boot USB stick %a", mUsbBoot ? "(BOOTAA64.EFI found)" : "(none)");
      Item ("UEFI Shell");
      Item ("> CPU Configuration");
      Item ("> Overclock (experimental)");
      Item ("> Speaker / Microphone Test");
      Item ("> Hardware Diagnostics");
      Item ("> Setup Options");
      Item ("Save Changes and Boot Windows");
      Item ("Reboot");
      Item ("Power Off");
      break;
    case PgCpu:
      Item ("CPU Cores             [%a]", CoresText ());
      Item ("X925 Frequency Mode   [%a]", (mSet.CpuMode == 0) ? "Fixed" : "Windows governor");
      Item ("X925 Maximum          [%u MHz]", mSet.CpuMaxMhz);
      Item ("X4 Clock (cpu4-6)     [%u MHz]", mSet.ClusterMhz[1]);
      Item ("A720 Clock (cpu0-3)   [%u MHz]", mSet.ClusterMhz[0]);
      Item ("Apply X925 clock now and measure");
      Item ("Test all cores now (does not boot)");
      Item ("< Back");
      break;
    case PgOc:
      Item ("Overclock request     [%a]", (mOcValue == 0) ? "Off" : "");
      if (mOcValue != 0) {
        AsciiSPrint (mLbl[0], sizeof (mLbl[0]), "Overclock request     [%u MHz (%u)]", mOcValue * 26, mOcValue);
      }

      Item ("Measure again");
      Item ("< Back");
      break;
    case PgDiag:
      Item ("< Back  (values refresh every second)");
      break;
    case PgAudio:
      {
        BOOLEAN  Pl;
        UINT32   Lv;

        Pl = FALSE;
        Lv = 0;
        if (Aud () != NULL) {
          (VOID)mAud->GetStatus (mAud, &Pl, &Lv);
        }

        Item ("Play \"Fur Elise\" (klimt.wav on USB)");
        Item ("Play 1 kHz test tone (1 s)");
        Item ("Record 3 s from microphones, play back");
        Item ("Volume                [%u / 10]", Lv);
        Item ("Stop playback");
        Item ("< Back");
      }
      break;
    case PgSetup:
      Item ("Debug Mode (screen+USB log) [%a]", mSet.Debug ? "On" : "Off");
      Item ("Menu Timeout          [%u s]", mSet.MenuTimeout);
      Item ("Boot Wait before UFS  [%u s]", mSet.BootWait);
      Item ("Default Boot          [%a]", (mSet.DefaultBoot == 0) ? "USB first" : "Windows");
      Item ("Load Defaults");
      Item ("Save Settings Now");
      Item ("< Back");
      break;
  }
}

STATIC
VOID
DrawInfo (
  IN PAGE  Pg,
  IN UINTN  Row
  )
{
  UINT64  Midr;
  UINT64  Mpidr;
  UINT32  Top;

  switch (Pg) {
    case PgMain:
      TextF (1, Row++, P_FG, P_BG, "CPU      starts on cpu%u (%a), cores: %a", (UINT32)(BootMpidr () >> 8) & 0xFF,
             CoreName (BootMpidr ()), CoresText ());
      TextF (1, Row++, mCoreColor, P_BG, "Cores    %a", mCoreLine);
      TextF (1, Row++, P_FG, P_BG, "Clock    this core %u MHz, X925 request %u MHz", mBootMhz, mLastWritten * 26);
      TextF (1, Row++, P_FG, P_BG, "Memory   12 GB LPDDR5X");
      TextF (1, Row++, P_FG, P_BG, "Settings %a", mSetNote);
      TextF (1, Row++, P_FG, P_BG, "Uptime   %u s in Boot Menu (boot wait %u s)", SecondsSinceStart (), mSet.BootWait);
      break;
    case PgCpu:
      TextF (1, Row++, P_FG, P_BG, "Fixed: X925 stays at the maximum.");
      TextF (1, Row++, P_FG, P_BG, "Windows governor: KlimtCpuFreq scales 798..max.");
      TextF (1, Row++, P_FG, P_BG, "FDVFS %a  X925 request %u MHz, measured %u", FdvfsOk () ? "OK" : "MISSING", mLastWritten * 26,
             mMeasured);
      {
        CONST AP_BRIDGE_REPORT  *R;
        CONST AP_CORE_REPORT    *C;
        UINTN                   i;

        R = CoreReport ();
        Row++;
        TextF (1, Row++, mCoreColor, P_BG, "Cores: %a", mCoreLine);
        for (i = 0; (R != NULL) && (i < R->Cores) && (i < 8); i++) {
          C = &R->Core[i];
          if (C->Status == ApCoreBoot) {
            TextF (1, Row++, P_FG, P_BG, "cpu%u %a  runs this menu", (UINT32)(C->Mpidr >> 8) & 0xFF, CoreName (C->Mpidr));
          } else {
            TextF (1, Row++, (C->Status <= ApCoreLeftOut) ? P_FG : P_WARN, P_BG, "cpu%u %a  %4u MHz %u/%u us p%u %a",
                   (UINT32)(C->Mpidr >> 8) & 0xFF, CoreName (C->Mpidr), C->Mhz, C->StartUs,
                   (C->OffUs == MAX_UINT32) ? 0 : C->OffUs, C->PmuCounters, CoreStatus (C->Status));
            if (C->Stage != 0) {
              TextF (1, Row++, P_WARN, P_BG, "   %c start %u here %u off x%u ret %d aff %d", C->Stage, C->Starts, C->Arrived,
                     C->OffTries, C->OffError, C->Affinity);
            }
          }
        }

        TextF (1, Row++, P_FG, P_BG, "(MHz: not the clock. us: on/off. boot core p%u)", BootPmuCounters ());
        if ((R != NULL) && (R->Mode == ApModeBridge) && (R->ForOs != R->Cores) && (R->Text != NULL)) {
          TextF (1, Row++, P_WARN, P_BG, "Why: %a", R->Text);
        }

        if ((R != NULL) && (R->Why != NULL)) {
          TextF (1, Row++, P_WARN, P_BG, "Why: %a", R->Why);
        }

        if ((R != NULL) && (R->SpottedNs != 0)) {
          TextF (1, Row++, P_FG, P_BG, "seen %u set %u ns, margin %u us, off %u us", R->SpottedNs, R->PatchNs, R->FirstNs / 1000,
                 R->FreeUs);
          TextF (1, Row++, P_FG, P_BG, "fallback %a, test took %u ms", R->Fallback ? "on" : "off", R->TestMs);
        }

        if ((R != NULL) && R->Last.Valid && !R->Last.LeftUefi) {
          TextF (1, Row++, P_FG, P_BG, "Last time: cores tested, no system took over");
        } else if ((R != NULL) && R->Last.Valid) {
          TextF (1, Row++, (R->Last.Passed == R->Last.Expected) ? P_OK : P_WARN, P_BG,
                 "Last system start: %u of %u cores came through", R->Last.Passed, R->Last.Expected);
          TextF (1, Row++, P_FG, P_BG, "  asked %x came %x, state %u way %u ebs %u", R->Last.Asked, R->Last.Came, R->Last.State,
                 R->Last.How, R->Last.LeftUefi);
          TextF (1, Row++, P_FG, P_BG, "  seen %u ms, set %u ns, first +%u us", R->Last.SeenMs, R->Last.PatchNs,
                 R->Last.FirstNs / 1000);
          TextF (1, Row++, P_FG, P_BG, "  %lx %08x %08x %08x", R->Last.Entry, R->Last.Insn[0], R->Last.Insn[1], R->Last.Insn[2]);
        }
      }
      break;
    case PgOc:
      TextF (1, Row++, P_WARN, P_BG, "Above the 3730 MHz table top. Only the frequency");
      TextF (1, Row++, P_WARN, P_BG, "request is raised; voltage stays with MCUPM.");
      TextF (1, Row++, P_WARN, P_BG, "May crash. Never saved: lost at power off.");
      TextF (1, Row++, P_FG, P_BG, "If measured stays ~3740, firmware clamps it.");
      TextF (1, Row++, P_FG, P_BG, "Request %u (%u MHz) -> measured %u MHz", mLastWritten, mLastWritten * 26, mMeasured);
      TextF (1, Row++, P_FG, P_BG, "KlimtCpuFreq, if installed in Windows, undoes it.");

      if ((mSet.Cores != 0) && !BootIsX925 ()) {
        TextF (1, Row++, P_WARN, P_BG, "CPU Cores is not \"All 8\": Windows gets no X925.");
      }

      break;
    case PgDiag:
     #ifdef KLIMT_HOST_SIM
      Midr  = 0x410FD851;
      Mpidr = 0x81000700;
     #else
      __asm__ volatile ("mrs %0, midr_el1" : "=r" (Midr));
      __asm__ volatile ("mrs %0, mpidr_el1" : "=r" (Mpidr));
     #endif
      (VOID)KeysNow ();
      Top = mTopRaw;
      TextF (1, Row++, P_FG, P_BG, "MIDR %08x  MPIDR %08x", (UINT32)Midr, (UINT32)Mpidr);
      TextF (1, Row++, P_FG, P_BG, "CNTFRQ %u Hz  uptime %u s", (UINT32)mCntFrq, SecondsSinceStart ());
      TextF (1, Row++, P_FG, P_BG, "GPIO DIN1 %08x  Vol+ %a", mGpioRaw, ((mGpioRaw & GPIO_BIT_60) == 0) ? "DOWN" : "up");
      TextF (1, Row++, P_FG, P_BG, "MT6363 0x1E %02x %a  Vol- %a  Pwr %a", Top, mSpmiOk ? "ok" : "SPMI ERR",
             ((Top & TOP_VOLDN) == 0) ? "DOWN" : "up", ((Top & TOP_PWRKEY) == 0) ? "DOWN" : "up");
      TextF (1, Row++, P_FG, P_BG, "FDVFS magic %08x  req %u", MmioRead32 (FDVFS_MAGIC_REG), MmioRead32 (FDVFS_CPU7_REQ));
      TextF (1, Row++, P_FG, P_BG, "D2 EN %08x HW %08x LUT0 %u n=%u", MmioRead32 (D2_BASE + 0x84),
             MmioRead32 (D2_BASE + 0x8C), mLut[0], (UINT32)mLutN);
      TextF (1, Row++, P_FG, P_BG, "Clock of this core (cpu%u)  %u MHz", (UINT32)(Mpidr >> 8) & 0xFF, MeasureMhz ());
      TextF (1, Row++, P_FG, P_BG, "File systems: USB %u  USB boot %a", (UINT32)mUsbFs, mUsbBoot ? "yes" : "no");
      TextF (1, Row++, P_FG, P_BG, "Diag protocol rev %08x", (mDiag != NULL) ? mDiag->Revision : 0);
      break;
    case PgAudio:
      {
        BOOLEAN  Pl;
        UINT32   Lv;

        Pl = FALSE;
        Lv = 0;
        if (Aud () == NULL) {
          TextF (1, Row++, P_WARN, P_BG, "KlimtAudProbeDxe v0.13 not in this image");
        } else {
          (VOID)mAud->GetStatus (mAud, &Pl, &Lv);
          TextF (1, Row++, mAud->IsReady (mAud) ? P_OK : P_WARN, P_BG, "Audio engine: %a",
                 mAud->IsReady (mAud) ? "ready" : "not ready yet (about 6 s after boot)");
          TextF (1, Row++, P_FG, P_BG, "Speaker: %a   volume %u/10", Pl ? "PLAYING" : "idle", Lv);
        }

        TextF (1, Row++, P_FG, P_BG, "klimt.wav: 16-bit PCM WAV in the root of any");
        TextF (1, Row++, P_FG, P_BG, "FAT drive (USB stick); none -> 1 kHz tone.");
        TextF (1, Row++, P_FG, P_BG, "Record uses the top + bottom microphones.");
      }
      break;
    case PgSetup:
      TextF (1, Row++, P_FG, P_BG, "Debug Mode On = diagnostic lines on screen and");
      TextF (1, Row++, P_FG, P_BG, "\\<tag>_log.txt on a USB stick (old behaviour).");
      TextF (1, Row++, P_FG, P_BG, "Menu Timeout 0 = boot at once (hold Vol- while");
      TextF (1, Row++, P_FG, P_BG, "the black start screen shows to get the menu).");
      TextF (1, Row++, P_FG, P_BG, "File: UFS ESP \\klimt\\setup.ini");
      break;
  }
}

STATIC
VOID
DrawPage (
  IN PAGE    Pg,
  IN UINTN   Sel,
  IN INTN    Countdown
  )
{
  STATIC CONST CHAR8  *Names[] = {
    "Main", "CPU Configuration", "Overclock (experimental)", "Hardware Diagnostics", "Setup Options",
    "Speaker / Microphone Test"
  };
  UINTN  i;
  CHAR8  L[COLS + 2];

  BuildItems (Pg);
  ClearPage (Names[Pg]);
  for (i = 0; i < mN; i++) {
    AsciiSPrint (L, sizeof (L), "  %-49a", mLbl[i]);
    Text (0, 4 + i, (i == Sel) ? P_SEL_FG : P_HI, (i == Sel) ? P_SEL_BG : P_BG, L);
  }

  Bar (5 + mN, P_FG, P_BG, "----------------------------------------------------");
  DrawInfo (Pg, 6 + mN);
  if (mStatus[0] != '\0') {
    Bar (ROWS - 6, mStatusColor, P_BG, mStatus);
  }

  if (Countdown >= 0) {
    TextF (0, ROWS - 5, P_HELP, P_BG, " Booting %a in %d s - press any key to stop",
           (mUsbBoot && (mSet.DefaultBoot == 0)) ? "USB stick" : "Windows", (INT32)Countdown);
  }

  Present ();
}

/** One value-edit step for items with values. Returns TRUE when settings changed. **/
STATIC
ACTION
Activate (
  IN OUT PAGE  *Pg,
  IN OUT UINTN *Sel
  )
{
  CHAR8   It[32][24];
  UINTN   i;
  UINTN   Cur;
  INTN    r;
  UINT32  M;

  switch (*Pg) {
    case PgMain:
      switch (*Sel) {
        case 0: return ActBootWin;
        case 1: return mUsbBoot ? ActBootUsb : ActNone;
        case 2: return ActShell;
        case 3: *Pg = PgCpu;   *Sel = 0; break;
        case 4: *Pg = PgOc;    *Sel = 0; break;
        case 5: *Pg = PgAudio; *Sel = 0; break;
        case 6: *Pg = PgDiag;  *Sel = 0; break;
        case 7: *Pg = PgSetup; *Sel = 0; break;
        case 8: return ActSaveExit;
        case 9: return ActReboot;
        case 10: return ActPowerOff;
      }
      break;

    case PgCpu:
      if (*Sel == 0) {
        AsciiStrCpyS (It[0], 24, "All 8");
        AsciiStrCpyS (It[1], 24, "1 core");
        AsciiStrCpyS (It[2], 24, "First 4");
        r = Pick ("CPU Cores", It, 3, (mSet.Cores == 4) ? 2 : mSet.Cores);
        if (r >= 0) {
          M = (r == 2) ? 4 : (UINT32)r;
          if (M != mSet.Cores) {
            mSet.Cores = M;
            mDirtySet  = TRUE;
          }
        }
      } else if (*Sel == 1) {
        AsciiStrCpyS (It[0], 24, "Fixed");
        AsciiStrCpyS (It[1], 24, "Windows governor");
        r = Pick ("CPU Frequency Mode", It, 2, mSet.CpuMode);
        if ((r >= 0) && ((UINT32)r != mSet.CpuMode)) {
          mSet.CpuMode = (UINT32)r;
          mDirtySet    = TRUE;
        }
      } else if (*Sel == 2) {
        Cur = 0;
        for (i = 0; i < mLutN && i < 32; i++) {
          AsciiSPrint (It[i], 24, "%u MHz", mLut[i]);
          if (mLut[i] == mSet.CpuMaxMhz) {
            Cur = i;
          }
        }

        r = Pick ("X925 Maximum", It, (mLutN < 32) ? mLutN : 32, Cur);
        if ((r >= 0) && (mLut[r] != mSet.CpuMaxMhz)) {
          mSet.CpuMaxMhz = mLut[r];
          mDirtySet      = TRUE;
        }
      } else if ((*Sel == 3) || (*Sel == 4)) {
        UINTN  Cl;

        Cl  = (*Sel == 3) ? 1 : 0;
        Cur = 0;
        for (i = 0; (i < mClLutN[Cl]) && (i < 32); i++) {
          AsciiSPrint (It[i], 24, "%u MHz", mClLut[Cl][i]);
          if (mClLut[Cl][i] == mSet.ClusterMhz[Cl]) {
            Cur = i;
          }
        }

        r = Pick ((Cl == 1) ? "X4 Clock" : "A720 Clock", It, i, Cur);
        if ((r >= 0) && (mClLut[Cl][r] != mSet.ClusterMhz[Cl])) {
          mSet.ClusterMhz[Cl] = mClLut[Cl][r];
          mDirtySet           = TRUE;
        }
      } else if (*Sel == 5) {
        mOcValue = 0;                                // this item is the table clock: it ends an overclock
        ApplyAndMeasure (MhzToFdvfs (mSet.CpuMaxMhz));
      } else if (*Sel == 6) {
        M          = mSet.Cores;
        mSet.Cores = 0;
        PrepareCores ();
        mSet.Cores = M;
        SetStatus (mCoreColor, " %a", mCoreLine);
      } else {
        *Pg = PgMain; *Sel = 3;
      }

      break;

    case PgOc:
      if (*Sel == 0) {
        AsciiStrCpyS (It[0], 24, "Off");
        for (i = 1; i <= 12; i++) {
          AsciiSPrint (It[i], 24, "%u MHz (%u)", (144 + (UINT32)i) * 26, 144 + (UINT32)i);
        }

        r = Pick ("Overclock request", It, 13, (mOcValue > 144) ? (mOcValue - 144) : 0);
        DrawPage (*Pg, *Sel, -1);                    // take the list away before the question
        if (r == 0) {
          mOcValue = 0;
          ApplyAndMeasure (SessionFdvfs ());
        } else if ((r > 0) && PickYesNo ("Run above table top?", FALSE)) {
          mOcValue = 144 + (UINT32)r;
          ApplyAndMeasure (SessionFdvfs ());
        }
      } else if (*Sel == 1) {
        ApplyAndMeasure (SessionFdvfs ());
      } else {
        *Pg = PgMain; *Sel = 4;
      }

      break;

    case PgDiag:
      *Pg = PgMain; *Sel = 6;

      break;

    case PgSetup:
      switch (*Sel) {
        case 0:
          M = PickYesNo ("Debug Mode", mSet.Debug != 0) ? 1 : 0;
          if (M != mSet.Debug) {
            mSet.Debug = M;
            mDirtySet  = TRUE;
          }

          break;
        case 1:
          for (i = 0; i <= 10; i++) {
            AsciiSPrint (It[i], 24, "%u s", (UINT32)((i <= 5) ? i : (i - 5) * 5 + 5));
          }

          r = Pick ("Menu Timeout", It, 11, 5);
          if (r >= 0) {
            M = (UINT32)((r <= 5) ? r : (r - 5) * 5 + 5);
            if (M != mSet.MenuTimeout) {
              mSet.MenuTimeout = M;
              mDirtySet        = TRUE;
            }
          }

          break;
        case 2:
          for (i = 0; i < 12; i++) {
            AsciiSPrint (It[i], 24, "%u s", (UINT32)(5 + i * 5));
          }

          r = Pick ("Boot Wait before UFS", It, 12, (mSet.BootWait >= 5) ? (mSet.BootWait - 5) / 5 : 3);
          if (r >= 0) {
            M = 5 + (UINT32)r * 5;
            if (M != mSet.BootWait) {
              mSet.BootWait = M;
              mDirtySet     = TRUE;
            }
          }

          break;
        case 3:
          AsciiStrCpyS (It[0], 24, "USB first");
          AsciiStrCpyS (It[1], 24, "Windows");
          r = Pick ("Default Boot", It, 2, mSet.DefaultBoot);
          if ((r >= 0) && ((UINT32)r != mSet.DefaultBoot)) {
            mSet.DefaultBoot = (UINT32)r;
            mDirtySet        = TRUE;
          }

          break;
        case 4:
          if (PickYesNo ("Load Defaults?", FALSE)) {
            SetDefaults ();
            mDirtySet = TRUE;
          }

          break;
        case 5:
          {
            EFI_STATUS  St;

            St = SaveSettings ();
            if (!EFI_ERROR (St)) {
              mDirtySet = FALSE;
            }

            SetStatus (EFI_ERROR (St) ? P_WARN : P_OK, " save setup.ini: %r", St);
          }
          break;
        default:
          *Pg = PgMain; *Sel = 7;
          break;
      }

      break;

    case PgAudio:
      {
        EFI_STATUS  St;
        BOOLEAN     Wav;
        UINTN       Fr;
        BOOLEAN     Pl;
        UINT32      Lv;

        if ((*Sel != 5) && (Aud () == NULL)) {
          SetStatus (P_WARN, " audio driver (v0.13) not found");
          break;
        }

        switch (*Sel) {
          case 0:
            St = mAud->PlayFile (mAud, &Wav);
            SetStatus (EFI_ERROR (St) ? P_WARN : P_OK, " %a: %r", Wav ? "klimt.wav" : "no klimt.wav, 1 kHz", St);
            break;
          case 1:
            St = mAud->PlayTone (mAud, 1000, 1000);
            SetStatus (EFI_ERROR (St) ? P_WARN : P_OK, " 1 kHz tone: %r", St);
            break;
          case 2:
            if (!mAud->IsReady (mAud)) {
              SetStatus (P_WARN, " audio engine not ready yet");
              break;
            }

            (VOID)mAud->Stop (mAud);
            SetStatus (P_HELP, " RECORDING 3 s - speak now ...");
            DrawPage (*Pg, *Sel, -1);
            St = mAud->RecordPlayback (mAud, &Fr);
            SetStatus (EFI_ERROR (St) ? P_WARN : P_OK, " recorded %u frames, play back: %r", (UINT32)Fr, St);
            break;
          case 3:
            Pl = FALSE;
            Lv = 6;
            (VOID)mAud->GetStatus (mAud, &Pl, &Lv);
            for (i = 0; i <= 10; i++) {
              AsciiSPrint (It[i], 24, "%u / 10%a", (UINT32)i, (i == 0) ? " (mute)" : "");
            }

            r = Pick ("Volume", It, 11, (Lv <= 10) ? Lv : 6);
            if (r >= 0) {
              (VOID)mAud->SetVolume (mAud, (UINT32)r);
            }

            break;
          case 4:
            (VOID)mAud->Stop (mAud);
            SetStatus (P_OK, " stopped");
            break;
          default:
            *Pg = PgMain; *Sel = 5;
            break;
        }
      }
      break;
  }

  return ActNone;
}

STATIC
ACTION
RunMenu (
  IN UINT32  Timeout
  )
{
  PAGE    Pg;
  UINTN   Sel;
  UINT32  K;
  INTN    Countdown;
  UINT64  NextTick;
  UINT64  NextUsb;
  UINT64  NextDiag;
  UINTN   Fs;
  ACTION  A;

  Pg        = PgMain;
  Sel       = 0;
  Countdown = (INTN)Timeout;
  NextTick  = Cnt () + mCntFrq;
  NextUsb   = 0;
  NextDiag  = 0;
  mStatus[0] = '\0';
  (VOID)KeyEvent ();                               // latch keys held at start (no false press)
  DrawPage (Pg, Sel, Countdown);
  for ( ; ; ) {
    if (Cnt () >= NextUsb) {
      mUsbBoot = (BOOLEAN)(FindUsbBootFile (&Fs, &mUsbFs) != NULL);
      NextUsb  = Cnt () + mCntFrq;
    }

    if ((Countdown >= 0) && (Cnt () >= NextTick)) {
      NextTick = Cnt () + mCntFrq;
      if (Countdown <= 1) {                         // shown 5,4,3,2,1 -> boot after exactly Timeout s
        return ((mUsbBoot && (mSet.DefaultBoot == 0)) ? ActBootUsb : ActBootWin);
      }

      Countdown--;
      DrawPage (Pg, Sel, Countdown);
    }

    gBS->Stall (20000);
    K = KeyEvent ();
    if (K == 0) {
      if (((Pg == PgDiag) || (Pg == PgAudio)) && (Countdown < 0) && (Cnt () >= NextDiag)) {   // live values once a second
        NextDiag = Cnt () + mCntFrq;
        DrawPage (Pg, Sel, -1);
      }

      continue;
    }

    if (Countdown >= 0) {
      Countdown = -1;                               // any key stops the countdown
    }

    BuildItems (Pg);
    if (K == K_UP) {
      Sel = (Sel == 0) ? mN - 1 : Sel - 1;
    } else if (K == K_DOWN) {
      Sel = (Sel + 1) % mN;
    } else {
      mStatus[0] = '\0';
      A          = Activate (&Pg, &Sel);
      if (A != ActNone) {
        return A;
      }
    }

    DrawPage (Pg, Sel, -1);
  }
}

// =================================================================== boot (v0.5 logic)
STATIC
VOID
LogEnv (
  IN UINT32       Color,
  IN CONST CHAR8  *Tag
  )
{
  UINTN       Size;
  UINTN       Key;
  UINTN       DescSize;
  UINT32      DescVer;
  UINTN       NBlk;
  EFI_HANDLE  *H;

  Size     = 0;
  DescSize = 0;
  (VOID)gBS->GetMemoryMap (&Size, NULL, &Key, &DescSize, &DescVer);
  NBlk = 0;
  H    = NULL;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &NBlk, &H))) {
    FreePool (H);
  }

  Log (Color, "BOOT %a memdesc=%u blkio=%u", Tag, (UINT32)((DescSize != 0) ? (Size / DescSize) : 0), (UINT32)NBlk);
}

STATIC
VOID
EFIAPI
OnNothing (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
}

/** The drivers stop (and later resume) their background work, see KlimtQuiet.h. **/
STATIC
VOID
SwitchBackgroundWork (
  VOID
  )
{
  STATIC EFI_GUID  Guid = KLIMT_QUIET_EVENT_GUID;
  EFI_EVENT        Event;

  if (!EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnNothing, NULL, &Guid, &Event))) {
    gBS->SignalEvent (Event);
    gBS->CloseEvent (Event);
  }
}

STATIC
EFI_STATUS
StartFile (
  IN EFI_HANDLE    Dev,
  IN CONST CHAR16  *Name
  )
{
  EFI_STATUS                Status;
  EFI_DEVICE_PATH_PROTOCOL  *Path;
  EFI_HANDLE                Img;
  LOADER_GUARD_STATS        Stats;

  Path = FileDevicePath (Dev, Name);
  if (Path == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Img    = NULL;
  Status = gBS->LoadImage (TRUE, mImage, Path, NULL, 0, &Img);
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  SwitchBackgroundWork ();
  LoaderGuardOn (mGop, (BOOLEAN)(mSet.Debug != 0));
  Status = gBS->StartImage (Img, NULL, NULL);
  LoaderGuardOff (&Stats);
  SwitchBackgroundWork ();
  Log (C_WHITE, "BOOT loader: %u calls, %u kept, %u handed over, %u pages errors", Stats.Calls, Stats.Held, Stats.Taken,
       Stats.Errors);
  return Status;
}

STATIC
EFI_STATUS
BootUfsWindows (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Dev;
  UINTN       Try;
  UINTN       FsCount;
  UINTN       Hits;

  Status = EFI_NOT_FOUND;
  for (Try = 1; Try <= MAX_TRIES; Try++) {
    Dev = FindUfsWindows (&FsCount, &Hits);
    if (Dev == NULL) {
      Log (C_YELLOW, "BOOT try %u at %us: no UFS fs with bootmgfw.efi (fs=%u)", (UINT32)Try, SecondsSinceStart (),
           (UINT32)FsCount);
    } else {
      LogEnv (C_WHITE, "pre");
      Log (C_CYAN, "BOOT try %u at %us: UFS bootmgfw.efi (fs=%u hits=%u) -> starting", (UINT32)Try, SecondsSinceStart (),
           (UINT32)FsCount, (UINT32)Hits);
      Status = StartFile (Dev, WIN_FILE);
      Log (C_RED, "BOOT try %u at %us: bootmgr returned %r", (UINT32)Try, SecondsSinceStart (), Status);
      LogEnv (C_YELLOW, "post");
    }

    if (Try == MAX_TRIES) {
      break;
    }

    gBS->Stall (RETRY_S * 1000000);
  }

  Log (C_RED, "BOOT all %u UFS tries failed -> back to BDS", (UINT32)MAX_TRIES);
  return Status;
}

STATIC
VOID
ShowBootScreen (
  IN CONST CHAR8  *What
  )
{
  if (mSet.Debug) {
    return;                                         // debug display takes the screen
  }

  Fill (0, 0, mW, mH, 0);
  Text (1, 18, P_FG, 0, What);
  Present ();
}

/** One line about the cores under the start message, also without debug mode. **/
STATIC
VOID
ShowCoreLine (
  VOID
  )
{
  if (mSet.Debug) {
    return;
  }

  Text (1, 20, mCoreColor, 0, mCoreLine);
  Present ();
}

STATIC
VOID
PublishForWindows (
  VOID
  )
{
  KLIMT_SETUP_VAR  V;
  EFI_STATUS       St;

  V.Version     = 1;
  V.CpuMode     = mSet.CpuMode;
  V.CpuMaxMhz   = mSet.CpuMaxMhz;
  V.FdvfsValue  = mLastWritten;
  V.MeasuredMhz = mMeasured;
  V.Debug       = mSet.Debug;
  St = gRT->SetVariable (L"KlimtSetup", (EFI_GUID *)&mKlimtSetupVarGuid,
         EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS, sizeof (V), &V);
  Log (EFI_ERROR (St) ? C_YELLOW : C_WHITE, "MENU var KlimtSetup %r (mode %u max %u fdvfs %u meas %u)", St, V.CpuMode,
       V.CpuMaxMhz, V.FdvfsValue, V.MeasuredMhz);
}

STATIC
EFI_STATUS
DoBoot (
  IN ACTION  A
  )
{
  EFI_STATUS  BootStatus;
  EFI_HANDLE  Dev;
  UINTN       Fs;
  UINTN       UsbFs;

  if (A == ActSaveExit) {
    if (mDirtySet) {
      Log (C_WHITE, "MENU save setup.ini %r", SaveSettings ());
    }

    A = ActBootWin;
  }

  DiagMode (mSet.Debug ? KLIMT_DIAG_MODE_DEBUG : KLIMT_DIAG_MODE_QUIET);
  if ((A != ActReboot) && (A != ActPowerOff)) {
    CpuRequest (SessionFdvfs ());
  }

  Log (C_CYAN, "MENU cpu mode %u max %u oc %u -> fdvfs %u measured %u MHz", mSet.CpuMode, mSet.CpuMaxMhz, mOcValue,
       mLastWritten, mMeasured);
  PublishForWindows ();

  switch (A) {
    case ActReboot:
      gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
      return EFI_ABORTED;
    case ActPowerOff:
      gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
      return EFI_ABORTED;
    case ActShell:
      {
        EFI_LOADED_IMAGE_PROTOCOL          *Li;
        MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  Node;
        EFI_DEVICE_PATH_PROTOCOL           *Dp;
        EFI_HANDLE                         Img;
        EFI_STATUS                         St;

        PrepareCores ();                             // a boot loader can be started from the shell
        St = gBS->HandleProtocol (mImage, &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
        if (!EFI_ERROR (St)) {
          ZeroMem (&Node, sizeof (Node));
          Node.Header.Type    = MEDIA_DEVICE_PATH;
          Node.Header.SubType = MEDIA_PIWG_FW_FILE_DP;
          SetDevicePathNodeLength (&Node.Header, sizeof (Node));
          CopyGuid (&Node.FvFileName, &mShellFileGuid);
          Dp = AppendDevicePathNode (DevicePathFromHandle (Li->DeviceHandle), (EFI_DEVICE_PATH_PROTOCOL *)&Node);
          St = (Dp == NULL) ? EFI_OUT_OF_RESOURCES : gBS->LoadImage (TRUE, mImage, Dp, NULL, 0, &Img);
          if (Dp != NULL) {
            FreePool (Dp);
          }

          if (!EFI_ERROR (St)) {
            St = gBS->StartImage (Img, NULL, NULL);
          }
        }

        Log (C_YELLOW, "MENU shell returned %r", St);
        return St;
      }
    case ActBootUsb:
      Dev = FindUsbBootFile (&Fs, &UsbFs);
      if (Dev != NULL) {
        ShowBootScreen ("Starting USB boot (BOOTAA64.EFI)...");
        PrepareCores ();
        ShowCoreLine ();
        Log (C_GREEN, "BOOT USB stick at %us -> starting", SecondsSinceStart ());
        return StartFile (Dev, BOOT_FILE);
      }

      // fall through to Windows
    default:
      break;
  }

  // ActBootWin: v0.5 rule - still watch for a USB stick until boot wait (unless Default Boot = Windows or chosen explicitly)
  ShowBootScreen ("Starting Windows...");
  while (SecondsSinceStart () < mSet.BootWait) {
    gBS->Stall (POLL_US);
  }

  PrepareCores ();
  ShowCoreLine ();
  Log (C_CYAN, "BOOT Windows from UFS at %us (boot wait %us)", SecondsSinceStart (), mSet.BootWait);
  LowerPicture (TRUE);
  BootStatus = BootUfsWindows ();
  LowerPicture (FALSE);
  return BootStatus;
}

// =================================================================== entry
EFI_STATUS
EFIAPI
KlimtBootAppMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINT64      F;
  ACTION      A;
  UINT32      Hold;

  mImage    = ImageHandle;
  mStartCnt = Cnt ();
 #ifdef KLIMT_HOST_SIM
  F = 13000000;
 #else
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (F));
 #endif
  mCntFrq = (F != 0) ? F : 13000000;
  Log (C_CYAN, "BOOT app v" APP_VERSION ": Boot Menu");

  ReadLut ();
  LoadSettings ();
  mBootMhz     = MeasureMhz ();
  mMeasured    = BootIsX925 () ? mBootMhz : 0;
  mLastWritten = MmioRead32 (FDVFS_CPU7_REQ);
  Log (C_WHITE, "MENU %a; debug %u timeout %u wait %u cpu %u/%u; lut %u..%u; %u MHz", mSetNote, mSet.Debug,
       mSet.MenuTimeout, mSet.BootWait, mSet.CpuMode, mSet.CpuMaxMhz, mLut[0], mLut[mLutN - 1], mBootMhz);

  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&mGop);
  if (!EFI_ERROR (Status) && (mGop->Mode != NULL) && (mGop->Mode->Info != NULL)) {
    mW  = mGop->Mode->Info->HorizontalResolution;
    mH  = mGop->Mode->Info->VerticalResolution;
    mFb = AllocatePool (mW * mH * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  }

  // menu timeout 0: show the menu only if Vol- is held now
  Hold = KeysNow ();
  if ((mFb == NULL) || ((mSet.MenuTimeout == 0) && ((Hold & K_DOWN) == 0))) {
    Log (C_WHITE, "MENU skipped (%a)", (mFb == NULL) ? "no GOP" : "timeout 0");
    A = ActBootWin;
    {
      UINTN  Fs;

      if ((mSet.DefaultBoot == 0) && (FindUsbBootFile (&Fs, &mUsbFs) != NULL)) {
        A = ActBootUsb;
      }
    }
  } else {
    DiagMode (KLIMT_DIAG_MODE_MENU);
    A = RunMenu ((mSet.MenuTimeout == 0) ? 30 : mSet.MenuTimeout);   // timeout 0 + Vol- held: 30 s countdown
    Log (C_WHITE, "MENU action %u at %us", (UINT32)A, SecondsSinceStart ());
  }

  Status = DoBoot (A);
  // came back (shell exit, boot failure): go back to the menu once more
  DiagMode (KLIMT_DIAG_MODE_MENU);
  if (mFb != NULL) {
    A = RunMenu (30);
    Status = DoBoot (A);
  }

  return Status;
}
