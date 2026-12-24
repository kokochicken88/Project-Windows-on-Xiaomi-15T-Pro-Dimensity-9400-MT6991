/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtAudProbeDxe v0.13（2026-12-08）—— 音量＋不再觸發任何聲音（Boot Menu 用音量鍵移動時會誤觸錄音）。
    播放 klimt.wav（「給愛麗絲」）、1 kHz 測試音、錄 3 秒再播出，全部改由 Boot Menu（KlimtBootApp v0.7）的
    「Speaker / Microphone Test」頁經 KLIMT_AUDIO_PROTOCOL rev 2（Include/Protocol/KlimtAudio.h）呼叫：新增 PlayFile、
    RecordPlayback、IsReady（I2C0＋兩顆功放探測完成才 TRUE）。音訊引擎、錄音、開機提示音本身完全沒改。

  （以下為 v0.12 說明）
  KlimtAudProbeDxe v0.12（2026-10-17）—— 錄音機：閒置時按住音量＋ → 錄 3 秒（頂／底兩顆數位麥克風）→ 自動用喇叭播出。

  v0.12：aud11 實機麥克風首次收音：pk24 吼叫 20～22 b、安靜 11～12 b（差 50 dB 以上），UL0/UL1_SRC_MON 低 24 位隨聲音變化；
  UEFI 交接時腳位 178/179＝m7、14＝m5、23/24＝m1、1＝m0 輸出低（都不是麥克風功能）。本版把探針改成錄音：
    - 錄音：照 v0.11 開腳位與 AFE 錄音路徑，在 TPL_CALLBACK 忙等迴圈每 2 ms 讀 VUL9_CUR，把 SRAM 環（5760 幀、120 ms）
      的新幀搬進 DRAM（S24 符號延伸後轉 S16、L＝UL0、R＝UL1），共 3 s（144000 幀）；100 ms 無進度就中止。
    - 後製：各聲道減去直流平均，依峰值自動增益（目標 −1 dBFS、最多 32 倍）。
    - 播放：還原腳位與 AFE 後，交給 PlayPcm（48 kHz 立體聲）；播放中短按加音量、按住停止照舊。

  （以下為 v0.11 說明）
  v0.11（2026-10-17）—— 麥克風探針加上數位麥克風供電與腳位切換（照 Android 錄音中的實測狀態）。

  v0.11：B 案 v5 dmesg 證實 klimt 無 MT6681（`codec probe fail, bypass codec driver`）；DT 的 AFE pinctrl 顯示麥克風是
  三顆數位麥克風直連 AFE。B 案 v6 實測 Android 錄音中腳位（idle→rec）：GPIO1 out0→out1（底麥克風電源，與 RT5133 致能共用）、
  GPIO14 out0→out1（頂麥克風電源）、GPIO38 不變（背麥克風未用）、GPIO178/179 m0→m1（DMIC1/2）、GPIO23/24 m0→m4（DMIC3/4）、
  GPIO58 m0→m1（AFE 唯一經 Linux 認領）；GPIO25/26 恆為 m1（非麥克風）。本版在 MicProbe 前後：保存 7 支腳的
  模式／方向／輸出 → 切介面腳模式 → 拉高兩支電源腳 → 等 30 ms → 原 AFE 錄音流程 → 先關電源再還原腳位。
  GPIO 寫法沿用 KlimtUsbDxe 實機驗證：DOUT／DIR 用 SET(+4)／CLR(+8)，MODE 讀改寫（每腳 4 位元）。下拉電阻（IOCFG）本版不動。

  （以下為 v0.10 說明）
  v0.10（2026-10-17）—— 麥克風探針：閒置時按住音量＋ 1 秒，照 Android 實錄設定錄音路徑並檢查資料。

  v0.10：B 案 v3／v4 錄音實錄：類比麥克風 → 編解碼器（DT 無 MT6681 節點、SPMI 上只有 MT6363／MT6373／MT6316×4／MT6685／
  MT6379，錄音時沒有任何 PMIC 整組變化 → 推定編解碼器由音訊 DSP 韌體控制）→ MTKAIF v4 → AFE ADDA UL0／UL1（IIR、SRC）→ CM1
  → CONN048／049 → VUL9 DMA（SRAM 0x1A119000～0x1A1243FF）。播放中快照：VUL9_CON0＝10330A49（bit28＝DMA 開，追蹤沒錄到）、
  CM1_CON0＝02120A85（bit0）、UL0/UL1_SRC_MON 非 0。本版不碰編解碼器（匯流排未知），只設定 AFE 端：
    - 先把 9 個 MTKAIF／ADDA 設定暫存器對齊 Android 快照（不同才寫並印出）；topck CLK_CFG 0xD0 照 Android 清 bit7／bit15（0xD8）。
    - 套用 mMicStart（由錄製檔程式化產生，58＋1 筆）→ SRAM 填 0xDEADBEEF 標記 → 設 CM1 bit0、VUL9 bit28。
    - 每 250 ms 共 4 次：DMA 寫入字數、以 S32／S24 解讀的峰值位數、VUL9_CUR、UL0/UL1_SRC_MON；之後全部還原。
  判讀：new 滿＋峰值隨說話變大＝編解碼器在送資料；new 滿但峰值 0＝DMA 有跑、編解碼器沒送；new=0＝AFE 端沒跑起來。

  （以下為 v0.9 說明）
  v0.9（2026-10-14）—— 音訊引擎：持續串流、正弦波、音量、開機提示音、播放 klimt.wav、KLIMT_AUDIO_PROTOCOL。

  v0.9：aud8 喇叭首次出聲（DL_24CH_CON0 bit31＝DMA 開啟；s4b 0/23＝設定暫存器交接即與 Android 相同）。格式定案：
  DL_24CH_CON0[12:8]=10（MTK FS 表 48 kHz）、[1:0]=2 且 bit2=0（MTK 共用層 S32_LE 的 hd_audio=2/hd_align=0），實測
  384,000 B/s ＝ 48 kHz × 2 聲道 × S32_LE。本版：
    - 串流引擎：16 KB SRAM 環（2048 幀＝42.7 ms），TPL_NOTIFY 每 5 ms 讀 DL_24CH_CUR、把播過的區段補新資料；音源結束後補靜音，
      整環都是靜音才停（交給 TPL_CALLBACK 關功放與還原）。補充回呼不印 log、不碰 I2C。
    - 正弦波：1024 點查表＋線性內插（定點，無浮點）；每個音頭尾 5 ms 淡入淡出。
    - 音量 0～10：0 靜音、1～10＝−40～−6 dBFS；上限刻意 −6 dB（UEFI 無 Android 的喇叭保護演算法）。預設 6（−20 dB）。
    - 開機提示音：ReadyToBoot 後 6 s 探針完成即播 C6-E6-G6 琶音（KLIMT_AUD_CHIME 設 0 可關）。
    - 音量＋：閒置短按＝播放（隨身碟等任一 FAT 根目錄有 klimt.wav 就播，否則 1 kHz 1 秒）；播放中短按＝音量＋1（10 之後回 1）；
      按住 1 秒＝停止。klimt.wav 支援 PCM 16 bit、單／雙聲道、任何取樣率（線性內插重取樣到 48 kHz）、上限 32 MB。
    - KLIMT_AUDIO_PROTOCOL（GUID 定義於本檔）：PlayTone／PlayPcm16／Stop／SetVolume／GetStatus；呼叫端 TPL 須 ≤ TPL_CALLBACK，
      PlayPcm16 的緩衝在播放期間須保持有效。

  （以下為 v0.8 說明）
  v0.8（2026-10-13）—— 補 DMA 開啟位元（DL_24CH_CON0 bit31）＋設定暫存器對齊 Android 播放快照。

  v0.8：aud7 實機 s1～s7 全部通過、未卡死（證實 aud6 卡死＝時脈開前碰 SRAM），兩顆功放 33 筆寫入 OK、ETDM_OUT4 已啟用
  （MON 在變），但 DMA STUCK（DL_24CH_CUR 0→0）。B 案 v2 播放中快照：AFE_DL_24CH_CON0＝0x82330A6A，比追蹤到的最後寫入
  0x02330A6A 多 bit31（DMA 開啟；追蹤沒錄到，推定由音訊 DSP 直接寫）；CUR＝0x1A11CD40 在緩衝內移動。本版：
    - 啟用 ETDM 之前，把追蹤沒寫、但播放中有特定值的設定暫存器對齊快照（ETDM_OUT4_CON1～3、5～8；ETDM_IN4_CON5～8；
      ETDM_4_7_COWORK_CON1；DL_24CH 0x4644；CONN116／117 其餘子暫存器清 0），逐一比對、不同才寫並印出；停止時一併還原。
    - 路由接好後設 DL_24CH_CON0 bit31（s8）；停止時先關功放、再清 bit31、再走停止序列。

  （以下為 v0.7 說明）
  v0.7（2026-10-13）—— 修 v0.6 疑似卡死：SRAM 改在音訊時脈打開後才碰；每步印 s1～s7 標記。

  v0.7：aud6 實機 log 無任何按鍵／AUD SPK 行（最後一筆 BAT 218.554 s），疑似按下後卡死、未寫入隨身碟的行遺失。
  v0.6 在寫 AUDIO_TOP 開時脈「之前」就讀寫 SRAM 0x1A119000 做測試；Android 只在 TOP 全開之後才碰 SRAM。
  時脈關閉時存取 SRAM 可能使匯流排無回應（暫存器則否：aud5 讀關閉區塊只得 0）。本版：
    - SRAM 寫讀測試移到 mAfeStart1（含 TOP=0、ENGEN）之後；失敗就立刻 SpkStop 還原。
    - 各步驟前印 `AUD SPK s1`～`s7`（螢幕逐行同步刷新）→ 若仍卡住，螢幕最後一行即卡點。

  （以下為 v0.6 說明）
  v0.6（2026-10-10）—— 按音量＋：喇叭出聲測試（照 Android 實錄序列），3 秒後自動停止並還原。

  v0.6 依據：B 案 v2 錄製（klimt_b2.tar，冷啟動鈴聲經喇叭播放兩次，序列完全相同）：
    - AFE 193 筆寫入（1a110000.mt6991-afe-pcm）：開始 #0～#56、停止 #57～#96；本版照抄其中 DL_24CH→ETDM_OUT4
      的部分（略過 ADDA UL、VUL3 回授擷取、IRQ 設定）。DMA 緩衝在 AFE 內部 SRAM 0x1A119000～0x1A11CFFF（16 KB，硬體循環播放）。
    - 功放 0-006c／0-006d 各 33 筆：0x17～0x31、0x77（＝sipa.bin T0 情境 0）→ 0x09、0x14、0x15、0x16、0x12 → 0x13=2B84、
      0x17、0x11=0069；停止 0x13=2B81。左右只差 0x15（8808／8848）、0x16（101B／1B10）。
    - topckgen：Android 由時脈驅動直接寫（追蹤看不到）→ 依 clk-mt6991.ko 核實：0x20C bit0＝apll12_div_i2sin0 關閉位元
      （UEFI 交接 0x3FFF＝全關）、bit16＝ck_apll_i2sin0_m_sel（0 aud_1/APLL1、1 aud_2/APLL2）；Android 用 APLL2。
    - 方波 0x06060606／0xF9F9F9F9（每 32 個 32 位元字翻轉）：不論 DMA 解讀為 16／24／32 位元皆約 ±4.7% 方波。

  （以下為 v0.5 說明）

  v0.5：aud4 實機 SineGen CON0 寫 0x100 讀回 0（MISMATCH），音量＋觸發正常。AFE 暫存器表含安全架構：
  AFE_SECURE_CON0/1（0x5624/0x5628）、AFE_SE_SECURE_CON0～3（0x5630～0x563C）、AFE_SE_PROT_SIDEBAND0～3（0x5640～0x564C）、
  AFE_SE_DOMAIN_SIDEBAND0～5（0x5650～0x5664）→ 推測部分暫存器只准安全世界寫。本版按音量＋後：
    1) 唯讀印出上述 16 個安全暫存器；
    2) 重做 SineGen CON0 寫入／讀回／還原（同 v0.4）；
    3) 新增 ETDM_OUT4_CON0（0x1A111580）對照：只改 CH_NUM[27:23]（2→1 聲道），EN 維持 0（不輸出），讀回後立刻還原。
  判讀：ETDM 成功＋SineGen 失敗＝SineGen 為安全專用；兩者都失敗＝整個 AFE 寫入受阻（需 B 案 trace）。

  （以下為 v0.4 說明）

  v0.4：新增「按音量＋鍵後，對 AFE SineGen 產生器做寫入／讀回自測」——只碰已 100% 逆出欄位的 AFE_SINEGEN_CON0（0x1A110020），
  不選輸出埠、不碰路由矩陣、不碰 ETDM、不碰時脈／電源域（實機 aud3 已證全開）、不碰功放。流程：
    1) 每 200 ms 讀 GPIO60（音量＋，低電位＝按下）；按下才做一次，放開後可再觸發。
    2) 讀回 CON0 原值 → 寫 48 kHz（[16:12]=0）＋ch1/ch2 振幅 1/128（[11:8]=[23:20]=0，最小）＋sel Out（bit8） → 讀回確認。
    3) 清 enable 位（bit26=1）停用、把 CON0 寫回原值還原。全程只動 CON0 一個暫存器，寫前後都讀回印出。
  用途：驗證「UEFI 能寫 AFE 且 SineGen 欄位正確」。注意：**本版不會從喇叭聽到聲音**（未接路由到 ETDM_OUT4、未開功放）；
  那屬 B 案，需 Android ftrace 錄原廠 ETDM／APLL／功放 scene 的暫存器軌跡後再做。

  （以下為 v0.3 說明）

  v0.3：新增 AFE 狀態段（全部唯讀）：
    - 電源域：scpsys（power-controller@1c004000，mediatek,mt6991-scpsys-hwv）資料表每筆 0x2D8、控制暫存器在名稱 +0x18；
      以 ssusb-p0＝0xE1C、ssusb-dp-phy-p0＝0xE18（USB 驅動實機讀過）校準 → 第 15 號 audio＝0xE4C、adsp-infra＝0xE58、adsp-ao＝0xE5C。
      PWR_CON：b0 RST_B、b1 ISO、b2 PWR_ON、b3 PWR_ON_2ND、b30／b31 ACK（USB 交接值 C200000D＝開）。
    - 時脈（clk-mt6991.ko mtk_mux，以 ck_i2c_west_sel 校準）：topckgen 0xE0：ck_aud_1 [0] gate b7、ck_aud_2 [8] gate b15、
      ck_adsp [16] gate b23；FENC 0x274 b11／b10／b9；ck_apll_*_m_sel 在 0x20C（印原始值）。
      VLP 0xA0：audio_h [1:0] g7、aud_engen1 [9:8] g15、aud_engen2 [17:16] g23、aud_intbus [25:24] g31；FENC 0x3A0 b27／26／25／24。
    - AFE（0x1A110000，暫存器表由驅動傾印函式逆出 1646 筆）：只在三個電源域都開、aud_intbus 閘開且 FENC 在輸出時，
      才讀 AUDIO_TOP_CON0～4（0x00～0x10）、AUDIO_ENGEN_CON0（0x14）、ETDM_OUT4／5／6_CON0（0x1580／0x15C0／0x1600）；否則跳過。

  （以下為 v0.2 說明）

  v0.2：aud1 實機兩顆功放都讀到 0x00～0x06、在 0x07 NACK（v0.1 遇錯即返回，前 7 個值沒印出——已修）。
  逆向 sia91xx.ko：晶片表 .rodata+0x1BCC（每筆 0x34）、名稱表 .rodata+0x1310（8 位元組指標）→ sia9187＝型別 19：
  暫存器位址 8 bit、**資料 16 bit**、**晶片 ID 在暫存器 0x06，合法範圍 0x5D80～0x5D90**（sipa_regmap_check_chip_id）；
  sipa_readable_register 一律回 1。初始化／場景暫存器表來自韌體檔 sipa.bin（request_firmware，含 CRC 與版本檢查）。
  本版：每個暫存器各讀 2 bytes（0x00～0x0F，讀不到印 ----），以大端與小端兩種組法核對 0x06 的晶片 ID。仍然只讀。

  （以下為 v0.1 說明）

  硬體（live DT＋vendor_dlkm 模組確認）：
    - 喇叭功放 2 顆 SIA9187（si,sia91xx，si_pa_type "sia9187"）：i2c@13130000（alias i2c0）位址 0x6C（L，ch0）、0x6D（R，ch1）。
      L：reset GPIO91、irq GPIO39、spksw GPIO210；R：reset GPIO174、irq GPIO94、status GPIO44。
      驅動 sia91xx.ko 的 sia91xx_detect_chip 以讀暫存器 0x00～0x07 判斷晶片（log 格式印這 8 個值）。
    - i2c0 時脈：DT clocks＝<wrap_w 1>＝impw_i2c0_i2c → 父 id0 impw_i2c0＝imp_iic_wrap_w 0x131B0000 bit0
      （與 i2c6 bit2、i2c10 bit3 同區塊）；上游 ck_i2c_west_sel。接腳 GPIO99＝SCL0、GPIO100＝SDA0（MODE 0x1002D3C0 [15:12]／[19:16]）。
    - 音效卡 mt6991-mt6681-sound：mediatek,spk-i2s＝<0x19 0x18>；AFE 系統 syscon 0x1A110000（本版不碰：時脈狀態未知）。
    - 編解碼器 MT6681 為 I2C 裝置（mt6681-core「MT6681 PMIC I2C Driver」），live DT 無對應節點 → 本版不碰。

  行為：ReadyToBoot 後 6 s：印 6 支 GPIO 的交接狀態（MODE／DIR／DOUT／DIN，唯讀）→ KlimtI2cPrepare(i2c0)
  （上游沒開就完全不碰）→ 讀兩顆功放暫存器 0x00～0x07。**只讀**；不呼叫任何寫入 API、不動 GPIO。
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/KlimtI2cLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include <Protocol/KlimtDiag.h>
#include <Protocol/SimpleFileSystem.h>

