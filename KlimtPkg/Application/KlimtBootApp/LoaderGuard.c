/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */
/** @file
  LoaderGuard.c - watches the boot services that a boot loader uses.

  1. The boot manager of Windows gives pages back with FreePages and asks for the same address again a moment later. If a
     timer callback of the firmware allocates memory in between, the address is gone and the loader gives up. So the
     pages stay reserved until the next call of the loader, and are handed over with no gap if it asks for them.
  2. With the debug display on, the call that is running is written at the top of the screen. It stays there when the
     system stops.

  Nothing here allocates memory or prints while the loader runs: that would change the memory map under it.
**/
#include <Uefi.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include "LoaderGuard.h"

#define KLIMT_FONT_FIRST_CHAR  0x20             // KlimtGopFont.h, included by KlimtBootApp.c
#define KLIMT_FONT_LAST_CHAR   0x7E
#define KLIMT_FONT_HEIGHT      19
extern CONST UINT8  gKlimtFont8x19[];

#define MAX_IMAGES  256
#ifndef LINE_X
#define LINE_X      150                      // clear of the round corner
#endif
#define LINE_Y      176                      // below the marks of ApBridgeDxe
#ifndef LINE_CHARS
#define LINE_CHARS  56
#endif
#define ZOOM        2

typedef struct {
  UINTN    Base;
  UINTN    End;
} RANGE;

STATIC EFI_BOOT_SERVICES     mOrg;
STATIC BOOLEAN               mOn = FALSE;
STATIC RANGE                 mFw[MAX_IMAGES];
STATIC UINTN                 mFwN;
STATIC EFI_PHYSICAL_ADDRESS  mHoldAt;
STATIC UINTN                 mHoldN = 0;
STATIC LOADER_GUARD_STATS    mStats;
STATIC UINT32                *mPix = NULL;
STATIC UINTN                 mLine;
STATIC UINT64                mT0;
STATIC UINT64                mFreq;

// ------------------------------------------------------------------ screen
STATIC
VOID
Draw (
  IN UINTN        Row,
  IN UINT32       Color,
  IN CONST CHAR8  *Str
  )
{
  UINTN   Col;
  UINTN   x;
  UINTN   y;
  UINT8   Chr;
  UINT8   Bits;
  UINT32  *P;

  for (y = 0; y < KLIMT_FONT_HEIGHT * ZOOM; y++) {
    P = mPix + (LINE_Y + Row * KLIMT_FONT_HEIGHT * ZOOM + y) * mLine + LINE_X;
    for (Col = 0; (Col < LINE_CHARS) && (Str[Col] != '\0'); Col++) {
      Chr  = (UINT8)Str[Col];
      Bits = ((Chr < KLIMT_FONT_FIRST_CHAR) || (Chr > KLIMT_FONT_LAST_CHAR)) ? 0 :
             gKlimtFont8x19[(Chr - KLIMT_FONT_FIRST_CHAR) * KLIMT_FONT_HEIGHT + y / ZOOM];
      for (x = 0; x < 8 * ZOOM; x++) {
        *P++ = ((Bits & (0x80 >> (x / ZOOM))) != 0) ? Color : 0;
      }
    }
  }

  __asm__ volatile ("dsb sy" : : : "memory");
}

STATIC
UINT32
Ms (
  VOID
  )
{
  UINT64  T;

  __asm__ volatile ("isb; mrs %0, cntvct_el0" : "=r" (T) : : "memory");
  return (UINT32)((T - mT0) * 1000 / mFreq);
}

/** A call of the loader begins. **/
STATIC
VOID
Enter (
  IN CONST CHAR8  *Name
  )
{
  CHAR8  Buf[LINE_CHARS + 8];

  mStats.Calls++;
  if (mPix != NULL) {
    AsciiSPrint (Buf, sizeof (Buf), "LDR %5u %6u ms > %-20a", mStats.Calls, Ms (), Name);
    Draw (0, 0x00FFFF00, Buf);
  }
}

/** ... and is over: the system stops in the code of the loader, not in the firmware. **/
STATIC
VOID
Leave (
  IN CONST CHAR8  *Name
  )
{
  CHAR8  Buf[LINE_CHARS + 8];

  if (mPix != NULL) {
    AsciiSPrint (Buf, sizeof (Buf), "LDR %5u %6u ms   %-20a", mStats.Calls, Ms (), Name);
    Draw (0, 0x0000FF00, Buf);
  }
}

