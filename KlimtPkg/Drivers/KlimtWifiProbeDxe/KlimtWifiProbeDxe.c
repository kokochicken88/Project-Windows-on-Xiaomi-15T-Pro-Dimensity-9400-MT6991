/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtWifiProbeDxe v0.22（2026-11-18）——klimt（小米 15T Pro／MT6991）Wi-Fi（MT6653，PCIe0）bring-up 探針。
  v0.22：KlimtWifiCx v0.2.3 實測：認證框三種送法都被韌體送出 30 次、AP 從不回 ACK（TX_DONE status 3）＝射頻發射沒出去。
        Android 實機抓到原廠 wlanPhyAction 的真正封包（fem_collect，dbgLevel INIT TRACE）：本機 connfem 有 SKU
        （hw_name 'qm42655_qm45655_2g2a_o12u'），原廠走 wlanSendPhyActionV2：第一個 PHY action 不是 COM_FEM，而是
        {0x556789AA, action 1, ver 1, u16 0} + TLV tag 2 len 0x260 + 606 B connfem SKU（FEM 型號、天線開關控制腳位、真值表），
        回應 HAL_PHY_ACTION_TAG_NVRAM status 0；之後才是 CAL（action 4，TLV0 ePA/eLNA 632 B＋TLV2/TLV3 全 0，與 v0.21 相同）。
        v0.21 送的是全 0 的 COM_FEM（action 3）→ 韌體不知道前端模組怎麼接 → 天線開關／PA 沒被驅動。
        v0.22：WF8 第一步改送這個 618 B 封包（內建 klimt 實測值；ESP 有 \klimt\wifi\FEMSKU 就用檔案；
        有 \klimt\wifi\NOFEMSKU 就退回 v0.21 的 COM_FEM）；PHYACT 旗標 b6＝SKU 送出、b7＝SKU st 0。
  v0.21：gce3 實測 NVRAM 37 段 CID 2E 前 36 段回 0x103、最後一段回 0；5G 仍 0。原廠 wlanDownloadFW 在 patch 之後、
        DSP（PHY RAM）之前有一步 fw_dl_ops->phyAction＝wlanPhyAction，我們一直沒做。v0.21：
        ① WF8 PHY action（init 命令 CID 8、回應 init 事件 5、28 B）：照原廠 wlanSendPhyAction 組
           {u32 0x556789AA, u8 action, u8 1, u16 len} + TLV{u16 tag, u16 len, data}：
           先 COM_FEM（action 3：TLV0 ePA/eLNA NVRAM 片段＋TLV2 FEM 0x74＋TLV3 LAA 0x28），
           再 CAL（action 4：TLV1 {cmd 1＝做校正, 1, 0, 0}＋同上三個 TLV）；ePA/eLNA 片段＝NVRAM 0x100 起 id 7/8/9/21 或 ≥0x80 的 TLV
           （wlanGetEpaElnaFromNvram）；FEM 資料預設全 0（＝原廠 connfem 不可用時的路徑），ESP 有 \klimt\wifi\FEM（0x9C B）就用它；
           ESP 有 \klimt\wifi\NOPHYACT 就整步跳過（A/B 比較用）。
        ② 韌體 log（UNI EID 04 FwLog2Host）解成文字印出（前 80 行），不再每包都當未知事件。
        ③ DMASHDL 照原廠 mt6653DmashdlInit（rMt6653DmashdlCfg）初始化（WFDMA 0x20026000）。
        ④ 資料環：TX0 128 格（每格 2 KB 緩衝）、RX4 改 48 格×4 KB（原本 4 格），DMA 區 36 → 152 頁；
           KWH1 版本 2（多 [39..50]：TX0／RX4 版面、PHY action 結果）給 KlimtWifiCx v0.2 收送資料用。
  v0.20：wifi17 實測 🎉 UEFI 掃描解出 5 個基地台（全部 2.4G；5G 一個都沒有、NIC_CAP 的 MAC 為 0）。v0.20＝W7：
        ① WF12 照原廠 wlanLoadManufactureData：先 rlmDomainSendDomainInfoCmd_V2＝UNI CID 0x15 SET_DOMAIN_INFO
           {u32 國碼（alpha2 小端：'T'|'W'<<8）, bw2g 0, bw5g 0, bw6g 0, rsv} + tag 2 ACTCHNL {n2g, n5g, n6g, rsv}
           + n×{u16 ch, pad2, u32 flags}（2.4G 1～13、5G 36～165 共 25 個，DFS 頻道 flags＝NO_IR|RADAR 0x0A）；
           再把 NVRAM（ESP \klimt\wifi\WIFI＝手機 /mnt/vendor/nvdata/APCFG/APRDEB/WIFI）照原廠分段法下發：
           MT6653 chip_info+0x2a8＝1（is_support_nvram_fragment）→ 第一段＝0x100 B 檔頭＋第一個 TLV、之後每段一個 TLV，
           每段補零到 1500 B，legacy CMD 0x48 → nicUniCmdNvramFragmentHandler → UNI CID 0x2E
           {rsv 4 B} + tag 0 len 0x5E0 + 1500 B；NVRAM 不在就只送國碼。
        ② DEVINFO／BSSINFO 的本機 MAC 改用 NVRAM 偏移 4 的 MAC（無效才用 02:4B:4C:4D:54:01）；下發後再查一次 NIC_CAP（只印 MAC）。
        ③ 掃描改 38 頻道（加 5G 52～64、100～144 的 DFS 頻道），逾時 12 s；頻道取 DS IE，沒有就取 HT Operation IE；
           結果分 2.4G／5G 計數。
        ④ WF0 自動搬檔擴充到 3 個檔（PHY、N9、WIFI）：ESP 缺哪個、或內容不同，就從 USB 的 \klimt\wifi\ 補。
        ⑤ **交接給 Windows（WF_HANDOFF=1）**：DMA 區（36 頁）與 EMI（12 MiB）改配 EfiReservedMemoryType（Windows 不會拿去用），
           全部成功（韌體就緒＋NIC_CAP 有回）時**不收電、不停 DMA**，在 DMA 區 +0x1000 寫交接區塊 KWH1
           （實體位址、版面、軟體環索引、MAC、旗標、CRC32），EBS 時再把整個 DMA 區寫回記憶體；Windows 驅動 KlimtWifi.sys
           從 BAR0（0x50000000）讀 TX15 基底找到這塊。任何一步失敗就照舊收電（WF9）。
  v0.19：wifi16 實測 🎉 掃描真的跑了：SCAN_DONE（EID 0x0E）BASIC TLV＝CompleteChanCount 22、State 7、Ver 3、
        **ScanDurBcnCnt 13（收到 13 個 beacon）**，1.28 s 完成；而 RX7 上剛好有 13 個「EID 00、長度 32」的封包＝beacon 本身
        （不是事件，v0.18 把它們當事件、用事件標頭算長度、沒解析）。RX4 只有 1 包（RXD dw0 0x10100087＝135 B）。
        v0.19：掃描期間 RX7 上 RXD dw0[31:27] 非事件類型的封包改用整格 4 KB 跑 WfRxFrame；前 2 包印 RXD 與 +32～+160 的 hex；
        啟發式改逐位元組搜尋（+24～+220）並要求 beacon 的 addr1＝廣播；BSSINFO 等事件印到 +56。
  v0.18：wifi15 實測 NIC capability 26 個 TLV 完整解出（MAC／版本為 0＝未下發 NVRAM）。v0.18＝W6 UEFI 掃描：照開源 gen4m
        （MiCode bsp-klimt gen4-mt79xx nic_uni_cmd_event.c）nicUniCmdBssActivateCtrl＋nicUniCmdScanReqV2：
        ① UNI CID 0x01 DEVINFO {OwnMac 0, DBDC 0xFF} tag0 ACTIVE {1, mac 02:4B:4C:4D:54:01}
        ② UNI CID 0x02 BSSINFO {idx 0} tag0 BASIC（active、OMAC 0、DBDC 0xFF、INFRA_STA 0x10001、DISCONNECTED、BI 100、
           PhyMode 0xFF/0x0F、StaRecOfAP 0xFE）＋tag 0x1A MLD {0xFF, 0, mac, 0xFF}
        ③ UNI CID 0x16 SCAN_REQ {seq, bss 0} tags：1 REQ（被動、dwell 110 ms）、10 SSID（萬用、0 個）、11 BSSID、12 CHANNEL
           （指定：2.4G 1～13、5G 36/40/44/48/149/153/157/161/165）、13 IE（0）、14 MISC；設定命令 option 7（SET｜UNI｜ACK）
        → 8 s 內輪流收 RX4/RX5（資料環：beacon／probe resp，啟發式找 802.11 標頭、解 SSID 與 DS 頻道、BSSID 去重最多 32）
          與 RX7（事件；0x0E＝SCAN_DONE）。
  v0.17：wifi14 實測 🎉 (opt 2, Q 0x20) 第一次就收到 **EID 0x43**（UNI 事件長度 0x1EC＝492 B、opt 0x02）＝N9 回了 NIC capability；
        但 RXD dw0[15:0] 不是位元組數（讀到 44），v0.16 只複製 44 B → 0 個 TLV。v0.17：事件整格 4 KB 複製，長度改用 UNI 事件
        標頭 u2Length（+32），TLV 全部印出（每筆前 24 B），並對已知 tag 解碼。
  v0.16：wifi13 實測 UNI 命令都被 DMA 取走（T15 CIDX=DIDX）但韌體不回。重看 asicConnac3xFillUniCmdTxd：原廠把資訊結構
        +0x13 寫到 TXD+0x2A、+0x14 寫到 +0x2B，而 wlanSendSetQueryUniCmdAdv 把 option 放在 +0x14 → **option 在 +0x2B、
        +0x2A 是 S2D index**（與上游 mt7925 mt76_connac2_mcu_uni_txd 一致：len 0x20、cid 0x22、pkt_type 0x25、seq 0x27、
        checksum 0x28、s2d 0x2A、option 0x2B）；v0.14/0.15 把兩個欄位放反了（option 被當成 S2D）。另依 mt7925 對所有 MCU 訊息
        設 Q_IDX 0x20（MT_TX_MCU_PORT_RX_Q0）。v0.16 依序試 (opt 2, Q 0x20)、(opt 3, Q 0x20)、(opt 2, Q 0)。
  v0.15：wifi12 實測 cfg48C 在 PHY／N9 前都是 0x10CFBC2E、N9 啟動後變 0x30CFBC2E（b29＝韌體就緒，確認）；NIC_CAP 命令
        沒有回應，RX7 只收到 8 個 EID 0x0B（原廠 arUniEventTable：0x0B＝nicUniEventSleepNotify，韌體約每 0.5 s 通知想睡）。
        原廠 wlanSendSetQueryUniCmdAdv 的 option：查詢＝**2**（只有 UNI 位元）、設定＝6｜(需回應?1:0) → v0.14 用 3 錯了。
        v0.15：option 改 2；送命令前重做 driver own（LPCTL←b1、等 b2＝0）；印 T15 CIDX/DIDX；每個事件印前 24 B 酬載；
        最多收 16 個事件（略過 0x0B）；仍沒有 0x43 就用 option 3 再試一次。
  v0.14：wifi11 實測 🎉 PHY／N9 RAM 全部下載、FW_START 皆 st=0、EP 設定空間 0x48C＝0x30CFBC2E（b28|b29）＝WIFI READY，
        EMI 被韌體寫入 36,877 個非零字 → N9 韌體在跑。v0.14 第一次跟「執行中的韌體」講話：照原廠 wlanQueryNicCapabilityV2
        ＝nicUniCmdNicCapability 送 UNI 命令 CID 0x0E（CHIP_CONFIG）、選項 0x03（ACK｜UNI）、酬載 8 B {0, tag 3, len 4}，
        TXD 照 asicConnac3xFillUniCmdTxd（DW0＝len｜PKT_FT 2、Q＝0；DW1 b14；+0x20 len−32、+0x22 CID、+0x25 0xA0、+0x27 seq、
        +0x2A option、+0x2B S2D 0；酬載 +0x30），等 RX7 上 EID 0x43 事件（緩衝 0x930），TLV 從事件標頭 +0x10 開始逐筆印出
        （tag、len、前 16 B）。RX 緩衝改 4 KB（16 格搬到 +0x14000，DMA 區 36 頁）；另在 PHY／N9 FW_START 前各讀一次 cfg 0x48C
        確認就緒位元是韌體啟動後才出現。
  v0.13：wifi10 實測 RTB 時只看到 1 個磁碟區（vol0 根目錄只有 EFI/＝UFS 上的 ESP），韌體檔還沒放 → WF8 跳過。
        v0.13 加「自動搬檔」：WF8 找不到檔時，RTB 後開一個 500 ms 計時器（最多 240 s），一旦出現「可移除（USB）且有
        \klimt\wifi\ 兩個檔」的磁碟區，就把兩檔寫進「不可移除、有 \EFI」的磁碟區（ESP）的 \klimt\wifi\，逐位元組驗證，
        印 WF0 RESULT；下一次開機 WF8 就會在 RTB 讀到。EBS 時停止計時器。EMI 那行拆成兩行（原本超過 log 行長被截斷）。
  v0.12：wifi9 實測 patch 後 PATCH_SEMA get 回 st=1（PATCH_IS_DL）＝patch 已生效、命令通道仍通；1604／B160 讀 DEAD1234
        屬正常（該區 patch 後不再回應）。v0.12＝W4c 第一版：照原廠 wlanDownloadFW 順序（略過 phyAction 校正、
        QueryPmicInfo、SyncTime）→ ① DSP＝PHY RAM（eDlIdx 7，模式 0x80000019）→ FW_START {8,0} ② N9 RAM
        （eDlIdx 0，模式 0x80000009）→ FW_START {1,entry} → 輪詢 EP 設定空間 0x48C b28|b29（原廠 wlanCheckWifiFunc
        的就緒判斷之一）。韌體檔從任一 FAT 磁碟區的 \klimt\wifi\ 讀（RTB 時 UFS 上的 ESP 已掛載；USB 隨身碟在 RTB
        時通常還沒列舉）。另照 mt6653SetupMcuEmiAddr 在 WF5 配 12 MiB EMI（64 KiB 對齊、<4 GiB、清零）寫 chip
        0x20060D1C＝base>>16、0x7C05B2E0＝size；FW 啟動後掃描 EMI 前 12 MiB 的非零字。
  v0.11：wifi8 實測 ROM patch 下載成功（兩段 START st=0、33＋154 包、PATCH_FINISH st=0、SEMA 釋放 st=3）；
        但之後 0x81021604 與 0x7C05B160 讀成 0xDEAD1234 → 新增 WF7 patch 後觀察：立即快照 HCR／LPCTL／ROM／PC，
        1 s 內每 10 ms 輪詢、記錄變化，必要時重做 driver own，最後再送一次 PATCH_SEMA get 確認命令通道仍通、
        ROM 是否回 st=1（PATCH_IS_DL＝patch 已生效）。原廠 mt6653_wlanDownloadPatch 在支援 L2 時另做
        0x70025214=0x800→PCIe L2 進出→0x70025214=0；不支援 L2 則直接往下（探針先走不做 L2 的路線）。
  v0.10：wifi7 實測 TX15 收了 SEMA、START（ROM 回 st=0），但 CID 0 資料包卡住（DIDX 停在 2）→ 重新逆原廠 .ko 更正 v0.9：
        asicConnac3xCapInit 是 32 位元寫入 chip_info+0x130＝0x00070006 ⇒ u2TxInitCmdPort=6（TX15）、**u2TxFwDlPort=7（TX16）**；
        wlanSendInitSetQueryCmdImpl 對 CID 0 改讀 +0x132（FwDl port）、配置長度＝資料長度（不加 0x40）；
        asicConnac3xFillInitCmdTxd 對 CID 0 不寫 TXD、酬載指標＝緩衝起點 ⇒ **韌體資料是裸資料，沒有 TXD 也沒有 INIT 標頭**，
        走 TX16（kalDevPortWrite 只填描述子：len<<16｜LS0；nicTxInitCmd 長度 4 對齊、HifTxdSize＝0）。
        wifi6 失敗是「走對 TX16 但多塞了 64 B 標頭」，wifi7 失敗是「去掉不了標頭還走錯 TX15」。v0.10：命令 TX15、資料 TX16 裸送。
  v0.9：wifi6 實測 sec0 資料送 TX16 後 ROM 逾時（st=5）→ 逆原廠 .ko：asicConnac3xCapInit 對 PCIe 設
        u2TxInitCmdPort=6、u2TxFwDlPort=0；wlanSendInitSetQueryCmdImpl 對所有 init 命令（含 CID 0 的 PDA 韌體資料）
        都用同一個 port；halWpdmaInitTxRing 的 port→ring 表：0～5→TX0～5、6→TX15、7→TX16 ⇒ MT6653 韌體資料走 TX15
        （TX16 的預取區與 TX0 重疊，本來就沒在用）。v0.9 全部改走 TX15（8 格，每格 0x900 緩衝），不再設定 TX16；
        並照 mt6653_mcu_init 先寫 chip 0x70025214=0、0x20060128=0，讀 0x7C05B160（ROM 狀態，原廠等它＝0x1D1E）。
  v0.8：wifi5 實測 PATCH_SEMA 回應落在 RX7（EID 04、st=2＝取得號誌、需要 patch）→ WF6＝W4b-1 ROM patch 下載：
        patch 檔（WIFI_MT6653_PATCH_MCU_2g2a_1_hdr.bin）以 FREEFORM/RAW 放進 FV（GUID D464E1CC-…），GetSectionFromAnyFv 取出；
        V2 格式（32 B 檔頭＋64 B GLO＋每段 64 B 映射，大端序）；每段 PATCH_START（CID 5：位址、長度、模式＝ACK b31｜
        AES b0｜金鑰<<1｜RESET b3）→ 等 CMD_RESULT（EID 1）→ 資料 2048 B 一包走 TX16（PKT_FT PDA 3、Q 0x20、CID 0）
        → 全部段完 PATCH_FINISH（CID 7）→ 等 CMD_RESULT → PATCH_SEMA 釋放（get=0）→ 等 EID 4 → 讀 ROM 狀態。
        RX7 改成可循環（消耗後 CIDX＝該格、重設 DMADONE）；TX15 4 格、TX16 8 格循環。
  v0.7：wifi4 實測 TX15 DIDX=1（命令已被 DMA 取走）但 RX6 無事件 → 逆原廠 wlan_drv_gen4m_6991_6653.ko 改用 MT6653
        真實設定：mt6653SetRxRingHwAddr 表 @.rodata+0xe560＝{4,7,5,8}（DATA→RX4、**EVT→RX7**、DATA1→RX5、TXDONE0→RX8）；
        mt6653WfdmaManualPrefetch：RX4～13 EXT＝0x8、0x800008、0x1000008、0x1800004、0x1C00004、0x2000008、0x2800008、
        0x3000008、0x3800004、0x3C00004；TX16＝0x4000004；TX0～5＝0x4000010、0x5000010、0x6000010、0x7000010、0x8000004、
        0x8400004；TX8～12＝0x8800008、0x9000008、0x9800008、0xA000008、0xA800004；TX14＝0xAC00004；TX15＝0xB000004；
        0xD4298＝0xD429C＝0；RST_DTX/DRX；mt6653WpdmaConfig：GLO_CFG＝0x5030B850（bt_size=1）再 |TX/RX_EN、
        GLO_CFG_EXT1 |= b26、0xD7030（chip 0x20027030）＝1；事件環改 RX7，並同時備妥 RX4～7 各 4 格，看事件落在哪一環。
  v0.6：WF5＝W4a「MCU 命令通道」：照 gen4m（gen4-mt79xx，mt6639＝同家族 CONNAC3）建 WFDMA：TX ring15（命令）4 格、
        RX ring6（事件）4 格×2 KB（<4 GB 頁、手動快取維護）→ 手動預取（mt6639 表：RX4～7、TX0～2、TX15/16 EXT_CTRL）→
        GLO_CFG（bt_size=3、tx_wb_ddone、little endian、clk_gate_dis、omit_tx_info、chain_en、omit_rx_info_pfet2）＋
        TX/RX_DMA_EN → EP 開 BME → 送 init 命令 PATCH_SEMAPHORE_CONTROL（CID 0x10、PktType 0xA0、Get=1；封包＝TXD 32 B
        ［DW0 長度｜PKT_FT CMD(2)<<23｜Q 0x20<<25、DW1 HDR_FMT 1<<14］＋INIT_HIF_TX_HEADER 32 B＋4 B）→ 輪詢 TX15 DIDX
        與 RX6 DMADONE → 印事件（RXD 32 B＋INIT_WIFI_EVENT 8 B＋狀態）→ 關 DMA → 收電。只送一個「問狀態」的命令，不寫韌體。
  v0.5：v0.4 實機在 RTB 回呼內讀 efuse（0x1326031C）時整機凍死（最後一行「WF1 >EFUSE 1326031C」；v0.1～v0.3 在
        RTB+7 s 讀得到、值為 0）→ 推定 RTB 當下 efuse 控制器時脈／存取尚未開；v0.5 完全不讀 efuse（WF_USE_EFUSE=0），
        PHY 一律用無校正值的預設（wifi1／wifi2 已用預設跑到 Gen4 x1），其餘與 v0.4 相同。
  v0.4：① 不再用計時器：在 ReadyToBoot 回呼裡同步跑完（約 1 s，開機 app 啟動前），與開機 app／USB／觸控完全錯開；
        ② 跑完立刻收電（WF_KEEP_ON=0）：PERST#、MAC/PHY 重置、wf_rst=0、pmic_en=0、GPIO 回交接、26M 請求還原，
           之後的開機流程與 x925d 相同（EBS 收尾保留作後備）；
        ③ WF4：driver own 後傾印 WFDMA HOST DMA0（BAR 0xD4000：INT/GLO/RST/EXT、TX0/15/16 與 RX0～3 的 CTRL0～3
           與預取 EXT_CTRL）、WF_ON 監看旗標、WAKEPU、0x81021600～0C，作為 W4 韌體下載（ring 建置）的依據。
  v0.3：v0.2 延到 RTB+30 s（診斷版）。
  v0.2 ＝ v0.1（WF1 唯讀＋WF2 上電／鏈路，wifi1 實機一次過：Gen4 x1、EP 14C3:6653）＋
    WF3：BAR0/BAR2（64 位元）量測與定址到 0x50000000 視窗、RC 橋接視窗＋MEM/BME、EP MEM；經 BAR0 讀 MT6653
         （位址對照取自原廠 wlan_drv_gen4m_6991_6653.ko 的 bus2chip 表 @0x34cc60，78 筆）：
         conn_host_csr_top（chip 0x20060000→BAR 0xE0000）LPCTL 0xE0010／IRQ_STAT 0xE0014／CONN_ON_MISC 0xE00F0／
         WFSYS_CPUPCR 0xE0204／WFSYS_LP 0xE0208；driver own（LPCTL←b1 HOST_CLR_OWN，輪詢 b2 OWNER_STATE_SYNC→0，
         再 IRQ_STAT←b0 FW_CLR_OWN）；TOP_HCR／HVR（chip 0x70010200/204→BAR 0x1C0200/204）、0x88000000/04
         （→0x140000/04）、WFDMA HOST DMA0（chip 0x20024000→BAR 0xD4000）INT_STA/ENA/GLO_CFG、EP PCIe MAC（0x1D0000）
    EBS：ExitBootServices 時（僅在 WF2 上過電時）拉 PERST#、MAC/PHY 重置、wf_rst=0、pmic_en=0、GPIO239～250 回交接
         狀態（m0 輸入下拉）、還原 PEXT REQ_CTRL／CLOCK_CON 與 SRCLKEN_RC sub7 → Windows 拿到的硬體與 x925d 相同

  v0.4 起在 ReadyToBoot 回呼內同步執行一次（v0.1～v0.3 為 RTB+7 s／+30 s 計時器），輸出經 KlimtDiag 印到螢幕（GOP 同步寫 <tag>_log.txt）。

  WF1（唯讀）：拍下 LK 交接後的狀態
    SPM 電源域 PEXTP_MAC0（0x1C004E34）／PEXTP_PHY0（+0xE40）、匯流排保護 en/sta、PEXTP0CFG_AO 時脈閘與請求暫存器、
    cksys ck_tl_sel、GPIO239～250（connv3＋PCIe0 腳）的 mode/dir/do/di/上下拉、SRCLKEN_RC subsys 7（pcie）／9（conn）、
    PCIe0 PHY 校正 efuse（0x1326031C）；MAC／PHY 暫存器只在「電源域已開且 APB 時脈已開」時才讀（避免匯流排卡死）。

  WF2（主動，WF_ACTIVE=1）：照原廠開源碼與 klimt live DT 重現 Wi-Fi 上電＋PCIe0 鏈路訓練
    來源：MiCode/MTK_kernel_modules bsp-klimt-v-oss（connv3 platform/mt6991_pmic.c、mt6991_pinctrl.c）、
          MiCode/MTK_kernel_device_modules bsp-dali-v-oss（pcie-mediatek-gen3.c mt6991_data、phy-mtk-pcie.c mt6991_data、
          mtk-scpsys(-mt6991-spm).c、clk-mt6991(-peri).c、clkbuf srclken.c／src-data-v2.c）、
          原廠 wlan_drv_gen4m_6991_6653.ko（wf_rst 腳兩次切換至少間隔 200 ms：ensure_rst_pin_min_wait_time）
    B1 腳位初始（＝connv3 power recycle＋pcie0 "init"）：wf_rst(249)=0、PERST#(241)=0、CLKREQ#(243) 輸入上拉、
       POR(244)=0、combo(239/240) 下拉、DFD(242)、FAULTB(245) 輸入下拉、pmic_en(250)=0，保持 100 ms
    B2 MT6376 上電：30 ms → pmic_en=1 → 20 ms → FAULTB 上拉（讀回 FAULTB，1＝無故障）→ combo pre-on 上拉、DFD release=0
    B3 wf_rst=1（距 B1 ≥200 ms）→ 50 ms
    B4 放 MAC 重置 → PEXTP_MAC0 上電（含 SRAM、解保護 b13）→ ck_tl_sel 開閘（FENC b1）→ MAC 6 閘 → 放 PHY 重置
       → PEXTP_PHY0 上電（解保護 b16）→ PHY 2 閘 → PHY RC 調校 → efuse 校正（無值用預設）→ short-reach
       → PERST#/CLKREQ# 切 m1＋上拉（pcie0 "default"）
    B5 MAC：RC 模式、類別碼 0x0604、26M 請求（PEXTP REQ_CTRL b0＋SRCLKEN_RC subsys 7 FPM、400 µs）、pre_init_6991、
       遮 INTx、DVFS_REQ FORCE_OFF（dvfs-req-dis）、Gen4、0x148 b0～3 全拉 50 ms → 放 MAC/PHY/BRG 50 ms → 放 PERST#
       → 輪詢 0x154 b8（100 ms，沒起來再取樣 LTSSM 到約 1 s）
    B6 link up：MSI 8 組、AXI 錯誤中斷、CPLTO 4 ms、ATU 0x50000000/128 MB；CFGNUM 讀 RC（bus 0）、設 bus 號 0/1/1、
       讀 EP（bus 1 dev 0，CRS 重試 100 ms）ID／類別／BAR／鏈路速度寬度
    B7 combo on（239/240 → m1，＝connv3_pwr_on_done）
  每一步先印標記再動硬體；卡住時最後一行就是停點。GIC 不開 SPI 337，不影響之後開 Windows（只是 MT6653 保持上電）。
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/TimerLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/BlockIo.h>
#include <Guid/FileInfo.h>
#include <KlimtQuiet.h>

