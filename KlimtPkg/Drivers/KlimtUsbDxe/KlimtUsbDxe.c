/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtUsbDxe V4.5（2026-11-27）：GOP V9.5 改用 GCE 送幀後 cpu3 不再啟動，V4.4 的 cpu3 重插代理不存在，EBS 時「找不到
  設定表／cpu3 未運作 -> 不切 VBUS」→ Windows 的 KlimtXhci 在隨身碟連著時重置控制器，之後 USB 全部失效（2026-11-27
  回歸）。V4.5：沒有 cpu3 代理時照樣在 EBS 切 OTG_EN（0x108 b0），TCPC 維持 Source 角色；VBUS 由 Windows 的 KlimtUsbC
  在 xHCI 啟動（USBCMD.RS=1 持續 5 s）後偵測到 attach 再開（11-15 實測過的「source、VBUS off → attach → OTG ON」路徑）。
  有 cpu3 代理（GOP V9.4 路徑）時行為與 V4.4 完全相同。

  KlimtUsbDxe V4.4（2026-10-21）：Windows 0x7B 的實際修正。vb2 證實：xHCI 重置時若隨身碟正連著，之後永遠偵測不到
  （連拔插都救不回）；vb3 證實：先切 VBUS（OTG_EN 0x108 b0；GPIO93 切不斷）→ 無裝置下重置 → 再恢復 VBUS，1 s 內列舉。
  V4.4 在 ExitBootServices 呼叫 UsbArmReattach()：經 GOP V9.4 公開的設定表找到 cpu3 送幀頁面，寫入代理參數並上膛，
  再切 OTG_EN；refresh.S v1.2 在 USBCMD.RS 0→1 後 2 s 把 0x108 原值寫回（逾時 120 s 也強制寫回）。
  **必須搭配 GOP V9.4**；找不到設定表或 cpu3 未運作時不切 VBUS（行為同 V4.1）。測試碼保留（KLIMT_USB_VBUS_TEST 0）。

  KlimtUsbDxe V4.1（2026-10-21）：解 Windows 接手後 VBUS 斷電。根因推定＝SC858x 電荷泵的 IBUS UCP（匯流排低電流保護）：
  Windows 的 USBXHCI 一接手就把控制器 halt（或重置），匯流排沒有 SOF、隨身碟數毫秒內進入 USB 暫停，電流掉到幾 mA；
  SC858x 的 UCP falling 觸發、自己關斷 → VBUS=0 V。這同時解釋了「UEFI 階段一直有電（控制器在跑、隨身碟持續耗電）、
  Windows 根集線器看不到裝置、重插也救不回（保護已鎖）」三個現象。

  v4.1 兩項改動：
    (U1) 開 OTG 成功（VBUS 出現）後呼叫 CpUcpDisable()：0x07 b7=1（UCP 停用）＋ 0x0D[6:3]=0（軟啟動逾時歸零，
         避免逾時路徑另外觸發）。OtgSet(FALSE) 時 CpUcpRestore() 寫回原值。sc858x ops_cp_set_ibus_ucp_en(en) 的實作
         就是寫這兩個欄位（en 時 0x07 b7=!en、0x0D[6:3]=en?5:0；逆向自 sc8585_charger.ko）。
    (U2) CpFlagsDecode()：VBUS 掉時讀 0x01/0x03/0x04/0x06/0x07/0x08/0x09/0x0A/0x11/0x13 並把觸發的保護旗標逐條印出
         （旗標表逆向自驅動 .rodata+0x760）。HOLD 期間與 EBS/測試段都可用，直接看出是哪個保護動作。

  可選的三段 VBUS 自我測試（KLIMT_USB_VBUS_TEST 1；正式刷機時設 0）：ReadyToBoot 後照常把 OTG 開起來、確認 VBUS，
  然後不經 Windows 自動跑三段，純 UEFI 即可定案（用沒有 BOOTAA64.EFI 的 log 隨身碟開機，KlimtBootApp 不會插進來）：
    A 段（模擬交接，UCP 保持交接原狀）：halt xHCI、停監看，40 s 內不寫任何電源暫存器（只讀 VBUS／旗標）。
    B 段（A 斷電才跑）：重開 OTG、這次關 UCP（U1），再靜置 40 s。
    C 段（模擬 Windows 接手）：HCRST → PP=1 看是否重新偵測＋VBUS 是否還在 → 再做一次 PP 斷電後上電。
  結論「A 斷電、旗標＝UCP falling、B 撐住」即證實 UCP 假設；此時正式版（KLIMT_USB_VBUS_TEST 0）已含 U1 修正，可直接刷。

  ——以下為 V4.0（2026-10-19）說明——
  ExitBootServices 時只停監看計時器，其餘（OTG／VBUS、TCPC Source 角色、MT6379 BMCIO、
  SC858x ADC、NXP 中繼器模式、GPIO72）全部保留給作業系統（KLIMT_USB_KEEP_AT_EBS 1）。原因：Windows To Go 隨身碟
  在 Windows 接手 USB 時就被斷電 → INACCESSIBLE_BOOT_DEVICE。設 0 可回到 V3.9 的「交還 Android」行為。

  KlimtUsbDxe v3.4（USB2：改用 KlimtXhciDxe v1.3 診斷紀錄器＋xHCI slot 表，不再自己發 Hub 類別請求）

  v3.4 另含第二輪外部審查（另一位 AI 助手，逐條核對屬實）的修正：
    (F1) OtgSet(FALSE)：0x108 寫入結果不再忽略；mUugSet 只在讀回確認 b0 與 UUG_FULLON 都清掉後才清（舊版第一次
         寫失敗就清旗標，重試只清 b0、UUG 殘留卻回成功）；0x114／0x41C 還原失敗保留存值、下次重試。
    (F2) CpRestoreMode／CpRestoreRest 回報成敗，I2C 寫入失敗時保留存值（舊版五筆全失敗仍清旗標、之後不再重試）；
         OTG 已關但還原未完成 → 保持 mOtgOffPending，監看器重試（最多 20 次，之後紅字放棄）。
    (F3) ExitBootServices 事件改在開 VBUS「之前」建立；建不起來就不開 VBUS（保證進作業系統前一定關得掉）；
         監看器事件或計時器失敗改紅字 `USB2 DONE w/o monitor`。
    (F4) 根目錄讀到一半失敗計入 fserr（舊版只印黃字、總結仍可能綠色 fserr=0）；檔名 ≥63 字元不拿去開檔
         （舊版截成 63 字元後開檔），改找下一個一般檔案。
    (F5) S9 layer／xhci 行的去重簽章加入 USBCMD RS/HCRST 與 USBSTS HCH/HSE/EINT/PCD/HCE（舊版只看 RS/HCH，
         HSE、HCE 出現時會被吞掉）。
    (F7) U05：拔除時關不掉 OTG（或還原未完成）就不切 TCPC 角色，交給監看器待重試路徑；ExitBootServices 關 OTG
         最多試 3 次（間隔 10 ms），仍未完成就紅字記錄。
    (F8) U08：ReadFileCrc 回報結果——短讀印 SHORT、讀取錯誤印 err，兩者都計入 fserr；空檔案印「empty (no data path)」，
         不算成功也不算錯（無法證明 bulk 資料路徑）。
    (F6) 讀紀錄器時也檢查 Version；slotinit／disable 的埠號依路由層數更正（Hub 埠本來就 1 起算，紀錄器多加了 1）。

  v3.9（2026-10-08）：CRC 驗證跳過所有以 log.txt 結尾的檔（GOP V9.1 檔名改為 <tag>_log.txt）。
  v3.8（2026-10-07）：讀檔 CRC 驗證跳過 log.txt（GOP V8.9 會持續寫入，避免讀到變動中的檔案）。
  v3.7（2026-10-06 第二輪審查）：B8 開 OTG 時 0x108 寫入失敗即完整收掉；B11 0x135 bit5 還原失敗改為待重試（以前會被
  無條件清旗標而永不重試）；B16 放棄重試與新一輪 OTG 時把重試次數歸零；B17 延後重試成功後補做「切回 DRP＋
  look4connection」（以前會停在固定 Rp，之後插充電器不會連線）；B18 EBS 寫回 SINK 讀回確認並重試一次；B27 EBS 事件
  改在 HostBringup 之前註冊（以前 HostBringup 中途失敗時 NXP EN 腳／NXP 模式沒人還原）。
  v3.6（2026-10-04 全模組審查）：陣列讀取一律先比邊界再讀內容（`(i < N) && (A[i] != 0)`；舊寫法在字串剛好填滿時多讀一格）；行為不變。

  v3.5（2026-10-04 usb3f 實機：紀錄器顯示 FE1.1s Hub 從頭到尾只回報第 2 埠（Billboard，FS 經 TT），第 1／3／4 埠
        沒有任何變化，UsbBus 也從沒讀過——Hub 根本沒看到隨身碟；BS-OH110 規格為 4×USB-A「USB 3.0」＋HDMI，USB-A 很可能
        掛在另一顆 USB 3.0 Hub 晶片上，而它的 USB 2.0 端沒有接上）：
    (1) 熱插拔觀察期：第 1～8 輪照舊（每 4 s），之後再 30 輪（約 2 分鐘）安靜監看——只在紀錄器有新事件、或 UsbIo 數
        改變時才印（數量改變時印完整的 dev／Hub 快照／slot 表／儲存檢查），結束印 `USB2 S9 watch end`。
        用途：開機後逐一把鍵盤／滑鼠／隨身碟插進每個 USB-A 孔，看 FE1.1s 是否回報（`X hub s1 p#`）。

  v3.4（2026-10-01 usb3e 實機：Hub @1、Billboard @1.1（Hub 第 2 埠）；`S9 hub@1 desc Device Error ust=0`——
        核對 XhciDxe 原始碼：Hub 描述元請求（0xA0）被 XhcControlTransfer 掛鉤，傳輸成功後會呼叫 XhcConfigHubContext，
        對運作中的 Hub slot 再發 Configure Endpoint 命令（失敗→Device Error、傳輸狀態 0）；Hub 埠 GET_STATUS（0xA3）
        同樣被掛鉤，XhcPollPortStatusChange 看到 change 位且該埠已有 slot 時會直接 Disable Slot。
        → 經由 UsbIo 發 Hub 類別請求在 EDK2 xHCI 下不可能唯讀，v3.3 的 HubPortDump 移除）：
    (1) 讀 KlimtXhciDxe v1.3 的診斷紀錄器（protocol）：每輪印新事件（命令與完成碼、傳輸異常完成碼、逾時、
        UsbBus 自己讀到的 Hub 埠狀態、建／停 slot），第 1、8 輪印每個 Hub 埠最新快照。
    (2) 第 1、8 輪（或 UsbIo 數改變時）直接讀 DCBAA 與 device context：每個 slot 的狀態、位址、速度、根埠、
        路由、TT，以及各端點狀態／類型／MaxPacket。純記憶體讀取，沒有副作用。
    (3) dev 行只在第 1、8 輪或 UsbIo 數改變時印（每輪重複的行太佔螢幕）。


  v3.3（2026-10-01 usb3d 實機：**列舉成功**——S9 UsbIo n=2：1A40:0101 cls 09（Terminus FE1.1s USB2 Hub）與
        25A4:9311 cls 11（Billboard，接在 Hub 下游埠），U2=00000E03（HS、U0）；但隨身碟沒出現（blk=0 fs=0），
        UsbIo 只有 2 個 → 隨身碟在 USB 層就沒列舉成功）：
    (1) 每個 dev 行附上裝置路徑的埠號序列（@根埠.Hub 埠…，ParentPortNumber 為 0 起算）。
    (2) 每個 Hub（介面類別 09）在第 1、3、8 輪讀 Hub 描述元（埠數、特性、PwrOn2PwrGood）並對每個下游埠
        發 GET_STATUS（唯讀，不清 change 位），印 wPortStatus/wPortChange：b0 連線、b1 啟用、b2 暫停、
        b3 過流、b4 重置中、b8 電源、b9 LS、b10 HS。用來分辨「Hub 沒看到隨身碟」或「看到了但列舉失敗」。


  v3.2（2026-09-30 usb3c 實機：KlimtXhciDxe v1.1 根埠上電有效——U2 由 000001C0 變 000002A0（PP=1、RxDetect），
        但 CCS 一直是 0。v3.1 的順序是「VBUS 開 → Hub 接上 → S8 port reset → 交給 XhciDxe → XhciDxe 做 HCRST（埠斷電）
        → 再上電」，裝置在控制器重置、斷電期間一直掛著，重新上電後 eUSB2 路徑沒有再回報連線；我們自己的流程
        （控制器先起來、之後才開 VBUS）則每次都看得到 CCS）：
    (1) OnTimer 改成先 XhciHandover（XhciDxe 的 HCRST 在 Hub 上電前完成），再 TypeCStart 開 VBUS——與 Linux 一致
        （xhci 先 probe，Type-C 角色確定後才開 VBUS）。
    (2) 已交給 XhciDxe 時不做 S8（port reset 由 XhciDxe/UsbBus 負責）。
    (3) S9 回報延長為 8 輪（每 4 s）；layer／xhci 兩行只在第一輪或狀態改變時印。
    (4) 後備（KLIMT_USB_VBUS_CYCLE=1）：第 2 輪仍 UsbIo n=0、USB2 埠 CCS=0、OTG 開著 → 做一次 VBUS 斷電 500 ms 再開，
        讓 Hub 在控制器運作中重新接上（只做一次）。


  v3.1（2026-09-29 另一位 AI 助手以抽出函式重現 4 個錯誤，核對原始碼全部屬實）：
    (1) OnMonitor 的 HOLD 分支仍讀 PORTSC1（USB3 埠）判斷 CCS——v2.4 只改了 OtgWatch → 改讀 USB2 埠（mU2Port）。
        實機 USB2 在埠 2：TCPC 看不到 VBUS 時，舊碼會在保持期到期後誤把正在供電的 OTG 關掉。
    (2) OtgSet(FALSE) 不論 0x108 是否真的關掉都清 mOtgOn → 只有讀回 b0=0 才清；否則保持 mOtgOn=TRUE、
        標記 mOtgOffPending，監看器每拍重試，確認後印 `OTG off confirmed on retry`。
    (3) TryFixedRp 與監看器 DRP 分支寫 ROLE 後不檢查就設 mSource → 寫入失敗或讀回不符即停止（維持 sink）；
        OtgSet(TRUE) 另外先確認 TCPC 真的是 source（固定角色：CC1 或 CC2＝Rp；DRP：已解析且 ConnectResult＝Rp）。
    (4) S9 根目錄讀取失敗仍印綠色 `FS1:`、計入 fs → 讀失敗改紅字 `FSn root read <錯誤>`、計入 fserr；
        空目錄印 `(empty)`；另讀第一個一般檔案前 256 KB 算 CRC32（`S9 file 名 sz= rd= crc=`），可在電腦上比對。
    (5) S9 判準：ConnectController 成功只代表有驅動接上，不代表 xHCI 起來 → 另查控制器 handle 上的 PciIo 與
        EFI_USB2_HC_PROTOCOL、GetState 是否 Operational，並印 xHCI USBCMD／USBSTS（RS=1、HCH=0 才是真的在跑）。
        mHandedOver 只在 Usb2Hc 出現時才設（之前連接前就設、失敗也不清）；註冊防重入改用 mXhciRegistered。


  v3.0（2026-09-29 usb2n 實機：S8 PR port2 00220E03 PED=1 Spd=3 PLS=0 → HS 鏈路建立；逐欄確認非誤報）：
    S9：主機就緒後（不論 S8 結果，之後插拔由 EDK2 自己輪詢）以 NonDiscoverableDeviceRegistrationLib 把 xHCI
        （0x16700000，大小由 DBOFF／RTSOFF／MaxSlots／MaxIntrs 計算、至少 0x1000）註冊成非一致性 DMA 的 XHCI 裝置，
        再 ConnectController(遞迴) → NonDiscoverablePciDeviceDxe → KlimtXhciDxe（XhciDxe fork＋MTK 週期端點頻寬）
        → UsbBusDxe → Hub／UsbMassStorageDxe／UsbKbDxe → Partition → Fat。
        之後每 4 s 回報一次（共 4 次）：UsbIo 裝置（VID:PID、介面類別）、USB 上的 BlockIo 容量、USB 檔案系統根目錄前幾筆。
        交接後不再逐筆印 PORTSC 變化（XhciDxe 會 reset 埠）；VBUS／Type-C 監看照舊。KLIMT_USB_XHCI_ENUM=0 可關。


  v2.4（2026-09-28 usb2m 實機：USB2 埠＝xHCI 埠 2，供電後 PORTSC2=000202E1 CCS=1；全面稽核見 稽核報告_v2_3.md）：
    (1) IPPC SYS_CK_CTRL（0x16703E9C）：mtu3.ko ssusb_host_enable 在 DT utmi-width＝16 時 |=0x8，U2 埠數＝2 時再 |=0x10。
        eUSB2 PHY 走 16-bit UTMI，v2.3 以前 MAC 端從沒設。U2 埠數取自 IPPC+0x24 [15:8]。
    (2) xsphy 依 klimt DT 應做的選配段（DT 旗標→結構已對 probe 反組譯；xsphy->sw_ver＝atag,chipid＝1）：
        props_set fs-cr=7 → 0x310[10:8]；power_on refclk-sel → 0x344|=0x20＋250 µs；
        LPM PLL（lpm-parameter 0x19/0x1E/0x1E、無 hwpll-mode）→ 0x364=(v&~0xC0000)|0x40000、+0x4|=0x10000、
        +0x0 [15:8]=0x19 [23:16]=0x1E [31:24]=0x1E。hsrx-vref-sel 與 chp-en-disable 只在 sw_ver==0 才做 → 不做。
        efuse 校正已由 LK 做（保留交接值）；HS slew 校正暫不做。
    (3) USB2 埠號改由 xECP（Supported Protocol 2.x）取得；OtgWatch 與 OTG 行改讀 USB2 埠（v2.3 以前讀 PORTSC1＝USB3 埠）。
    (4) OTG 限流：extcon DT vbus-current＝1.4 A → mt6379 csel 0x11E[2:0]=3（交接值恰為 3，補上防呆）。
    (5) 時脈前置檢查另讀 FENC（VLP 0x3A0 b30/b29、cksys 0x274 b20），只警告不阻擋。
    (6) S8：USB2 埠 CCS=1 時做一次 port reset（PR），印 PED／速度（3＝HS）／PLS，再清 CSC/PEC/PRC（RW1C）。
        KLIMT_USB_PORT_RESET=0 可關。


  v2.3（2026-09-28 usb2l 實機：cksys west ON、GPIO72 交接即輸出高、i2c6 腳已是 SCL6/SDA6，但 CCS 仍 0）：
    (1) 【主要缺漏】mtu3.ko ssusb_mode_sw_work_v2 的主機分支順序是 ssusb_phy_power_on → ssusb_phy_set_mode(HOST)
        → ssusb_ip_sw_reset → ssusb_host_enable；v2.2 以前只做了 set_mode（DTM1 主機），從沒做 xsphy 的
        phy_init／phy_power_on：DTM0 的強制位（SUSPENDM/TERMSEL/XCVRSEL/上下拉/DATAIN）沒放掉、DTM1 的
        RG_VBUSVALID/RG_AVALID 沒設、ACR6 的 OTG_VBUSCMP_EN 沒開。→ 新增 S0：照 phy-mtk-xsphy.ko mtk_phy_init
        （ACR6 &=~b23、ACR0 |=b5）與 mtk_phy_power_on 的 u2 分支（@0x4470～0x4604）逐指令重做核心序列，再
        set_mode(HOST)。由 DT 旗標決定的選配段（LPM PLL、efuse、chirpK、0x344/0x364）不做，但先印交接值。
    (2) NXP 中繼器：usb2l 已證實 west 上游開著 → 照廠商：經 i2c6 讀 CID（0x15/0x14 須＝0x3222），通過才把
        0x02[5:4] 設成 01（xsphy set_mode 反組譯：mode 6 → DTM1|=0x202＝裝置，故 1＝HOST、6＝DEVICE）。
        第一次碰的位址前都先印 breadcrumb（wrap_w STA → prepare → CID）。EBS 還原 0x02。NxpEnable 與 NXP 設定
        移到 S0 之前（Linux：repeater init 早於 phy_power_on／set_mode），但仍在電源／時脈前置檢查之後。
    (3) MT6379 中繼器：印 chip_rev（MT6379 reg 0x000 低 4 位，其 power_on 依此分 A/B 兩路）與 0xD20～0xD3F、
        0xD88～0xD97、0xDA0～0xDAF（只讀），供下一版做它的 power_on。
    (4) xHCI：印 Supported Protocol 擴充能力（哪個埠是 USB2）；監看器在任何 PORTSC 變化時印出（最多 40 行）。
    (5) GOP 只有 53 行環形，usb2l 的前段輸出被 TP2 後續行蓋掉 → 細節行改 LogV（KLIMT_USB_VERBOSE=0 時只走序列埠）；
        PORT 的 chg 行只在有變化位時才印。


  v2.2（2026-09-28 另一位 AI 助手審查，以原廠 .ko 逐指令核實後修正）：
    (1) SPMI 讀取逾時時 SpmiRead 回 0xEE，v2.1 卻當有效值用：0xEE b2＝VBUS_PRESENT、(0xEE&3)==2＝SRC.Rd、
        VbusMv＝0x2EE×25＝18750 mV → 供電／插入都會被誤判；讀改寫還會把 0xEE 衍生值寫進 PMIC（0x108←EF 連
        UUG_FULLON、0x114←AE、0x135←CE、0x41C←AE、0x491←EC…），TcpcNormalMode 把 0xEE 存成 0x490 原值、EBS 寫回；
        關 OTG 後以讀值確認，讀失敗也回報「已關」。→ Spmi8 只供顯示；判斷與讀改寫一律用 SpmiRd（失敗回 FALSE）：
        讀不到就不判斷、不寫、不存原值；OTG 開啟途中讀不到就中止並還原；關 OTG 時 0x108 讀不到改寫回開啟前保存的原值；
        監看器讀不到就跳過該拍（HOLD 照樣倒數到期關閉；OTG 開著連續 6 拍＝3 s 讀不到就關 OTG）。
    (2) xHCI 停不下來（R/S=0 後 20 ms 內 HCH 未置位）v2.1 仍下 HCRST（違反 xHCI 規範）→ 改為停止並回報。
    (3) cksys I2C 時脈解碼更正（clk-mt6991.ko ck_muxes＋clk-common.ko fenc_enable_setclr／set_parent 逐指令）：
        gate（關閉請求，1＝關）在 CLK_CFG 0xC0 的 b7/b15/b23；0x1CC＝CKSTA 切換忙碌 b18/b17/b16；
        0x274＝FENC 輸出完成 b19/b18/b17；UPD 在 0x08 b13/b14/b15（本版不碰）。v2.1 的「gate P/E/W」讀 0x1CC 是錯的。
    (4) NXP eUSB2 中繼器（phy-mtk-nxp-eusb2-repeater.ko）：probe／init＝pinctrl "disable"（DT pinmux <0x4800>＝
        GPIO72 func0 輸出低）→ udelay 10 → "enable"（輸出高）→ udelay 4000 → 讀 0x15/0x14 組 CID 須＝0x3222；
        power_on 只在 DT 有調校值才寫（klimt 沒有）；set_mode 寫 0x02[5:4]（PHY_MODE_USB_HOST＝01、DEVICE＝10）。
        本版：印 GPIO72 交接狀態，並照廠商序列拉 enable（純 GPIO，不需 I2C）；EBS 還原交接狀態。KLIMT_NXP_EN=0 可關。
        CID 與 set_mode 需要 i2c6 → 等 west 上游時脈確認後的下一版。
    (5) 供電成功後再印一次 PORT 逐欄位；I2C5 診斷多印 east 上游（實機驗證 cksys 解碼：預期 off=0 fenc=1）。

  v2.1（2026-09-28 v2.0 碰 NXP I2C(0x13170000)整機死當，根因＝該匯流排 west 群上游時脈在 UEFI 下未開，
    一讀控制器就匯流排卡死）：**移除所有 NXP I2C 存取**，改安全讀 cksys 時脈暫存器判定 west gate 狀態。
    逆向 clk-mt6991.ko I2C mux 結構（.rodata mtk_mux）：三個 I2C mux 共用 cksys(0x10000000) CLK_CFG @0xC0，
    p/east/west 各佔 8 bit（shift 0/8/16）；CG(gate) @0x1CC，gate bit p/east/west=7/15/23；UPD @0x274。
    I2C5(east)能通＝其 gate/mux 開機已開；i2c6(west)未開。本版只讀 cksys 0xC0/0x1CC/0x274（開機必有電、
    讀取安全），對照 east(bit15) vs west(bit23) 的實際極性，據此下一版才安全開 west gate。
    另保留 MT6379 中繼器 SPMI 唯讀（安全）＋xHCI 埠逐欄位。OTG／供電維持 v1.9。

  v2.0（2026-09-28 供電成功後 CCS 仍 0：先探明訊號鏈為何未建立，再決定是否初始化中繼器）：
    DT 確認 Type-C USB2 訊號串接兩級 eUSB2 中繼器——U2 PHY(xsphy 0x16730000) → NXP(soc/i2c@13170000
    位址 0x4F) → MT6379(SPMI SID 0xE @0xD00) → D+/D−。本版純唯讀探針，不改任何硬體狀態：
    (A) i2c6 時脈閘 wrap_w(0x131B0000) STA 完整 32 bit（判斷交接是否已開）＋讀 NXP @0x4F 前 16 暫存器；
    (B) MT6379 中繼器 SPMI 0xD00～0xD3F（含 chip_rev，判斷交接是否已初始化）；
    (C) xHCI 埠 PORTSC 逐欄位拆解（CCS/PED/OCA/PR/PLS/PP/速度/連結狀態），看埠卡在哪個子狀態。
    據此判定 CCS=0 是「中繼器未初始化」還是「xHCI 埠狀態機另有卡點」，下一版才寫初始化。
    OTG／供電維持 v1.9（E0 Android 序列 SC858x 模式 6）不變。

  v1.9（2026-09-27 逆向 extcon-mtk-usb.ko mtk_usb_extcon_set_vbus＝Android 在 klimt 的真實 OTG 序列；klimt 的 extcon
    節點無 vdd_boost_5v_en_a/_b → 走穩壓器分支 @0xF54）：開＝charger_dev_cp_set_mode(cp_master,6)［SC858x 欄位 43
    ＝0x0E[2:0]］→ enable_acdrv_manual(1)［0x0B b5］→ regulator_set_voltage/current/enable（MT6379 otg-vbus，phandle
    0x57）；關＝cp_set_mode(0) → regulator_disable → acdrv_manual(0)。此分支不碰 usb_gate（0x0B b3＝OVPGATE），但
    sc858x_init_device 開機無條件設：欄位 42（0x0E b3，推定 REG_RST）=1、39/40（0x0E b7/b6）=0、ADC_EN=0、欄位 52
    （0x40 b7）=1、欄位 56（0x42 b1）=1、regmap_write(0x7C,1)、ACDRV 手動=0、OVPGATE=1 → Android OTG 當下 0x0B=0x28、
    0x0E 模式=6。LK 交接 0x0B=00、0x0E=00（SC858x 未初始化）。
    OTG 梯次改為：E0＝Android 序列（0x0B|=0x28、0x0E=(orig&0xF0)|6，絕不寫 b3）後才開 MT6379 OTG → E1 → E2 → E3＝補
    開機設定（0x40 b7、0x42 b1、0x7C=1）→ 保持。關閉照 Android 順序：先還原 0x0E → 關 MT6379 → 還原其餘。
    傾印 0x00～0x4F＋0x7C。

  v1.8（2026-09-27 實機 v1.7：**I2C 打通**，SC858x id=85；CP 08:63 01 A0 00 48 28 00 00；E3 0x0B 00→28 讀回 28，
    但 VBUS 仍無、Hub 0 V → ACDRV 手動＋USB gate 非唯一卡點）：以 SC858x ADC 量 FET 兩側。sc8585_charger.ko：
    ops_cp_enable_adc＝欄位 50（0x15 b7）；ops_cp_get_vbus＝bulk_read(0x19,2) 大端序 ×625/100 mV；VUSB 推定 0x1B；
    sc858x_irq_handler 讀 0x11／0x13（vusb insert b0、vwpc insert b1、vbus present b2…）；dump_register 0x00～0x3D。
    開機 ADC 開啟＋傾印 0x00～0x3F；E3 後再傾印；保持期間印 CP 的 VBUS／VUSB；EBS 還原 0x15。

  v1.7（2026-09-27 實機 v1.6：I2C5 前置全正常但 SC858x 讀 ID 逾時；LK 殘留 CONTROL=0x38 → KlimtI2cLib v1.1 改
    WRRD CONTROL 0x38）：讀 ID 失敗時印 KlimtI2cGetLastError（intr/fifo/dbg/ctl/start/len/polls），並在
    SOFTRESET 後重試一次。

  v1.6（2026-09-27 實機 v1.5：保持 60 s 期間 Hub USB-A 電錶實測 0 V；接電腦開機 TCPC pwr=0C 但 0x470 讀 0 mV
    → 電進得來出不去（單向），TCPC 電壓監測不可信；devcap1=1ED8（SourceVBUS=0、SourceVCONN=1））：
    判定為接頭端 OVP MOSFET（SC858x ACDRV 驅動，自動模式僅接頭側有電時導通）。Linux sc858x_init_device 會寫
    ACDRV_MANUAL（0x0B b5）與 USB_GATE（0x0B b3）；UEFI 無人初始化。新增 KlimtI2cLib（逆向自 LK FIFO 輪詢）：
    開機只讀診斷 I2C5／SC858x（晶片 ID 0x6E 須為 0x85 才允許寫入）；OTG 新增 E3：0x0B |= 0x28，關閉時還原。

  v1.5（2026-09-27 實機 v1.4：E0～E3 全程 vbus=0mV、IC_STAT 0→F、PORTSC 3C0，ST70 全 0，IND 6a=01）：
    逆向已到底（tcpc_class tcpci_source_vbus 只排工作通知；rt_pd_manager 經 MCA usb_set_property；
    extcon 走 set_voltage→set_current→regulator_enable，皆已實作）。TCPC 電壓監測從未以已知 5V 校正，
    PORTSC 亦非純 VBUS 指標 → 改為量測：E0～E2 後進入 60 s 保持（非阻塞，每 10 s 印取樣），
    供使用者以電錶量 Hub USB-A pin1/pin4；外部 VBUS 開機時用同法讀電壓校正監測；印 TCPC DEVICE_CAPABILITIES。

  v1.4（2026-09-27 實機 v1.3：GPIO93 交接時已是輸出低（mode=0 dir=1 do=0）→ OVP 開關本來就導通，非原因；
    其餘同 v1.2：121=0F 升壓運作中、TCPC 無 VBUS、Hub LED 不亮）：
    再逆向：mt6379_otg_regulator_enable 前段是 USB Killer 偵測（.rodata+0x1490 表 8 組欄位測試後還原），
    真正必要步驟＝解鎖/0x135/上鎖/0x108 b0（已做）。extcon-mtk-usb 一般 OTG＝set_voltage→set_current→
    regulator_enable；xm_enable_18w_reverse_chg（反向快充）才動 SC858x ACDRV/USB gate 並 charger_dev_enable(0)。
    → 證據不足以斷定卡點，改為量測式：OTG 期間開 TCPC VBUS 電壓監測（0x41C b6=0，0x470 ×25 mV），
    E0 廠商路徑 → E1 CHG_EN=0 → E2 UUG_FULLON=1 → E3 再觀察 1.5 s；成功＝VBUS_PRESENT 或 ≥4.4 V 或 PORTSC CCS。
    失敗則完整還原並印 MT6379 狀態 0x70～0x7F、中斷指示 0x68～0x6C/0x78/0x7F。

  v1.3（2026-09-27 實機 v1.2：OTG pre 114=31（HZ=0、BUCK_EN=1）108=60 11b=16 11c=00 11e=33 121=00；開 OTG 後
    108=61 11c=1A **121=0F（IC_STAT=OTG，升壓已在運作）** 但 TCPC 無 VBUS、Hub LED 不亮）：
    根因：接頭與 MT6379 之間有外部 OVP 開關。DT soc/i2c@120a0000/sc858x-charger@6E（sc,sc858x-standalone，
    電荷泵）有 mt6375_ovp_en_gpio = <&pio 93 0>；sc8585_charger.ko ops_cp_set_pmic_ovp_en(en)：
    gpio_request(93) → gpiod_direction_output_raw(93, !en) → GPIO93 低＝開關導通（低電位致能）。
    OTG 前把 GPIO93 設 GPIO 模式、輸出低；OTG 關／失敗／EBS 還原原狀態（mode/dir/dout）。

  v1.2（2026-09-27 實機 v1.1：S5 pre 490=03（交接即正常模式，LPM 非原因）；嘗試 B（廠商初始化）後 cc=09
    （CC1=Ra、CC2=Rd → 看到 Hub）；S6 OTG 108=61 135=D7 但 pwr=08 VBUS=NO，Hub LED 不亮；熱插拔偵測正常）：
    mt6379s.ko regmap_config reg_bits=16 val_bits=8（一址一 byte；v1.1 的「大端序 5.05 V」判讀錯誤）→ 0x11C=00
    即 VOTG 選擇值 0（硬體 4.35 V＋25 mV×sel，驅動只允許 sel≥20）。mt6379-chg.ko reg_field 表（40 B/筆，.rodata+0x150）：
    0x114 HZ[6]/BUCK_EN[5]/CHG_EN[4]/WDT_EN[3]/WDT_RST[2]；0x11B OTG_LBP[2:0]；0x11E SEAMLESS_OTG[7]/OTG_THERMAL_EN[6]/
    OTG_OCP[5:4]/OTG_WLS[3]/OTG_CC[2:0]；0x121 IC_STAT[3:0]；0x129 FORCE_VBUS_SINK[5]。extcon-usb：vbus-voltage 5 V、
    vbus-current 1.4 A（開 OTG 前先設）。OTG 改為：印充電器狀態 → VOTG=0x1A（5.0 V）→ 解鎖/0x135/上鎖/0x108 b0 →
    輪詢 150 ms 確認 VBUS → 無則清 HZ／開 BUCK_EN 再確認 → 仍無則關 OTG。S5 直接從嘗試 B 開始（A 無效）。

  v1.1（2026-09-26 實機 v1.0：IPPC／xHCI／PHY 全過，但 ROLE=0x05 後 CC_STATUS=00，看不到 Hub 的 Rd，LED 不亮）：
    根因推定：TCPC 從未被初始化（FAULT_STATUS=0x80 上電預設），且在低功耗模式——當 sink 時被動 Rd 可偵測，
    當 source 需 TCPC 內部 BG/OSC 推 Rp。tcpc_mt6379.ko：mt6379_set_low_power_mode 寫 0x490＝0x0A（LPM）／0x03（正常）；
    mt6379_tcpc_init 一串固定設定；mt6379_set_cc：Rp＝0x05|rp<<4，DRP＝0x4A|rp<<4 → 0x491&=~2 → udelay → 0x423=0x99。
    S5 改三段嘗試：A 只離開 LPM；B 加廠商無條件初始化寫入；C DRP＋LOOK4CONNECTION（解析為我方 source 才用）。
    EBS 另還原 0x490。監看器 PORTSC 基準值改在 S2 後設定。——小米 15T Pro（klimt／MT6991）Type-C 口 USB 2.0 主機實體鏈路。

  依據 USB1 v1.0／v1.1 實機（2026-09-26）：usb0 兩個電源域與三個時脈（vlp_usb_sel、vlp_usb_xhci_sel、
  ck_usb_fmcnt_p1_sel）交接時都已開；IPPC 被 LK 關在 IP_SW_RST＋HOST/DEV_PDN（STS1=0）；
  TCPC（MT6379，TCPCI @0x400）ROLE=0x0A（兩腳 Rd，純 sink）；OTG 0x108 b0=0，vsel 5.05 V、csel 3 已由 LK 設好。

  本階段做（每步都驗證、失敗即停）：
    S1 IPPC（mtu3.ko ssusb_ip_sw_reset／ssusb_host_enable／ssusb_set_force_mode／ssusb_check_clocks）：
       CTRL0 b0 脈衝 → CTRL2 |= DEV_PDN → CTRL1 &= ~HOST_PDN → U2_CTRL(0) = (v&~7)|0x204 →
       強制 IDDIG 主機 (v&~0x1800)|0x800 → 等 STS1&0xD01==0xD01 且 STS2 b0。U3 連接埠刻意保持停用（USB 2.0 口）。
    S2 xHCI：讀能力暫存器 → 停止＋HCRST → 連接埠供電（PPC 時）→ 讀 PORTSC。
    S3 xsphy U2 主機（phy-mtk-xsphy.ko mtk_phy_set_mode 主機分支）：DTM1 @0x1673036C = (v&~0x2)|0x200。
    S4 中繼器：DT 主機值＝裝置值 → 不寫，只印 0xD10/0xD18/0xD1B/0xD88。
    S5 TCPC：外部 VBUS 不在時 ROLE_CONTROL=0x05（兩腳 Rp），等對方 Rd（最多 1.5 s）。
    S6 OTG（mt6379-chg.ko mt6379_otg_regulator_enable）：解鎖 0x07..0x0A=69 96 63 79 → 0x135 &= ~0x20 →
       0x07=0 → 0x108 |= 1；只在「看到 Rd 且無外部 VBUS」時開。
    S7 供電後讀 PORTSC，看 USB2 連接埠 CCS。
  之後每 500 ms 監看：對方拔除 → 關 OTG；外部 VBUS 消失 → 轉 Rp。ExitBootServices：關 OTG、ROLE 還原 0x0A。
  第二階段（下一版）才把 xHCI 交給 EDK2 XhciDxe。
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>
#include <Library/KlimtI2cLib.h>
#include "../KlimtXhciDxe/KlimtXhciDiag.h"          // v3.4：KlimtXhciDxe v1.3 診斷紀錄器（只讀）
#include <Library/NonDiscoverableDeviceRegistrationLib.h>   // v3.0
#include <Protocol/UsbIo.h>
#include <Protocol/BlockIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/DevicePath.h>
#include <Guid/FileInfo.h>
#include <Protocol/Usb2HostController.h>   // v3.1
#include <Protocol/PciIo.h>
#include <KlimtQuiet.h>

