# Windows drivers

ARM64 kernel drivers for Windows 11 on the Xiaomi 15T Pro (`klimt`). They depend on the UEFI in this repository (`KlimtPkg`), which starts the hardware and provides the ACPI tables.

[繁體中文](#繁體中文) · [Install, step by step](#install-step-by-step) · [安裝步驟](#安裝步驟)

| Driver | Purpose | Installed |
|---|---|---|
| KlimtUfs v0.7 | Phone storage (UFS). Takes over the link that `KlimtUfsDxe` leaves running; can write only inside the Windows partitions | PE stick |
| KlimtXhci v0.4 | USB host controller, in place of Microsoft's `usbxhci`: MediaTek's controller needs extra bandwidth fields before a mouse, keyboard or USB tethering works | PE stick, `-Xhci` |
| KlimtUsbC v0.3 | Switches USB power (VBUS) on and off as devices are plugged in | PE stick, `-UsbC` |
| KlimtTouch v0.2r | Goodix GT9916K touch screen, 10 points | PE stick, `-Drivers` |
| KlimtCpuFreq v0.1 | Frequency governor for the Cortex-X925, which otherwise stays at the frequency UEFI set. Only for images with one core: with 8 cores it slows the X925 down | PE stick, `-CpuFreq` |
| KlimtSptFix v0.1 | Switches off the PMIC's self-protection timer. Windows does not service it, and it reboots the phone at random | On the phone |
| KlimtBtn v0.1 | Volume and power buttons; a double press on power toggles the rear torch | On the phone |
| KlimtBat v0.1 | Battery level and state; only reads the gauge | On the phone |
| KlimtAudio v0.1 | Speakers (capped at -6 dBFS) and microphones | On the phone |
| KlimtCam v0.4 | Kernel part for the four cameras: raw frames through IOCTLs. No app, and Windows does not see a camera yet | On the phone |
| [KlimtGpu v0.9.1](KlimtGpu/README.md) | Arm Mali-G925 GPU: Vulkan through [PanVK](PanVK/README.md), clock control, hardware video decoder. It does not drive the screen | On the phone, see its [own guide](KlimtGpu/README.md#install) |
| [KlimtModem v0.9](KlimtModem/README.md) | 4G data as a network adapter, and text messages. No calls | On the phone, see its [own guide](KlimtModem/README.md#install) |

The Wi-Fi driver is in the [MS-PL repository](https://github.com/kokochicken88/Project-Windows-on-Xiaomi-15T-Pro-Dimensity-9400-MT6991-MS-PL), because its license cannot be combined with the GPL.

## Limits

- **KlimtUfs only writes if the partition table is exactly the one `windows-install` creates** on the 256 GB model. With any other layout the disk stays read-only. With the right one, it also writes a 4 KB test block into the unused gap behind the Windows partition at every start. The layout constants are at the top of `KlimtUfs_v0_7.c`.
- KlimtUsbC v0.3 is v0.1 plus a lock it shares with the other drivers on the same PMIC channel. Keyboard, mouse and USB sticks work with it on the phone.
- With KlimtSptFix running, the phone no longer resets itself after a hard hang. Hold the power button.
- The speaker amplifiers run without the temperature protection Android gives them. Do not raise the -6 dBFS limit of KlimtAudio.
- The drivers are test-signed, so Windows must run with test signing on. The PE stick turns it on.

## Build

1. Mount the [Enterprise WDK](https://learn.microsoft.com/windows-hardware/drivers/develop/using-the-enterprise-wdk) ISO (10.0.28000 was used) and run `LaunchBuildEnv.cmd`.
2. Once per PC, create the test certificate: `powershell -ExecutionPolicy Bypass -File new-test-cert.ps1`
3. In the EWDK window, go to a driver's folder and run its `build_….cmd`. The signed files end up in `package-…`.

KlimtBat and KlimtAudio also copy the ARM64 `devcon.exe` from your EWDK into the package. It belongs to Microsoft; do not redistribute it.

## Install, step by step

This is the whole way from a phone with only Android to a working Windows: make a partition for Windows, put Windows and the UFS driver on it, then add the other drivers. All scripts are in [`windows-install`](../windows-install/README.md).

**How the UFS driver gets in.** You cannot install KlimtUfs by double-clicking it: without it Windows does not see the phone's storage at all. The USB stick made in step 4 handles it in three places:

1. in the WinPE on the stick, so that the installer sees the storage;
2. in the new Windows, right after its files are copied;
3. in step 5, where Microsoft's `storufs` is taken off the list of candidates, so that Windows does not replace KlimtUfs with it.

### Before you start

- **Step 2 rewrites the partition table. If that goes wrong the phone may not start, and there is no known public tool to recover this chip.** Copy everything you need to another device first.
- The scripts are made for the 256 GB model with the SK hynix `HN8T171EJKX151` chip, firmware OS2.0.201.0 and 96 GiB for Windows. **For anything else, stop here** and read [Other storage sizes](../windows-install/README.md#other-storage-sizes).
- Phone: unlocked, rooted, USB debugging on, about 110 GB free, battery above 50 %.
- PC: Windows with `adb` and `fastboot` in the PATH, the EWDK ISO mounted, and Ubuntu (WSL is fine).
- A Windows 11 ARM64 ISO and an empty FAT32 USB stick (16 or 32 GB).
- The UEFI image from the [main README](../README.md).

Run the `.ps1` files in PowerShell. If it refuses, start it with `powershell -ExecutionPolicy Bypass`.

### 1. Build

In Ubuntu, in `windows-install/android`: `bash build_android_tools.sh`

In the EWDK window, after creating the certificate (see [Build](#build)):

| Folder | Run |
|---|---|
| `windows\KlimtUfs` | `build_klimtufs_v0_7.cmd` |
| `windows\KlimtTouch` | `build_touch_v0_2r.cmd` |
| `windows\KlimtXhci` | `build_klimtxhci_v0_4.cmd` |
| `windows\KlimtUsbC` | `build_klimtusbc_v0_3.cmd` |
| `windows\KlimtCpuFreq` | `build_klimtcpufreq_v0_1.cmd` |

Each one must end with `BUILD OK`.

### 2. Make the Windows partitions

Phone running Android and connected by USB, PowerShell in `windows-install\android`. Run one line at a time, and go on only if you see the result in the last column.

| Command | What it does | Must end with |
|---|---|---|
| `.\klimt_dual_preflight_v0_3.ps1` | Only checks, and saves a plan and a backup of the partition table | `PREFLIGHT: PASS` |
| `.\klimt_dual_apply_v0_3.ps1 -Step Shrink -Plan <plan>` | Makes Android's data partition smaller; your data stays. The screen goes black meanwhile. Type `SHRINK` to confirm | `SHRINK: OK` |
| `.\klimt_dual_apply_v0_3.ps1 -Step Gpt -Plan <plan>` | Writes the new partition table. Type `WRITE GPT` to confirm | `GPT: OK` |
| `.\klimt_dual_apply_v0_3.ps1 -Step Check -Plan <plan>` | Only checks | `CHECK: OK` |
| `.\klimt_diskguid_v0_1.ps1` | Gives the disk an ID. Type `SET GUID` to confirm | `DISKGUID: OK` |
| `.\klimt_wrcheck_v0_2.ps1 -Step Before` | Only reads; prints the hashes for step 3 | `WRCHECK: BEFORE saved` |

`<plan>` is the folder the first command saved: `klimt_preflight\<time>\klimt_preflight`. After `Shrink` and `Gpt`, answer `Y` to reboot and wait until Android is back. **If a message says `Do NOT reboot`, leave the phone on.**

You now have three new partitions: `klimt_esp` (512 MiB, boot files), `klimt_msr` (16 MiB) and `klimt_win` (96 GiB, Windows).

To undo it, run `klimt_dual_apply_v0_3.ps1` with `-Step Rollback` **before** `klimt_diskguid_v0_1.ps1`, while Android still starts. Android's data partition stays small. Once the disk has its ID, Rollback refuses and writes nothing.

### 3. Tell the installer which phone is yours

Open `windows-install\klimt_dattr\klimt_dattr_v0_6.c`, find the three lines marked `PUT YOUR VALUE HERE`, and replace the zeros with the hashes of `gpt-primary`, `gpt-backup` and `flashinfo` from the last command. Then run `build_klimt_dattr_v0_6.cmd` in the EWDK window.

The installer compares these before it writes. If they do not match, it stops.

### 4. Install Windows

PowerShell **as administrator** in `windows-install\pe`, stick plugged into the PC (here as `D:`):

```powershell
.\klimt_pe_build_v0_31.ps1 -Iso C:\path\to\windows11_arm64.iso -Usb D -Mode Install -WorkDir C:\klimt_work
```

- If the ISO holds several editions, the script lists them and stops. Run it again with `-Index <number>`.
- `-WorkDir` needs 25 GB of free space.
- It must end with `klimt WinPE stick BUILD OK`.

Back up the phone's original `boot` partition while Android is running. The first command shows the slot Android uses, `_a` or `_b`; the rest of this guide uses `boot_a`, so change the letter if yours is `_b`:

```powershell
adb shell getprop ro.boot.slot_suffix
adb shell "su -c 'dd if=/dev/block/by-name/boot_a of=/sdcard/boot_stock.img'"
adb pull /sdcard/boot_stock.img
```

Check that `boot_stock.img` is on the PC and is 64 MiB, and keep it: it is your way back to Android. Then flash the UEFI over it, in fastboot mode:

```powershell
fastboot flash boot_a klimt-pimp-boot.img
```

**Do not switch the phone to the other slot** (`fastboot set_active`). Parts it needs can be missing there, and then the phone does not start. [Using both slots](#optional-using-both-slots) shows how to check and complete it.

Plug the stick into the phone and start it. The stick boots by itself, formats `klimt_esp` and `klimt_win`, copies Windows, adds KlimtUfs and writes the boot files. This takes 10 to 30 minutes. **Do not hold the power button**; the phone switches itself off.

Put the stick back into the PC and open `pe_install.txt`. It must say `RESULT INSTALL: DONE`. **Do not start Windows yet.**

### 5. Add the drivers before the first start

Same stick, same PowerShell window:

```powershell
.\klimt_pe_build_v0_31.ps1 -Iso C:\path\to\windows11_arm64.iso -Usb D -Mode Fix `
    -Drivers ..\..\windows\KlimtTouch\package-v0_2r `
    -Xhci ..\..\windows\KlimtXhci\package-klimtxhci-v0_4 `
    -UsbC ..\..\windows\KlimtUsbC\package-klimtusbc-v0_3 `
    -CpuFreq ..\..\windows\KlimtCpuFreq\package-klimtcpufreq-v0_1
```

Start the phone from the stick again and wait until it switches itself off. `pe_fix.txt` on the stick must say `RESULT FIX: DONE`.

If you skip this step, Windows changes to Microsoft's UFS driver and stops with `0x7B INACCESSIBLE_BOOT_DEVICE`. Running Fix afterwards repairs that; it formats nothing and can be repeated.

### 6. First start

Remove the stick and start the phone. The UEFI starts Windows from the phone's storage.

Once Windows has started, run step 5 again with `-HidePartitions` added. It removes the drive letters of the Android partitions. **If Windows offers to format one of them, cancel.**

### 7. The remaining drivers

Build KlimtSptFix, KlimtBtn, KlimtBat and KlimtAudio, copy their `package-…` folders to the phone, and run each `install_….cmd` as administrator. Start with KlimtSptFix, which stops the random reboots. `status_….cmd` shows a driver's state, `uninstall_….cmd` removes it.

The GPU driver needs a few more steps: see its [own guide](KlimtGpu/README.md#install).

### Switching between Android and Windows

In fastboot mode, flash the image of the system you want and restart:

```powershell
fastboot flash boot_a boot_stock.img         # Android
fastboot flash boot_a klimt-pimp-boot.img    # Windows
```

### Optional: using both slots

With Android in one slot and Windows in the other, you switch with one command and no flashing. This has been done on one phone only. On that phone the second slot matched the first, except that `logo_b` and `rotfw_b` were empty. A phone that has had system updates can be different, so check first.

The commands assume that Android is in slot a. If yours is in slot b, swap the letters.

**1. Compare the slots.** With Android running, in `windows-install\android`:

```powershell
.\klimt_slotcheck_v0_1.ps1
```

It only reads. The last line decides what to do:

| Result | Meaning |
|---|---|
| `SLOTCHECK: READY` | The other slot is complete. Skip step 2 |
| `SLOTCHECK: FILL` | Only `logo` and/or `rotfw` are empty. The images to flash are saved in the folder shown |
| `SLOTCHECK: STOP` | Something else differs. **Stay with one slot**, and do not copy `lk`, `tee`, `gz` or other partitions yourself |

**2. Fill the empty partitions.** In fastboot mode, flash only the images that step 1 saved:

```powershell
fastboot flash rotfw_b <folder>\rotfw_b.img
fastboot flash logo_b <folder>\logo_b.img
```

Each must end with `OKAY`. **If one fails, do not go on.** With an empty `logo_b` the phone gets a black screen and no USB, and heats up.

**3. Flash the UEFI and switch.**

```powershell
fastboot flash boot_b klimt-pimp-boot.img
fastboot set_active b
fastboot reboot
```

From then on, in fastboot mode, `fastboot set_active a` selects Android and `fastboot set_active b` selects Windows. Run `fastboot reboot` afterwards.

Each `fastboot set_active b` gives slot b seven tries. Windows never reports a successful boot the way Android does, so every start uses one up, whether it reaches Windows or not; after the seventh the phone goes back to Android on its own. `fastboot set_active b` sets it back to seven, so run it again whenever the phone starts Android when you wanted Windows.

**If slot b does not start,** hold power and volume down until the PC lists the phone under `fastboot devices` (the screen may stay black), then run `fastboot set_active a` and `fastboot reboot`. This was tried on the development phone.

### Driver settings

Most drivers have a `Mode` value under `HKLM\SYSTEM\CurrentControlSet\Services\<driver>\Parameters`, and 2 is normal operation. KlimtCpuFreq is the exception: 1 is the governor, 2 a fixed frequency. Several drivers refuse to start after repeated crashes at boot. Running the install script (or the PE stick's Fix) again resets that.

---

## 繁體中文

小米 15T Pro（`klimt`）上 Windows 11 的 ARM64 核心驅動程式。它們依賴本倉庫的 UEFI（`KlimtPkg`）：由它啟動硬體並提供 ACPI 表。

| 驅動 | 用途 | 安裝方式 |
|---|---|---|
| KlimtUfs v0.7 | 手機儲存空間（UFS）。接手 `KlimtUfsDxe` 留下的連線；只能寫入 Windows 用的分割區 | PE 隨身碟 |
| KlimtXhci v0.4 | USB 主控，取代微軟的 `usbxhci`：聯發科的主控要多填頻寬欄位，滑鼠、鍵盤和 USB 網路共享才能用 | PE 隨身碟 `-Xhci` |
| KlimtUsbC v0.3 | 依裝置插拔開關 USB 供電（VBUS） | PE 隨身碟 `-UsbC` |
| KlimtTouch v0.2r | Goodix GT9916K 觸控，10 點 | PE 隨身碟 `-Drivers` |
| KlimtCpuFreq v0.1 | Cortex-X925 調頻；沒有它時會一直停在 UEFI 設定的頻率。只適合單核映像，8 核時會讓 X925 降頻 | PE 隨身碟 `-CpuFreq` |
| KlimtSptFix v0.1 | 關閉 PMIC 的自我保護計時器。Windows 不會去重置它，手機因此會隨機重啟 | 在手機上 |
| KlimtBtn v0.1 | 音量鍵和電源鍵；連按兩下電源鍵開關手電筒 | 在手機上 |
| KlimtBat v0.1 | 電池電量與狀態，對電量計只讀不寫 | 在手機上 |
| KlimtAudio v0.1 | 喇叭（上限 -6 dBFS）與麥克風 | 在手機上 |
| KlimtCam v0.4 | 四顆相機的核心驅動：透過 IOCTL 取得 RAW 畫面。沒有附程式，Windows 目前也看不到相機 | 在手機上 |
| [KlimtGpu v0.9.1](KlimtGpu/README.md#繁體中文) | Arm Mali-G925 GPU：透過 [PanVK](PanVK/README.md#繁體中文) 提供 Vulkan、調整時脈、影片硬體解碼。不負責螢幕輸出 | 在手機上，見 [GPU 說明](KlimtGpu/README.md#安裝) |
| [KlimtModem v0.9](KlimtModem/README.md#繁體中文) | 4G 上網（以網路卡的形式出現）和收發簡訊。不能通話 | 在手機上，見 [4G 說明](KlimtModem/README.md#安裝) |

Wi-Fi 驅動放在 [MS-PL 倉庫](https://github.com/kokochicken88/Project-Windows-on-Xiaomi-15T-Pro-Dimensity-9400-MT6991-MS-PL#繁體中文)，因為它的授權不能和 GPL 合在一起。

### 限制

- **只有分割表和 `windows-install` 在 256 GB 機型上建出來的完全相同時，KlimtUfs 才會寫入。** 其他配置下磁碟是唯讀的。配置正確時，它每次啟動還會在 Windows 分割區後面沒用到的空隙寫入一個 4 KB 的測試區塊。配置常數在 `KlimtUfs_v0_7.c` 開頭。
- KlimtUsbC v0.3 是 v0.1 加上一個鎖，和使用同一個 PMIC 通道的其他驅動共用。在手機上可以使用鍵盤、滑鼠和隨身碟。
- KlimtSptFix 執行時，手機完全當掉後不會再自己重置，要長按電源鍵。
- 喇叭功放在這裡沒有 Android 那套溫度保護，不要調高 KlimtAudio 的 -6 dBFS 上限。
- 驅動是測試簽章，Windows 必須開啟測試簽章模式；PE 隨身碟會幫你打開。

### 建置

1. 掛載 [Enterprise WDK](https://learn.microsoft.com/windows-hardware/drivers/develop/using-the-enterprise-wdk) ISO（使用的版本是 10.0.28000），執行 `LaunchBuildEnv.cmd`。
2. 每台電腦做一次，建立測試憑證：`powershell -ExecutionPolicy Bypass -File new-test-cert.ps1`
3. 在 EWDK 視窗進入驅動的資料夾，執行 `build_….cmd`。簽好的檔案在 `package-…`。

KlimtBat 和 KlimtAudio 會另外從你的 EWDK 複製 ARM64 版 `devcon.exe` 到套件裡。它是微軟的檔案，請不要再散布。

### 安裝步驟

從只有 Android 的手機到能用的 Windows，完整流程如下：先切出 Windows 分割區，再裝上 Windows 和 UFS 驅動，最後加入其他驅動。腳本都在 [`windows-install`](../windows-install/README.md)。

**UFS 驅動是怎麼裝進去的？** KlimtUfs 不能點兩下安裝，因為沒有它，Windows 根本看不到手機的儲存空間。步驟 4 做的隨身碟會在三個地方處理：

1. 放進隨身碟上的 WinPE，安裝程式才看得到儲存空間；
2. 複製完 Windows 檔案後，馬上裝進新的 Windows；
3. 在步驟 5 把微軟的 `storufs` 從候選驅動中移除，避免 Windows 用它換掉 KlimtUfs。

#### 開始之前

- **步驟 2 會改寫分割表。出錯的話手機可能無法開機，目前沒有已知的公開工具能救回這顆晶片。** 先把需要的資料備份到別的裝置。
- 腳本是為這個配置寫的：使用 SK hynix `HN8T171EJKX151` 的 256 GB 機型、OS2.0.201.0 韌體、分 96 GiB 給 Windows。**不是這個配置就先停下來**，看[其他容量](../windows-install/README.md#其他容量)。
- 手機：已解鎖、已 root、開啟 USB 偵錯、約 110 GB 可用空間、電量 50 % 以上。
- 電腦：Windows，`adb` 和 `fastboot` 在 PATH 裡，已掛載 EWDK ISO，另外要有 Ubuntu（WSL 可以）。
- Windows 11 ARM64 ISO，以及一支空的 FAT32 隨身碟（16 或 32 GB）。
- 依[主 README](../README.md) 建好的 UEFI 映像。

`.ps1` 檔在 PowerShell 執行。如果不讓你執行，用 `powershell -ExecutionPolicy Bypass` 開啟它。

#### 1. 建置

在 Ubuntu 進入 `windows-install/android`，執行 `bash build_android_tools.sh`。

在 EWDK 視窗，先建立憑證（見[建置](#建置)），再執行：

| 資料夾 | 執行 |
|---|---|
| `windows\KlimtUfs` | `build_klimtufs_v0_7.cmd` |
| `windows\KlimtTouch` | `build_touch_v0_2r.cmd` |
| `windows\KlimtXhci` | `build_klimtxhci_v0_4.cmd` |
| `windows\KlimtUsbC` | `build_klimtusbc_v0_3.cmd` |
| `windows\KlimtCpuFreq` | `build_klimtcpufreq_v0_1.cmd` |

每一個最後都要出現 `BUILD OK`。

#### 2. 切出 Windows 分割區

手機開著 Android 並用 USB 接電腦，PowerShell 進入 `windows-install\android`。一次執行一行，看到最後一欄的結果才能繼續。

| 指令 | 做什麼 | 最後要出現 |
|---|---|---|
| `.\klimt_dual_preflight_v0_3.ps1` | 只檢查，並存下計畫和分割表備份 | `PREFLIGHT: PASS` |
| `.\klimt_dual_apply_v0_3.ps1 -Step Shrink -Plan <計畫>` | 縮小 Android 的資料分割區，資料會保留。過程中螢幕是黑的。輸入 `SHRINK` 確認 | `SHRINK: OK` |
| `.\klimt_dual_apply_v0_3.ps1 -Step Gpt -Plan <計畫>` | 寫入新分割表。輸入 `WRITE GPT` 確認 | `GPT: OK` |
| `.\klimt_dual_apply_v0_3.ps1 -Step Check -Plan <計畫>` | 只檢查 | `CHECK: OK` |
| `.\klimt_diskguid_v0_1.ps1` | 給磁碟一個識別碼。輸入 `SET GUID` 確認 | `DISKGUID: OK` |
| `.\klimt_wrcheck_v0_2.ps1 -Step Before` | 只讀取，印出步驟 3 要用的雜湊 | `WRCHECK: BEFORE saved` |

`<計畫>` 是第一個指令存下的資料夾：`klimt_preflight\<時間>\klimt_preflight`。`Shrink` 和 `Gpt` 做完後，輸入 `Y` 重開機，等 Android 回來再繼續。**如果訊息寫 `Do NOT reboot`，就讓手機開著，不要重開。**

這樣會多出三個分割區：`klimt_esp`（512 MiB，開機檔）、`klimt_msr`（16 MiB）、`klimt_win`（96 GiB，Windows）。

要還原的話，在執行 `klimt_diskguid_v0_1.ps1` **之前**、Android 還能開機時，用 `klimt_dual_apply_v0_3.ps1` 的 `-Step Rollback`。Android 的資料分割區不會變回原本大小。磁碟有了識別碼之後，Rollback 會拒絕執行，不會寫入任何東西。

#### 3. 填入你手機的雜湊

打開 `windows-install\klimt_dattr\klimt_dattr_v0_6.c`，找到標著 `PUT YOUR VALUE HERE` 的三行，把裡面的 0 換成上一個指令印出的 `gpt-primary`、`gpt-backup`、`flashinfo` 雜湊。然後在 EWDK 視窗執行 `build_klimt_dattr_v0_6.cmd`。

安裝程式寫入前會比對這些值，不符就停止。

#### 4. 灌 Windows

**以系統管理員身分**開啟 PowerShell，進入 `windows-install\pe`，隨身碟插在電腦上（這裡以 `D:` 為例）：

```powershell
.\klimt_pe_build_v0_31.ps1 -Iso C:\path\to\windows11_arm64.iso -Usb D -Mode Install -WorkDir C:\klimt_work
```

- ISO 裡如果有好幾個版本，腳本會列出來並停下。加上 `-Index <編號>` 再執行一次。
- `-WorkDir` 需要 25 GB 可用空間。
- 最後要出現 `klimt WinPE stick BUILD OK`。

趁手機還開著 Android，先備份原廠的 `boot` 分割區。第一個指令會顯示 Android 用的槽，`_a` 或 `_b`；以下都以 `boot_a` 為例，如果你的是 `_b` 就改掉字母：

```powershell
adb shell getprop ro.boot.slot_suffix
adb shell "su -c 'dd if=/dev/block/by-name/boot_a of=/sdcard/boot_stock.img'"
adb pull /sdcard/boot_stock.img
```

確認電腦上有 `boot_stock.img`，大小是 64 MiB，並把它收好：之後要靠它回到 Android。接著進入 fastboot 模式，把 UEFI 刷上去：

```powershell
fastboot flash boot_a klimt-pimp-boot.img
```

**不要切換到另一個槽**（`fastboot set_active`）。那個槽可能缺東西，切過去手機會開不了機。檢查和補齊的方法見[使用兩個槽](#選用使用兩個槽)。

把隨身碟插到手機上再開機。它會自動從隨身碟啟動、格式化 `klimt_esp` 和 `klimt_win`、複製 Windows、裝入 KlimtUfs，並寫入開機檔，約需 10～30 分鐘。**過程中不要長按電源鍵**，手機會自己關機。

把隨身碟插回電腦，打開 `pe_install.txt`，裡面要有 `RESULT INSTALL: DONE`。**先不要啟動 Windows。**

#### 5. 第一次啟動前加入驅動

用同一支隨身碟、同一個 PowerShell 視窗：

```powershell
.\klimt_pe_build_v0_31.ps1 -Iso C:\path\to\windows11_arm64.iso -Usb D -Mode Fix `
    -Drivers ..\..\windows\KlimtTouch\package-v0_2r `
    -Xhci ..\..\windows\KlimtXhci\package-klimtxhci-v0_4 `
    -UsbC ..\..\windows\KlimtUsbC\package-klimtusbc-v0_3 `
    -CpuFreq ..\..\windows\KlimtCpuFreq\package-klimtcpufreq-v0_1
```

手機再從隨身碟啟動一次，等它自己關機。隨身碟上的 `pe_fix.txt` 要有 `RESULT FIX: DONE`。

跳過這一步的話，Windows 會換成微軟的 UFS 驅動，然後停在 `0x7B INACCESSIBLE_BOOT_DEVICE`。事後再跑 Fix 可以修好；它不會格式化任何東西，可以重複執行。

#### 6. 第一次啟動

拔掉隨身碟再開機，UEFI 會從手機儲存空間啟動 Windows。

Windows 啟動過之後，把步驟 5 的指令加上 `-HidePartitions` 再做一次，它會移除 Android 分割區的磁碟機代號。**如果 Windows 問你要不要格式化其中一個，請按取消。**

#### 7. 其餘驅動

建置 KlimtSptFix、KlimtBtn、KlimtBat、KlimtAudio，把各自的 `package-…` 資料夾複製到手機，以系統管理員身分執行 `install_….cmd`。先裝 KlimtSptFix，它能解決隨機重啟。`status_….cmd` 顯示狀態，`uninstall_….cmd` 移除驅動。

GPU 驅動要多做幾個步驟，見 [GPU 說明](KlimtGpu/README.md#安裝)。

#### 切換 Android 和 Windows

在 fastboot 模式刷入要用的那個系統的映像，再重新開機：

```powershell
fastboot flash boot_a boot_stock.img         # Android
fastboot flash boot_a klimt-pimp-boot.img    # Windows
```

#### 選用：使用兩個槽

Android 和 Windows 各放一個槽，之後一行指令就能切換，不用重刷。這個做法只在一支手機上做過：那支手機的兩個槽內容一致，只有 `logo_b` 和 `rotfw_b` 是空的。更新過系統的手機可能不同，所以要先檢查。

以下假設 Android 在 a 槽；如果你的在 b 槽，就把字母對調。

**1. 比對兩個槽。** 手機開著 Android，在 `windows-install\android` 執行：

```powershell
.\klimt_slotcheck_v0_1.ps1
```

它只讀取，不會改手機。看最後一行決定怎麼做：

| 結果 | 意思 |
|---|---|
| `SLOTCHECK: READY` | 另一個槽是完整的，跳過步驟 2 |
| `SLOTCHECK: FILL` | 只有 `logo` 或 `rotfw` 是空的。要刷的映像已存到畫面顯示的資料夾 |
| `SLOTCHECK: STOP` | 還有其他差異。**繼續用單槽**，不要自己複製 `lk`、`tee`、`gz` 或其他分割區 |

**2. 補上空的分割區。** 進入 fastboot 模式，只刷步驟 1 存下的映像：

```powershell
fastboot flash rotfw_b <資料夾>\rotfw_b.img
fastboot flash logo_b <資料夾>\logo_b.img
```

每一行最後都要是 `OKAY`。**有一個失敗就不要繼續。** `logo_b` 是空的時候，手機會黑屏、USB 沒反應，而且會發熱。

**3. 刷 UEFI 並切換。**

```powershell
fastboot flash boot_b klimt-pimp-boot.img
fastboot set_active b
fastboot reboot
```

之後在 fastboot 模式下，`fastboot set_active a` 選 Android，`fastboot set_active b` 選 Windows，再執行 `fastboot reboot`。

每次 `fastboot set_active b` 會給 slot b 七次機會。Windows 不會像 Android 那樣回報開機成功，所以不管有沒有進到 Windows，每開一次就少一次；第七次之後手機會自己回到 Android。`fastboot set_active b` 會重設成七次，所以只要哪次開成了 Android、而你要的是 Windows，再執行一次就好。

**如果 b 槽開不起來，** 長按電源鍵和音量下鍵，直到電腦的 `fastboot devices` 列出手機（螢幕可能一直是黑的），再執行 `fastboot set_active a` 和 `fastboot reboot`。這在開發用的手機上試過。

#### 驅動設定

多數驅動在 `HKLM\SYSTEM\CurrentControlSet\Services\<驅動>\Parameters` 有 `Mode` 值，2 是正常運作。KlimtCpuFreq 例外：1 是自動調頻，2 是固定頻率。有幾支在開機連續當掉幾次後會拒絕啟動，重跑一次安裝腳本（或 PE 隨身碟的 Fix）就會重設。