#define WF_VER             "V0.22"
#ifndef WF_ACTIVE
#define WF_ACTIVE          1                         // 0＝只跑 WF1 唯讀
#endif
#ifndef WF_USE_EFUSE
#define WF_USE_EFUSE       0                         // v0.5：RTB 當下讀 efuse 會凍死
#endif
#ifndef WF_HANDOFF
#define WF_HANDOFF         1                         // v0.20：成功時保持上電＋保留 DMA/EMI，交給 Windows KlimtWifi.sys
#endif
#ifndef WF_KEEP_ON
#define WF_KEEP_ON         0                         // 1＝探針跑完維持上電（只靠 EBS 收尾）
#endif

// ---- SPM（scpsys mt6991-scpsys-hwv；PEXTP 兩個域不走 HWV）----
#define SPM_BASE           0x1C004000UL
#define SPM_PEXTP_MAC0     (SPM_BASE + 0xE34)
#define SPM_PEXTP_PHY0     (SPM_BASE + 0xE40)
#define SPM_BP_EN          (SPM_BASE + 0x0D8)
#define SPM_BP_SET         (SPM_BASE + 0x0DC)
#define SPM_BP_CLR         (SPM_BASE + 0x0E0)
#define SPM_BP_STA         (SPM_BASE + 0x208)
#define BP_MAC0            BIT13
#define BP_PHY0            BIT16
#define PWR_RST_B          BIT0
#define PWR_ISO            BIT1
#define PWR_ON             BIT2
#define PWR_ON_2ND         BIT3
#define PWR_CLK_DIS        BIT4
#define PWR_SRAM_PDN       BIT8
#define PWR_SRAM_PDN_ACK   BIT12
#define PWR_ACK            BIT30
#define PWR_ACK_2ND        BIT31

// ---- PEXTP0CFG_AO（syscon@169b0000：時脈閘、重置、請求）----
#define PEXT_BASE          0x169B0000UL
#define PEXT_RST_SET       (PEXT_BASE + 0x08)        // 寫 1 拉重置
#define PEXT_RST_CLR       (PEXT_BASE + 0x0C)        // 寫 1 放重置
#define PEXT_CG_STA        (PEXT_BASE + 0x14)        // 1＝關
#define PEXT_CG_SET        (PEXT_BASE + 0x18)
#define PEXT_CG_CLR        (PEXT_BASE + 0x1C)        // 寫 1 開
#define PEXT_CLOCK_CON     (PEXT_BASE + 0x20)
#define PEXT_RES_REQ_STA   (PEXT_BASE + 0x34)
#define PEXT_PWRCTL_0      (PEXT_BASE + 0x40)
#define PEXT_PWRCTL_6      (PEXT_BASE + 0x58)
#define PEXT_PWRCTL_8      (PEXT_BASE + 0x74)
#define PEXT_REQ_CTRL      (PEXT_BASE + 0x7C)
#define PEXT_SLPPROT_RDY   (PEXT_BASE + 0x264)
#define RST_MAC            BIT0
#define RST_PHY            BIT1
#define CG_MAC             (BIT0 | BIT1 | BIT12 | BIT13 | BIT14 | BIT19)  // TL REF AXI250 AHB_APB PL_P VLP_LP
#define CG_PHY             (BIT6 | BIT7)                                   // PHY MCU_BUS、PHY PEXTP_REF
#define CG_AHB_APB         BIT13
#define CG_PHY_BUS         BIT6
#define REQ_26M_FORCE_ON   BIT0
#define REQ_26M_BYPASS     BIT4
#define CK_P0_LOWPOWER_SEL BIT0

// ---- cksys ----
#define CKSYS_BASE         0x10000000UL
#define CLK_CFG_1          (CKSYS_BASE + 0x020)
#define CLK_CFG_15         (CKSYS_BASE + 0x100)
#define CLK_CFG_15_CLR     (CKSYS_BASE + 0x108)
#define CLK_FENC_MON1      (CKSYS_BASE + 0x274)
#define TL_SEL_PDN         BIT23
#define TL_SEL_FENC        BIT1

// ---- GPIO（pinctrl@1002d000）與 iocfg_tm3（GPIO239～250 的上下拉）----
#define GPIO_BASE          0x1002D000UL
#define GPIO_DIR(p)        (GPIO_BASE + 0x000 + ((p) / 32) * 0x10)
#define GPIO_DO(p)         (GPIO_BASE + 0x100 + ((p) / 32) * 0x10)
#define GPIO_DI(p)         (GPIO_BASE + 0x200 + ((p) / 32) * 0x10)
#define GPIO_MODE(p)       (GPIO_BASE + 0x300 + ((p) / 8) * 0x10)
#define IOCFG_TM3          0x13860000UL
#define IO_IES             (IOCFG_TM3 + 0x40)
#define IO_PD              (IOCFG_TM3 + 0x70)
#define IO_PU              (IOCFG_TM3 + 0x90)

#define PIN_COMBO1         239
#define PIN_COMBO2         240
#define PIN_PERST          241
#define PIN_DFD            242
#define PIN_CLKREQ         243
#define PIN_POR            244
#define PIN_FAULTB         245
#define PIN_WF_RST         249
#define PIN_PMIC_EN        250

// ---- SRCLKEN_RC v2（srclken-rc@1c011000）----
#define RC_BASE            0x1C011000UL
#define RC_M00_CFG(s)      (RC_BASE + 0x500 + (s) * 4)
#define RC_M00_REQ_STA     (RC_BASE + 0x480)
#define RC_SUB_PCIE        7
#define RC_SUB_CONN        9
#define RC_SW_SRCLKEN_EN   BIT3
#define RC_SW_RC_REQ_MASK  (BIT4 | BIT5)
#define RC_SW_FPM_EN       BIT4

// ---- efuse（efuse@13260000，pcie0@31c 長 8）----
#define EFUSE_PCIE0        0x1326031CUL

// ---- PCIe0 MAC（pcie@16910000）與 PHY（phy@16900000 sif、16920000 ckm）----
#define MAC                0x16910000UL
#define MAC_BASE_CONF      0x014
#define MAC_BASIC_STATUS   0x018
#define MAC_SETTING        0x080
#define MAC_PCI_IDS_1      0x09C
#define MAC_CFGNUM         0x140
#define MAC_RST_CTRL       0x148
#define MAC_LTSSM          0x150
#define MAC_LINK           0x154
#define MAC_INT_EN         0x180
#define MAC_MSI_SET_EN     0x190
#define MAC_AXI_IF_CTRL    0x1A8
#define MAC_WCPL_TIMEOUT   0x340
#define MAC_MISC_CTRL      0x348
#define MAC_TRANS_TABLE    0x800
#define MAC_MSI_SET_BASE   0xC00
#define MAC_MSI_ADDR_HI    0xC80
#define MAC_RES_STATUS     0xD28
#define MAC_RESOURCE_CTRL  0xD2C
#define MAC_CFG_WIN        0x1000
#define MAC_DEV2_CTL_STS   0x10A8
#define MAC_LNKCTL2        0x10B0
#define PHY_SIF            0x16900000UL
#define PHY_CKM            0x16920000UL

#define PCIE_MEM_BASE      0x50000000UL
#define PCIE_MEM_ATR       0x35                       // PCIE_ATR_SIZE(fls(0x8000000)-1)＝((27-1)<<1)|EN

#define C_WHITE            0x00FFFFFF
#define C_CYAN             0x0000FFFF
#define C_GREEN            0x0000FF00
#define C_YELLOW           0x00FFFF00
#define C_RED              0x00FF4040

typedef struct {
  UINT16  Pin;
  UINT8   PBit;                                       // iocfg_tm3 PU(+0x90)／PD(+0x70) 位元
  UINT8   IBit;                                       // IES(+0x40) 位元
} WF_PIN;

STATIC CONST WF_PIN  mPins[] = {
  { 239, 19, 23 }, { 240, 18, 22 }, { 241, 16, 16 }, { 242, 17, 17 },
  { 243, 15, 15 }, { 244, 12, 12 }, { 245,  9,  9 }, { 246,  8,  8 },
  { 247,  7,  7 }, { 248,  4,  4 }, { 249, 20, 24 }, { 250, 11, 11 }
};

STATIC CONST EFI_GUID         mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL    *mDiag         = NULL;
STATIC EFI_EVENT              mRtbEvent      = NULL;
STATIC EFI_EVENT              mEbsEvent      = NULL;
STATIC BOOLEAN               mPowered       = FALSE;    // WF2 動過硬體 → EBS 要收尾
STATIC UINT32                mSavReq        = 0;        // 交接值（WF1 讀）
STATIC UINT32                mSavClk        = 0;
STATIC UINT32                mSavRc7        = 0;
STATIC UINT64                mBar0          = 0;
STATIC UINT64                mBar0Size      = 0;

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[96];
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

STATIC
UINT32
Bit32 (
  IN UINTN   Addr,
  IN UINT32  Bit
  )
{
  return (MmioRead32 (Addr) >> Bit) & 1;
}

STATIC
BOOLEAN
PdIsOn (
  IN UINT32  Ctl
  )
{
  return ((Ctl & (PWR_ACK | PWR_ACK_2ND)) == (PWR_ACK | PWR_ACK_2ND)) &&
         ((Ctl & (PWR_ISO | PWR_CLK_DIS)) == 0) && ((Ctl & PWR_RST_B) != 0);
}

// ======================================================================
//  WF1：唯讀快照
// ======================================================================

STATIC
VOID
WfSnapshot (
  OUT BOOLEAN  *MacOn,
  OUT BOOLEAN  *PhyOn
  )
{
  UINT32  Mac0;
  UINT32  Phy0;
  UINT32  Cg;
  UINT32  Cfg15;
  UINTN   i;
  UINTN   j;
  UINTN   n;
  CHAR8   Line[96];
  UINT32  P;

  Log (C_CYAN, "WF1 %a Wi-Fi MT6653/PCIe0 snapshot (read-only)", WF_VER);
  Mac0 = MmioRead32 (SPM_PEXTP_MAC0);
  Phy0 = MmioRead32 (SPM_PEXTP_PHY0);
  Log (
    C_WHITE,
    "WF1 SPM MAC0=%08x PHY0=%08x BPen=%08x sta=%08x",
    Mac0,
    Phy0,
    MmioRead32 (SPM_BP_EN),
    MmioRead32 (SPM_BP_STA)
    );

  Log (C_WHITE, "WF1 >PEXT 169B0000");
  Cg      = MmioRead32 (PEXT_CG_STA);
  mSavReq = MmioRead32 (PEXT_REQ_CTRL);
  mSavClk = MmioRead32 (PEXT_CLOCK_CON);
  mSavRc7 = MmioRead32 (RC_M00_CFG (RC_SUB_PCIE));
  Log (
    C_WHITE,
    "WF1 PEXT CG=%08x RQ=%08x CK=%08x P0=%08x",
    Cg,
    MmioRead32 (PEXT_REQ_CTRL),
    MmioRead32 (PEXT_CLOCK_CON),
    MmioRead32 (PEXT_PWRCTL_0)
    );
  Log (
    C_WHITE,
    "WF1 PEXT P6=%08x P8=%08x SLP=%08x RES=%08x",
    MmioRead32 (PEXT_PWRCTL_6),
    MmioRead32 (PEXT_PWRCTL_8),
    MmioRead32 (PEXT_SLPPROT_RDY),
    MmioRead32 (PEXT_RES_REQ_STA)
    );

  Cfg15 = MmioRead32 (CLK_CFG_15);
  Log (
    C_WHITE,
    "WF1 CK CFG15=%08x tl=%u off=%u FENC1=%08x CFG1=%08x",
    Cfg15,
    (Cfg15 >> 16) & 3,
    (Cfg15 >> 23) & 1,
    MmioRead32 (CLK_FENC_MON1),
    MmioRead32 (CLK_CFG_1)
    );

  for (i = 0; i < ARRAY_SIZE (mPins); i += 3) {
    n = AsciiSPrint (Line, sizeof (Line), "WF1");
    for (j = i; (j < i + 3) && (j < ARRAY_SIZE (mPins)); j++) {
      P  = mPins[j].Pin;
      n += AsciiSPrint (
             Line + n,
             sizeof (Line) - n,
             " %u m%u d%u o%u i%u u%u p%u",
             P,
             (MmioRead32 (GPIO_MODE (P)) >> ((P % 8) * 4)) & 0xF,
             Bit32 (GPIO_DIR (P), P % 32),
             Bit32 (GPIO_DO (P), P % 32),
             Bit32 (GPIO_DI (P), P % 32),
             Bit32 (IO_PU, mPins[j].PBit),
             Bit32 (IO_PD, mPins[j].PBit)
             );
    }

    Log (C_WHITE, "%a", Line);
  }

  Log (
    C_WHITE,
    "WF1 RC sub7=%08x sub9=%08x req=%08x",
    MmioRead32 (RC_M00_CFG (RC_SUB_PCIE)),
    MmioRead32 (RC_M00_CFG (RC_SUB_CONN)),
    MmioRead32 (RC_M00_REQ_STA)
    );

#if WF_USE_EFUSE
  Log (C_WHITE, "WF1 >EFUSE 1326031C");
  Log (C_WHITE, "WF1 EFUSE pcie0 %08x %08x", MmioRead32 (EFUSE_PCIE0), MmioRead32 (EFUSE_PCIE0 + 4));
#else
  Log (C_WHITE, "WF1 EFUSE skipped (hangs at RTB; was 0 at RTB+7s)");
#endif

  *MacOn = (BOOLEAN)(PdIsOn (Mac0) && ((Cg & CG_AHB_APB) == 0));
  if (*MacOn) {
    Log (
      C_WHITE,
      "WF1 MAC SET=%08x RST=%08x LTSSM=%08x LINK=%08x",
      MmioRead32 (MAC + MAC_SETTING),
      MmioRead32 (MAC + MAC_RST_CTRL),
      MmioRead32 (MAC + MAC_LTSSM),
      MmioRead32 (MAC + MAC_LINK)
      );
  } else {
    Log (C_YELLOW, "WF1 MAC regs skipped (power/APB clock off)");
  }

  *PhyOn = (BOOLEAN)(PdIsOn (Phy0) && ((Cg & CG_PHY_BUS) == 0));
  if (*PhyOn) {
    Log (
      C_WHITE,
      "WF1 PHY G20=%08x G28=%08x G38=%08x G50=%08x",
      MmioRead32 (PHY_SIF + 0x20),
      MmioRead32 (PHY_SIF + 0x28),
      MmioRead32 (PHY_SIF + 0x38),
      MmioRead32 (PHY_SIF + 0x50)
      );
  } else {
    Log (C_YELLOW, "WF1 PHY regs skipped (power/bus clock off)");
  }
}

#if WF_ACTIVE

// ======================================================================
//  WF2：主動上電與鏈路訓練
// ======================================================================

STATIC
VOID
Fld32 (
  IN UINTN   Addr,
  IN UINT32  Msb,
  IN UINT32  Lsb,
  IN UINT32  Val
  )
{
  UINT32  Mask;

  Mask = (UINT32)(((1ULL << (Msb - Lsb + 1)) - 1) << Lsb);
  MmioWrite32 (Addr, (MmioRead32 (Addr) & ~Mask) | ((Val << Lsb) & Mask));
}

STATIC
BOOLEAN
WaitMask32 (
  IN  UINTN   Addr,
  IN  UINT32  Mask,
  IN  UINT32  Want,
  IN  UINT32  TimeoutUs,
  OUT UINT32  *ElapsedUs
  )
{
  UINT32  t;

  for (t = 0; t <= TimeoutUs; t += 10) {
    if ((MmioRead32 (Addr) & Mask) == Want) {
      *ElapsedUs = t;
      return TRUE;
    }

    gBS->Stall (10);
  }

  *ElapsedUs = t;
  return FALSE;
}

STATIC
CONST WF_PIN *
PinInfo (
  IN UINT32  Pin
  )
{
  UINTN  i;

  for (i = 0; i < ARRAY_SIZE (mPins); i++) {
    if (mPins[i].Pin == Pin) {
      return &mPins[i];
    }
  }

  return NULL;
}

// ---- GPIO（同 Linux pinctrl-paris：先 mux 再 config；輸出先 DO 再 DIR）----

STATIC
VOID
PinMode (
  IN UINT32  Pin,
  IN UINT32  Mode
  )
{
  Fld32 (GPIO_MODE (Pin), (Pin % 8) * 4 + 3, (Pin % 8) * 4, Mode);
}

STATIC
VOID
PinOut (
  IN UINT32  Pin,
  IN UINT32  Level
  )
{
  UINT32  B;

  B = 1U << (Pin % 32);
  if (Level != 0) {
    MmioOr32 (GPIO_DO (Pin), B);
  } else {
    MmioAnd32 (GPIO_DO (Pin), ~B);
  }

  MmioOr32 (GPIO_DIR (Pin), B);
}

STATIC
VOID
PinInput (
  IN UINT32  Pin
  )
{
  CONST WF_PIN  *I;

  I = PinInfo (Pin);
  if (I != NULL) {
    MmioOr32 (IO_IES, 1U << I->IBit);
  }

  MmioAnd32 (GPIO_DIR (Pin), ~(1U << (Pin % 32)));
}

STATIC
VOID
PinPull (
  IN UINT32   Pin,
  IN BOOLEAN  Up
  )
{
  CONST WF_PIN  *I;
  UINT32        B;

  I = PinInfo (Pin);
  if (I == NULL) {
    return;
  }

  B = 1U << I->PBit;
  if (Up) {
    MmioAnd32 (IO_PD, ~B);
    MmioOr32 (IO_PU, B);
  } else {
    MmioAnd32 (IO_PU, ~B);
    MmioOr32 (IO_PD, B);
  }
}

STATIC
UINT32
PinLevel (
  IN UINT32  Pin
  )
{
  return Bit32 (GPIO_DI (Pin), Pin % 32);
}

// ---- SPM 電源域（scpsys_power_on，caps IS_PWR_CON_ON：ACK 在 ctl 本身）----

STATIC
BOOLEAN
PdOn (
  IN UINTN        CtlAddr,
  IN UINT32       SramPdn,
  IN UINT32       SramAck,
  IN UINT32       BpMask,
  IN CONST CHAR8  *Name
  )
{
  UINT32  V;
  UINT32  T;

  V = MmioRead32 (CtlAddr);
  if (PdIsOn (V) && ((V & SramPdn) == 0)) {
    MmioWrite32 (SPM_BP_CLR, BpMask);
    Log (C_GREEN, "WF2 B4 %a already on ctl=%08x", Name, V);
    return TRUE;
  }

  Log (C_WHITE, "WF2 B4 >%a power on (ctl=%08x)", Name, V);
  V |= PWR_ON;
  MmioWrite32 (CtlAddr, V);
  if (!WaitMask32 (CtlAddr, PWR_ACK, PWR_ACK, 20000, &T)) {
    Log (C_RED, "WF2 B4 %a PWR_ACK timeout ctl=%08x", Name, MmioRead32 (CtlAddr));
    return FALSE;
  }

  gBS->Stall (50);
  V |= PWR_ON_2ND;
  MmioWrite32 (CtlAddr, V);
  if (!WaitMask32 (CtlAddr, PWR_ACK_2ND, PWR_ACK_2ND, 20000, &T)) {
    Log (C_RED, "WF2 B4 %a PWR_ACK_2ND timeout ctl=%08x", Name, MmioRead32 (CtlAddr));
    return FALSE;
  }

  V &= ~PWR_CLK_DIS;
  MmioWrite32 (CtlAddr, V);
  V &= ~PWR_ISO;
  MmioWrite32 (CtlAddr, V);
  V |= PWR_RST_B;
  MmioWrite32 (CtlAddr, V);

  if (SramPdn != 0) {
    MmioAnd32 (CtlAddr, ~SramPdn);
    if (!WaitMask32 (CtlAddr, SramAck, 0, 20000, &T)) {
      Log (C_YELLOW, "WF2 B4 %a SRAM ack timeout ctl=%08x", Name, MmioRead32 (CtlAddr));
    }
  }

  MmioWrite32 (SPM_BP_CLR, BpMask);               // BUS_PROT_IGN：不等清除 ack，只記錄
  (VOID)WaitMask32 (SPM_BP_STA, BpMask, 0, 1000, &T);
  Log (
    C_GREEN,
    "WF2 B4 %a on ctl=%08x bp en=%08x sta=%08x",
    Name,
    MmioRead32 (CtlAddr),
    MmioRead32 (SPM_BP_EN),
    MmioRead32 (SPM_BP_STA)
    );
  return TRUE;
}

// ---- 設定空間（CFGNUM 視窗：devfn|bus<<8|BE[19:16]|FORCE_BE b20 → base+0x1000+where）----

STATIC
UINT32
CfgRd (
  IN UINT32  Bus,
  IN UINT32  DevFn,
  IN UINT32  Where
  )
{
  MmioWrite32 (MAC + MAC_CFGNUM, (DevFn & 0xFF) | ((Bus & 0xFF) << 8) | (0xFU << 16) | BIT20);
  return MmioRead32 (MAC + MAC_CFG_WIN + (Where & 0xFFC));
}

STATIC
VOID
CfgWr (
  IN UINT32  Bus,
  IN UINT32  DevFn,
  IN UINT32  Where,
  IN UINT32  Val
  )
{
  MmioWrite32 (MAC + MAC_CFGNUM, (DevFn & 0xFF) | ((Bus & 0xFF) << 8) | (0xFU << 16) | BIT20);
  MmioWrite32 (MAC + MAC_CFG_WIN + (Where & 0xFFC), Val);
}

STATIC
UINT32
FindCap (
  IN UINT32  Bus,
  IN UINT32  DevFn,
  IN UINT32  Id
  )
{
  UINT32  Ptr;
  UINT32  H;
  UINTN   k;

  Ptr = CfgRd (Bus, DevFn, 0x34) & 0xFC;
  for (k = 0; (k < 24) && (Ptr >= 0x40); k++) {
    H = CfgRd (Bus, DevFn, Ptr);
    if ((H & 0xFF) == Id) {
      return Ptr;
    }

    Ptr = (H >> 8) & 0xFC;
  }

  return 0;
}

// ---- B1～B3：connv3 上電（mt6991_pmic.c／mt6991_pinctrl.c）＋Wi-Fi 重置腳 ----