#define USB_DELAY_100NS    (7ULL * 10 * 1000 * 1000)   // RTB 後 7 秒
#define MON_PERIOD_100NS   (500ULL * 10 * 1000)        // 500 ms
#define LOG_MAX            77

#define SPM_BASE           0x1C004000UL
#define SPM_SSUSB_DPPHY_P0 0xE18
#define SPM_SSUSB_P0       0xE1C
#define PWR_ON(v)          (((v) >> 30) == 3)

#define VLP_CKSYS          0x1C016000UL             // 0x90：sys_ck gate b15、host_ck gate b23
#define CKSYS              0x10000000UL             // 0xB0：frmcnt_ck gate b31

#define PMIF_BASE          0x1C01A000UL
#define SWINF2_ACC         0x880
#define SWINF2_WDATA       0x884
#define SWINF2_RDATA       0x894
#define SWINF2_VLD_CLR     0x8A4
#define SWINF2_STA         0x8A8
#define MT6379_SID         0xE

#define TCPC_ROLE          0x41A
#define TCPC_CC_STATUS     0x41D
#define TCPC_PWR_STATUS    0x41E
#define ROLE_SINK          0x0A                     // 交接值：兩腳 Rd
#define ROLE_SOURCE        0x05                     // 兩腳 Rp（預設電流）
#define PWR_VBUS_PRESENT   BIT2
#define TCPC_CONTROL       0x419
#define TCPC_PWR_CTRL      0x41C
#define TCPC_COMMAND       0x423
#define TCPC_BASE_VOLT     0x470                    // VBUS_VOLTAGE（b9:0 ×25 mV），需 POWER_CONTROL b6=0
#define ROLE_DRP           0x4A                     // DRP、Rp 預設電流、兩腳 Rd 起始（mt6379_set_cc pull=4）
#define CMD_LOOK4CONN      0x99
#define CC_L4C             BIT5
#define CC_RESULT_RD       BIT4                     // 1 = 我方呈現 Rd（sink）
#define MT6379_BMCIO       0x490                    // 0x0A 低功耗／0x03 正常（mt6379_set_low_power_mode）
#define MT6379_491         0x491
#define RPTR_MT6379_BASE   0xD00                    // MT6379 內 eUSB2 中繼器暫存器區塊（SPMI SID 0xE）
#define CKSYS_BASE         0x10000000                 // cksys（mediatek,mt6991-cksys）
#define CKSYS_I2C_CFG      0xC0                       // CLK_CFG：sel [2:0]/[10:8]/[18:16]、gate(1=關) b7/b15/b23（p/east/west）
#define CKSYS_CKSTA        0x1CC                      // v2.2 更正：CKSTA 切換忙碌 b18/b17/b16（p/east/west）
#define CKSYS_FENC_STA     0x274                      // v2.2 更正：FENC 輸出完成 b19/b18/b17（1=輸出中）

#define OTG_KEY            0x07                     // 0x07..0x0A 解鎖碼 69 96 63 79（0x79639669 LE）
#define OTG_135            0x135
#define OTG_EN             0x108
#define CHG_CTRL_114       0x114                    // HZ b6、BUCK_EN b5、CHG_EN b4、WDT_EN b3
#define CHG_HZ             BIT6
#define CHG_BUCK_EN        BIT5
#define OTG_VSEL           0x11C                    // VOTG = 4.35 V + 25 mV × sel（驅動只允許 sel ≥ 20）
#define OTG_VSEL_5V0       0x1A                     // 26 → 5.00 V（extcon vbus-voltage）
#define CHG_EN_BIT         BIT4                     // 0x114 F_CHG_EN
#define UUG_FULLON         BIT3                     // 0x108 F_UUG_FULLON
#define PCTL_VMON_DIS      BIT6                     // 0x41C POWER_CONTROL：1 = 關閉 VBUS 電壓監測

//
// v1.6：SC858x 電荷泵（i2c@120a0000 @0x6E；sc8585_charger.ko 欄位表 .rodata+0x238、結構 +0x18 起）
//
#define CP_ADDR            0x6E
#define CP_REG_ID          0x6E                     // 欄位 57，探測比對 0x85
#define CP_ID              0x85
#define CP_REG_CTRL        0x0B                     // b5 ACDRV_MANUAL_EN（欄位 28）、b3 USB_GATE（欄位 30）
#define CP_ACDRV_USBGATE   0x28
#define CP_REG_MODE        0x0E                     // [2:0] 模式（欄位 43）；b3 推定 REG_RST（欄位 42）絕不寫 1
#define CP_MODE_OTG        6                        // extcon：charger_dev_cp_set_mode(cp_master, 6)
#define CP_REG_40          0x40                     // b7（欄位 52）開機設 1
#define CP_REG_42          0x42                     // b1（欄位 56）開機設 1
#define CP_REG_7C          0x7C                     // 開機 regmap_write(0x7C, 1)
#define CP_REG_ADC_CTRL    0x15                     // b7 ADC_EN（欄位 50）
#define CP_ADC_EN          0x80
#define CP_REG_UCP         0x07                     // b7 IBUS_UCP_DIS（欄位 13，ops_cp_set_ibus_ucp_en 寫 !en）；[5:4] fall-dg
#define CP_UCP_DIS         BIT7
#define CP_REG_SSTO        0x0D                     // [6:3] 軟啟動逾時（欄位 37，ops_cp_set_ibus_ucp_en 寫 en?5:0）；[2:0] wd-timeout（欄位 38）
#define CP_SSTO_MASK       0x78                     // [6:3]
#define CP_REG_VBUS_ADC    0x19                     // 大端序 ×6.25 mV（內部 VBUS 節點）
#define CP_REG_VUSB_ADC    0x1B                     // 推定：接頭側 VUSB，同刻度

#define RPTR_BASE          0xD00

#define IPPC_BASE          0x16703E00UL
#define IPPC_CTRL0         0x00
#define IPPC_CTRL1         0x04
#define IPPC_CTRL2         0x08
#define IPPC_STS1          0x10
#define IPPC_STS2          0x14
#define IPPC_U2_CTRL0      0x50
#define STS1_HOST_READY    0xD01                    // SYSPLL b0、REF b8、SYS125 b10、XHCI_RST b11

#define XSPHY_DTM1         0x1673036CUL

//
// v1.3：MT6379 路徑的外部 OVP 開關（GPIO93，低電位導通）。版面同 TP2 實機驗證的 0x1002D000：
// DIR 0x000／DOUT 0x100／DIN 0x200（每 32 腳一組、間隔 0x10、SET +4／CLR +8），MODE 0x300 起每 8 腳 4 bit。
//
#define GPIO_BASE          0x1002D000UL
#define OVP_GPIO           93
#define OVP_BIT            (1u << (OVP_GPIO % 32))
#define OVP_DIR            (GPIO_BASE + 0x000 + 0x10 * (OVP_GPIO / 32))
#define OVP_DOUT           (GPIO_BASE + 0x100 + 0x10 * (OVP_GPIO / 32))
#define OVP_DIN            (GPIO_BASE + 0x200 + 0x10 * (OVP_GPIO / 32))
#define OVP_MODE           (GPIO_BASE + 0x300 + 0x10 * (OVP_GPIO / 8))
#define OVP_MODE_SHIFT     ((OVP_GPIO % 8) * 4)

//
// v2.2：NXP eUSB2 中繼器 enable 腳（DT rptr-enable／rptr-disable：pinmux <0x4800>＝GPIO72 func0，output-high／low）。
// 與 GPIO93 共用 64～95 那組 DIR/DOUT/DIN（bit 8 vs bit 29）→ 一律用 SET(+4)/CLR(+8) 只動自己那一位。
//
#ifndef KLIMT_NXP_EN
#define KLIMT_NXP_EN       1                        // 0＝只讀狀態、不拉 enable
#endif
#define NXP_EN_GPIO        72
#define NXP_EN_BIT         (1u << (NXP_EN_GPIO % 32))
#define NXP_EN_DIR         (GPIO_BASE + 0x000 + 0x10 * (NXP_EN_GPIO / 32))
#define NXP_EN_DOUT        (GPIO_BASE + 0x100 + 0x10 * (NXP_EN_GPIO / 32))
#define NXP_EN_DIN         (GPIO_BASE + 0x200 + 0x10 * (NXP_EN_GPIO / 32))
#define NXP_EN_MODE        (GPIO_BASE + 0x300 + 0x10 * (NXP_EN_GPIO / 8))
#define NXP_EN_MODE_SHIFT  ((NXP_EN_GPIO % 8) * 4)
#define I2C6_PIN_MODE      (GPIO_BASE + 0x300 + 0x10 * (104 / 8))   // GPIO104 [3:0]、105 [7:4]；func1＝SCL6/SDA6（只讀）
#define XSPHY_BASE         0x16730000UL             // usb2-phy0 u2_port_base（+0x36C＝XSPHY_DTM1）
#define XSP_ACR0           0x300
#define XSP_ACR6           0x318
#define XSP_R320           0x320
#define XSP_R344           0x344
#define XSP_R364           0x364
#define XSP_DTM0           0x368
#define XSP_DTM1           0x36C
#define XSP_R000           0x000                    // v2.4：LPM PLL 參數 [15:8]/[23:16]/[31:24]
#define XSP_R004           0x004                    // v2.4：LPM PLL 啟用 b16
#define XSP_R310           0x310                    // v2.4：fs-cr [10:8]
#define XSP_R314           0x314                    // v2.4：只讀（slew）
#define IPPC_XHCI_CAP      0x24                     // v2.4：[7:0] U3 埠數、[15:8] U2 埠數
#define IPPC_SYS_CK_CTRL   0x9C                     // v2.4：utmi-width 16 → |=0x8（U2 埠數 2 → |=0x10）
#define OTG_CSEL           0x11E                    // v2.4：OTG 限流 [2:0]，3＝1.4 A
#ifndef KLIMT_USB_XHCI_ENUM
#define KLIMT_USB_XHCI_ENUM   1                     // v3.0：0＝不交給 EDK2 列舉
#endif
#define ENUM_FULL_ROUNDS   8                       // v3.5：完整回報輪數（每 4 s）
#define ENUM_TOTAL_ROUNDS  38                      // v3.5：之後安靜監看到第 38 輪（約再 2 分鐘）
#ifndef KLIMT_USB_VBUS_CYCLE
#define KLIMT_USB_VBUS_CYCLE  1                     // v3.2：無裝置時做一次 VBUS 重接
#endif
#ifndef KLIMT_USB_PORT_RESET
#define KLIMT_USB_PORT_RESET  1                     // 0＝不做 S8 port reset
#endif
#ifndef KLIMT_I2C6_NXP
#define KLIMT_I2C6_NXP     1                        // 0＝不碰 i2c6（NXP 只拉 enable）
#endif
#ifndef KLIMT_USB_VERBOSE
#define KLIMT_USB_VERBOSE  0                        // 1＝細節行也畫上螢幕
#define KLIMT_USB_KEEP_AT_EBS  1                    // v4.0：1＝ExitBootServices 時不拆 USB（Windows 從 USB 開機）
#define KLIMT_USB_REATTACH     1                    // v4.4：1＝EBS 時切 OTG_EN，交由 cpu3 代理在 OS 啟動 xHCI 後寫回（需 GOP V9.4）
#define KLIMT_USB_VBUS_TEST    0                    // v4.1：1＝ReadyToBoot 後自動跑三段 VBUS 測試（純 UEFI 定案）；正式刷機設 0
#endif
#define NXP_ADDR           0x4F
#define NXP_CID            0x3222
#define NXP_WRAPW_STA      0x131B0E00UL             // imp_iic_wrap_w STA（breadcrumb 用；程式庫也會讀）

#define XHCI_BASE          0x16700000UL
#define USBCMD_RS          BIT0
#define USBCMD_HCRST       BIT1
#define USBSTS_HCH         BIT0
#define USBSTS_CNR         BIT11
#define PORTSC_CCS         BIT0
#define PORTSC_PP          BIT9
#define PORTSC_KEEP        (BIT9 | BIT14 | BIT15 | BIT25 | BIT26 | BIT27)   // 寫回時保留的 RW 位（不碰 RW1C 與 PED）

#define C_WHITE   0x00FFFFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED     0x00FF0000
#define C_CYAN    0x0000FFFF

