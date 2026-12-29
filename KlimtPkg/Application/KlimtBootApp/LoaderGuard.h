/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */
#ifndef LOADER_GUARD_H_
#define LOADER_GUARD_H_

typedef struct {
  UINT32    Calls;       // boot services used by the loader
  UINT32    Held;        // pages kept for it after FreePages
  UINT32    Taken;       // ... and given back at the address it asked for
  UINT32    Errors;      // AllocatePages that failed
} LOADER_GUARD_STATS;

/** Between LoadImage and StartImage. Screen: also show the running call at the top of the screen. **/
VOID
LoaderGuardOn (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN BOOLEAN                       Screen
  );

/** After the loader came back. **/
VOID
LoaderGuardOff (
  OUT LOADER_GUARD_STATS  *Stats
  );

#endif
