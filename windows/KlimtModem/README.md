# 4G and SMS driver

Windows driver for the cellular modem in the Xiaomi 15T Pro. Windows sees a normal network adapter and connects by itself. `klimtsms.exe` sends and receives text messages.

[繁體中文](#繁體中文)

**Runs on the phone:** web browsing over 4G, and sending and receiving text messages, with one SIM (Taiwan Mobile, APN `internet`). That SIM was limited to about 1 Mb/s, in Android too, so the full speed is not known.

## Limits

- No 5G.
- No calls. The phone registers for VoLTE, so callers may hear it ring, but you cannot answer and nothing rings in Windows. **You cannot call emergency numbers.** `ims_off_v0_9.cmd` turns the VoLTE registration off. The driver already contains the start of call support; it is not tested.
- Messages only show up in `klimtsms.exe`, not in Windows notifications.
- The SIM must not ask for a PIN.
- The APN is fixed when you build. If yours is not `internet`, change `AT_APN` in `KlimtModemCore_v0_9.c`.
- The driver checks the modem all the time instead of sleeping, so it uses some power.
- After an update of the driver, restart Windows.

## How it works

`KlimtMdProbeDxe` in the UEFI starts the modem during the Boot Menu countdown, with the radio off, and leaves it in an 80 MB block of memory. This driver goes on from there. The modem's files are only read: what it writes stays in RAM and is gone after a restart.

If the modem hangs while it starts, the phone restarts by itself after about 32 seconds and skips the modem that time.

## Install

You need the UEFI from this repository, Windows on the phone, and the test certificate from [`windows/README.md`](../README.md#build).

**1. Copy the modem files from your phone.** The modem does not start without them. With the phone in Android (root, USB debugging), run on the PC in this folder:

```powershell
powershell -ExecutionPolicy Bypass -File .\klimt_modemfiles_v0_1.ps1
```

The two copy scripts are new and have not been run on a phone yet. The first one only reads from Android; the second one only writes `\klimt\md\fs`.

Step 1 makes the folder `klimt_modemfiles`. **That folder holds your IMEI and radio calibration. Never share it.**

**2. Put them where the UEFI finds them.** Copy `klimt_modemfiles` to the phone, start Windows there and double-click `klimt_modemfiles_put_v0_1.cmd` in it. It must end with `MODEMFILES: INSTALLED`. Use only the files of this phone.

**3. Build.** In the EWDK window, run `build_klimtmodem_v0_9.cmd` in this folder.

**4. Install.** Copy `package-klimtmodem-v0_9` to the phone, double-click `install_klimtmodem_v0_9.cmd` and restart.

**5. Switch 4G on.** The radio stays off until you run `mode2_4g_on_v0_9.cmd` and restart. 4G connects about 20 seconds after the desktop appears. **This uses your data plan.** The adapter is marked as metered, but Windows may still download in the background.

| Script | Use |
|---|---|
| `mode0_modem_off_v0_9.cmd` | The driver does nothing |
| `mode1_radio_off_v0_9.cmd` | Modem on, radio off (the default) |
| `mode2_4g_on_v0_9.cmd` | 4G on |
| `ims_off_v0_9.cmd`, `ims_on_v0_9.cmd` | VoLTE registration off or on (on is the default) |
| `status_klimtmodem_v0_9.cmd` | Collects state and logs in `klimtmodem_status.txt` |
| `uninstall_klimtmodem_v0_9.cmd` | Removes the driver |

**Text messages:** open `klimtsms.exe` in the package folder. Received messages are kept in `C:\Windows\KlimtModem\sms`, which only administrators can read. Sending uses your plan like any other message.

To stop the UEFI from starting the modem, delete `\klimt\md\fs` on the EFI system partition.

## Other models

The modem asks for the product name of the phone and stops if the answer does not match its files. The sources contain `klimt_global`. Step 1 prints your `ro.product.vendor.name`. If it is different, change the values in `mSysProp` in both `KlimtMdProbeDxe.c` and `KlimtModemCore_v0_9.c` to those of your phone before you build.

---

## 繁體中文

小米 15T Pro 行動網路數據機的 Windows 驅動。Windows 會看到一張普通的網路卡，並且自動連線；收發簡訊用 `klimtsms.exe`。

**可以在手機上使用：** 用一張 SIM 卡（台灣大哥大，APN `internet`）經 4G 瀏覽網頁，以及收發簡訊。那張卡當時被限速在約 1 Mb/s，在 Android 也一樣，所以最高速度還不知道。

### 限制

- 沒有 5G。
- 不能通話。手機會註冊 VoLTE，所以別人打來可能聽得到鈴聲，但 Windows 這邊不會響，也不能接。**不能撥打緊急電話。** 執行 `ims_off_v0_9.cmd` 可以關掉 VoLTE 註冊。驅動裡已經有通話功能的雛形，還沒測過。
- 簡訊只會出現在 `klimtsms.exe`，不會跳 Windows 通知。
- SIM 卡不能設 PIN 碼。
- APN 在建置時就固定了。你的 APN 不是 `internet` 的話，要改 `KlimtModemCore_v0_9.c` 裡的 `AT_APN`。
- 驅動會一直查詢數據機，不會休息，所以比較耗電。
- 更新驅動後要重新啟動 Windows。

### 運作方式

UEFI 的 `KlimtMdProbeDxe` 在 Boot Menu 倒數時啟動數據機（射頻關著），把狀態留在一塊 80 MB 的記憶體，再由這支驅動接手。數據機的檔案只讀不寫：它寫入的內容只留在記憶體，重新開機就沒了。

如果數據機啟動時卡住，手機約 32 秒後會自己重新開機，並且那一次跳過數據機。

### 安裝

需要本倉庫的 UEFI、手機上已裝好的 Windows，以及 [`windows/README.md`](../README.md#建置) 裡的測試憑證。

**1. 從手機複製數據機的檔案。** 沒有這些檔案，數據機不會啟動。手機開著 Android（已 root、開啟 USB 偵錯）時，在電腦的這個資料夾執行：

```powershell
powershell -ExecutionPolicy Bypass -File .\klimt_modemfiles_v0_1.ps1
```

這兩個複製檔案的腳本是新寫的，還沒在手機上跑過。第一個只從 Android 讀取，第二個只寫入 `\klimt\md\fs`。

步驟 1 會產生資料夾 `klimt_modemfiles`。**裡面有你的 IMEI 和射頻校正資料，絕對不要給別人。**

**2. 放到 UEFI 找得到的地方。** 把 `klimt_modemfiles` 複製到手機，在手機的 Windows 裡雙擊其中的 `klimt_modemfiles_put_v0_1.cmd`，最後要出現 `MODEMFILES: INSTALLED`。只能用這支手機自己的檔案。

**3. 建置。** 在 EWDK 視窗進入這個資料夾，執行 `build_klimtmodem_v0_9.cmd`。

**4. 安裝。** 把 `package-klimtmodem-v0_9` 複製到手機，雙擊 `install_klimtmodem_v0_9.cmd`，然後重新啟動。

**5. 開啟 4G。** 射頻預設是關的，要執行 `mode2_4g_on_v0_9.cmd` 並重新啟動。進桌面約 20 秒後會連上 4G。**這會用掉你的行動數據流量。** 網路卡會標成計量付費連線，但 Windows 仍可能在背景下載。

| 腳本 | 用途 |
|---|---|
| `mode0_modem_off_v0_9.cmd` | 驅動什麼都不做 |
| `mode1_radio_off_v0_9.cmd` | 數據機開著、射頻關著（預設） |
| `mode2_4g_on_v0_9.cmd` | 開啟 4G |
| `ims_off_v0_9.cmd`、`ims_on_v0_9.cmd` | 關閉或開啟 VoLTE 註冊（預設開啟） |
| `status_klimtmodem_v0_9.cmd` | 把狀態和紀錄收集到 `klimtmodem_status.txt` |
| `uninstall_klimtmodem_v0_9.cmd` | 移除驅動 |

**簡訊：** 打開 package 資料夾裡的 `klimtsms.exe`。收到的簡訊存在 `C:\Windows\KlimtModem\sms`，只有管理員可以讀。傳簡訊照你的資費計費。

不想讓 UEFI 啟動數據機的話，刪掉 EFI 系統分割區裡的 `\klimt\md\fs`。

### 其他型號

數據機會詢問手機的產品名稱，答案和它的檔案不符就會停止。原始碼裡填的是 `klimt_global`。步驟 1 會印出你手機的 `ro.product.vendor.name`；如果不同，建置前要把 `KlimtMdProbeDxe.c` 和 `KlimtModemCore_v0_9.c` 兩處的 `mSysProp` 改成你手機的值。