STATIC CONST EFI_GUID       mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;
STATIC KLIMT_DIAG_PROTOCOL  *mDiag        = NULL;
STATIC EFI_EVENT            mRtbEvent     = NULL;
STATIC EFI_EVENT            mTimerEvent   = NULL;
STATIC EFI_EVENT            mMonEvent     = NULL;
STATIC EFI_EVENT            mEbsEvent     = NULL;
STATIC BOOLEAN              mArmed        = FALSE;
#if KLIMT_USB_VBUS_TEST
STATIC EFI_EVENT            mVtEvent      = NULL;     // v4.1：三段測試計時器
STATIC UINTN                mVtStage      = 0;        // 0=待啟動 1=A 2=B 3=C 9=完
STATIC UINTN                mVtTick       = 0;        // 本段已過的拍數（每拍 1 s）
#endif
STATIC BOOLEAN              mHostReady    = FALSE;   // S1～S3 成功
STATIC BOOLEAN              mSource       = FALSE;   // TCPC 目前呈現 Rp
STATIC BOOLEAN              mOtgOn        = FALSE;
STATIC BOOLEAN              mOtgOffPending = FALSE;  // v3.1：關 OTG 未確認，監看器重試
STATIC UINT32               mRestoreTries  = 0;      // v3.4 F2：OTG 已關但還原未完成的重試次數
#define RESTORE_TRY_MAX     20
STATIC UINT8                m135Saved     = 0;
STATIC UINTN                mXhciOp       = 0;
STATIC UINT32               mMaxPorts     = 0;
STATIC UINT32               mLastCcs      = 0xFFFFFFFF;
STATIC UINT8                m490Saved     = 0xFF;    // 0xFF = 未改動
STATIC BOOLEAN              mUseDrp       = FALSE;   // 嘗試 C 才成功時，監看器以 DRP 重新偵測
STATIC CHAR8                mMethod       = '-';
STATIC BOOLEAN              mVendorInit   = FALSE;
STATIC BOOLEAN              mOtgFailed    = FALSE;   // OTG 開不起來 → 拔除前不再重試
STATIC BOOLEAN              mOvpSaved     = FALSE;
STATIC UINT32               mOvpMode      = 0;
STATIC UINT32               mOvpDir       = 0;
STATIC UINT32               mOvpDout      = 0;
STATIC UINT8                m41cSaved     = 0xFF;    // 0xFF = 未改
STATIC UINT8                m114Saved     = 0xFF;    // 0xFF = 未改；E1 改動前的 0x114 原值
STATIC UINTN                mHold         = 0;       // >0：OTG 保持供電中（監看器每 500 ms 減 1）
STATIC BOOLEAN              mCpOk         = FALSE;   // I2C5 通且 SC858x 晶片 ID 正確
STATIC BOOLEAN              mCp0bSaved    = FALSE;
STATIC UINT8                mCp0bOrig     = 0;
STATIC BOOLEAN              mCp15Saved    = FALSE;
STATIC BOOLEAN              mCp0eSaved    = FALSE;
STATIC UINT8                mCp0eOrig     = 0;
STATIC BOOLEAN              mCpInitSaved  = FALSE;
STATIC UINT8                mCp40Orig     = 0;
STATIC UINT8                mCp42Orig     = 0;
STATIC UINT8                mCp7cOrig     = 0;
STATIC UINT8                mCp15Orig     = 0;
STATIC BOOLEAN              mCpUcpSaved   = FALSE;   // v4.1：UCP 停用前的 0x07／0x0D 原值
STATIC UINT8                mCp07Orig     = 0;
STATIC UINT8                mCp0dOrig     = 0;
STATIC BOOLEAN              mMonVbusSeen  = FALSE;   // v4.1：監看器上一拍 OTG 下是否見到 VBUS（掉電時解碼旗標）
#define HOLD_TICKS         120                      // 60 s
STATIC BOOLEAN              mUugSet       = FALSE;
STATIC UINT32               mSpmiErr      = 0;       // v2.2：SPMI 讀寫失敗累計
STATIC UINTN                mSpmiBadTicks = 0;       // v2.2：監看器連續讀不到的拍數
STATIC BOOLEAN              m108Valid     = FALSE;   // v2.2：開 OTG 前 0x108 原值（關閉時讀不到就寫回它）
STATIC UINT8                m108Saved     = 0;
STATIC BOOLEAN              m135Changed   = FALSE;   // v2.2：本次確實清過 0x135 b5
STATIC BOOLEAN              mNxpSaved     = FALSE;   // v2.2：GPIO72 交接狀態（EBS 還原）
STATIC UINT32               mNxpMode      = 0;
STATIC UINT32               mNxpDir       = 0;
STATIC UINT32               mNxpDout      = 0;
#if KLIMT_I2C6_NXP
STATIC BOOLEAN              mNxpModeSaved = FALSE;   // v2.3：NXP 0x02 原值（EBS 還原）
STATIC UINT8                mNxpMode02    = 0;
#endif
STATIC UINT32               mLastPs[2]    = { 0xFFFFFFFF, 0xFFFFFFFF };
STATIC UINTN                mPsLogs       = 0;
#if KLIMT_USB_XHCI_ENUM
STATIC EFI_HANDLE           mXhciHandle   = NULL;    // v3.0：註冊給 EDK2 的 xHCI handle
STATIC EFI_EVENT            mEnumEvent    = NULL;
STATIC UINT32               mEnumRound    = 0;
STATIC BOOLEAN              mXhciRegistered = FALSE; // v3.1：已註冊（防重入）
#if KLIMT_USB_VBUS_CYCLE
STATIC BOOLEAN              mVbusCycled   = FALSE;   // v3.2：VBUS 重接只做一次
#endif
STATIC UINT32               mLayerSig     = 0xFFFFFFFF;
#endif
STATIC BOOLEAN              mHandedOver   = FALSE;   // v3.0：已交給 XhciDxe
STATIC UINT32               mU2Port       = 0;       // v2.4：USB2 埠號（1 起算；由 xECP 取得）

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[LOG_MAX];
  VA_LIST  Args;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  if ((mDiag != NULL) && (mDiag->Revision >= KLIMT_DIAG_PROTOCOL_REVISION) && (mDiag->PrintLine != NULL)) {
    mDiag->PrintLine (Color, Buf);
  }

  DEBUG ((DEBUG_INFO, "KlimtUsb: %a\n", Buf));
}

//
// v2.3：細節行。KLIMT_USB_VERBOSE=0 時只送序列埠 DEBUG，不佔 GOP 的 53 行環形畫面。
//
STATIC
VOID
LogV (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[LOG_MAX];
  VA_LIST  Args;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  if ((KLIMT_USB_VERBOSE != 0) && (mDiag != NULL) && (mDiag->Revision >= KLIMT_DIAG_PROTOCOL_REVISION) &&
      (mDiag->PrintLine != NULL))
  {
    mDiag->PrintLine (Color, Buf);
  }

  DEBUG ((DEBUG_INFO, "KlimtUsb: %a\n", Buf));
}

STATIC UINT32 Rd (UINTN A)           { return MmioRead32 (A); }
STATIC VOID   Wr (UINTN A, UINT32 V) { MmioWrite32 (A, V); }

// ---------------------------------------------------------------------------
//  SPMI（沿用 TP2 實機驗證流程；SID 參數化）
// ---------------------------------------------------------------------------
STATIC
EFI_STATUS
SpmiWaitIdle (
  VOID
  )
{
  UINTN  Wait;

  for (Wait = 0; Wait < 10000; Wait++) {
    if ((Rd (PMIF_BASE + SWINF2_STA) & 0xE) == 0) {
      return EFI_SUCCESS;
    }

    gBS->Stall (2);
  }

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
SpmiRead (
  IN  UINT16  Addr,
  OUT UINT8   *Value
  )
{
  UINTN  Wait;

  *Value = 0xEE;
  if (EFI_ERROR (SpmiWaitIdle ())) {
    return EFI_TIMEOUT;
  }

  Wr (PMIF_BASE + SWINF2_ACC, 0xC0000000u | ((UINT32)MT6379_SID << 24) | Addr);
  for (Wait = 0; Wait < 10000; Wait++) {
    if ((Rd (PMIF_BASE + SWINF2_STA) & 0xE) == 0xC) {
      *Value = (UINT8)(Rd (PMIF_BASE + SWINF2_RDATA) & 0xFF);
      Wr (PMIF_BASE + SWINF2_VLD_CLR, 1);
      return EFI_SUCCESS;
    }

    gBS->Stall (2);
  }

  Wr (PMIF_BASE + SWINF2_VLD_CLR, 1);
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
SpmiWrite (
  IN UINT16  Addr,
  IN UINT8   Value
  )
{
  EFI_STATUS  S;

  if (EFI_ERROR (SpmiWaitIdle ())) {
    mSpmiErr++;
    return EFI_TIMEOUT;
  }

  Wr (PMIF_BASE + SWINF2_WDATA, Value);
  Wr (PMIF_BASE + SWINF2_ACC, 0xE0000000u | ((UINT32)MT6379_SID << 24) | Addr);
  S = SpmiWaitIdle ();
  if (EFI_ERROR (S)) {
    mSpmiErr++;
  }

  return S;
}

//
// v2.2：SpmiRead 逾時回錯誤且 *Value＝0xEE。0xEE 只能拿來「顯示」，不可參與任何判斷或讀改寫
// （0xEE b2＝VBUS_PRESENT、(0xEE&3)==2＝SRC.Rd、0x2EE×25＝18750 mV 全都會被當成成功）。
//   Spmi8：只供 Log 顯示（失敗回 0xEE 並計數）。SpmiRd：判斷／讀改寫用（失敗回 FALSE，呼叫端必須處理）。
//
STATIC
UINT8
Spmi8 (
  IN UINT16  A
  )
{
  UINT8  V;

  if (EFI_ERROR (SpmiRead (A, &V))) {
    mSpmiErr++;
    return 0xEE;
  }

  return V;
}

STATIC
BOOLEAN
SpmiRd (
  IN  UINT16  A,
  OUT UINT8   *V
  )
{
  if (EFI_ERROR (SpmiRead (A, V))) {
    mSpmiErr++;
    return FALSE;
  }

  return TRUE;
}

// ---------------------------------------------------------------------------
//  Type-C／OTG
// ---------------------------------------------------------------------------
STATIC
BOOLEAN
CcSeesRd (
  IN UINT8  Cc
  )
{
  //
  // 我方呈現 Rp 時，CCx 狀態 2 = SRC.Rd（對方是 sink）。
  //
  return (BOOLEAN)(((Cc & 3) == 2) || (((Cc >> 2) & 3) == 2));
}

STATIC
VOID
OvpPathOn (
  VOID
  )
{
  UINT32  Mode;
  UINT32  Dir;
  UINT32  Dout;
  UINT32  Din;

  Mode = (Rd (OVP_MODE) >> OVP_MODE_SHIFT) & 0xF;
  Dir  = (Rd (OVP_DIR) & OVP_BIT) ? 1 : 0;
  Dout = (Rd (OVP_DOUT) & OVP_BIT) ? 1 : 0;
  Din  = (Rd (OVP_DIN) & OVP_BIT) ? 1 : 0;
  if (!mOvpSaved) {
    mOvpSaved = TRUE;
    mOvpMode  = Mode;
    mOvpDir   = Dir;
    mOvpDout  = Dout;
  }

  Wr (OVP_DOUT + 8, OVP_BIT);                        // 先把輸出準備成低（CLR）
  if (Mode != 0) {
    Wr (OVP_MODE, Rd (OVP_MODE) & ~(0xFu << OVP_MODE_SHIFT));   // GPIO 模式（gpio_request 的效果）
  }

  Wr (OVP_DIR + 4, OVP_BIT);                         // 方向輸出（SET）→ 低電位 → OVP 開關導通
  gBS->Stall (2000);
  LogV (C_WHITE, "USB2 OVP gpio93 mode=%u dir=%u do=%u di=%u -> dir=%u do=%u di=%u",
       Mode, Dir, Dout, Din, (Rd (OVP_DIR) & OVP_BIT) ? 1 : 0, (Rd (OVP_DOUT) & OVP_BIT) ? 1 : 0,
       (Rd (OVP_DIN) & OVP_BIT) ? 1 : 0);
}

STATIC
VOID
OvpPathRestore (
  VOID
  )
{
  if (!mOvpSaved) {
    return;
  }

  Wr (OVP_DOUT + (mOvpDout ? 4 : 8), OVP_BIT);
  Wr (OVP_DIR + (mOvpDir ? 4 : 8), OVP_BIT);
  if (mOvpMode != 0) {
    Wr (OVP_MODE, (Rd (OVP_MODE) & ~(0xFu << OVP_MODE_SHIFT)) | (mOvpMode << OVP_MODE_SHIFT));
  }

  mOvpSaved = FALSE;
}

STATIC
UINT32
VbusMv (
  VOID
  )
{
  UINT8  H;
  UINT8  L;

  if (!SpmiRd (TCPC_BASE_VOLT + 1, &H) || !SpmiRd (TCPC_BASE_VOLT, &L)) {
    return 0;                                        // v2.2：讀不到＝0（絕不能讓 0xEE 變成 18750 mV）
  }

  return ((((UINT32)H << 8) | L) & 0x3FF) * 25;
}

//
// OTG 觀察：每 50 ms 取樣 VBUS_PRESENT、VBUS 電壓、IC_STAT、PORTSC1；任一成立即成功。印第一筆與最後一筆。
//
STATIC
BOOLEAN
OtgWatch (
  IN CONST CHAR8  *Tag,
  IN UINTN        Ms,
  IN BOOLEAN      ShowFirst
  )
{
  UINTN    t;
  UINT8    Pw;
  UINT32   Mv;
  UINT32   Ps;
  BOOLEAN  Ok;
  BOOLEAN  PwOk;

  Ok   = FALSE;
  PwOk = FALSE;
  Pw   = 0;
  Mv   = 0;
  Ps   = 0;
  for (t = 0; t <= Ms; t += 50) {
    PwOk = SpmiRd (TCPC_PWR_STATUS, &Pw);            // v2.2：讀不到（顯示 EE）不算有 VBUS
    Mv   = VbusMv ();
    Ps   = (mU2Port >= 1) ? Rd (mXhciOp + 0x400 + 0x10 * (mU2Port - 1)) : 0;   // v2.4：USB2 埠（v2.3 以前讀 PORTSC1＝USB3）
    Ok   = (BOOLEAN)((PwOk && ((Pw & PWR_VBUS_PRESENT) != 0)) || (Mv >= 4400) || ((Ps & PORTSC_CCS) != 0));
    if (((t == 0) && ShowFirst) || Ok) {
      Log (Ok ? C_GREEN : C_WHITE, "USB2 OTG %a t=%u pwr=%02x vbus=%umV st=%x u2ps=%08x",
           Tag, (UINT32)t, Pw, Mv, Spmi8 (0x121) & 0xF, Ps);
    }

    if (Ok) {
      return TRUE;
    }

    gBS->Stall (50000);
  }

  Log (C_WHITE, "USB2 OTG %a t=%u pwr=%02x vbus=%umV st=%x u2ps=%08x", Tag, (UINT32)Ms, Pw, Mv,
       Spmi8 (0x121) & 0xF, Ps);
  return FALSE;
}

STATIC
VOID
LogChgStatus (
  VOID
  )
{
  UINT8  B[16];
  UINTN  i;

  for (i = 0; i < 16; i++) {
    B[i] = Spmi8 ((UINT16)(0x70 + i));
  }

  LogV (C_WHITE, "USB2 ST70 %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x",
       B[0], B[1], B[2], B[3], B[4], B[5], B[6], B[7], B[8], B[9], B[10], B[11], B[12], B[13], B[14], B[15]);
  LogV (C_WHITE, "USB2 IND 68=%02x 69=%02x 6a=%02x 6b=%02x 6c=%02x 78=%02x 7f=%02x",
       Spmi8 (0x68), Spmi8 (0x69), Spmi8 (0x6A), Spmi8 (0x6B), Spmi8 (0x6C), Spmi8 (0x78), Spmi8 (0x7F));
}

STATIC
UINT32
CpAdcMv (
  IN UINT8  Reg
  )
{
  UINT8  H;
  UINT8  L;

  H = 0;
  L = 0;
  if (EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, Reg, &H)) ||
      EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, (UINT8)(Reg + 1), &L)))
  {
    return 0xFFFF;
  }

  return (((UINT32)H << 8) | L) * 625 / 100;
}

STATIC
VOID
CpDump (
  IN CONST CHAR8  *Tag
  )
{
  UINT8  B[16];
  UINTN  Row;
  UINTN  i;

  for (Row = 0; Row < 5; Row++) {
    for (i = 0; i < 16; i++) {
      B[i] = 0xEE;
      (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, (UINT8)(Row * 16 + i), &B[i]);
    }

    LogV (C_WHITE, "USB2 CP%a %02x:%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x",
         Tag, (UINT32)(Row * 16), B[0], B[1], B[2], B[3], B[4], B[5], B[6], B[7],
         B[8], B[9], B[10], B[11], B[12], B[13], B[14], B[15]);
  }
}

STATIC
VOID
CpAdcLog (
  IN CONST CHAR8  *Tag
  )
{
  UINT8  S11;
  UINT8  S13;
  UINT8  C0b;
  UINT8  C0e;
  UINT8  C7c;

  S11 = 0xEE;
  S13 = 0xEE;
  C0b = 0xEE;
  C0e = 0xEE;
  C7c = 0xEE;
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, 0x11, &S11);
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, 0x13, &S13);
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_CTRL, &C0b);
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_MODE, &C0e);
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_7C, &C7c);
  LogV (C_GREEN, "USB2 CP %a vb=%u vu=%u 11=%02x 13=%02x 0b=%02x 0e=%02x 7c=%02x", Tag,
       CpAdcMv (CP_REG_VBUS_ADC), CpAdcMv (CP_REG_VUSB_ADC), S11, S13, C0b, C0e, C7c);
}

STATIC
VOID
CpProbe (
  VOID
  )
{
  KLIMT_I2C_DIAG  D;
  EFI_STATUS      S;
  UINT8           Id;

  ZeroMem (&D, sizeof (D));
  S = KlimtI2cPrepare (&gKlimtI2c5, &D);
  LogV (EFI_ERROR (S) ? C_YELLOW : C_WHITE, "USB2 I2C5 %r cg=%x%a pin=%02x tim=%04x lt=%04x div=%04x",
       S, D.CgSta, D.ClockEnabledByUs ? "(on)" : "", D.PinMode & 0xFF, D.Timing, D.LTiming, D.ClockDiv);
  LogV (C_WHITE, "USB2 I2C5 hs=%04x ext=%04x io=%x ctl=%04x fifo=%04x intr=%04x",
       D.Hs, D.ExtConf, D.IoConfig, D.Control, D.FifoStat, D.IntrStat);
  Log (D.UpOk ? C_WHITE : C_YELLOW, "USB2 I2C5 east up off=%u fenc=%u -> %a (cksys map check)",
       (D.UpCfg >> 15) & 1u, (D.UpFenc >> 18) & 1u, D.UpOk ? "ok" : "map?");
  if (EFI_ERROR (S)) {
    return;
  }

  Id = 0;
  S  = KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_ID, &Id);
  if (EFI_ERROR (S)) {
    KLIMT_I2C_ERR  Er;

    KlimtI2cGetLastError (&Er);
    Log (C_YELLOW, "USB2 I2C5 err %r intr=%x fifo=%x dbg=%x ctl=%x st=%x", S, Er.IntrStat, Er.FifoStat,
         Er.DebugStat, Er.Control, Er.Start);
    Log (C_YELLOW, "USB2 I2C5 err len=%x trn=%x polls=%u -> retry", Er.XferLen, Er.TransacLen, Er.Polls);
    Id = 0;
    S  = KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_ID, &Id);   // 函式庫已 SOFTRESET，重試一次
  }
  mCpOk = (BOOLEAN)(!EFI_ERROR (S) && (Id == CP_ID));
  Log (mCpOk ? C_GREEN : C_RED, "USB2 SC858x id(6e)=%02x %r -> %a", Id, S,
       mCpOk ? "OK (writes allowed)" : "NO (writes disabled)");
  if (!mCpOk) {
    return;
  }

  {
    UINT8  A;

    A = 0;
    if (!EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_ADC_CTRL, &A))) {
      mCp15Saved = TRUE;
      mCp15Orig  = A;
      (VOID)KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_ADC_CTRL, (UINT8)(A | CP_ADC_EN));
      gBS->Stall (60000);                            // 廠商 ops_cp_enable_adc 後等 50 ms
    }
  }

  CpDump ("");
  CpAdcLog ("pre");
}

STATIC
VOID
LogChg (
  IN CONST CHAR8  *Tag
  )
{
  LogV (C_WHITE, "USB2 %a 114=%02x 108=%02x 11b=%02x 11c=%02x 11e=%02x 121=%02x 129=%02x",
       Tag, Spmi8 (CHG_CTRL_114), Spmi8 (OTG_EN), Spmi8 (0x11B), Spmi8 (OTG_VSEL), Spmi8 (0x11E),
       Spmi8 (0x121), Spmi8 (0x129));
}

//
// v2.2：金鑰解鎖 → 0x135 b5 讀改寫 → 上鎖。讀不到時：開啟路徑（UseFallback=FALSE）不寫；還原路徑寫回保存的原值。
//
STATIC
EFI_STATUS
Otg135 (
  IN BOOLEAN  Set,
  IN BOOLEAN  UseFallback,
  IN UINT8    Fallback
  )
{
  UINT8       V;
  EFI_STATUS  S;

  S = SpmiWrite (OTG_KEY + 0, 0x69);
  if (!EFI_ERROR (S)) {
    S = SpmiWrite (OTG_KEY + 1, 0x96);
  }

  if (!EFI_ERROR (S)) {
    S = SpmiWrite (OTG_KEY + 2, 0x63);
  }

  if (!EFI_ERROR (S)) {
    S = SpmiWrite (OTG_KEY + 3, 0x79);
  }

  if (!EFI_ERROR (S)) {
    if (SpmiRd (OTG_135, &V)) {
      S = SpmiWrite (OTG_135, Set ? (UINT8)(V | 0x20) : (UINT8)(V & ~0x20));
    } else if (UseFallback) {
      S = SpmiWrite (OTG_135, Fallback);
    } else {
      S = EFI_DEVICE_ERROR;
    }
  }

  (VOID)SpmiWrite (OTG_KEY, 0);                      // 不論成敗都上鎖
  return S;
}

//
// v1.9：Android（extcon set_vbus 穩壓器分支＋sc858x_init_device 常態）的 SC858x OTG 狀態。
//
STATIC
VOID
CpOtgAndroid (
  VOID
  )
{
  UINT8       B;
  UINT8       E;
  UINT8       Nb;
  UINT8       Ne;
  EFI_STATUS  S1;
  EFI_STATUS  S2;

  B  = 0;
  E  = 0;
  if (EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_CTRL, &B)) ||
      EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_MODE, &E)))
  {
    Log (C_RED, "USB2 OTG cp read fail -> skip");
    return;
  }

  if (!mCp0bSaved) {
    mCp0bSaved = TRUE;
    mCp0bOrig  = B;
  }

  if (!mCp0eSaved) {
    mCp0eSaved = TRUE;
    mCp0eOrig  = E;
  }

  S1 = KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_MODE, (UINT8)((E & 0xF0) | CP_MODE_OTG));   // 先 set_mode(6)
  S2 = KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_CTRL, (UINT8)(B | CP_ACDRV_USBGATE));       // OVPGATE＋ACDRV 手動
  Nb = 0xEE;
  Ne = 0xEE;
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_CTRL, &Nb);
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_MODE, &Ne);
  Log ((EFI_ERROR (S1) || EFI_ERROR (S2)) ? C_RED : C_WHITE, "USB2 OTG cp 0e %02x->%02x 0b %02x->%02x %r %r",
       E, Ne, B, Nb, S1, S2);
}

STATIC
VOID
CpInitExtras (
  VOID
  )
{
  UINT8       A;
  UINT8       B;
  UINT8       C;
  EFI_STATUS  S;

  A = 0;
  B = 0;
  C = 0;
  if (EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_40, &A)) ||
      EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_42, &B)) ||
      EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_7C, &C)))
  {
    Log (C_RED, "USB2 OTG E3 cp read fail -> skip");
    return;
  }

  if (!mCpInitSaved) {
    mCpInitSaved = TRUE;
    mCp40Orig    = A;
    mCp42Orig    = B;
    mCp7cOrig    = C;
  }

  S = KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_40, (UINT8)(A | 0x80));
  if (!EFI_ERROR (S)) {
    S = KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_42, (UINT8)(B | 0x02));
  }

  if (!EFI_ERROR (S)) {
    S = KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_7C, 0x01);
  }

  Log (EFI_ERROR (S) ? C_RED : C_WHITE, "USB2 OTG E3 cp 40 %02x 42 %02x 7c %02x -> init %r", A, B, C, S);
}

//
// v4.1 U1：關掉 SC858x 的 IBUS UCP（匯流排低電流保護）。sc858x ops_cp_set_ibus_ucp_en(0) 的實作＝
// 0x07 b7=1（停用）、0x0D[6:3]=0（軟啟動逾時歸零）。只在 OTG 已供電後呼叫；原值存起來供關 OTG 還原。
//
STATIC
VOID
CpUcpDisable (
  VOID
  )
{
  UINT8       U;
  UINT8       D;
  UINT8       Nu;
  UINT8       Nd;
  EFI_STATUS  S1;
  EFI_STATUS  S2;

  if (!mCpOk) {
    return;
  }

  U = 0;
  D = 0;
  if (EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_UCP, &U)) ||
      EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_SSTO, &D)))
  {
    Log (C_YELLOW, "USB2 UCP read fail -> skip");
    return;
  }

  if (!mCpUcpSaved) {
    mCpUcpSaved = TRUE;
    mCp07Orig   = U;
    mCp0dOrig   = D;
  }

  S1 = KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_UCP, (UINT8)(U | CP_UCP_DIS));
  S2 = KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_SSTO, (UINT8)(D & ~CP_SSTO_MASK));
  Nu = 0xEE;
  Nd = 0xEE;
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_UCP, &Nu);
  (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_SSTO, &Nd);
  Log ((EFI_ERROR (S1) || EFI_ERROR (S2)) ? C_RED : C_GREEN,
       "USB2 UCP off 07 %02x->%02x 0d %02x->%02x %r %r", U, Nu, D, Nd, S1, S2);
}

