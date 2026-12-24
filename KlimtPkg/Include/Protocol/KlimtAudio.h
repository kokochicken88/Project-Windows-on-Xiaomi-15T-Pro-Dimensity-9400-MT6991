/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtAudio.h — KlimtAudProbeDxe 對外的喇叭／麥克風介面（KLIMT_AUDIO_PROTOCOL）。

  rev 0x00010000（v0.9）：PlayTone／PlayPcm16／Stop／SetVolume／GetStatus（原本定義在 KlimtAudProbeDxe.c 內）。
  rev 0x00020000（v0.13，2026-12-08）：音量＋不再觸發播放／錄音（Boot Menu 用音量鍵操作），測試改由 Boot Menu 的
    「Speaker / Microphone Test」頁呼叫：PlayFile（任一 FAT 根目錄的 \klimt.wav——「給愛麗絲」那首；沒有就 1 kHz 1 秒）、
    RecordPlayback（頂／底數位麥克風錄 3 秒 → 去直流、自動增益 → 喇叭播出；錄音期間阻塞約 3 秒）、IsReady（開機後
    約 6 秒 I2C0 與兩顆功放就緒才為 TRUE）。呼叫端 TPL 須 ≤ TPL_CALLBACK。
  放在 KlimtPkg/Include/Protocol/KlimtAudio.h。
**/

#ifndef KLIMT_AUDIO_H_
#define KLIMT_AUDIO_H_

#define KLIMT_AUDIO_PROTOCOL_GUID \
  { 0x6b1e3c52, 0x0f7d, 0x4a29, { 0x9c, 0x45, 0x2e, 0x81, 0xd7, 0x63, 0xa0, 0x1f } }

#define KLIMT_AUDIO_PROTOCOL_REVISION  0x00020000

typedef struct _KLIMT_AUDIO_PROTOCOL KLIMT_AUDIO_PROTOCOL;

typedef EFI_STATUS (EFIAPI *KLIMT_AUDIO_TONE)(IN KLIMT_AUDIO_PROTOCOL *This, IN UINT32 Hz, IN UINT32 Ms);
typedef EFI_STATUS (EFIAPI *KLIMT_AUDIO_PCM16)(
  IN KLIMT_AUDIO_PROTOCOL  *This,
  IN CONST INT16           *Samples,
  IN UINTN                 Frames,
  IN UINT32                Rate,
  IN UINT32                Channels
  );
typedef EFI_STATUS (EFIAPI *KLIMT_AUDIO_STOP)(IN KLIMT_AUDIO_PROTOCOL *This);
typedef EFI_STATUS (EFIAPI *KLIMT_AUDIO_SETVOL)(IN KLIMT_AUDIO_PROTOCOL *This, IN UINT32 Level);
typedef EFI_STATUS (EFIAPI *KLIMT_AUDIO_STATUS)(IN KLIMT_AUDIO_PROTOCOL *This, OUT BOOLEAN *Playing, OUT UINT32 *Level);
typedef EFI_STATUS (EFIAPI *KLIMT_AUDIO_FILE)(IN KLIMT_AUDIO_PROTOCOL *This, OUT BOOLEAN *FromWav);
typedef EFI_STATUS (EFIAPI *KLIMT_AUDIO_RECORD)(IN KLIMT_AUDIO_PROTOCOL *This, OUT UINTN *Frames);
typedef BOOLEAN    (EFIAPI *KLIMT_AUDIO_READY)(IN KLIMT_AUDIO_PROTOCOL *This);

struct _KLIMT_AUDIO_PROTOCOL {
  UINT32                Revision;                // KLIMT_AUDIO_PROTOCOL_REVISION
  KLIMT_AUDIO_TONE      PlayTone;                // 正弦波 Hz（20～20000）× Ms（1～60000）
  KLIMT_AUDIO_PCM16     PlayPcm16;               // 16 bit 交錯 PCM；緩衝在播放期間須保持有效
  KLIMT_AUDIO_STOP      Stop;
  KLIMT_AUDIO_SETVOL    SetVolume;               // 0～10
  KLIMT_AUDIO_STATUS    GetStatus;
  KLIMT_AUDIO_FILE      PlayFile;                // rev 2：\klimt.wav（找不到就 1 kHz 1 秒）
  KLIMT_AUDIO_RECORD    RecordPlayback;          // rev 2：錄 3 秒再播出
  KLIMT_AUDIO_READY     IsReady;                 // rev 2
};

#endif