#define AUD_DELAY_S   6
STATIC BOOLEAN  mAudReady = FALSE;                // v0.13：OnTimer 探測完 I2C0／功放後才 TRUE
#define GPIO_BASE     0x1002D000UL             // DIR +0x000、DOUT +0x100、DIN +0x200、MODE +0x300（實測過 GPIO72／93／104／176）
#define SPM_BASE      0x1C004000UL             // scpsys（USB 驅動讀過 0xE18／0xE1C）
#define SPM_AUDIO     0xE4C                    // 第 15 號 "audio"（AFE power-domains <0x25 0x0f>）
#define SPM_ADSPINF   0xE58                    // "adsp-infra"
#define SPM_ADSPAO    0xE5C                    // "adsp-ao"
#define CK_BASE       0x10000000UL             // topckgen（USB 讀過 0xC0／0x274）
#define CK_CFG_AUD    0x0E0
#define CK_FENC       0x274
#define CK_MSEL       0x20C                    // ck_apll_i2sin*／i2sout*／fmi2s／tdmout_m_sel
#define VLP_BASE      0x1C016000UL             // VLP cksys（USB 讀過 0x90／0x3A0）
#define VLP_CFG_AUD   0x0A0
#define VLP_FENC      0x3A0
#define AFE_BASE      0x1A110000UL
#define AFE_SINEGEN_CON0  0x20                  // 逆自 snd-soc-mt6991-afe.ko sgen put（欄位 100% 確定）
#define AFE_ETDM_OUT4_CON0 0x1580               // 預設 0x009FF800：EN b0=0、CH_NUM[27:23]=1（2 聲道）
#define AFE_SEC_FIRST     0x5624                // AFE_SECURE_CON0 起，至 AFE_SE_DOMAIN_SIDEBAND5 0x5664（含 0x562C 空位）
#define AFE_DL24_CUR      0x462C
#define AFE_ETDM_OUT4_MON 0x15A8
#define SPK_SRAM          0x1A119000UL          // DL_24CH 緩衝（AFE 內部 SRAM，16 KB）
#define SPK_RING_FRAMES   2048                  // 16 KB ÷ 8 bytes（S32 立體聲）＝42.7 ms
#define SPK_RATE          48000
#define SPK_FADE          240                   // 5 ms 淡入淡出
#define SPK_CHUNK         256
#define SPK_TICK_100NS    (5 * 10 * 1000)       // 補充週期 5 ms（實際受計時器解析度限制）
#define SPK_WAV_MAX       (32U * 1024 * 1024)
#define KLIMT_AUD_CHIME   1                     // 開機提示音（0＝關）
#define MIC_RING          0x1A119000UL          // VUL9 緩衝（與 DL_24CH 共用 SRAM，不可同時用）
#define MIC_WORDS         ((0x1A124400UL - MIC_RING) / 4)
#define MIC_MARK          0xDEADBEEFU
#define MIC_RING_FRAMES   (MIC_WORDS / 2)        // 立體聲 32 bit：5760 幀＝120 ms
#define REC_MS            3000
#define REC_FRAMES        (REC_MS * 48)          // 48 kHz
#define GP_DIR(p)         (GPIO_BASE + 0x000 + 0x10 * ((p) / 32))
#define GP_DOUT(p)        (GPIO_BASE + 0x100 + 0x10 * ((p) / 32))
#define GP_MODE(p)        (GPIO_BASE + 0x300 + 0x10 * ((p) / 8))
#define GP_BIT(p)         (1U << ((p) % 32))
#define GP_MSH(p)         (((p) % 8) * 4)
#define CK_CFG_D0         0x0D0                 // topck：錄音時 Android 先 SET 0xD4 再 CLR 0xD8 的 bit7／bit15
#define CK_AUDDIV_PDN     0x20C                 // topckgen：bit0 apll12_div_i2sin0 關閉、bit16 i2sin0 m_sel（1＝APLL2）
#define CK_AUDDIV_I2SIN0  0x214                 // [7:0] i2sin0 除數（只讀出記錄）

typedef struct {
  UINT32    Off;
  UINT32    Val;
} AFE_W;

typedef struct {
  UINT32    Hz;                                 // 0＝休止符
  UINT32    Ms;
} SPK_NOTE;

STATIC CONST SPK_NOTE  mChime[] = { { 1047, 110 }, { 1319, 110 }, { 1568, 240 } };    // C6-E6-G6
STATIC CONST SPK_NOTE  mTest[]  = { { 1000, 1000 } };

STATIC
EFI_STATUS
PlayNotes (
  IN CONST SPK_NOTE  *N,
  IN UINTN           Cnt
  );