STATIC
BOOLEAN
CpUcpRestore (
  VOID
  )
{
  BOOLEAN  Ok;

  Ok = TRUE;
  if (mCpUcpSaved) {
    if (!EFI_ERROR (KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_UCP, mCp07Orig)) &&
        !EFI_ERROR (KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_SSTO, mCp0dOrig)))
    {
      mCpUcpSaved = FALSE;
    } else {
      Ok = FALSE;
    }
  }

  return Ok;
}

//
// v4.1 U2：讀 SC858x 保護旗標並把觸發者逐條印出（表逆向自 sc8585_charger.ko .rodata+0x760）。
// 回傳是否有任何 IBUS UCP 旗標（0x07 b0 falling／b2 rising），呼叫端可據此判定 UCP 斷電。
//
STATIC
BOOLEAN
CpFlagsDecode (
  IN CONST CHAR8  *Tag
  )
{
  STATIC CONST struct { UINT8 Reg; UINT8 Mask; CONST CHAR8 *Name; } Tbl[] = {
    { 0x01, 0x20, "vbat_ovp"   },
    { 0x03, 0x20, "vusb_ovp"   },
    { 0x04, 0x20, "vwpc_ovp"   },
    { 0x06, 0x20, "ibus_ocp"   },
    { 0x07, 0x04, "ucp_rise"   },
    { 0x07, 0x01, "UCP_FALL"   },
    { 0x08, 0x08, "pmid2out_ovp" },
    { 0x09, 0x08, "pmid2out_uvp" },
    { 0x0A, 0x80, "por"        },
    { 0x0A, 0x01, "pin_diag_fail" },
    { 0x13, 0x80, "tsbat_flt"  },
    { 0x13, 0x40, "tshut"      },
    { 0x13, 0x20, "ss_timeout" },
    { 0x13, 0x10, "wd_timeout" },
    { 0x13, 0x08, "conv_ocp"   },
    { 0x13, 0x04, "ss_fail"    },
    { 0x13, 0x02, "vbus_ovp"   },
    { 0x13, 0x01, "vout_ovp"   },
  };
  UINT8    Reg[0x14];
  UINTN    i;
  BOOLEAN  Ucp;
  CHAR8    Buf[160];
  UINTN    Len;

  if (!mCpOk) {
    return FALSE;
  }

  ZeroMem (Reg, sizeof (Reg));
  for (i = 0x01; i <= 0x13; i++) {
    (VOID)KlimtI2cReadReg8 (&gKlimtI2c5, CP_ADDR, (UINT8)i, &Reg[i]);
  }

  //
  // 原始位元組：讓你拍照後也能自行比對（flag 暫存器多半讀取即清）。
  //
  LogV (C_WHITE, "USB2 FLG%a 01=%02x 03=%02x 04=%02x 06=%02x 07=%02x 08=%02x 09=%02x 0a=%02x 11=%02x 13=%02x",
       Tag, Reg[0x01], Reg[0x03], Reg[0x04], Reg[0x06], Reg[0x07], Reg[0x08], Reg[0x09], Reg[0x0A], Reg[0x11], Reg[0x13]);

  Len = 0;
  Ucp = FALSE;
  Buf[0] = '\0';
  for (i = 0; i < sizeof (Tbl) / sizeof (Tbl[0]); i++) {
    if ((Reg[Tbl[i].Reg] & Tbl[i].Mask) != 0) {
      if ((Tbl[i].Reg == 0x07) && ((Tbl[i].Mask & (0x04 | 0x01)) != 0)) {
        Ucp = TRUE;
      }

      Len += (UINTN)AsciiSPrint (Buf + Len, sizeof (Buf) - Len, "%a%a", (Len > 0) ? " " : "", Tbl[i].Name);
      if (Len >= sizeof (Buf) - 16) {
        break;
      }
    }
  }

  if (Len == 0) {
    Log (C_WHITE, "USB2 FLG%a none set", Tag);
  } else {
    Log (Ucp ? C_RED : C_YELLOW, "USB2 FLG%a trip: %a", Tag, Buf);
  }

  return Ucp;
}

STATIC
BOOLEAN
CpRestoreMode (
  VOID
  )
{
  if (mCp0eSaved) {                                  // Android 關 OTG：先 cp_set_mode(0)
    if (EFI_ERROR (KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_MODE, (UINT8)(mCp0eOrig & ~0x08)))) {
      return FALSE;                                  // v3.4 F2：失敗保留存值，下次重試
    }

    mCp0eSaved = FALSE;
  }

  return TRUE;
}

STATIC
BOOLEAN
CpRestoreRest (
  VOID
  )
{
  BOOLEAN  Ok;

  Ok = TRUE;
  if (mCp0bSaved) {                                  // 之後 acdrv_manual(0)＝還原 0x0B
    if (!EFI_ERROR (KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_CTRL, mCp0bOrig))) {
      mCp0bSaved = FALSE;
    } else {
      Ok = FALSE;
    }
  }

  if (mCpInitSaved) {                                // 三筆都成功才清（重試時整組重寫，冪等）
    if (!EFI_ERROR (KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_7C, mCp7cOrig)) &&
        !EFI_ERROR (KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_42, mCp42Orig)) &&
        !EFI_ERROR (KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_40, mCp40Orig)))
    {
      mCpInitSaved = FALSE;
    } else {
      Ok = FALSE;
    }
  }

  return Ok;
}

//
// v3.1：TCPC 此刻是否真的由我方呈現 Rp。固定角色：CC1 或 CC2 欄位＝01（Rp）；DRP：已解析（L4C=0）且 ConnectResult=0（Rp）。
//
STATIC
BOOLEAN
TcpcWeAreSource (
  VOID
  )
{
  UINT8  R;
  UINT8  C;

  if (!SpmiRd (TCPC_ROLE, &R) || !SpmiRd (TCPC_CC_STATUS, &C)) {
    return FALSE;
  }

  if ((R & BIT6) != 0) {
    return (BOOLEAN)(((C & CC_L4C) == 0) && ((C & CC_RESULT_RD) == 0));
  }

  return (BOOLEAN)(((R & 0x03) == 0x01) || (((R >> 2) & 0x03) == 0x01));
}

STATIC
EFI_STATUS
OtgSet (
  IN BOOLEAN  On
  )
{
  UINT8       V;
  UINT8       Pw;
  EFI_STATUS  S;
  BOOLEAN     RestoreOk;

  if (On) {
    if (!SpmiRd (TCPC_PWR_STATUS, &Pw)) {
      Log (C_RED, "USB2 OTG refuse: PWR_STATUS read fail (SPMI)");
      return EFI_DEVICE_ERROR;                       // v2.2：無法確認沒有外部 VBUS 就不供電
    }

    if ((Pw & PWR_VBUS_PRESENT) != 0) {
      Log (C_RED, "USB2 OTG refuse: external VBUS present");
      return EFI_ACCESS_DENIED;
    }

    if (!TcpcWeAreSource ()) {                       // v3.1：角色沒確認是 source 就不供電
      Log (C_RED, "USB2 OTG refuse: TCPC not source (role/cc)");
      return EFI_ACCESS_DENIED;
    }

    LogChg ("OTG pre");
    LogChgStatus ();
    if (SpmiRd (TCPC_PWR_CTRL, &V)) {                // 量測用：打開 VBUS 電壓監測（讀不到就不動）
      if (m41cSaved == 0xFF) {
        m41cSaved = V;
      }

      (VOID)SpmiWrite (TCPC_PWR_CTRL, (UINT8)(V & ~PCTL_VMON_DIS));
    }

    if (!SpmiRd (OTG_VSEL, &V) || (V != OTG_VSEL_5V0)) {
      (VOID)SpmiWrite (OTG_VSEL, OTG_VSEL_5V0);      // extcon：regulator_set_voltage(5.0 V)（常數寫入）
    }

    V = 0xEE;
    if (!SpmiRd (OTG_VSEL, &V) || (V != OTG_VSEL_5V0)) {
      Log (C_RED, "USB2 OTG abort: VOTG verify %02x", V);
      (VOID)OtgSet (FALSE);
      return EFI_DEVICE_ERROR;
    }

    if (SpmiRd (OTG_CSEL, &V)) {                     // v2.4：extcon vbus-current 1.4 A → csel 3
      (VOID)SpmiWrite (OTG_CSEL, (UINT8)((V & ~0x07) | 0x03));
    } else {
      Log (C_YELLOW, "USB2 OTG csel 11e read fail (keep)");
    }

    OvpPathOn ();
    if (mCpOk) {
      CpOtgAndroid ();                               // v1.9：Android 順序——SC858x 先於 regulator_enable
    }

    if (!SpmiRd (OTG_135, &V)) {
      Log (C_RED, "USB2 OTG abort: 135 read fail");
      (VOID)OtgSet (FALSE);
      return EFI_DEVICE_ERROR;
    }

    m135Saved   = V;
    m135Changed = TRUE;
    if (EFI_ERROR (Otg135 (FALSE, FALSE, 0))) {
      Log (C_RED, "USB2 OTG abort: 135 unlock/clear fail");
      (VOID)OtgSet (FALSE);
      return EFI_DEVICE_ERROR;
    }

    if (!SpmiRd (OTG_EN, &V)) {
      Log (C_RED, "USB2 OTG abort: 108 read fail");
      (VOID)OtgSet (FALSE);
      return EFI_DEVICE_ERROR;
    }

    m108Saved = V;
    m108Valid = TRUE;
    if (EFI_ERROR (SpmiWrite (OTG_EN, (UINT8)(V | 1)))) {   // v3.7 B8：寫入失敗 → 照其他 abort 路徑完整收掉
      Log (C_RED, "USB2 OTG abort: 108 write fail");
      (VOID)OtgSet (FALSE);
      return EFI_DEVICE_ERROR;
    }

    mOtgOn        = TRUE;
    mRestoreTries = 0;                                // v3.7 B16：新的一輪 OTG，還原重試次數歸零
    if (OtgWatch (mCpOk ? "E0 cp6" : "E0", 300, TRUE)) {
      return EFI_SUCCESS;
    }

    if (mCpOk) {
      CpAdcLog ("e0");
    }

    //
    // E1：功率級調成反向供電狀態——HZ=0、BUCK_EN=1、暫停充電 CHG_EN=0（小米反向供電路徑會 charger_dev_enable(0)）。
    //
    if (SpmiRd (CHG_CTRL_114, &V)) {
      if (m114Saved == 0xFF) {
        m114Saved = V;
      }

      (VOID)SpmiWrite (CHG_CTRL_114, (UINT8)((V & ~(CHG_HZ | CHG_EN_BIT)) | CHG_BUCK_EN));
      if (OtgWatch ("E1 hz0 buck1 chg0", 300, FALSE)) {
        return EFI_SUCCESS;
      }
    } else {
      Log (C_YELLOW, "USB2 OTG E1 skipped: 114 read fail");
    }

    if (SpmiRd (OTG_EN, &V)) {                       // E2：輸入阻隔 FET 完全導通
      (VOID)SpmiWrite (OTG_EN, (UINT8)(V | UUG_FULLON));
      mUugSet = TRUE;
      if (OtgWatch ("E2 uug_full", 300, FALSE)) {
        return EFI_SUCCESS;
      }
    } else {
      Log (C_YELLOW, "USB2 OTG E2 skipped: 108 read fail");
    }

    //
    // v1.9 E3：補齊 sc858x_init_device 的開機常態（LK 交接時 SC858x 未初始化）。
    //
    if (mCpOk) {
      CpInitExtras ();
      if (OtgWatch ("E3 cpinit", 300, FALSE)) {
        return EFI_SUCCESS;
      }

      CpAdcLog ("e3");
      CpDump ("e3");
    }

    //
    // v1.5：進入 60 s 保持供電（非阻塞），供電錶量測；監看器每 10 s 取樣，偵測到即轉成功，到期則完整還原。
    //
    LogChg ("OTG HOLD");
    mHold = HOLD_TICKS;
    return EFI_NOT_READY;
  }

  RestoreOk = CpRestoreMode ();                      // v1.9：Android 順序——cp_set_mode 先於 regulator_disable（v3.4 F2：回報成敗）
  S         = EFI_SUCCESS;
  if (SpmiRd (OTG_EN, &V)) {
    if (EFI_ERROR (SpmiWrite (OTG_EN, (UINT8)(V & ~(mUugSet ? (1 | UUG_FULLON) : 1))))) {
      S = EFI_DEVICE_ERROR;                          // v3.4 F1：寫入結果不再忽略
    }
  } else if (m108Valid) {
    (VOID)SpmiWrite (OTG_EN, (UINT8)(m108Saved & ~1));   // v2.2：讀不到 → 寫回開啟前的原值（絕不寫 0xEE 衍生值）
    Log (C_YELLOW, "USB2 OTG off: 108 read fail -> wrote saved %02x", (UINT32)(m108Saved & ~1));
  } else {
    S = EFI_DEVICE_ERROR;
  }

  if (SpmiRd (OTG_EN, &V) && ((V & (mUugSet ? (1 | UUG_FULLON) : 1)) == 0)) {
    mUugSet = FALSE;                                 // v3.4 F1：讀回確認 b0 與 UUG_FULLON 都清掉才清旗標
  } else if (mUugSet) {
    RestoreOk = FALSE;
  }

  if (m114Saved != 0xFF) {
    if (!EFI_ERROR (SpmiWrite (CHG_CTRL_114, m114Saved))) {   // 整個 byte 寫回原值
      m114Saved = 0xFF;
    } else {
      RestoreOk = FALSE;                             // v3.4 F1：失敗保留存值
    }
  }

  if (m41cSaved != 0xFF) {
    if (!EFI_ERROR (SpmiWrite (TCPC_PWR_CTRL, m41cSaved))) {
      m41cSaved = 0xFF;
    } else {
      RestoreOk = FALSE;
    }
  }

  if (!CpUcpRestore ()) {                            // v4.1：先還原 UCP（開 OTG 時最後設的）
    RestoreOk = FALSE;
  }

  if (!CpRestoreRest ()) {                           // v1.9：acdrv_manual(0) 等（OTG 已先關）（v3.4 F2）
    RestoreOk = FALSE;
  }
  if (m135Changed && ((m135Saved & 0x20) != 0)) {
    if (EFI_ERROR (Otg135 (TRUE, TRUE, m135Saved))) {
      S         = EFI_DEVICE_ERROR;
      RestoreOk = FALSE;                              // v3.7 B11：0x135 bit5 沒還原 → 保留旗標，交給待重試路徑
    } else {
      m135Changed = FALSE;
    }
  } else {
    m135Changed = FALSE;
  }
  OvpPathRestore ();                                 // v1.3：GPIO93 還原
  mHold = 0;
  if (SpmiRd (OTG_EN, &V) && ((V & 1) == 0)) {
    mOtgOn = FALSE;                                  // v3.1：硬體確認 0x108 b0=0 才清旗標
    if (RestoreOk) {
      mOtgOffPending = FALSE;
      mRestoreTries  = 0;
      return S;
    }

    //
    // v3.4 F2：OTG 已關，但還原寫入沒有全部成功 → 保持待重試（監看器每拍重跑本段；寫入皆冪等）。
    //
    mRestoreTries++;
    if (mRestoreTries >= RESTORE_TRY_MAX) {
      Log (C_RED, "USB2 OTG off: restore incomplete after %u tries -> give up", mRestoreTries);
      mOtgOffPending = FALSE;
      mRestoreTries  = 0;                             // v3.7 B16：下一輪插拔重新給滿重試次數
      return EFI_DEVICE_ERROR;
    }

    if (!mOtgOffPending) {
      Log (C_YELLOW, "USB2 OTG off, restore incomplete -> retry");
    }

    mOtgOffPending = TRUE;
    return EFI_DEVICE_ERROR;
  }

  //
  // v3.1：關不掉或讀不到——保持 mOtgOn=TRUE 並標記待確認，監看器每拍重試（v3.0 以前會誤清成「已關」）。
  //
  if (!mOtgOffPending) {
    Log (C_RED, "USB2 OTG off NOT confirmed (108=%02x) -> retry", (UINT32)V);
  }

  mOtgOffPending = TRUE;
  return EFI_DEVICE_ERROR;
}

STATIC
VOID
TcpcNormalMode (
  VOID
  )
{
  UINT8  V;

  if (!SpmiRd (MT6379_BMCIO, &V)) {
    return;                                          // v2.2：讀不到就不動，也不把 0xEE 存成原值
  }

  if (V != 0x03) {
    if (m490Saved == 0xFF) {
      m490Saved = V;
    }

    SpmiWrite (MT6379_BMCIO, 0x03);
    gBS->Stall (2000);
  }
}

STATIC
EFI_STATUS
SpmiRmw (
  IN UINT16  Addr,
  IN UINT8   Mask,
  IN UINT8   Val
  )
{
  UINT8  V;

  if (!SpmiRd (Addr, &V)) {
    return EFI_DEVICE_ERROR;                         // v2.2：讀不到絕不寫
  }

  return SpmiWrite (Addr, (UINT8)((V & ~Mask) | (Val & Mask)));
}

//
// mt6379_tcpc_init 中無條件、常數的寫入（依廠商順序；略過：0x4B0 軟重置、0x4B3 bulk、0x1f58 子函式、
// 0x4D*/0x520 防水偵測等有條件區段）。
//
STATIC
VOID
TcpcVendorInit (
  VOID
  )
{
  UINT32  E0;

  if (mVendorInit) {
    return;                                          // 只做一次
  }

  E0 = mSpmiErr;
  SpmiWrite (0x4B1, 0x0A);
  SpmiWrite (0x4B2, 0x00);
  SpmiWrite (0x480, 0x74);
  SpmiWrite (0x481, 0x3A);
  SpmiWrite (0x482, 0x82);
  SpmiWrite (0x486, 0x36);
  SpmiWrite (0x4AC, 0x3C);
  SpmiWrite (0x48C, 0x51);
  SpmiWrite (0x4C8, 0xAA);
  SpmiRmw (0x4CA, 0x10, 0x10);
  SpmiRmw (0x006, 0x10, 0x10);
  SpmiRmw (TCPC_CONTROL, 0x40, 0x40);
  SpmiRmw (0x4BE, 0x40, 0x40);
  SpmiRmw (TCPC_PWR_CTRL, 0x08, 0x00);
  SpmiWrite (0x4BB, 0xD8);
  SpmiRmw (0x48F, 0x80, 0x80);
  SpmiRmw (0x48F, 0x0F, 0x08);
  SpmiRmw (0x48F, 0x20, 0x20);
  gBS->Stall (1000);
  mVendorInit = (BOOLEAN)(mSpmiErr == E0);          // v2.2：全部成功才算做過，否則下次重做
  if (!mVendorInit) {
    Log (C_YELLOW, "USB2 S5 vendor init: %u SPMI errors (retry later)", mSpmiErr - E0);
  }
}

STATIC
VOID
LogTcpcRegs (
  IN CONST CHAR8  *Tag
  )
{
  LogV (C_WHITE, "USB2 %a 490=%02x 491=%02x 006=%02x 419=%02x 41c=%02x 48f=%02x 4ca=%02x",
       Tag, Spmi8 (MT6379_BMCIO), Spmi8 (MT6379_491), Spmi8 (0x006), Spmi8 (TCPC_CONTROL),
       Spmi8 (TCPC_PWR_CTRL), Spmi8 (0x48F), Spmi8 (0x4CA));
}

//
// 固定 Rp 等對方 Rd。回傳最後的 CC_STATUS。
//
//
// v3.1：寫 TCPC ROLE_CONTROL 並讀回確認（寫入失敗或讀回不符＝角色沒改成功，呼叫端不得當成已切換）。
//
STATIC
BOOLEAN
TcpcSetRole (
  IN  UINT8  Role,
  OUT UINT8  *Readback
  )
{
  *Readback = 0xEE;
  if (EFI_ERROR (SpmiWrite (TCPC_ROLE, Role))) {
    return FALSE;
  }

  return (BOOLEAN)(SpmiRd (TCPC_ROLE, Readback) && (*Readback == Role));
}

STATIC
UINT8
TryFixedRp (
  IN  UINTN    Ms,
  OUT BOOLEAN  *Seen
  )
{
  UINT8  Cc;
  UINT8  R;
  UINTN  i;

  *Seen = FALSE;
  Cc    = 0xEE;
  R     = 0xEE;
  if (EFI_ERROR (SpmiWrite (TCPC_ROLE, ROLE_SOURCE)) || !SpmiRd (TCPC_ROLE, &R) || (R != ROLE_SOURCE)) {
    Log (C_RED, "USB2 S5 role write fail (41a=%02x) -> stay sink", (UINT32)R);   // v3.1：確認角色才算 source
    return Cc;
  }

  mSource = TRUE;
  for (i = 0; i <= Ms / 20; i++) {
    if (SpmiRd (TCPC_CC_STATUS, &Cc) && CcSeesRd (Cc)) {   // v2.2：讀不到（EE）絕不算看到 Rd
      *Seen = TRUE;
      return Cc;
    }

    gBS->Stall (20000);
  }

  return Cc;
}

//
// DRP＋LOOK4CONNECTION（mt6379_set_cc pull=4）。回傳 TRUE 且 *IsSource=TRUE 代表解析為我方 source 且看到 Rd。
//
STATIC
BOOLEAN
TryDrp (
  IN  UINTN    Ms,
  OUT BOOLEAN  *IsSource,
  OUT UINT8    *CcOut
  )
{
  UINT8    Cc;
  UINT8    R;
  UINTN    i;
  BOOLEAN  Valid;

  *IsSource = FALSE;
  if (!TcpcSetRole (ROLE_DRP, &R)) {                 // v3.1：角色沒寫進去就不送 LOOK4CONNECTION
    Log (C_RED, "USB2 S5C role DRP write fail (41a=%02x)", (UINT32)R);
    *CcOut = 0xEE;
    return FALSE;
  }

  SpmiRmw (MT6379_491, 0x02, 0x00);
  gBS->Stall (50);
  SpmiWrite (TCPC_COMMAND, CMD_LOOK4CONN);
  Cc    = 0xEE;
  Valid = FALSE;
  for (i = 0; i < Ms / 20; i++) {
    gBS->Stall (20000);
    Valid = SpmiRd (TCPC_CC_STATUS, &Cc);
    if (Valid && ((Cc & CC_L4C) == 0) && ((Cc & 0xF) != 0)) {
      break;
    }
  }

  *CcOut = Cc;
  if (!Valid || ((Cc & CC_L4C) != 0) || ((Cc & 0xF) == 0)) {
    return FALSE;                                    // 沒有連線結果
  }

  *IsSource = (BOOLEAN)(((Cc & CC_RESULT_RD) == 0) && CcSeesRd (Cc));
  return TRUE;
}

// ---------------------------------------------------------------------------
//  xHCI 連接埠狀態
// ---------------------------------------------------------------------------
STATIC
UINT32
PortsCcs (
  VOID
  )
{
  UINT32  Mask;
  UINT32  i;

  Mask = 0;
  for (i = 0; (i < mMaxPorts) && (i < 8); i++) {
    if ((Rd (mXhciOp + 0x400 + 0x10 * i) & PORTSC_CCS) != 0) {
      Mask |= 1u << i;
    }
  }

  return Mask;
}

STATIC
VOID
LogPorts (
  IN CONST CHAR8  *Tag
  )
{
  UINT32  P1;
  UINT32  P2;

  P1 = (mMaxPorts >= 1) ? Rd (mXhciOp + 0x400) : 0;
  P2 = (mMaxPorts >= 2) ? Rd (mXhciOp + 0x410) : 0;
  Log (((P1 | P2) & PORTSC_CCS) ? C_GREEN : C_WHITE, "USB2 %a PORTSC1=%08x PORTSC2=%08x", Tag, P1, P2);
}

// ---------------------------------------------------------------------------
//  v2.2 NXP eUSB2 中繼器 enable 腳（GPIO72；純 GPIO，不碰 i2c6）
// ---------------------------------------------------------------------------
STATIC
VOID
NxpPinState (
  OUT UINT32  *Mode,
  OUT UINT32  *Dir,
  OUT UINT32  *Dout,
  OUT UINT32  *Din
  )
{
  *Mode = (Rd (NXP_EN_MODE) >> NXP_EN_MODE_SHIFT) & 0xF;
  *Dir  = ((Rd (NXP_EN_DIR) & NXP_EN_BIT) != 0) ? 1 : 0;
  *Dout = ((Rd (NXP_EN_DOUT) & NXP_EN_BIT) != 0) ? 1 : 0;
  *Din  = ((Rd (NXP_EN_DIN) & NXP_EN_BIT) != 0) ? 1 : 0;
}

#if KLIMT_NXP_EN
STATIC
VOID
NxpEnable (
  VOID
  )
{
  UINT32  Mode;
  UINT32  Dir;
  UINT32  Dout;
  UINT32  Din;

  NxpPinState (&Mode, &Dir, &Dout, &Din);
  if (!mNxpSaved) {
    mNxpSaved = TRUE;
    mNxpMode  = Mode;
    mNxpDir   = Dir;
    mNxpDout  = Dout;
  }

  //
  // 廠商 eusb2_repeater_probe／init：pinctrl "disable"（GPIO72 func0 輸出低）→ udelay 10 → "enable"（輸出高）→
  // udelay 4000 →（之後讀 0x15/0x14 核對 CID 0x3222，需要 i2c6，本版不做）。
  //
  Wr (NXP_EN_DOUT + 8, NXP_EN_BIT);                  // DOUT 先清低（CLR）
  if (Mode != 0) {
    Wr (NXP_EN_MODE, Rd (NXP_EN_MODE) & ~(0xFu << NXP_EN_MODE_SHIFT));   // func0＝GPIO
  }

  Wr (NXP_EN_DIR + 4, NXP_EN_BIT);                   // 輸出（SET）→ 低：disable／重置
  gBS->Stall (10);
  Wr (NXP_EN_DOUT + 4, NXP_EN_BIT);                  // 高（SET）：enable
  gBS->Stall (4000);
  NxpPinState (&Mode, &Dir, &Dout, &Din);
  Log (((Mode == 0) && (Dir == 1) && (Dout == 1) && (Din == 1)) ? C_GREEN : C_YELLOW,
       "USB2 NXP en gpio72 %u/%u/%u -> md=%u dir=%u do=%u di=%u", mNxpMode, mNxpDir, mNxpDout,
       Mode, Dir, Dout, Din);
}
#endif

