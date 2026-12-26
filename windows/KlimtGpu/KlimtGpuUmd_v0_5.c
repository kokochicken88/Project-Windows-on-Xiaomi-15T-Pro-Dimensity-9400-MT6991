// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Ko_KO_CHICKEN
/*
  KlimtGpuUmd v0.5 - placeholder user-mode display driver for KlimtGpu (pIMP, klimt, Mali-G925).

  dxgkrnl (Windows 11 26100) only starts a render-capable WDDM adapter when its software key carries
  UserModeDriverName.  Until a real UMD exists (G6), this DLL fills that slot: every OpenAdapter entry
  point the Direct3D runtimes look up returns E_FAIL without touching its arguments, so no D3D9/10/11/12
  device can ever be created on this adapter and the runtimes fall back to the other adapters.
  No state, no allocations, no threads; DllMain does nothing.
  v0.2: carries a VERSIONINFO resource (KlimtGpuUmd_v0_5.rc) whose file version must equal the INF
  DriverVer -- without it dxgkrnl refused the adapter with STATUS_REVISION_MISMATCH.
  v0.3: unchanged code; version resource 0.5.0.0.
  v0.4: unchanged code; version resource 0.6.0.0.
  v0.5: unchanged code; version resource 0.7.0.0 to match KlimtGpu v0.7.
*/
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define KGU_FAIL ((HRESULT)0x80004005L)    /* E_FAIL */

BOOL WINAPI DllMain(HINSTANCE Inst, DWORD Reason, LPVOID Reserved)
{
    (void)Inst;
    (void)Reason;
    (void)Reserved;
    return TRUE;
}

/* D3D9 runtime (and DXGI's legacy probe): HRESULT APIENTRY OpenAdapter(D3DDDIARG_OPENADAPTER *) */
HRESULT APIENTRY OpenAdapter(void *pOpenData)
{
    (void)pOpenData;
    return KGU_FAIL;
}

/* D3D10 runtime: HRESULT APIENTRY OpenAdapter10(D3D10DDIARG_OPENADAPTER *) */
HRESULT APIENTRY OpenAdapter10(void *pOpenData)
{
    (void)pOpenData;
    return KGU_FAIL;
}

/* D3D10.1/11 runtimes: HRESULT APIENTRY OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *) */
HRESULT APIENTRY OpenAdapter10_2(void *pOpenData)
{
    (void)pOpenData;
    return KGU_FAIL;
}

/* D3D12 runtime: HRESULT APIENTRY OpenAdapter12(D3D12DDIARG_OPENADAPTER *) */
HRESULT APIENTRY OpenAdapter12(void *pOpenData)
{
    (void)pOpenData;
    return KGU_FAIL;
}
