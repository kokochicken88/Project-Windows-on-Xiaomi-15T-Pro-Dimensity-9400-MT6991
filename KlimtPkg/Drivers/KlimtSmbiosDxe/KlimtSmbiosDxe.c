/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtSmbiosDxe v0.2 - SMBIOS tables for klimt (Xiaomi 15T Pro, MediaTek Dimensity 9400+ / MT6991).

  Until now the image published an SMBIOS entry point with no structures (OvmfPkg SmbiosPlatformDxe only copies
  QEMU fw_cfg tables, which do not exist here), so Windows and tools such as CPU-Z only saw the bare core type
  (MIDR "Arm Cortex-X925"). This driver adds:
    Type 0  BIOS:       vendor "klimt WoA (pIMP)", version = build tag, UEFI supported
    Type 1  System:     Xiaomi / Xiaomi 15T Pro / klimt
    Type 2  Board:      Xiaomi / klimt / MT6991
    Type 3  Chassis:    Xiaomi, tablet
    Type 4  Processor:  manufacturer "MediaTek", version "MediaTek Dimensity 9400+", part "MT6991",
                        family ARMv9, 8 cores (1 enabled: Windows runs on the X925 only), 3730 MHz,
                        Processor ID = MIDR_EL1 (low dword) + SMCCC SOC_ID version (high dword, when the
                        firmware implements SMCCC_ARCH_SOC_ID; characteristics bit "Arm64 SoC ID" is set then)
    Type 16/17 Memory:  one array, one LPDDR5(X) device of 12288 MB
  Windows builds HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0\ProcessorNameString from Type 4 "version".
  Whether CPU-Z shows the MediaTek logo depends on CPU-Z's own SoC database (it may key on the SoC ID).

  v0.2: Type 4 Processor ID low dword is the Cortex-X925 MIDR (0x410FD851) - Windows runs on the X925 (cpu7)
  after KlimtCpuSwitchDxe, but this driver runs on the boot core (Cortex-A720, MIDR 0x410FD811), which v0.1 put
  into the table.  The MIDR of the running core is still logged.

  Written for KlimtPkg; uses only the public EFI_SMBIOS_PROTOCOL and SMBIOS 3.x structure layouts (MdePkg).
**/
#include <PiDxe.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Protocol/Smbios.h>
#include <IndustryStandard/SmBios.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>

#define OS_CORE_MIDR  0x410FD851U        // Cortex-X925 r0p1 (cpu7, the core Windows runs on)
#include <KlimtBuildTag.h>

#define SOC_NAME        "MediaTek Dimensity 9400+"
#define SOC_PART        "MT6991"
#define SOC_CORES       8
#define SOC_CORES_EN    1
#define SOC_MAX_MHZ     3730
#define DRAM_MB         12288

#define C_WHITE   0x00FFFFFF
#define C_CYAN    0x0000FFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED     0x00FF4040

STATIC CONST EFI_GUID     mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL  *mDiag       = NULL;
STATIC EFI_SMBIOS_PROTOCOL  *mSmbios     = NULL;
STATIC CHAR8                mSum1[110];
STATIC CHAR8                mSum2[110];
STATIC UINT32               mSumColor   = C_WHITE;

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[110];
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

//
// SMCCC call (SMC #0), returns x0..x1.
//
STATIC
UINT64
Smc2 (
  IN  UINT64  Fid,
  IN  UINT64  A1,
  OUT UINT64  *R1
  )
{
  register UINT64  x0 __asm__ ("x0") = Fid;
  register UINT64  x1 __asm__ ("x1") = A1;
  register UINT64  x2 __asm__ ("x2") = 0;
  register UINT64  x3 __asm__ ("x3") = 0;

  __asm__ volatile ("smc #0"
                    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
                    :
                    : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
                      "memory");
  if (R1 != NULL) {
    *R1 = x1;
  }

  return x0;
}

STATIC
UINT64
ReadMidr (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, midr_el1" : "=r" (V));
  return V;
}