STATIC
VOID
NxpRestore (
  VOID
  )
{
  if (!mNxpSaved) {
    return;
  }

  Wr (NXP_EN_DOUT + (mNxpDout ? 4 : 8), NXP_EN_BIT);
  Wr (NXP_EN_DIR + (mNxpDir ? 4 : 8), NXP_EN_BIT);
  if (mNxpMode != 0) {
    Wr (NXP_EN_MODE, (Rd (NXP_EN_MODE) & ~(0xFu << NXP_EN_MODE_SHIFT)) | (mNxpMode << NXP_EN_MODE_SHIFT));
  }

  mNxpSaved = FALSE;
}

#if KLIMT_I2C6_NXP
//
// v2.3：經 i2c6 設定 NXP 中繼器（廠商 probe 讀 CID；set_mode(HOST) 寫 0x02[5:4]=01）。
// 前提：west 上游 cksys 開著（usb2l 實機 west ON）。第一次碰的位址前都先印一行，凍住就知道停在哪。
//
STATIC
VOID
NxpI2cSetup (
  VOID
  )
{
  KLIMT_I2C_DIAG  D;
  KLIMT_I2C_ERR   E;
  EFI_STATUS      S;
  UINT32          Cfg;
  UINT32          Fenc;
  UINT32          Sta;
  UINT32          Cid;
  UINT8           Hi;
  UINT8           Lo;
  UINT8           M;
  UINT8           N;
  UINT8           B[16];
  UINTN           i;

  if (!KlimtI2cUpstreamOn (&gKlimtI2c6, &Cfg, &Fenc)) {
    Log (C_YELLOW, "USB2 NXP skip: west clk off c0=%08x 274=%08x", Cfg, Fenc);
    return;
  }

  Log (C_WHITE, "USB2 I2C6 >> rd wrap_w STA 131B0E00");
  Sta = Rd (NXP_WRAPW_STA);
  Log (C_WHITE, "USB2 I2C6 wrap_w STA=%08x i2c6(b2)=%u >> prepare", Sta, (Sta >> 2) & 1u);
  ZeroMem (&D, sizeof (D));
  S = KlimtI2cPrepare (&gKlimtI2c6, &D);
  Log (EFI_ERROR (S) ? C_RED : C_WHITE, "USB2 I2C6 %r cg=%x en=%u pin=%02x tim=%04x div=%04x",
       S, D.CgSta, (UINT32)D.ClockEnabledByUs, D.PinMode & 0xFFu, D.Timing & 0xFFFFu, D.ClockDiv & 0xFFFFu);
  if (EFI_ERROR (S)) {
    return;
  }

  Log (C_WHITE, "USB2 I2C6 >> NXP CID @4F reg 15/14");
  Hi = 0;
  Lo = 0;
  S  = KlimtI2cReadReg8 (&gKlimtI2c6, NXP_ADDR, 0x15, &Hi);
  if (!EFI_ERROR (S)) {
    S = KlimtI2cReadReg8 (&gKlimtI2c6, NXP_ADDR, 0x14, &Lo);
  }

  if (EFI_ERROR (S)) {
    KlimtI2cGetLastError (&E);
    Log (C_RED, "USB2 NXP CID %r intr=%04x fifo=%04x dbg=%08x", S, E.IntrStat, E.FifoStat, E.DebugStat);
    return;
  }

  Cid = ((UINT32)Hi << 8) | Lo;
  Log ((Cid == NXP_CID) ? C_GREEN : C_RED, "USB2 NXP CID=%04x %a", Cid,
       (Cid == NXP_CID) ? "PTN3222 ok" : "unexpected -> no write");
  for (i = 0; i < 16; i++) {
    if (EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c6, NXP_ADDR, (UINT8)i, &B[i]))) {
      B[i] = 0xEE;
    }
  }

  Log (C_WHITE, "USB2 NXP 00:%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x",
       B[0], B[1], B[2], B[3], B[4], B[5], B[6], B[7], B[8], B[9], B[10], B[11], B[12], B[13], B[14], B[15]);
  if (Cid != NXP_CID) {
    return;
  }

  //
  // 廠商 eusb2_repeater_set_mode：讀 0x02、清 [5:4]，HOST(1) → |0x10、DEVICE(6) → |0x20，寫回。
  //
  if (EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c6, NXP_ADDR, 0x02, &M))) {
    Log (C_RED, "USB2 NXP mode read fail -> no write");
    return;
  }

  N = (UINT8)((M & ~0x30) | 0x10);
  S = EFI_SUCCESS;
  if (N != M) {
    S = KlimtI2cWriteReg8 (&gKlimtI2c6, NXP_ADDR, 0x02, N);
    if (!EFI_ERROR (S)) {
      mNxpModeSaved = TRUE;
      mNxpMode02    = M;
    }
  }

  if (EFI_ERROR (KlimtI2cReadReg8 (&gKlimtI2c6, NXP_ADDR, 0x02, &N))) {
    N = 0xEE;
  }

  Log ((((N & 0x30) == 0x10) && !EFI_ERROR (S)) ? C_GREEN : C_RED, "USB2 NXP mode 02 %02x -> %02x host %r",
       M, N, S);
}
#endif

// ---------------------------------------------------------------------------
//  v2.0 中繼器＋xHCI 埠唯讀探針（不改任何硬體狀態）
// ---------------------------------------------------------------------------
STATIC
VOID
PortscDecode (
  IN UINT32  N,
  IN UINT32  V
  )
{
  //
  // xHCI PORTSC 欄位（xHCI 1.1 §5.4.8）：CCS b0、PED b1、OCA b3、PR b4、PLS b5:8、PP b9、
  // Speed b10:13、PIC b14:15、LWS b16、CSC b17、PEC b18、WRC b19、OCC b20、PRC b21、PLC b22、CEC b23。
  //
  Log (C_WHITE, "USB2 PORT%u %08x CCS=%u PED=%u OCA=%u PR=%u PLS=%u PP=%u Spd=%u",
       N, V, V & 1u, (V >> 1) & 1u, (V >> 3) & 1u, (V >> 4) & 1u, (V >> 5) & 0xFu,
       (V >> 9) & 1u, (V >> 10) & 0xFu);
  if ((V & 0x00FE0000) != 0) {                     // v2.3：只有變化位時才印
    Log (C_WHITE, "USB2 PORT%u chg CSC=%u PEC=%u PRC=%u PLC=%u CEC=%u WRC=%u OCC=%u", N,
         (V >> 17) & 1u, (V >> 18) & 1u, (V >> 21) & 1u, (V >> 22) & 1u, (V >> 23) & 1u,
         (V >> 19) & 1u, (V >> 20) & 1u);
  }
}

//
// v2.3：MT6379 中繼器區塊傾印（只讀；e＝該行 SPMI 讀失敗數，e>0 時那些 EE 不是真值）
//
STATIC
VOID
M79Dump (
  IN UINT16  A
  )
{
  UINT8   B[16];
  UINTN   i;
  UINT32  E0;

  E0 = mSpmiErr;
  for (i = 0; i < 16; i++) {
    B[i] = Spmi8 ((UINT16)(A + i));
  }

  Log (C_WHITE, "USB2 M79R %03x:%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x e=%u",
       (UINT32)A, B[0], B[1], B[2], B[3], B[4], B[5], B[6], B[7],
       B[8], B[9], B[10], B[11], B[12], B[13], B[14], B[15], (UINT32)(mSpmiErr - E0));
}

STATIC
VOID
RptrProbe (
  VOID
  )
{
  UINT8   B[16];
  UINTN   i;
  UINT32  Cfg;
  UINT32  Cksta;
  UINT32  Fenc;
  UINT32  Md;
  UINT32  Mode;
  UINT32  Dir;
  UINT32  Dout;
  UINT32  Din;
  UINT32  E0;
  UINT8   Cr;

  //
  // (A) cksys I2C 上游時脈（只讀，開機必有電）。v2.2 更正解碼：gate(1=關) 在 0xC0 b7/b15/b23、FENC(1=輸出中)
  //     在 0x274 b19/b18/b17、CKSTA 忙碌在 0x1CC b18/b17/b16。絕不碰 wrap_w（0x131B0000）與 i2c6（0x13170000）。
  //
  Cfg   = Rd (CKSYS_BASE + CKSYS_I2C_CFG);
  Cksta = Rd (CKSYS_BASE + CKSYS_CKSTA);
  Fenc  = Rd (CKSYS_BASE + CKSYS_FENC_STA);
  Log (C_WHITE, "USB2 CKSYS c0=%08x 1cc=%08x 274=%08x", Cfg, Cksta, Fenc);
  LogV (C_WHITE, "USB2 CKSYS i2c sel P=%u E=%u W=%u off P=%u E=%u W=%u",
       Cfg & 7u, (Cfg >> 8) & 7u, (Cfg >> 16) & 7u, (Cfg >> 7) & 1u, (Cfg >> 15) & 1u, (Cfg >> 23) & 1u);
  LogV (C_WHITE, "USB2 CKSYS i2c fenc P=%u E=%u W=%u busy P=%u E=%u W=%u",
       (Fenc >> 19) & 1u, (Fenc >> 18) & 1u, (Fenc >> 17) & 1u,
       (Cksta >> 18) & 1u, (Cksta >> 17) & 1u, (Cksta >> 16) & 1u);
  Log ((((Cfg & BIT23) == 0) && ((Fenc & BIT17) != 0)) ? C_GREEN : C_YELLOW, "USB2 CKSYS west %a (east ref %a)",
       (((Cfg & BIT23) == 0) && ((Fenc & BIT17) != 0)) ? "ON" : "OFF",
       (((Cfg & BIT15) == 0) && ((Fenc & BIT18) != 0)) ? "ON" : "OFF");

  //
  // (A2) NXP 中繼器 enable 腳 GPIO72 與 i2c6 腳位 GPIO104/105 的交接狀態（GPIO 區塊，已實機驗證可安全讀）。
  //
  NxpPinState (&Mode, &Dir, &Dout, &Din);
  Md = Rd (I2C6_PIN_MODE);
  LogV (C_WHITE, "USB2 NXP en gpio72 md=%u dir=%u do=%u di=%u i2c6 md=%u/%u", Mode, Dir, Dout, Din,
       Md & 0xFu, (Md >> 4) & 0xFu);

  //
  // (B) MT6379 中繼器（SPMI SID 0xE，暫存器區塊 0xD00）——含 chip_rev。SPMI 存取安全。
  //
  E0 = mSpmiErr;
  for (i = 0; i < 16; i++) {
    B[i] = Spmi8 ((UINT16)(RPTR_MT6379_BASE + i));
  }

  Log (C_WHITE, "USB2 M79R D00:%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x",
       B[0], B[1], B[2], B[3], B[4], B[5], B[6], B[7],
       B[8], B[9], B[10], B[11], B[12], B[13], B[14], B[15]);
  for (i = 0; i < 16; i++) {
    B[i] = Spmi8 ((UINT16)(RPTR_MT6379_BASE + 0x10 + i));
  }

  Log (C_WHITE, "USB2 M79R D10:%02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x e=%u",
       B[0], B[1], B[2], B[3], B[4], B[5], B[6], B[7],
       B[8], B[9], B[10], B[11], B[12], B[13], B[14], B[15], mSpmiErr - E0);
  Cr = Spmi8 (0x000);                                // v2.3：MT6379 chip_rev（中繼器 power_on 以低 4 位分 A/B 路）
  Log (C_WHITE, "USB2 M79 chip_rev(000)=%02x rev=%u -> power_on path %a", Cr, Cr & 0xFu, ((Cr & 0xF) > 2) ? "B" : "A");
  M79Dump (0xD20);
  M79Dump (0xD30);
  M79Dump (0xD88);
  M79Dump (0xDA0);
}

STATIC
VOID
XhciPortProbe (
  VOID
  )
{
  STATIC BOOLEAN  Mapped = FALSE;
  UINT32          i;
  UINT32          Ofs;
  UINT32          D0;
  UINT32          D2;
  UINTN           n;

  //
  // v2.3：xHCI Supported Protocol 擴充能力（ID 2）——哪個埠號是 USB2、哪個是 USB3（只讀、只印一次）。
  //
  if (!Mapped) {
    Mapped = TRUE;
    Ofs    = (Rd (XHCI_BASE + 0x10) >> 16) << 2;
    for (n = 0; (n < 16) && (Ofs != 0) && (Ofs < 0x1000); n++) {
      D0 = Rd (XHCI_BASE + Ofs);
      if ((D0 & 0xFF) == 2) {
        D2 = Rd (XHCI_BASE + Ofs + 8);
        Log (C_WHITE, "USB2 XECP %03x usb%x.%02x ports %u-%u", Ofs, D0 >> 24, (D0 >> 16) & 0xFFu,
             D2 & 0xFFu, (D2 & 0xFFu) + ((D2 >> 8) & 0xFFu) - 1);
      }

      if (((D0 >> 8) & 0xFF) == 0) {
        break;
      }

      Ofs += ((D0 >> 8) & 0xFFu) << 2;
    }
  }

  //
  // (C) xHCI 埠狀態機——逐欄位拆解，看 CCS=0 時埠停在哪。
  //
  for (i = 0; (i < mMaxPorts) && (i < 2); i++) {
    PortscDecode (i + 1, Rd (mXhciOp + 0x400 + 0x10 * i));
  }
}

// ---------------------------------------------------------------------------
//  主流程
// ---------------------------------------------------------------------------
//
// v2.3 S0：xsphy U2 的 phy_init＋phy_power_on 核心＋set_mode(HOST)。
//   phy_init（mtk_phy_init @0x4110～0x413c）：ACR6 &= ~b23（BC1.1 SW_EN 關）、ACR0 |= b5（INTR_EN）。
//   phy_power_on（u2 分支 @0x4470～0x4604）逐指令照抄；[0xa8]／[0xa9]／LPM PLL／efuse／chirpK 等 DT 選配段不做。
//   set_mode(HOST)（@0x5448）：DTM1 FORCE_IDDIG=1、RG_IDDIG=0。
//
STATIC
VOID
XspRmw (
  IN UINT32  Ofs,
  IN UINT32  Clr,
  IN UINT32  Set
  )
{
  Wr (XSPHY_BASE + Ofs, (Rd (XSPHY_BASE + Ofs) & ~Clr) | Set);
}

STATIC
VOID
PhyU2PowerOn (
  VOID
  )
{
  Log (C_WHITE, "USB2 S0 PHY a0=%08x a6=%08x 320=%08x",
       Rd (XSPHY_BASE + XSP_ACR0), Rd (XSPHY_BASE + XSP_ACR6), Rd (XSPHY_BASE + XSP_R320));
  Log (C_WHITE, "USB2 S0 PHY 344=%08x 364=%08x d0=%08x d1=%08x",
       Rd (XSPHY_BASE + XSP_R344), Rd (XSPHY_BASE + XSP_R364), Rd (XSPHY_BASE + XSP_DTM0),
       Rd (XSPHY_BASE + XSP_DTM1));
  Log (C_WHITE, "USB2 S0 PHY 000=%08x 004=%08x 310=%08x 314=%08x",
       Rd (XSPHY_BASE + XSP_R000), Rd (XSPHY_BASE + XSP_R004), Rd (XSPHY_BASE + XSP_R310),
       Rd (XSPHY_BASE + XSP_R314));
  XspRmw (XSP_ACR6, BIT23, 0);                       // phy_init：BC1.1 SW_EN 關
  XspRmw (XSP_ACR0, 0, BIT5);                        // phy_init：INTR_EN
  XspRmw (XSP_R310, 0x700, 7u << 8);                 // phy_init／props_set：DT fs-cr=7 → 0x310[10:8]（v2.4）
  XspRmw (XSP_R344, 0, BIT5);                        // power_on：DT refclk-sel → 0x344 |= 0x20（v2.4）
  gBS->Stall (250);                                  //           udelay(250)（0x106256）
  XspRmw (XSP_DTM0, 0, BIT18);                       // power_on：FORCE_SUSPENDM
  XspRmw (XSP_DTM0, BIT3, 0);                        //           RG_SUSPENDM=0
  XspRmw (XSP_DTM0, 0, BIT3);                        //           RG_SUSPENDM=1
  gBS->Stall (30);                                   //           udelay(30)（__const_udelay 0x1F752）
  XspRmw (XSP_DTM0, BIT18, 0);
  XspRmw (XSP_DTM0, BIT3, 0);
  XspRmw (XSP_DTM0, BIT26, 0);                       //           FORCE_UART_EN 關
  XspRmw (XSP_DTM1, BIT16, 0);                       //           RG_UART_EN 關
  XspRmw (XSP_R320, 0x300, 0);
  XspRmw (XSP_DTM0, BIT18, 0);
  XspRmw (XSP_DTM0, ~0xFF41C30Bu, 0);                //           放掉 DTM0 全部強制位與其 RG 值
  XspRmw (XSP_ACR6, BIT23, 0);
  XspRmw (XSP_ACR6, 0, BIT20);                       //           OTG_VBUSCMP_EN
  XspRmw (XSP_DTM1, 0x30, 0x24);                     //           RG_VBUSVALID=1、RG_AVALID=1、RG_SESSEND=0
  XspRmw (XSP_ACR0, 0x07000000, 0);
  XspRmw (XSP_ACR6, ~0x3DFFFFFFu, 0);                //           清 b25/b30/b31
  XspRmw (XSP_ACR6, 0, BIT30);
  gBS->Stall (800);                                  //           udelay(800)（0x346DE0）
  XspRmw (XSP_R364, 0xC0000, 0x40000);               // v2.4：u2_phy_lpm_pll_set（DT lpm-parameter，無 hwpll-mode）
  XspRmw (XSP_R004, 0, BIT16);
  XspRmw (XSP_R000, 0xFFFFFF00u, 0x1E1E1900u);       //           [15:8]=0x19、[23:16]=0x1E、[31:24]=0x1E
  XspRmw (XSP_DTM1, BIT1, BIT9);                     // set_mode(HOST)
  Log (C_GREEN, "USB2 S0 PHY on 000=%08x 310=%08x 364=%08x d1=%08x",
       Rd (XSPHY_BASE + XSP_R000), Rd (XSPHY_BASE + XSP_R310), Rd (XSPHY_BASE + XSP_R364), Rd (XSPHY_BASE + XSP_DTM1));
  LogV (C_GREEN, "USB2 S0 PHY on a0=%08x a6=%08x d0=%08x d1=%08x",
       Rd (XSPHY_BASE + XSP_ACR0), Rd (XSPHY_BASE + XSP_ACR6), Rd (XSPHY_BASE + XSP_DTM0),
       Rd (XSPHY_BASE + XSP_DTM1));
}

//
// v2.4：由 xECP Supported Protocol 找第一個主版本＝Major 的埠號（1 起算；找不到回 0）。
//
#if KLIMT_USB_PORT_RESET
//
// v2.4 S8：對 USB2 埠做一次 port reset（xHCI PORTSC.PR）。不寫 PED（寫 1 會停用埠）；結束後清 CSC/PEC/PRC（RW1C）。
//
STATIC
VOID
PortResetProbe (
  VOID
  )
{
  UINTN   A;
  UINT32  V;
  UINTN   i;

  if ((mU2Port == 0) || (mU2Port > mMaxPorts)) {
    return;
  }

  A = mXhciOp + 0x400 + 0x10 * (mU2Port - 1);
  V = Rd (A);
  if ((V & PORTSC_CCS) == 0) {
    Log (C_YELLOW, "USB2 S8 skip PR: port%u CCS=0 (%08x)", mU2Port, V);
    return;
  }

  Wr (A, (V & PORTSC_KEEP) | BIT4);
  for (i = 0; i < 200; i++) {
    gBS->Stall (1000);
    V = Rd (A);
    if (((V & BIT21) != 0) && ((V & BIT4) == 0)) {
      break;
    }
  }

  Log (((V & BIT1) != 0) ? C_GREEN : C_RED, "USB2 S8 PR port%u %08x PED=%u Spd=%u PLS=%u PRC=%u t=%u",
       mU2Port, V, (V >> 1) & 1u, (V >> 10) & 0xFu, (V >> 5) & 0xFu, (V >> 21) & 1u, (UINT32)i);
  Wr (A, (V & PORTSC_KEEP) | (V & (BIT17 | BIT18 | BIT21)));   // 清 CSC/PEC/PRC
}
#endif

STATIC
UINT32
XhciProtoPort (
  IN UINT32  Major
  )
{
  UINT32  Ofs;
  UINT32  D0;
  UINTN   n;

  Ofs = (Rd (XHCI_BASE + 0x10) >> 16) << 2;
  for (n = 0; (n < 16) && (Ofs != 0) && (Ofs < 0x1000); n++) {
    D0 = Rd (XHCI_BASE + Ofs);
    if (((D0 & 0xFF) == 2) && ((D0 >> 24) == Major)) {
      return Rd (XHCI_BASE + Ofs + 8) & 0xFF;
    }

    if (((D0 >> 8) & 0xFF) == 0) {
      break;
    }

    Ofs += ((D0 >> 8) & 0xFFu) << 2;
  }

  return 0;
}

STATIC
BOOLEAN
Wait32 (
  IN UINTN   Addr,
  IN UINT32  Mask,
  IN UINT32  Want,
  IN UINTN   Ms
  )
{
  UINTN  i;

  for (i = 0; i < Ms * 10; i++) {
    if ((Rd (Addr) & Mask) == Want) {
      return TRUE;
    }

    gBS->Stall (100);
  }

  return (BOOLEAN)((Rd (Addr) & Mask) == Want);
}