// Android 實錄 #0～#25（略 #3～#5 ADDA UL、#17～#18 VUL3）
STATIC CONST AFE_W  mAfeStart1[] = {
  { 0x0038, 0x00000374 }, { 0x0098, 0x00000020 }, { 0x03DC, 0xC000000F },
  { 0x13C0, 0x109FF802 }, { 0x13C4, 0x80098465 }, { 0x13C8, 0x0C10C462 }, { 0x13CC, 0x15F80000 }, { 0x13D0, 0x00A00100 }, { 0x13E4, 0x00001800 },
  { 0x1580, 0x109FF800 }, { 0x1590, 0x0A000445 }, { 0x1690, 0x88B2A008 },
  { 0x4624, 0x1A119000 }, { 0x4634, 0x1A11CFFF },
  { 0x0060, 0x00000001 },
  { 0x0010, 0x00000000 }, { 0x0000, 0x00000000 }, { 0x0004, 0x00000000 }, { 0x0008, 0x00000000 }, { 0x000C, 0x00000000 },
  { 0x0014, 0x00000001 },
};
// #26～#36
STATIC CONST AFE_W  mAfeStart2[] = {
  { 0x4624, 0x1A119000 }, { 0x4634, 0x1A11CFFF }, { 0x4620, 0x00000000 }, { 0x4630, 0x00000000 },
  { 0x4640, 0x02330068 }, { 0x4640, 0x02330A68 }, { 0x4640, 0x02330A6A },
  { 0x0038, 0x00000375 }, { 0x0014, 0x00000009 },
  { 0x13C0, 0x109FF803 }, { 0x1580, 0x109FF801 },
};
// #37～#40、#49～#50（功放設定之後）
STATIC CONST AFE_W  mAfeStart3[] = {
  { 0x4640, 0x02330A0A }, { 0x4640, 0x02030A0A }, { 0x2F04, 0x00400000 }, { 0x2F24, 0x00800000 },
  { 0x4640, 0x02030A6A }, { 0x4640, 0x02330A6A },
};
// 停止 #59～#65（略 VUL3、IRQ）；之後再把所有動過的暫存器寫回原值
STATIC CONST AFE_W  mAfeStop[] = {
  { 0x2F04, 0x00000000 }, { 0x2F24, 0x00000000 }, { 0x13C0, 0x109FF802 }, { 0x1580, 0x109FF800 },
  { 0x0014, 0x00000001 }, { 0x0038, 0x00000374 }, { 0x0014, 0x00000000 },
};
// Android 錄音冷啟動實錄（klimt_b3.tar）#58～#130，剔除 ETDM／DL_24CH／VUL3／IRQ／APLL2 tuner（喇叭共用或無關）
STATIC CONST AFE_W  mMicStart[] = {
  { 0x0098, 0x00000020 }, { 0x0BD4, 0x7FFF0412 }, { 0x0C54, 0x7FFF0412 }, { 0x0CD4, 0x7FFF0412 },
  { 0x0060, 0x00000001 }, { 0x0010, 0x00000000 }, { 0x0000, 0x00000000 }, { 0x0004, 0x00000000 }, { 0x0008, 0x00000000 },
  { 0x000C, 0x00000000 }, { 0x0014, 0x00000001 }, { 0x1288, 0x00000052 }, { 0x1290, 0x00000050 },
  { 0x0C6C, 0x00000000 }, { 0x0C70, 0x00003FB8 }, { 0x0C74, 0x3FB80000 }, { 0x0C78, 0x3FB80000 },
  { 0x0C7C, 0x0000C048 }, { 0x0C50, 0x00060400 }, { 0x0C50, 0x04060400 }, { 0x0C50, 0x04060402 },
  { 0x0C50, 0x04260402 }, { 0x0C50, 0x04660402 }, { 0x0C6C, 0x00000000 }, { 0x0C70, 0x00003FB8 },
  { 0x0C74, 0x3FB80000 }, { 0x0C78, 0x3FB80000 }, { 0x0C7C, 0x0000C048 }, { 0x0BEC, 0x00000000 },
  { 0x0BF0, 0x00003FB8 }, { 0x0BF4, 0x3FB80000 }, { 0x0BF8, 0x3FB80000 }, { 0x0BFC, 0x0000C048 },
  { 0x0BD0, 0x00060400 }, { 0x0BD0, 0x04060400 }, { 0x0BD0, 0x04060402 }, { 0x0BD0, 0x04260402 },
  { 0x0BD0, 0x04660402 }, { 0x4F14, 0x1A119000 }, { 0x4F24, 0x1A1243FF }, { 0x4F10, 0x00000000 },
  { 0x4F20, 0x00000000 }, { 0x4F30, 0x00100A48 }, { 0x4F30, 0x00100A49 }, { 0x0014, 0x00000003 },
  { 0x0C54, 0x7FFF0402 }, { 0x0C50, 0x04670402 }, { 0x0C50, 0x04670403 }, { 0x0BD4, 0x7FFF0402 },
  { 0x0BD0, 0x04670402 }, { 0x0BD0, 0x04670403 }, { 0x0BB0, 0x02120000 }, { 0x0BB0, 0x02120A00 },
  { 0x0BB0, 0x02120A04 }, { 0x0BB0, 0x02120A84 }, { 0x2680, 0x00040000 }, { 0x26A0, 0x00010000 },
  { 0x4F30, 0x00300A49 }, { 0x4F30, 0x00330A49 },
};
// 要保存並還原的暫存器（時脈閘 AUDIO_TOP 與 SPM 請求放最後）
STATIC CONST UINT32  mMicSave[] = {
  0x0014, 0x0098, 0x0BB0, 0x0BD0, 0x0BD4, 0x0BEC, 0x0BF0, 0x0BF4, 0x0BF8, 0x0BFC, 0x0C50, 0x0C54, 0x0C6C, 0x0C70, 0x0C74, 0x0C78, 0x0C7C, 0x0CD4, 0x1288, 0x1290, 0x2680, 0x26A0, 0x4F10, 0x4F14, 0x4F20, 0x4F24, 0x4F30,
  0x0010, 0x0000, 0x0004, 0x0008, 0x000C, 0x0060
};
// MTKAIF／ADDA：播放與錄音快照都有特定值、追蹤沒寫（Android 開機時設定）→ 不同才寫
STATIC CONST AFE_W  mMicSync[] = {
  { 0x1194, 0x00707063 }, { 0x1198, 0x00000730 }, { 0x11F4, 0x00707063 }, { 0x11F8, 0x00000730 },
  { 0x1280, 0x000000B0 }, { 0x1284, 0x000010B0 }, { 0x128C, 0x00E58336 }, { 0x1298, 0xF872F872 },
  { 0x129C, 0xF872F872 },
};
STATIC CONST UINT32  mMicSave2[] = { 0x1194, 0x1198, 0x11F4, 0x11F8, 0x1280, 0x1284, 0x128C, 0x1298, 0x129C };

// 追蹤沒寫、但 Android 播放中快照有特定值的設定暫存器（啟用 ETDM 前對齊；不同才寫）
STATIC CONST AFE_W  mAfeSync[] = {
  { 0x1584, 0x200184C5 }, { 0x1588, 0x04F00406 }, { 0x158C, 0x76543210 }, { 0x1594, 0x00000000 },
  { 0x1598, 0x55555555 }, { 0x159C, 0xAAAAAAAA }, { 0x15A0, 0xFEDCBA98 },
  { 0x13D4, 0x00000000 }, { 0x13D8, 0x55555555 }, { 0x13DC, 0xAAAAAAAA }, { 0x13E0, 0x40004000 },
  { 0x1694, 0x0022A300 }, { 0x4644, 0x00020000 },
  { 0x2F00, 0x00000000 }, { 0x2F08, 0x00000000 }, { 0x2F10, 0x00000000 }, { 0x2F14, 0x00000000 }, { 0x2F18, 0x00000000 },
  { 0x2F20, 0x00000000 }, { 0x2F28, 0x00000000 }, { 0x2F30, 0x00000000 }, { 0x2F34, 0x00000000 }, { 0x2F38, 0x00000000 },
};
// 要保存並還原的 AFE 暫存器（還原順序：先對齊過的設定、再資料路徑、最後時脈閘與 SPM 請求）
STATIC CONST UINT32  mAfeSave[] = {
  0x1584, 0x1588, 0x158C, 0x1594, 0x1598, 0x159C, 0x15A0, 0x13D4, 0x13D8, 0x13DC, 0x13E0, 0x1694, 0x4644,
  0x2F00, 0x2F08, 0x2F10, 0x2F14, 0x2F18, 0x2F20, 0x2F28, 0x2F30, 0x2F34, 0x2F38,
  0x4640, 0x2F04, 0x2F24, 0x4620, 0x4624, 0x4630, 0x4634,
  0x13C0, 0x13C4, 0x13C8, 0x13CC, 0x13D0, 0x13E4, 0x1580, 0x1590, 0x1690,
  0x0038, 0x0098, 0x03DC, 0x0014, 0x0000, 0x0004, 0x0008, 0x000C, 0x0010, 0x0060,
};
// 功放（Android 實錄順序；R 聲道 0x15／0x16 另代）
STATIC CONST UINT16  mAmpSeq[][2] = {
  { 0x17, 0x0418 }, { 0x18, 0x1AB3 }, { 0x19, 0x3E28 }, { 0x1A, 0x6C00 }, { 0x1B, 0x83EE }, { 0x1C, 0x8B40 }, { 0x1D, 0xEE80 },
  { 0x1E, 0x8000 }, { 0x20, 0x8122 }, { 0x23, 0x0288 }, { 0x24, 0x4800 }, { 0x25, 0x0800 }, { 0x26, 0x4000 }, { 0x27, 0x0004 },
  { 0x28, 0x2408 }, { 0x29, 0x6000 }, { 0x2A, 0x9664 }, { 0x2B, 0x910A }, { 0x2C, 0x0014 }, { 0x2D, 0x12FC }, { 0x2E, 0xC4BF },
  { 0x2F, 0x0000 }, { 0x30, 0x0000 }, { 0x31, 0x000B }, { 0x77, 0x100C },
  { 0x09, 0xFFFF }, { 0x14, 0x93A8 }, { 0x15, 0x8808 }, { 0x16, 0x101B }, { 0x12, 0x9D60 }, { 0x13, 0x2B84 },
  { 0x17, 0x0418 }, { 0x11, 0x0069 },
};
#define VOLUP_GPIO    60                        // DT gpio-keys：linux,code 0x73=KEY_VOLUMEUP，ACTIVE_LOW

#define C_WHITE   0x00FFFFFF
#define C_CYAN    0x0000FFFF
#define C_GREEN   0x0000FF00
#define C_YELLOW  0x00FFFF00
#define C_RED     0x00FF0000

STATIC CONST KLIMT_I2C_BUS  mI2c0 = {
  0x13130000UL,                                     // i2c@13130000（alias i2c0）
  0x131B0000UL, 0xE00, 0xE04, 0xE08, BIT0,          // imp_iic_wrap_w：impw_i2c0 bit0
  0x100000C0UL, BIT23, 0x10000274UL, BIT17, TRUE,   // 上游 ck_i2c_west_sel：gate b23、FENC b17（必要條件）
  0x1002D3C0UL, 12, 16,                             // GPIO99（SCL0）／100（SDA0）MODE
  400                                               // DT clock-frequency 400 kHz
};

typedef struct {
  UINT32         Gpio;
  CONST CHAR8    *Name;
} AUD_PIN;

STATIC CONST AUD_PIN  mPins[] = {
  { 91,  "L rst"   },
  { 39,  "L irq"   },
  { 210, "L spksw" },
  { 174, "R rst"   },
  { 94,  "R irq"   },
  { 44,  "R stat"  },
};

STATIC KLIMT_DIAG_PROTOCOL  *mDiag = NULL;
STATIC CONST EFI_GUID       mKlimtDiagGuid = KLIMT_DIAG_PROTOCOL_GUID;