STATIC
VOID
WfConnv3PowerOn (
  VOID
  )
{
  mPowered = TRUE;
  Log (C_WHITE, "WF2 B1 >pins init: wf_rst=0 PERST=0 pmic_en=0");
  PinMode (PIN_WF_RST, 0);                          // wifi "wf_rst_off"
  PinOut (PIN_WF_RST, 0);
  PinMode (PIN_PERST, 0);                           // pcie0 "init"
  PinOut (PIN_PERST, 0);
  PinMode (PIN_CLKREQ, 0);
  PinPull (PIN_CLKREQ, TRUE);
  PinInput (PIN_CLKREQ);
  PinMode (PIN_POR, 0);                             // "connsys-pin-por-reset-done"
  PinOut (PIN_POR, 0);
  PinMode (PIN_COMBO1, 0);                          // "connsys-combo-gpio-init"
  PinPull (PIN_COMBO1, FALSE);
  PinMode (PIN_COMBO2, 0);
  PinPull (PIN_COMBO2, FALSE);
  PinMode (PIN_DFD, 0);                             // "connsys-pin-dfd-init"
  PinMode (PIN_FAULTB, 0);                          // "connsys-pin-pmic-faultb-default"
  PinPull (PIN_FAULTB, FALSE);
  PinInput (PIN_FAULTB);
  gBS->Stall (20000);
  PinMode (PIN_PMIC_EN, 0);                         // "connsys-pin-pmic-en-clr"
  PinOut (PIN_PMIC_EN, 0);
  gBS->Stall (100000);                              // power recycle 保持

  Log (C_WHITE, "WF2 B2 >MT6376 on: GPIO250=1, FAULTB pull-up");
  gBS->Stall (30000);
  PinOut (PIN_PMIC_EN, 1);                          // "connsys-pin-pmic-en-set"
  gBS->Stall (20000);
  PinPull (PIN_FAULTB, TRUE);                       // "connsys-pin-pmic-faultb-enable"
  PinInput (PIN_FAULTB);
  PinPull (PIN_COMBO1, TRUE);                       // "connsys-combo-gpio-pre-on"
  PinPull (PIN_COMBO2, TRUE);
  PinOut (PIN_DFD, 0);                              // "connsys-pin-dfd-release"
  gBS->Stall (60000);                               // 累計距 B1 ≥200 ms（wf_rst 最短間隔）
  Log (
    (PinLevel (PIN_FAULTB) != 0) ? C_GREEN : C_RED,
    "WF2 B2 pmic_en=%u FAULTB=%u (1=ok)",
    PinLevel (PIN_PMIC_EN),
    PinLevel (PIN_FAULTB)
    );

  Log (C_WHITE, "WF2 B3 >wf_rst=1 (GPIO249)");
  PinOut (PIN_WF_RST, 1);                           // wifi "wf_rst_on"
  gBS->Stall (50000);
  Log (C_WHITE, "WF2 B3 wf_rst=%u", PinLevel (PIN_WF_RST));
}

// ---- B4：PCIe0 電源域、時脈、重置、PHY（phy-mtk-pcie mt6991：RC 分支＋sphy3 校正＋short-reach）----

STATIC
BOOLEAN
WfPciePowerUp (
  VOID
  )
{
  UINT32  T;
  UINT32  E0;
  UINT32  E1;

  Log (C_WHITE, "WF2 B4 >MAC reset release");
  MmioWrite32 (PEXT_RST_CLR, RST_MAC);
  if (!PdOn (SPM_PEXTP_MAC0, PWR_SRAM_PDN, PWR_SRAM_PDN_ACK, BP_MAC0, "MAC0")) {
    return FALSE;
  }

  Log (C_WHITE, "WF2 B4 >clocks ck_tl_sel + MAC gates");
  if ((MmioRead32 (CLK_CFG_15) & TL_SEL_PDN) != 0) {
    MmioWrite32 (CLK_CFG_15_CLR, TL_SEL_PDN);
  }

  (VOID)WaitMask32 (CLK_FENC_MON1, TL_SEL_FENC, TL_SEL_FENC, 1000, &T);
  MmioWrite32 (PEXT_CG_CLR, CG_MAC);
  MmioWrite32 (PEXT_RST_CLR, RST_PHY);
  if (!PdOn (SPM_PEXTP_PHY0, 0, 0, BP_PHY0, "PHY0")) {
    return FALSE;
  }

  MmioWrite32 (PEXT_CG_CLR, CG_PHY);
  Log (
    C_WHITE,
    "WF2 B4 CG=%08x CFG15=%08x FENC1=%08x",
    MmioRead32 (PEXT_CG_STA),
    MmioRead32 (CLK_CFG_15),
    MmioRead32 (CLK_FENC_MON1)
    );

  Log (C_WHITE, "WF2 B4 >PHY RC init");
  Fld32 (PHY_CKM + 0x38, 21, 16, 0x4);              // RG_CKM_BIAS_WAIT_PRD＝4 µs
  Fld32 (PHY_SIF + 0x38, 7, 2, 0x3F);               // TPLL_SET_STB_T_SEL
  Fld32 (PHY_SIF + 0x38, 9, 8, 0x3);                // TPLL_PWE_ON_STB_T_SEL
  Fld32 (PHY_SIF + 0xF4, 13, 12, 0x3);              // TPLL_ISO_EN_STB_T_SEL
  Fld32 (PHY_SIF + 0x30, 25, 16, 0x0);              // CKBG_STAL_STB_T_SEL
  MmioAnd32 (PHY_SIF + 0x50, ~(UINT32)BIT14);       // CKM_EN_L1S1
  MmioAnd32 (PHY_SIF + 0x20, ~(UINT32)BIT17);       // BYPASS_PIPE_RST_RC
  Fld32 (PHY_SIF + 0x902C, 7, 0, 0xF1);             // TPLL1_RESERVE_0
  Fld32 (PHY_SIF + 0xA06C, 14, 13, 0x1);            // AEQ_CTLE_ERR_TYPE H15_H25
  MmioOr32 (PHY_SIF + 0xA034, BIT15);               // LN_RX_FE
  Fld32 (PHY_SIF + 0x30E8, 14, 12, 0x1);            // RX_LF_CTLE_CSEL_GEN4
  Fld32 (PHY_SIF + 0x50F0, 3, 0, 0xD);              // GEN1/2/3_CTLE1_CSEL
  Fld32 (PHY_SIF + 0x50F0, 7, 4, 0xD);
  Fld32 (PHY_SIF + 0x50F0, 11, 8, 0xD);
  Fld32 (PHY_SIF + 0x6004, 21, 16, 0x16);           // AEQ_EGEQ_RATIO_GEN3/4
  Fld32 (PHY_SIF + 0x6004, 29, 24, 0x16);
  Fld32 (PHY_SIF + 0xB004, 13, 8, 0xA);             // TX_MGX_PX C0／CP1／CM1
  Fld32 (PHY_SIF + 0xB004, 21, 16, 0x2);
  Fld32 (PHY_SIF + 0xB008, 13, 8, 0xB);
  Fld32 (PHY_SIF + 0xB008, 21, 16, 0x1);
  Fld32 (PHY_SIF + 0xB00C, 13, 8, 0xC);
  Fld32 (PHY_SIF + 0xB010, 13, 8, 0xB);
  Fld32 (PHY_SIF + 0xB010, 5, 0, 0x1);
  Fld32 (PHY_SIF + 0xB014, 13, 8, 0xB);
  Fld32 (PHY_SIF + 0xB014, 5, 0, 0x1);
  Fld32 (PHY_SIF + 0xB018, 13, 8, 0xA);
  Fld32 (PHY_SIF + 0xB018, 5, 0, 0x2);

#if WF_USE_EFUSE
  E0 = MmioRead32 (EFUSE_PCIE0);
  E1 = MmioRead32 (EFUSE_PCIE0 + 4);
#else
  E0 = 0;                                           // v0.5：不讀 efuse → 無校正值預設
  E1 = 0;
#endif
  if (E0 != 0) {
    Fld32 (PHY_SIF + 0x9060, 5, 0, E0 & 0x3F);              // GLB_BIAS_INTR_CTRL
    Fld32 (PHY_SIF + 0x90C0, 9, 6, (E0 >> 6) & 0xF);        // GLB_BIAS_V2V_VTRIM
    Fld32 (PHY_CKM + 0xD4, 19, 16, (E0 >> 10) & 0xF);       // CKTX_IMPSEL_PMOS
    Fld32 (PHY_CKM + 0xD4, 23, 20, (E0 >> 14) & 0xF);       // CKTX_IMPSEL_NMOS
    Fld32 (PHY_CKM + 0xD4, 27, 24, (E0 >> 18) & 0xF);       // CKTX_IMPSEL_SW(RMID)
    Fld32 (PHY_SIF + 0xA00C, 20, 16, (E0 >> 22) & 0x1F);    // LN0_TX_RSWN_IMPSEL
    Fld32 (PHY_SIF + 0xA0A8, 6, 2, E1 & 0x1F);              // RX_LEQ_RL_CTLE_CAL
    Fld32 (PHY_SIF + 0xA0A8, 11, 7, (E1 >> 5) & 0x1F);      // RX_LEQ_RL_VGA_CAL
    Fld32 (PHY_SIF + 0xA0A8, 23, 19, (E1 >> 10) & 0x1F);    // RX_LEQ_RL_DFE_CAL
    Fld32 (PHY_SIF + 0xA0A0, 15, 12, (E1 >> 15) & 0xF);     // RX_IMPSEL
    Fld32 (PHY_SIF + 0xA0A0, 4, 0, (E1 >> 20) & 0x1F);      // TX_IMPSEL_PMOS
    Fld32 (PHY_SIF + 0xA0A0, 11, 7, (E1 >> 25) & 0x1F);     // TX_IMPSEL_NMOS
  } else {
    Fld32 (PHY_SIF + 0xA0A0, 4, 0, 0xA);                    // 無校正值的 EM 預設
    Fld32 (PHY_SIF + 0xA0A0, 11, 7, 0x9);
  }

  Fld32 (PHY_SIF + 0xA000, 31, 16, 0x8);            // short-reach：LN_TX_RESERVE
  Fld32 (PHY_SIF + 0xA06C, 14, 13, 0x0);            // AEQ_CTLE_ERR_TYPE H15
  Fld32 (PHY_SIF + 0x60A4, 7, 1, 0x7F);             // AEQ_OFORCE_GEN3／GEN4
  Fld32 (PHY_SIF + 0x60A4, 19, 13, 0x7F);
  MmioOr32 (PHY_SIF + 0x3074, BIT23 | BIT14 | BIT6);// FRC_RX_AEQ_DFETP1/2/3
  MmioOr32 (PHY_SIF + 0x3070, BIT29 | BIT21);       // FRC_RX_AEQ_DFETP4/5
  MmioOr32 (PHY_SIF + 0x6094, BIT6 | BIT7);         // RX_CDR_DLY_OFF_GEN3/4
  Log (
    C_WHITE,
    "WF2 B4 PHY cal=%a G20=%08x G38=%08x A0A0=%08x",
    (E0 != 0) ? "efuse" : "dflt",
    MmioRead32 (PHY_SIF + 0x20),
    MmioRead32 (PHY_SIF + 0x38),
    MmioRead32 (PHY_SIF + 0xA0A0)
    );

  PinMode (PIN_PERST, 1);                           // pcie0 "default"：m1＋上拉
  PinPull (PIN_PERST, TRUE);
  PinMode (PIN_CLKREQ, 1);
  PinPull (PIN_CLKREQ, TRUE);
  return TRUE;
}

// ---- B5～B6：MAC startup（mtk_pcie_startup_port＋mt6991_data）----

STATIC
BOOLEAN
WfPcieStartup (
  OUT UINT32  *LinkUs
  )
{
  UINT32  V;
  UINT32  T;
  UINT32  Lt[5];
  UINTN   k;

  ZeroMem (Lt, sizeof (Lt));
  Log (C_WHITE, "WF2 B5 >MAC RC mode / 26M / pre_init");
  MmioOr32 (MAC + MAC_SETTING, BIT0);               // PCIE_RC_MODE
  V = MmioRead32 (MAC + MAC_PCI_IDS_1);
  MmioWrite32 (MAC + MAC_PCI_IDS_1, (V & 0xFF) | 0x06040000);

  MmioOr32 (PEXT_REQ_CTRL, REQ_26M_FORCE_ON);       // clkbuf_force_26m（port0 用 BBCK2）
  V = MmioRead32 (RC_M00_CFG (RC_SUB_PCIE));        // clkbuf_srclken_ctrl("RC_FPM_REQ", 7)
  V |= RC_SW_SRCLKEN_EN;
  V &= ~RC_SW_RC_REQ_MASK;
  V |= RC_SW_FPM_EN;
  MmioWrite32 (RC_M00_CFG (RC_SUB_PCIE), V);
  gBS->Stall (400);

  MmioOr32 (MAC + MAC_RESOURCE_CTRL, BIT10);        // pre_init_6991：APSRC_ACK
  MmioOr32 (MAC + MAC_AXI_IF_CTRL, BIT12);          // AXI0_SLV_RESP_MASK
  MmioWrite32 (MAC + MAC_WCPL_TIMEOUT, 0x4);        // WCPL 4 ms
  Fld32 (MAC + MAC_RESOURCE_CTRL, 7, 0, 0xA);       // SYS_CLK_RDY_TIME 10 µs
  MmioAnd32 (PEXT_CLOCK_CON, ~(UINT32)CK_P0_LOWPOWER_SEL);
  MmioOr32 (MAC + MAC_AXI_IF_CTRL, BIT28);          // SW_CPLTO_DATA_SEL（port0）
  MmioOr32 (PEXT_REQ_CTRL, REQ_26M_BYPASS);         // RG_PCIE26M_BYPASS

  MmioAnd32 (MAC + MAC_INT_EN, ~(UINT32)(BIT24 | BIT25 | BIT26 | BIT27));   // 遮 INTx
  V = MmioRead32 (MAC + MAC_MISC_CTRL);             // dvfs-req-dis
  V &= ~(UINT32)BIT1;
  V |= BIT12;
  MmioWrite32 (MAC + MAC_MISC_CTRL, V);

  V = (MmioRead32 (MAC + MAC_BASE_CONF) >> 8) & 0xFF;
  if ((V & BIT3) != 0) {                            // 支援 Gen4 → 0x80[14:12]=7、LNKCTL2[3:0]=4
    Fld32 (MAC + MAC_SETTING, 14, 12, 0x7);
    MmioWrite32 (MAC + MAC_CFGNUM, (0xFU << 16) | BIT20);
    Fld32 (MAC + MAC_LNKCTL2, 3, 0, 0x4);
  }

  Log (
    C_WHITE,
    "WF2 B5 SET=%08x RQ=%08x sub7=%08x spd=%02x",
    MmioRead32 (MAC + MAC_SETTING),
    MmioRead32 (PEXT_REQ_CTRL),
    MmioRead32 (RC_M00_CFG (RC_SUB_PCIE)),
    V
    );

  Log (C_WHITE, "WF2 B5 >reset assert 50ms, release, PERST# release");
  V  = MmioRead32 (MAC + MAC_RST_CTRL);
  V |= BIT0 | BIT1 | BIT2 | BIT3;
  MmioWrite32 (MAC + MAC_RST_CTRL, V);
  gBS->Stall (50000);
  V &= ~(UINT32)(BIT0 | BIT1 | BIT2);
  MmioWrite32 (MAC + MAC_RST_CTRL, V);
  gBS->Stall (50000);
  V &= ~(UINT32)BIT3;
  MmioWrite32 (MAC + MAC_RST_CTRL, V);

  if (WaitMask32 (MAC + MAC_LINK, BIT8, BIT8, 100000, &T)) {
    *LinkUs = T;
    return TRUE;
  }

  for (k = 0; k < ARRAY_SIZE (Lt); k++) {
    gBS->Stall (180000);
    Lt[k] = MmioRead32 (MAC + MAC_LTSSM);
    if ((MmioRead32 (MAC + MAC_LINK) & BIT8) != 0) {
      *LinkUs = 100000 + (UINT32)(k + 1) * 180000;
      return TRUE;
    }
  }

  Log (
    C_RED,
    "WF2 B5 LINK DOWN ltssm %08x %08x %08x %08x %08x",
    Lt[0],
    Lt[1],
    Lt[2],
    Lt[3],
    Lt[4]
    );
  Log (
    C_RED,
    "WF2 B5 LINK=%08x RST=%08x BASIC=%08x RES=%08x",
    MmioRead32 (MAC + MAC_LINK),
    MmioRead32 (MAC + MAC_RST_CTRL),
    MmioRead32 (MAC + MAC_BASIC_STATUS),
    MmioRead32 (MAC + MAC_RES_STATUS)
    );
  *LinkUs = 0;
  return FALSE;
}

STATIC
VOID
WfPcieEnumerate (
  VOID
  )
{
  UINTN   i;
  UINT32  V;
  UINT32  Cap;
  UINT32  Ep;
  UINT32  Sta;

  for (i = 0; i < 8; i++) {                         // mtk_pcie_enable_msi
    MmioWrite32 (MAC + MAC_MSI_SET_BASE + i * 0x10, (UINT32)(MAC + MAC_MSI_SET_BASE + i * 0x10));
    MmioWrite32 (MAC + MAC_MSI_ADDR_HI + i * 4, 0);
  }

  MmioOr32 (MAC + MAC_MSI_SET_EN, 0xFF);
  MmioOr32 (MAC + MAC_INT_EN, 0xFF00);
  MmioOr32 (MAC + MAC_INT_EN, BIT16);               // AXI post error

  MmioWrite32 (MAC + MAC_CFGNUM, (0xFU << 16) | BIT20);
  Fld32 (MAC + MAC_DEV2_CTL_STS, 3, 0, 0x2);        // CPLTO 4 ms（範圍 R2）
  Fld32 (MAC + MAC_AXI_IF_CTRL, 25, 16, 4);

  MmioWrite32 (MAC + MAC_TRANS_TABLE + 0x00, PCIE_MEM_BASE | PCIE_MEM_ATR);
  MmioWrite32 (MAC + MAC_TRANS_TABLE + 0x04, 0);
  MmioWrite32 (MAC + MAC_TRANS_TABLE + 0x08, PCIE_MEM_BASE);
  MmioWrite32 (MAC + MAC_TRANS_TABLE + 0x0C, 0);
  MmioWrite32 (MAC + MAC_TRANS_TABLE + 0x10, 0);

  Cap = FindCap (0, 0, 0x10);
  Sta = (Cap != 0) ? (CfgRd (0, 0, Cap + 0x10) >> 16) : 0;
  Log (
    C_WHITE,
    "WF2 B6 RC id=%08x cls=%08x cap=%02x lnk Gen%u x%u",
    CfgRd (0, 0, 0x00),
    CfgRd (0, 0, 0x08),
    Cap,
    Sta & 0xF,
    (Sta >> 4) & 0x3F
    );

  CfgWr (0, 0, 0x18, 0x00010100);                   // primary 0／secondary 1／subordinate 1
  V = CfgRd (0, 0, 0x18);

  Ep = 0xFFFFFFFF;
  for (i = 0; i < 100; i++) {                       // CRS／未就緒重試 100 ms
    Ep = CfgRd (1, 0, 0x00);
    if ((Ep != 0xFFFFFFFF) && (Ep != 0) && (Ep != 0xFFFF0001)) {
      break;
    }

    gBS->Stall (1000);
  }

  Log (
    (Ep == 0x665314C3) ? C_GREEN : C_YELLOW,
    "WF2 B6 EP id=%08x cls=%08x bus=%08x try=%u",
    Ep,
    CfgRd (1, 0, 0x08),
    V,
    (UINT32)i
    );
  Log (
    C_WHITE,
    "WF2 B6 EP cmd=%08x b0=%08x b1=%08x b2=%08x",
    CfgRd (1, 0, 0x04),
    CfgRd (1, 0, 0x10),
    CfgRd (1, 0, 0x14),
    CfgRd (1, 0, 0x18)
    );
  Cap = FindCap (1, 0, 0x10);
  Sta = (Cap != 0) ? (CfgRd (1, 0, Cap + 0x10) >> 16) : 0;
  Log (
    C_WHITE,
    "WF2 B6 EP sub=%08x cap=%02x lnk Gen%u x%u",
    CfgRd (1, 0, 0x2C),
    Cap,
    Sta & 0xF,
    (Sta >> 4) & 0x3F
    );
}


// ======================================================================
//  WF3：BAR 定址＋經 BAR0 讀 MT6653 晶片暫存器、driver own
// ======================================================================

STATIC
UINT64
BarSize64 (
  IN  UINT32  Off,
  OUT UINT32  *Type
  )
{
  UINT32  Lo;
  UINT32  Hi;
  UINT32  MLo;
  UINT32  MHi;
  UINT64  Mask;

  Lo    = CfgRd (1, 0, Off);
  Hi    = CfgRd (1, 0, Off + 4);
  *Type = Lo & 0xF;
  CfgWr (1, 0, Off, 0xFFFFFFFF);
  MLo = CfgRd (1, 0, Off);
  CfgWr (1, 0, Off + 4, 0xFFFFFFFF);
  MHi = CfgRd (1, 0, Off + 4);
  CfgWr (1, 0, Off, Lo);
  CfgWr (1, 0, Off + 4, Hi);
  if (((Lo & 0x6) != 0x4) || (((MLo & ~0xFU) == 0) && (MHi == 0))) {
    return 0;                                       // 不是 64 位元記憶體 BAR 或未實作
  }

  Mask = LShiftU64 ((UINT64)MHi, 32) | (MLo & ~0xFU);
  return (~Mask) + 1;
}

STATIC
UINT32
ChipRd (
  IN UINT32  Off
  )
{
  if ((mBar0 == 0) || ((UINT64)Off + 4 > mBar0Size)) {
    return 0xDEADBEEF;
  }

  return MmioRead32 ((UINTN)mBar0 + Off);
}

STATIC
VOID
ChipWr (
  IN UINT32  Off,
  IN UINT32  Val
  )
{
  if ((mBar0 != 0) && ((UINT64)Off + 4 <= mBar0Size)) {
    MmioWrite32 ((UINTN)mBar0 + Off, Val);
  }
}


STATIC
VOID
WfDmaDump (
  VOID
  )
{
  STATIC CONST UINT8  TxR[] = { 0, 15, 16 };
  UINTN               k;
  UINT32              B;

  Log (
    C_WHITE,
    "WF4 DMA STA=%08x ENA=%08x GLO=%08x E0=%08x E1=%08x",
    ChipRd (0xD4200),
    ChipRd (0xD4204),
    ChipRd (0xD4208),
    ChipRd (0xD42B0),
    ChipRd (0xD42B4)
    );
  Log (
    C_WHITE,
    "WF4 DMA RSTDTX=%08x RSTDRX=%08x MON=%08x WAKE=%08x",
    ChipRd (0xD420C),
    ChipRd (0xD4280),
    ChipRd (0xE0B10),
    ChipRd (0xE01A0)
    );
  for (k = 0; k < ARRAY_SIZE (TxR); k++) {
    B = 0xD4300 + (UINT32)TxR[k] * 0x10;
    Log (
      C_WHITE,
      "WF4 T%02u %08x %08x %08x %08x X=%08x",
      (UINT32)TxR[k],
      ChipRd (B),
      ChipRd (B + 4),
      ChipRd (B + 8),
      ChipRd (B + 12),
      ChipRd (0xD4600 + (UINT32)TxR[k] * 4)
      );
  }

  for (k = 0; k < 4; k++) {
    B = 0xD4500 + (UINT32)k * 0x10;
    Log (
      C_WHITE,
      "WF4 R%02u %08x %08x %08x %08x X=%08x",
      (UINT32)k,
      ChipRd (B),
      ChipRd (B + 4),
      ChipRd (B + 8),
      ChipRd (B + 12),
      ChipRd (0xD4680 + (UINT32)k * 4)
      );
  }

  Log (
    C_WHITE,
    "WF4 TOPON 1600=%08x 1604=%08x 1608=%08x 160C=%08x",
    ChipRd (0xC1600),
    ChipRd (0xC1604),
    ChipRd (0xC1608),
    ChipRd (0xC160C)
    );
}


// ======================================================================
//  WF5：W4a MCU 命令通道（PATCH_SEMAPHORE_CONTROL 一來一回）
// ======================================================================

