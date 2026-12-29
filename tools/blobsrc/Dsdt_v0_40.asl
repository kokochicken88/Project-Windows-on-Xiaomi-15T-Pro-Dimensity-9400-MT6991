/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2026 Ko_KO_CHICKEN */
/*
 * Dsdt_v0_40.asl -- source of mDsdtAml[] in KlimtPkg/Drivers/KlimtAcpiDxe/KlimtAcpiDxe.c
 *
 * 0x5A5AF000 is a placeholder: KlimtAcpiDxe patches in the address of the flag page (Include/KlimtFlagPage.h).
 * GPU0 stays hidden until KlimtGpuProbeDxe has written "GPU0" (0x30555047) there.
 * CPU1..CPU7 are present when the Boot Menu has set their bit in CMSK: the cores that ApBridgeDxe has tested.
 *
 * Rebuild / compare:  tools/blobsrc/verify_blobs.sh
 */
DefinitionBlock ("", "DSDT", 2, "KLIMT ", "MT6991  ", 0x00000028)
{
    Scope (_SB)
    {
        OperationRegion (GFLG, SystemMemory, 0x5A5AF000, 0x20)
        Field (GFLG, DWordAcc, NoLock, Preserve)
        {
            GMAG,   32, 
            GVER,   32, 
            GRES,   32, 
            GSEQ,   32, 
            CMSK,   32
        }

        Method (CSTA, 1, NotSerialized)
        {
            If (((CMSK >> Arg0) & One))
            {
                Return (0x0F)
            }

            Return (Zero)
        }

        Device (CPU0)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }
        }

        Device (CPU1)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, One)
            Method (_STA, 0, NotSerialized)
            {
                Return (CSTA (One))
            }
        }

        Device (CPU2)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x02)
            Method (_STA, 0, NotSerialized)
            {
                Return (CSTA (0x02))
            }
        }

        Device (CPU3)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x03)
            Method (_STA, 0, NotSerialized)
            {
                Return (CSTA (0x03))
            }
        }

        Device (CPU4)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x04)
            Method (_STA, 0, NotSerialized)
            {
                Return (CSTA (0x04))
            }
        }

        Device (CPU5)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x05)
            Method (_STA, 0, NotSerialized)
            {
                Return (CSTA (0x05))
            }
        }

        Device (CPU6)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x06)
            Method (_STA, 0, NotSerialized)
            {
                Return (CSTA (0x06))
            }
        }

        Device (CPU7)
        {
            Name (_HID, "ACPI0007")
            Name (_UID, 0x07)
            Method (_STA, 0, NotSerialized)
            {
                Return (CSTA (0x07))
            }
        }

        Device (USB0)
        {
            Name (_HID, "PNP0D10")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite,
                    0x16700000,         // Address Base
                    0x00001000,         // Address Length
                    )
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x00000278,
                }
            })
        }

        Device (UFS0)
        {
            Name (_HID, "KLMT0003")
            Name (_UID, Zero)
            Name (_CID, "CC_010901")
            Name (_CLS, Package (0x03)
            {
                One, 
                0x09, 
                One
            })
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite,
                    0x16810000,         // Address Base
                    0x00003000,         // Address Length
                    )
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x00000160,
                }
            })
        }

        Device (TCH0)
        {
            Name (_HID, "KLMT0001")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite,
                    0x161D0000,         // Address Base
                    0x00000100,         // Address Length
                    )
                Memory32Fixed (ReadWrite,
                    0x1002D000,         // Address Base
                    0x00001000,         // Address Length
                    )
            })
        }

        Device (GPU0)
        {
            Name (_HID, "KLMT0010")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized)
            {
                If ((GMAG == 0x30555047))
                {
                    Return (0x0F)
                }

                Return (Zero)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite,
                    0x48000000,         // Address Base
                    0x00480000,         // Address Length
                    )
                Memory32Fixed (ReadWrite,
                    0x4B09F000,         // Address Base
                    0x00001000,         // Address Length
                    )
                Memory32Fixed (ReadWrite,
                    0x4B170000,         // Address Base
                    0x00001000,         // Address Length
                    )
                Memory32Fixed (ReadWrite,
                    0x4B800000,         // Address Base
                    0x00001000,         // Address Length
                    )
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x0000027E,
                }
            })
        }
    }
}
