## Use of AI

This project was made with AI. Most of the code and documentation was written by AI assistants. Ko_KO_CHICKEN directed the work and tested it on the phone. Read the code before you rely on it.

# pIMP – Project Impossible

UEFI firmware (EDK II) and drivers for running Windows on ARM on bare metal on the **Xiaomi 15T Pro** (`klimt`, MediaTek Dimensity 9400+ / MT6991).

[繁體中文](#繁體中文)

| Folder | Content |
|---|---|
| `KlimtPkg`, `tools` | The UEFI platform package and its build tools |
| [`windows`](windows/README.md) | Windows drivers: storage, USB, touch, buttons, battery, audio, [GPU with Vulkan](windows/KlimtGpu/README.md), [4G data and text messages](windows/KlimtModem/README.md) and the kernel part for the cameras |
| [`windows-install`](windows-install/README.md) | Scripts that install Windows on the phone's storage next to Android. They rewrite the partition table: follow the [step-by-step guide](windows/README.md#install-step-by-step) |

The Wi-Fi driver is in the [MS-PL repository](https://github.com/kokochicken88/Project-Windows-on-Xiaomi-15T-Pro-Dimensity-9400-MT6991-MS-PL), because its license cannot be combined with the GPL.

## Read this first

- **Only for the Xiaomi 15T Pro (`klimt`) with an unlocked bootloader.** Developed on one phone with firmware OS2.0.201.0. Other versions are not guaranteed to work.
- **Flash only the `boot` partition of a slot you can restore, and back up first.** Never flash `lk`, `tee`, `gz`, `preloader` or any other boot-chain partition. We know of no public tool that can recover this chip if those are damaged.
- The phone's storage is writable from the UEFI Shell in this image. A wrong command there can destroy Android or your data.
- The Cortex-X925 is requested at up to 3.73 GHz and gets hot. Lower it in Boot Menu → CPU Configuration. The Overclock page is experimental.
- The modem is only started if you put its files on the EFI system partition ([4G guide](windows/KlimtModem/README.md)). Without them it is left alone.
- No warranty. You do this at your own risk.

## What is in KlimtPkg

| Module | Purpose |
|---|---|
| PrePi, KlimtMemInfoLib, KlimtSerialPortLib | Entry as an arm64 kernel image, memory map, UART0 |
| KlimtGopDxe | Graphics output on the 1280x2772 command mode panel; frames are pushed by the display GCE, with cpu3 as fallback |
| [ApBridgeDxe](KlimtPkg/Drivers/ApBridgeDxe/README.md) | Gives Windows all 8 cores |
| KlimtCpuSwitchDxe | Moves UEFI, and so Windows, from the Cortex-A720 boot core to the Cortex-X925. Only in the image when it is built with `BOOT_CPU0=0` |
| KlimtAcpiDxe, KlimtSmbiosDxe | ACPI and SMBIOS tables, X925 clock request |
| KlimtHighMemDxe | Adds the rest of the 12 GB RAM |
| KlimtUfsDxe | UFS 4 host bring-up and hand-over to Windows |
| KlimtUsbDxe, KlimtXhciDxe | Type-C host mode: VBUS, PHY, xHCI |
| KlimtTouchDxe | Goodix GT9916K touch bring-up |
| KlimtBootDxe, KlimtBootApp | Boot Menu, operated with the volume and power keys |
| KlimtWdtDxe | Turns off the watchdog |
| KlimtAudProbeDxe, KlimtBatDxe | Speaker and microphone test, battery gauge readout |
| KlimtWifiProbeDxe | MT6653 Wi-Fi start-up and hand-over to the Windows driver |
| KlimtGpuProbeDxe | Tests the GPU with your phone's Mali firmware and shows it to Windows if it works |
| KlimtVcpDxe | Starts the cores of the video decoder for the GPU driver. Only in the image when it is built with `VIDEO=1` |
| KlimtMdProbeDxe | Starts the modem with your phone's files, radio off, and hands it to the Windows driver |
| KlimtPmProbeDxe | CPU power readout |

Windows sees all 8 CPU cores.

## Build the UEFI

Tested on Ubuntu 24.04.

```bash
sudo apt install git build-essential uuid-dev python3 lz4 acpica-tools gcc-aarch64-linux-gnu

git clone https://github.com/tianocore/edk2.git
git -C edk2 checkout 2970e5699ba6267f3384ffab20f96647578aebc8
git -C edk2 submodule update --init
make -C edk2/BaseTools
```

Then, in a clone of this repository:

```bash
EDK2=/path/to/edk2 bash tools/build-klimt.sh
```

The result is `out/klimt-pimp-boot.img`. `python3 tools/checkfd.py out/klimt-pimp-boot.img --all` lists every module inside it. `bash tools/blobsrc/verify_blobs.sh` rebuilds the three byte arrays embedded in the drivers and compares them.

## Files you have to take from your own phone

These are proprietary and will not be provided here. Everything except the feature in question works without them.

| File | Where | For |
|---|---|---|
| `WIFI_MT6653_PATCH_MCU_2g2a_1_hdr.bin` | `KlimtPkg/Firmware/Mt6653/` before building; the build script picks it up | Wi-Fi |
| `WIFI_RAM_CODE_MT6653_2g2a_1.bin`, `WIFI_MT6653_PHY_RAM_CODE_2g2a_1.bin`, `WIFI` (your Wi-Fi NVRAM) | `\klimt\wifi\` on the EFI system partition | Wi-Fi |
| `mali_csffw.bin` | `\klimt\gpu\` on the EFI system partition, and `windows/KlimtGpu/` when you build the driver ([how](windows/KlimtGpu/README.md#install)) | GPU |
| Modem files (`nvdata`, `protect_f` and others) | `\klimt\md\fs\` on the EFI system partition; scripts copy them ([how](windows/KlimtModem/README.md#install)) | 4G |

The Wi-Fi files must come from the same firmware version.

### About multi-core

MediaTek's GenieZone (EL2) loses the value that Windows passes to every core it starts. [ApBridgeDxe](KlimtPkg/Drivers/ApBridgeDxe/README.md) puts it back, without changing the Windows kernel and without depending on a Windows version. All 8 cores run in Windows 11 build 26100 on one phone. Restarting from Windows, switching the screen off and on, and 49 minutes of alternating load and rest ran without errors. This UEFI offers Windows no sleep state, so only the screen switches off.

- Boot Menu → CPU Configuration → CPU Cores chooses all 8 cores, the first 4 or only 1. If a core fails the test before Windows starts, Windows gets fewer cores.
- Windows starts on a Cortex-A720. With the Cortex-X925 first, it stops with 0x5C. "1 core" is therefore slow; for a fast single core build with `BOOT_CPU0=0`.
- Before Windows starts, the drivers stop their background work and the Boot Menu keeps memory that the Windows boot manager gives back and asks for again. Without this, some starts hung.
- Do not install KlimtCpuFreq v0.1 together with 8 cores. It looks at the average load of all cores and slows the Cortex-X925 down.

## License

Copyright (c) 2026 Ko_KO_CHICKEN, to the extent permitted by applicable law. Third-party parts belong to their respective owners.

GPL-2.0-only, see `LICENSE`. Files that come from EDK II stay under BSD-2-Clause-Patent. The Vulkan driver in `windows/PanVK` is MIT, like Mesa. Origins and copyright holders are listed in `NOTICE.md`.

Issues and test reports are welcome. Pull requests are not merged for now, because the project may change its license later.

---

## 繁體中文

在 **小米 15T Pro**（`klimt`，聯發科天璣 9400+／MT6991）上裸機執行 Windows on ARM 的 UEFI 韌體（EDK II）和驅動程式。

| 資料夾 | 內容 |
|---|---|
| `KlimtPkg`、`tools` | UEFI 平台套件和建置工具 |
| [`windows`](windows/README.md) | Windows 驅動程式：儲存空間、USB、觸控、按鍵、電池、音訊、[GPU 與 Vulkan](windows/KlimtGpu/README.md#繁體中文)、[4G 上網與簡訊](windows/KlimtModem/README.md#繁體中文)，以及相機的核心部分 |
| [`windows-install`](windows-install/README.md) | 把 Windows 裝進手機儲存空間、與 Android 並存的腳本。會改寫分割表，請照[安裝步驟](windows/README.md#安裝步驟)做 |

Wi-Fi 驅動放在 [MS-PL 倉庫](https://github.com/kokochicken88/Project-Windows-on-Xiaomi-15T-Pro-Dimensity-9400-MT6991-MS-PL#繁體中文)，因為它的授權不能和 GPL 合在一起。

### 使用前必讀

- **只適用於已解鎖 bootloader 的小米 15T Pro（`klimt`）。** 只在一支 OS2.0.201.0 的手機上開發；其他版本不保證正常運行。
- **只刷你能還原的那個槽的 `boot`，而且先備份。** 絕對不要刷 `lk`、`tee`、`gz`、`preloader` 或任何開機鏈分割區，壞掉後目前沒有已知的公開工具能救回來。
- 映像裡的 UEFI Shell 可以寫入手機儲存空間，指令打錯可能毀掉 Android 或你的資料。
- Cortex-X925 最高請求 3.73 GHz，會燙。可在 Boot Menu → CPU Configuration 調低。Overclock 頁是實驗功能。
- 只有把數據機的檔案放進 EFI 系統分割區，UEFI 才會啟動數據機（見 [4G 說明](windows/KlimtModem/README.md#繁體中文)）；沒放就完全不碰。
- 沒有任何保固，風險自負。

### KlimtPkg 內容

| 模組 | 用途 |
|---|---|
| PrePi、KlimtMemInfoLib、KlimtSerialPortLib | 以 arm64 核心映像的形式進入、記憶體配置、UART0 |
| KlimtGopDxe | 1280x2772 command mode 面板的畫面輸出；由顯示 GCE 送幀，cpu3 備援 |
| [ApBridgeDxe](KlimtPkg/Drivers/ApBridgeDxe/README.md#繁體中文) | 讓 Windows 用到全部 8 顆核心 |
| KlimtCpuSwitchDxe | 把 UEFI（以及 Windows）從開機核心 Cortex-A720 移到 Cortex-X925。用 `BOOT_CPU0=0` 建置時才會放進映像 |
| KlimtAcpiDxe、KlimtSmbiosDxe | ACPI 與 SMBIOS 表、X925 時脈請求 |
| KlimtHighMemDxe | 加入 12 GB RAM 的其餘部分 |
| KlimtUfsDxe | UFS 4 主控初始化並交接給 Windows |
| KlimtUsbDxe、KlimtXhciDxe | Type-C 主機模式：VBUS、PHY、xHCI |
| KlimtTouchDxe | Goodix GT9916K 觸控初始化 |
| KlimtBootDxe、KlimtBootApp | Boot Menu，用音量鍵和電源鍵操作 |
| KlimtWdtDxe | 關閉看門狗 |
| KlimtAudProbeDxe、KlimtBatDxe | 喇叭與麥克風測試、電量計讀取 |
| KlimtWifiProbeDxe | MT6653 Wi-Fi 啟動並交接給 Windows 驅動 |
| KlimtGpuProbeDxe | 用你手機的 Mali 韌體測試 GPU，正常才讓 Windows 看到它 |
| KlimtVcpDxe | 替 GPU 驅動啟動影片解碼器的核心。用 `VIDEO=1` 建置時才會放進映像 |
| KlimtMdProbeDxe | 用你手機的檔案啟動數據機（射頻關著），再交給 Windows 驅動 |
| KlimtPmProbeDxe | 讀取 CPU 電源狀態 |

Windows 看得到全部 8 顆核心。

### 建置 UEFI

在 Ubuntu 24.04 測試過。

```bash
sudo apt install git build-essential uuid-dev python3 lz4 acpica-tools gcc-aarch64-linux-gnu

git clone https://github.com/tianocore/edk2.git
git -C edk2 checkout 2970e5699ba6267f3384ffab20f96647578aebc8
git -C edk2 submodule update --init
make -C edk2/BaseTools
```

接著 clone 這個倉庫，在裡面執行：

```bash
EDK2=/path/to/edk2 bash tools/build-klimt.sh
```

產物是 `out/klimt-pimp-boot.img`。`python3 tools/checkfd.py out/klimt-pimp-boot.img --all` 會列出裡面所有模組。`bash tools/blobsrc/verify_blobs.sh` 會重建驅動內嵌的三段位元組陣列並比對。

### 要從自己手機取得的檔案

這些是專有軟體，這裡不提供。少了它們，只有對應的功能不能用。

| 檔案 | 放哪裡 | 用途 |
|---|---|---|
| `WIFI_MT6653_PATCH_MCU_2g2a_1_hdr.bin` | 建置前放進 `KlimtPkg/Firmware/Mt6653/`，建置腳本會自動打包 | Wi-Fi |
| `WIFI_RAM_CODE_MT6653_2g2a_1.bin`、`WIFI_MT6653_PHY_RAM_CODE_2g2a_1.bin`、`WIFI`（你手機的 Wi-Fi NVRAM） | EFI 系統分割區的 `\klimt\wifi\` | Wi-Fi |
| `mali_csffw.bin` | EFI 系統分割區的 `\klimt\gpu\`；建置驅動時也要放進 `windows/KlimtGpu/`（[做法](windows/KlimtGpu/README.md#安裝)） | GPU |
| 數據機的檔案（`nvdata`、`protect_f` 等） | EFI 系統分割區的 `\klimt\md\fs\`，由腳本複製（[做法](windows/KlimtModem/README.md#安裝)） | 4G |

Wi-Fi 的幾個檔案必須來自同一版韌體。

### 關於多核

聯發科的 GenieZone（EL2）會弄丟 Windows 啟動每顆核心時傳過去的值。[ApBridgeDxe](KlimtPkg/Drivers/ApBridgeDxe/README.md#繁體中文) 把它補回來，不更動 Windows 內核，也不綁 Windows 版本。已在一支手機的 Windows 11 組建 26100 上跑出 8 核；從 Windows 重新啟動、關閉再開啟螢幕，以及 49 分鐘的負載與休息交替測試都沒有出錯。這個 UEFI 沒有提供 Windows 睡眠狀態，所以只會關螢幕。

- Boot Menu → CPU Configuration → CPU Cores 可以選全部 8 核、前 4 顆或只用 1 顆。啟動 Windows 前的測試若有核心沒過，Windows 拿到的核心就會變少。
- Windows 由 Cortex-A720 開機，用 Cortex-X925 開機會停在 0x5C。所以選「1 core」會很慢；想要快的單核，請用 `BOOT_CPU0=0` 建置。
- 啟動 Windows 前，各驅動會停下背景工作，Boot Menu 也會替 Windows 開機管理程式保留它剛歸還、馬上又要回去的記憶體。沒有這些處理時，有時會卡在開機。
- 8 核時不要安裝 KlimtCpuFreq v0.1。它看的是所有核心的平均負載，會把 Cortex-X925 降頻。

### AI 使用聲明

本項目使用 AI 製作。大部分程式碼和文件由 AI 助手寫成，Ko_KO_CHICKEN 主導並在手機上實測。使用前請自行檢查程式碼。

### 授權

Copyright (c) 2026 Ko_KO_CHICKEN，以適用法律允許的範圍為限。第三方部分的權利屬於各自的權利人。

GPL-2.0-only，見 `LICENSE`；來自 EDK II 的檔案維持 BSD-2-Clause-Patent；`windows/PanVK` 的 Vulkan 驅動和 Mesa 一樣是 MIT。來源與版權人列在 `NOTICE.md`。

歡迎回報問題和測試結果。因為之後可能更換授權，目前不合併 Pull Request。

### 感謝

在此特別感謝我的朋友-h某，如果沒有他口中的Impossible，便無此項目，這也是項目名的由來。