#define WD_GLO           0xD4208
#define WD_GLO_EXT1      0xD42B4
#define WD_RST_DTX       0xD420C
#define WD_RST_DRX       0xD4280
#define WD_HOSTCFG       0xD7030                       // chip 0x20027030（mt6653WpdmaConfig 寫 1）
#define WD_TXR(r)        (0xD4300 + (r) * 0x10)        // CTRL0 base、+4 cnt、+8 CIDX、+C DIDX
#define WD_RXR(r)        (0xD4500 + (r) * 0x10)
#define WD_TXEXT(r)      (0xD4600 + (r) * 4)
#define WD_RXEXT(r)      (0xD4680 + (r) * 4)
#define WD_RING_CMD      15
#define WD_RING_EVT      7                             // MT6653：EVT＝RX7
#define WD_RX_FIRST      4                             // RX4～RX7 都備妥
#define WD_RX_N          4
#define WD_NRX           4                             // 每個 RX 環 4 格
#define WD_NCMD          8                             // TX15 8 格（init 命令，port 6）
#define WD_RING_DL       16                            // TX16（u2TxFwDlPort=7，CID 0 裸資料）
#define WD_NDL           8
#define WD_RXBUF         4096
#define WD_RXBUF_MAX     4096
#define WD_CHUNK         2048                          // CMD_PKT_SIZE_FOR_IMAGE
#define WD_PAGES         152                           // v0.21：36 → 152（加 TX0／RX4 資料環）
#define OFF_TX0D         0x24000                       // v0.21：TX0 desc×128（資料，Windows 用）
#define WD_NTX0          128
#define OFF_RX4D         0x24800                       // v0.21：RX4 desc×48（取代 OFF_RXD 的第 0 組）
#define WD_NRX4          48
#define OFF_TX0BUF       0x25000                       // v0.21：TX0 每格 2 KB（到 0x65000）
#define WD_TX0BUF        0x800
#define OFF_RX4BUF       0x65000                       // v0.21：RX4 每格 4 KB（到 0x95000）
#define WD_DMASHDL       0xD6000                       // chip 0x20026000（WF_HIF_DMASHDL_TOP）
#define OFF_TXCMD        0x0000                        // TX15 desc×8
#define OFF_TXDL         0x0200                        // TX16 desc×8
#define OFF_RXD          0x0100                        // RX4～7 desc（每環 0x40）
#define OFF_RXBUF        0x14000                       // RX 緩衝 16×4 KB（到 0x24000＝36 頁）
#define OFF_TXBUF        0x9000                        // TX15 每格緩衝 8×0x900
#define OFF_DLBUF        0x10000                       // TX16 每格緩衝 8×0x800（到 0x14000＝20 頁）
#define OFF_HANDOFF      0x1000                        // v0.20：交接區塊 KWH1（0x280～0x8FFF 原本沒用）
#define KWH_MAGIC        0x3148574BU                   // 'K' 'W' 'H' '1'
#define KWH_VERSION      2                             // v0.21：2＝多 TX0／RX4 版面與 PHY action 結果
#define KWH_SIZE         0x100
#if WF_HANDOFF
#define WF_MEMTYPE       EfiReservedMemoryType         // 交給 Windows 後仍被 DMA 使用 → 不可讓 OS 回收
#else
#define WF_MEMTYPE       EfiBootServicesData
#endif
#define GLO_TX_EN        BIT0
#define GLO_RX_EN        BIT2
#define GLO_MT6653       0x5030B850U                   // mt6653WpdmaConfig 的 GLO_CFG（不含 TX/RX_EN）
#define DESC_DONE        BIT31
#define DESC_LS0         BIT30
#define EID_CMD_RESULT   0x01
#define EID_PATCH_SEMA   0x04

STATIC CONST UINT32  mRxExt[] = {                      // RX4～RX13（mt6653WfdmaManualPrefetch）
  0x00000008, 0x00800008, 0x01000008, 0x01800004, 0x01C00004,
  0x02000008, 0x02800008, 0x03000008, 0x03800004, 0x03C00004
};
STATIC CONST UINT32  mTxExtIdx[] = { 16, 0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 14, 15 };
STATIC CONST UINT32  mTxExtVal[] = {
  0x04000004, 0x04000010, 0x05000010, 0x06000010, 0x07000010, 0x08000004, 0x08400004,
  0x08800008, 0x09000008, 0x09800008, 0x0A000008, 0x0A800004, 0x0AC00004, 0x0B000004
};
STATIC CONST EFI_GUID  mPatchGuid = {
  0xD464E1CC, 0xE54D, 0x4B4B, { 0xAA, 0xBC, 0x1C, 0xBC, 0x2C, 0xE7, 0x47, 0x03 }
};

STATIC UINT8   *mDmaBase = NULL;
STATIC UINT32  mCmdIdx   = 0;
STATIC UINT32  mDlIdx    = 0;
STATIC UINT8   mEvt[WD_RXBUF_MAX];
STATIC UINT32  mEvtLen   = 0;
STATIC UINT32  mRxIdx    = 0;
STATIC UINT32  mRxDIdx[3] = { 0, 0, 0 };              // RX4～RX6 消耗位置
STATIC UINT8   mSeq      = 0;
STATIC BOOLEAN mPatchOk  = FALSE;
STATIC UINT8   *mEmi     = NULL;                       // MCU EMI（對齊後）
STATIC EFI_PHYSICAL_ADDRESS  mEmiMem = 0;
STATIC BOOLEAN mFwMissing = FALSE;                      // WF8 找不到韌體檔 → RTB 後自動從 USB 搬到 ESP
STATIC BOOLEAN mNvMissing = FALSE;                      // v0.20：ESP 沒有 NVRAM（WIFI）→ 也啟動自動搬檔
STATIC EFI_EVENT mCopyTimer = NULL;
STATIC UINT32  mCopyTicks = 0;
#define WF_NFILES        3
STATIC CONST CHAR16  *mFwNames[WF_NFILES] = {
  L"WIFI_MT6653_PHY_RAM_CODE_2g2a_1.bin",
  L"WIFI_RAM_CODE_MT6653_2g2a_1.bin",
  L"WIFI"                                               // NVRAM（手機 /mnt/vendor/nvdata/APCFG/APRDEB/WIFI）
};
STATIC UINT8   *mNv      = NULL;                        // NVRAM 檔內容（WF8 讀入）
STATIC UINTN   mNvLen    = 0;
STATIC UINT8   mMac[6]   = { 0x02, 0x4B, 0x4C, 0x4D, 0x54, 0x01 };   // 本機 MAC（NVRAM 有效時改用 NVRAM 的）
STATIC UINT32  mCountry  = 0x5754;                       // 'T'|'W'<<8（rlmDomainAlpha2ToU32）
STATIC UINT32  mFlags    = 0;                            // 交接旗標（KWH_F_*）
STATIC BOOLEAN mHandoff  = FALSE;                        // TRUE＝成功交接：不收電、不釋放 DMA/EMI
STATIC UINT32  mApCount  = 0;
STATIC UINT32  mAp5g     = 0;
STATIC UINT32  mPhyFlags = 0;                            // v0.21：b0 COM_FEM 送出、b1 COM_FEM st0、b2 CAL 送出、b3 CAL st0、b4 跳過、b5 FEM 檔
STATIC UINT32  mPhyCal   = 0;                            // v0.21：CAL 回應 ucEvent<<8 | status
// v0.22：原廠 wlanSendPhyActionV2 在 klimt 上實際送出的 PHY action（Android dmesg DUMP32，618 B；connfem SKU
//        'qm42655_qm45655_2g2a_o12u'）：{0x556789AA, 1, 1, 0} + TLV{2, 0x260} + 606 B
STATIC CONST UINT8  mFemSkuKlimt[618] = {
  0xAA, 0x89, 0x67, 0x55, 0x01, 0x01, 0x00, 0x00, 0x02, 0x00, 0x60, 0x02, 0x01, 0x02, 0x20, 0x01,
  0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x05, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x04, 0x03, 0x02, 0x04, 0x0E, 0x00, 0x00, 0x0F, 0x00, 0x08, 0x10, 0x00, 0x11, 0x0A, 0x12, 0x02,
  0x20, 0x07, 0x21, 0x09, 0x22, 0x05, 0x23, 0x0B, 0x24, 0x03, 0x25, 0x0D, 0x26, 0x01, 0x9F, 0x0C,
  0x90, 0x04, 0x91, 0x0E, 0x92, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x04, 0x0A, 0x0B, 0x0C, 0x01, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x10, 0x0A, 0x11, 0x08, 0x12, 0x02,
  0x20, 0x07, 0x21, 0x04, 0x22, 0x05, 0x23, 0x03, 0x24, 0x06, 0x25, 0x01, 0x90, 0x0F, 0x91, 0x03,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x50, 0x00, 0x04, 0x03, 0x04, 0x00, 0x00, 0x02, 0x05, 0x00, 0x00, 0x04, 0x06, 0x00, 0x00,
  0x0E, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x51, 0x00, 0x04,
  0x03, 0x12, 0x00, 0x00, 0x02, 0x13, 0x00, 0x00, 0x04, 0x14, 0x00, 0x00, 0x0E, 0x15, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0xFF, 0x01, 0x04, 0x0A, 0x08, 0x00, 0x00,
  0x0B, 0x09, 0x00, 0x00, 0x0C, 0x0A, 0x00, 0x00, 0x01, 0x0B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x11, 0xFF, 0x01, 0x04, 0x0A, 0x0E, 0x00, 0x00, 0x0B, 0x0F, 0x00, 0x00,
  0x0C, 0x10, 0x00, 0x00, 0x01, 0x11, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x03, 0x02, 0xCC, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01, 0x10, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x10, 0x11, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x02, 0x07, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x03, 0x00, 0x00,
  0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x10, 0x12,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x06, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x02, 0x02, 0x66, 0x00, 0x85, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
STATIC UINT32  mShdl     = 0;                            // v0.21：DMASHDL 初始化後 0x20026008 讀回值
STATIC BOOLEAN mUniPhase = FALSE;                        // v0.21：N9 起來後 EID 04＝FwLog2Host（之前是 PATCH_SEMA）
STATIC UINT32  mLogLines = 0;                            // v0.21：已印的韌體 log 行數
STATIC UINT32  mLogTotal = 0;                            // v0.21：韌體 log 事件總數
#define WF_LOG_MAX       80

// v0.21：RX4 用新的 48 格環，RX5～RX7 照舊（OFF_RXD + r×0x40、4 格）
STATIC
UINT32
RxCount (
  IN UINT32  r
  )
{
  return (r == 0) ? WD_NRX4 : WD_NRX;
}

STATIC
UINT8 *
RxDescP (
  IN UINT32  r,
  IN UINT32  Idx
  )
{
  return (r == 0) ? (mDmaBase + OFF_RX4D + Idx * 16) : (mDmaBase + OFF_RXD + r * 0x40 + Idx * 16);
}

STATIC
UINT8 *
RxBufP (
  IN UINT32  r,
  IN UINT32  Idx
  )
{
  return (r == 0) ? (mDmaBase + OFF_RX4BUF + Idx * WD_RXBUF) : (mDmaBase + OFF_RXBUF + (r * WD_NRX + Idx) * WD_RXBUF);
}

// v0.21：原廠 mt6653DmashdlInit＋rMt6653DmashdlCfg（.data，992 B）
//   PLE/PSE 最大頁 0x1C [11:0]=1 [27:16]=24；refill 0x10 bit(16+g)：g0～5 開、其餘關；
//   群組 0x20+4g＝min 16｜max<<16（g0～5 1168、g15 48、其餘 0）；佇列→群組 0x60（每佇列 4 bit）；
//   優先權→群組 0x70（0～15 對 0～15）；slot arbiter 0x0C b16 關；optional 0x08＝0x70000000｜5<<16｜0x800F
STATIC CONST UINT16  mShdlMax[16] = { 1168, 1168, 1168, 1168, 1168, 1168, 0, 0, 0, 0, 0, 0, 0, 0, 0, 48 };
STATIC CONST UINT8   mShdlQ2G[32] = {
  0, 0, 0, 4, 1, 1, 1, 4, 2, 2, 2, 4, 3, 3, 3, 4, 5, 0, 0, 0, 5, 0, 0, 0, 0, 0, 0, 0, 5, 0, 0, 0
};

STATIC
VOID
WfDmashdlInit (
  VOID
  )
{
  UINT32  V;
  UINT32  g;
  UINT32  q;

  V = ChipRd (WD_DMASHDL + 0x1C);
  ChipWr (WD_DMASHDL + 0x1C, (V & ~0x0FFF0FFFU) | 1U | (24U << 16));
  V = ChipRd (WD_DMASHDL + 0x10);
  for (g = 0; g < 16; g++) {
    if (g < 6) {
      V &= ~(BIT16 << g);
    } else {
      V |= (BIT16 << g);
    }
  }

  ChipWr (WD_DMASHDL + 0x10, V);
  for (g = 0; g < 16; g++) {
    ChipWr (WD_DMASHDL + 0x20 + g * 4, 16U | ((UINT32)mShdlMax[g] << 16));
  }

  for (q = 0; q < 32; q += 8) {
    V = 0;
    for (g = 0; g < 8; g++) {
      V |= (UINT32)mShdlQ2G[q + g] << (g * 4);
    }

    ChipWr (WD_DMASHDL + 0x60 + (q / 8) * 4, V);
  }

  ChipWr (WD_DMASHDL + 0x70, 0x76543210U);
  ChipWr (WD_DMASHDL + 0x74, 0xFEDCBA98U);
  ChipWr (WD_DMASHDL + 0x0C, ChipRd (WD_DMASHDL + 0x0C) & ~BIT16);
  ChipWr (WD_DMASHDL + 0x08, 0x70000000U | (5U << 16) | 0x800FU);
  mShdl = ChipRd (WD_DMASHDL + 0x08);
  Log (
    C_WHITE,
    "WF5 DMASHDL 08=%08x 0C=%08x 10=%08x 1C=%08x 20=%08x 60=%08x",
    mShdl,
    ChipRd (WD_DMASHDL + 0x0C),
    ChipRd (WD_DMASHDL + 0x10),
    ChipRd (WD_DMASHDL + 0x1C),
    ChipRd (WD_DMASHDL + 0x20),
    ChipRd (WD_DMASHDL + 0x60)
    );
}
#define KWH_F_PATCH      BIT0
#define KWH_F_READY      BIT1
#define KWH_F_NICCAP     BIT2
#define KWH_F_DOMAIN     BIT3
#define KWH_F_NVRAM      BIT4
#define KWH_F_SCAN       BIT5
#define KWH_F_NVMAC      BIT6
#define WF_EMI_SIZE      0x00C00000U                   // consys_wifi_emi 12 MiB
#define WF_EMI_PAGES     (EFI_SIZE_TO_PAGES (WF_EMI_SIZE) + 16)

STATIC
UINT32
Be32 (
  IN CONST UINT8  *P
  )
{
  return ((UINT32)P[0] << 24) | ((UINT32)P[1] << 16) | ((UINT32)P[2] << 8) | P[3];
}

// 封包＝TXD 32 B（DW0 長度｜PKT_FT<<23｜Q 0x20<<25、DW1 HDR_FMT 1<<14）＋INIT_HIF_TX_HEADER 32 B＋酬載
STATIC
UINT32
WfBuildPkt (
  OUT UINT8       *Pkt,
  IN  UINT8       Cid,
  IN  CONST VOID  *Payload,
  IN  UINT32      PLen
  )
{
  UINT32  Len;

  Len = 64 + PLen;
  ZeroMem (Pkt, 64);
  ((UINT32 *)Pkt)[0]        = Len | ((Cid != 0) ? (2U << 23) : (3U << 23)) | (0x20U << 25);
  ((UINT32 *)Pkt)[1]        = 1U << 14;
  ((UINT16 *)(Pkt + 32))[0] = (UINT16)(Len - 32);
  Pkt[36]                   = Cid;
  Pkt[37]                   = 0xA0;
  Pkt[39]                   = ++mSeq;
  if (PLen != 0) {
    CopyMem (Pkt + 64, Payload, PLen);
  }

  return Len;
}

STATIC
BOOLEAN
WfTxRing (
  IN UINT32  Ring,
  IN UINT32  NSlot,
  IN UINT32  DescOff,
  IN UINT8   *Buf,
  IN UINT32  Len,
  IN UINT32  *Idx
  )
{
  volatile UINT32  *D;
  UINT32           Next;
  UINT32           t;

  D    = (volatile UINT32 *)(mDmaBase + DescOff + *Idx * 16);
  D[0] = (UINT32)(UINTN)Buf;
  D[1] = (Len << 16) | DESC_LS0;
  D[2] = 0;
  D[3] = 0;
  WriteBackDataCacheRange (Buf, Len);
  WriteBackDataCacheRange ((VOID *)D, 16);
  Next = (*Idx + 1) % NSlot;
  ChipWr (WD_TXR (Ring) + 8, Next);
  for (t = 0; t < 20000; t++) {                     // 最多 200 ms 等 DMA 取走
    if (ChipRd (WD_TXR (Ring) + 12) == Next) {
      *Idx = Next;
      return TRUE;
    }

    gBS->Stall (10);
  }

  *Idx = Next;
  return FALSE;
}

// 原廠：init 命令（CID≠0）走 u2TxInitCmdPort=6＝TX15
STATIC
BOOLEAN
WfSendCmd (
  IN UINT8       Cid,
  IN CONST VOID  *Payload,
  IN UINT32      PLen
  )
{
  UINT8   *Buf;
  UINT32  Len;

  Buf = mDmaBase + OFF_TXBUF + mCmdIdx * 0x900;
  Len = WfBuildPkt (Buf, Cid, Payload, PLen);
  return WfTxRing (WD_RING_CMD, WD_NCMD, OFF_TXCMD, Buf, Len, &mCmdIdx);
}

// 原廠 asicConnac3xFillUniCmdTxd：韌體啟動後的 UNI 命令（一樣走 TX15）
STATIC
BOOLEAN
WfSendUniCmd (
  IN UINT16      Cid,
  IN UINT8       Option,
  IN UINT8       Q,
  IN CONST VOID  *Payload,
  IN UINT32      PLen
  )
{
  UINT8   *Buf;
  UINT32  Len;

  Len = 0x30 + PLen;
  if (Len > 0x900) {
    return FALSE;
  }

  Buf = mDmaBase + OFF_TXBUF + mCmdIdx * 0x900;
  ZeroMem (Buf, Len);
  ((UINT32 *)Buf)[0]       = Len | (2U << 23) | ((UINT32)Q << 25);   // PKT_FT 2（CMD）、Q_IDX
  ((UINT32 *)Buf)[1]       = BIT14;
  *(UINT16 *)(Buf + 0x20)  = (UINT16)(Len - 0x20);
  *(UINT16 *)(Buf + 0x22)  = Cid;
  Buf[0x25]                = 0xA0;
  Buf[0x27]                = ++mSeq;
  Buf[0x2A]                = 0;                     // S2D index：host→N9
  Buf[0x2B]                = Option;
  CopyMem (Buf + 0x30, Payload, PLen);
  return WfTxRing (WD_RING_CMD, WD_NCMD, OFF_TXCMD, Buf, Len, &mCmdIdx);
}

STATIC
BOOLEAN
WfSendData (
  IN CONST UINT8  *Data,
  IN UINT32       DLen
  )
{
  UINT8   *Buf;
  UINT32  Len;

  // 原廠 CID 0：無 TXD、無 INIT 標頭，裸資料走 u2TxFwDlPort=7＝TX16，長度 4 對齊
  if ((DLen == 0) || (DLen > WD_CHUNK)) {
    return FALSE;
  }

  Buf = mDmaBase + OFF_DLBUF + mDlIdx * 0x800;
  Len = (DLen + 3) & ~3U;
  ZeroMem (Buf + DLen, Len - DLen);
  CopyMem (Buf, Data, DLen);
  return WfTxRing (WD_RING_DL, WD_NDL, OFF_TXDL, Buf, Len, &mDlIdx);
}

// v0.21：UNI EID 04 FwLog2Host＝{RXD 32}{hdr 12}{pad? 無}+44：TLV{u16 tag 0, u16 len}{u32 fmt}{文字…}
//        印成可讀文字（非可列印字元→'.'，每行最多 72 字），總共 WF_LOG_MAX 行，之後只計數
STATIC
VOID
WfFwLog (
  IN CONST UINT8  *B,
  IN UINT32       Len
  )
{
  CHAR8   Line[80];
  UINT32  TLen;
  UINT32  i;
  UINT32  n;
  UINT8   c;

  mLogTotal++;
  if ((Len < 52) || (mLogLines >= WF_LOG_MAX)) {
    return;
  }

  TLen = *(CONST UINT16 *)(B + 46);
  if ((TLen < 8) || (44 + TLen > Len)) {
    TLen = Len - 44;
  }

  n = 0;
  for (i = 52; (i < 44 + TLen) && (mLogLines < WF_LOG_MAX); i++) {
    c = B[i];
    if ((c == 0) || (c == '\n') || (c == '\r') || (n == 72)) {
      if (n != 0) {
        Line[n] = 0;
        Log (C_CYAN, "FW %a", Line);
        mLogLines++;
        n = 0;
      }

      if ((c == 0) || (c == '\n') || (c == '\r')) {
        continue;
      }
    }

    Line[n++] = ((c >= 0x20) && (c < 0x7F)) ? (CHAR8)c : '.';
  }

  if ((n != 0) && (mLogLines < WF_LOG_MAX)) {
    Line[n] = 0;
    Log (C_CYAN, "FW %a", Line);
    mLogLines++;
  }
}

// 等 RX7 下一個事件；回傳 EID，*Status＝酬載第 1 位元組，*W＝事件標頭兩字；逾時回 0xFF
// v0.21：N9 起來後（mUniPhase）EID 04＝韌體 log → 解碼後繼續等，不回給呼叫者
STATIC
UINT32
WfWaitEvent (
  IN  UINT32  TimeoutMs,
  OUT UINT32  *Status,
  OUT UINT32  *W0,
  OUT UINT32  *W1
  )
{
  volatile UINT32  *D;
  UINT8            *B;
  UINT32           t;
  UINT32           Eid;

  for (t = 0; t <= TimeoutMs * 10; t++) {
    D = (volatile UINT32 *)(mDmaBase + OFF_RXD + (WD_RING_EVT - WD_RX_FIRST) * 0x40 + mRxIdx * 16);
    B = mDmaBase + OFF_RXBUF + ((WD_RING_EVT - WD_RX_FIRST) * WD_NRX + mRxIdx) * WD_RXBUF;
    InvalidateDataCacheRange ((VOID *)D, 16);
    if ((D[1] & DESC_DONE) != 0) {
      InvalidateDataCacheRange (B, WD_RXBUF);
      CopyMem (mEvt, B, WD_RXBUF);                  // RXD dw0[15:0] 不是位元組數 → 整格複製
      mEvtLen = 32 + *(UINT16 *)(B + 32);           // RXD 32 B＋事件標頭 u2Length
      if (mEvtLen > WD_RXBUF) {
        mEvtLen = WD_RXBUF;
      }
      Eid     = B[36];
      *Status = B[40];
      *W0     = ((UINT32 *)B)[8];
      *W1     = ((UINT32 *)B)[10];
      D[1]    = (UINT32)WD_RXBUF << 16;             // 還給硬體
      WriteBackDataCacheRange ((VOID *)D, 16);
      ChipWr (WD_RXR (WD_RING_EVT) + 8, mRxIdx);
      mRxIdx = (mRxIdx + 1) % WD_NRX;
      if (mUniPhase && (Eid == 0x04) && ((mEvt[3] >> 3) == 7) && ((mEvt[2] & 1) == 0)) {
        WfFwLog (mEvt, mEvtLen);
        continue;
      }

      return Eid;
    }

    gBS->Stall (100);
  }

  return 0xFF;
}

STATIC
BOOLEAN
WfDmaSetup (
  OUT EFI_PHYSICAL_ADDRESS  *Mem
  )
{
  EFI_STATUS       Status;
  volatile UINT32  *RxD;
  UINT32           r;
  UINTN            i;

  *Mem   = 0xFFFFFFFF;                              // 4 GB 以下
  Status = gBS->AllocatePages (AllocateMaxAddress, WF_MEMTYPE, WD_PAGES, Mem);
  if (EFI_ERROR (Status)) {
    Log (C_RED, "WF5 alloc fail %r", Status);
    return FALSE;
  }

  mDmaBase = (UINT8 *)(UINTN)*Mem;
  ZeroMem (mDmaBase, EFI_PAGES_TO_SIZE (WD_PAGES));
  for (r = 0; r < WD_RX_N; r++) {
    for (i = 0; i < RxCount (r); i++) {
      RxD    = (volatile UINT32 *)RxDescP (r, (UINT32)i);
      RxD[0] = (UINT32)(UINTN)RxBufP (r, (UINT32)i);
      RxD[1] = (UINT32)WD_RXBUF << 16;
    }
  }

  for (i = 0; i < WD_NTX0; i++) {                   // v0.21：TX0 desc 先標成「已完成」（DMADONE）
    ((volatile UINT32 *)(mDmaBase + OFF_TX0D))[i * 4 + 1] = DESC_DONE;
  }

  WriteBackDataCacheRange (mDmaBase, EFI_PAGES_TO_SIZE (WD_PAGES));
  mCmdIdx = 0;
  mDlIdx  = 0;
  mRxIdx  = 0;
  mRxDIdx[0] = 0;
  mRxDIdx[1] = 0;
  mRxDIdx[2] = 0;

  ChipWr (WD_GLO, ChipRd (WD_GLO) & ~(UINT32)(GLO_TX_EN | GLO_RX_EN));
  ChipWr (WD_RST_DTX, 0xFFFFFFFF);
  ChipWr (WD_RST_DRX, 0xFFFFFFFF);
  ChipWr (WD_TXR (WD_RING_CMD) + 0, (UINT32)(UINTN)(mDmaBase + OFF_TXCMD));
  ChipWr (WD_TXR (WD_RING_CMD) + 4, (ChipRd (WD_TXR (WD_RING_CMD) + 4) & ~0xFFFU) | WD_NCMD);
  ChipWr (WD_TXR (WD_RING_CMD) + 8, 0);
  ChipWr (WD_TXR (WD_RING_DL) + 0, (UINT32)(UINTN)(mDmaBase + OFF_TXDL));
  ChipWr (WD_TXR (WD_RING_DL) + 4, (ChipRd (WD_TXR (WD_RING_DL) + 4) & ~0xFFFU) | WD_NDL);
  ChipWr (WD_TXR (WD_RING_DL) + 8, 0);
  ChipWr (WD_TXR (0) + 0, (UINT32)(UINTN)(mDmaBase + OFF_TX0D));   // v0.21：TX0 資料環
  ChipWr (WD_TXR (0) + 4, (ChipRd (WD_TXR (0) + 4) & ~0xFFFU) | WD_NTX0);
  ChipWr (WD_TXR (0) + 8, 0);
  for (r = 0; r < WD_RX_N; r++) {
    ChipWr (WD_RXR (WD_RX_FIRST + r) + 0, (UINT32)(UINTN)RxDescP (r, 0));
    ChipWr (WD_RXR (WD_RX_FIRST + r) + 4, (ChipRd (WD_RXR (WD_RX_FIRST + r) + 4) & ~0xFFFU) | RxCount (r));
    ChipWr (WD_RXR (WD_RX_FIRST + r) + 8, RxCount (r) - 1);
  }

  WfDmashdlInit ();                                 // v0.21：mt6653DmashdlInit（DMA 開啟前）

  for (i = 0; i < ARRAY_SIZE (mRxExt); i++) {       // mt6653WfdmaManualPrefetch
    ChipWr (WD_RXEXT (4 + i), mRxExt[i]);
  }

  for (i = 0; i < ARRAY_SIZE (mTxExtIdx); i++) {
    ChipWr (WD_TXEXT (mTxExtIdx[i]), mTxExtVal[i]);
  }

  ChipWr (0xD4298, 0);
  ChipWr (0xD429C, 0);
  ChipWr (WD_RST_DTX, 0xFFFFFFFF);
  ChipWr (WD_RST_DRX, 0xFFFFFFFF);
  ChipWr (WD_GLO, GLO_MT6653);                      // mt6653WpdmaConfig
  ChipWr (WD_GLO_EXT1, ChipRd (WD_GLO_EXT1) | BIT26);
  ChipWr (WD_HOSTCFG, 1);
  ChipWr (WD_GLO, GLO_MT6653 | GLO_TX_EN | GLO_RX_EN);
  CfgWr (1, 0, 0x04, CfgRd (1, 0, 0x04) | 0x6);      // EP MEM＋BME
  Log (
    C_WHITE,
    "WF5 DMA mem %lx GLO=%08x T15 %08x cnt %u T16 %08x R7 %08x",
    *Mem,
    ChipRd (WD_GLO),
    ChipRd (WD_TXR (WD_RING_CMD)),
    ChipRd (WD_TXR (WD_RING_CMD) + 4) & 0xFFF,
    ChipRd (WD_TXR (WD_RING_DL)),
    ChipRd (WD_RXR (WD_RING_EVT))
    );
  return TRUE;
}

// WF6：ROM patch 下載（wlanDownloadPatch／wlanDownloadSectionV2／wlanPatchSendComplete）
STATIC
VOID
WfPatchDownload (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT8       *Img;
  UINTN       ImgSize;
  UINT32      NSec;
  UINT32      i;
  UINT8       *Sec;
  UINT32      Type;
  UINT32      Off;
  UINT32      Addr;
  UINT32      Size;
  UINT32      Info;
  UINT32      Mode;
  UINT32      Pl[3];
  UINT32      o;
  UINT32      n;
  UINT32      Eid;
  UINT32      St;
  UINT32      W0;
  UINT32      W1;
  UINT32      T0;
  BOOLEAN     Ok;
  UINT8       Fin[4];
  CHAR8       Date[16];

  Img     = NULL;
  ImgSize = 0;
  Status  = GetSectionFromAnyFv (&mPatchGuid, EFI_SECTION_RAW, 0, (VOID **)&Img, &ImgSize);
  if (EFI_ERROR (Status) || (Img == NULL) || (ImgSize < 96)) {
    Log (C_RED, "WF6 patch blob not in FV (%r size %u)", Status, (UINT32)ImgSize);
    return;
  }

  NSec = Be32 (Img + 32 + 12);
  CopyMem (Date, Img, 15);                          // 檔頭 build date（16 B 的前 15 字）
  Date[15] = 0;
  Log (
    C_WHITE,
    "WF6 patch %u B %a swhw %08x nsec %u",
    (UINT32)ImgSize,
    Date,
    *(UINT32 *)(Img + 20),
    NSec
    );
  Ok = TRUE;
  for (i = 0; (i < NSec) && Ok && (96 + (i + 1) * 64 <= ImgSize); i++) {
    Sec  = Img + 96 + i * 64;
    Type = Be32 (Sec + 0);
    Off  = Be32 (Sec + 4);
    Addr = Be32 (Sec + 12);
    Size = Be32 (Sec + 16);
    Info = Be32 (Sec + 20);
    if (((Type & 0xFFFF) != 2) || ((UINT64)Off + Size > ImgSize)) {
      Log (C_YELLOW, "WF6 sec%u skip type %08x off %x size %x", i, Type, Off, Size);
      continue;
    }

    Mode = BIT31;                                   // DOWNLOAD_CONFIG_ACK_OPTION
    if (Info != 0xFFFFFFFF) {
      if ((Info >> 24) == 1) {                      // AES
        Mode |= BIT0 | (((Info & 0xFF) << 1) & 0x6) | BIT3;
      } else if ((Info >> 24) == 2) {               // SCRAMBLE
        Mode |= BIT0 | BIT6 | BIT3;
      }
    }

    Pl[0] = Addr;
    Pl[1] = Size;
    Pl[2] = Mode;
    if (!WfSendCmd (5, Pl, sizeof (Pl))) {          // INIT_CMD_ID_PATCH_START
      Log (C_RED, "WF6 sec%u PATCH_START not taken by DMA", i);
      Ok = FALSE;
      break;
    }

    Eid = WfWaitEvent (1000, &St, &W0, &W1);
    Log (
      ((Eid == EID_CMD_RESULT) && (St == 0)) ? C_GREEN : C_RED,
      "WF6 sec%u START %08x len %x mode %08x EID=%02x st=%u",
      i,
      Addr,
      Size,
      Mode,
      Eid,
      St
      );
    if ((Eid != EID_CMD_RESULT) || (St != 0)) {
      Ok = FALSE;
      break;
    }

    T0 = (UINT32)GetPerformanceCounter ();
    n  = 0;
    for (o = 0; o < Size; o += WD_CHUNK) {
      if (!WfSendData (Img + Off + o, MIN (WD_CHUNK, Size - o))) {
        Log (C_RED, "WF6 sec%u chunk %u stuck (T16 DIDX=%u)", i, n, ChipRd (WD_TXR (WD_RING_DL) + 12));
        Ok = FALSE;
        break;
      }

      n++;
    }

    Log (
      Ok ? C_GREEN : C_RED,
      "WF6 sec%u sent %u chunks, ticks %u, T16 DIDX=%u",
      i,
      n,
      (UINT32)GetPerformanceCounter () - T0,
      ChipRd (WD_TXR (WD_RING_DL) + 12)
      );
  }

  if (Ok) {
    ZeroMem (Fin, sizeof (Fin));                    // ucCheckCrc 0、ucType 0（WF）
    if (WfSendCmd (7, Fin, sizeof (Fin))) {         // INIT_CMD_ID_PATCH_FINISH
      Eid = WfWaitEvent (2000, &St, &W0, &W1);
      Log (
        ((Eid == EID_CMD_RESULT) && (St == 0)) ? C_GREEN : C_RED,
        "WF6 PATCH_FINISH EID=%02x st=%u w=%08x %08x",
        Eid,
        St,
        W0,
        W1
        );
      Ok = (BOOLEAN)((Eid == EID_CMD_RESULT) && (St == 0));
    } else {
      Ok = FALSE;
    }
  }

  ZeroMem (Fin, sizeof (Fin));                      // 一律釋放號誌（get=0）
  if (WfSendCmd (0x10, Fin, sizeof (Fin))) {
    Eid = WfWaitEvent (1000, &St, &W0, &W1);
    Log (C_WHITE, "WF6 SEMA release EID=%02x st=%u", Eid, St);
  }

  Log (
    C_WHITE,
    "WF6 ROM 1604=%08x B160=%08x MISC=%08x PC=%08x T15/16 DIDX %u/%u",
    ChipRd (0xC1604),
    ChipRd (0x1AB160),
    ChipRd (0xE00F0),
    ChipRd (0xE0204),
    ChipRd (WD_TXR (WD_RING_CMD) + 12),
    ChipRd (WD_TXR (WD_RING_DL) + 12)
    );
  Log (Ok ? C_GREEN : C_RED, "WF6 RESULT ROM patch download %a", Ok ? "OK" : "FAILED");
  mPatchOk = Ok;
  FreePool (Img);
}

// patch 之後的狀態觀察（不寫入任何韌體／不下 RAM）
STATIC
VOID
WfPostPatch (
  VOID
  )
{
  UINT32  V[5];
  UINT32  P[5];
  UINT32  t;
  UINT32  n;
  UINT32  k;
  UINT32  Lp;
  UINT32  Eid;
  UINT32  St;
  UINT32  W0;
  UINT32  W1;
  UINT8   Sema[4];

  Log (
    C_WHITE,
    "WF7 t=0 HCR=%08x LPCTL=%08x 1604=%08x B160=%08x PC=%08x MISC=%08x GLO=%08x",
    ChipRd (0x1C0200),
    ChipRd (0xE0010),
    ChipRd (0xC1604),
    ChipRd (0x1AB160),
    ChipRd (0xE0204),
    ChipRd (0xE00F0),
    ChipRd (WD_GLO)
    );
  P[0] = ChipRd (0xE0010);
  P[1] = ChipRd (0xC1604);
  P[2] = ChipRd (0x1AB160);
  P[3] = ChipRd (0xE0204);
  P[4] = ChipRd (0x1C0200);
  n    = 0;
  for (t = 1; t <= 10; t++) {                       // 100 ms，每 10 ms
    gBS->Stall (10000);
    V[0] = ChipRd (0xE0010);
    V[1] = ChipRd (0xC1604);
    V[2] = ChipRd (0x1AB160);
    V[3] = ChipRd (0xE0204);
    V[4] = ChipRd (0x1C0200);
    for (k = 0; k < 5; k++) {
      if (V[k] != P[k]) {
        break;
      }
    }

    if ((k < 5) && (n < 12)) {
      Log (
        C_YELLOW,
        "WF7 t=%ums LPCTL=%08x 1604=%08x B160=%08x PC=%08x HCR=%08x",
        t * 10,
        V[0],
        V[1],
        V[2],
        V[3],
        V[4]
        );
      n++;
    }

    CopyMem (P, V, sizeof (P));
  }

  Log (C_WHITE, "WF7 t=100ms %u changes logged, LPCTL=%08x 1604=%08x B160=%08x PC=%08x", n, P[0], P[1], P[2], P[3]);

  if ((P[0] & BIT2) != 0) {                         // 失去 driver own → 重做
    ChipWr (0xE0010, BIT1);
    Lp = 0xFFFFFFFF;
    for (t = 0; t < 1000; t++) {
      Lp = ChipRd (0xE0010);
      if ((Lp & BIT2) == 0) {
        break;
      }

      gBS->Stall (1000);
    }

    Log (((Lp & BIT2) == 0) ? C_GREEN : C_RED, "WF7 re-drvown %a LPCTL=%08x after %u ms", ((Lp & BIT2) == 0) ? "OK" : "TIMEOUT", Lp, t);
  }

  ZeroMem (Sema, sizeof (Sema));
  Sema[0] = 1;                                      // 再取一次號誌：st=1＝patch 已在
  if (!WfSendCmd (0x10, Sema, sizeof (Sema))) {
    Log (C_RED, "WF7 SEMA recheck not taken by DMA (T15 DIDX=%u)", ChipRd (WD_TXR (WD_RING_CMD) + 12));
    return;
  }

  Eid = WfWaitEvent (1000, &St, &W0, &W1);
  Log (
    ((Eid == EID_PATCH_SEMA) && (St == 1)) ? C_GREEN : C_YELLOW,
    "WF7 SEMA recheck EID=%02x st=%u hdr=%08x %08x (st 1=patch applied, 2=not applied)",
    Eid,
    St,
    W0,
    W1
    );
  if ((Eid == EID_PATCH_SEMA) && (St == 2)) {       // 拿到號誌就還回去
    Sema[0] = 0;
    if (WfSendCmd (0x10, Sema, sizeof (Sema))) {
      Eid = WfWaitEvent (1000, &St, &W0, &W1);
      Log (C_WHITE, "WF7 SEMA release EID=%02x st=%u", Eid, St);
    }
  }

  Log (
    C_WHITE,
    "WF7 end 1604=%08x B160=%08x PC=%08x MISC=%08x T15 DIDX %u",
    ChipRd (0xC1604),
    ChipRd (0x1AB160),
    ChipRd (0xE0204),
    ChipRd (0xE00F0),
    ChipRd (WD_TXR (WD_RING_CMD) + 12)
    );
}

// ---------------- W4c：PHY（DSP）RAM 與 N9 RAM 下載 ----------------

STATIC
VOID
WfListVolumes (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *H;
  UINTN                            N;
  UINTN                            i;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  UINT8                            Buf[SIZE_OF_EFI_FILE_INFO + 256];
  EFI_FILE_INFO                    *Fi;
  UINTN                            Sz;
  UINT32                           k;
  CHAR8                            Line[96];
  UINTN                            p;
  UINTN                            c;

  H      = NULL;
  N      = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H);
  Log (C_WHITE, "WF8 volumes: %u (%r)", (UINT32)N, Status);
  if (EFI_ERROR (Status)) {
    return;
  }

  for (i = 0; i < N; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }

    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      Log (C_YELLOW, "WF8 vol%u OpenVolume failed", (UINT32)i);
      continue;
    }

    p = 0;
    for (k = 0; k < 8; k++) {
      Sz = sizeof (Buf);
      if (EFI_ERROR (Root->Read (Root, &Sz, Buf)) || (Sz == 0)) {
        break;
      }

      Fi = (EFI_FILE_INFO *)Buf;
      for (c = 0; (Fi->FileName[c] != 0) && (c < 16) && (p + 3 < sizeof (Line)); c++) {
        Line[p++] = (Fi->FileName[c] < 0x80) ? (CHAR8)Fi->FileName[c] : '?';
      }

      if ((Fi->Attribute & EFI_FILE_DIRECTORY) && (p + 2 < sizeof (Line))) {
        Line[p++] = '/';
      }

      if (p + 2 < sizeof (Line)) {
        Line[p++] = ' ';
      }
    }

    Line[p] = 0;
    Log (C_WHITE, "WF8 vol%u: %a", (UINT32)i, Line);
    Root->Close (Root);
  }

  FreePool (H);
}

