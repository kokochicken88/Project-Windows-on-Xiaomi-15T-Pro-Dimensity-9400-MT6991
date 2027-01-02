# ApBridgeDxe

Lets Windows on ARM start all CPU cores on firmware that loses the PSCI `context_id`. It is a normal EDK II driver and is not tied to one Windows version. Only tested on the Xiaomi 15T Pro; other phones are not guaranteed to work.

[繁體中文](#繁體中文)

## The problem

Windows starts a core with PSCI `CPU_ON` and passes the address of a per-core data block as `context_id`. PSCI says that this value has to arrive in `x0`. On some phones the hypervisor of the vendor (here MediaTek's GenieZone) starts the core with `x0` = 0. Windows then stops with `HAL_INITIALIZATION_FAILED` (0x5C).

## How it works

1. UEFI allocates one page per core and publishes the addresses in the MADT (`GICC.ParkedAddress`). The FADT still says PSCI. Windows uses these pages as the per-core data blocks, so UEFI knows in advance which value belongs in `x0`.
2. The last core in the MADT is not needed at first. It waits for Windows to write a start address into one of the pages.
3. It follows the first instructions at that address and replaces one 8-byte pointer in the start page that Windows has built in RAM. Then it powers itself off, and Windows starts it like the others.
4. Every starting core now passes through this driver first: it looks up its own page by MPIDR, sets `x0` and continues with the original Windows code.

No file of Windows is changed, no kernel code is patched, and no version or signature is looked for. If the start code has an unknown shape, a fallback replaces the first 16 bytes of the start page for each core instead.

Before Windows starts, `Prepare()` starts and stops every core and runs the whole hand-over against a start page of its own. Only cores that end up with the right `x0` are enabled in the MADT. If anything goes wrong, Windows gets one core.

## Using it on another platform

- Add the driver to your DSC and FDF.
- Describe all cores in the MADT, boot core first. Mark only the boot core Enabled and the others Online Capable. The FADT has to declare PSCI.
- Install the ACPI tables before calling `Prepare()` from `Protocol/ApBridge.h`, right before the boot loader starts.
- `AP_BRIDGE_BASE_HINT` (optional): where to put the block of 37 pages. It has to be below 4 GB.
- `AP_BRIDGE_POLL_US` and `AP_BRIDGE_REST_US`: how often PSCI is asked whether a core is off, and how long a core rests before it is started again. The MT6991 left cores hanging without a pause; 1000 and 20000 work there.

**Start Windows on the weakest core type.** On the MT6991 Windows stopped with 0x5C (first parameter 0x9000, second the number of the processor) at the first Cortex-A720 when the boot core was the Cortex-X925. It accepts all eight when the boot core is a Cortex-A720. Which property Windows compares is not known.

## Status

Tested on one Xiaomi 15T Pro (MT6991) with Windows 11 build 26100: all 8 cores run. Three restarts from Windows, switching the screen off and on five times, and 49 minutes of alternating load and rest on all cores ran without errors. Real sleep is not tested: the UEFI of this phone offers Windows no sleep state. Other phones, other Windows versions and Linux have not been tested on hardware.

`AP_BRIDGE_FLAG_MARKS` draws one small square per core while the system starts them. On klimt it is on when Debug Mode is on. After a warm restart, the Boot Menu shows how far the last start came.

---

## 繁體中文

讓 Windows on ARM 在會弄丟 PSCI `context_id` 的韌體上啟動全部核心。它是一般的 EDK II 驅動，不綁特定 Windows 版本。只在小米 15T Pro 上測過，其他手機不保證能用。

### 問題

Windows 用 PSCI `CPU_ON` 啟動核心，並把每顆核心專屬資料區的位址當成 `context_id` 傳過去。依 PSCI 規範，這個值要出現在 `x0`。有些手機的原廠 hypervisor（這裡是聯發科的 GenieZone）啟動核心時 `x0` 是 0，Windows 就會停在 `HAL_INITIALIZATION_FAILED`（0x5C）。

### 做法

1. UEFI 替每顆核心配一頁記憶體，把位址寫進 MADT（`GICC.ParkedAddress`），FADT 仍宣告 PSCI。Windows 會拿這些頁當每顆核心的資料區，所以 UEFI 事先就知道 `x0` 該是多少。
2. MADT 裡的最後一顆核心一開始用不到，由它等著 Windows 把啟動位址寫進其中一頁。
3. 它順著那個位址的頭幾條指令，把 Windows 在記憶體裡建立的啟動頁中一個 8-byte 指標換掉，然後自己關機，之後 Windows 會照常啟動它。
4. 之後每顆核心啟動時都先經過這支驅動：用 MPIDR 查出自己的那一頁、設好 `x0`，再接著執行 Windows 原本的程式。

不更動任何 Windows 檔案，不修改核心程式碼，也不辨認版本或特徵碼。遇到看不懂的啟動碼時，改用備援方式：逐顆替換啟動頁的前 16 bytes。

啟動 Windows 之前，`Prepare()` 會把每顆核心開關一次，並用自己的啟動頁把整套交接跑一遍。只有真的拿到正確 `x0` 的核心才會在 MADT 啟用；只要出錯，Windows 就只拿到一顆核心。

### 用在其他平台

- 把驅動加進你的 DSC 和 FDF。
- MADT 列出全部核心，開機核心排第一。只有開機核心標 Enabled，其他標 Online Capable；FADT 要宣告 PSCI。
- 先安裝 ACPI 表，再於開機載入程式啟動前呼叫 `Protocol/ApBridge.h` 的 `Prepare()`。
- `AP_BRIDGE_BASE_HINT`（選用）：37 頁記憶體要放的位置，必須在 4 GB 以下。
- `AP_BRIDGE_POLL_US`、`AP_BRIDGE_REST_US`：多久問一次 PSCI 核心關了沒，以及核心重新啟動前要休息多久。MT6991 沒有停頓時會有核心卡住，用 1000 和 20000 正常。

**請用最弱的核心類型啟動 Windows。** 在 MT6991 上，以 Cortex-X925 開機時，Windows 會在第一顆 Cortex-A720 停在 0x5C（第一個參數 0x9000，第二個是處理器編號）；以 Cortex-A720 開機則八顆都接受。Windows 比較的是哪一項特性，目前不清楚。

### 現況

只在一支小米 15T Pro（MT6991）與 Windows 11 組建 26100 上測過：8 顆核心都能運作。從 Windows 重新啟動 3 次、關閉再開啟螢幕 5 次，以及所有核心 49 分鐘的負載與休息交替測試都沒有出錯。真正的睡眠沒有測過：這支手機的 UEFI 沒有提供 Windows 睡眠狀態。其他手機、其他 Windows 版本和 Linux 都沒有實機測過。

`AP_BRIDGE_FLAG_MARKS` 會在系統啟動核心時，每顆核心畫一個小方塊；klimt 在 Debug Mode 開啟時使用。暖重啟後，Boot Menu 會顯示上次啟動走到哪一步。
