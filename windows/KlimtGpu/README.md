# GPU driver

Windows driver for the Arm Mali-G925 (Immortalis, 12 cores) in the Xiaomi 15T Pro. It gives Windows programs Vulkan and, as an option, the phone's hardware video decoder.

[繁體中文](#繁體中文)

| Part | Folder | License |
|---|---|---|
| Kernel driver KlimtGpu v0.9.1 and its tools | this folder | GPL-2.0-only |
| Vulkan driver v0.16: Mesa's PanVK, ported to Windows | [`windows/PanVK`](../PanVK/README.md) | MIT |
| Start-up of the video decoder in UEFI, optional | `KlimtPkg/Drivers/KlimtVcpDxe` | GPL-2.0-only |

**Runs on the phone,** with vulkaninfo, vkcube and Minecraft 26.4 (Java) on its Vulkan renderer. At a render distance of 32 chunks, Minecraft ran at 30 to 120 frames per second, about 55 on average. That was with a UEFI that also switches the memory to full speed; the one in this repository does not do that yet, so expect less. In Windows the video decoder ran 8K VP9, AV1 and HEVC at 61 to 75 frames per second in its own compressed format, and at 20 to 44 as plain pictures. Every compared picture was correct.

## Limits

- Vulkan only. There is no Direct3D and no OpenGL, so the CPU still draws the Windows desktop. The screen stays on Microsoft's basic display driver.
- Programs must be ARM64. An x64 program, such as an x64 Java, cannot load this Vulkan driver.
- Browsers and video players do not use the video decoder yet. Only `klimtvdec_test` does.
- One program at a time can use the video decoder, and the picture size must not change during a video. If the decoder's firmware crashes, restart the phone; the GPU is not affected.
- PanVK reports `fillModeNonSolid` because Minecraft asks for it, but draws lines and points as filled triangles.
- The phone has no fan. The driver chooses 962 MHz by itself and slows down from 95 °C, so the phone gets hot in games. `gpufreq_klimtgpu_v0_9_1.cmd` sets a lower clock. At 1612 MHz it draws about 16 W by the chip's own estimate.

## Install

You need the UEFI from this repository and the test certificate from [`windows/README.md`](../README.md#build). Windows must already run on the phone.

**1. Get the GPU firmware from your phone.** It belongs to Arm and is not in this repository. With Android running:

```powershell
adb shell "su -c 'cp /vendor/firmware/mali_csffw.bin /sdcard/'"
adb pull /sdcard/mali_csffw.bin
```

**2. Build the kernel driver.** Copy `mali_csffw.bin` into `windows\KlimtGpu` and run `build_klimtgpu_v0_9_1.cmd` there in the EWDK window. It must end with `BUILD OK`.

**3. Put the firmware where the UEFI finds it.** Copy `mali_csffw.bin` to the phone. In Windows on the phone, in a command prompt opened as administrator:

```bat
mountvol S: /S
mkdir S:\klimt\gpu
copy mali_csffw.bin S:\klimt\gpu\
mountvol S: /D
```

Restart the phone. At every start the UEFI runs a short GPU test with this file, and Windows only sees the GPU if the test passes.

**4. Install the kernel driver.** Copy `package-klimtgpu-v0_9_1` to the phone and double-click `install_klimtgpu_v0_9_1.cmd`. When it updates a driver that is running, it restarts Windows and continues after you log on. Afterwards `klimtgpu_status.txt` must contain `GPU runtime UP`.

**5. Build and install Vulkan.** On a PC with Ubuntu 24.04 in WSL and the EWDK mounted as `E:`, double-click `windows\PanVK\build_panvk_win_v0_16.cmd`. It downloads Mesa and the compiler; the first build takes a while. Copy the new folder `panvk-klimtgpu-win-v0_16` to the phone and double-click `install_panvk_v0_16.cmd`. `test_panvk_v0_16.cmd` then runs vulkaninfo and vkcube.

**6. Video decoder, only if you want to try it.** Build the UEFI again with `VIDEO=1` in front of the command and flash it as before:

```bash
VIDEO=1 EDK2=/path/to/edk2 bash tools/build-klimt.sh
```

It reserves 128 MB of RAM. In Windows, start `video_klimtgpu_v0_9_1.cmd`. Choice 2 decodes four short clips and compares every picture. Choice 6 plays an `.ivf` file; `ffmpeg -i video.webm -c copy -an video.ivf` makes one from a VP9 or AV1 video. The 8K clips for choices 3 to 5 are not included.

**If Windows hangs with the driver installed,** put an empty file `\klimt\gpu\nowddm` on a USB stick and start the phone with it. The UEFI then hides the GPU, and you can run `uninstall_klimtgpu_v0_9_1.cmd`.

## Settings

| Script | Use |
|---|---|
| `gpufreq_klimtgpu_v0_9_1.cmd` | Show, watch or set the GPU clock. Choice 9 switches the GPU caches off, if the picture is wrong |
| `mode_klimtgpu_v0_9_1.cmd 0`, `1` or `2` | 0 = do not touch the GPU, 1 = one test and off again, 2 = normal operation |
| `status_klimtgpu_v0_9_1.cmd` | Collect the driver's state in `klimtgpu_status.txt` |

The install scripts also change these Windows settings:

- **KlimtGpu:** `GraphicsDrivers\DisableAutoAcpiPostDeivce` = 1 (Windows spells it like that), so that the GPU does not become the boot display. A graphics trace of the last four starts. A short press on the power button shuts Windows down.
- **PanVK:** registers the Vulkan driver, and copies `vulkan-1.dll` to `System32` if there is none. Crash dumps of the test programs and of Java go to `C:\KlimtGpu\dumps`, and a performance log of every Vulkan program with a window to `C:\KlimtGpu\perf`. Delete `on.txt` there to stop the log.

---

## 繁體中文

小米 15T Pro 的 Arm Mali-G925（Immortalis，12 核）Windows 驅動。它讓 Windows 程式可以用 Vulkan，也可以選擇啟用手機的影片硬體解碼器。

| 部分 | 資料夾 | 授權 |
|---|---|---|
| 核心驅動 KlimtGpu v0.9.1 與工具 | 這個資料夾 | GPL-2.0-only |
| Vulkan 驅動 v0.16：移植到 Windows 的 Mesa PanVK | [`windows/PanVK`](../PanVK/README.md#繁體中文) | MIT |
| 在 UEFI 啟動影片解碼器，選用 | `KlimtPkg/Drivers/KlimtVcpDxe` | GPL-2.0-only |

**可以在手機上使用，** 跑過 vulkaninfo、vkcube，以及用 Vulkan 算繪的 Minecraft 26.4（Java 版）。顯示距離 32 區塊時，Minecraft 每秒 30～120 張，平均約 55 張。這是搭配會把記憶體切到全速的 UEFI 測到的；本倉庫的 UEFI 還沒有這個功能，幀數會比較低。影片解碼器在 Windows 裡跑 8K 的 VP9、AV1、HEVC：輸出解碼器自己的壓縮格式時每秒 61～75 張，輸出一般畫面時每秒 20～44 張，比對過的畫面全部正確。

### 限制

- 只有 Vulkan，沒有 Direct3D 和 OpenGL，所以 Windows 桌面仍由 CPU 繪製，螢幕也仍由微軟的基本顯示驅動負責。
- 程式必須是 ARM64。x64 程式（例如 x64 版 Java）載入不了這支 Vulkan 驅動。
- 瀏覽器和播放器目前都不會用到影片解碼器，只有附的 `klimtvdec_test` 會用。
- 影片解碼器一次只能給一個程式用，影片中途也不能改變解析度。解碼器的韌體如果當掉，要重開手機；GPU 不受影響。
- Minecraft 會檢查 `fillModeNonSolid`，所以 PanVK 回報支援，但線和點其實會畫成填滿的三角形。
- 手機沒有風扇。驅動自己會選 962 MHz，從 95 °C 開始降速，所以玩遊戲時手機會很燙；可以用 `gpufreq_klimtgpu_v0_9_1.cmd` 設低一點的時脈。依晶片自己的估計，1612 MHz 約耗電 16 W。

### 安裝

需要本倉庫的 UEFI，以及 [`windows/README.md`](../README.md#建置) 裡的測試憑證。手機上要已經裝好 Windows。

**1. 從手機取得 GPU 韌體。** 它是 Arm 的，這裡不提供。手機開著 Android 時執行：

```powershell
adb shell "su -c 'cp /vendor/firmware/mali_csffw.bin /sdcard/'"
adb pull /sdcard/mali_csffw.bin
```

**2. 建置核心驅動。** 把 `mali_csffw.bin` 放進 `windows\KlimtGpu`，在 EWDK 視窗進入該資料夾執行 `build_klimtgpu_v0_9_1.cmd`，最後要出現 `BUILD OK`。

**3. 把韌體放到 UEFI 找得到的地方。** 把 `mali_csffw.bin` 複製到手機。在手機的 Windows 裡，以系統管理員身分開啟命令提示字元，執行：

```bat
mountvol S: /S
mkdir S:\klimt\gpu
copy mali_csffw.bin S:\klimt\gpu\
mountvol S: /D
```

然後重開手機。UEFI 每次開機都會用這個檔案做一次簡短的 GPU 測試，通過了 Windows 才看得到 GPU。

**4. 安裝核心驅動。** 把 `package-klimtgpu-v0_9_1` 複製到手機，雙擊 `install_klimtgpu_v0_9_1.cmd`。如果是更新執行中的驅動，它會重開 Windows，登入後自動繼續。完成後 `klimtgpu_status.txt` 裡要有 `GPU runtime UP`。

**5. 建置並安裝 Vulkan。** 在裝有 WSL Ubuntu 24.04、並把 EWDK 掛載在 `E:` 的電腦上，雙擊 `windows\PanVK\build_panvk_win_v0_16.cmd`。它會下載 Mesa 和編譯器，第一次建置要等一段時間。把產生的 `panvk-klimtgpu-win-v0_16` 資料夾複製到手機，雙擊 `install_panvk_v0_16.cmd`。之後可以用 `test_panvk_v0_16.cmd` 跑 vulkaninfo 和 vkcube。

**6. 影片解碼器，想試的人再做。** 在建置 UEFI 的指令前面加上 `VIDEO=1`，再照原本的方式刷入：

```bash
VIDEO=1 EDK2=/path/to/edk2 bash tools/build-klimt.sh
```

它會保留 128 MB 記憶體。在 Windows 執行 `video_klimtgpu_v0_9_1.cmd`：選項 2 會解四段短片並比對每一張畫面；選項 6 播放 `.ivf` 檔，VP9 或 AV1 影片可以用 `ffmpeg -i video.webm -c copy -an video.ivf` 轉成這種格式。選項 3 到 5 用的 8K 片段沒有附在這裡。

**如果裝了驅動後 Windows 卡住，** 在隨身碟放一個空檔案 `\klimt\gpu\nowddm`，插著它開機。UEFI 會把 GPU 藏起來，這時就能執行 `uninstall_klimtgpu_v0_9_1.cmd` 移除驅動。

### 設定

| 腳本 | 用途 |
|---|---|
| `gpufreq_klimtgpu_v0_9_1.cmd` | 查看、監看或設定 GPU 時脈。畫面不正常時，可以用選項 9 關掉 GPU 快取 |
| `mode_klimtgpu_v0_9_1.cmd 0`、`1` 或 `2` | 0＝完全不碰 GPU，1＝測試一次就關掉，2＝正常運作 |
| `status_klimtgpu_v0_9_1.cmd` | 把驅動狀態收集到 `klimtgpu_status.txt` |

安裝腳本還會改這些 Windows 設定：

- **KlimtGpu：** 把 `GraphicsDrivers\DisableAutoAcpiPostDeivce` 設為 1（Windows 自己就是這樣拼的），避免 GPU 被當成開機顯示裝置；記錄最近四次開機的圖形追蹤；短按電源鍵改成關機。
- **PanVK：** 登記 Vulkan 驅動；`System32` 裡沒有 `vulkan-1.dll` 時會放一個進去。測試程式和 Java 的當機紀錄存到 `C:\KlimtGpu\dumps`，有視窗的 Vulkan 程式會把效能紀錄存到 `C:\KlimtGpu\perf`，刪掉那裡的 `on.txt` 就會停止記錄。
