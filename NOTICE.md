# Notices and origins

## Licenses

| Files | License |
|---|---|
| Everything not listed below | GPL-2.0-only, Copyright (c) 2026 Ko_KO_CHICKEN (`LICENSE`) |
| `KlimtPkg/PrePi/*`, `KlimtPkg.dsc`, `KlimtPkg.fdf`, `KlimtVirt.dsc.inc`, `KlimtFvMain.fdf.inc`, `Drivers/KlimtXhciDxe/*` (except `KlimtXhciDiag.h`) | BSD-2-Clause-Patent, from tianocore/edk2; copyright notices are kept in each file (`LICENSES/BSD-2-Clause-Patent.txt`) |
| `Drivers/KlimtXhciDxe/XhciSched.c` | BSD-2-Clause-Patent AND GPL-2.0-only (MediaTek endpoint bandwidth fields added) |
| `KlimtGopFont.h` (two copies) | BSD-2-Clause-Patent, glyphs from edk2 `LaffStd.c`, Copyright (c) 2006 - 2008, Intel Corporation |
| `Library/KlimtMemInfoLib/KlimtMemInfoLib.c` | GPL-2.0-only AND BSD-2-Clause-Patent, structure from edk2 `QemuVirtMemInfoLib.c`, Copyright (c) 2014-2017, Linaro Limited |
| `Library/KlimtSerialPortLib/KlimtSerialPortLib.c` | GPL-2.0-only AND BSD-2-Clause-Patent, interface from edk2 `BaseSerialPortLibNull.c`, Copyright (c) 2006 - 2018, Intel Corporation |
| `windows/KlimtCam/KlimtCamCsiRegs_v0_2.h`, `KlimtCamSensorTables_v0_2.h` | GPL-2.0-only; register definitions and sensor tables Copyright (c) 2019, 2020, 2022 MediaTek Inc. |
| `windows/PanVK/*` | MIT, Copyright (c) 2026 Ko_KO_CHICKEN (`LICENSES/MIT.txt`). `patches` change Mesa 26.3.1 (MIT). `compat/xf86drm.h` repeats declarations of libdrm's `xf86drm.h` (MIT), Copyright 1999, 2000 Precision Insight, Inc., Copyright 2000 VA Linux Systems, Inc. |
| `windows/KlimtGpu/klimtgpu_freq_v0_9_1.h`, `windows/PanVK/kgdrm/klimtgpu_freq_v0_9_1.h` | GPL-2.0-only OR MIT, the interface between the two drivers |
| `windows/KlimtCam/KlimtCam_v0_4.c`, `KlimtCamCore_v0_2.c`, `KlimtCamCore_v0_2.h` | GPL-2.0-only; Copyright (c) 2026 Ko_KO_CHICKEN, CSI PHY setup Copyright (c) 2019 MediaTek Inc. |

Base: tianocore/edk2 commit `2970e5699ba6267f3384ffab20f96647578aebc8`. `KlimtPkg` started from ArmVirtPkg's `ArmVirtQemuKernel`.

## Linux drivers used as reference

Register sequences, tables and protocol layouts in the modules below follow GPL-2.0 Linux drivers, either their published source or the kernel modules shipped on the phone (all of which declare a GPL or dual BSD/GPL license). This is why the project is GPL-2.0-only.

Published source: Xiaomi's kernel releases `MiCode/MTK_kernel_device_modules` (branch `bsp-dali-v-oss`) and `MiCode/MTK_kernel_modules` (branch `bsp-klimt-v-oss`).