STATIC
VOID
Log (
  IN UINT32       Color,
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  CHAR8    Buf[100];
  VA_LIST  Args;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);
  DEBUG ((DEBUG_INFO, "KlimtAud: %a\n", Buf));
  if (mDiag == NULL) {
    if (EFI_ERROR (gBS->LocateProtocol ((EFI_GUID *)&mKlimtDiagGuid, NULL, (VOID **)&mDiag))) {
      mDiag = NULL;
      return;
    }
  }

  if ((mDiag->Revision >= KLIMT_DIAG_PROTOCOL_REVISION) && (mDiag->PrintLine != NULL)) {
    mDiag->PrintLine (Color, Buf);
  }
}

/**
  唯讀：GPIO 的 MODE（4 bit）、DIR、DOUT、DIN。
**/
STATIC
VOID
LogPin (
  IN CONST AUD_PIN  *P
  )
{
  UINT32  G;
  UINT32  Bit;
  UINT32  Mode;

  G    = P->Gpio;
  Bit  = G % 32;
  Mode = (MmioRead32 (GPIO_BASE + 0x300 + (G / 8) * 0x10) >> ((G % 8) * 4)) & 0xF;
  Log (C_WHITE, "AUD GPIO%u %a md=%u dir=%u do=%u di=%u", G, P->Name, Mode,
       (MmioRead32 (GPIO_BASE + 0x000 + (G / 32) * 0x10) >> Bit) & 1,
       (MmioRead32 (GPIO_BASE + 0x100 + (G / 32) * 0x10) >> Bit) & 1,
       (MmioRead32 (GPIO_BASE + 0x200 + (G / 32) * 0x10) >> Bit) & 1);
}

/**
  唯讀：功放 16 bit 暫存器 0x00～0x0F，各自讀 2 bytes（讀不到的印 ----，不中斷），再核對 0x06 晶片 ID。
**/
STATIC
VOID
ProbeAmp (
  IN CONST CHAR8  *Ch,
  IN UINT8        Addr
  )
{
  UINT8          Reg;
  UINT8          R[2];
  UINT16         Be[16];
  UINT16         Le[16];
  BOOLEAN        Ok[16];
  UINT32         Nack;
  EFI_STATUS     Status;
  EFI_STATUS     First;
  KLIMT_I2C_ERR  E;
  CHAR8          Line[96];
  UINTN          n;
  UINTN          Half;
  UINTN          k;

  Nack  = 0;
  First = EFI_SUCCESS;
  ZeroMem (&E, sizeof (E));
  for (Reg = 0; Reg < 16; Reg++) {
    R[0]    = 0;
    R[1]    = 0;
    Status  = KlimtI2cWriteRead (&mI2c0, Addr, &Reg, 1, R, 2);
    Ok[Reg] = (BOOLEAN)!EFI_ERROR (Status);
    Be[Reg] = (UINT16)(((UINT16)R[0] << 8) | R[1]);
    Le[Reg] = (UINT16)(((UINT16)R[1] << 8) | R[0]);
    if (EFI_ERROR (Status)) {
      if (Nack++ == 0) {
        First = Status;
        KlimtI2cGetLastError (&E);
      }
    }
  }

  for (Half = 0; Half < 2; Half++) {
    n = AsciiSPrint (Line, sizeof (Line), "AUD SIA %a @%02x %02x:", Ch, Addr, (UINT32)(Half * 8));
    for (k = Half * 8; k < Half * 8 + 8; k++) {
      if (Ok[k]) {
        n += AsciiSPrint (Line + n, sizeof (Line) - n, " %04x", Be[k]);
      } else {
        n += AsciiSPrint (Line + n, sizeof (Line) - n, " ----");
      }
    }

    Log ((Nack == 16) ? C_RED : C_WHITE, "%a", Line);
  }

  if (Nack != 0) {
    Log ((Nack == 16) ? C_RED : C_YELLOW, "AUD SIA %a nack=%u/16 first %r intr=%04x fifo=%04x", Ch, Nack, First, E.IntrStat, E.FifoStat);
  }

  if (!Ok[6]) {
    Log (C_RED, "AUD SIA %a ID reg06 unreadable", Ch);
  } else if ((Be[6] >= 0x5D80) && (Be[6] <= 0x5D90)) {
    Log (C_GREEN, "AUD SIA %a ID %04x = SIA9187 (BE) OK", Ch, Be[6]);
  } else if ((Le[6] >= 0x5D80) && (Le[6] <= 0x5D90)) {
    Log (C_GREEN, "AUD SIA %a ID %04x = SIA9187 (LE byte order) OK", Ch, Le[6]);
  } else {
    Log (C_YELLOW, "AUD SIA %a ID be=%04x le=%04x not in 5D80-5D90", Ch, Be[6], Le[6]);
  }
}

STATIC
BOOLEAN
PwrOn (
  IN UINT32  V
  )
{
  return (BOOLEAN)(((V & (BIT31 | BIT30)) == (BIT31 | BIT30)) && ((V & (BIT2 | BIT0)) == (BIT2 | BIT0)) && ((V & BIT1) == 0));
}

/**
  唯讀：AFE 的電源域與時脈狀態；全部就緒才讀 AFE 本身。
**/
STATIC
VOID
AfeStatus (
  VOID
  )
{
  UINT32   Pa;
  UINT32   Pi;
  UINT32   Po;
  UINT32   Ck;
  UINT32   Cf;
  UINT32   Vl;
  UINT32   Vf;
  BOOLEAN  BusOk;

  Pa = MmioRead32 (SPM_BASE + SPM_AUDIO);
  Pi = MmioRead32 (SPM_BASE + SPM_ADSPINF);
  Po = MmioRead32 (SPM_BASE + SPM_ADSPAO);
  Log ((PwrOn (Pa) && PwrOn (Pi) && PwrOn (Po)) ? C_GREEN : C_YELLOW, "AUD PWR audio=%08x(%a) adsp-infra=%08x(%a) adsp-ao=%08x(%a)",
       Pa, PwrOn (Pa) ? "on" : "off", Pi, PwrOn (Pi) ? "on" : "off", Po, PwrOn (Po) ? "on" : "off");

  Ck = MmioRead32 (CK_BASE + CK_CFG_AUD);
  Cf = MmioRead32 (CK_BASE + CK_FENC);
  Log (C_WHITE, "AUD CK E0=%08x aud1 s%u g%u f%u aud2 s%u g%u f%u adsp s%u g%u f%u", Ck,
       Ck & 1, (Ck >> 7) & 1, (Cf >> 11) & 1, (Ck >> 8) & 1, (Ck >> 15) & 1, (Cf >> 10) & 1,
       (Ck >> 16) & 1, (Ck >> 23) & 1, (Cf >> 9) & 1);
  Log (C_WHITE, "AUD CK 274=%08x msel20C=%08x", Cf, MmioRead32 (CK_BASE + CK_MSEL));

  Vl = MmioRead32 (VLP_BASE + VLP_CFG_AUD);
  Vf = MmioRead32 (VLP_BASE + VLP_FENC);
  Log (C_WHITE, "AUD VLP A0=%08x h s%u g%u f%u e1 s%u g%u f%u e2 s%u g%u f%u bus s%u g%u f%u", Vl,
       Vl & 3, (Vl >> 7) & 1, (Vf >> 27) & 1, (Vl >> 8) & 3, (Vl >> 15) & 1, (Vf >> 26) & 1,
       (Vl >> 16) & 3, (Vl >> 23) & 1, (Vf >> 25) & 1, (Vl >> 24) & 3, (Vl >> 31) & 1, (Vf >> 24) & 1);

  BusOk = (BOOLEAN)(PwrOn (Pa) && PwrOn (Pi) && PwrOn (Po) && (((Vl >> 31) & 1) == 0) && (((Vf >> 24) & 1) == 1));
  if (!BusOk) {
    Log (C_YELLOW, "AUD AFE skip: power domain or aud_intbus clock off (not touched)");
    return;
  }

  Log (C_GREEN, "AUD AFE TOP0=%08x 1=%08x 2=%08x 3=%08x 4=%08x", MmioRead32 (AFE_BASE + 0x00), MmioRead32 (AFE_BASE + 0x04),
       MmioRead32 (AFE_BASE + 0x08), MmioRead32 (AFE_BASE + 0x0C), MmioRead32 (AFE_BASE + 0x10));
  Log (C_WHITE, "AUD AFE ENGEN0=%08x ETDM_OUT4/5/6 CON0=%08x %08x %08x", MmioRead32 (AFE_BASE + 0x14),
       MmioRead32 (AFE_BASE + 0x1580), MmioRead32 (AFE_BASE + 0x15C0), MmioRead32 (AFE_BASE + 0x1600));
}

STATIC
VOID
EFIAPI
OnTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS      Status;
  KLIMT_I2C_DIAG  D;
  UINTN           i;

  gBS->CloseEvent (Event);
  Log (C_CYAN, "AUD PROBE V0.13: audio engine (tests from the Boot Menu)");
  for (i = 0; i < ARRAY_SIZE (mPins); i++) {
    LogPin (&mPins[i]);
  }

  ZeroMem (&D, sizeof (D));
  Status = KlimtI2cPrepare (&mI2c0, &D);
  Log (EFI_ERROR (Status) ? C_RED : C_WHITE, "AUD I2C0 %r up=%u cg=%08x pin=%u/%u tim=%04x div=%04x", Status, (UINT32)D.UpOk,
       D.CgSta, (D.PinMode >> 12) & 0xF, (D.PinMode >> 16) & 0xF, D.Timing, D.ClockDiv);
  if (EFI_ERROR (Status)) {
    AfeStatus ();                                  // i2c0 沒就緒也照樣看 AFE 狀態（兩者無關）
    return;                                        // 匯流排沒就緒：完全不碰
  }

  ProbeAmp ("L", 0x6C);
  ProbeAmp ("R", 0x6D);
  AfeStatus ();
  mAudReady = TRUE;                                // v0.13：Boot Menu 的測試頁可以用了
  if (KLIMT_AUD_CHIME != 0) {
    Log (C_CYAN, "AUD chime: %r", PlayNotes (mChime, ARRAY_SIZE (mChime)));
  }
}

/**
  讀 GPIO 輸入位準（唯讀）。
**/
STATIC
UINT32
GpioDin (
  IN UINT32  G
  )
{
  return (MmioRead32 (GPIO_BASE + 0x200 + (G / 32) * 0x10) >> (G % 32)) & 1;
}

STATIC UINT32      mAfeSaved[ARRAY_SIZE (mAfeSave)];
STATIC UINT32      mCkPdnSaved = 0;
STATIC BOOLEAN     mSpkBusy    = FALSE;
STATIC BOOLEAN     mAmpOn[2]   = { FALSE, FALSE };

//
// ---------------- v0.9 音訊引擎 ----------------
//
typedef UINTN (*SPK_SOURCE)(
  OUT INT32  *Out,
  IN  UINTN  Frames
  );

