/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */
/** @file
  KlimtQuiet.h - background work of the drivers stops while a boot loader runs.

  The Boot Menu signals the event group right before it starts a loader (and once more if the loader comes back). A timer
  callback that only reports, polls or tests asks KlimtQuietNow() first and returns. Loaders give memory back and ask
  for the same place again; whatever allocates in between makes them fail.
**/
#ifndef KLIMT_QUIET_H_
#define KLIMT_QUIET_H_

#include <Library/UefiBootServicesTableLib.h>

#define KLIMT_QUIET_EVENT_GUID \
  { 0x5e0c7b7a, 0x1d2f, 0x4c0e, { 0x9b, 0x64, 0x7f, 0x21, 0xc3, 0x58, 0xaa, 0x90 } }

#ifndef KLIMT_QUIET_SENDER
STATIC BOOLEAN  mKlimtQuiet = FALSE;

STATIC
VOID
EFIAPI
KlimtOnQuiet (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  mKlimtQuiet = (BOOLEAN)!mKlimtQuiet;
}

/** Call once, before the timers are started. **/
STATIC
VOID
KlimtQuietInit (
  VOID
  )
{
  STATIC EFI_GUID  Guid = KLIMT_QUIET_EVENT_GUID;
  EFI_EVENT        Event;

  (VOID)gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, KlimtOnQuiet, NULL, &Guid, &Event);
}

STATIC
BOOLEAN
KlimtQuietNow (
  VOID
  )
{
  return *(volatile BOOLEAN *)&mKlimtQuiet;
}
#endif

#endif