// 在所有 FAT 磁碟區找 \klimt\wifi\<Name>，整檔讀進 pool
STATIC
BOOLEAN
WfLoadFile (
  IN  CONST CHAR16  *Name,
  OUT UINT8         **Data,
  OUT UINTN         *Size
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *H;
  UINTN                            N;
  UINTN                            i;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *F;
  CHAR16                           Path[96];
  UINT8                            InfoBuf[SIZE_OF_EFI_FILE_INFO + 256];
  UINTN                            Sz;
  UINT8                            *B;
  UINTN                            Len;

  *Data = NULL;
  *Size = 0;
  UnicodeSPrint (Path, sizeof (Path), L"\\klimt\\wifi\\%s", Name);
  H      = NULL;
  N      = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  for (i = 0; i < N; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }

    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }

    Status = Root->Open (Root, &F, Path, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR (Status)) {
      Root->Close (Root);
      continue;
    }

    Sz = sizeof (InfoBuf);
    if (EFI_ERROR (F->GetInfo (F, &gEfiFileInfoGuid, &Sz, InfoBuf))) {
      F->Close (F);
      Root->Close (Root);
      continue;
    }

    Len = (UINTN)((EFI_FILE_INFO *)InfoBuf)->FileSize;
    B   = (Len != 0) && (Len <= SIZE_8MB) ? AllocatePool (Len) : NULL;
    if (B != NULL) {
      Sz     = Len;
      Status = F->Read (F, &Sz, B);
      if (EFI_ERROR (Status) || (Sz != Len)) {
        FreePool (B);
        B = NULL;
      }
    }

    F->Close (F);
    Root->Close (Root);
    if (B != NULL) {
      Log (C_GREEN, "WF8 file %s: %u B from vol%u", Name, (UINT32)Len, (UINT32)i);
      *Data = B;
      *Size = Len;
      FreePool (H);
      return TRUE;
    }
  }

  FreePool (H);
  Log (C_RED, "WF8 file \\klimt\\wifi\\%s not found on %u volumes", Name, (UINT32)N);
  return FALSE;
}

// 原廠 wlanGetConnacTailerInfo＋wlanImageSectionDownloadStage＋wlanGetConnacFwInfo＋wlanConfigWifiFunc
STATIC
BOOLEAN
WfRamImage (
  IN CONST CHAR8  *Tag,
  IN UINT8        *Img,
  IN UINTN        Len,
  IN UINT32       DlIdx,
  IN UINT32       StartOpt
  )
{
  UINT8    *Cm;
  UINT32   NReg;
  UINT8    *Rg;
  UINT32   i;
  UINT32   Addr;
  UINT32   Size;
  UINT8    Feat;
  UINT32   Mode;
  UINT32   Off;
  UINT32   Entry;
  UINT32   Pl[3];
  UINT32   o;
  UINT32   n;
  UINT32   Eid;
  UINT32   St;
  UINT32   W0;
  UINT32   W1;
  UINT32   T0;
  CHAR8    Date[16];

  if (Len < 0x24 + 0x28) {
    Log (C_RED, "WF8 %a image too small", Tag);
    return FALSE;
  }

  Cm   = Img + Len - 0x24;
  NReg = Cm[2];
  CopyMem (Date, Cm + 0x11, 14);
  Date[14] = 0;
  if ((NReg == 0) || (NReg > 10) || (Len < 0x24 + NReg * 0x28)) {
    Log (C_RED, "WF8 %a bad tailer nreg=%u", Tag, NReg);
    return FALSE;
  }

  Log (C_WHITE, "WF8 %a tailer chip %02x eco %u nreg %u date %a", Tag, Cm[0], Cm[1], NReg, Date);
  Rg    = Cm - NReg * 0x28;
  Off   = 0;
  Entry = 0;
  for (i = 0; i < NReg; i++) {
    Addr = *(UINT32 *)(Rg + i * 0x28 + 0x10);
    Size = *(UINT32 *)(Rg + i * 0x28 + 0x14);
    Feat = Rg[i * 0x28 + 0x18];
    if ((UINTN)Off + Size > (UINTN)(Rg - Img)) {
      Log (C_RED, "WF8 %a r%u out of file (off %x len %x)", Tag, i, Off, Size);
      return FALSE;
    }

    if ((Feat & BIT5) && (Entry == 0)) {
      Entry = Addr;
    }

    if (Feat & BIT6) {                              // 原廠 fgSkip
      Log (C_YELLOW, "WF8 %a r%u skip (feat %02x)", Tag, i, Feat);
      Off += Size;
      continue;
    }

    if (Feat & BIT7) {                              // EMI 區段（wlanDownloadEMISectionViaDma）— 尚未支援
      Log (C_RED, "WF8 %a r%u is EMI section (feat %02x) - not supported", Tag, i, Feat);
      return FALSE;
    }

    Mode = 0;
    if (Feat & BIT0) {
      Mode = ((Feat & BIT4) ? 0x49U : 0x09U) | (Feat & 6U);
    }

    if ((DlIdx == 7) || (DlIdx == 1)) {
      Mode |= 0x10;
    }

    Mode |= BIT31;
    Pl[0] = Addr;
    Pl[1] = Size;
    Pl[2] = Mode;
    if (!WfSendCmd (1, Pl, sizeof (Pl))) {          // INIT_CMD_ID_DOWNLOAD_CONFIG
      Log (C_RED, "WF8 %a r%u DOWNLOAD_CONFIG not taken by DMA", Tag, i);
      return FALSE;
    }

    Eid = WfWaitEvent (1000, &St, &W0, &W1);
    if ((Eid != EID_CMD_RESULT) || (St != 0)) {
      Log (C_RED, "WF8 %a r%u CONFIG %08x len %x mode %08x EID=%02x st=%u", Tag, i, Addr, Size, Mode, Eid, St);
      return FALSE;
    }

    T0 = (UINT32)GetPerformanceCounter ();
    n  = 0;
    for (o = 0; o < Size; o += WD_CHUNK) {
      if (!WfSendData (Img + Off + o, MIN (WD_CHUNK, Size - o))) {
        Log (C_RED, "WF8 %a r%u chunk %u stuck (T16 DIDX=%u)", Tag, i, n, ChipRd (WD_TXR (WD_RING_DL) + 12));
        return FALSE;
      }

      n++;
    }

    Log (
      C_GREEN,
      "WF8 %a r%u %08x len %x mode %08x feat %02x: %u chunks, ticks %u",
      Tag,
      i,
      Addr,
      Size,
      Mode,
      Feat,
      n,
      (UINT32)GetPerformanceCounter () - T0
      );
    Off += Size;
  }

  Pl[0] = StartOpt | ((Entry != 0) ? BIT0 : 0);    // u4Override
  Pl[1] = Entry;                                    // u4Address
  if (!WfSendCmd (2, Pl, 8)) {                      // INIT_CMD_ID_WIFI_START
    Log (C_RED, "WF8 %a FW_START not taken by DMA", Tag);
    return FALSE;
  }

  Eid = WfWaitEvent (3000, &St, &W0, &W1);
  Log (
    ((Eid == EID_CMD_RESULT) && (St == 0)) ? C_GREEN : C_RED,
    "WF8 %a FW_START opt %x addr %08x EID=%02x st=%u w=%08x %08x",
    Tag,
    Pl[0],
    Entry,
    Eid,
    St,
    W0,
    W1
    );
  return (BOOLEAN)((Eid == EID_CMD_RESULT) && (St == 0));
}

STATIC
VOID
WfEmiScan (
  IN CONST CHAR8  *Tag
  )
{
  volatile UINT32  *E;
  UINT32           i;
  UINT32           Nz;
  UINT32           Shown;
  CHAR8            Line[120];
  UINTN            p;

  if (mEmi == NULL) {
    return;
  }

  InvalidateDataCacheRange (mEmi, WF_EMI_SIZE);
  E     = (volatile UINT32 *)mEmi;
  Nz    = 0;
  Shown = 0;
  p     = 0;
  Line[0] = 0;
  for (i = 0; i < WF_EMI_SIZE / 4; i++) {
    if (E[i] != 0) {
      Nz++;
      if ((Shown < 6) && (p + 20 < sizeof (Line))) {
        p += AsciiSPrint (Line + p, sizeof (Line) - p, "%x=%08x ", i * 4, E[i]);
        Shown++;
      }
    }
  }

  Log (C_WHITE, "WF8 EMI %a nonzero dwords %u: %a", Tag, Nz, Line);
}

STATIC
UINT32
WfNicCapTry (
  IN UINT8  Option,
  IN UINT8  Q
  )
{
  UINT8    Pl[8];
  UINT32   Eid;
  UINT32   St;
  UINT32   W0;
  UINT32   W1;
  UINT32   n;
  UINT32   Lp;
  UINT32   t;
  UINT32   k;
  CHAR8    Hex[64];
  UINTN    p;

  ChipWr (0xE0010, BIT1);                           // 重做 driver own（韌體一直發 sleep notify）
  Lp = 0;
  for (t = 0; t < 200; t++) {
    Lp = ChipRd (0xE0010);
    if ((Lp & BIT2) == 0) {
      break;
    }

    gBS->Stall (1000);
  }

  ZeroMem (Pl, sizeof (Pl));
  Pl[4] = 3;                                        // UNI_CMD_CHIP_CONFIG_TAG_NIC_CAPABILITY
  Pl[6] = 4;
  if (!WfSendUniCmd (0x0E, Option, Q, Pl, sizeof (Pl))) {
    Log (C_RED, "WF10 opt %u Q %02x NIC_CAP not taken by DMA (T15 CIDX %u DIDX %u)", Option, Q, ChipRd (WD_TXR (WD_RING_CMD) + 8), ChipRd (WD_TXR (WD_RING_CMD) + 12));
    return 0xFF;
  }

  Log (
    C_WHITE,
    "WF10 opt %u Q %02x NIC_CAP sent: LPCTL=%08x (%u ms) T15 CIDX %u DIDX %u",
    Option,
    Q,
    Lp,
    t,
    ChipRd (WD_TXR (WD_RING_CMD) + 8),
    ChipRd (WD_TXR (WD_RING_CMD) + 12)
    );
  for (n = 0; n < 8; n++) {
    Eid = WfWaitEvent (1500, &St, &W0, &W1);
    if (Eid == 0xFF) {
      Log (C_RED, "WF10 no event in 1.5 s (RX7 CIDX %u DIDX %u)", ChipRd (WD_RXR (WD_RING_EVT) + 8), ChipRd (WD_RXR (WD_RING_EVT) + 12));
      return 0xFF;
    }

    if ((Eid == 0x0B) && (n > 1)) {                 // sleep notify：前兩個印內容，之後略過
      continue;
    }

    p      = 0;
    Hex[0] = 0;
    for (k = 40; (k < mEvtLen) && (k < 40 + 24) && (p + 3 < sizeof (Hex)); k++) {
      p += AsciiSPrint (Hex + p, sizeof (Hex) - p, "%02x", mEvt[k]);
    }

    Log (C_WHITE, "WF10 ev %02x len %u hdr %08x %08x opt %02x: %a", Eid, mEvtLen, W0, W1, mEvt[38], Hex);
    if ((Eid == 0x43) || (Eid == 0x01)) {
      return Eid;
    }
  }

  return 0xFE;
}