STATIC CONST INT16  mSinQ[257] = {          // 四分之一波 Q15（sin 0～π/2）
      0,   201,   402,   603,   804,  1005,  1206,  1407,  1608,  1809,  2009,  2210,
   2410,  2611,  2811,  3012,  3212,  3412,  3612,  3811,  4011,  4210,  4410,  4609,
   4808,  5007,  5205,  5404,  5602,  5800,  5998,  6195,  6393,  6590,  6786,  6983,
   7179,  7375,  7571,  7767,  7962,  8157,  8351,  8545,  8739,  8933,  9126,  9319,
   9512,  9704,  9896, 10087, 10278, 10469, 10659, 10849, 11039, 11228, 11417, 11605,
  11793, 11980, 12167, 12353, 12539, 12725, 12910, 13094, 13279, 13462, 13645, 13828,
  14010, 14191, 14372, 14553, 14732, 14912, 15090, 15269, 15446, 15623, 15800, 15976,
  16151, 16325, 16499, 16673, 16846, 17018, 17189, 17360, 17530, 17700, 17869, 18037,
  18204, 18371, 18537, 18703, 18868, 19032, 19195, 19357, 19519, 19680, 19841, 20000,
  20159, 20317, 20475, 20631, 20787, 20942, 21096, 21250, 21403, 21554, 21705, 21856,
  22005, 22154, 22301, 22448, 22594, 22739, 22884, 23027, 23170, 23311, 23452, 23592,
  23731, 23870, 24007, 24143, 24279, 24413, 24547, 24680, 24811, 24942, 25072, 25201,
  25329, 25456, 25582, 25708, 25832, 25955, 26077, 26198, 26319, 26438, 26556, 26674,
  26790, 26905, 27019, 27133, 27245, 27356, 27466, 27575, 27683, 27790, 27896, 28001,
  28105, 28208, 28310, 28411, 28510, 28609, 28706, 28803, 28898, 28992, 29085, 29177,
  29268, 29358, 29447, 29534, 29621, 29706, 29791, 29874, 29956, 30037, 30117, 30195,
  30273, 30349, 30424, 30498, 30571, 30643, 30714, 30783, 30852, 30919, 30985, 31050,
  31113, 31176, 31237, 31297, 31356, 31414, 31470, 31526, 31580, 31633, 31685, 31736,
  31785, 31833, 31880, 31926, 31971, 32014, 32057, 32098, 32137, 32176, 32213, 32250,
  32285, 32318, 32351, 32382, 32412, 32441, 32469, 32495, 32521, 32545, 32567, 32589,
  32609, 32628, 32646, 32663, 32678, 32692, 32705, 32717, 32728, 32737, 32745, 32752,
  32757, 32761, 32765, 32766, 32767
};
STATIC INT16          mSin[1025];          // 全波（進入點展開）
STATIC CONST UINT16   mGain[11]  = { 0, 328, 519, 823, 1304, 2067, 3277, 5193, 8231, 11626, 16422 };   // Q15：0 靜音、1～10＝−40～−6 dBFS
STATIC CONST CHAR8    *mGainDb[11] = { "mute", "-40dB", "-36dB", "-32dB", "-28dB", "-24dB", "-20dB", "-16dB", "-12dB", "-9dB", "-6dB" };

STATIC EFI_EVENT   mRefillEv = NULL;
STATIC EFI_EVENT   mEndEv    = NULL;
STATIC SPK_SOURCE  mSrc      = NULL;
STATIC UINT32      mWr       = 0;          // 環內下一個要寫的幀
STATIC UINT32      mTail     = 0;          // 音源結束後已補的靜音幀數
STATIC BOOLEAN     mEnded    = FALSE;
STATIC UINT32      mVol      = 6;          // 預設 −20 dBFS
STATIC INT32       mTmp[SPK_CHUNK * 2];

STATIC CONST SPK_NOTE  *mNotes   = NULL;   // 音符音源
STATIC UINTN           mNoteCnt  = 0;
STATIC UINTN           mNoteIdx  = 0;
STATIC UINT32          mNoteLen  = 0;
STATIC UINT32          mNoteLeft = 0;
STATIC UINT32          mPhase    = 0;
STATIC UINT32          mInc      = 0;
STATIC SPK_NOTE        mOne;

STATIC CONST INT16  *mPcm        = NULL;   // PCM 音源（16 bit 交錯）
STATIC UINTN        mPcmFrames   = 0;
STATIC UINT32       mPcmCh       = 1;
STATIC UINT64       mPcmPos      = 0;      // 32.32 定點來源位置
STATIC UINT64       mPcmStep     = 0;
STATIC UINT32       mPcmOut      = 0;
STATIC UINT32       mPcmOutTotal = 0;
STATIC VOID         *mWavBuf     = NULL;

STATIC
VOID
SinInit (
  VOID
  )
{
  UINTN  i;

  for (i = 0; i <= 256; i++) {
    mSin[i] = mSinQ[i];
  }

  for (i = 257; i < 512; i++) {
    mSin[i] = mSinQ[512 - i];
  }

  for (i = 512; i <= 1024; i++) {
    mSin[i] = (INT16)(-mSin[i - 512]);
  }
}

STATIC
INT32
SinQ15 (
  IN UINT32  Ph
  )
{
  UINT32  i;
  INT32   f;
  INT32   a;

  i = Ph >> 22;                                  // 0～1023
  f = (INT32)((Ph >> 14) & 0xFF);
  a = mSin[i];
  return a + (((mSin[i + 1] - a) * f) / 256);
}

/**
  淡入淡出包絡（Q15）：距離頭尾不到 SPK_FADE 幀就線性縮小。Pos 必須 < Len。
**/
STATIC
INT32
Env (
  IN UINT32  Pos,
  IN UINT32  Len
  )
{
  UINT32  d;

  d = MIN (Pos, Len - 1 - Pos);
  if (d >= SPK_FADE) {
    return 32767;
  }

  return (INT32)((d * 32767) / SPK_FADE);
}

STATIC
UINTN
SrcNotes (
  OUT INT32  *Out,
  IN  UINTN  Frames
  )
{
  UINTN  n;
  INT32  v;

  for (n = 0; n < Frames; n++) {
    while (mNoteLeft == 0) {
      if (mNoteIdx >= mNoteCnt) {
        return n;
      }

      mNoteLen  = mNotes[mNoteIdx].Ms * (SPK_RATE / 1000);
      mNoteLeft = mNoteLen;
      mInc      = (UINT32)DivU64x32 (LShiftU64 (mNotes[mNoteIdx].Hz, 32), SPK_RATE);
      mPhase    = 0;
      mNoteIdx++;
    }

    v = 0;
    if (mInc != 0) {
      v       = SinQ15 (mPhase);
      v       = (v * Env (mNoteLen - mNoteLeft, mNoteLen)) / 32768;
      v       = (v * (INT32)mGain[mVol]) / 32768;
      mPhase += mInc;
    }

    Out[2 * n]     = v * 65536;                  // S32_LE：Q15 放到高 16 位
    Out[2 * n + 1] = v * 65536;
    mNoteLeft--;
  }

  return Frames;
}

STATIC
UINTN
SrcPcm (
  OUT INT32  *Out,
  IN  UINTN  Frames
  )
{
  UINTN  n;
  UINTN  i;
  INT32  f;
  INT32  l;
  INT32  r;
  INT32  l1;
  INT32  r1;
  INT32  e;

  for (n = 0; n < Frames; n++) {
    i = (UINTN)RShiftU64 (mPcmPos, 32);
    if ((i + 1 >= mPcmFrames) || (mPcmOut + 1 >= mPcmOutTotal)) {
      return n;
    }

    f  = (INT32)(RShiftU64 (mPcmPos, 17) & 0x7FFF);       // Q15 小數
    l  = mPcm[i * mPcmCh];
    l1 = mPcm[(i + 1) * mPcmCh];
    r  = (mPcmCh > 1) ? mPcm[i * mPcmCh + 1] : l;
    r1 = (mPcmCh > 1) ? mPcm[(i + 1) * mPcmCh + 1] : l1;
    l  = l + (((l1 - l) * f) / 32768);
    r  = r + (((r1 - r) * f) / 32768);
    e  = Env (mPcmOut, mPcmOutTotal);
    l  = (((l * e) / 32768) * (INT32)mGain[mVol]) / 32768;
    r  = (((r * e) / 32768) * (INT32)mGain[mVol]) / 32768;
    Out[2 * n]     = l * 65536;
    Out[2 * n + 1] = r * 65536;
    mPcmPos       += mPcmStep;
    mPcmOut++;
  }

  return Frames;
}

/**
  從環的 mWr 起寫 Free 幀（音源不足就補靜音並記錄尾巴）。
**/
STATIC
VOID
SpkFill (
  IN UINT32  Free
  )
{
  UINT32  Chunk;
  UINT32  k;
  UINTN   n;

  while (Free > 0) {
    Chunk = MIN (Free, SPK_RING_FRAMES - mWr);
    Chunk = MIN (Chunk, (UINT32)SPK_CHUNK);
    n     = (mEnded || (mSrc == NULL)) ? 0 : mSrc (mTmp, Chunk);
    if (n < Chunk) {
      ZeroMem (&mTmp[n * 2], (Chunk - n) * 8);
      mEnded = TRUE;
      mTail += Chunk - (UINT32)n;
    }

    for (k = 0; k < Chunk * 2; k++) {
      MmioWrite32 (SPK_SRAM + (mWr * 2 + k) * 4, (UINT32)mTmp[k]);
    }

    mWr   = (mWr + Chunk) % SPK_RING_FRAMES;
    Free -= Chunk;
  }
}

/**
  TPL_NOTIFY 補充：讀 DMA 位置，把播過的區段換新。不印 log、不碰 I2C。
**/
STATIC
VOID
EFIAPI
OnRefill (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT32  Cur;
  UINT32  Rd;

  if (!mSpkBusy) {
    return;
  }

  Cur = MmioRead32 (AFE_BASE + AFE_DL24_CUR);
  if ((Cur < (UINT32)SPK_SRAM) || (Cur >= (UINT32)SPK_SRAM + SPK_RING_FRAMES * 8)) {
    return;                                      // 異常值：這次跳過
  }

  Rd = (Cur - (UINT32)SPK_SRAM) / 8;
  SpkFill ((Rd + SPK_RING_FRAMES - mWr - 1) % SPK_RING_FRAMES);
  if (mEnded && (mTail >= SPK_RING_FRAMES) && (mEndEv != NULL)) {
    gBS->SignalEvent (mEndEv);                   // 整環都是靜音了：交給 TPL_CALLBACK 停
  }
}

STATIC
VOID
AfeW (
  IN CONST AFE_W  *T,
  IN UINTN        N
  )
{
  UINTN  i;

  for (i = 0; i < N; i++) {
    MmioWrite32 (AFE_BASE + T[i].Off, T[i].Val);
  }
}

/**
  功放 16 bit 暫存器寫入（位址 1 byte、資料 2 bytes 大端，與 regmap val_bits 16 一致）。
**/
STATIC
EFI_STATUS
AmpW (
  IN UINT8   Addr,
  IN UINT8   Reg,
  IN UINT16  Val
  )
{
  UINT8  W[3];
  UINT8  Dummy[1];

  W[0] = Reg;
  W[1] = (UINT8)(Val >> 8);
  W[2] = (UINT8)Val;
  return KlimtI2cWriteRead (&mI2c0, Addr, W, 3, Dummy, 0);
}

STATIC
BOOLEAN
AmpInit (
  IN UINTN  Ch
  )
{
  UINT8       Addr;
  UINTN       i;
  UINT16      V;
  EFI_STATUS  Status;

  Addr = (Ch == 0) ? 0x6C : 0x6D;
  for (i = 0; i < ARRAY_SIZE (mAmpSeq); i++) {
    V = mAmpSeq[i][1];
    if ((Ch == 1) && (mAmpSeq[i][0] == 0x15)) {
      V = 0x8848;
    } else if ((Ch == 1) && (mAmpSeq[i][0] == 0x16)) {
      V = 0x1B10;
    }

    Status = AmpW (Addr, (UINT8)mAmpSeq[i][0], V);
    if (EFI_ERROR (Status)) {
      Log (C_RED, "AUD SPK amp %a reg%02x=%04x %r (step %u)", (Ch == 0) ? "L" : "R", mAmpSeq[i][0], V, Status, (UINT32)i);
      return FALSE;
    }
  }

  Log (C_GREEN, "AUD SPK amp %a init %u writes OK", (Ch == 0) ? "L" : "R", (UINT32)ARRAY_SIZE (mAmpSeq));
  return TRUE;
}