STATIC
BOOLEAN
HostBringup (
  VOID
  )
{
  UINT32  P0;
  UINT32  DpPhy;
  UINT32  V90;
  UINT32  CB0;
  UINT32  Cap;
  UINT32  Hcs1;
  UINT32  Hcc1;
  UINT32  V;
  UINT32  i;

  //
  // 前置條件（任何一項不符就完全不寫）
  //
  P0    = Rd (SPM_BASE + SPM_SSUSB_P0);
  DpPhy = Rd (SPM_BASE + SPM_SSUSB_DPPHY_P0);
  V90   = Rd (VLP_CKSYS + 0x90);
  CB0   = Rd (CKSYS + 0xB0);
  LogV (C_WHITE, "USB2 PRE spm %08x/%08x clk 90=%08x b0=%08x", P0, DpPhy, V90, CB0);
  if (!PWR_ON (P0) || !PWR_ON (DpPhy)) {
    Log (C_RED, "USB2 STOP: usb0 power domain off (no writes done)");
    return FALSE;
  }

  if (((V90 & (BIT15 | BIT23)) != 0) || ((CB0 & BIT31) != 0)) {
    Log (C_RED, "USB2 STOP: usb clock gated (no writes done)");
    return FALSE;
  }

  if (((Rd (VLP_CKSYS + 0x3A0) & (BIT30 | BIT29)) != (BIT30 | BIT29)) || ((Rd (CKSYS + 0x274) & BIT20) == 0)) {
    Log (C_YELLOW, "USB2 PRE warn: FENC vlp3a0=%08x ck274=%08x (continue)",   // v2.4：只警告
         Rd (VLP_CKSYS + 0x3A0), Rd (CKSYS + 0x274));
  }

  //
  // S1 IPPC
  //
  LogV (C_WHITE, "USB2 S1 IPPC before C0=%08x C1=%08x C2=%08x U2=%08x",
       Rd (IPPC_BASE + IPPC_CTRL0), Rd (IPPC_BASE + IPPC_CTRL1), Rd (IPPC_BASE + IPPC_CTRL2),
       Rd (IPPC_BASE + IPPC_U2_CTRL0));
#if KLIMT_NXP_EN
  NxpEnable ();                                      // v2.3：repeater init（GPIO72 脈衝）先於 phy_power_on
#endif
#if KLIMT_I2C6_NXP
  NxpI2cSetup ();                                    // v2.3：CID＋0x02 主機模式（west 上游沒開就跳過）
#endif
  PhyU2PowerOn ();                                   // v2.3 S0：phy_init＋power_on＋set_mode(HOST)，先於 ip_sw_reset
  Wr (IPPC_BASE + IPPC_CTRL0, Rd (IPPC_BASE + IPPC_CTRL0) | BIT0);
  gBS->Stall (10);
  Wr (IPPC_BASE + IPPC_CTRL0, Rd (IPPC_BASE + IPPC_CTRL0) & ~BIT0);
  Wr (IPPC_BASE + IPPC_CTRL2, Rd (IPPC_BASE + IPPC_CTRL2) | BIT0);
  Wr (IPPC_BASE + IPPC_CTRL1, Rd (IPPC_BASE + IPPC_CTRL1) & ~BIT0);
  V = (Rd (IPPC_BASE + IPPC_U2_CTRL0) & ~0x7u) | 0x204;
  V = (V & ~0x1800u) | 0x800;
  Wr (IPPC_BASE + IPPC_U2_CTRL0, V);
  if (!Wait32 (IPPC_BASE + IPPC_STS1, STS1_HOST_READY, STS1_HOST_READY, 100) ||
      !Wait32 (IPPC_BASE + IPPC_STS2, BIT0, BIT0, 100))
  {
    Log (C_RED, "USB2 S1 FAIL STS1=%08x STS2=%08x (clocks/reset)",
         Rd (IPPC_BASE + IPPC_STS1), Rd (IPPC_BASE + IPPC_STS2));
    return FALSE;
  }

  Log (C_GREEN, "USB2 S1 IPPC host ok STS1=%08x STS2=%08x U2=%08x",
       Rd (IPPC_BASE + IPPC_STS1), Rd (IPPC_BASE + IPPC_STS2), Rd (IPPC_BASE + IPPC_U2_CTRL0));
  //
  // v2.4：ssusb_host_enable 尾段——DT utmi-width＝16 → SYS_CK_CTRL |= 0x8；U2 埠數＝2 → 再 |= 0x10。
  //
  V = Rd (IPPC_BASE + IPPC_SYS_CK_CTRL);
  Wr (IPPC_BASE + IPPC_SYS_CK_CTRL, V | 0x8u | ((((Rd (IPPC_BASE + IPPC_XHCI_CAP) >> 8) & 0xFF) == 2) ? 0x10u : 0));
  Log (C_WHITE, "USB2 S1 utmi16 9c %08x -> %08x cap=%08x", V, Rd (IPPC_BASE + IPPC_SYS_CK_CTRL),
       Rd (IPPC_BASE + IPPC_XHCI_CAP));

  //
  // S2 xHCI
  //
  Cap  = Rd (XHCI_BASE + 0x00);
  Hcs1 = Rd (XHCI_BASE + 0x04);
  Hcc1 = Rd (XHCI_BASE + 0x10);
  LogV (C_WHITE, "USB2 S2 xHCI CAPLEN=%02x VER=%04x HCS1=%08x HCC1=%08x", Cap & 0xFF, Cap >> 16, Hcs1, Hcc1);
  if (((Cap & 0xFF) < 0x20) || ((Cap >> 16) < 0x0096) || ((Cap >> 16) > 0x0200)) {
    Log (C_RED, "USB2 S2 FAIL: capability looks wrong");
    return FALSE;
  }

  mXhciOp   = XHCI_BASE + (Cap & 0xFF);
  mMaxPorts = Hcs1 >> 24;
  if ((Rd (mXhciOp + 0x04) & USBSTS_HCH) == 0) {
    Wr (mXhciOp + 0x00, Rd (mXhciOp + 0x00) & ~USBCMD_RS);
    if (!Wait32 (mXhciOp + 0x04, USBSTS_HCH, USBSTS_HCH, 20)) {
      Log (C_RED, "USB2 S2 FAIL: no halt CMD=%08x STS=%08x (no HCRST)", Rd (mXhciOp), Rd (mXhciOp + 0x04));
      return FALSE;                                  // v2.2：xHCI 規範——HCH=1 之前不得 HCRST
    }
  }

  Wr (mXhciOp + 0x00, Rd (mXhciOp + 0x00) | USBCMD_HCRST);
  if (!Wait32 (mXhciOp + 0x00, USBCMD_HCRST, 0, 1000) || !Wait32 (mXhciOp + 0x04, USBSTS_CNR, 0, 1000)) {
    Log (C_RED, "USB2 S2 FAIL HCRST CMD=%08x STS=%08x", Rd (mXhciOp), Rd (mXhciOp + 0x04));
    return FALSE;
  }

  if ((Hcc1 & BIT3) != 0) {                          // PPC：連接埠電源受控 → 打開
    for (i = 0; (i < mMaxPorts) && (i < 8); i++) {
      V = Rd (mXhciOp + 0x400 + 0x10 * i);
      if ((V & PORTSC_PP) == 0) {
        Wr (mXhciOp + 0x400 + 0x10 * i, (V & PORTSC_KEEP) | PORTSC_PP);
      }
    }
  }

  Log (C_GREEN, "USB2 S2 HCRST ok ports=%u STS=%08x", mMaxPorts, Rd (mXhciOp + 0x04));
  LogPorts ("S2");
  mU2Port = XhciProtoPort (2);                       // v2.4：實機＝2（xECP 520 usb2.00 ports 2-2）
  if ((mU2Port == 0) || (mU2Port > mMaxPorts)) {
    Log (C_YELLOW, "USB2 S2 no USB2 port in xECP (%u) -> use 1", mU2Port);
    mU2Port = 1;
  }
  mLastCcs = PortsCcs ();

  //
  // S3 xsphy U2 主機
  //
  V = Rd (XSPHY_DTM1);
  Wr (XSPHY_DTM1, (V & ~0x2u) | 0x200);
  LogV (C_GREEN, "USB2 S3 PHY DTM1 %08x -> %08x", V, Rd (XSPHY_DTM1));

  //
  // S4 中繼器（只印）
  //
  LogV (C_WHITE, "USB2 S4 RPTR d10=%02x d18=%02x d1b=%02x d88=%02x (kept)",
       Spmi8 (RPTR_BASE + 0x10), Spmi8 (RPTR_BASE + 0x18), Spmi8 (RPTR_BASE + 0x1B), Spmi8 (RPTR_BASE + 0x88));
  return TRUE;
}

STATIC
VOID
TypeCStart (
  VOID
  )
{
  UINT8       Cc;
  UINT8       Pw;
  BOOLEAN     Seen;
  EFI_STATUS  Status;

  Cc = 0xEE;
  Pw = 0xEE;
  if (!SpmiRd (TCPC_CC_STATUS, &Cc) || !SpmiRd (TCPC_PWR_STATUS, &Pw)) {
    Log (C_RED, "USB2 S5 STOP: SPMI read fail cc=%02x pwr=%02x (no OTG)", Cc, Pw);
    return;                                          // v2.2：看不清 CC／VBUS 就絕不當 source
  }

  Log (C_WHITE, "USB2 S5 TCPC role=%02x cc=%02x pwr=%02x", Spmi8 (TCPC_ROLE), Cc, Pw);
  if ((Pw & PWR_VBUS_PRESENT) != 0) {
    UINT8  P;

    if (SpmiRd (TCPC_PWR_CTRL, &P)) {                // 校正：以同一方法量外部 VBUS（應約 5000 mV）
      (VOID)SpmiWrite (TCPC_PWR_CTRL, (UINT8)(P & ~PCTL_VMON_DIS));
      gBS->Stall (30000);
      Log (C_YELLOW, "USB2 S5 external VBUS=%umV (monitor check) -> stay sink", VbusMv ());
      (VOID)SpmiWrite (TCPC_PWR_CTRL, P);
    } else {
      Log (C_YELLOW, "USB2 S5 external VBUS present -> stay sink");
    }

    return;
  }

  //
  // 嘗試 A：離開低功耗 → 固定 Rp
  //
  LogTcpcRegs ("S5 pre");
  LogV (C_WHITE, "USB2 S5 devcap1=%02x%02x devcap2=%02x%02x stdout=%02x",
       Spmi8 (0x425), Spmi8 (0x424), Spmi8 (0x427), Spmi8 (0x426), Spmi8 (0x428));
  Cc = 0;                                            // v1.2：嘗試 A（只離開 LPM）實機無效，直接從 B 開始
  {
    //
    // 嘗試 B：廠商無條件初始化 → 固定 Rp
    //
    TcpcVendorInit ();
    TcpcNormalMode ();
    SpmiRmw (MT6379_491, 0x02, 0x00);                // 廠商 DRP 路徑在偵測前會清此位
    Cc = TryFixedRp (800, &Seen);
    LogTcpcRegs ("S5B post");
    Log (Seen ? C_GREEN : C_WHITE, "USB2 S5B vendor init role=%02x cc=%02x %a",
         Spmi8 (TCPC_ROLE), Cc, Seen ? "Rd seen" : "-");
    if (Seen) {
      mMethod = 'B';
    } else {
      //
      // 嘗試 C：DRP＋LOOK4CONNECTION
      //
      BOOLEAN  Resolved;
      BOOLEAN  IsSrc;

      Resolved = TryDrp (1500, &IsSrc, &Cc);
      Log ((Resolved && IsSrc) ? C_GREEN : C_WHITE, "USB2 S5C DRP cc=%02x %a", Cc,
           !Resolved ? "no connection" : (IsSrc ? "we are source, Rd seen" : "we are SINK -> no OTG"));
      if (Resolved && !IsSrc) {
        SpmiWrite (TCPC_ROLE, ROLE_SINK);
        mSource = FALSE;
        return;
      }

      //
      // 走到 C 代表固定 Rp 偵測不到 → 不鎖定成固定 Rp，保持 DRP 解析結果（TCPC 解析後停止輪替並維持，
      // 直到再下 LOOK4CONNECTION）；沒連線時也讓它繼續 DRP 找連線，供監看器熱插拔。
      //
      mUseDrp = TRUE;
      if (Resolved && IsSrc) {
        mMethod = 'C';
      }
    }
  }

  Log ((mMethod != '-') ? C_GREEN : C_YELLOW, "USB2 S5 method=%c role=%02x cc=%02x -> %a",
       mMethod, Spmi8 (TCPC_ROLE), Cc, (mMethod != '-') ? "sink attached (Rd)" : "nothing attached");
  if (mMethod == '-') {
    return;
  }

  //
  // S6 OTG
  //
  Status = OtgSet (TRUE);
  if (Status == EFI_NOT_READY) {
    Log (C_YELLOW, "USB2 S6 HOLD 60s: measure hub USB-A pin1(+) pin4(-)");
    return;
  }

  if (EFI_ERROR (Status)) {
    Log (C_RED, "USB2 S6 OTG FAIL: no VBUS (OTG turned off again)");
    return;
  }

  Pw = Spmi8 (TCPC_PWR_STATUS);
  Log (C_GREEN, "USB2 S6 OTG on 108=%02x 114=%02x pwr=%02x vbus=%umV", Spmi8 (OTG_EN), Spmi8 (CHG_CTRL_114),
       Pw, VbusMv ());

  if (!KLIMT_USB_VBUS_TEST) {
    CpUcpDisable ();                                 // v4.1 U1：VBUS 已確認 → 關 UCP（測試模式保留原狀，由 B 段才關）
  }

  //
  // S7 供電後看連接埠
  //
  if (mHostReady) {
    gBS->Stall (300000);
    LogPorts ("S7");
    XhciPortProbe ();                                // v2.2：供電後逐欄位再看一次
#if KLIMT_USB_PORT_RESET
    if (!mHandedOver) {
      PortResetProbe ();                             // v2.4 S8（v3.2：已交給 XhciDxe 時由它做 port reset）
    } else {
      Log (C_WHITE, "USB2 S8 skip: XhciDxe owns port%u", mU2Port);
    }
#endif
    mLastCcs = PortsCcs ();
  }
}

#if KLIMT_USB_VBUS_TEST
//
// v4.3 修法驗證測試（vb3，純 UEFI）。每 1 s 一拍。
//
// vb2 實機結論（2026-10-21）：靜默 90 s VBUS 不掉；XhciDxe 重初始化（HCRST→ring→RS=1）後，**已插著且處於暫停**
// 的隨身碟不再被偵測，之後連切 OTG_EN、完整 OTG 重開（等於拔插）都救不回 ⇒ 重置發生時裝置正連著，USB2 路徑
// （推定 eUSB2 中繼器卡在暫停態）就壞了。開機時 HCRST 發生在「沒有裝置」時，之後才開 VBUS，所以正常。
// vb3 驗證修法：交接時先切 VBUS（裝置離線）→ 讓「Windows」在無裝置下重置控制器 → 之後才恢復 VBUS。
//   W1（6 拍）：先切 VBUS，閘門優先用 GPIO93（SC858x OVP 開關，DOUT 拉高＝斷；cpu3 一次 MMIO 就能做），
//               切不斷才改用 OTG_EN（0x108 b0，SPMI）；接著 halt xHCI（模擬 EBS）。
//   W2（4 拍）：無裝置下 XhciDxe Disconnect＋Connect（＝Windows USBXHCI 接手）。
//   W3（≤12 拍）：恢復 VBUS → 等 CCS＋UsbIo。YES＝修法成立。
//   G1（≤10 拍，W3 失敗才跑）：重置中繼器（NxpEnable GPIO72 脈衝＋NxpI2cSetup）→ 切一次 VBUS。
//   G2（≤10 拍，G1 失敗才跑）：重跑 PHY（PhyU2PowerOn＋DTM1 強制主機）→ 切一次 VBUS。
// 結束後每 15 s 重印總結。
//
#define VT_GATE_NONE  0
#define VT_GATE_GPIO  1
#define VT_GATE_OTGEN 2

typedef struct {
  UINT8   Pw;
  UINT32  Tm;
  UINT32  Vb;
  UINT32  Vu;
  UINT32  Ps;
} VT_SAMPLE;

STATIC UINTN      mVtGate      = VT_GATE_NONE;
STATIC UINTN      mVtRepeat    = 0;
STATIC EFI_STATUS mVtDisc      = EFI_NOT_STARTED;
STATIC EFI_STATUS mVtConn      = EFI_NOT_STARTED;
STATIC CHAR8      mVtSumW1[96] = "W1: not run";
STATIC CHAR8      mVtSumW3[96] = "W3: not run";
STATIC CHAR8      mVtSumG1[96] = "G1: not run";
STATIC CHAR8      mVtSumG2[96] = "G2: not run";

STATIC
UINT32
VtPs (
  VOID
  )
{
  return ((mU2Port >= 1) && mHostReady) ? Rd (mXhciOp + 0x400 + 0x10 * (mU2Port - 1)) : 0;
}

STATIC
VOID
VtSample (
  OUT VT_SAMPLE  *S
  )
{
  S->Pw = 0xEE;
  (VOID)SpmiRd (TCPC_PWR_STATUS, &S->Pw);
  S->Tm = VbusMv ();
  S->Vb = mCpOk ? CpAdcMv (CP_REG_VBUS_ADC) : 0xFFFF;
  S->Vu = mCpOk ? CpAdcMv (CP_REG_VUSB_ADC) : 0xFFFF;
  S->Ps = VtPs ();
}

//
// 接頭側是否有電：TCPC VBUS_PRESENT 或 SC858x VUSB ADC（0x1B）≥ 4 V。
//
STATIC
BOOLEAN
VtHasVbus (
  IN CONST VT_SAMPLE  *S
  )
{
  return (BOOLEAN)(((S->Pw != 0xEE) && ((S->Pw & PWR_VBUS_PRESENT) != 0)) || ((S->Vu >= 4000) && (S->Vu < 20000)));
}

STATIC
VOID
VtLog (
  IN UINT32           Color,
  IN CONST CHAR8      *Tag,
  IN CONST VT_SAMPLE  *S
  )
{
  Log (Color, "USB2 VT3%a t=%u pwr=%02x vb=%u vu=%u ps=%08x g93=%u 108=%02x", Tag, (UINT32)mVtTick, S->Pw, S->Vb,
       S->Vu, S->Ps, (Rd (OVP_DOUT) & OVP_BIT) ? 1 : 0, Spmi8 (OTG_EN));
}

STATIC
UINTN
VtUsbIoCount (
  VOID
  )
{
  EFI_HANDLE  *H;
  UINTN       N;

  H = NULL;
  N = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiUsbIoProtocolGuid, NULL, &N, &H))) {
    return 0;
  }

  if (H != NULL) {
    gBS->FreePool (H);
  }

  return N;
}

STATIC
VOID
VtStopOthers (
  VOID
  )
{
  if (mMonEvent != NULL) {
    gBS->SetTimer (mMonEvent, TimerCancel, 0);
  }

#if KLIMT_USB_XHCI_ENUM
  if (mEnumEvent != NULL) {
    gBS->SetTimer (mEnumEvent, TimerCancel, 0);
  }
#endif
}

//
// 閘門：Cut=TRUE 切 VBUS，FALSE 恢復。GPIO93：DOUT SET（+4）＝高＝OVP 開關斷；CLR（+8）＝低＝通。
//
STATIC
VOID
VtGateSet (
  IN UINTN    Gate,
  IN BOOLEAN  Cut
  )
{
  if (Gate == VT_GATE_GPIO) {
    Wr (OVP_DOUT + (Cut ? 4 : 8), OVP_BIT);
  } else if (Gate == VT_GATE_OTGEN) {
    (VOID)SpmiRmw (OTG_EN, BIT0, Cut ? 0x00 : BIT0);
  }
}

STATIC
VOID
VtGateCycle (
  VOID
  )
{
  VtGateSet (mVtGate, TRUE);
  gBS->Stall (800000);
  VtGateSet (mVtGate, FALSE);
}

STATIC
BOOLEAN
VtStickBack (
  OUT UINT32  *Ps,
  OUT UINTN   *Nio
  )
{
  *Ps  = VtPs ();
  *Nio = VtUsbIoCount ();
  return (BOOLEAN)(((*Ps & PORTSC_CCS) != 0) && (*Nio >= 1));
}

STATIC
VOID
VtPrintSummary (
  VOID
  )
{
  Log (C_CYAN, "USB2 VT3 ===== SUMMARY #%u (photo this) =====", (UINT32)(mVtRepeat + 1));
  Log (C_WHITE, "USB2 VT3 %a", mVtSumW1);
  Log (C_WHITE, "USB2 VT3 %a", mVtSumW3);
  Log (C_WHITE, "USB2 VT3 %a", mVtSumG1);
  Log (C_WHITE, "USB2 VT3 %a", mVtSumG2);
}

STATIC
VOID
VtFinish (
  VOID
  )
{
  mVtStage  = 9;
  mVtTick   = 0;
  mVtRepeat = 0;
  VtPrintSummary ();
  if (mVtEvent != NULL) {
    gBS->SetTimer (mVtEvent, TimerPeriodic, 15ULL * 1000 * 1000 * 10);
  }
}

STATIC
VOID
EFIAPI
OnVbusTest (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  VT_SAMPLE  Sm;
  VT_SAMPLE  B0;
  UINT32     Ps;
  UINTN      Nio;
  UINT32     V;

  if (KlimtQuietNow ()) {
    return;
  }

  if ((mVtStage == 1) && (mVtTick == 0) && (mVtEvent != NULL)) {
    gBS->SetTimer (mVtEvent, TimerPeriodic, 10ULL * 1000 * 1000);
  }

  mVtTick++;

  //
  // W1：先切 VBUS，再 halt
  //
  if (mVtStage == 1) {
    if (mVtTick == 1) {
      VtStopOthers ();
      VtSample (&B0);
      VtLog (C_WHITE, "w1-base", &B0);
      if (!mOtgOn || ((B0.Ps & PORTSC_CCS) == 0) || !VtHasVbus (&B0)) {
        AsciiSPrint (mVtSumW1, sizeof (mVtSumW1), "W1: ABORT at start otg=%u ccs=%u vu=%u - plug stick+adapter",
                     (UINT32)mOtgOn, (UINT32)(B0.Ps & PORTSC_CCS), B0.Vu);
        VtFinish ();
        return;
      }

      VtGateSet (VT_GATE_GPIO, TRUE);                 // 試 GPIO93
      gBS->Stall (500000);
      VtSample (&Sm);
      VtLog (C_WHITE, "w1-g93", &Sm);
      if (!VtHasVbus (&Sm)) {
        mVtGate = VT_GATE_GPIO;
      } else {
        VtGateSet (VT_GATE_GPIO, FALSE);              // GPIO93 切不斷 → 還原，改 OTG_EN
        VtGateSet (VT_GATE_OTGEN, TRUE);
        gBS->Stall (500000);
        VtSample (&Sm);
        VtLog (C_WHITE, "w1-otgen", &Sm);
        if (!VtHasVbus (&Sm)) {
          mVtGate = VT_GATE_OTGEN;
        } else {
          VtGateSet (VT_GATE_OTGEN, FALSE);
          AsciiSPrint (mVtSumW1, sizeof (mVtSumW1), "W1: NO GATE cuts VBUS (g93 & otg_en both fail) vu=%u", Sm.Vu);
          VtFinish ();
          return;
        }
      }

      if (mHostReady && ((Rd (mXhciOp + 0x04) & USBSTS_HCH) == 0)) {   // 模擬 EBS：XhciDxe halt
        Wr (mXhciOp + 0x00, Rd (mXhciOp + 0x00) & ~USBCMD_RS);
        (VOID)Wait32 (mXhciOp + 0x04, USBSTS_HCH, USBSTS_HCH, 50);
      }

      AsciiSPrint (mVtSumW1, sizeof (mVtSumW1), "W1: gate=%a cuts VBUS (vu %u->%u), xHCI halted",
                   (mVtGate == VT_GATE_GPIO) ? "GPIO93" : "OTG_EN", B0.Vu, Sm.Vu);
      Log (C_CYAN, "USB2 VT3 %a", mVtSumW1);
      return;
    }

    if (mVtTick >= 6) {
      Log (C_WHITE, "USB2 VT3 w1 detached ps=%08x (expect ccs=0)", VtPs ());
      mVtStage = 2;
      mVtTick  = 0;
    }

    return;
  }

  //
  // W2：無裝置下讓 XhciDxe 重初始化（＝Windows 接手）
  //
  if (mVtStage == 2) {
    if (mVtTick == 1) {
#if KLIMT_USB_XHCI_ENUM
      Log (C_CYAN, "USB2 VT3 W2: XhciDxe disconnect+connect with NO device (Windows takeover)");
      mVtDisc = (mXhciHandle != NULL) ? gBS->DisconnectController (mXhciHandle, NULL, NULL) : EFI_NOT_FOUND;
      gBS->Stall (200000);
      mVtConn = (mXhciHandle != NULL) ? gBS->ConnectController (mXhciHandle, NULL, NULL, TRUE) : EFI_NOT_FOUND;
      Log (EFI_ERROR (mVtConn) ? C_RED : C_WHITE, "USB2 VT3 W2 disc=%r conn=%r cmd=%08x ps=%08x", mVtDisc, mVtConn,
           Rd (mXhciOp + 0x00), VtPs ());
#endif
      return;
    }

    if (mVtTick >= 4) {
      mVtStage = 3;
      mVtTick  = 0;
    }

    return;
  }

  //
  // W3：恢復 VBUS → 看隨身碟回不回來
  //
  if (mVtStage == 3) {
    if (mVtTick == 1) {
      VtGateSet (mVtGate, FALSE);
      gBS->Stall (300000);
      VtSample (&Sm);
      VtLog (C_CYAN, "w3-ungate", &Sm);
      return;
    }

    if (VtStickBack (&Ps, &Nio)) {
      Log (C_GREEN, "USB2 VT3 W3: STICK ENUMERATED at %us ps=%08x usbio=%u", (UINT32)(mVtTick - 1), Ps, (UINT32)Nio);
      AsciiSPrint (mVtSumW3, sizeof (mVtSumW3), "W3: FIX WORKS - enumerated %us after ungate (disc=%r conn=%r)",
                   (UINT32)(mVtTick - 1), mVtDisc, mVtConn);
      VtFinish ();
      return;
    }

    if (mVtTick > 12) {
      AsciiSPrint (mVtSumW3, sizeof (mVtSumW3), "W3: NO ps=%08x io=%u disc=%r conn=%r", Ps, (UINT32)Nio, mVtDisc,
                   mVtConn);
      Log (C_RED, "USB2 VT3 %a", mVtSumW3);
      mVtStage = 4;
      mVtTick  = 0;
    }

    return;
  }

  //
  // G1：重置中繼器後再切一次 VBUS
  //
  if (mVtStage == 4) {
    if (mVtTick == 1) {
      Log (C_CYAN, "USB2 VT3 G1: repeater reset (GPIO72 pulse + I2C host mode) + VBUS cycle");
      NxpEnable ();
      NxpI2cSetup ();
      VtGateCycle ();
      VtSample (&Sm);
      VtLog (C_WHITE, "g1", &Sm);
      return;
    }

    if (VtStickBack (&Ps, &Nio)) {
      AsciiSPrint (mVtSumG1, sizeof (mVtSumG1), "G1: repeater reset -> ENUMERATED at %us", (UINT32)(mVtTick - 1));
      Log (C_GREEN, "USB2 VT3 %a", mVtSumG1);
      VtFinish ();
      return;
    }

    if (mVtTick > 10) {
      AsciiSPrint (mVtSumG1, sizeof (mVtSumG1), "G1: repeater reset -> NO ps=%08x io=%u", Ps, (UINT32)Nio);
      mVtStage = 5;
      mVtTick  = 0;
    }

    return;
  }

  //
  // G2：重跑 PHY 後再切一次 VBUS
  //
  if (mVtStage == 5) {
    if (mVtTick == 1) {
      Log (C_CYAN, "USB2 VT3 G2: PHY re-init (PhyU2PowerOn + DTM1 host) + VBUS cycle");
      PhyU2PowerOn ();
      V = Rd (XSPHY_DTM1);
      Wr (XSPHY_DTM1, (V & ~0x2u) | 0x200);
      VtGateCycle ();
      VtSample (&Sm);
      VtLog (C_WHITE, "g2", &Sm);
      return;
    }

    if (VtStickBack (&Ps, &Nio)) {
      AsciiSPrint (mVtSumG2, sizeof (mVtSumG2), "G2: PHY re-init -> ENUMERATED at %us", (UINT32)(mVtTick - 1));
      Log (C_GREEN, "USB2 VT3 %a", mVtSumG2);
      VtFinish ();
      return;
    }

    if (mVtTick > 10) {
      AsciiSPrint (mVtSumG2, sizeof (mVtSumG2), "G2: PHY re-init -> NO ps=%08x io=%u", Ps, (UINT32)Nio);
      VtFinish ();
    }

    return;
  }

  if (mVtStage == 9) {
    mVtRepeat++;
    VtPrintSummary ();
    return;
  }

  if (mVtEvent != NULL) {
    gBS->SetTimer (mVtEvent, TimerCancel, 0);
  }
}
#endif

