# PanVK for Windows

Mesa's Vulkan driver for Arm Mali GPUs, ported to Windows on ARM64 and the [KlimtGpu](../KlimtGpu/README.md) kernel driver. How to build and install it is in the [GPU guide](../KlimtGpu/README.md#install).

[繁體中文](#繁體中文)

| Folder | Content |
|---|---|
| `patches` | Changes to Mesa 26.3.1. The build script downloads Mesa and applies them |
| `kgdrm` | Small library that answers the calls Mesa would make to Linux' `panthor` driver, using Windows' own graphics interface (D3DKMT) and KlimtGpu. Also shows finished frames in the window |
| `compat` | Linux headers that Mesa includes, reduced to what this port needs |
| `scripts`, `build_panvk_win_v0_16.cmd` | Build, install, test and uninstall |
| `vktest` | Vulkan test program that needs no loader |
| `tests` | Tests of `kgdrm` against a simulated Windows graphics kernel |

Environment variables, for troubleshooting:

| Variable | Effect |
|---|---|
| `KGDRM_PRESENT_THREAD=0` | The program's own thread shows the frames |
| `KGDRM_GPUWAIT=0` | Wait on the CPU before every submission |
| `KGDRM_POLL=1` | Use a timer instead of events |
| `KGDRM_MULTI=0` | Submit every queue on its own |
| `KGDRM_COPY_THREADS=1` | Copy frames with one CPU core instead of four |
| `KGDRM_INSTANCE=0`, `1` or `2` | How draws with a first instance are set up: Mesa's way, short code, or by the hardware. The install script tests them on the phone and picks one |
| `KGDRM_HEAP_CHUNKS=<n>` | Size of the geometry buffer, in blocks of 2 MB |
| `KGDRM_LOG=<prefix>` | Write every submission to a log file |

## License

Everything in this folder is under the MIT license, the same as Mesa: [`LICENSES/MIT.txt`](../../LICENSES/MIT.txt). The build downloads Mesa (MIT) and the Khronos Vulkan loader and tools (Apache-2.0). If you pass on the built files, include their license texts.

---

## 繁體中文

Mesa 的 Arm Mali Vulkan 驅動，移植到 Windows ARM64，搭配 [KlimtGpu](../KlimtGpu/README.md#繁體中文) 核心驅動使用。建置和安裝方法在 [GPU 說明](../KlimtGpu/README.md#安裝)。

| 資料夾 | 內容 |
|---|---|
| `patches` | 對 Mesa 26.3.1 的修改；建置腳本會下載 Mesa 並套用 |
| `kgdrm` | 小型函式庫。Mesa 原本要對 Linux 的 `panthor` 驅動做的呼叫，由它用 Windows 的圖形介面（D3DKMT）和 KlimtGpu 來回應；也負責把畫好的畫面顯示到視窗 |
| `compat` | Mesa 會用到的 Linux 標頭檔，只留下這個移植需要的部分 |
| `scripts`、`build_panvk_win_v0_16.cmd` | 建置、安裝、測試、移除 |
| `vktest` | 不需要 loader 的 Vulkan 測試程式 |
| `tests` | 用模擬的 Windows 圖形核心測試 `kgdrm` |

排除問題用的環境變數：

| 變數 | 作用 |
|---|---|
| `KGDRM_PRESENT_THREAD=0` | 由程式自己的執行緒顯示畫面 |
| `KGDRM_GPUWAIT=0` | 每次送出工作前先在 CPU 等 |
| `KGDRM_POLL=1` | 用計時器代替事件 |
| `KGDRM_MULTI=0` | 每個佇列分開送出 |
| `KGDRM_COPY_THREADS=1` | 只用一個 CPU 核心搬畫面，不用四個 |
| `KGDRM_INSTANCE=0`、`1` 或 `2` | 帶有 first instance 的繪圖怎麼設定：Mesa 原本的作法、短程式，或交給硬體。安裝腳本會在手機上測試並選一種 |
| `KGDRM_HEAP_CHUNKS=<n>` | 幾何緩衝區的大小，每塊 2 MB |
| `KGDRM_LOG=<前綴>` | 把每次送出的工作寫進紀錄檔 |

### 授權

這個資料夾全部是 MIT 授權，和 Mesa 相同：[`LICENSES/MIT.txt`](../../LICENSES/MIT.txt)。建置時會下載 Mesa（MIT）以及 Khronos 的 Vulkan loader 和工具（Apache-2.0）。如果要散布建置出來的檔案，請附上它們的授權文字。