STATIC
VOID
SpkStop (
  VOID
  )
{
  UINTN  i;

  if (!mSpkBusy) {
    return;
  }

  mSpkBusy = FALSE;                              // 先讓補充回呼停手
  if (mRefillEv != NULL) {
    gBS->SetTimer (mRefillEv, TimerCancel, 0);
    gBS->CloseEvent (mRefillEv);
    mRefillEv = NULL;
  }

  for (i = 0; i < 2; i++) {
    if (mAmpOn[i]) {
      (VOID)AmpW ((i == 0) ? 0x6C : 0x6D, 0x13, 0x2B81);   // Android 停止：0x13=2B81
      mAmpOn[i] = FALSE;
    }
  }

  MmioWrite32 (AFE_BASE + 0x4640, MmioRead32 (AFE_BASE + 0x4640) & ~BIT31);      // DMA 關閉
  AfeW (mAfeStop, ARRAY_SIZE (mAfeStop));
  for (i = 0; i < ARRAY_SIZE (mAfeSave); i++) {
    MmioWrite32 (AFE_BASE + mAfeSave[i], mAfeSaved[i]);
  }

  MmioWrite32 (CK_BASE + CK_AUDDIV_PDN, mCkPdnSaved);
  mSrc = NULL;
  Log (C_GREEN, "AUD SPK stopped, restored (TOP3=%08x 20C=%08x)", MmioRead32 (AFE_BASE + 0x0C),
       MmioRead32 (CK_BASE + CK_AUDDIV_PDN));
}

STATIC
VOID
EFIAPI
OnSpkEnd (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mSpkBusy) {
    Log (C_WHITE, "AUD SPK end of sound");
    SpkStop ();
  }
}

/**
  照 Android 實錄序列開喇叭，從 Source 串流。呼叫端 TPL ≤ TPL_CALLBACK。
**/
STATIC
EFI_STATUS
SpkStart (
  IN SPK_SOURCE  Source
  )
{
  UINTN   i;
  UINT32  Pdn;
  UINT32  T0;
  UINT32  Cur0;
  UINT32  Cur1;
  UINT32  N;

  if (mSpkBusy) {
    return EFI_ALREADY_STARTED;
  }

  if (!(PwrOn (MmioRead32 (SPM_BASE + SPM_AUDIO)) && PwrOn (MmioRead32 (SPM_BASE + SPM_ADSPINF)) &&
        PwrOn (MmioRead32 (SPM_BASE + SPM_ADSPAO))))
  {
    Log (C_RED, "AUD SPK abort: audio power domain off");
    return EFI_NOT_READY;
  }

  mSpkBusy = TRUE;
  for (i = 0; i < ARRAY_SIZE (mAfeSave); i++) {
    mAfeSaved[i] = MmioRead32 (AFE_BASE + mAfeSave[i]);
  }

  mCkPdnSaved = MmioRead32 (CK_BASE + CK_AUDDIV_PDN);
  Pdn         = (mCkPdnSaved | BIT16) & ~BIT0;   // i2sin0 主時脈：來源 APLL2、打開除頻器
  MmioWrite32 (CK_BASE + CK_AUDDIV_PDN, Pdn);
  AfeW (mAfeStart1, ARRAY_SIZE (mAfeStart1));    // 含 AUDIO_TOP 全開：之後才可碰 SRAM

  MmioWrite32 (SPK_SRAM, 0x5AA5C33C);
  T0 = MmioRead32 (SPK_SRAM);
  if (T0 != 0x5AA5C33C) {
    Log (C_RED, "AUD SPK abort: SRAM %08x got %08x", (UINT32)SPK_SRAM, T0);
    SpkStop ();
    return EFI_DEVICE_ERROR;
  }

  mSrc   = Source;
  mWr    = 0;
  mTail  = 0;
  mEnded = FALSE;
  SpkFill (SPK_RING_FRAMES - 1);                 // 預先填滿（留 1 幀區隔讀寫位置）

  N = 0;
  for (i = 0; i < ARRAY_SIZE (mAfeSync); i++) {
    Cur0 = MmioRead32 (AFE_BASE + mAfeSync[i].Off);
    if (Cur0 != mAfeSync[i].Val) {
      MmioWrite32 (AFE_BASE + mAfeSync[i].Off, mAfeSync[i].Val);
      N++;
    }
  }

  AfeW (mAfeStart2, ARRAY_SIZE (mAfeStart2));
  if (EFI_ERROR (KlimtI2cPrepare (&mI2c0, NULL))) {
    Log (C_RED, "AUD SPK i2c0 not ready, amps skipped");
  } else {
    mAmpOn[0] = AmpInit (0);
    mAmpOn[1] = AmpInit (1);
  }

  AfeW (mAfeStart3, ARRAY_SIZE (mAfeStart3));
  MmioWrite32 (AFE_BASE + 0x4640, MmioRead32 (AFE_BASE + 0x4640) | BIT31);       // DMA 開啟
  if (EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnRefill, NULL, &mRefillEv)) ||
      EFI_ERROR (gBS->SetTimer (mRefillEv, TimerPeriodic, SPK_TICK_100NS)))
  {
    if (mRefillEv != NULL) {
      gBS->CloseEvent (mRefillEv);
      mRefillEv = NULL;
    }

    Log (C_RED, "AUD SPK abort: refill timer");
    SpkStop ();
    return EFI_OUT_OF_RESOURCES;
  }

  Cur0 = MmioRead32 (AFE_BASE + AFE_DL24_CUR);
  gBS->Stall (20 * 1000);
  Cur1 = MmioRead32 (AFE_BASE + AFE_DL24_CUR);
  Log ((Cur0 != Cur1) ? C_GREEN : C_YELLOW, "AUD SPK on: sync %u, dma %08x->%08x %a vol %u (%a)", N, Cur0, Cur1,
       (Cur0 != Cur1) ? "RUNNING" : "STUCK", mVol, mGainDb[mVol]);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
PlayNotes (
  IN CONST SPK_NOTE  *N,
  IN UINTN           Cnt
  )
{
  if (mSpkBusy) {
    return EFI_ALREADY_STARTED;
  }

  mNotes    = N;
  mNoteCnt  = Cnt;
  mNoteIdx  = 0;
  mNoteLeft = 0;
  return SpkStart (SrcNotes);
}

STATIC
EFI_STATUS
PlayPcm (
  IN CONST INT16  *Pcm,
  IN UINTN        Frames,
  IN UINT32       Rate,
  IN UINT32       Ch
  )
{
  UINT64  Total;

  if ((Pcm == NULL) || (Frames < 2) || (Rate < 8000) || (Rate > 192000) || (Ch < 1) || (Ch > 2)) {
    return EFI_INVALID_PARAMETER;
  }

  if (mSpkBusy) {
    return EFI_ALREADY_STARTED;
  }

  Total = DivU64x32 (MultU64x32 (Frames - 1, SPK_RATE), Rate);
  if ((Total < 2) || (Total > 0xFFFFFFF0ULL)) {
    return EFI_BAD_BUFFER_SIZE;
  }

  mPcm         = Pcm;
  mPcmFrames   = Frames;
  mPcmCh       = Ch;
  mPcmPos      = 0;
  mPcmStep     = DivU64x32 (LShiftU64 (Rate, 32), SPK_RATE);
  mPcmOut      = 0;
  mPcmOutTotal = (UINT32)Total;
  return SpkStart (SrcPcm);
}

/**
  解析 RIFF/WAVE：只收 PCM 16 bit、1～2 聲道、8～192 kHz。
**/
STATIC
EFI_STATUS
WavParse (
  IN  UINT8        *B,
  IN  UINTN        Len,
  OUT CONST INT16  **Pcm,
  OUT UINTN        *Frames,
  OUT UINT32       *Rate,
  OUT UINT32       *Ch
  )
{
  UINTN   p;
  UINT32  Id;
  UINT32  Sz;
  UINT16  Fmt;
  UINT16  Bits;
  UINT32  Chn;
  UINT32  Hz;

  if ((Len < 12) || (ReadUnaligned32 ((UINT32 *)B) != SIGNATURE_32 ('R', 'I', 'F', 'F')) ||
      (ReadUnaligned32 ((UINT32 *)(B + 8)) != SIGNATURE_32 ('W', 'A', 'V', 'E')))
  {
    return EFI_UNSUPPORTED;
  }

  Fmt  = 0;
  Bits = 0;
  Chn  = 0;
  Hz   = 0;
  p    = 12;
  while (p + 8 <= Len) {
    Id = ReadUnaligned32 ((UINT32 *)(B + p));
    Sz = ReadUnaligned32 ((UINT32 *)(B + p + 4));
    p += 8;
    if (Sz > Len - p) {
      Sz = (UINT32)(Len - p);
    }

    if ((Id == SIGNATURE_32 ('f', 'm', 't', ' ')) && (Sz >= 16)) {
      Fmt  = ReadUnaligned16 ((UINT16 *)(B + p));
      Chn  = ReadUnaligned16 ((UINT16 *)(B + p + 2));
      Hz   = ReadUnaligned32 ((UINT32 *)(B + p + 4));
      Bits = ReadUnaligned16 ((UINT16 *)(B + p + 14));
    } else if (Id == SIGNATURE_32 ('d', 'a', 't', 'a')) {
      if (((Fmt != 1) && (Fmt != 0xFFFE)) || (Bits != 16) || (Chn < 1) || (Chn > 2) || (Hz < 8000) || (Hz > 192000) ||
          ((((UINTN)(B + p)) & 1) != 0))
      {
        Log (C_YELLOW, "AUD WAV unsupported fmt=%u bits=%u ch=%u rate=%u", Fmt, Bits, Chn, Hz);
        return EFI_UNSUPPORTED;
      }

      *Pcm    = (CONST INT16 *)(B + p);
      *Frames = Sz / (2 * Chn);
      *Rate   = Hz;
      *Ch     = Chn;
      return (*Frames >= 2) ? EFI_SUCCESS : EFI_UNSUPPORTED;
    }

    p += Sz + (Sz & 1);
  }

  return EFI_NOT_FOUND;
}

/**
  在所有簡單檔案系統的根目錄找 \klimt.wav，整檔讀進記憶體並解析。只在閒置時呼叫。
**/
STATIC
EFI_STATUS
WavLoad (
  OUT CONST INT16  **Pcm,
  OUT UINTN        *Frames,
  OUT UINT32       *Rate,
  OUT UINT32       *Ch
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *H;
  UINTN                            Hn;
  UINTN                            i;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *F;
  UINT64                           Size;
  UINTN                            Len;
  UINT8                            *Buf;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Hn, &H);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Buf    = NULL;
  Size   = 0;
  Status = EFI_NOT_FOUND;
  for (i = 0; (i < Hn) && (Buf == NULL); i++) {
    if (EFI_ERROR (gBS->HandleProtocol (H[i], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) ||
        EFI_ERROR (Fs->OpenVolume (Fs, &Root)))
    {
      continue;
    }

    if (!EFI_ERROR (Root->Open (Root, &F, L"\\klimt.wav", EFI_FILE_MODE_READ, 0))) {
      if (!EFI_ERROR (F->SetPosition (F, 0xFFFFFFFFFFFFFFFFULL)) && !EFI_ERROR (F->GetPosition (F, &Size)) &&
          (Size >= 44) && (Size <= SPK_WAV_MAX) && !EFI_ERROR (F->SetPosition (F, 0)))
      {
        Buf = AllocatePool ((UINTN)Size);
        if (Buf == NULL) {
          Status = EFI_OUT_OF_RESOURCES;
        } else {
          Len = (UINTN)Size;
          if (EFI_ERROR (F->Read (F, &Len, Buf)) || (Len != (UINTN)Size)) {
            FreePool (Buf);
            Buf    = NULL;
            Status = EFI_DEVICE_ERROR;
          }
        }
      } else {
        Status = EFI_BAD_BUFFER_SIZE;
      }

      F->Close (F);
    }

    Root->Close (Root);
  }

  FreePool (H);
  if (Buf == NULL) {
    return Status;
  }

  Status = WavParse (Buf, (UINTN)Size, Pcm, Frames, Rate, Ch);
  if (EFI_ERROR (Status)) {
    FreePool (Buf);
    return Status;
  }

  if (mWavBuf != NULL) {
    FreePool (mWavBuf);
  }

  mWavBuf = Buf;
  Log (C_WHITE, "AUD WAV %u bytes, %u Hz %u ch, %u frames", (UINT32)Size, *Rate, *Ch, (UINT32)*Frames);
  return EFI_SUCCESS;
}