// 原廠 gNicCapabilityV2InfoTable（.rodata 0x1c78）
STATIC
CONST CHAR8 *
WfCapName (
  IN UINT16  Tag
  )
{
  switch (Tag) {
    case 1: return "EfuseAddr";
    case 2: return "CoexFeature";
    case 3: return "SingleSku";
    case 4: return "CsumOffload";
    case 5: return "HwVersion";
    case 6: return "SwVersion";
    case 7: return "MacAddr";
    case 8: return "PhyCap";
    case 9: return "MacCap";
    case 10: return "FrameBufCap";
    case 11: return "BeamformCap";
    case 12: return "LocationCap";
    case 13: return "MuMimoCap";
    case 20: return "AdieHwVer";
    case 22: return "AntSwpCap";
    case 23: return "P2PCap";
    case 24: return "6GCap";
    case 25: return "HostStatusEmiOfs";
    case 26: return "FastPath";
    case 27: return "PseRxQuota";
    case 28: return "LinkStatsEmiOfs";
    case 29: return "CasanLoadType";
    case 30: return "RedlInfo";
    case 31: return "HostSuspendInfo";
    case 32: return "Mlr";
    case 33: return "TestmodeCap";
    case 34: return "MLO";
    case 35: return "StatsRegMonEmiOfs";
    case 37: return "SwSyncEmiOfs";
    case 38: return "MbrEmiInfo";
    case 39: return "Limited";
    default: return "?";
  }
}

// W5：wlanQueryNicCapabilityV2（UNI CID 0x0E、tag 3）→ 事件 EID 0x43 的 TLV
STATIC
BOOLEAN
WfNicCap (
  IN BOOLEAN  Quiet                                 // v0.20：TRUE＝只試 opt 2、只印 MAC／版本與結果
  )
{
  UINT32   Eid;
  UINT8    *E;
  UINT32   ELen;
  UINT32   o;
  UINT16   Tag;
  UINT16   TLen;
  UINT32   k;
  UINT32   Shown;
  CHAR8    Hex[64];
  UINTN    p;

  Hex[0] = 0;
  Eid = WfNicCapTry (2, 0x20);                      // 原廠查詢 option＝2；Q_IDX 照 mt7925
  if ((Eid != 0x43) && !Quiet) {
    Eid = WfNicCapTry (3, 0x20);
  }

  if ((Eid != 0x43) && !Quiet) {
    Eid = WfNicCapTry (2, 0);
  }

  if (Eid != 0x43) {
    Log (C_RED, "WF10 RESULT no NIC capability event (last %02x)", Eid);
    return FALSE;
  }

  E    = mEvt + 32;                                 // UNI 事件標頭
  ELen = *(UINT16 *)E;
  if ((ELen > mEvtLen - 32) || (ELen < 0x10)) {
    ELen = mEvtLen - 32;
  }

  Shown = 0;
  for (o = 0x10; (o + 4 <= ELen) && (Shown < 40); o += TLen) {
    Tag  = *(UINT16 *)(E + o);
    TLen = *(UINT16 *)(E + o + 2);
    if ((TLen < 4) || (o + TLen > ELen)) {
      Log (C_YELLOW, "WF10 TLV @%x tag %u bad len %u - stop", o, Tag, TLen);
      break;
    }

    p      = 0;
    Hex[0] = 0;
    for (k = 4; (k < TLen) && (k < 4 + 24) && (p + 3 < sizeof (Hex)); k++) {
      p += AsciiSPrint (Hex + p, sizeof (Hex) - p, "%02x", E[o + k]);
    }

    if (!Quiet) {
      Log (C_WHITE, "WF10 cap %u %a len %u: %a", Tag, WfCapName (Tag), TLen, Hex);
    }

    if ((Tag == 7) && (TLen >= 10)) {
      Log (
        C_GREEN,
        "WF10 MAC address %02x:%02x:%02x:%02x:%02x:%02x",
        E[o + 4],
        E[o + 5],
        E[o + 6],
        E[o + 7],
        E[o + 8],
        E[o + 9]
        );
    }

    if ((Tag == 6) || (Tag == 5)) {                 // 版本：印可列印字元
      p = 0;
      for (k = 4; (k < TLen) && (p + 2 < sizeof (Hex)); k++) {
        if ((E[o + k] >= 0x20) && (E[o + k] < 0x7F)) {
          Hex[p++] = (CHAR8)E[o + k];
        }
      }

      Hex[p] = 0;
      Log (C_GREEN, "WF10 %a text: %a", WfCapName (Tag), Hex);
    }
    Shown++;
  }

  Log (C_GREEN, "WF10 RESULT N9 answered NIC capability: %u TLVs, event %u B", Shown, ELen);
  return TRUE;
}

// ---------------- W6：UEFI 掃描（DEVINFO＋BSSINFO＋SCAN_REQ） ----------------


STATIC
VOID
WfRxFrame (
  IN UINT32  Ring,
  IN UINT8   *B,
  IN UINT32  Len
  );

// 送設定類 UNI 命令（option 7＝SET｜UNI｜ACK）並等「CID 相符」的 CMD_RESULT（EID 0x01）
// v0.20：UNI 事件標頭 12 B（+32 len、+34 type、+36 EID、+37 seq、+38 opt、+40 ExtEID、+43 S2D），CMD_RESULT 酬載在 +44
//        {u16 CID, rsv2, u32 Status}；wifi17 看到 BSSINFO 的結果晚到、被 SCAN_REQ 收走 → 改成比對 CID；
//        中途收到的 beacon（EID 0、長度 ≤32）照樣解析，不丟。回傳 Status（0＝成功）、0xFE＝沒等到、0xFF＝DMA 沒取走
STATIC
UINT32
WfUniSet (
  IN CONST CHAR8  *Tag,
  IN UINT16       Cid,
  IN CONST VOID   *Pl,
  IN UINT32       PLen
  )
{
  UINT32  Eid;
  UINT32  St;
  UINT32  W0;
  UINT32  W1;
  UINT32  n;
  UINT32  Others;
  UINT32  FLen;
  UINT16  RCid;
  UINT32  RSt;

  if (!WfSendUniCmd (Cid, 0x07, 0x20, Pl, PLen)) {
    Log (C_RED, "%a CID %02x not taken by DMA", Tag, Cid);
    return 0xFF;
  }

  Others = 0;
  for (n = 0; n < 60; n++) {                        // 最多約 3 s（每次最多等 50 ms；0x0B 約每 0.5 s 一個）
    Eid = WfWaitEvent (50, &St, &W0, &W1);
    if ((Eid == 0xFF) || (Eid == 0x0B)) {
      continue;
    }

    if ((Eid == 0x00) && (mEvtLen <= 32)) {         // 掃描中的 beacon
      FLen = ((UINT32 *)mEvt)[0] & 0xFFFF;
      if ((FLen < 0x60) || (FLen > WD_RXBUF)) {
        FLen = WD_RXBUF;
      }

      WfRxFrame (7, mEvt, FLen);
      continue;
    }

    RCid = *(UINT16 *)(mEvt + 44);
    RSt  = *(UINT32 *)(mEvt + 48);
    if ((Eid == 0x01) && (RCid == Cid)) {
      Log (
        (RSt == 0) ? C_WHITE : C_YELLOW,
        "%a CID %02x -> result status %u (len %u, after %u other events)",
        Tag,
        Cid,
        RSt,
        mEvtLen,
        Others
        );
      return RSt;
    }

    Others++;
    if (Others <= 3) {
      Log (
        C_YELLOW,
        "%a CID %02x: other event EID %02x len %u opt %02x +44: %02x %02x %02x %02x %02x %02x %02x %02x",
        Tag,
        Cid,
        Eid,
        mEvtLen,
        mEvt[38],
        mEvt[44],
        mEvt[45],
        mEvt[46],
        mEvt[47],
        mEvt[48],
        mEvt[49],
        mEvt[50],
        mEvt[51]
        );
    }
  }

  Log (C_RED, "%a CID %02x -> no CMD_RESULT (%u other events)", Tag, Cid, Others);
  return 0xFE;
}

STATIC
VOID
WfHexDump (
  IN CONST CHAR8  *Tag,
  IN UINT8        *B,
  IN UINT32       From,
  IN UINT32       To
  )
{
  CHAR8   Line[80];
  UINTN   p;
  UINT32  o;
  UINT32  k;

  for (o = From; o < To; o += 32) {
    p = 0;
    for (k = 0; (k < 32) && (o + k < To) && (p + 3 < sizeof (Line)); k++) {
      p += AsciiSPrint (Line + p, sizeof (Line) - p, "%02x", B[o + k]);
    }

    Log (C_WHITE, "WF11 %a +%03x %a", Tag, o, Line);
  }
}

STATIC UINT8   mBss[32][6];
STATIC UINT32  mBssN = 0;

// 在資料環收到的封包裡找 802.11 beacon／probe response
STATIC
VOID
WfRxFrame (
  IN UINT32  Ring,
  IN UINT8   *B,
  IN UINT32  Len
  )
{
  UINT32  i;
  UINT32  k;
  UINT32  o;
  UINT8   Ch;
  UINT8   HtCh;
  UINT8   SLen;
  CHAR8   Ssid[40];
  BOOLEAN Dup;

  for (i = 24; (i + 40 < Len) && (i < 220); i++) {
    if (((B[i] != 0x80) && (B[i] != 0x50)) || (B[i + 1] != 0x00)) {
      continue;
    }

    if ((B[i] == 0x80) && ((B[i + 4] & B[i + 5] & B[i + 6] & B[i + 7] & B[i + 8] & B[i + 9]) != 0xFF)) {
      continue;                                     // beacon 的 addr1 必須是廣播
    }

    if ((B[i + 36] != 0) || (B[i + 37] > 32) || (i + 38 + B[i + 37] > Len)) {
      continue;
    }

    SLen = B[i + 37];
    for (k = 0; k < SLen; k++) {
      Ssid[k] = ((B[i + 38 + k] >= 0x20) && (B[i + 38 + k] < 0x7F)) ? (CHAR8)B[i + 38 + k] : '?';
    }

    Ssid[SLen] = 0;
    Ch   = 0;
    HtCh = 0;
    for (o = i + 36; o + 2 <= Len; o += 2 + B[o + 1]) {   // IE 走訪找 DS（3）；5G 常沒有 DS → HT Operation（61）主頻道
      if ((B[o] == 3) && (B[o + 1] == 1) && (o + 3 <= Len)) {
        Ch = B[o + 2];
        break;
      }

      if ((B[o] == 61) && (B[o + 1] >= 1) && (o + 3 <= Len) && (HtCh == 0)) {
        HtCh = B[o + 2];
      }
    }

    if (Ch == 0) {
      Ch = HtCh;
    }

    Dup = FALSE;
    for (k = 0; k < mBssN; k++) {
      if (CompareMem (mBss[k], B + i + 16, 6) == 0) {
        Dup = TRUE;
        break;
      }
    }

    if (!Dup && (mBssN < 32)) {
      CopyMem (mBss[mBssN], B + i + 16, 6);
      mBssN++;
      if (Ch > 14) {
        mAp5g++;
      }
      Log (
        C_GREEN,
        "WF11 AP #%u ch %u %02x:%02x:%02x:%02x:%02x:%02x \"%a\" (%a, RX%u @%u)",
        mBssN,
        Ch,
        B[i + 16],
        B[i + 17],
        B[i + 18],
        B[i + 19],
        B[i + 20],
        B[i + 21],
        (SLen == 0) ? "<hidden>" : Ssid,
        (B[i] == 0x80) ? "beacon" : "probe-resp",
        Ring,
        i
        );
    }

    return;
  }
}

// 消耗 RX4～RX6 一格（有的話）；回傳是否處理了封包
STATIC
BOOLEAN
WfRxDataPoll (
  IN  UINT32  r,                                    // 0＝RX4、1＝RX5、2＝RX6
  OUT UINT32  *Frames
  )
{
  volatile UINT32  *D;
  UINT8            *B;
  UINT32           Len;

  D = (volatile UINT32 *)RxDescP (r, mRxDIdx[r]);   // v0.21：RX4 48 格
  B = RxBufP (r, mRxDIdx[r]);
  InvalidateDataCacheRange ((VOID *)D, 16);
  if ((D[1] & DESC_DONE) == 0) {
    return FALSE;
  }

  InvalidateDataCacheRange (B, WD_RXBUF);
  Len = (D[1] >> 16) & 0x3FFF;
  if ((Len == 0) || (Len > WD_RXBUF)) {
    Len = WD_RXBUF;
  }

  (*Frames)++;
  if (*Frames <= 2) {
    Log (
      C_WHITE,
      "WF11 RX%u pkt len %u: %08x %08x %08x %08x %08x %08x %08x %08x",
      4 + r,
      Len,
      ((UINT32 *)B)[0],
      ((UINT32 *)B)[1],
      ((UINT32 *)B)[2],
      ((UINT32 *)B)[3],
      ((UINT32 *)B)[8],
      ((UINT32 *)B)[9],
      ((UINT32 *)B)[10],
      ((UINT32 *)B)[11]
      );
  }

  WfRxFrame (4 + r, B, Len);
  D[1] = (UINT32)WD_RXBUF << 16;
  WriteBackDataCacheRange ((VOID *)D, 16);
  ChipWr (WD_RXR (WD_RX_FIRST + r) + 8, mRxDIdx[r]);
  mRxDIdx[r] = (mRxDIdx[r] + 1) % RxCount (r);
  return TRUE;
}

STATIC
VOID
WfScan (
  VOID
  )
{
  UINT8    Pl[256];
  UINT8    *p;
  UINT32   Eid;
  UINT32   St;
  UINT32   W0;
  UINT32   W1;
  UINT32   t;
  UINT32   r;
  UINT32   Frames[3];
  UINT32   Events;
  BOOLEAN  Done;
  STATIC CONST UINT8  Ch5[25] = {                  // v0.20：加 DFS 頻道（被動掃描本來就可聽）
    36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165
  };
  UINT32   FLen;
  UINT32   k;
  UINT32   n;
  UINT32   EvtPt;
  UINT32   Frames7;

  mBssN   = 0;
  mAp5g   = 0;
  Frames7 = 0;
  EvtPt   = 0xFF;                                   // 事件封包的 RXD 類型（取 SCAN_REQ 回應那一包）
  // ① DEVINFO（CID 0x01）：{OwnMacIdx 0, DbdcIdx 0xFF, pad2} + tag0 ACTIVE {u16 0, u16 12, active 1, pad, mac[6]}
  ZeroMem (Pl, sizeof (Pl));
  Pl[0]                 = 0;
  Pl[1]                 = 0xFF;
  *(UINT16 *)(Pl + 4)   = 0;
  *(UINT16 *)(Pl + 6)   = 12;
  Pl[8]                 = 1;
  CopyMem (Pl + 10, mMac, 6);
  WfUniSet ("WF11 DEVINFO", 0x01, Pl, 16);

  // ② BSSINFO（CID 0x02）：{idx 0, pad3} + BASIC(32 B) + MLD(16 B)
  ZeroMem (Pl, sizeof (Pl));
  p                     = Pl + 4;
  *(UINT16 *)(p + 0)    = 0;                        // tag BASIC
  *(UINT16 *)(p + 2)    = 32;
  p[4]                  = 1;                        // ucActive
  p[5]                  = 0;                        // ucOwnMacIdx
  p[6]                  = 0;                        // ucHwBSSIndex
  p[7]                  = 0xFF;                     // ucDbdcIdx＝AUTO
  *(UINT32 *)(p + 8)    = 0x10001;                  // CONNECTION_INFRA_STA
  p[12]                 = 1;                        // MEDIA_STATE_DISCONNECTED
  p[13]                 = 0;                        // ucWmmIdx
  CopyMem (p + 14, mMac, 6);                     // aucBSSID
  *(UINT16 *)(p + 20)   = 0;                        // u2BcMcWlanidx
  *(UINT16 *)(p + 22)   = 100;                      // u2BcnInterval
  p[24]                 = 1;                        // ucDtimPeriod
  p[25]                 = 0xFF;                     // ucPhyMode（B/G/A/N/AC/AX）
  *(UINT16 *)(p + 26)   = 0xFE;                     // u2StaRecIdxOfAP
  *(UINT16 *)(p + 28)   = 2;                        // u2NonHTBasicPhyType
  p[30]                 = 0x0F;                     // ucPhyModeExt（AX6G＋BE）
  p                    += 32;
  *(UINT16 *)(p + 0)    = 0x1A;                     // tag MLD
  *(UINT16 *)(p + 2)    = 16;
  p[4]                  = 0xFF;                     // GroupMldId
  p[5]                  = 0;                        // OwnMldId
  CopyMem (p + 6, mMac, 6);
  p[12]                 = 0xFF;                     // OmRemapIdx
  WfUniSet ("WF11 BSSINFO", 0x02, Pl, 4 + 32 + 16);

  // ③ SCAN_REQ（CID 0x16）
  ZeroMem (Pl, sizeof (Pl));
  Pl[0]                 = 1;                        // ucSeqNum
  Pl[1]                 = 0;                        // ucBssIndex
  p                     = Pl + 4;
  *(UINT16 *)(p + 0)    = 1;                        // SCAN_REQ
  *(UINT16 *)(p + 2)    = 16;
  p[4]                  = 0;                        // 被動掃描
  p[5]                  = 0;
  p[6]                  = 0;
  *(UINT16 *)(p + 8)    = 110;                      // min dwell
  *(UINT16 *)(p + 10)   = 110;                      // dwell
  p                    += 16;
  *(UINT16 *)(p + 0)    = 10;                       // SSID
  *(UINT16 *)(p + 2)    = 8;
  p[4]                  = BIT0;                     // 萬用 SSID
  p                    += 8;
  *(UINT16 *)(p + 0)    = 11;                       // BSSID（全 0）
  *(UINT16 *)(p + 2)    = 12;
  p                    += 12;
  n                     = 13 + ARRAY_SIZE (Ch5);
  *(UINT16 *)(p + 0)    = 12;                       // CHANNEL
  *(UINT16 *)(p + 2)    = (UINT16)(8 + n * 2);
  p[4]                  = 4;                        // SCAN_CHANNEL_SPECIFIED
  p[5]                  = (UINT8)n;
  for (k = 0; k < 13; k++) {
    p[8 + k * 2]     = 1;                           // BAND_2G4
    p[8 + k * 2 + 1] = (UINT8)(k + 1);
  }

  for (k = 0; k < ARRAY_SIZE (Ch5); k++) {
    p[8 + (13 + k) * 2]     = 2;                    // BAND_5G
    p[8 + (13 + k) * 2 + 1] = Ch5[k];
  }

  p                    += 8 + n * 2;
  *(UINT16 *)(p + 0)    = 13;                       // IE（0）
  *(UINT16 *)(p + 2)    = 8;
  p                    += 8;
  *(UINT16 *)(p + 0)    = 14;                       // MISC
  *(UINT16 *)(p + 2)    = 12;
  p                    += 12;
  Eid = WfUniSet ("WF11 SCAN_REQ", 0x16, Pl, (UINT32)(p - Pl));
  EvtPt = ((UINT32 *)mEvt)[0] >> 27;
  Log (C_WHITE, "WF11 event RXD dw0 %08x -> pkt type %u", ((UINT32 *)mEvt)[0], EvtPt);

  // 12 s 內輪詢 RX4～RX6 資料環與 RX7 事件環（38 頻道×110 ms≈4.2 s）
  Frames[0] = 0;
  Frames[1] = 0;
  Frames[2] = 0;
  Events    = 0;
  Done      = FALSE;
  for (t = 0; (t < 12000) && !Done; t++) {
    for (r = 0; r < 3; r++) {
      while (WfRxDataPoll (r, &Frames[r])) {
      }
    }

    Eid = WfWaitEvent (1, &St, &W0, &W1);
    if ((Eid != 0xFF) && (((EvtPt != 0xFF) && ((((UINT32 *)mEvt)[0] >> 27) != EvtPt)) || ((Eid == 0) && (mEvtLen <= 32)))) {
      Frames7++;                                    // RX7 上的非事件封包（beacon 等）
      if (Frames7 <= 2) {
        Log (C_WHITE, "WF11 RX7 pkt pt %u dw0 %08x %08x %08x %08x", ((UINT32 *)mEvt)[0] >> 27, ((UINT32 *)mEvt)[0], ((UINT32 *)mEvt)[1], ((UINT32 *)mEvt)[2], ((UINT32 *)mEvt)[3]);
        WfHexDump ("RX7", mEvt, 32, 160);
      }

      FLen = ((UINT32 *)mEvt)[0] & 0xFFFF;         // wifi17：beacon 的 RXD dw0[15:0]＝整包位元組數（0x167）
      if ((FLen < 0x60) || (FLen > WD_RXBUF)) {
        FLen = WD_RXBUF;
      }

      WfRxFrame (7, mEvt, FLen);
    } else if (Eid != 0xFF) {
      Events++;
      if (Eid != 0x0B) {
        Log (C_WHITE, "WF11 t=%ums event EID %02x len %u opt %02x: %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x", t, Eid, mEvtLen, mEvt[38], mEvt[48], mEvt[49], mEvt[50], mEvt[51], mEvt[52], mEvt[53], mEvt[54], mEvt[55], mEvt[56], mEvt[57], mEvt[58], mEvt[59]);
      }

      if (Eid == 0x0E) {                            // SCAN_DONE
        Done = TRUE;
      }
    }
  }

  for (r = 0; r < 3; r++) {                         // 最後再清一次資料環
    while (WfRxDataPoll (r, &Frames[r])) {
    }
  }

  mApCount = mBssN;
  if (Done) {
    mFlags |= KWH_F_SCAN;
  }

  Log (
    (mBssN > 0) ? C_GREEN : C_YELLOW,
    "WF11 RESULT scan %a %u ms: %u APs (2.4G %u, 5G %u) RX4-7 %u/%u/%u/%u ev %u",
    Done ? "done" : "timeout",
    t,
    mBssN,
    mBssN - mAp5g,
    mAp5g,
    Frames[0],
    Frames[1],
    Frames[2],
    Frames7,
    Events
    );
}

// ---------------- W7：WF12 國碼＋NVRAM 下發（原廠 wlanLoadManufactureData） ----------------

// NVRAM（WIFI_CFG_PARAM_STRUCT）檔頭 0x100 B：+0 u16 Part1OwnVersion、+2 PeerVersion、+4 MAC[6]、+10 國碼[2]、
// +0xC5 ucSupport5GBand、+0xF0 ucEnable5GBand；+0x100 起 TLV {u8 id, u8 lenLSB, u8 lenMSB, data}，三個 0 結束
#define NV_HDR           0x100
#define NV_FRAG          1500                         // CMD_NVRAM_FRAGMENT＝0x5DC
#define NV_MAXTLV        64

STATIC
BOOLEAN
WfMacValid (
  IN CONST UINT8  *M
  )
{
  UINTN  k;
  UINT8  Or;
  UINT8  And;

  Or  = 0;
  And = 0xFF;
  for (k = 0; k < 6; k++) {
    Or  |= M[k];
    And &= M[k];
  }

  return (BOOLEAN)((Or != 0) && (And != 0xFF) && ((M[0] & 1) == 0));
}

// 檢查 NVRAM：TLV 鏈要在檔案內、每段（第一段含 0x100 檔頭）都 ≤1500 B；回傳 TLV 數（0＝無效）
STATIC
UINT32
WfNvCheck (
  IN BOOLEAN  Print
  )
{
  UINT32  o;
  UINT32  Len;
  UINT32  n;
  UINT32  Start;
  UINT8   Ids[NV_MAXTLV];
  UINT16  Lens[NV_MAXTLV];
  CHAR8   Line[100];
  UINTN   p;
  UINT32  k;

  if ((mNv == NULL) || (mNvLen < NV_HDR + 3) || (mNvLen > SIZE_64KB)) {
    return 0;
  }

  n     = 0;
  o     = NV_HDR;
  Start = 0;
  while (o + 3 <= mNvLen) {
    if ((mNv[o] == 0) && (mNv[o + 1] == 0) && (mNv[o + 2] == 0)) {
      break;                                        // 原廠：三個位元組都 0＝結束
    }

    Len = 3 + mNv[o + 1] + ((UINT32)mNv[o + 2] << 8);
    if ((o + Len > mNvLen) || (o + Len - Start > NV_FRAG) || (n >= NV_MAXTLV)) {
      if (Print) {
        Log (C_RED, "WF12 NVRAM TLV #%u id %u len %u at 0x%x does not fit (file %u B)", n, mNv[o], Len - 3, o, (UINT32)mNvLen);
      }

      return 0;
    }

    Ids[n]  = mNv[o];
    Lens[n] = (UINT16)(Len - 3);
    n++;
    o    += Len;
    Start = o;
  }

  if (n == 0) {
    if (Print) {
      Log (C_RED, "WF12 NVRAM has no TLV at 0x100 - not a MT66xx WIFI NVRAM");
    }

    return 0;
  }

  if (Print) {
    Log (
      C_WHITE,
      "WF12 NVRAM %u B v%04x/%04x MAC %02x:%02x:%02x:%02x:%02x:%02x CC %c%c 5G %u/%u %u TLV end %x",
      (UINT32)mNvLen,
      *(UINT16 *)(mNv + 0),
      *(UINT16 *)(mNv + 2),
      mNv[4],
      mNv[5],
      mNv[6],
      mNv[7],
      mNv[8],
      mNv[9],
      ((mNv[10] >= 0x20) && (mNv[10] < 0x7F)) ? mNv[10] : '.',
      ((mNv[11] >= 0x20) && (mNv[11] < 0x7F)) ? mNv[11] : '.',
      mNv[0xC5],
      mNv[0xF0],
      n,
      o
      );
    p       = 0;
    Line[0] = 0;
    for (k = 0; k < n; k++) {
      p += AsciiSPrint (Line + p, sizeof (Line) - p, "%u:%u ", Ids[k], Lens[k]);
      if ((p + 12 >= sizeof (Line)) || (k + 1 == n)) {
        Log (C_WHITE, "WF12 NVRAM TLV id:len %a", Line);
        p       = 0;
        Line[0] = 0;
      }
    }
  }

  return n;
}