//
// Add one structure: Fixed = formatted area (Hdr.Length = Size), Strs = string set (NULL-terminated list).
//
STATIC
EFI_STATUS
AddRecord (
  IN  VOID         *Fixed,
  IN  UINTN        Size,
  IN  CONST CHAR8  **Strs,
  OUT EFI_SMBIOS_HANDLE  *HandleOut  OPTIONAL
  )
{
  UINTN              Total, i, Len;
  UINT8              *Buf, *P;
  EFI_SMBIOS_HANDLE  Handle;
  EFI_STATUS         Status;

  Total = Size;
  for (i = 0; (Strs != NULL) && (Strs[i] != NULL); i++) {
    Total += AsciiStrLen (Strs[i]) + 1;
  }

  Total += 2;
  Buf    = AllocateZeroPool (Total);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  CopyMem (Buf, Fixed, Size);
  ((SMBIOS_STRUCTURE *)Buf)->Length = (UINT8)Size;
  ((SMBIOS_STRUCTURE *)Buf)->Handle = SMBIOS_HANDLE_PI_RESERVED;
  P                                 = Buf + Size;
  for (i = 0; (Strs != NULL) && (Strs[i] != NULL); i++) {
    Len = AsciiStrLen (Strs[i]);
    CopyMem (P, Strs[i], Len);
    P += Len + 1;
  }

  Handle = SMBIOS_HANDLE_PI_RESERVED;
  Status = mSmbios->Add (mSmbios, NULL, &Handle, (EFI_SMBIOS_TABLE_HEADER *)Buf);
  FreePool (Buf);
  if (HandleOut != NULL) {
    *HandleOut = Handle;
  }

  return Status;
}

STATIC
BOOLEAN
HaveType (
  IN UINT8  Type
  )
{
  EFI_SMBIOS_HANDLE        H;
  EFI_SMBIOS_TYPE          T;
  EFI_SMBIOS_TABLE_HEADER  *Rec;

  H = SMBIOS_HANDLE_PI_RESERVED;
  T = Type;
  return !EFI_ERROR (mSmbios->GetNext (mSmbios, &H, &T, &Rec, NULL));
}

STATIC EFI_EVENT  mRtb = NULL;

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  Log (C_CYAN, "%a", mSum1);
  Log (mSumColor, "%a", mSum2);
}