STATIC
VOID
EFIAPI
OnMonitor (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT8       Cc;
  UINT8       Pw;
  UINT32      Ccs;
  UINT32      Ps;
  UINTN       Pi;
  UINT8       Rl;
  BOOLEAN     Ok;
  EFI_STATUS  Status;

  Cc = 0xEE;
  Pw = 0xEE;
  if (!SpmiRd (TCPC_CC_STATUS, &Cc) || !SpmiRd (TCPC_PWR_STATUS, &Pw)) {
    //
    // v2.2：讀不到就不做任何判斷（跳過這一拍）；但保持期照樣倒數、到期照樣關，OTG 開著又連續 3 s 讀不到也關。
    //
    mSpmiBadTicks++;
    if ((mSpmiBadTicks == 1) || ((mSpmiBadTicks % 20) == 0)) {
      Log (C_YELLOW, "USB2 MON SPMI read fail x%u (tick skipped)", (UINT32)mSpmiBadTicks);
    }

    if (mHold > 0) {
      mHold--;
      if (mHold == 0) {
        (VOID)OtgSet (FALSE);
        mOtgFailed = TRUE;
        Log (C_RED, "USB2 HOLD end (SPMI fail): OTG off + restored");
      }
    } else if (mOtgOn && (mSpmiBadTicks >= 6)) {
      (VOID)OtgSet (FALSE);
      mOtgFailed = TRUE;
      Log (C_RED, "USB2 MON SPMI lost 3s -> OTG off");
    }

    return;
  }

  mSpmiBadTicks = 0;
  if (mOtgOffPending) {                              // v3.1：上次關 OTG 沒確認 → 先重試，其他判斷暫停
    if (!EFI_ERROR (OtgSet (FALSE))) {
      Log (C_GREEN, "USB2 OTG off confirmed on retry");
      if (mUseDrp) {                                  // v3.7 B17：補做正常拔除路徑的「切回 DRP＋look4connection」
        UINT8  Rr;

        if (TcpcSetRole (ROLE_DRP, &Rr)) {
          SpmiRmw (MT6379_491, 0x02, 0x00);
          SpmiWrite (TCPC_COMMAND, CMD_LOOK4CONN);
        } else {
          Log (C_RED, "USB2 MON role DRP write fail (41a=%02x)", (UINT32)Rr);
        }
      }
    }

    return;
  }

  //
  // v4.1：OTG 開著、非 HOLD 期間，VBUS_PRESENT 由有變無 → 印一行並解碼 SC858x 保護旗標（只讀，不改行為）。
  //
  if (mOtgOn && (mHold == 0)) {
    BOOLEAN  VbNow;

    VbNow = (BOOLEAN)((Pw & PWR_VBUS_PRESENT) != 0);
    if (mMonVbusSeen && !VbNow) {
      Log (C_RED, "USB2 MON VBUS lost while OTG on (cc=%02x pwr=%02x vbus=%umV)", Cc, Pw, VbusMv ());
      (VOID)CpFlagsDecode ("m");
    }

    mMonVbusSeen = VbNow;
  } else {
    mMonVbusSeen = FALSE;
  }

  if ((mHold > 0) && mOtgOn && CcSeesRd (Cc)) {
    UINT32  Mv;
    UINT32  Ps;

    Mv = VbusMv ();
    Ps = (mU2Port >= 1) ? Rd (mXhciOp + 0x400 + 0x10 * (mU2Port - 1)) : 0;   // v3.1：USB2 埠（v3.0 以前誤讀 PORTSC1）
    if (((Pw & PWR_VBUS_PRESENT) != 0) || (Mv >= 4400) || ((Ps & PORTSC_CCS) != 0)) {
      mHold = 0;
      Log (C_GREEN, "USB2 HOLD detected: pwr=%02x vbus=%umV u2ps=%08x", Pw, Mv, Ps);
      if (!KLIMT_USB_VBUS_TEST) {
        CpUcpDisable ();                             // v4.1 U1：HOLD 期間才見 VBUS，同樣關 UCP（測試模式除外）
      }
      return;
    }

    mHold--;
    if ((mHold % 20) == 0) {
      if (mCpOk) {
        Log (C_WHITE, "USB2 HOLD %2us cpvb=%u cpvu=%u pwr=%02x st=%x u2ps=%08x", (UINT32)(mHold / 2),
             CpAdcMv (CP_REG_VBUS_ADC), CpAdcMv (CP_REG_VUSB_ADC), Pw, Spmi8 (0x121) & 0xF, Ps);
      } else {
        Log (C_WHITE, "USB2 HOLD %2us left vbus=%umV pwr=%02x st=%x u2ps=%08x",
             (UINT32)(mHold / 2), Mv, Pw, Spmi8 (0x121) & 0xF, Ps);
      }
    }

    if (mHold == 0) {
      LogChg ("OTG FAIL");
      LogChgStatus ();
      OtgSet (FALSE);
      mOtgFailed = TRUE;
      Log (C_RED, "USB2 HOLD end: no VBUS seen, OTG off + restored");
    }

    return;
  }

  if (!mSource) {
    if (((Pw & PWR_VBUS_PRESENT) == 0) && ((Cc & 0xF) == 0)) {   // 外部 VBUS 消失且兩腳都空 → 可以當主機
      //
      // 開機時沒跑過三段嘗試，不知道哪種偵測方式有效 → 用最通用的：完整準備＋DRP 找連線
      // （DRP 會把電腦解析成我方 sink，不會誤供電）。
      //
      TcpcNormalMode ();
      TcpcVendorInit ();
      Rl = 0xEE;
      if (EFI_ERROR (SpmiWrite (TCPC_ROLE, ROLE_DRP)) || !SpmiRd (TCPC_ROLE, &Rl) || (Rl != ROLE_DRP)) {
        Log (C_RED, "USB2 MON role DRP write fail (41a=%02x)", (UINT32)Rl);   // v3.1
        return;
      }

      SpmiRmw (MT6379_491, 0x02, 0x00);
      gBS->Stall (50);
      SpmiWrite (TCPC_COMMAND, CMD_LOOK4CONN);
      mSource = TRUE;
      mUseDrp = TRUE;
      Log (C_CYAN, "USB2 MON external VBUS gone -> DRP look4connection");
    }

    return;
  }

  if (mOtgFailed && !CcSeesRd (Cc)) {
    mOtgFailed = FALSE;                              // 對方拔除 → 下次插入可再試
    Log (C_CYAN, "USB2 MON detach cc=%02x (OTG retry re-armed)", Cc);
  }

  if (mOtgOn && (!CcSeesRd (Cc) || (mUseDrp && ((Cc & (CC_L4C | CC_RESULT_RD)) != 0)))) {
    if (EFI_ERROR (OtgSet (FALSE))) {                // v3.4 F7：關不掉／還原未完成 → 不切角色，下一拍走待重試路徑
      Log (C_RED, "USB2 MON detach cc=%02x -> OTG off FAILED (108=%02x), role kept", Cc, Spmi8 (OTG_EN));
      return;
    }

    Log (C_YELLOW, "USB2 MON detach cc=%02x -> OTG off (108=%02x)", Cc, Spmi8 (OTG_EN));
    if (mUseDrp) {                                   // 需 DRP 才偵測得到 → 重新開始找連線
      if (TcpcSetRole (ROLE_DRP, &Rl)) {             // v3.1：確認角色後才送 LOOK4CONNECTION
        SpmiRmw (MT6379_491, 0x02, 0x00);
        SpmiWrite (TCPC_COMMAND, CMD_LOOK4CONN);
      } else {
        Log (C_RED, "USB2 MON role DRP write fail (41a=%02x)", (UINT32)Rl);
      }
    }
  } else if (!mOtgOn && !mOtgFailed && mUseDrp && ((Cc & (CC_L4C | CC_RESULT_RD)) == 0) && CcSeesRd (Cc) &&
             ((Pw & PWR_VBUS_PRESENT) == 0))
  {
    Status = OtgSet (TRUE);
    Ok     = !EFI_ERROR (Status);
    Log (Ok ? C_GREEN : C_YELLOW, "USB2 MON DRP attach cc=%02x -> OTG %a", Cc,
         Ok ? "on" : ((Status == EFI_NOT_READY) ? "HOLD 60s (measure now)" : "FAIL"));
  } else if (!mOtgOn && mUseDrp && ((Cc & (CC_L4C | 0xF)) == 0)) {
    SpmiWrite (TCPC_COMMAND, CMD_LOOK4CONN);         // 解析過但已開路 → 重新開始輪替找連線
  } else if (!mOtgOn && !mOtgFailed && !mUseDrp && CcSeesRd (Cc)) {
    if ((Pw & PWR_VBUS_PRESENT) == 0) {
      Status = OtgSet (TRUE);
      Ok     = !EFI_ERROR (Status);
      Log (Ok ? C_GREEN : C_YELLOW, "USB2 MON attach cc=%02x -> OTG %a", Cc,
           Ok ? "on" : ((Status == EFI_NOT_READY) ? "HOLD 60s (measure now)" : "FAIL"));
    }
  }

  if (mOtgOn && ((Pw & PWR_VBUS_PRESENT) == 0)) {
    STATIC BOOLEAN  Told = FALSE;

    if (!Told) {
      Told = TRUE;
      LogChg ("MON VBUS lost");
    }
  }

  if (mHostReady) {
    for (Pi = 0; (Pi < mMaxPorts) && (Pi < 2); Pi++) {
      Ps = Rd (mXhciOp + 0x400 + 0x10 * Pi);
      if (Ps != mLastPs[Pi]) {
        if ((mLastPs[Pi] != 0xFFFFFFFF) && (mPsLogs < 40)) {
          mPsLogs++;
          Log (C_YELLOW, "USB2 MON PORTSC%u %08x -> %08x", (UINT32)(Pi + 1), mLastPs[Pi], Ps);
        }

        mLastPs[Pi] = Ps;
      }
    }

    Ccs = PortsCcs ();
    if ((Ccs != mLastCcs) && !mHandedOver) {       // v3.0：交接後由 XhciDxe 管埠
      mLastCcs = Ccs;
      LogPorts ("MON");
    }
  }
}

#if KLIMT_USB_REATTACH
//
// v4.4：交接後重新插入。vb2／vb3 實測：xHCI 重置（HCRST）時若隨身碟正連著，eUSB2 路徑之後永遠偵測不到它；
// 先切 VBUS、讓 OS 在「無裝置」下重置控制器、之後才恢復 VBUS，1 s 內就完整列舉（vb3 W3 FIX WORKS，閘門＝OTG_EN）。
// 做法：GOP V9.4 以設定表公開 cpu3 送幀頁面；這裡寫入頁面 +0x880 的 USB 代理參數並上膛，接著切掉 OTG_EN。
// 代理（refresh.S v1.2）等 USBCMD.RS 先 0 再 1＋延遲，再以 PMIF SWINF2 把 0x108 原值寫回。
//
#define KLIMT_CR_TABLE_GUID  { 0x6b1f3c2a, 0x9d4e, 0x4f7a, { 0x8c, 0x21, 0x5e, 0x0b, 0x73, 0xa4, 0xd9, 0x16 } }
#define KLIMT_CR_P           0x800
#define KLIMT_CR_MAGIC       0x3152434BU               // 'KCR1'
#define RA_DELAY_FRAMES      60                        // RS=1 後 2 s（30 fps）
#define RA_TIMEOUT_FRAMES    3600                      // 等 RS 的上限 120 s，逾時仍強制寫回（至少讓 VBUS 回來）

STATIC
VOID
RaCivac (
  IN UINTN  Va,
  IN UINTN  Len
  )
{
  UINTN  a;

  __asm__ volatile ("dsb sy" ::: "memory");
  for (a = Va & ~(UINTN)63; a < Va + Len; a += 64) {
    __asm__ volatile ("dc civac, %0" : : "r" (a) : "memory");
  }

  __asm__ volatile ("dsb sy" ::: "memory");
}

//
// V4.5：沒有 cpu3 代理時的切法——只切 OTG_EN（同一個 vb3 實證的閘門），不寫任何代理參數。
// TCPC 角色、SC858x、PHY 都不動；Windows 的 KlimtUsbC 看到 attach 後重開 VBUS（此時 KlimtXhci 已完成重置）。
//
STATIC
VOID
UsbCutForOs (
  IN CONST CHAR8  *Why
  )
{
  UINT8       V;
  EFI_STATUS  S;

  V = 0xEE;
  if (!SpmiRd (OTG_EN, &V) || ((V & BIT0) == 0)) {
    Log (C_YELLOW, "USB2 EBS V4.5 %a: 108 read fail/OTG already off (%02x) -> nothing to cut", Why, V);
    return;
  }

  S = SpmiWrite (OTG_EN, (UINT8)(V & ~BIT0));
  Log (EFI_ERROR (S) ? C_RED : C_CYAN, "USB2 EBS V4.5 %a: VBUS cut 108 %02x->%02x %r, KlimtUsbC restores in Windows", Why,
       V, (UINT8)(V & ~BIT0), S);
}

STATIC
VOID
UsbArmReattach (
  VOID
  )
{
  STATIC CONST EFI_GUID  Guid = KLIMT_CR_TABLE_GUID;
  UINT8                  *Pg;
  UINTN                  i;
  UINT8                  V;
  UINT32                 Magic;
  UINT32                 St;
  EFI_STATUS             S;

  if (!mOtgOn || !mHostReady) {
    return;                                            // 沒在供電就沒有要恢復的東西
  }

  Pg = NULL;
  for (i = 0; i < gST->NumberOfTableEntries; i++) {
    if (CompareGuid (&gST->ConfigurationTable[i].VendorGuid, &Guid)) {
      Pg = (UINT8 *)gST->ConfigurationTable[i].VendorTable;
      break;
    }
  }

  if (Pg == NULL) {
    UsbCutForOs ("no CR table (GOP GCE mode)");      // V4.5：沒有 cpu3 代理也切，交給 KlimtUsbC 恢復
    return;
  }

  RaCivac ((UINTN)Pg + KLIMT_CR_P, 0x40);              // cpu3 以非快取方式寫 state，先失效本核快取線
  Magic = *(volatile UINT32 *)(Pg + KLIMT_CR_P + 0x00);
  St    = *(volatile UINT32 *)(Pg + KLIMT_CR_P + 0x30);
  if ((Magic != KLIMT_CR_MAGIC) || (St != 1)) {
    Log (C_YELLOW, "USB2 EBS reattach: cpu3 not running (magic=%08x st=%u)", Magic, St);
    UsbCutForOs ("cpu3 agent not running");          // V4.5
    return;
  }

  V = 0xEE;
  if (!SpmiRd (OTG_EN, &V) || ((V & BIT0) == 0)) {
    Log (C_YELLOW, "USB2 EBS reattach: 108 read fail/OTG off (%02x) -> keep", V);
    return;
  }

  *(volatile UINT64 *)(Pg + KLIMT_CR_P + 0x88) = (UINT64)(mXhciOp + 0x00);   // USBCMD
  *(volatile UINT64 *)(Pg + KLIMT_CR_P + 0x90) = (UINT64)PMIF_BASE;
  *(volatile UINT32 *)(Pg + KLIMT_CR_P + 0x98) = 0xE0000000u | ((UINT32)MT6379_SID << 24) | OTG_EN;   // 與 SpmiWrite 相同
  *(volatile UINT32 *)(Pg + KLIMT_CR_P + 0x9C) = V;                          // 寫回原值（b0＝1）
  *(volatile UINT32 *)(Pg + KLIMT_CR_P + 0xA0) = RA_DELAY_FRAMES;
  *(volatile UINT32 *)(Pg + KLIMT_CR_P + 0xA4) = RA_TIMEOUT_FRAMES;
  RaCivac ((UINTN)Pg + KLIMT_CR_P + 0x80, 0x40);
  *(volatile UINT32 *)(Pg + KLIMT_CR_P + 0x80) = 1;                          // 最後才上膛
  RaCivac ((UINTN)Pg + KLIMT_CR_P + 0x80, 0x40);

  S = SpmiWrite (OTG_EN, (UINT8)(V & ~BIT0));                                // 切 VBUS（vb3 實證有效的閘門）
  Log (EFI_ERROR (S) ? C_RED : C_CYAN, "USB2 EBS reattach armed: 108 %02x->%02x %r, cpu3 restores after OS xHCI start",
       V, (UINT8)(V & ~BIT0), S);
}
#endif

STATIC
VOID
EFIAPI
OnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINTN  Try;

  if (mMonEvent != NULL) {
    gBS->SetTimer (mMonEvent, TimerCancel, 0);
  }

#if KLIMT_USB_KEEP_AT_EBS
 #if KLIMT_USB_REATTACH
  UsbArmReattach ();                                 // v4.4：切 VBUS，交 cpu3 在 OS 啟動 xHCI 後恢復
 #endif
  return;                                            // v4.0：VBUS／Source 角色／PHY／NXP 中繼器全部留給作業系統
#endif

  if (mOtgOn || mOtgOffPending) {                    // v3.4 F7：有限次數同步重試，失敗明確記錄
    for (Try = 0; Try < 3; Try++) {
      if (!EFI_ERROR (OtgSet (FALSE))) {
        break;
      }

      gBS->Stall (10 * 1000);
    }

    if (Try == 3) {
      Log (C_RED, "USB2 EBS: OTG off/restore incomplete after 3 tries (108=%02x)", Spmi8 (OTG_EN));
    }
  }

  if (mSource) {
    UINT8  Rr;

    if (!TcpcSetRole (ROLE_SINK, &Rr) && !TcpcSetRole (ROLE_SINK, &Rr)) {   // v3.7 B18：讀回確認，失敗重試一次
      Log (C_RED, "USB2 EBS role SINK write fail (41a=%02x)", (UINT32)Rr);
    }

    mSource = FALSE;
  }

  if (m490Saved != 0xFF) {
    SpmiWrite (MT6379_BMCIO, m490Saved);             // 還原低功耗設定
  }

  if (mCp15Saved) {                                  // v1.8：還原 SC858x ADC 設定
    (VOID)KlimtI2cWriteReg8 (&gKlimtI2c5, CP_ADDR, CP_REG_ADC_CTRL, mCp15Orig);
    mCp15Saved = FALSE;
  }

#if KLIMT_I2C6_NXP
  if (mNxpModeSaved) {
    (VOID)KlimtI2cWriteReg8 (&gKlimtI2c6, NXP_ADDR, 0x02, mNxpMode02);   // v2.3：還原 NXP 模式
    mNxpModeSaved = FALSE;
  }
#endif

  NxpRestore ();                                     // v2.2：GPIO72 還原交接狀態
}

#if KLIMT_USB_XHCI_ENUM
STATIC
VOID
XhciLayerReport (
  IN CONST CHAR8  *Tag,
  IN EFI_STATUS   Cs
  );

//
// v3.0：xHCI MMIO 需涵蓋的大小——doorbell 陣列與 runtime（interrupter）暫存器都要在 BAR 內。
//
STATIC
UINTN
XhciBarSize (
  OUT UINT32  *Db,
  OUT UINT32  *Rt
  )
{
  UINT32  Hcs1;
  UINTN   A;
  UINTN   B;

  Hcs1 = Rd (XHCI_BASE + 0x04);
  *Db  = Rd (XHCI_BASE + 0x14) & ~0x3u;
  *Rt  = Rd (XHCI_BASE + 0x18) & ~0x1Fu;
  A    = (UINTN)*Db + 4 * ((Hcs1 & 0xFF) + 1);
  B    = (UINTN)*Rt + 0x20 + 0x20 * ((Hcs1 >> 8) & 0x7FF);
  A    = MAX (A, B);
  A    = MAX (A, (UINTN)0x1000);
  return (A + 0xFFF) & ~(UINTN)0xFFF;
}

STATIC
BOOLEAN
IsUsbPath (
  IN EFI_DEVICE_PATH_PROTOCOL  *Dp
  )
{
  UINTN  n;
  UINTN  Len;

  for (n = 0; (Dp != NULL) && (n < 64); n++) {
    if ((Dp->Type == END_DEVICE_PATH_TYPE) && (Dp->SubType == END_ENTIRE_DEVICE_PATH_SUBTYPE)) {
      break;
    }

    if ((Dp->Type == MESSAGING_DEVICE_PATH) && (Dp->SubType == MSG_USB_DP)) {
      return TRUE;
    }

    Len = (UINTN)Dp->Length[0] | ((UINTN)Dp->Length[1] << 8);
    if (Len < 4) {
      break;
    }

    Dp = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)Dp + Len);
  }

  return FALSE;
}

//
// v3.1：讀檔案前 256 KB 算 CRC32——封包層＋FAT＋bulk 讀取整條路徑的證明（電腦上可比對）。
//
//
// v3.9：讀檔驗證時跳過 GOP 正在寫的 log 檔——檔名為 log.txt 或以 _log.txt 結尾（hm2_log.txt…；大小寫不分）。
//
STATIC
BOOLEAN
IsLogTxt (
  IN CONST CHAR16  *N
  )
{
  STATIC CONST CHAR16  L[] = L"log.txt";
  UINTN                Len;
  UINTN                i;
  CHAR16               c;

  for (Len = 0; (Len < 256) && (N[Len] != 0); Len++) {
  }

  if ((Len < 7) || (Len >= 256) || ((Len > 7) && (N[Len - 8] != L'_'))) {
    return FALSE;                                     // 只認 log.txt 或 *_log.txt（catalog.txt 不算）
  }

  for (i = 0; i < 7; i++) {
    c = N[Len - 7 + i];
    if ((c >= L'A') && (c <= L'Z')) {
      c = (CHAR16)(c - L'A' + L'a');
    }

    if (c != L[i]) {
      return FALSE;
    }
  }

  return TRUE;
}

#define CRC_OK     0
#define CRC_ERR    1
#define CRC_EMPTY  2

STATIC
UINTN
ReadFileCrc (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CHAR16             *Name,
  IN UINT64             FileSize
  )
{
  EFI_FILE_PROTOCOL  *F;
  EFI_STATUS         S;
  VOID               *B;
  UINTN              Want;
  UINTN              Got;
  UINT32             Crc;
  CHAR8              An[13];
  UINTN              i;

  for (i = 0; (i < 12) && (Name[i] != 0); i++) {
    An[i] = (Name[i] < 0x80) ? (CHAR8)Name[i] : '?';
  }

  An[i] = 0;
  Want  = (FileSize > 0x40000) ? 0x40000 : (UINTN)FileSize;
  S     = Root->Open (Root, &F, Name, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (S)) {
    Log (C_RED, "USB2 S9 file %a open %r", An, S);
    return CRC_ERR;
  }

  if (Want == 0) {                                   // v3.4 F8：空檔案沒有資料可讀，不能證明 bulk 路徑
    Log (C_YELLOW, "USB2 S9 file %a empty (no data path)", An);
    F->Close (F);
    return CRC_EMPTY;
  }

  B   = NULL;
  Got = 0;
  Crc = 0;
  if (Want > 0) {
    S = gBS->AllocatePool (EfiBootServicesData, Want, &B);
    if (!EFI_ERROR (S)) {
      Got = Want;
      S   = F->Read (F, &Got, B);
      if (!EFI_ERROR (S)) {
        S = gBS->CalculateCrc32 (B, Got, &Crc);
      }
    }
  }

  Log ((!EFI_ERROR (S) && (Got == Want)) ? C_GREEN : C_RED, "USB2 S9 file %a sz=%lu rd=%u crc=%08x %a", An, FileSize,
       (UINT32)Got, Crc, EFI_ERROR (S) ? "err" : ((Got == Want) ? "ok" : "SHORT"));   // v3.4 F8：短讀不再印 ok
  if (B != NULL) {
    gBS->FreePool (B);
  }

  F->Close (F);
  return (!EFI_ERROR (S) && (Got == Want)) ? CRC_OK : CRC_ERR;
}