// rlmDomainSendDomainInfoCmd_V2 → nicUniCmdSetDomainV2：UNI CID 0x15
STATIC
UINT32
WfDomain (
  VOID
  )
{
  STATIC UINT8        Pl[8 + 8 + 40 * 8];
  STATIC CONST UINT8  C5[25] = {
    36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165
  };
  UINT8               *c;
  UINT32              k;
  UINT32              n;
  UINT32              St;

  ZeroMem (Pl, sizeof (Pl));
  *(UINT32 *)(Pl + 0) = mCountry;                   // rlmDomainAlpha2ToU32：alpha[i]<<(8*i)
  Pl[4]               = 0;                          // uc2G4Bandwidth CONFIG_BW_20_40M
  Pl[5]               = 0;                          // uc5GBandwidth
  Pl[6]               = 0;                          // uc6GBandwidth
  n                   = 13 + ARRAY_SIZE (C5);
  *(UINT16 *)(Pl + 8)  = 2;                         // UNI_CMD_DOMAIN_TAG_ACTCHNL
  *(UINT16 *)(Pl + 10) = (UINT16)(8 + n * 8);
  Pl[12]              = 13;                         // u1ActiveChNum2g
  Pl[13]              = (UINT8)ARRAY_SIZE (C5);     // u1ActiveChNum5g
  Pl[14]              = 0;                          // u1ActiveChNum6g
  c                   = Pl + 16;                    // CMD_DOMAIN_CHANNEL {u16 ch, pad2, u32 eFlags}
  for (k = 0; k < 13; k++, c += 8) {
    *(UINT16 *)c       = (UINT16)(k + 1);
    *(UINT32 *)(c + 4) = 0;
  }

  for (k = 0; k < ARRAY_SIZE (C5); k++, c += 8) {
    *(UINT16 *)c       = C5[k];
    *(UINT32 *)(c + 4) = ((C5[k] >= 52) && (C5[k] <= 144)) ? 0x0AU : 0;   // IEEE80211_CHAN_NO_IR|RADAR
  }

  St = WfUniSet ("WF12 DOMAIN", 0x15, Pl, (UINT32)(c - Pl));
  Log (
    (St == 0) ? C_GREEN : C_YELLOW,
    "WF12 country '%c%c' (%04x) 2.4G 13 ch, 5G %u ch (DFS passive) -> %a",
    (CHAR8)(mCountry & 0xFF),
    (CHAR8)((mCountry >> 8) & 0xFF),
    mCountry,
    (UINT32)ARRAY_SIZE (C5),
    (St == 0) ? "accepted" : "NOT accepted"
    );
  return St;
}

// wlanLoadManufactureData（fragment 版）→ nicUniCmdNvramFragmentHandler：UNI CID 0x2E {rsv 4} + tag 0 len 0x5E0 + 1500 B
STATIC
BOOLEAN
WfNvSend (
  VOID
  )
{
  STATIC UINT8  Pl[8 + NV_FRAG];
  UINT32        o;
  UINT32        Start;
  UINT32        Len;
  UINT32        Frag;
  UINT32        St;
  UINT32        Bad;
  CHAR8         Tag[24];

  Frag  = 0;
  Bad   = 0;
  Start = 0;
  o     = NV_HDR;
  while (o + 3 <= mNvLen) {
    if ((mNv[o] == 0) && (mNv[o + 1] == 0) && (mNv[o + 2] == 0)) {
      break;
    }

    Len = 3 + mNv[o + 1] + ((UINT32)mNv[o + 2] << 8);
    o  += Len;                                      // 這一段＝[Start, o)
    ZeroMem (Pl, sizeof (Pl));
    *(UINT16 *)(Pl + 4) = 0;                        // tag（原廠 fragment handler 不設）
    *(UINT16 *)(Pl + 6) = 0x5E0;
    CopyMem (Pl + 8, mNv + Start, o - Start);       // WfNvCheck 已保證 ≤1500
    AsciiSPrint (Tag, sizeof (Tag), "WF12 NVRAM#%u", Frag);
    St = WfUniSet (Tag, 0x2E, Pl, sizeof (Pl));
    if (St != 0) {
      Bad++;
    }

    Frag++;
    Start = o;
  }

  Log (
    (Bad == 0) ? C_GREEN : C_YELLOW,
    "WF12 RESULT NVRAM sent in %u fragments, %u not accepted",
    Frag,
    Bad
    );
  return (BOOLEAN)((Frag != 0) && (Bad == 0));
}

STATIC
VOID
WfManufacture (
  VOID
  )
{
  UINT32  Ntlv;

  Ntlv = WfNvCheck (TRUE);
  if (Ntlv == 0) {
    Log (
      C_YELLOW,
      "WF12 no usable NVRAM (%a): country %c%c only, MAC 02:4b:4c:4d:54:01",
      (mNv == NULL) ? "WIFI missing" : "invalid",
      (CHAR8)(mCountry & 0xFF),
      (CHAR8)((mCountry >> 8) & 0xFF)
      );
  } else {
    if (WfMacValid (mNv + 4)) {
      CopyMem (mMac, mNv + 4, 6);
      mFlags |= KWH_F_NVMAC;
    } else {
      Log (C_YELLOW, "WF12 NVRAM MAC invalid - keep 02:4b:4c:4d:54:01");
    }

    if ((mNv[10] >= 'A') && (mNv[10] <= 'Z') && (mNv[11] >= 'A') && (mNv[11] <= 'Z')) {
      mCountry = (UINT32)mNv[10] | ((UINT32)mNv[11] << 8);
    }
  }

  if (WfDomain () == 0) {
    mFlags |= KWH_F_DOMAIN;
  }

  if ((Ntlv != 0) && WfNvSend ()) {
    mFlags |= KWH_F_NVRAM;
  }

  Log (
    C_WHITE,
    "WF12 own MAC %02x:%02x:%02x:%02x:%02x:%02x (%a)",
    mMac[0],
    mMac[1],
    mMac[2],
    mMac[3],
    mMac[4],
    mMac[5],
    ((mFlags & KWH_F_NVMAC) != 0) ? "from NVRAM" : "local default"
    );
  if (Ntlv != 0) {
    WfNicCap (TRUE);                                // 下發後再查一次：看韌體的 MAC／版本有沒有變
  }
}

// ---------------- W8：交接給 Windows（KWH1） ----------------

STATIC
UINT32
WfCrc32 (
  IN CONST UINT8  *P,
  IN UINT32       N
  )
{
  UINT32  C;
  UINT32  i;
  UINT32  b;

  C = 0xFFFFFFFFU;                                  // 標準 CRC-32（反射 0xEDB88320），與 Windows 端同一份演算法
  for (i = 0; i < N; i++) {
    C ^= P[i];
    for (b = 0; b < 8; b++) {
      C = (C >> 1) ^ (0xEDB88320U & (0U - (C & 1)));
    }
  }

  return ~C;
}

// 交接區塊（DMA 區 +0x1000，256 B，全部 little-endian u32）；Windows 端 KlimtWifi.sys 的 KWH 結構必須同版面
STATIC
VOID
WfHandoffWrite (
  IN EFI_PHYSICAL_ADDRESS  DmaMem
  )
{
  UINT32  *H;

  H = (UINT32 *)(mDmaBase + OFF_HANDOFF);
  ZeroMem (H, KWH_SIZE);
  H[0]  = KWH_MAGIC;
  H[1]  = KWH_VERSION;
  H[2]  = KWH_SIZE;
  H[3]  = 0x0015;                                   // 探針版本 0.21
  H[4]  = (UINT32)DmaMem;
  H[5]  = (UINT32)RShiftU64 (DmaMem, 32);
  H[6]  = WD_PAGES;
  H[7]  = (UINT32)(UINTN)mEmi;
  H[8]  = WF_EMI_SIZE;
  H[9]  = (UINT32)mBar0;
  H[10] = (UINT32)mBar0Size;
  H[11] = OFF_TXCMD;
  H[12] = WD_NCMD;
  H[13] = OFF_TXBUF;
  H[14] = 0x900;
  H[15] = OFF_RXD;
  H[16] = WD_NRX;
  H[17] = WD_RX_FIRST;
  H[18] = WD_RX_N;
  H[19] = OFF_RXBUF;
  H[20] = WD_RXBUF;
  H[21] = OFF_TXDL;
  H[22] = WD_NDL;
  H[23] = OFF_DLBUF;
  H[24] = mCmdIdx;                                  // TX15 下一格
  H[25] = mRxIdx;                                   // RX7 下一格
  H[26] = mRxDIdx[0];                               // RX4～RX6 下一格
  H[27] = mRxDIdx[1];
  H[28] = mRxDIdx[2];
  H[29] = mSeq;
  H[30] = mFlags;
  CopyMem (&H[31], mMac, 6);                        // +0x7C MAC、+0x82 pad
  H[33] = mCountry;
  H[34] = mApCount;
  H[35] = mAp5g;
  H[36] = mDlIdx;
  H[37] = ChipRd (0x1C0200);                        // 交接當下的 TOP_HCR（Windows 端比對用）
  H[39] = OFF_TX0D;                                 // v0.21（KWH 版本 2）：TX0 資料環
  H[40] = WD_NTX0;
  H[41] = OFF_TX0BUF;
  H[42] = WD_TX0BUF;
  H[43] = OFF_RX4D;                                 //                     RX4 資料環（48 格）
  H[44] = WD_NRX4;
  H[45] = OFF_RX4BUF;
  H[46] = WD_RXBUF;
  H[47] = ChipRd (WD_TXR (0) + 8);                  //                     TX0 CIDX（應為 0）
  H[48] = mPhyFlags;
  H[49] = mPhyCal;
  H[50] = mShdl;
  H[51] = mLogTotal;
  H[63] = WfCrc32 ((UINT8 *)H, KWH_SIZE - 4);
  WriteBackDataCacheRange (H, KWH_SIZE);
}

// v0.21：原廠 wlanGetEpaElnaFromNvram：NVRAM 0x100 起的 TLV 裡 id 7/8/9/21（mask 0x200380）或 id≥0x80 的整條 TLV
//        依序串起來；0x100 的 id≠0 → 沒有；總長補到 4 的倍數、上限 0x400
STATIC
UINT32
WfEpaElna (
  OUT UINT8  *Out                                   // 至少 0x400 B
  )
{
  UINT32  Off;
  UINT32  End;
  UINT32  Id;
  UINT32  L;
  UINT32  n;

  n = 0;
  if ((mNv == NULL) || (mNvLen < 0x106) || (mNv[0x100] != 0)) {
    return 0;
  }

  End = 0x100 + ((UINT32)mNv[0x104] | ((UINT32)mNv[0x105] << 8));
  if (End > mNvLen) {
    End = (UINT32)mNvLen;
  }

  for (Off = 0x100; Off + 3 <= End; Off += 3 + L) {
    Id = mNv[Off];
    L  = (UINT32)mNv[Off + 1] | ((UINT32)mNv[Off + 2] << 8);
    if ((Id == 0) && (L == 0)) {
      break;
    }

    if (Off + 3 + L > End) {
      break;
    }

    if (((Id <= 0x15) && (((1U << Id) & 0x200380U) != 0)) || ((Id & 0x80) != 0)) {
      if (n + 3 + L > 0x400) {
        break;
      }

      CopyMem (Out + n, mNv + Off, 3 + L);
      n += 3 + L;
    }
  }

  while (((n & 3) != 0) && (n < 0x400)) {
    Out[n++] = 0;
  }

  return n;
}

// v0.21：原廠 wlanSendPhyAction（v1）：Tag 2＝COM_FEM（action 3）、Tag 1＋Cmd 1/2＝CAL（action 4）
//   封包 {u32 0x556789AA, u8 action, u8 1, u16 後面長度}
//   COM_FEM：TLV0{nv} TLV2{0x74 FEM} TLV3{0x28 LAA}
//   CAL：    TLV1{4: cmd, 1, g_fgCalDisabled=0, 0} TLV0{nv} TLV2 TLV3
//   init 命令 CID 8 → 回應 init 事件 EID 5（INIT_EVENT_ID_PHY_ACTION）28 B：
//   +0 magic、+8 u16 tag（0 NVRAM／2 FEM／1 CAL）、+0xC ucEvent（CAL：0x81/0x82）、+0xD status、+0x10 emiAddr、+0x14 emiLen
STATIC
BOOLEAN
WfPhyAction (
  IN UINT32       Tag,
  IN UINT32       Cmd,
  IN CONST UINT8  *Nv,
  IN UINT32       NvLen,
  IN CONST UINT8  *Fem,                             // 0x9C B（TLV2 資料 0x74＋TLV3 資料 0x28）
  IN CONST UINT8  *Raw,                             // v0.22：非 NULL＝整包照送（connfem SKU，Tag 0）
  IN UINT32       RawLen
  )
{
  STATIC UINT8  Pkt[0x400 + 0xC0];
  UINT32        n;
  UINT32        Eid;
  UINT32        St;
  UINT32        W0;
  UINT32        W1;
  UINT32        t;
  CONST UINT8   *R;

  ZeroMem (Pkt, sizeof (Pkt));
  if (Raw != NULL) {
    if ((RawLen < 12) || (RawLen > sizeof (Pkt))) {
      return FALSE;
    }

    CopyMem (Pkt, Raw, RawLen);
    n          = RawLen;
    mPhyFlags |= BIT6;
    goto Send;
  }

  *(UINT32 *)(Pkt + 0) = 0x556789AAU;
  Pkt[5]               = 1;
  n                    = 8;
  if (Tag == 1) {
    Pkt[4]                   = 4;
    *(UINT16 *)(Pkt + n)     = 1;
    *(UINT16 *)(Pkt + n + 2) = 4;
    Pkt[n + 4]               = (UINT8)Cmd;
    Pkt[n + 5]               = 1;
    Pkt[n + 6]               = 0;               // g_fgCalDisabled
    n                       += 8;
  } else {
    Pkt[4] = 3;
  }

  *(UINT16 *)(Pkt + n)     = 0;
  *(UINT16 *)(Pkt + n + 2) = (UINT16)NvLen;
  CopyMem (Pkt + n + 4, Nv, NvLen);
  n                       += 4 + NvLen;
  *(UINT16 *)(Pkt + n)     = 2;
  *(UINT16 *)(Pkt + n + 2) = 0x74;
  CopyMem (Pkt + n + 4, Fem, 0x74);
  n                       += 4 + 0x74;
  *(UINT16 *)(Pkt + n)     = 3;
  *(UINT16 *)(Pkt + n + 2) = 0x28;
  CopyMem (Pkt + n + 4, Fem + 0x74, 0x28);
  n                       += 4 + 0x28;
  *(UINT16 *)(Pkt + 6)     = (UINT16)(n - 8);
  mPhyFlags               |= (Tag == 1) ? BIT2 : BIT0;
Send:
  if (!WfSendCmd (8, Pkt, n)) {
    Log (C_RED, "WF8 PHYACT tag %u not taken by DMA (T15 DIDX=%u)", Tag, ChipRd (WD_TXR (WD_RING_CMD) + 12));
    return FALSE;
  }

  for (t = 0; t < 8; t++) {                         // 最多約 8 s（校正可能要幾秒）
    Eid = WfWaitEvent (1000, &St, &W0, &W1);
    if (Eid == 0xFF) {
      continue;
    }

    if (Eid != 5) {
      Log (C_YELLOW, "WF8 PHYACT tag %u: other event EID %02x len %u", Tag, Eid, mEvtLen);
      continue;
    }

    R = mEvt + 40;
    Log (
      (R[13] == 0) ? C_GREEN : C_YELLOW,
      "WF8 PHYACT tag %u cmd %u len %u -> magic %08x tag %u evt %02x st %u emi %08x/%x",
      Tag,
      Cmd,
      n,
      *(CONST UINT32 *)R,
      *(CONST UINT16 *)(R + 8),
      R[12],
      R[13],
      *(CONST UINT32 *)(R + 16),
      *(CONST UINT32 *)(R + 20)
      );
    if (Tag == 1) {
      mPhyCal = ((UINT32)R[12] << 8) | R[13];
      if (R[13] == 0) {
        mPhyFlags |= BIT3;
      }
    } else if ((Raw != NULL) && (R[13] == 0)) {
      mPhyFlags |= BIT7;
    } else if (R[13] == 0) {
      mPhyFlags |= BIT1;
    }

    return (BOOLEAN)(R[13] == 0);
  }

  Log (C_RED, "WF8 PHYACT tag %u: no response (EID 5) in 8 s", Tag);
  return FALSE;
}

// v0.21：PHY RAM（DSP）下載之前做 wlanPhyAction（COM_FEM → CAL cmd 1）
STATIC
VOID
WfPhyActions (
  VOID
  )
{
  STATIC UINT8  Nv[0x400];
  STATIC UINT8  Fem[0x9C];
  UINT8         *F;
  UINTN         FLen;
  UINT32        NvLen;

  F = NULL;
  if (WfLoadFile (L"NOPHYACT", &F, &FLen)) {
    FreePool (F);
    mPhyFlags |= BIT4;
    Log (C_YELLOW, "WF8 PHYACT skipped (\\klimt\\wifi\\NOPHYACT present)");
    return;
  }

  ZeroMem (Fem, sizeof (Fem));
  F = NULL;
  if (WfLoadFile (L"FEM", &F, &FLen)) {
    if (FLen == sizeof (Fem)) {
      CopyMem (Fem, F, sizeof (Fem));
      mPhyFlags |= BIT5;
    } else {
      Log (C_YELLOW, "WF8 FEM file %u B (need %u) - ignored, FEM = 0", (UINT32)FLen, (UINT32)sizeof (Fem));
    }

    FreePool (F);
  }

  NvLen = WfEpaElna (Nv);
  Log (
    C_WHITE,
    "WF8 PHYACT ePA/eLNA %u B from NVRAM (%a), FEM %a",
    NvLen,
    (mNv != NULL) ? "loaded" : "missing",
    ((mPhyFlags & BIT5) != 0) ? "from FEM file" : "all 0 (no connfem)"
    );
  // v0.22：第一步＝connfem SKU（原廠 V2 封包），檔案優先，NOFEMSKU 退回 v0.21 COM_FEM
  F = NULL;
  if (WfLoadFile (L"NOFEMSKU", &F, &FLen)) {
    FreePool (F);
    Log (C_YELLOW, "WF8 PHYACT NOFEMSKU present: v0.21 COM_FEM (all-0 FEM)");
    WfPhyAction (2, 0, Nv, NvLen, Fem, NULL, 0);
  } else {
    F = NULL;
    if (WfLoadFile (L"FEMSKU", &F, &FLen) && (FLen >= 12) && (FLen <= 0x400) && (*(CONST UINT32 *)F == 0x556789AAU)) {
      Log (C_WHITE, "WF8 PHYACT connfem SKU from \\klimt\\wifi\\FEMSKU (%u B)", (UINT32)FLen);
      WfPhyAction (0, 0, Nv, NvLen, Fem, F, (UINT32)FLen);
    } else {
      Log (C_WHITE, "WF8 PHYACT connfem SKU built-in klimt qm42655_qm45655_2g2a_o12u (%u B)", (UINT32)sizeof (mFemSkuKlimt));
      WfPhyAction (0, 0, Nv, NvLen, Fem, mFemSkuKlimt, (UINT32)sizeof (mFemSkuKlimt));
    }

    if (F != NULL) {
      FreePool (F);
    }
  }

  WfPhyAction (1, 1, Nv, NvLen, Fem, NULL, 0);
}

STATIC
VOID
WfRamDownload (
  VOID
  )
{
  UINT8    *Phy;
  UINTN    PhyLen;
  UINT8    *Ram;
  UINTN    RamLen;
  UINT32   t;
  UINT32   n;
  UINT32   V[4];
  UINT32   P[4];
  UINT32   k;
  BOOLEAN  Ready;

  WfListVolumes ();
  Phy = NULL;
  Ram = NULL;
  if (!WfLoadFile (L"WIFI_MT6653_PHY_RAM_CODE_2g2a_1.bin", &Phy, &PhyLen) ||
      !WfLoadFile (L"WIFI_RAM_CODE_MT6653_2g2a_1.bin", &Ram, &RamLen))
  {
    mFwMissing = TRUE;
    Log (C_YELLOW, "WF8 RESULT skipped: firmware not on ESP yet - plug a USB stick with \\klimt\\wifi\\ (auto-copy to ESP)");
    goto Done;
  }

  if (!WfLoadFile (mFwNames[2], &mNv, &mNvLen)) {   // v0.20：NVRAM（可選）
    mNvMissing = TRUE;
    mNv        = NULL;
    mNvLen     = 0;
  }

  WfPhyActions ();                                  // v0.21：原廠 wlanDownloadFW 的 phyAction（patch 後、DSP 前）
  Log (C_WHITE, "WF8 before PHY cfg48C=%08x", CfgRd (1, 0, 0x48C));
  if (!WfRamImage ("PHY", Phy, PhyLen, 7, BIT3)) {  // wlanDownloadDspFw：idx 7、FW_START opt 8
    Log (C_RED, "WF8 RESULT PHY RAM download FAILED");
    goto Done;
  }

  WfEmiScan ("after PHY");
  Log (C_WHITE, "WF8 before N9 cfg48C=%08x", CfgRd (1, 0, 0x48C));
  if (!WfRamImage ("N9", Ram, RamLen, 0, 0)) {      // wlanConnacFormatDownload(IMG_DL_IDX_N9_FW)
    Log (C_RED, "WF8 RESULT N9 RAM download FAILED");
    goto Done;
  }

  // 原廠 wlanCheckWifiFunc：EP 設定空間 0x48C 的 b28 與 b29 同時為 1＝Wi-Fi 就緒（另一條路是讀 EMI sw_sync）
  Ready = FALSE;
  P[0]  = CfgRd (1, 0, 0x48C);
  P[1]  = ChipRd (0xE0204);
  P[2]  = ChipRd (0xE00F0);
  P[3]  = ChipRd (0xE0010);
  Log (C_WHITE, "WF8 t=0 cfg48C=%08x PC=%08x MISC=%08x LPCTL=%08x", P[0], P[1], P[2], P[3]);
  n = 0;
  for (t = 1; t <= 60; t++) {                       // 3 s，每 50 ms
    gBS->Stall (50000);
    V[0] = CfgRd (1, 0, 0x48C);
    V[1] = ChipRd (0xE0204);
    V[2] = ChipRd (0xE00F0);
    V[3] = ChipRd (0xE0010);
    for (k = 0; k < 4; k++) {
      if (V[k] != P[k]) {
        break;
      }
    }

    if ((k < 4) && (n < 12)) {
      Log (C_YELLOW, "WF8 t=%ums cfg48C=%08x PC=%08x MISC=%08x LPCTL=%08x", t * 50, V[0], V[1], V[2], V[3]);
      n++;
    }

    CopyMem (P, V, sizeof (P));
    if ((V[0] & 0x30000000U) == 0x30000000U) {
      Ready = TRUE;
      break;
    }
  }

  WfEmiScan ("after N9");
  Log (
    Ready ? C_GREEN : C_YELLOW,
    "WF8 RESULT N9 started, %a (cfg48C=%08x after %u ms)",
    Ready ? "WIFI READY" : "ready bits not seen",
    P[0],
    t * 50
    );
  if (Ready) {
    mUniPhase = TRUE;                               // v0.21：之後 EID 04＝FwLog2Host
    mFlags |= KWH_F_READY;
    if (WfNicCap (FALSE)) {
      mFlags |= KWH_F_NICCAP;
    }

    WfManufacture ();                               // WF12：國碼＋NVRAM
    WfScan ();
  }

Done:
  if (mNv != NULL) {
    FreePool (mNv);
    mNv    = NULL;
    mNvLen = 0;
  }

  if (Phy != NULL) {
    FreePool (Phy);
  }

  if (Ram != NULL) {
    FreePool (Ram);
  }
}

