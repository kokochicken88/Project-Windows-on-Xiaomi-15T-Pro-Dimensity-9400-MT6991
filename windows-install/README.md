# Scripts for installing Windows

**The step-by-step guide is in [`windows/README.md`](../windows/README.md#install-step-by-step).** Follow it in order: these scripts rewrite the phone's partition table, and a mistake can leave the phone unable to start.

[繁體中文](#繁體中文)

| Folder | Content |
|---|---|
| `android` | Run from the PC while the phone is in Android: check, shrink Android's data partition, write the new partition table, undo it, compare the two boot slots |
| `klimt_dattr` | Small tool on the USB stick that recognises your phone and checks the protected areas |
| `pe` | Makes the USB stick that installs or repairs Windows |

## Other storage sizes

The scripts are made for the 256 GB model with the SK hynix `HN8T171EJKX151` chip and 96 GiB for Windows. On anything else, shrinking and repartitioning still run, but the later steps stop or the disk stays read-only. Change the constants before you start. They are in:

- `windows/KlimtUfs/KlimtUfs_v0_7.c`
- `klimt_dattr/klimt_dattr_v0_6.c`
- `pe/klimt_pe_build_v0_31.ps1`
- `android/klimt_wrcheck_v0_2.sh`, `klimt_diskguid_v0_1.sh`, `klimt_espcheck_v0_1.sh`

## Good to know

- Flashing a full firmware package restores the original partition table: Android's data and Windows are both lost.
- The saved reports (`pe_*.txt`, `pe_system.evtx`, the folders from `android`) contain details of your phone. Look through them before you post them.
- `-Mode Check` only lists the disks. `-Mode EspTest` tests writing before you install; it formats `klimt_esp`, so do not use it once Windows is installed. Check its result with `klimt_esptest_verify_v0_1.ps1` on the PC and `klimt_espcheck_v0_1.ps1` in Android.

---

## 繁體中文

**逐步教學在 [`windows/README.md`](../windows/README.md#安裝步驟)。** 請照順序做：這些腳本會改寫手機的分割表，弄錯可能讓手機無法開機。

| 資料夾 | 內容 |
|---|---|
| `android` | 手機開著 Android 時從電腦執行：檢查、縮小 Android 資料分割區、寫入新分割表、還原、比對兩個開機槽 |
| `klimt_dattr` | 隨身碟上的小工具，用來確認是你的手機，並檢查受保護的區域 |
| `pe` | 製作安裝或修復 Windows 的隨身碟 |

### 其他容量

腳本是為使用 SK hynix `HN8T171EJKX151` 的 256 GB 機型、分 96 GiB 給 Windows 寫的。其他情況下，縮小和重新分割仍然會執行，但後面的步驟會停下來，或磁碟維持唯讀。開始之前要先改好常數，它們在：

- `windows/KlimtUfs/KlimtUfs_v0_7.c`
- `klimt_dattr/klimt_dattr_v0_6.c`
- `pe/klimt_pe_build_v0_31.ps1`
- `android/klimt_wrcheck_v0_2.sh`、`klimt_diskguid_v0_1.sh`、`klimt_espcheck_v0_1.sh`

### 注意事項

- 刷完整的韌體包會把分割表變回原廠的，Android 的資料和 Windows 都會消失。
- 存下來的報告（`pe_*.txt`、`pe_system.evtx`、`android` 產生的資料夾）含有你手機的資訊，貼出去之前先看過。
- `-Mode Check` 只列出磁碟。`-Mode EspTest` 可在安裝前測試寫入；它會格式化 `klimt_esp`，裝好 Windows 後不要用。結果在電腦上用 `klimt_esptest_verify_v0_1.ps1`、在 Android 用 `klimt_espcheck_v0_1.ps1` 檢查。