EFI_STATUS
EFIAPI
KlimtSmbiosDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS           Status;
  SMBIOS_TABLE_TYPE0   T0;
  SMBIOS_TABLE_TYPE1   T1;
  SMBIOS_TABLE_TYPE2   T2;
  SMBIOS_TABLE_TYPE3   T3;
  SMBIOS_TABLE_TYPE4   T4;
  SMBIOS_TABLE_TYPE16  T16;
  SMBIOS_TABLE_TYPE17  T17;
  EFI_SMBIOS_HANDLE    HChassis, HArray, HCpu;
  UINT64               Ver, Feat, SocVer, SocRev, R1, Midr;
  BOOLEAN              HaveSocId;
  UINT16               Chars;
  UINT32               Fails;

  Status = gBS->LocateProtocol (&gEfiSmbiosProtocolGuid, NULL, (VOID **)&mSmbios);
  if (EFI_ERROR (Status)) {
    Log (C_RED, "SMB DRV V0.2: no EFI_SMBIOS_PROTOCOL (%r)", Status);
    return EFI_SUCCESS;
  }

  //
  // SMCCC SOC_ID (JEP106 bank/id + SoC id) for the Type 4 Processor ID.
  //
  Midr      = ReadMidr ();
  HaveSocId = FALSE;
  SocVer    = 0;
  SocRev    = 0;
  Ver       = Smc2 (0x80000000, 0, NULL);
  Feat      = 0xFFFFFFFF;
  if (((INT32)Ver > 0) && ((UINT32)Ver >= 0x10002)) {
    Feat = Smc2 (0x80000001, 0x80000002, NULL);
    if ((INT32)Feat >= 0) {
      SocVer = Smc2 (0x80000002, 0, &R1);
      SocRev = Smc2 (0x80000002, 1, &R1);
      HaveSocId = ((INT32)SocVer >= 0);
    }
  }

  AsciiSPrint (mSum1, sizeof (mSum1), "SMB SMCCC ver %08x soc_id feat %08x ver %08x rev %08x MIDR %08x (table %08x)", (UINT32)Ver,
    (UINT32)Feat, (UINT32)SocVer, (UINT32)SocRev, (UINT32)Midr, OS_CORE_MIDR);
  Log (C_CYAN, "%a", mSum1);
  if (HaveSocId) {
    Log (C_CYAN, "SMB SoC ID: JEP106 bank %u id %02x, soc %04x, revision %08x", (UINT32)((SocVer >> 24) & 0x7F) + 1,
      (UINT32)((SocVer >> 16) & 0x7F), (UINT32)(SocVer & 0xFFFF), (UINT32)SocRev);
  }

  Fails = 0;

  //
  // Type 0 - BIOS (only if nobody published one).
  //
  if (!HaveType (0)) {
    CONST CHAR8  *S0[] = { "klimt WoA (pIMP)", "KlimtPkg " KLIMT_BUILD_TAG, __DATE__, NULL };
    STATIC CONST CHAR8  Mon[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    CHAR8        Date[11];
    UINTN        m;

    // __DATE__ = "Mmm dd yyyy" -> SMBIOS wants "mm/dd/yyyy"
    for (m = 0; m < 12; m++) {
      if (CompareMem (__DATE__, Mon + 3 * m, 3) == 0) {
        break;
      }
    }

    AsciiSPrint (Date, sizeof (Date), "%02u/%c%c/%a", (UINT32)(m + 1), (__DATE__[4] == ' ') ? '0' : __DATE__[4],
      __DATE__[5], &__DATE__[7]);
    S0[2] = Date;
    ZeroMem (&T0, sizeof (T0));
    T0.Hdr.Type                             = 0;
    T0.Vendor                               = 1;
    T0.BiosVersion                          = 2;
    T0.BiosSegment                          = 0;
    T0.BiosReleaseDate                      = 3;
    T0.BiosSize                             = 0xFF;      // see ExtendedBiosSize
    *(UINT64 *)&T0.BiosCharacteristics      = BIT3;      // characteristics not supported (no legacy BIOS)
    T0.BIOSCharacteristicsExtensionBytes[0] = 0;
    T0.BIOSCharacteristicsExtensionBytes[1] = BIT3;      // UEFI specification supported
    T0.SystemBiosMajorRelease               = 0;
    T0.SystemBiosMinorRelease               = 1;
    T0.EmbeddedControllerFirmwareMajorRelease = 0xFF;
    T0.EmbeddedControllerFirmwareMinorRelease = 0xFF;
    *(UINT16 *)&T0.ExtendedBiosSize         = 8;         // 8 MB (unit bits 15:14 = 0 -> MB)
    Fails += EFI_ERROR (AddRecord (&T0, sizeof (T0), S0, NULL)) ? 1 : 0;
  }

  //
  // Type 3 - chassis (first: Type 2 points at it).
  //
  {
    CONST CHAR8  *S3[] = { "Xiaomi", "klimt", NULL };

    ZeroMem (&T3, sizeof (T3));
    T3.Hdr.Type           = 3;
    T3.Manufacturer       = 1;
    T3.Type               = 0x1E;                        // tablet
    T3.Version            = 2;
    T3.BootupState        = ChassisStateSafe;
    T3.PowerSupplyState   = ChassisStateSafe;
    T3.ThermalState       = ChassisStateSafe;
    T3.SecurityStatus     = ChassisSecurityStatusNone;
    T3.Height             = 0;
    T3.NumberofPowerCords = 0;
    T3.ContainedElementCount  = 0;
    T3.ContainedElementRecordLength = 3;
    HChassis = 0xFFFF;
    // the struct ends with ContainedElements[1] + SKU string; with no elements the formatted area is 0x15 + 1
    Fails += EFI_ERROR (AddRecord (&T3, OFFSET_OF (SMBIOS_TABLE_TYPE3, ContainedElements), S3, &HChassis)) ? 1 : 0;
  }

  //
  // Type 1 - system.
  //
  {
    CONST CHAR8  *S1[] = { "Xiaomi", "Xiaomi 15T Pro", "klimt", "klimt", "Xiaomi 15T", NULL };

    ZeroMem (&T1, sizeof (T1));
    T1.Hdr.Type     = 1;
    T1.Manufacturer = 1;
    T1.ProductName  = 2;
    T1.Version      = 3;
    T1.SerialNumber = 0;
    T1.WakeUpType   = SystemWakeupTypePowerSwitch;
    T1.SKUNumber    = 4;
    T1.Family       = 5;
    Fails += EFI_ERROR (AddRecord (&T1, sizeof (T1), S1, NULL)) ? 1 : 0;
  }

  //
  // Type 2 - baseboard.
  //
  {
    CONST CHAR8  *S2[] = { "Xiaomi", "klimt", SOC_PART, NULL };

    ZeroMem (&T2, sizeof (T2));
    T2.Hdr.Type                       = 2;
    T2.Manufacturer                   = 1;
    T2.ProductName                    = 2;
    T2.Version                        = 3;
    *(UINT8 *)&T2.FeatureFlag         = BIT0;            // hosting board
    T2.ChassisHandle                  = HChassis;
    T2.BoardType                      = BaseBoardTypeMotherBoard;
    T2.NumberOfContainedObjectHandles = 0;
    Fails += EFI_ERROR (AddRecord (&T2, OFFSET_OF (SMBIOS_TABLE_TYPE2, ContainedObjectHandles), S2, NULL)) ? 1 : 0;
  }

  //
  // Type 4 - processor.
  //
  {
    CONST CHAR8  *S4[] = { "SoC", "MediaTek", SOC_NAME, SOC_PART, "SoC", NULL };

    ZeroMem (&T4, sizeof (T4));
    T4.Hdr.Type              = 4;
    T4.Socket                = 1;
    T4.ProcessorType         = CentralProcessor;
    T4.ProcessorFamily       = ProcessorFamilyIndicatorFamily2;
    T4.ProcessorManufacturer = 2;
    *(UINT32 *)&T4.ProcessorId           = OS_CORE_MIDR;
    *((UINT32 *)&T4.ProcessorId + 1)     = HaveSocId ? (UINT32)SocVer : 0;
    T4.ProcessorVersion      = 3;
    T4.ExternalClock         = 0;
    T4.MaxSpeed              = SOC_MAX_MHZ;
    T4.CurrentSpeed          = SOC_MAX_MHZ;
    T4.Status                = 0x41;                      // socket populated, CPU enabled
    T4.ProcessorUpgrade      = ProcessorUpgradeNone;
    T4.L1CacheHandle         = 0xFFFF;
    T4.L2CacheHandle         = 0xFFFF;
    T4.L3CacheHandle         = 0xFFFF;
    T4.SerialNumber          = 0;
    T4.AssetTag              = 0;
    T4.PartNumber            = 4;
    T4.CoreCount             = SOC_CORES;
    T4.EnabledCoreCount      = SOC_CORES_EN;
    T4.ThreadCount           = SOC_CORES;
    Chars                    = BIT2 | BIT3 | BIT5 | (HaveSocId ? BIT9 : 0);   // 64-bit, multi-core, XN, Arm64 SoC ID
    T4.ProcessorCharacteristics = Chars;
    T4.ProcessorFamily2      = ProcessorFamilyARMv9;
    T4.CoreCount2            = SOC_CORES;
    T4.EnabledCoreCount2     = SOC_CORES_EN;
    T4.ThreadCount2          = SOC_CORES;
    T4.ThreadEnabled         = SOC_CORES_EN;
    T4.SocketType            = 5;
    HCpu                     = 0xFFFF;
    Fails += EFI_ERROR (AddRecord (&T4, sizeof (T4), S4, &HCpu)) ? 1 : 0;
  }

  //
  // Type 16 + 17 - memory.
  //
  {
    CONST CHAR8  *S17[] = { "LPDDR5X", "BANK 0", NULL };

    ZeroMem (&T16, sizeof (T16));
    T16.Hdr.Type                     = 16;
    T16.Location                     = MemoryArrayLocationSystemBoard;
    T16.Use                          = MemoryArrayUseSystemMemory;
    T16.MemoryErrorCorrection        = MemoryErrorCorrectionNone;
    T16.MaximumCapacity              = 0x80000000;        // see ExtendedMaximumCapacity
    T16.MemoryErrorInformationHandle = 0xFFFE;
    T16.NumberOfMemoryDevices        = 1;
    T16.ExtendedMaximumCapacity      = (UINT64)DRAM_MB * 1024 * 1024;
    HArray                           = 0xFFFF;
    Fails += EFI_ERROR (AddRecord (&T16, sizeof (T16), NULL, &HArray)) ? 1 : 0;

    ZeroMem (&T17, sizeof (T17));
    T17.Hdr.Type                     = 17;
    T17.MemoryArrayHandle            = HArray;
    T17.MemoryErrorInformationHandle = 0xFFFE;
    T17.TotalWidth                   = 64;
    T17.DataWidth                    = 64;
    T17.Size                         = 0x7FFF;            // see ExtendedSize
    T17.FormFactor                   = MemoryFormFactorRowOfChips;
    T17.DeviceLocator                = 1;
    T17.BankLocator                  = 2;
    T17.MemoryType                   = MemoryTypeLpddr5;
    *(UINT16 *)&T17.TypeDetail       = BIT7;              // synchronous
    T17.ExtendedSize                 = DRAM_MB;
    T17.MemoryTechnology             = MemoryTechnologyDram;
    Fails += EFI_ERROR (AddRecord (&T17, sizeof (T17), S17, NULL)) ? 1 : 0;
  }

  AsciiSPrint (mSum2, sizeof (mSum2), "SMB DRV V0.2 tables added: CPU \"%a\" (%u cores, %u MHz), %u MB, fails %u",
    SOC_NAME, SOC_CORES, SOC_MAX_MHZ, DRAM_MB, Fails);
  mSumColor = Fails ? C_RED : C_GREEN;
  Log (mSumColor, "%a", mSum2);

  //
  // The GOP log file starts later; repeat the summary at ReadyToBoot so it lands in \<tag>_log.txt.
  //
  gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtb);
  return EFI_SUCCESS;
}