| Module | Reference | Copyright |
|---|---|---|
| KlimtGopDxe | `mtk_drm_crtc.c`, `mtk_dsi.c`, `mtk-cmdq-mailbox.c` | (c) 2018, 2021 MediaTek Inc. |
| KlimtUfsDxe | `ufs-mediatek.c`, `phy-mtk-ufs`, `clk-mt6991-peri.c` | (C) 2019, 2023 MediaTek Inc. |
| KlimtTouchDxe | `goodix_core`, `spi-mt65xx.c`, `spmi-mtk-pmif.c`, `mt6373-regulator.c`, `pinctrl-mt6991.c`, `clk-mt6991.c` | Goodix, Inc.; (c) 2015, 2020, 2021, 2023, 2024 MediaTek Inc. |
| KlimtUsbDxe | `mtu3`, `phy-mtk-xsphy.c`, `phy-mtk-nxp-eusb2-repeater.c`, `extcon-mtk-usb.c`, `tcpc_mt6379.c`, `mt6379-chg`, `mt6379s`, `sc8585_charger`, `clk-mt6991.c` | (c) 2016, 2018, 2020, 2023, 2024 MediaTek Inc.; Richtek; South Chip |
| KlimtXhciDxe | `xhci-mtk.c`, `xhci-mtk-sch.c` | (c) 2015 MediaTek Inc. |
| KlimtWifiProbeDxe | `connv3` (`mt6991_pmic.c`, `mt6991_pinctrl.c`), `connfem`, `gen4-mt79xx` (`wlan_drv_gen4m_6991_6653` on the phone, dual BSD/GPL), `pcie-mediatek-gen3.c`, `phy-mtk-pcie.c`, `mtk-scpsys.c`, `mtk-scpsys-mt6991-spm.c`, `clk-mt6991.c`, `clk-mt6991-peri.c`, `srclken.c`, `src-data-v2.c`; MT6653 details from Motorola's `gen4m` release (`MotorolaMobilityLLC/vendor-mediatek-kernel_modules-connectivity-wlan-core-gen4m`, BSD-2-Clause); descriptor layout checked against `mt76` (BSD-3-Clause-Clear) | (C) 2016, 2019 - 2024 MediaTek Inc.; (c) 2015 Pengutronix, Sascha Hauer |
| KlimtMdProbeDxe | `eccci` (`md_sys1_platform.c`, `modem_sys1.c`, `ccci_fsm.c`, `ap_md_mem.c`, `ccci_hif_ccif.c`, `port_rpc.c`, `mdee_dumper_v6.h`), `dpmaif` (`drv_v3`), `ccci_util_md_mem.c`, `mtk-scpsys.c`, `mtk-scpsys-mt6991-spm.c` | (C) 2015, 2016, 2019, 2022, 2023 MediaTek Inc.; (c) 2015 Pengutronix, Sascha Hauer |
| KlimtAudProbeDxe | `snd-soc-mt6991-afe`, `sia91xx`, `clk-mt6991.c` | (c) 2023, 2024 MediaTek Inc.; SI-IN |
| KlimtAcpiDxe, KlimtBootApp, KlimtPmProbeDxe | `mediatek-cpufreq-hw` | (c) 2020, 2023 MediaTek Inc. |
| ApBridgeDxe | no Linux code | - |
| KlimtAcpiDxe (cache table, PPTT) | no Linux code. The layout follows the ACPI specification; the hint that a shared cache must not be linked from each core came from the description of [aurora-silicon/mu pull request 99](https://github.com/aurora-silicon/mu/pull/99); no code taken | - |
| KlimtBatDxe | `pinctrl-mt6991.c` | (c) 2023 MediaTek Inc. |
| KlimtWdtDxe | `mtk_wdt.c` | (C) 2014 Matthias Brugger |
| KlimtI2cLib | `clk-common`, `clk-mt6991.c`, `clk-mt6991-peri.c` | (c) 2023, 2024 MediaTek Inc. |
| KlimtGpuProbeDxe | `panthor` (GPL-2.0 OR MIT); `gpufreq_v2.c`, `gpufreq_ipi.h`, `gpufreq_mt6991.c`, `gpueb`, `mtk-mbox.c`; command stream encoding from Mesa's `genxml` (MIT) | 2018 Marty E. Plummer; 2019 Linaro, Ltd.; 2019, 2023 Collabora Ltd.; 2025, 2026 Arm Limited; (C) 2019, 2021, 2023 MediaTek Inc. |
| KlimtVcpDxe | `mtk-vcodec` (`vdec_vcp_if.c`, `vdec_ipi_msg.h`, `vcodec_ipi_msg.h`, `vdec_drv_if.h`), `vcp/rv_v2`, `mtk-mbox.c`, `mtk_tinysys_ipi.c`, `smmu_secure.c` | (c) 2016, 2019 - 2021, 2023 MediaTek Inc. |

Windows drivers (`windows`):

| Driver | Reference | Copyright |
|---|---|---|
| KlimtUsbC, KlimtTouch, KlimtAudio | ported from KlimtUsbDxe, KlimtTouchDxe and KlimtAudProbeDxe; same references as above | as above |
| KlimtXhci | `xhci-mtk-sch.c` (bandwidth fields) | (c) 2015 MediaTek Inc. |
| KlimtBat | KlimtBatDxe, `i2c-mt65xx.c` | (c) 2014 MediaTek Inc. |
| KlimtModem | same as KlimtMdProbeDxe. Adapter interface: Microsoft's NDIS documentation | as above |
| KlimtBtn | `dual-leds-mt6379pmic.c`, `spmi-mtk-pmif.c` | (c) 2020, 2023 MediaTek Inc. |
| KlimtSptFix | `spmi-mtk-pmif.c` | (c) 2020 MediaTek Inc. |
| KlimtCpuFreq | `mediatek-cpufreq-hw` | (c) 2020, 2023 MediaTek Inc. |
| KlimtCam | Xiaomi's camera release `MiCode/mtkcam-kernel_device_modules` (branch `bsp-klimt-v-oss`): `mtk_cam-seninf-hw_phy_3_0.c` and its headers, sensor drivers `klimtovx9100wide`, `klimts5kkdsfront`, `klimtov13bultra`, `klimts5kjn5tele` | (c) 2019, 2020, 2022 MediaTek Inc. |
| KlimtGpu | same as KlimtGpuProbeDxe and KlimtVcpDxe. Windows display driver behaviour: Microsoft's documentation, Windows 11 itself, and the `viogpu3d` drivers in `max8rr8/kvm-guest-drivers-windows` and `osy/kvm-guest-drivers-windows` (Triton), BSD-3-Clause | as above |
| PanVK (`kgdrm`) | user interface of `panthor` and DRM syncobj, from the headers in Mesa (MIT) | as in Mesa |
| KlimtUfs | none; standard UFSHCI registers, using the link KlimtUfsDxe leaves running | - |

## Taken from the phone's own firmware by analysis

For interoperability, a few hardware sequences were worked out from software that is not open source. No code or data files of these programs are included:

- the DSI / mutex frame trigger (KlimtGopDxe) from the `bl2_ext` boot stage
- the FIFO-polled I2C transfer (KlimtI2cLib) from the bootloader (LK)
- the modem's RPC answers, file service and shared buffer layout (KlimtMdProbeDxe, KlimtModem) from `ccci_rpcd`, `ccci_fsd` and `libccci_util`
- the lens motor start-up sequence (KlimtCam) from the camera library
- how the PMIC self-protection timer is left when the OS starts (KlimtSptFix) from the preloader and the EL3 firmware
- when the GPU's power controller accepts a clock change (KlimtGpu) from the GPUEB firmware
- how the video decoder is started, powered, clocked and given memory bandwidth (KlimtVcpDxe, KlimtGpu) from the VCP, MMUP and EL3 firmware

`mRtReplay` (KlimtMdProbeDxe) and `mFemSkuKlimt` (KlimtWifiProbeDxe) are configuration values recorded on a Xiaomi 15T Pro. They contain no IMEI, serial number, phone number or MAC address.

## Not included

Wi-Fi, GPU and modem firmware, NVRAM, camera tuning and calibration data are proprietary or device-specific and are not part of this repository.

`windows-install/android/build_android_tools.sh` downloads and builds GPT fdisk (GPL-2.0, Roderick W. Smith) and popt (MIT). `windows/PanVK/scripts/build_panvk_win_v0_16.sh` downloads and builds Mesa (MIT) and the Khronos Vulkan headers, loader and tools (Apache-2.0). None of them are part of this repository.

The test clips in `windows/KlimtGpu/klimtvdec_small.bin` show FFmpeg's `testsrc2` test pattern.

Xiaomi, MediaTek, Dimensity, Arm, Cortex, Mali, Microsoft and Windows are trademarks of their owners. This project is not affiliated with or endorsed by any of them.
