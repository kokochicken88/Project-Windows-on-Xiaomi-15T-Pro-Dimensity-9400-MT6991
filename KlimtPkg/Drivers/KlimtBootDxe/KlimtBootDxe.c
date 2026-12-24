/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtBootDxe v0.1（2026-10-18）——把同一個 FV 裡的 KlimtBootApp 註冊成開機項目，排在 BootOrder 第一位。

  Depex＝變數服務（讀寫）就緒。裝置路徑＝本驅動所在 FV 的路徑＋FvFile(KlimtBootApp)。已有相同項目就先刪再加到第 0 位。
  BDS 依 BootOrder 啟動它（LOAD_OPTION_CATEGORY_BOOT），在 PlatformRecovery／UnableToBoot（會等按鍵）之前。
  ReadyToBoot 時把註冊結果印到診斷列。
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/KlimtDiag.h>

STATIC CONST EFI_GUID       mKlimtBootAppGuid = { 0x3A029327, 0xCFE8, 0x4961, { 0xB8, 0x37, 0x9A, 0x37, 0x1F, 0x37, 0xA9, 0xC1 } };
STATIC CONST EFI_GUID       mKlimtDiagGuid    = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL  *mDiag            = NULL;
STATIC EFI_EVENT            mRtbEvent         = NULL;
STATIC EFI_STATUS           mRegStatus        = EFI_NOT_STARTED;
STATIC UINTN                mRegNumber        = 0;
STATIC UINTN                mBootCount        = 0;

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

  if ((mDiag->Revision < KLIMT_DIAG_PROTOCOL_REVISION) || (mDiag->PrintLine == NULL)) {
    return;
  }

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  mDiag->PrintLine (Color, Buf);
}

STATIC
EFI_STATUS
RegisterBootApp (
  IN EFI_HANDLE  ImageHandle
  )
{
  EFI_STATUS                         Status;
  EFI_LOADED_IMAGE_PROTOCOL          *Li;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;
  EFI_DEVICE_PATH_PROTOCOL           *Dp;
  EFI_BOOT_MANAGER_LOAD_OPTION       Opt;
  EFI_BOOT_MANAGER_LOAD_OPTION       *Opts;
  INTN                               Idx;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ZeroMem (&FileNode, sizeof (FileNode));
  FileNode.Header.Type    = MEDIA_DEVICE_PATH;
  FileNode.Header.SubType = MEDIA_PIWG_FW_FILE_DP;
  SetDevicePathNodeLength (&FileNode.Header, sizeof (FileNode));
  CopyGuid (&FileNode.FvFileName, &mKlimtBootAppGuid);
  Dp = AppendDevicePathNode (DevicePathFromHandle (Li->DeviceHandle), (EFI_DEVICE_PATH_PROTOCOL *)&FileNode);
  if (Dp == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = EfiBootManagerInitializeLoadOption (&Opt, LoadOptionNumberUnassigned, LoadOptionTypeBoot,
             LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_BOOT, L"Klimt USB boot (\\EFI\\BOOT\\BOOTAA64.EFI)", Dp, NULL, 0);
  FreePool (Dp);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Opts = EfiBootManagerGetLoadOptions (&mBootCount, LoadOptionTypeBoot);
  Idx  = EfiBootManagerFindLoadOption (&Opt, Opts, mBootCount);
  if (Idx >= 0) {
    (VOID)EfiBootManagerDeleteLoadOptionVariable (Opts[Idx].OptionNumber, LoadOptionTypeBoot);
  }

  EfiBootManagerFreeLoadOptions (Opts, mBootCount);
  Status     = EfiBootManagerAddLoadOptionVariable (&Opt, 0);       // BootOrder 第 0 位
  mRegNumber = Opt.OptionNumber;
  EfiBootManagerFreeLoadOption (&Opt);
  return Status;
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  Log (EFI_ERROR (mRegStatus) ? 0x00FFFF00 : 0x0000FF00, "BOOT dxe v0.1: Boot%04x reg %r (had %u options)", (UINT32)mRegNumber, mRegStatus,
       (UINT32)mBootCount);
}

EFI_STATUS
EFIAPI
KlimtBootDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  mRegStatus = RegisterBootApp (ImageHandle);
  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtbEvent);
}