STATIC
VOID
ReportUsbStorage (
  VOID
  )
{
  EFI_HANDLE                       *H;
  UINTN                            N;
  UINTN                            i;
  UINTN                            k;
  UINTN                            p;
  UINTN                            Blk;
  UINTN                            Fs;
  UINTN                            FsBad;
  UINTN                            Entries;
  UINTN                            LongSkipped;      // v3.4 F4
  CHAR16                           FirstFile[64];
  UINT64                           FirstSize;
  EFI_STATUS                       S;
  EFI_DEVICE_PATH_PROTOCOL         *Dp;
  EFI_BLOCK_IO_PROTOCOL            *Bio;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_FILE_PROTOCOL                *Root;
  UINT64                           Buf[80];
  EFI_FILE_INFO                    *Fi;
  UINTN                            Size;
  CHAR8                            Names[64];

  Blk = 0;
  H   = NULL;
  N   = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &N, &H))) {
    for (i = 0; i < N; i++) {
      if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiDevicePathProtocolGuid, (VOID **)&Dp)) || !IsUsbPath (Dp) ||
          EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiBlockIoProtocolGuid, (VOID **)&Bio)))
      {
        continue;
      }

      Blk++;
      if (!Bio->Media->LogicalPartition) {
        Log (C_GREEN, "USB2 S9 disk %uMB bs=%u rm=%u ro=%u media=%u", (UINT32)(MultU64x32 (Bio->Media->LastBlock + 1,
             Bio->Media->BlockSize) >> 20), Bio->Media->BlockSize, (UINT32)Bio->Media->RemovableMedia,
             (UINT32)Bio->Media->ReadOnly, (UINT32)Bio->Media->MediaPresent);
      }
    }

    gBS->FreePool (H);
  }

  Fs    = 0;
  FsBad = 0;
  H     = NULL;
  N     = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &N, &H))) {
    for (i = 0; i < N; i++) {
      if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiDevicePathProtocolGuid, (VOID **)&Dp)) || !IsUsbPath (Dp) ||
          EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)))
      {
        continue;
      }

      S = Sfs->OpenVolume (Sfs, &Root);
      if (EFI_ERROR (S)) {
        FsBad++;
        Log (C_RED, "USB2 S9 FS%u OpenVolume %r", (UINT32)(Fs + FsBad), S);
        continue;
      }

      p            = 0;
      Entries      = 0;
      LongSkipped  = 0;
      FirstFile[0] = 0;
      FirstSize    = 0;
      S            = EFI_SUCCESS;
      for (k = 0; k < 16; k++) {
        Size = sizeof (Buf);
        S    = Root->Read (Root, &Size, Buf);
        if (EFI_ERROR (S) || (Size == 0)) {
          break;
        }

        Entries++;
        Fi = (EFI_FILE_INFO *)Buf;
        if ((Fi->FileName[0] == L'.') && ((Fi->FileName[1] == 0) || (Fi->FileName[1] == L'.'))) {
          continue;
        }

        if (((Fi->Attribute & EFI_FILE_DIRECTORY) == 0) && (FirstFile[0] == 0) && !IsLogTxt (Fi->FileName)) {
          for (Size = 0; (Size < 63) && (Fi->FileName[Size] != 0); Size++) {
            FirstFile[Size] = Fi->FileName[Size];
          }

          if (Fi->FileName[Size] == 0) {             // v3.4 F4：完整放得下才用；≥63 字元改找下一個一般檔案
            FirstFile[Size] = 0;
            FirstSize       = Fi->FileSize;
          } else {
            FirstFile[0] = 0;
            LongSkipped++;
          }
        }

        if (p + 18 >= sizeof (Names)) {
          continue;                                  // 名稱列已滿：繼續掃，只為找第一個一般檔案
        }

        for (Size = 0; (Size < 14) && (Fi->FileName[Size] != 0); Size++) {
          Names[p++] = (Fi->FileName[Size] < 0x80) ? (CHAR8)Fi->FileName[Size] : '?';
        }

        if ((Fi->Attribute & EFI_FILE_DIRECTORY) != 0) {
          Names[p++] = '/';
        }

        Names[p++] = ' ';
      }

      Names[p] = 0;
      if (EFI_ERROR (S) && (Entries == 0)) {
        FsBad++;
        Log (C_RED, "USB2 S9 FS%u root read %r", (UINT32)(Fs + FsBad), S);   // v3.1：讀不到不算成功
        Root->Close (Root);
        continue;
      }

      Fs++;
      if (EFI_ERROR (S)) {
        FsBad++;                                     // v3.4 F4：讀到一半失敗也算錯誤
        Log (C_YELLOW, "USB2 S9 FS%u root read stopped after %u: %r", (UINT32)Fs, (UINT32)Entries, S);
      }

      if (LongSkipped != 0) {
        Log (C_YELLOW, "USB2 S9 FS%u skipped %u long name(s) for CRC", (UINT32)Fs, (UINT32)LongSkipped);
      }

      Log (EFI_ERROR (S) ? C_YELLOW : C_GREEN, "USB2 S9 FS%u: %a", (UINT32)Fs, (p == 0) ? "(empty)" : Names);
      if ((FirstFile[0] != 0) && (ReadFileCrc (Root, FirstFile, FirstSize) == CRC_ERR)) {
        FsBad++;                                     // v3.4 F8：開檔／讀取／短讀計入 fserr
      }

      Root->Close (Root);
    }

    gBS->FreePool (H);
  }

  Log (((Blk | Fs) != 0) ? ((FsBad == 0) ? C_GREEN : C_YELLOW) : C_WHITE, "USB2 S9 usb blk=%u fs=%u fserr=%u",
       (UINT32)Blk, (UINT32)Fs, (UINT32)FsBad);
}

//
// v3.3：裝置路徑裡的 USB 節點 → "@1.2"（每節 ParentPortNumber，0 起算）。
//
STATIC
VOID
UsbPathStr (
  IN  EFI_HANDLE  Handle,
  OUT CHAR8       *Out,
  IN  UINTN       Max
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  UINTN                     p;
  UINTN                     n;
  UINTN                     Len;

  p      = 0;
  Out[0] = 0;
  if (EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiDevicePathProtocolGuid, (VOID **)&Dp))) {
    return;
  }

  for (n = 0; (Dp != NULL) && (n < 64) && (p + 6 < Max); n++) {
    if ((Dp->Type == END_DEVICE_PATH_TYPE) && (Dp->SubType == END_ENTIRE_DEVICE_PATH_SUBTYPE)) {
      break;
    }

    if ((Dp->Type == MESSAGING_DEVICE_PATH) && (Dp->SubType == MSG_USB_DP)) {
      p += AsciiSPrint (Out + p, Max - p, (p == 0) ? "@%u" : ".%u", (UINT32)((USB_DEVICE_PATH *)Dp)->ParentPortNumber);
    }

    Len = (UINTN)Dp->Length[0] | ((UINTN)Dp->Length[1] << 8);
    if (Len < 4) {
      break;
    }

    Dp = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)Dp + Len);
  }
}

//
// v3.4：KlimtXhciDxe v1.3 診斷紀錄器（只讀；複製每筆事件時把 TPL 拉到 NOTIFY，避免與紀錄端交錯）。
//
STATIC EFI_GUID  mKlimtXdiagGuid = KLIMT_XHCI_DIAG_GUID;
STATIC UINT32    mXdShown        = 0;
STATIC BOOLEAN   mXdMissing      = FALSE;
STATIC UINTN     mLastUsbIoN     = (UINTN)-1;

STATIC
CONST CHAR8 *
XdCmdName (
  IN UINT8  Type
  )
{
  switch (Type) {
    case 9:  return "enslot";
    case 10: return "disslot";
    case 11: return "addr";
    case 12: return "cfgep";
    case 13: return "evalctx";
    case 14: return "rstep";
    case 15: return "stopep";
    case 16: return "trdeq";
    case 17: return "rstdev";
    case 23: return "noop";
    default: return "cmd?";
  }
}

//
// v3.4 F6：紀錄器的 'S'／'D' 記錄 Port+1——根埠傳進來 0 起算（+1 後正確），Hub 埠本來就 1 起算（+1 後多 1）。
//   路由 Dword 的 b31..28 是層數（1＝根埠下）；層數 >1 時減回去。
//
STATIC
UINT32
XdPort (
  IN UINT8   A,
  IN UINT32  Route
  )
{
  return (((Route >> 28) > 1) && (A > 0)) ? (UINT32)A - 1 : (UINT32)A;
}

STATIC
VOID
XdiagPrint (
  IN BOOLEAN  Snapshot
  )
{
  KLIMT_XHCI_DIAG      *D;
  KLIMT_XHCI_DIAG_EVT  E;
  EFI_TPL              Old;
  UINT32               Cnt;
  UINT32               i;
  UINT32               n;
  UINT32               s;
  UINT32               p;
  UINT32               k;
  UINT32               Raw;
  UINTN                q;
  CHAR8                Line[96];

  D = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&mKlimtXdiagGuid, NULL, (VOID **)&D)) || (D == NULL) ||
      (D->Magic != KLIMT_XHCI_DIAG_MAGIC) || (D->Version != KLIMT_XHCI_DIAG_VERSION))   // v3.4 F6
  {
    if (!mXdMissing) {
      mXdMissing = TRUE;
      Log (C_YELLOW, "USB2 X diag not found (KlimtXhciDxe < v1.3?)");
    }

    return;
  }

  Old = gBS->RaiseTPL (TPL_NOTIFY);
  Cnt = D->Count;
  gBS->RestoreTPL (Old);
  if (Cnt - mXdShown > KLIMT_XHCI_DIAG_MAX) {
    Log (C_YELLOW, "USB2 X lost %u events", Cnt - mXdShown - KLIMT_XHCI_DIAG_MAX);
    mXdShown = Cnt - KLIMT_XHCI_DIAG_MAX;
  }

  for (i = mXdShown, n = 0; (i < Cnt) && (n < 12); i++, n++) {
    Old = gBS->RaiseTPL (TPL_NOTIFY);
    CopyMem (&E, &D->Ev[i % KLIMT_XHCI_DIAG_MAX], sizeof (E));
    gBS->RestoreTPL (Old);
    switch (E.Kind) {
      case 'C':
        Log ((E.B == 1) ? C_WHITE : C_RED, "USB2 X %a s%u cc=%u st=%x r=%x x%u", XdCmdName (E.A), E.Slot, E.B,
             E.V & 0xFF, E.V >> 8, (UINT32)E.Rep + 1);
        break;
      case 'K':
        Log (C_RED, "USB2 X evt s%u dci%u cc=%u len=%u x%u", E.Slot, E.A, E.B, E.V, (UINT32)E.Rep + 1);
        break;
      case 'O':
        Log (C_RED, "USB2 X timeout s%u ep%02x type=%u done=%u x%u", E.Slot, E.A, E.B, E.V, (UINT32)E.Rep + 1);
        break;
      case 'H':
        Log (C_WHITE, "USB2 X hub s%u p%u %04x/%04x", E.Slot, E.A, E.V & 0xFFFF, E.V >> 16);
        break;
      case 'S':
        Log ((E.B == 0) ? C_GREEN : C_RED, "USB2 X slotinit p%u -> s%u st=%u rt=%08x", XdPort (E.A, E.V), E.Slot, E.B, E.V);
        break;
      case 'D':
        Log (C_YELLOW, "USB2 X disable s%u p%u st=%u", E.Slot, XdPort (E.A, E.V), E.B);
        break;
      default:
        Log (C_RED, "USB2 X ? kind=%02x", E.Kind);
        break;
    }
  }

  mXdShown = i;
  if (i < Cnt) {
    Log (C_YELLOW, "USB2 X +%u more (next round)", Cnt - i);
  }

  if (!Snapshot) {
    return;
  }

  for (s = 1; s < KLIMT_XHCI_DIAG_SLOTS; s++) {
    if (D->HubSeen[s] == 0) {
      continue;
    }

    q = AsciiSPrint (Line, sizeof (Line), "USB2 X hub s%u now", s);
    for (p = 1, k = 0; p < KLIMT_XHCI_DIAG_PORTS; p++) {
      if ((D->HubSeen[s] & (1u << p)) == 0) {
        continue;
      }

      Raw = D->HubRaw[s][p];
      q  += AsciiSPrint (Line + q, sizeof (Line) - q, " %u:%04x/%04x", p, Raw & 0xFFFF, Raw >> 16);
      if (++k == 4) {
        Log (C_WHITE, "%a", Line);
        q = AsciiSPrint (Line, sizeof (Line), "USB2 X hub s%u    ", s);
        k = 0;
      }
    }

    if (k != 0) {
      Log (C_WHITE, "%a", Line);
    }
  }
}

//
// v3.4：直接讀 DCBAA 與 device context（XhciDxe 為 NonCoherent 裝置配置的未快取記憶體），沒有副作用。
//   slot：st 0=停用/啟用 1=Default 2=Addressed 3=Configured；sp 1=FS 2=LS 3=HS 4=SS；
//   ep：dci:狀態/類型/MaxPacket，狀態 0=停用 1=執行 2=停住(Halted) 3=停止 4=錯誤；類型 2=Bulk OUT 3=Int OUT 4=Ctrl 6=Bulk IN 7=Int IN。
//
STATIC
VOID
XhciSlotDump (
  VOID
  )
{
  UINT64           Dcbaa;
  UINT64           Ctx;
  UINT32           MaxSlots;
  UINT32           CtxSz;
  UINT32           i;
  UINT32           d;
  UINT32           Ce;
  UINT32           Dw0;
  UINT32           Dw1;
  UINT32           Dw2;
  UINT32           Dw3;
  volatile UINT32  *Sc;
  volatile UINT32  *Ep;
  UINTN            q;
  CHAR8            Line[96];

  Dcbaa    = (((UINT64)Rd (mXhciOp + 0x34)) << 32) | Rd (mXhciOp + 0x30);
  Dcbaa   &= ~(UINT64)0x3F;
  MaxSlots = Rd (XHCI_BASE + 0x04) & 0xFF;
  CtxSz    = ((Rd (XHCI_BASE + 0x10) & BIT2) != 0) ? 64 : 32;
  if (Dcbaa == 0) {
    Log (C_YELLOW, "USB2 S9 slots: dcbaa=0");
    return;
  }

  for (i = 1; (i <= MaxSlots) && (i <= 32); i++) {
    Ctx = ((volatile UINT64 *)(UINTN)Dcbaa)[i];
    if (Ctx == 0) {
      continue;
    }

    Sc  = (volatile UINT32 *)(UINTN)(Ctx & ~(UINT64)0x3F);
    Dw0 = Sc[0];
    Dw1 = Sc[1];
    Dw2 = Sc[2];
    Dw3 = Sc[3];
    Ce  = Dw0 >> 27;
    Log (C_WHITE, "USB2 S9 slot%u st=%u a=%u sp=%u rp=%u rt=%05x ce=%u tt=%u.%u", i, Dw3 >> 27, Dw3 & 0xFF,
         (Dw0 >> 20) & 0xF, (Dw1 >> 16) & 0xFF, Dw0 & 0xFFFFF, Ce, Dw2 & 0xFF, (Dw2 >> 8) & 0xFF);
    q = AsciiSPrint (Line, sizeof (Line), "USB2 S9 slot%u ep", i);
    for (d = 1; (d <= Ce) && (d < 32) && (q < 80); d++) {
      Ep = (volatile UINT32 *)((volatile UINT8 *)Sc + d * CtxSz);
      if (((Ep[1] >> 3) & 7) == 0) {
        continue;
      }

      q += AsciiSPrint (Line + q, sizeof (Line) - q, " %u:%u/%u/%u", d, Ep[0] & 7, (Ep[1] >> 3) & 7, Ep[1] >> 16);
    }

    Log (C_WHITE, "%a", Line);
  }
}

STATIC
VOID
EFIAPI
OnEnumReport (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS                    S;
  EFI_HANDLE                    *H;
  UINTN                         N;
  UINTN                         i;
  UINTN                         Shown;
  EFI_USB_IO_PROTOCOL           *UsbIo;
  EFI_USB_DEVICE_DESCRIPTOR     Dd;
  EFI_USB_INTERFACE_DESCRIPTOR  Id;
  UINT32                        U2;
  CHAR8                         Path[24];
  BOOLEAN                       Detail;
  BOOLEAN                       Quiet;
  BOOLEAN                       Changed;

  if (KlimtQuietNow ()) {
    return;
  }

  mEnumRound++;
  XhciLayerReport ("layer", EFI_SUCCESS);            // v3.1：每輪都看一次控制器狀態
  H = NULL;
  N = 0;
  S       = gBS->LocateHandleBuffer (ByProtocol, &gEfiUsbIoProtocolGuid, NULL, &N, &H);
  U2      = Rd (mXhciOp + 0x400 + 0x10 * (mU2Port - 1));
  Quiet   = (BOOLEAN)(mEnumRound > ENUM_FULL_ROUNDS);   // v3.5：熱插拔觀察期
  Changed = (BOOLEAN)(N != mLastUsbIoN);
  if (!Quiet || Changed) {
    Log (C_CYAN, "USB2 S9 #%u UsbIo n=%u %r U2=%08x", mEnumRound, (UINT32)N, S, U2);
  }
#if KLIMT_USB_VBUS_CYCLE
  if ((mEnumRound == 2) && (N == 0) && ((U2 & PORTSC_CCS) == 0) && mOtgOn && !mOtgOffPending && !mVbusCycled) {
    mVbusCycled = TRUE;                              // v3.2 後備：讓 Hub 在控制器運作中重新接上（只做一次）
    Log (C_YELLOW, "USB2 S9 no device -> VBUS cycle (re-attach)");
    if (!EFI_ERROR (OtgSet (FALSE))) {
      gBS->Stall (500 * 1000);
      Log (EFI_ERROR (OtgSet (TRUE)) ? C_RED : C_GREEN, "USB2 S9 VBUS cycle done U2=%08x",
           Rd (mXhciOp + 0x400 + 0x10 * (mU2Port - 1)));
    }
  }
#endif

  Detail = (BOOLEAN)((mEnumRound == 1) || (mEnumRound == ENUM_FULL_ROUNDS) || Changed);   // v3.4／v3.5
  mLastUsbIoN = N;
  for (i = 0, Shown = 0; Detail && !EFI_ERROR (S) && (i < N) && (Shown < 6); i++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiUsbIoProtocolGuid, (VOID **)&UsbIo)) ||
        EFI_ERROR (UsbIo->UsbGetDeviceDescriptor (UsbIo, &Dd)))
    {
      continue;
    }

    if (EFI_ERROR (UsbIo->UsbGetInterfaceDescriptor (UsbIo, &Id))) {
      ZeroMem (&Id, sizeof (Id));
    }

    UsbPathStr (H[i], Path, sizeof (Path));
    Log (C_GREEN, "USB2 S9 dev %04x:%04x usb%04x cls %02x/%02x/%02x %a", Dd.IdVendor, Dd.IdProduct, Dd.BcdUSB,
         Id.InterfaceClass, Id.InterfaceSubClass, Id.InterfaceProtocol, Path);
    Shown++;
  }

  if (H != NULL) {
    gBS->FreePool (H);
  }

  XdiagPrint (Detail);                               // v3.4：紀錄器新事件（Detail 時加 Hub 埠快照）
  if (Detail) {
    XhciSlotDump ();                                 // v3.4：xHCI slot 表
  }

  if (!Quiet || Changed) {
    ReportUsbStorage ();
  }

  if (mEnumRound == ENUM_FULL_ROUNDS) {              // v3.5：進入熱插拔觀察期
    Log (C_CYAN, "USB2 S9 hot-plug watch %us (new events only)", (UINT32)((ENUM_TOTAL_ROUNDS - ENUM_FULL_ROUNDS) * 4));
  }

  if (mEnumRound >= ENUM_TOTAL_ROUNDS) {
    gBS->SetTimer (Event, TimerCancel, 0);
    Log (C_CYAN, "USB2 S9 watch end (UsbIo n=%u)", (UINT32)N);
  }
}

//
// v3.1：S9 各層是否真的起來。ConnectController 成功只代表至少有一個驅動接上（可能只有 NonDiscoverable 包裝層）。
//   PciIo＝NonDiscoverablePciDeviceDxe 已接；Usb2Hc＝KlimtXhciDxe Start 成功；GetState=1（Operational）；
//   USBCMD b0（RS）=1 且 USBSTS b0（HCH）=0＝控制器真的在跑。mHandedOver 只在 Usb2Hc 出現後才設。
//
STATIC
VOID
XhciLayerReport (
  IN CONST CHAR8  *Tag,
  IN EFI_STATUS   Cs
  )
{
  VOID                  *Pio;
  EFI_USB2_HC_PROTOCOL  *Hc;
  EFI_USB_HC_STATE      St;
  UINT32                StV;
  UINT32                Cmd;
  UINT32                Sts;
  UINT32                Sig;

  Pio = NULL;
  Hc  = NULL;
  StV = 0xFF;
  (VOID)gBS->HandleProtocol (mXhciHandle, &gEfiPciIoProtocolGuid, &Pio);
  if (!EFI_ERROR (gBS->HandleProtocol (mXhciHandle, &gEfiUsb2HcProtocolGuid, (VOID **)&Hc)) && (Hc != NULL)) {
    if (!EFI_ERROR (Hc->GetState (Hc, &St))) {
      StV = (UINT32)St;
    }
  } else {
    Hc = NULL;
  }

  if ((Hc != NULL) && !mHandedOver) {
    mHandedOver = TRUE;
    mPsLogs     = 40;                                // 交接後不再逐筆印 PORTSC 變化
  }

  Cmd = Rd (mXhciOp);
  Sts = Rd (mXhciOp + 0x04);
  Sig = ((Pio != NULL) ? 1u : 0u) | ((Hc != NULL) ? 2u : 0u) | ((StV & 0xFF) << 8) | ((Cmd & (BIT0 | BIT1)) << 16) |
        ((Sts & (BIT0 | BIT2 | BIT12)) << 18);       // v3.4 F5：RS/HCRST＋HCH/HSE/HCE 任一改變都要印
  if ((Tag[0] == 'l') && (Sig == mLayerSig)) {       // v3.2：每輪的 layer 行只在狀態改變時印
    return;
  }

  mLayerSig = Sig;
  Log (((Hc != NULL) && (StV == (UINT32)EfiUsbHcStateOperational)) ? C_GREEN : C_RED,
       "USB2 S9 %a %r pciio=%a usb2hc=%a st=%u", Tag, Cs, (Pio != NULL) ? "Y" : "N", (Hc != NULL) ? "Y" : "N", StV);
  Log ((((Cmd & BIT0) != 0) && ((Sts & BIT0) == 0)) ? C_GREEN : C_RED, "USB2 S9 xhci cmd=%08x sts=%08x rs=%u hch=%u",
       Cmd, Sts, Cmd & BIT0, Sts & BIT0);
}

//
// v3.0 S9：把 xHCI 交給 EDK2。
//
STATIC
VOID
XhciHandover (
  VOID
  )
{
  EFI_STATUS  S;
  UINTN       Size;
  UINT32      Db;
  UINT32      Rt;

  if (!mHostReady || mXhciRegistered) {
    return;
  }

  Size = XhciBarSize (&Db, &Rt);
  S    = RegisterNonDiscoverableMmioDevice (NonDiscoverableDeviceTypeXhci, NonDiscoverableDeviceDmaTypeNonCoherent,
                                            NULL, &mXhciHandle, 1, (UINTN)XHCI_BASE, Size);
  Log (EFI_ERROR (S) ? C_RED : C_WHITE, "USB2 S9 xHCI reg %r db=%x rt=%x size=%x", S, Db, Rt, (UINT32)Size);
  if (EFI_ERROR (S)) {
    return;
  }

  mXhciRegistered = TRUE;
  S               = gBS->ConnectController (mXhciHandle, NULL, NULL, TRUE);
  XhciLayerReport ("connect", S);                    // v3.1：PciIo／Usb2Hc／GetState／USBCMD／USBSTS
  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnEnumReport, NULL, &mEnumEvent))) {
    gBS->SetTimer (mEnumEvent, TimerPeriodic, 40000000);   // 每 4 s：8 輪完整＋30 輪熱插拔觀察（v3.5）
  }
}
#endif

STATIC
VOID
EFIAPI
OnTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  mTimerEvent = NULL;
  if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag))) {
    mDiag = NULL;
  }

  Log (C_CYAN, "USB2 DRV V4.5 hotplug enum=%u vcyc=%u keep@ebs=%u reattach=%u vbtest=%u", (UINT32)KLIMT_USB_XHCI_ENUM, (UINT32)KLIMT_USB_VBUS_CYCLE, (UINT32)KLIMT_USB_KEEP_AT_EBS, (UINT32)KLIMT_USB_REATTACH, (UINT32)KLIMT_USB_VBUS_TEST);
  //
  // v3.7 B27：EBS 事件改在碰任何硬體之前註冊（v3.4 F3 的「先能關 VBUS 才開 VBUS」更進一步）。
  // HostBringup 會動 NXP EN 腳／NXP 模式／PHY／IPPC；以前若它中途失敗而提早 return，這些就沒人在 EBS 還原。
  // OnExitBootServices 每一項都有自己的旗標保護，部分狀態也能安全處理。
  //
  if (EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnExitBootServices, NULL,
                                     &gEfiEventExitBootServicesGuid, &mEbsEvent)))
  {
    mEbsEvent = NULL;
    Log (C_RED, "USB2 EBS event fail -> USB not started (no restore guarantee)");
    return;
  }

  mHostReady = HostBringup ();
  if (!mHostReady) {
    return;                                          // 控制器沒起來就不動 Type-C／OTG
  }

  CpProbe ();                                        // v1.6：I2C5／SC858x 只讀診斷（ID 正確才允許寫）
  RptrProbe ();                                      // v2.0：兩顆 eUSB2 中繼器交接狀態
  XhciPortProbe ();                                  // v2.0：xHCI 埠子狀態
#if KLIMT_USB_XHCI_ENUM
  XhciHandover ();                                   // v3.2：先交給 XhciDxe（其 HCRST 在 Hub 上電前完成）
#endif
  TypeCStart ();                                     // v3.7：EBS 事件已在函式開頭建立                                     // v3.2：之後才開 VBUS → Hub 在控制器運作中才接上
  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnMonitor, NULL, &mMonEvent)) &&
      !EFI_ERROR (gBS->SetTimer (mMonEvent, TimerPeriodic, MON_PERIOD_100NS)))
  {
    Log (C_CYAN, "USB2 DONE (monitor 500ms, EBS -> OTG off + role Rd)");
  } else {
    Log (C_RED, "USB2 DONE w/o monitor (no hot-plug; EBS still turns OTG off)");
  }

#if KLIMT_USB_VBUS_TEST
  //
  // v4.1：VBUS 自我測試。先用 relative one-shot 等 8 s（讓 OTG／列舉穩定、不阻塞本 callback），
  // OnVbusTest 第一拍再把自己改成每 1 s 的 periodic。
  //
  mVtStage = 1;
  mVtTick  = 0;
  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnVbusTest, NULL, &mVtEvent))) {
    gBS->SetTimer (mVtEvent, TimerRelative, 25ULL * 1000 * 1000 * 10);  // +25 s one-shot（避開 PM3 探針約 30 s 的 USB 讀取）
    Log (C_CYAN, "USB2 VBUS TEST3 armed (W1/W2/W3 fix check, G1/G2). Use log stick (no BOOTAA64).");
  }
#endif
}

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mArmed) {
    return;
  }

  mArmed = TRUE;
  gBS->CloseEvent (Event);
  mRtbEvent = NULL;
  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnTimer, NULL, &mTimerEvent))) {
    gBS->SetTimer (mTimerEvent, TimerRelative, USB_DELAY_100NS);
  }
}

EFI_STATUS
EFIAPI
KlimtUsbDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  KlimtQuietInit ();
  gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &mRtbEvent);
  return EFI_SUCCESS;
}