STATIC
BOOLEAN
FromFirmware (
  IN VOID  *Caller
  )
{
  UINTN  i;

  for (i = 0; i < mFwN; i++) {
    if (((UINTN)Caller >= mFw[i].Base) && ((UINTN)Caller < mFw[i].End)) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
Release (
  VOID
  )
{
  if (mHoldN != 0) {
    (VOID)mOrg.FreePages (mHoldAt, mHoldN);
    mHoldN = 0;
  }
}

#define FROM_FIRMWARE()  FromFirmware (__builtin_return_address (0))

// ------------------------------------------------------------------ services
STATIC
EFI_STATUS
EFIAPI
MyAllocatePages (
  IN     EFI_ALLOCATE_TYPE     Type,
  IN     EFI_MEMORY_TYPE       MemoryType,
  IN     UINTN                 Pages,
  IN OUT EFI_PHYSICAL_ADDRESS  *Memory
  )
{
  EFI_STATUS  Status;
  EFI_TPL     Tpl;
  BOOLEAN     Ours;
  CHAR8       Buf[LINE_CHARS + 8];

  if (FROM_FIRMWARE ()) {
    return mOrg.AllocatePages (Type, MemoryType, Pages, Memory);
  }

  Enter ("AllocatePages");
  Tpl  = mOrg.RaiseTPL (TPL_NOTIFY);
  Ours = (BOOLEAN)((mHoldN != 0) && (Type == AllocateAddress) && (Memory != NULL) && (*Memory >= mHoldAt) &&
                   (Pages <= mHoldN) && ((*Memory - mHoldAt) / EFI_PAGE_SIZE <= mHoldN - Pages));
  Release ();
  Status = mOrg.AllocatePages (Type, MemoryType, Pages, Memory);
  mOrg.RestoreTPL (Tpl);
  if (Ours && !EFI_ERROR (Status)) {
    mStats.Taken++;
  }

  Leave ("AllocatePages");
  if (EFI_ERROR (Status)) {
    mStats.Errors++;
    if (mPix != NULL) {
      AsciiSPrint (Buf, sizeof (Buf), "%u: pages %lu type %u at %lx: %r        ", mStats.Calls, (UINT64)Pages, (UINT32)Type,
                   (Memory != NULL) ? *Memory : 0, Status);
      Draw (1, 0x00FF4040, Buf);
    }
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
MyFreePages (
  IN EFI_PHYSICAL_ADDRESS  Memory,
  IN UINTN                 Pages
  )
{
  EFI_STATUS            Status;
  EFI_TPL               Tpl;
  EFI_PHYSICAL_ADDRESS  At;

  if (FROM_FIRMWARE ()) {
    return mOrg.FreePages (Memory, Pages);
  }

  Enter ("FreePages");
  Tpl = mOrg.RaiseTPL (TPL_NOTIFY);
  Release ();
  Status = mOrg.FreePages (Memory, Pages);
  if (!EFI_ERROR (Status)) {
    At = Memory;
    if (!EFI_ERROR (mOrg.AllocatePages (AllocateAddress, EfiLoaderData, Pages, &At))) {
      mHoldAt = At;
      mHoldN  = Pages;
      mStats.Held++;
    }
  }

  mOrg.RestoreTPL (Tpl);
  Leave ("FreePages");
  return Status;
}

//
// The other services: let go of the pages, show the name, call.
//
#define SERVICE(Name, Params, Args)          \
  STATIC EFI_STATUS EFIAPI My##Name Params   \
  {                                          \
    EFI_STATUS  Status;                      \
                                             \
    if (FROM_FIRMWARE ()) {                  \
      return mOrg.Name Args;                 \
    }                                        \
                                             \
    Enter (#Name);                           \
    Release ();                              \
    Status = mOrg.Name Args;                 \
    Leave (#Name);                           \
    return Status;                           \
  }

SERVICE (GetMemoryMap, (IN OUT UINTN *S, OUT EFI_MEMORY_DESCRIPTOR *M, OUT UINTN *K, OUT UINTN *D, OUT UINT32 *V), (S, M, K, D, V))
SERVICE (AllocatePool, (IN EFI_MEMORY_TYPE T, IN UINTN N, OUT VOID **B), (T, N, B))
SERVICE (FreePool, (IN VOID *B), (B))
SERVICE (HandleProtocol, (IN EFI_HANDLE H, IN EFI_GUID *G, OUT VOID **I), (H, G, I))
SERVICE (OpenProtocol, (IN EFI_HANDLE H, IN EFI_GUID *G, OUT VOID **I, IN EFI_HANDLE A, IN EFI_HANDLE C, IN UINT32 T), (H, G, I, A, C, T))
SERVICE (CloseProtocol, (IN EFI_HANDLE H, IN EFI_GUID *G, IN EFI_HANDLE A, IN EFI_HANDLE C), (H, G, A, C))
SERVICE (LocateHandle, (IN EFI_LOCATE_SEARCH_TYPE T, IN EFI_GUID *G, IN VOID *K, IN OUT UINTN *S, OUT EFI_HANDLE *B), (T, G, K, S, B))
SERVICE (LocateDevicePath, (IN EFI_GUID *G, IN OUT EFI_DEVICE_PATH_PROTOCOL **P, OUT EFI_HANDLE *H), (G, P, H))
SERVICE (ConnectController, (IN EFI_HANDLE H, IN EFI_HANDLE *D, IN EFI_DEVICE_PATH_PROTOCOL *P, IN BOOLEAN R), (H, D, P, R))
SERVICE (Stall, (IN UINTN U), (U))
SERVICE (WaitForEvent, (IN UINTN N, IN EFI_EVENT *E, OUT UINTN *I), (N, E, I))
SERVICE (SetWatchdogTimer, (IN UINTN T, IN UINT64 C, IN UINTN N, IN CHAR16 *D), (T, C, N, D))
SERVICE (ExitBootServices, (IN EFI_HANDLE H, IN UINTN K), (H, K))

// ------------------------------------------------------------------ on / off
STATIC
VOID
Seal (
  VOID
  )
{
  gBS->Hdr.CRC32 = 0;
  gBS->Hdr.CRC32 = CalculateCrc32 ((VOID *)gBS, gBS->Hdr.HeaderSize);
}

VOID
LoaderGuardOn (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN BOOLEAN                       Screen
  )
{
  EFI_HANDLE                 *Handles;
  EFI_LOADED_IMAGE_PROTOCOL  *Image;
  UINTN                      N;
  UINTN                      i;
  EFI_TPL                    Tpl;

  if (mOn || EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiLoadedImageProtocolGuid, NULL, &N, &Handles))) {
    return;
  }

  //
  // Everything in memory now is firmware, except the image that the Boot Menu has just loaded. What that
  // one loads later is not in this list either.
  //
  mFwN = 0;
  for (i = 0; i < N; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiLoadedImageProtocolGuid, (VOID **)&Image)) ||
        (Image->ParentHandle == gImageHandle))
    {
      continue;
    }

    if (mFwN == MAX_IMAGES) {
      FreePool (Handles);
      return;
    }

    mFw[mFwN].Base  = (UINTN)Image->ImageBase;
    mFw[mFwN++].End = (UINTN)Image->ImageBase + (UINTN)Image->ImageSize;
  }

  FreePool (Handles);
  ZeroMem (&mStats, sizeof (mStats));
  __asm__ volatile ("isb; mrs %0, cntvct_el0; mrs %1, cntfrq_el0" : "=r" (mT0), "=r" (mFreq) : : "memory");
  mPix = NULL;
  if (Screen && (mFreq != 0) && (Gop != NULL) && (Gop->Mode != NULL) && (Gop->Mode->Info != NULL) &&
      (Gop->Mode->FrameBufferBase != 0) && (Gop->Mode->Info->PixelFormat != PixelBltOnly) &&
      (Gop->Mode->Info->HorizontalResolution >= LINE_X + LINE_CHARS * 8 * ZOOM) &&
      (Gop->Mode->Info->VerticalResolution >= LINE_Y + 2 * KLIMT_FONT_HEIGHT * ZOOM))
  {
    mPix  = (UINT32 *)(UINTN)Gop->Mode->FrameBufferBase;
    mLine = Gop->Mode->Info->PixelsPerScanLine;
  }

  Tpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  CopyMem (&mOrg, gBS, sizeof (mOrg));
  gBS->AllocatePages     = MyAllocatePages;
  gBS->FreePages         = MyFreePages;
  gBS->GetMemoryMap      = MyGetMemoryMap;
  gBS->AllocatePool      = MyAllocatePool;
  gBS->FreePool          = MyFreePool;
  gBS->HandleProtocol    = MyHandleProtocol;
  gBS->OpenProtocol      = MyOpenProtocol;
  gBS->CloseProtocol     = MyCloseProtocol;
  gBS->LocateHandle      = MyLocateHandle;
  gBS->LocateDevicePath  = MyLocateDevicePath;
  gBS->ConnectController = MyConnectController;
  gBS->Stall             = MyStall;
  gBS->WaitForEvent      = MyWaitForEvent;
  gBS->SetWatchdogTimer  = MySetWatchdogTimer;
  gBS->ExitBootServices  = MyExitBootServices;
  Seal ();
  mOn = TRUE;
  gBS->RestoreTPL (Tpl);
}

VOID
LoaderGuardOff (
  OUT LOADER_GUARD_STATS  *Stats
  )
{
  EFI_TPL  Tpl;

  if (mOn) {
    Release ();
    Tpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);
    CopyMem (gBS, &mOrg, sizeof (mOrg));
    mOn = FALSE;
    gBS->RestoreTPL (Tpl);
  }

  CopyMem (Stats, &mStats, sizeof (mStats));
}