//
// ---------------- v0.10 麥克風探針 ----------------
//
typedef struct {
  UINT32    Pin;
  UINT32    Mode;
  UINT32    High;                                // 1＝改成輸出高（麥克風電源）；0＝只切模式
} MIC_PIN;

// Android 錄音中實測（B 案 v6）：介面腳先切模式，電源腳最後拉高
STATIC CONST MIC_PIN  mMicPins[] = {
  { 178, 1, 0 }, { 179, 1, 0 }, { 23, 4, 0 }, { 24, 4, 0 }, { 58, 1, 0 },
  { 14, 0, 1 },                                  // 頂麥克風電源
  { 1, 0, 1 },                                   // 底麥克風電源（與 RT5133 致能共用，Android 錄音時同樣拉高）
};
STATIC UINT32   mPinSaved[ARRAY_SIZE (mMicPins)][3];   // 模式、方向、輸出

STATIC
VOID
PinsLog (
  IN CONST CHAR8  *Tag
  )
{
  CHAR8   Buf[96];
  UINTN   i;
  UINTN   n;
  UINT32  p;

  n = AsciiSPrint (Buf, sizeof (Buf), "AUD MIC pins %a", Tag);
  for (i = 0; i < ARRAY_SIZE (mMicPins); i++) {
    p  = mMicPins[i].Pin;
    n += AsciiSPrint (Buf + n, sizeof (Buf) - n, " %u:%u%u%u%u", p, (MmioRead32 (GP_MODE (p)) >> GP_MSH (p)) & 0xF,
                      ((MmioRead32 (GP_DIR (p)) & GP_BIT (p)) != 0) ? 1 : 0, ((MmioRead32 (GP_DOUT (p)) & GP_BIT (p)) != 0) ? 1 : 0,
                      GpioDin (p));
  }

  Log (C_WHITE, "%a", Buf);
}

STATIC
VOID
MicPinsOn (
  VOID
  )
{
  UINTN   i;
  UINT32  p;

  for (i = 0; i < ARRAY_SIZE (mMicPins); i++) {
    p                = mMicPins[i].Pin;
    mPinSaved[i][0]  = (MmioRead32 (GP_MODE (p)) >> GP_MSH (p)) & 0xF;
    mPinSaved[i][1]  = ((MmioRead32 (GP_DIR (p)) & GP_BIT (p)) != 0) ? 1 : 0;
    mPinSaved[i][2]  = ((MmioRead32 (GP_DOUT (p)) & GP_BIT (p)) != 0) ? 1 : 0;
  }

  PinsLog ("before");
  for (i = 0; i < ARRAY_SIZE (mMicPins); i++) {
    p = mMicPins[i].Pin;
    MmioWrite32 (GP_MODE (p), (MmioRead32 (GP_MODE (p)) & ~(0xFU << GP_MSH (p))) | (mMicPins[i].Mode << GP_MSH (p)));
    if (mMicPins[i].High != 0) {
      MmioWrite32 (GP_DOUT (p) + 4, GP_BIT (p));   // 先 DOUT 高（SET）
      MmioWrite32 (GP_DIR (p) + 4, GP_BIT (p));    // 再設輸出（SET）
    }
  }

  gBS->Stall (30 * 1000);                        // 麥克風上電穩定
  PinsLog ("on");
}

STATIC
VOID
MicPinsOff (
  VOID
  )
{
  UINTN   i;
  UINT32  p;

  for (i = ARRAY_SIZE (mMicPins); i > 0; i--) {  // 反向：先關電源腳，再還原介面腳
    p = mMicPins[i - 1].Pin;
    MmioWrite32 (GP_DOUT (p) + ((mPinSaved[i - 1][2] != 0) ? 4 : 8), GP_BIT (p));
    MmioWrite32 (GP_DIR (p) + ((mPinSaved[i - 1][1] != 0) ? 4 : 8), GP_BIT (p));
    MmioWrite32 (GP_MODE (p), (MmioRead32 (GP_MODE (p)) & ~(0xFU << GP_MSH (p))) | (mPinSaved[i - 1][0] << GP_MSH (p)));
  }

  PinsLog ("restored");
}

STATIC UINT32   mMicSaved[ARRAY_SIZE (mMicSave)];
STATIC UINT32   mMicSaved2[ARRAY_SIZE (mMicSave2)];

STATIC
UINT32
Msb (
  IN UINT32  X
  )
{
  UINT32  n;

  n = 0;
  while (X != 0) {
    n++;
    X >>= 1;
  }

  return n;
}

STATIC
VOID
MicStats (
  IN UINT32  Round
  )
{
  UINTN   i;
  UINT32  w;
  UINT32  New;
  UINT32  PkA;
  UINT32  PkB;
  INT32   v;

  New = 0;
  PkA = 0;
  PkB = 0;
  for (i = 0; i < MIC_WORDS; i++) {
    w = MmioRead32 (MIC_RING + i * 4);
    if (w == MIC_MARK) {
      continue;
    }

    New++;
    v   = (INT32)w;                              // 當 S32 看
    PkA = MAX (PkA, (UINT32)((v < 0) ? -(v + 1) : v));
    v   = ((INT32)(w << 8)) / 256;               // 當 S24_LE 看（bit23 為符號）
    PkB = MAX (PkB, (UINT32)((v < 0) ? -(v + 1) : v));
  }

  Log (C_WHITE, "AUD MIC r%u new %u/%u pk32 %ub pk24 %ub cur %08x", Round, New, (UINT32)MIC_WORDS, Msb (PkA), Msb (PkB),
       MmioRead32 (AFE_BASE + 0x4F1C));
  Log (C_WHITE, "AUD MIC r%u mon UL0 %08x %08x UL1 %08x %08x", Round, MmioRead32 (AFE_BASE + 0x0BE4),
       MmioRead32 (AFE_BASE + 0x0BE8), MmioRead32 (AFE_BASE + 0x0C64), MmioRead32 (AFE_BASE + 0x0C68));
}


STATIC INT16  *mRecBuf    = NULL;
STATIC UINTN  mRecFrames  = 0;

/**
  從 VUL9 環形緩衝（SRAM）把新幀搬進 Dst（S16 立體聲），直到 MaxFrames 或 DMA 停住 100 ms。TPL_CALLBACK 忙等。
**/
STATIC
UINTN
MicRecord (
  OUT INT16  *Dst,
  IN  UINTN  MaxFrames
  )
{
  UINT32  Cur;
  UINT32  Rd;
  UINT32  Wr;
  UINTN   n;
  UINTN   Idle;
  INT32   l;
  INT32   r;

  if (Dst == NULL) {
    return 0;
  }

  Cur = MmioRead32 (AFE_BASE + 0x4F1C);
  if ((Cur < (UINT32)MIC_RING) || (Cur >= (UINT32)MIC_RING + MIC_RING_FRAMES * 8)) {
    return 0;
  }

  Rd   = (Cur - (UINT32)MIC_RING) / 8;
  n    = 0;
  Idle = 0;
  while ((n < MaxFrames) && (Idle < 50)) {
    gBS->Stall (2000);
    Cur = MmioRead32 (AFE_BASE + 0x4F1C);
    if ((Cur < (UINT32)MIC_RING) || (Cur >= (UINT32)MIC_RING + MIC_RING_FRAMES * 8)) {
      Idle++;
      continue;
    }

    Wr = (Cur - (UINT32)MIC_RING) / 8;
    if (Wr == Rd) {
      Idle++;
      continue;
    }

    Idle = 0;
    while ((Rd != Wr) && (n < MaxFrames)) {
      l              = ((INT32)(MmioRead32 (MIC_RING + Rd * 8) << 8)) / 256;      // S24 符號延伸
      r              = ((INT32)(MmioRead32 (MIC_RING + Rd * 8 + 4) << 8)) / 256;
      Dst[2 * n]     = (INT16)(l / 256);                                          // → S16
      Dst[2 * n + 1] = (INT16)(r / 256);
      n++;
      Rd = (Rd + 1) % MIC_RING_FRAMES;
    }
  }

  return n;
}

/**
  去直流＋自動增益（目標 −1 dBFS、最多 32 倍），並印摘要。
**/
STATIC
VOID
RecPost (
  IN OUT INT16  *Buf,
  IN     UINTN  Frames
  )
{
  INT64   Sum[2];
  INT32   Dc[2];
  INT32   Pk;
  INT32   v;
  UINT32  GainQ8;
  UINTN   i;
  UINTN   c;

  Sum[0] = 0;
  Sum[1] = 0;
  for (i = 0; i < Frames; i++) {
    Sum[0] += Buf[2 * i];
    Sum[1] += Buf[2 * i + 1];
  }

  for (c = 0; c < 2; c++) {
    Dc[c] = (INT32)DivS64x64Remainder (Sum[c], (INT64)Frames, NULL);
  }

  Pk = 1;
  for (i = 0; i < Frames * 2; i++) {
    v = Buf[i] - Dc[i & 1];
    v = (v < 0) ? -v : v;
    Pk = MAX (Pk, v);
  }

  GainQ8 = (UINT32)((29205 * 256) / Pk);         // 29205 ≈ −1 dBFS
  GainQ8 = MIN (GainQ8, 32U * 256);
  GainQ8 = MAX (GainQ8, 256U);
  for (i = 0; i < Frames * 2; i++) {
    v      = ((Buf[i] - Dc[i & 1]) * (INT32)GainQ8) / 256;
    v      = MAX (MIN (v, 32767), -32767);
    Buf[i] = (INT16)v;
  }

  Log (C_GREEN, "AUD REC %u frames (%u ms) pk %ub dc %d/%d gain x%u.%02u", (UINT32)Frames, (UINT32)(Frames / 48),
       Msb ((UINT32)Pk) + 8, Dc[0], Dc[1], GainQ8 / 256, ((GainQ8 % 256) * 100) / 256);
}