STATIC
VOID
WfMcuPing (
  VOID
  )
{
  EFI_PHYSICAL_ADDRESS  Mem;
  UINT8                 Sema[4];
  UINT32                Eid;
  UINT32                St;
  UINT32                W0;
  UINT32                W1;

  ChipWr (0x1F5214, 0);                             // mt6653_mcu_init：chip 0x70025214=0
  ChipWr (0xE0128, 0);                              //                  chip 0x20060128=0
  Log (
    C_WHITE,
    "WF5 mcu_init 70025214=%08x 20060128=%08x B160=%08x 1604=%08x",
    ChipRd (0x1F5214),
    ChipRd (0xE0128),
    ChipRd (0x1AB160),
    ChipRd (0xC1604)
    );
  // mt6653SetupMcuEmiAddr：chip 0x20060D1C＝EMI base>>16、0x7C05B2E0＝EMI size
  mEmi    = NULL;
  mEmiMem = 0xFFFFFFFF;
  if (!EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress, WF_MEMTYPE, WF_EMI_PAGES, &mEmiMem))) {
    mEmi = (UINT8 *)(UINTN)ALIGN_VALUE (mEmiMem, SIZE_64KB);
    ZeroMem (mEmi, WF_EMI_SIZE);
    WriteBackInvalidateDataCacheRange (mEmi, WF_EMI_SIZE);
    ChipWr (0xE0D1C, (UINT32)((UINTN)mEmi >> 16));
    ChipWr (0x1AB2E0, WF_EMI_SIZE);
    Log (
      C_WHITE,
      "WF5 EMI %lx size %x -> 20060D1C=%08x 7C05B2E0=%08x",
      (UINT64)(UINTN)mEmi,
      WF_EMI_SIZE,
      ChipRd (0xE0D1C),
      ChipRd (0x1AB2E0)
      );
    Log (C_WHITE, "WF5 EMI2 7C05B2E4=%08x 7C05B2EC=%08x", ChipRd (0x1AB2E4), ChipRd (0x1AB2EC));
  } else {
    mEmiMem = 0;
    Log (C_RED, "WF5 EMI 12 MiB below 4 GiB not available - EMI not set");
  }

  Log (C_WHITE, "WF5 >WFDMA mt6653 setup (TX15 cmd, TX16 raw fw data, RX4-7)");
  if (!WfDmaSetup (&Mem)) {
    if (mEmiMem != 0) {
      gBS->FreePages (mEmiMem, WF_EMI_PAGES);
      mEmiMem = 0;
      mEmi    = NULL;
    }

    return;
  }

  ZeroMem (Sema, sizeof (Sema));
  Sema[0] = 1;                                       // PATCH_GET_SEMA_CONTROL
  if (!WfSendCmd (0x10, Sema, sizeof (Sema))) {
    Log (C_RED, "WF5 RESULT PATCH_SEMA not taken by DMA (T15 DIDX=%u)", ChipRd (WD_TXR (WD_RING_CMD) + 12));
  } else {
    Eid = WfWaitEvent (1000, &St, &W0, &W1);
    Log (
      (Eid == EID_PATCH_SEMA) ? C_GREEN : C_RED,
      "WF5 RESULT PATCH_SEMA EID=%02x st=%u hdr=%08x %08x",
      Eid,
      St,
      W0,
      W1
      );
    if ((Eid == EID_PATCH_SEMA) && (St == 2)) {     // 取得號誌、需要 patch
      mPatchOk = FALSE;
      WfPatchDownload ();
      if (mPatchOk) {
        mFlags |= KWH_F_PATCH;
        WfPostPatch ();
        WfRamDownload ();
      }
    } else if ((Eid == EID_PATCH_SEMA) && (St == 1)) {
      Log (C_YELLOW, "WF6 patch already downloaded (st=1) - skip");
    }
  }

#if WF_HANDOFF
  if ((mFlags & (KWH_F_PATCH | KWH_F_READY | KWH_F_NICCAP)) == (KWH_F_PATCH | KWH_F_READY | KWH_F_NICCAP)) {
    // 交接：DMA 照跑、記憶體（EfiReservedMemoryType）不釋放、EP 保持 BME；Windows KlimtWifi.sys 接手
    WfHandoffWrite (Mem);
    WriteBackDataCacheRange (mDmaBase, EFI_PAGES_TO_SIZE (WD_PAGES));
    mHandoff = TRUE;
    Log (
      C_GREEN,
      "WF13 HANDOFF flags %02x: stays on for Windows, DMA %lx KWH1 +1000, EMI %lx",
      mFlags,
      Mem,
      (UINT64)(UINTN)mEmi
      );
    Log (
      C_WHITE,
      "WF13 T15 %u %u/%u R7 %u %u/%u HCR %08x LPCTL %08x GLO %08x",
      mCmdIdx,
      ChipRd (WD_TXR (WD_RING_CMD) + 8),
      ChipRd (WD_TXR (WD_RING_CMD) + 12),
      mRxIdx,
      ChipRd (WD_RXR (WD_RING_EVT) + 8),
      ChipRd (WD_RXR (WD_RING_EVT) + 12),
      ChipRd (0x1C0200),
      ChipRd (0xE0010),
      ChipRd (WD_GLO)
      );
    Log (
      C_WHITE,
      "WF13 KWH v2: TX0 %u slots, RX4 %u slots (next %u), PHYACT flags %02x cal %04x, FW log %u",
      WD_NTX0,
      WD_NRX4,
      mRxDIdx[0],
      mPhyFlags,
      mPhyCal,
      mLogTotal
      );
    return;
  }

  Log (C_YELLOW, "WF13 no handoff (flags %02x need 07) - power down as before", mFlags);
#endif
  ChipWr (WD_GLO, ChipRd (WD_GLO) & ~(UINT32)(GLO_TX_EN | GLO_RX_EN));   // 關 DMA 再收電
  gBS->Stall (1000);
  ChipWr (WD_RST_DTX, 0xFFFFFFFF);
  ChipWr (WD_RST_DRX, 0xFFFFFFFF);
  CfgWr (1, 0, 0x04, CfgRd (1, 0, 0x04) & ~(UINT32)0x4);   // EP 關 BME
  gBS->FreePages (Mem, WD_PAGES);
  mDmaBase = NULL;
  if (mEmiMem != 0) {                               // BME 已關，MCU 不能再寫
    gBS->FreePages (mEmiMem, WF_EMI_PAGES);
    mEmiMem = 0;
    mEmi    = NULL;
  }
}

STATIC
VOID
WfChipProbe (
  VOID
  )
{
  UINT32  T0;
  UINT32  T2;
  UINT64  S0;
  UINT64  S2;
  UINT64  B2;
  UINT32  Lp;
  UINT32  Pc1;
  UINT32  t;
  UINT32  Hcr;

  Log (C_WHITE, "WF3 >BAR sizing");
  S0 = BarSize64 (0x10, &T0);
  S2 = BarSize64 (0x18, &T2);
  Log (
    C_WHITE,
    "WF3 BAR0 %u KB type=%x  BAR2 %u KB type=%x",
    (UINT32)RShiftU64 (S0, 10),
    T0,
    (UINT32)RShiftU64 (S2, 10),
    T2
    );
  if ((S0 == 0) || (S0 > SIZE_64MB)) {
    Log (C_RED, "WF3 RESULT BAR0 unusable - stop");
    return;
  }

  B2 = 0;
  if ((S2 != 0) && (S2 <= SIZE_32MB)) {
    B2 = ALIGN_VALUE (PCIE_MEM_BASE + S0, S2);
    if (B2 + S2 > PCIE_MEM_BASE + SIZE_128MB) {
      B2 = 0;
    }
  }

  CfgWr (1, 0, 0x10, (UINT32)PCIE_MEM_BASE);        // BAR0 → 0x50000000
  CfgWr (1, 0, 0x14, 0);
  if (B2 != 0) {
    CfgWr (1, 0, 0x18, (UINT32)B2);
    CfgWr (1, 0, 0x1C, 0);
  }

  CfgWr (0, 0, 0x20, 0x57F05000);                   // RC 非預取視窗 0x50000000～0x57FFFFFF
  CfgWr (0, 0, 0x24, 0x0000FFF0);                   // 預取視窗關（base>limit）
  CfgWr (0, 0, 0x28, 0);
  CfgWr (0, 0, 0x2C, 0);
  CfgWr (0, 0, 0x04, CfgRd (0, 0, 0x04) | 0x6);     // RC MEM＋BME
  CfgWr (1, 0, 0x04, CfgRd (1, 0, 0x04) | 0x2);     // EP MEM
  mBar0     = PCIE_MEM_BASE;
  mBar0Size = S0;
  Log (
    C_WHITE,
    "WF3 BAR0=%08x BAR2=%08x RCwin=%08x cmd RC=%08x EP=%08x",
    CfgRd (1, 0, 0x10),
    CfgRd (1, 0, 0x18),
    CfgRd (0, 0, 0x20),
    CfgRd (0, 0, 0x04),
    CfgRd (1, 0, 0x04)
    );

  Log (C_WHITE, "WF3 >BAR0 read conn_host_csr_top");
  Pc1 = ChipRd (0xE0204);
  gBS->Stall (1000);
  Log (
    C_WHITE,
    "WF3 HOST LPCTL=%08x IRQ=%08x MISC=%08x LP=%08x",
    ChipRd (0xE0010),
    ChipRd (0xE0014),
    ChipRd (0xE00F0),
    ChipRd (0xE0208)
    );
  Log (C_WHITE, "WF3 HOST PC=%08x then %08x", Pc1, ChipRd (0xE0204));

  Log (C_WHITE, "WF3 >driver own (LPCTL<-b1, wait b2=0)");
  ChipWr (0xE0010, BIT1);                           // PCIE_LPCR_HOST_CLR_OWN
  Lp = 0xFFFFFFFF;
  for (t = 0; t < 1000; t++) {
    Lp = ChipRd (0xE0010);
    if ((Lp & BIT2) == 0) {                         // PCIE_LPCR_AP_HOST_OWNER_STATE_SYNC
      break;
    }

    gBS->Stall (1000);
  }

  ChipWr (0xE0014, BIT0);                           // PCIE_LPCR_FW_CLR_OWN
  Log (
    ((Lp & BIT2) == 0) ? C_GREEN : C_RED,
    "WF3 DRVOWN %a LPCTL=%08x after %u ms IRQ=%08x",
    ((Lp & BIT2) == 0) ? "OK" : "TIMEOUT",
    Lp,
    t,
    ChipRd (0xE0014)
    );

  Hcr = ChipRd (0x1C0200);
  Log (
    C_WHITE,
    "WF3 TOP HCR=%08x HVR=%08x 88000000=%08x %08x",
    Hcr,
    ChipRd (0x1C0204),
    ChipRd (0x140000),
    ChipRd (0x140004)
    );
  Log (
    C_WHITE,
    "WF3 WFDMA STA=%08x ENA=%08x GLO=%08x MISC=%08x",
    ChipRd (0xD4200),
    ChipRd (0xD4204),
    ChipRd (0xD4208),
    ChipRd (0xE00F0)
    );
  Log (
    C_WHITE,
    "WF3 EPMAC %08x %08x %08x %08x PC=%08x",
    ChipRd (0x1D0000),
    ChipRd (0x1D0004),
    ChipRd (0x1D0008),
    ChipRd (0x1D000C),
    ChipRd (0xE0204)
    );
  Log (
    ((Lp & BIT2) == 0) && (Hcr != 0) && (Hcr != 0xFFFFFFFF) ? C_GREEN : C_YELLOW,
    "WF3 RESULT drvown=%a HCR=%08x BAR0=%u KB",
    ((Lp & BIT2) == 0) ? "OK" : "FAIL",
    Hcr,
    (UINT32)RShiftU64 (S0, 10)
    );
  WfDmaDump ();
  if (((Lp & BIT2) == 0) && (Hcr == 0x00006653)) {
    WfMcuPing ();
  }
}

// ======================================================================
//  EBS：交給 Windows 前把 Wi-Fi／PCIe 收回交接狀態
// ======================================================================

STATIC
VOID
WfPowerDown (
  VOID
  )
{
  UINTN  i;

  if (!mPowered) {
    return;
  }

  mPowered = FALSE;
  mBar0    = 0;
  MmioOr32 (MAC + MAC_RST_CTRL, BIT0 | BIT1 | BIT2 | BIT3);   // PERST#＋MAC/PHY/BRG 重置
  PinMode (PIN_PERST, 0);
  PinOut (PIN_PERST, 0);
  PinOut (PIN_WF_RST, 0);                           // wf_rst_off
  PinPull (PIN_FAULTB, FALSE);                      // faultb-default
  MicroSecondDelay (20000);
  PinOut (PIN_PMIC_EN, 0);                          // pmic-en-clr（MT6376 斷電）
  MicroSecondDelay (5000);
  for (i = 0; i < ARRAY_SIZE (mPins); i++) {        // 全部回交接：m0、輸入、下拉
    PinMode (mPins[i].Pin, 0);
    PinPull (mPins[i].Pin, FALSE);
    PinInput (mPins[i].Pin);
  }

  MmioWrite32 (PEXT_RST_SET, RST_MAC | RST_PHY);    // MAC/PHY 回重置（交接時 MAC 暫存器讀 0）
  MmioWrite32 (PEXT_REQ_CTRL, mSavReq);
  MmioWrite32 (PEXT_CLOCK_CON, mSavClk);
  MmioWrite32 (RC_M00_CFG (RC_SUB_PCIE), mSavRc7);
}

STATIC
VOID
EFIAPI
WfEbsCb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mCopyTimer != NULL) {
    gBS->SetTimer (mCopyTimer, TimerCancel, 0);
  }

  if (mHandoff) {                                   // 交接：不碰晶片，只把 DMA 區（含 KWH1 與 RX 內容）寫回並清快取
    if (mDmaBase != NULL) {
      WriteBackInvalidateDataCacheRange (mDmaBase, EFI_PAGES_TO_SIZE (WD_PAGES));
    }

    return;
  }

  WfPowerDown ();                                   // 只在還有電時動作（WF_KEEP_ON=1 或探針中途失敗）
}

STATIC
VOID
WfActive (
  IN BOOLEAN  MacOn
  )
{
  UINT32  LinkUs;
  UINT32  Ep;

  if (MacOn && ((MmioRead32 (MAC + MAC_LINK) & BIT8) != 0)) {
    Log (C_YELLOW, "WF2 link already up at handoff - skip power-on");
  } else {
    WfConnv3PowerOn ();
    if (!WfPciePowerUp ()) {
      Log (C_RED, "WF2 RESULT FAIL at B4 (power domain)");
      WfPowerDown ();
      return;
    }

    if (!WfPcieStartup (&LinkUs)) {
      Log (C_WHITE, "WF2 B7 >combo on (m1)");
      PinMode (PIN_COMBO1, 1);
      PinMode (PIN_COMBO2, 1);
      Log (C_RED, "WF2 RESULT link DOWN (see B2/B5)");
      WfPowerDown ();
      Log (C_WHITE, "WF9 powered down (link down path)");
      return;
    }

    Log (C_GREEN, "WF2 B5 LINK UP after %u us ltssm=%08x", LinkUs, MmioRead32 (MAC + MAC_LTSSM));
  }

  WfPcieEnumerate ();
  Log (C_WHITE, "WF2 B7 >combo on (m1)");
  PinMode (PIN_COMBO1, 1);                          // "connsys-combo-gpio-on"（＝connv3_pwr_on_done）
  PinMode (PIN_COMBO2, 1);
  Ep = CfgRd (1, 0, 0x00);
  Log (
    (Ep == 0x665314C3) ? C_GREEN : C_YELLOW,
    "WF2 RESULT link UP, EP %08x %a",
    Ep,
    (Ep == 0x665314C3) ? "= MT6653 OK" : "(unexpected)"
    );
  if (Ep == 0x665314C3) {
    WfChipProbe ();
  }

 #if !WF_KEEP_ON
  if (mHandoff) {
    Log (C_GREEN, "WF9 kept ON for Windows (KlimtWifi.sys); EBS will not power down");
    return;
  }

  WfPowerDown ();
  Log (C_WHITE, "WF9 powered down: MT6653 off, PCIe reset, pins restored");
 #endif
}

#endif // WF_ACTIVE

// ---------------- WF0：USB → ESP 自動搬韌體 ----------------

STATIC
BOOLEAN
WfVolRead (
  IN  EFI_FILE_PROTOCOL  *Root,
  IN  CONST CHAR16       *Name,
  OUT UINT8              **Data,
  OUT UINTN              *Size
  )
{
  EFI_FILE_PROTOCOL  *F;
  CHAR16             Path[96];
  UINT8              InfoBuf[SIZE_OF_EFI_FILE_INFO + 256];
  UINTN              Sz;
  UINTN              Len;
  UINT8              *B;

  *Data = NULL;
  *Size = 0;
  UnicodeSPrint (Path, sizeof (Path), L"\\klimt\\wifi\\%s", Name);
  if (EFI_ERROR (Root->Open (Root, &F, Path, EFI_FILE_MODE_READ, 0))) {
    return FALSE;
  }

  Sz = sizeof (InfoBuf);
  B  = NULL;
  if (!EFI_ERROR (F->GetInfo (F, &gEfiFileInfoGuid, &Sz, InfoBuf))) {
    Len = (UINTN)((EFI_FILE_INFO *)InfoBuf)->FileSize;
    if ((Len != 0) && (Len <= SIZE_8MB)) {
      B = AllocatePool (Len);
      if (B != NULL) {
        Sz = Len;
        if (EFI_ERROR (F->Read (F, &Sz, B)) || (Sz != Len)) {
          FreePool (B);
          B = NULL;
        } else {
          *Size = Len;
        }
      }
    }
  }

  F->Close (F);
  *Data = B;
  return (BOOLEAN)(B != NULL);
}

STATIC
BOOLEAN
WfVolMkdir (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CONST CHAR16       *Path
  )
{
  EFI_FILE_PROTOCOL  *D;

  if (EFI_ERROR (Root->Open (Root, &D, (CHAR16 *)Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, EFI_FILE_DIRECTORY))) {
    return FALSE;
  }

  D->Close (D);
  return TRUE;
}

STATIC
BOOLEAN
WfVolWrite (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CONST CHAR16       *Name,
  IN UINT8              *Data,
  IN UINTN              Size
  )
{
  EFI_FILE_PROTOCOL  *F;
  CHAR16             Path[96];
  UINTN              Sz;
  EFI_STATUS         Status;

  UnicodeSPrint (Path, sizeof (Path), L"\\klimt\\wifi\\%s", Name);
  if (!EFI_ERROR (Root->Open (Root, &F, Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
    F->Delete (F);                                  // 舊檔先刪（Delete 會一併關閉）
  }

  if (EFI_ERROR (Root->Open (Root, &F, Path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0))) {
    return FALSE;
  }

  Sz     = Size;
  Status = F->Write (F, &Sz, Data);
  if (!EFI_ERROR (Status)) {
    Status = F->Flush (F);
  }

  F->Close (F);
  return (BOOLEAN)(!EFI_ERROR (Status) && (Sz == Size));
}

STATIC
BOOLEAN
WfVolHasEfi (
  IN EFI_FILE_PROTOCOL  *Root
  )
{
  EFI_FILE_PROTOCOL  *D;

  if (EFI_ERROR (Root->Open (Root, &D, L"\\EFI", EFI_FILE_MODE_READ, 0))) {
    return FALSE;
  }

  D->Close (D);
  return TRUE;
}

// 回傳 TRUE＝工作結束（找到 USB 來源：已補齊、已相同、或寫入失敗不再重試）
// v0.20：三個檔（PHY、N9、WIFI NVRAM）各自處理——USB 上有、ESP 沒有或內容不同才寫，寫完逐位元組驗證
STATIC
BOOLEAN
WfCopyTry (
  VOID
  )
{
  EFI_HANDLE                       *H;
  UINTN                            N;
  UINTN                            i;
  UINTN                            k;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_BLOCK_IO_PROTOCOL            *Bio;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *Src;
  EFI_FILE_PROTOCOL                *Dst;
  UINTN                            SrcIdx;
  UINTN                            DstIdx;
  UINT8                            *Buf[WF_NFILES];
  UINTN                            Len[WF_NFILES];
  UINT8                            *Chk;
  UINTN                            ChkLen;
  BOOLEAN                          Ok;
  BOOLEAN                          Any;
  BOOLEAN                          Done;
  UINT32                           Copied;
  UINT32                           Same;
  UINT32                           Failed;
  UINT32                           Absent;

  H = NULL;
  N = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H))) {
    return FALSE;
  }

  Src    = NULL;
  Dst    = NULL;
  SrcIdx = 0;
  DstIdx = 0;
  for (k = 0; k < WF_NFILES; k++) {
    Buf[k] = NULL;
    Len[k] = 0;
  }

  Done = FALSE;
  for (i = 0; i < N; i++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) {
      continue;
    }

    Bio = NULL;
    gBS->HandleProtocol (H[i], &gEfiBlockIoProtocolGuid, (VOID **)&Bio);
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      continue;
    }

    if ((Bio != NULL) && Bio->Media->RemovableMedia) {
      if (Src == NULL) {
        Any = FALSE;
        for (k = 0; k < WF_NFILES; k++) {
          if (WfVolRead (Root, mFwNames[k], &Buf[k], &Len[k])) {
            Any = TRUE;
          }
        }

        if (Any) {
          Src    = Root;
          SrcIdx = i;
          continue;
        }
      }
    } else if ((Bio != NULL) && (Dst == NULL) && WfVolHasEfi (Root)) {
      Dst    = Root;
      DstIdx = i;
      continue;
    }

    Root->Close (Root);
  }

  if ((Src != NULL) && (Dst != NULL)) {
    Copied = 0;
    Same   = 0;
    Failed = 0;
    Absent = 0;
    Ok     = WfVolMkdir (Dst, L"\\klimt") && WfVolMkdir (Dst, L"\\klimt\\wifi");
    for (k = 0; k < WF_NFILES; k++) {
      if (Buf[k] == NULL) {
        Absent++;
        Log (C_YELLOW, "WF0 %s not on USB vol%u - skipped", mFwNames[k], (UINT32)SrcIdx);
        continue;
      }

      Chk = NULL;
      if (WfVolRead (Dst, mFwNames[k], &Chk, &ChkLen) && (ChkLen == Len[k]) && (CompareMem (Chk, Buf[k], Len[k]) == 0)) {
        FreePool (Chk);
        Same++;
        Log (C_WHITE, "WF0 %s %u B already on ESP (same)", mFwNames[k], (UINT32)Len[k]);
        continue;
      }

      if (Chk != NULL) {
        FreePool (Chk);
        Chk = NULL;
      }

      Ok = Ok && WfVolWrite (Dst, mFwNames[k], Buf[k], Len[k]);
      if (Ok) {
        Ok = WfVolRead (Dst, mFwNames[k], &Chk, &ChkLen) && (ChkLen == Len[k]) && (CompareMem (Chk, Buf[k], Len[k]) == 0);
        if (Chk != NULL) {
          FreePool (Chk);
        }
      }

      if (Ok) {
        Copied++;
      } else {
        Failed++;
      }

      Log (Ok ? C_GREEN : C_RED, "WF0 copy %s %u B vol%u -> vol%u %a", mFwNames[k], (UINT32)Len[k], (UINT32)SrcIdx, (UINT32)DstIdx, Ok ? "verified" : "FAILED");
    }

    Log (
      (Failed == 0) ? C_GREEN : C_RED,
      "WF0 RESULT copied %u, same %u, failed %u, not on USB %u%a",
      Copied,
      Same,
      Failed,
      Absent,
      ((Failed == 0) && (Copied != 0)) ? " - reboot (flash nothing) to use them" : ""
      );
    Done = TRUE;
  }

  for (k = 0; k < WF_NFILES; k++) {
    if (Buf[k] != NULL) {
      FreePool (Buf[k]);
    }
  }

  if (Src != NULL) {
    Src->Close (Src);
  }

  if (Dst != NULL) {
    Dst->Close (Dst);
  }

  FreePool (H);
  return Done;
}

STATIC
VOID
EFIAPI
WfCopyTick (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (KlimtQuietNow ()) {
    return;
  }

  mCopyTicks++;
  if (WfCopyTry () || (mCopyTicks >= 480)) {        // 240 s
    if (mCopyTicks >= 480) {
      Log (C_YELLOW, "WF0 no USB stick with \\klimt\\wifi\\ within 240 s - auto-copy stopped");
    }

    gBS->SetTimer (Event, TimerCancel, 0);
  }
}

STATIC
VOID
WfRun (
  VOID
  )
{
  BOOLEAN  MacOn;
  BOOLEAN  PhyOn;

  MacOn = FALSE;
  PhyOn = FALSE;
  WfSnapshot (&MacOn, &PhyOn);
 #if WF_ACTIVE
  WfActive (MacOn);
 #else
  Log (C_CYAN, "WF1 done (WF_ACTIVE=0, PHY on=%u)", (UINT32)PhyOn);
 #endif
}

STATIC
VOID
EFIAPI
WfRtbCb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  mRtbEvent = NULL;
  WfRun ();                                         // v0.4：同步跑完（開機 app 在 RTB 之後才被啟動）
  if ((mFwMissing || mNvMissing) &&
      !EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, WfCopyTick, NULL, &mCopyTimer)))
  {
    mCopyTicks = 0;
    gBS->SetTimer (mCopyTimer, TimerPeriodic, 5000000);   // 500 ms
    Log (C_WHITE, "WF0 auto-copy armed: waiting up to 240 s for a USB stick with \\klimt\\wifi\\");
  }
}

EFI_STATUS
EFIAPI
KlimtWifiProbeDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  KlimtQuietInit ();
  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  WfRtbCb,
                  NULL,
                  &gEfiEventReadyToBootGuid,
                  &mRtbEvent
                  );
 #if WF_ACTIVE
  if (!EFI_ERROR (Status)) {
    gBS->CreateEventEx (
           EVT_NOTIFY_SIGNAL,
           TPL_NOTIFY,
           WfEbsCb,
           NULL,
           &gEfiEventExitBootServicesGuid,
           &mEbsEvent
           );
  }
 #endif
  return Status;
}