/**
  照 Android 實錄設定 AFE 錄音路徑（不碰編解碼器），錄 3 秒，然後全部還原；呼叫端負責播放。呼叫端 TPL ≤ TPL_CALLBACK、喇叭需閒置。
**/
STATIC
VOID
MicProbe (
  VOID
  )
{
  UINTN   i;
  UINT32  Ck;
  UINT32  Cur;
  UINT32  N;

  if (mSpkBusy) {
    return;
  }

  if (!(PwrOn (MmioRead32 (SPM_BASE + SPM_AUDIO)) && PwrOn (MmioRead32 (SPM_BASE + SPM_ADSPINF)) &&
        PwrOn (MmioRead32 (SPM_BASE + SPM_ADSPAO))))
  {
    Log (C_RED, "AUD MIC abort: audio power domain off");
    return;
  }

  if (mRecBuf == NULL) {
    mRecBuf = AllocatePool (REC_FRAMES * 4);
  }

  if (mRecBuf == NULL) {
    Log (C_RED, "AUD REC abort: no memory");
    return;
  }

  mRecFrames = 0;
  mSpkBusy   = TRUE;                             // 共用 SRAM：錄音期間擋住播放
  for (i = 0; i < ARRAY_SIZE (mMicSave); i++) {
    mMicSaved[i] = MmioRead32 (AFE_BASE + mMicSave[i]);
  }

  for (i = 0; i < ARRAY_SIZE (mMicSave2); i++) {
    mMicSaved2[i] = MmioRead32 (AFE_BASE + mMicSave2[i]);
  }

  Ck = MmioRead32 (CK_BASE + CK_CFG_D0);
  Log (C_CYAN, "AUD MIC start: ckD0=%08x TOP3=%08x TOP4=%08x", Ck, MmioRead32 (AFE_BASE + 0x0C), MmioRead32 (AFE_BASE + 0x10));
  MicPinsOn ();
  MmioWrite32 (CK_BASE + CK_CFG_D0 + 8, 0x00008080);   // CLR：照 Android 開 bit7／bit15

  N = 0;
  for (i = 0; i < ARRAY_SIZE (mMicSync); i++) {
    Cur = MmioRead32 (AFE_BASE + mMicSync[i].Off);
    if (Cur != mMicSync[i].Val) {
      Log (C_YELLOW, "AUD MIC sync %04x %08x>%08x", mMicSync[i].Off, Cur, mMicSync[i].Val);
      MmioWrite32 (AFE_BASE + mMicSync[i].Off, mMicSync[i].Val);
      N++;
    }
  }

  AfeW (mMicStart, ARRAY_SIZE (mMicStart));      // 含 AUDIO_TOP 全開：之後才可碰 SRAM
  for (i = 0; i < MIC_WORDS; i++) {
    MmioWrite32 (MIC_RING + i * 4, MIC_MARK);
  }

  MmioWrite32 (AFE_BASE + 0x0BB0, MmioRead32 (AFE_BASE + 0x0BB0) | BIT0);    // CM1 啟用（快照 02120A85）
  MmioWrite32 (AFE_BASE + 0x4F30, MmioRead32 (AFE_BASE + 0x4F30) | BIT28);   // VUL9 DMA 開（快照 10330A49）
  Log (C_WHITE, "AUD REC on: sync %u VUL9=%08x CM1=%08x ckD0=%08x -- speak 3 s", N, MmioRead32 (AFE_BASE + 0x4F30),
       MmioRead32 (AFE_BASE + 0x0BB0), MmioRead32 (CK_BASE + CK_CFG_D0));
  MicStats (1);                                  // 開頭先看一眼（填標記後的第一圈）
  mRecFrames = MicRecord (mRecBuf, REC_FRAMES);

  MmioWrite32 (AFE_BASE + 0x4F30, MmioRead32 (AFE_BASE + 0x4F30) & ~BIT28);
  MmioWrite32 (AFE_BASE + 0x0BB0, MmioRead32 (AFE_BASE + 0x0BB0) & ~BIT0);
  MmioWrite32 (AFE_BASE + 0x0BD0, MmioRead32 (AFE_BASE + 0x0BD0) & ~BIT0);
  MmioWrite32 (AFE_BASE + 0x0C50, MmioRead32 (AFE_BASE + 0x0C50) & ~BIT0);
  for (i = 0; i < ARRAY_SIZE (mMicSave2); i++) {
    MmioWrite32 (AFE_BASE + mMicSave2[i], mMicSaved2[i]);
  }

  for (i = 0; i < ARRAY_SIZE (mMicSave); i++) {
    MmioWrite32 (AFE_BASE + mMicSave[i], mMicSaved[i]);
  }

  if ((Ck & 0x00008080) != 0) {
    MmioWrite32 (CK_BASE + CK_CFG_D0 + 4, Ck & 0x00008080);                  // SET：恢復原本關著的閘
  }

  MicPinsOff ();

  Log (C_GREEN, "AUD MIC stopped, restored (TOP3=%08x ckD0=%08x)", MmioRead32 (AFE_BASE + 0x0C), MmioRead32 (CK_BASE + CK_CFG_D0));
  mSpkBusy = FALSE;
}

//
// ---------------- KLIMT_AUDIO_PROTOCOL ----------------
//
// v0.13：介面定義搬到 Include/Protocol/KlimtAudio.h（rev 2）
#include <Protocol/KlimtAudio.h>

STATIC
BOOLEAN
TplOk (
  VOID
  )
{
  EFI_TPL  T;

  T = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  gBS->RestoreTPL (T);
  return (BOOLEAN)(T <= TPL_CALLBACK);
}

STATIC
EFI_STATUS
EFIAPI
ApiTone (
  IN KLIMT_AUDIO_PROTOCOL  *This,
  IN UINT32                Hz,
  IN UINT32                Ms
  )
{
  EFI_TPL     Old;
  EFI_STATUS  Status;

  if ((Hz < 20) || (Hz > 20000) || (Ms == 0) || (Ms > 60000)) {
    return EFI_INVALID_PARAMETER;
  }

  if (!TplOk ()) {
    return EFI_UNSUPPORTED;
  }

  Old     = gBS->RaiseTPL (TPL_CALLBACK);
  Status  = EFI_ALREADY_STARTED;
  if (!mSpkBusy) {
    mOne.Hz = Hz;
    mOne.Ms = Ms;
    Status  = PlayNotes (&mOne, 1);
  }

  gBS->RestoreTPL (Old);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
ApiPcm16 (
  IN KLIMT_AUDIO_PROTOCOL  *This,
  IN CONST INT16           *Samples,
  IN UINTN                 Frames,
  IN UINT32                Rate,
  IN UINT32                Channels
  )
{
  EFI_TPL     Old;
  EFI_STATUS  Status;

  if (!TplOk ()) {
    return EFI_UNSUPPORTED;
  }

  Old    = gBS->RaiseTPL (TPL_CALLBACK);
  Status = PlayPcm (Samples, Frames, Rate, Channels);
  gBS->RestoreTPL (Old);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
ApiStop (
  IN KLIMT_AUDIO_PROTOCOL  *This
  )
{
  EFI_TPL  Old;

  if (!TplOk ()) {
    return EFI_UNSUPPORTED;
  }

  Old = gBS->RaiseTPL (TPL_CALLBACK);
  SpkStop ();
  gBS->RestoreTPL (Old);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ApiSetVolume (
  IN KLIMT_AUDIO_PROTOCOL  *This,
  IN UINT32                Level
  )
{
  if (Level > 10) {
    return EFI_INVALID_PARAMETER;
  }

  mVol = Level;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ApiStatus (
  IN  KLIMT_AUDIO_PROTOCOL  *This,
  OUT BOOLEAN               *Playing,
  OUT UINT32                *Level
  )
{
  if ((Playing == NULL) || (Level == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *Playing = mSpkBusy;
  *Level   = mVol;
  return EFI_SUCCESS;
}

/** v0.13：\klimt.wav（給愛麗絲）或 1 kHz 測試音。FromWav 回報實際播的是哪個。 **/
STATIC
EFI_STATUS
EFIAPI
ApiPlayFile (
  IN  KLIMT_AUDIO_PROTOCOL  *This,
  OUT BOOLEAN               *FromWav
  )
{
  EFI_TPL      Old;
  EFI_STATUS   Status;
  CONST INT16  *Pcm;
  UINTN        Frames;
  UINT32       Rate;
  UINT32       Ch;

  if (FromWav != NULL) {
    *FromWav = FALSE;
  }

  if (!mAudReady) {
    return EFI_NOT_READY;
  }

  if (!TplOk ()) {
    return EFI_UNSUPPORTED;
  }

  if (mSpkBusy) {
    return EFI_ALREADY_STARTED;
  }

  Pcm    = NULL;
  Frames = 0;
  Rate   = 0;
  Ch     = 0;
  Status = WavLoad (&Pcm, &Frames, &Rate, &Ch);    // 檔案讀取：在呼叫端 TPL 做（不提高）
  Old    = gBS->RaiseTPL (TPL_CALLBACK);
  if (!EFI_ERROR (Status)) {
    if (FromWav != NULL) {
      *FromWav = TRUE;
    }

    Status = PlayPcm (Pcm, Frames, Rate, Ch);
    Log (C_WHITE, "AUD play klimt.wav: %r", Status);
  } else {
    Status = PlayNotes (mTest, ARRAY_SIZE (mTest));
    Log (C_WHITE, "AUD no klimt.wav, 1 kHz test: %r", Status);
  }

  gBS->RestoreTPL (Old);
  return Status;
}

/** v0.13：錄 3 秒（阻塞）→ 後製 → 播出。Frames 回報錄到的幀數（48 kHz）。 **/
STATIC
EFI_STATUS
EFIAPI
ApiRecordPlayback (
  IN  KLIMT_AUDIO_PROTOCOL  *This,
  OUT UINTN                 *Frames
  )
{
  EFI_TPL     Old;
  EFI_STATUS  Status;

  if (Frames != NULL) {
    *Frames = 0;
  }

  if (!mAudReady) {
    return EFI_NOT_READY;
  }

  if (!TplOk ()) {
    return EFI_UNSUPPORTED;
  }

  if (mSpkBusy) {
    return EFI_ALREADY_STARTED;
  }

  Old = gBS->RaiseTPL (TPL_CALLBACK);              // 與 v0.12 按鍵回呼相同的 TPL
  Log (C_WHITE, "AUD REC (Boot Menu) 3 s, then play back");
  MicProbe ();
  if (Frames != NULL) {
    *Frames = mRecFrames;
  }

  if (mRecFrames >= 48) {
    RecPost (mRecBuf, mRecFrames);
    Status = PlayPcm (mRecBuf, mRecFrames, 48000, 2);
    Log (C_WHITE, "AUD REC play back: %r", Status);
  } else {
    Status = EFI_DEVICE_ERROR;
    Log (C_YELLOW, "AUD REC got %u frames, nothing to play", (UINT32)mRecFrames);
  }

  gBS->RestoreTPL (Old);
  return Status;
}

STATIC
BOOLEAN
EFIAPI
ApiIsReady (
  IN KLIMT_AUDIO_PROTOCOL  *This
  )
{
  return mAudReady;
}

STATIC KLIMT_AUDIO_PROTOCOL  mAudProto = {
  KLIMT_AUDIO_PROTOCOL_REVISION, ApiTone, ApiPcm16, ApiStop, ApiSetVolume, ApiStatus,
  ApiPlayFile, ApiRecordPlayback, ApiIsReady
};
STATIC EFI_GUID              mKlimtAudioGuid = KLIMT_AUDIO_PROTOCOL_GUID;

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_EVENT  T;

  gBS->CloseEvent (Event);
  if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnTimer, NULL, &T)) &&
      EFI_ERROR (gBS->SetTimer (T, TimerRelative, (UINT64)AUD_DELAY_S * 10 * 1000 * 1000)))
  {
    gBS->CloseEvent (T);
  }
  // v0.13：不再輪詢音量＋（Boot Menu 用音量鍵；測試改由選單呼叫 PlayFile／RecordPlayback）
}

EFI_STATUS
EFIAPI
KlimtAudProbeDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Rtb;
  EFI_HANDLE  H;

  SinInit ();
  if (EFI_ERROR (gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnSpkEnd, NULL, &mEndEv))) {
    mEndEv = NULL;                               // 沒有結束事件時，音源播完靠按住音量＋停止
  }

  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, OnReadyToBoot, NULL, &gEfiEventReadyToBootGuid, &Rtb);
  if (!EFI_ERROR (Status)) {
    H = NULL;
    (VOID)gBS->InstallMultipleProtocolInterfaces (&H, &mKlimtAudioGuid, &mAudProto, NULL);
  }

  return Status;
}
