/* SPDX-License-Identifier: GPL-2.0-only */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /** @file
  KlimtGopDxe — MT6991 (klimt / Xiaomi 15T Pro) UEFI Graphics Output Protocol。

  V9.7（2026-12-08）：bm1 實機開機前 ~8 s 花屏（直條紋）。V9.6 在 PENDING 時 KlimtDiag 不畫也不送幀，進入點只送
    一幀；V9.5 每印一行就送一幀，交接後頭幾幀失敗也會被後面的蓋過。V9.7：進入點畫完開機畫面連送 3 幀（間隔 20 ms），
    非 DEBUG 模式下每行診斷仍標記 mDirty（33 ms flush tick 送幀，畫面內容不變）。其餘同 V9.6。
  V9.6（2026-12-08）：螢幕 log 與隨身碟 log.txt 半退役，改由 Boot Menu（KlimtBootApp v0.6）的「Debug Mode」決定。
    · 開機先進 PENDING：診斷行照樣收進記憶體（環＋log.txt 緩衝），但不畫、不寫隨身碟；開機畫面改成黑底小標題。
    · KlimtDiag 介面（Include/Protocol/KlimtDiag.h rev 0x00090006）加 SetMode：DEBUG＝V9.5 行為（整個環重畫、
      log.txt 從第一行補寫）、QUIET＝不畫不寫、MENU＝選單佔用畫面。
    · 60 s 內沒有人呼叫 SetMode（選單沒出來＝開機卡住）→ 自動切 DEBUG，照樣看得到 log。
    · 心跳列、LOG REPAINT、log.txt 同步只在 DEBUG 做；送幀（GCE／cpu3 交接）與其他邏輯完全不變。

  V9.5（2026-11-26）：送幀改由 GCE（CMDQ）thread 3 硬體 trigger loop 承擔，cpu3 不再喚醒。gce7 找到關鍵
  （mminfra_ao+0x418 bit0 gce-ddr-sel-wla），gce8 實測同一支程式 120 fps（每個 TE 一幀）。ReadyToBoot 時
  KlimtRefreshHandoff：先 KlimtGceRefreshStart（VM map、bus_gctl、mask、WLA、指令頁 EfiReservedMemoryType），
  100 ms 內沒有幀完成就還原並走 V9.4 的 cpu3 路徑。GCE 模式不安裝 CR 設定表 → KlimtUsbDxe 在 EBS 走「no CR
  table -> keep VBUS」，USB 重插交給 Windows 的 KlimtUsbC（無 CCS 6 s 切 VBUS）。心跳列 GCE=有幀的秒數。
  V9.4（2026-10-21）：送幀核心 refresh.S v1.2——每幀多跑一段 USB 重新插入代理（交接後恢復 VBUS）。cpu3 啟動成功後
  以 UEFI 設定表公開送幀頁面實體位址（GUID KLIMT_CR_TABLE_GUID），KlimtUsbDxe V4.4 在 ExitBootServices 時找到它、
  切掉 OTG_EN 並把代理上膛：代理等 xHCI USBCMD.RS 先 0 再 1（Windows USBXHCI 重置並啟動控制器）＋延遲，
  再以 PMIF SWINF2 寫回 OTG_EN 原值。原送幀路徑 74 條指令原樣保留（只插入代理 57 條）。
  V9.3（2026-10-18）：送幀核心改在 ReadyToBoot 當下啟動（BDS 隨後就啟動 Windows 開機管理程式，ExitBootServices
  的時機不由我們控制，cpu3 必須在那之前就在送幀）；每秒檢查的觸發保留為備援（共用 mCrTried，不會重複啟動）。
  acpi1 實機：ACPI 自我檢查 PASS；CR 照常 30 fps、busy=0。

  V9.2（2026-10-18）：送幀核心（CR）——ReadyToBoot 後 15 s 以 PSCI CPU_ON 喚醒 cpu3（MPIDR 0x300），在 EfiReservedMemoryType
  的一頁裡跑 296 bytes 的位置無關組語迴圈（refresh.S v1.1）：每 1/30 s 做一次與 KlimtKickMutex＋KlimtKickDsi 相同的送幀；成功回報
  後主核心所有送幀一律停用（KlimtFlushFrame 直接返回），畫面完全交給 cpu3。每秒檢查幀數，連 2 秒不動就停掉 cpu3、切回軟體送幀。
  目的：ExitBootServices 後 Windows 不會送幀，畫面要靠這顆不列入 MADT 的核心持續更新；先在 UEFI 階段驗證。
  依據：pm4 實測 PSCI CPU_ON 可從 EL1 喚醒次核心（EL1、MMU／快取關），但 context_id 不會放進 x0 → 程式以 adr 自定位。
  參數區依寫入者分快取線（+0x00～+0x3F 只 cpu3 寫、+0x40 起只主核心寫），避免快取與非快取寫入者搶同一條線蓋掉計數。
  模擬驗證（Unicorn）：寫入序列與 GOP 相同、無越界寫入、cpu3 只寫第一條線、停止時 state=2 並 CPU_OFF。心跳列顯示 CR=幀數。

  V9.1（2026-10-08）：log 檔名跟著映像——建置指令把 klimt-<tag>-boot.img 的 <tag> 寫進 Include/KlimtBuildTag.h，
  檔名＝\<tag>_log.txt（tag 空＝\log.txt）；檔頭印 KLIMT-TAG:<tag> 與檔名。log.txt 改存完整一行（KlimtDiag 先格式化到
  160 bytes，畫面只取前 76 字）——hm1 的 `merged=2x` 在畫面與舊 log 都被截成 `merged=2`。
  V9.0（2026-10-07）：修 V8.9 開機卡在小米 Logo＋看門狗重開——第一行標頭用 AsciiSPrint (mLogBuf, 0x100000, …)，
  BufferSize 1,048,576 > PcdMaximumAsciiStringLength 1,000,000 → BasePrintLib SAFE_PRINT_CONSTRAINT_CHECK ASSERT（DEBUG 版
  PcdDebugPropertyMask 0x2f 原地停住），GOP 第一次 KlimtDiag 就卡死；WdtDxe 派發在 GOP 之後 → 看門狗逾時重開。改為先印到
  區域緩衝再 CopyMem；截斷註記改固定字串。其餘 log.txt 功能同 V8.9。
  V8.9（2026-10-07）：新功能「log 存隨身碟」——KlimtDiag 每一行另存到 1 MiB 記憶體緩衝（[秒.毫秒] 等級標記 內文，
  CRLF；等級 E 紅／W 黃／+ 綠／* 青／M 洋紅），flush tick 每 ~3 s 把新內容追加到第一個可寫 USB 檔案系統（裝置路徑含
  USB 節點才算，絕不寫 UFS）根目錄的 \log.txt 並 Flush；換碟或大小對不上就刪掉重建、整份重寫；首次成功印
  `LOGFILE usb \log.txt N bytes`，錯誤印 `LOGFILE <步驟> <狀態>`（前 5 次）。緩衝滿則附截斷註記後停止記錄。
  V8.8（2026-10-06 第二輪審查）：G07 主控台大面積填色（ClearScreen）後，flush tick 依固定槽位重畫診斷環並印
  `LOG REPAINT #n`——以前清屏前印的行（END-OF-DXE、WDT 等）會永遠消失；mLogCount 註解 % 40 更正為 % KLIMT_LOG_LINES。
  V8.7（2026-10-04 全模組審查）：診斷字串讀取先比邊界再讀內容（cppcheck arrayIndexThenCheck／OutOfBounds）；行為不變。
  V8.6（2026-10-01，另一位 AI 助手稽核 G01～G06，核對屬實後修正；正常路徑行為不變）：
    G01 ConOut 合併：只有 EFI_NOT_FOUND 才當「不存在」；其他讀取錯誤直接回錯、不寫（舊版會把既有 ConOut 蓋成只剩本 GOP）。
    G02 判斷 ConOut 是否已含本 GOP：逐節點走訪，整個 20 bytes vendor 節點（類型、長度、完整 GUID）相同才算（舊版只比 GUID 前 4 bytes）。
    G03 VideoToBltBuffer／BufferToVideo：BltBuffer 側位址做溢位與 4-byte 對齊檢查（極端 Delta／座標不得繞回）。
    G04 DSI 等忙逾時：不寫 CMDQ／START，計數 DT（狀態列顯示），下一幀再送（舊版逾時照樣啟動傳輸）。
    G06 Entry 的 SetTimer 失敗時關掉事件；EndOfDxe 重新武裝計時器檢查結果。
    已知限制（記錄、未改）：G05 診斷字會直接畫在畫面上（bring-up overlay）；uptime 以 timer 次數計，非精確秒。

  來源說明
  --------
  本檔的早期版本是本專案自己寫的，但原始碼在一次 VM 崩潰時遺失，因此由
  本專案自己當時建出的兩顆映像反編譯還原。兩顆是同一支驅動的兩個版本：

    · m4v13p    —— 較新、較完整，Blt 自包含（FUN_00003b1c）。本檔以它為準。
    · m4v6fix2  —— 同一份程式，但 Blt 被手工修補過：0x00003B1C 整個被覆寫成
                   一條 "b FUN_0000d014"，跳進手工加的 .fix 節，改用
                   This->Mode->Info 驗證邊界（FUN_0000d014 → FUN_0000d094）。
                   見下方 KLIMT_GOP_SPEC_STRICT_BLT。

  兩顆的資料區（字型、色表、GUID、mode 結構、device path）逐位元組相同，
  字串只差 banner 從 "M4V6" 變 "V8 DIAG"。本檔採 v13p 的 "V8 DIAG"。

  每個函式上方都標註它對應反編譯裡的哪個 FUN_xxxxxxxx，方便日後回查。

  已定案的硬體事實（皆經實機驗證）
  ------------------------------------------------------------
    · framebuffer   0xFC990000，1280 x 2772，stride 5120 bytes (0x500 dwords)
    · pixel format  記憶體裡是 0x00RRGGBB = 位元組序 B,G,R,X
                    = UEFI 的 PixelBlueGreenRedReserved8BitPerColor (=1)
    · 送一幀        mmsys mutex EN + DSI cmdq write_memory_start + DSI_START 0->1
    · mutex base    0x32020000 / 0x32420000 / 0x32820000 / 0x32C20000，
                    stride 0x20，MOD0=+0x34 MOD1=+0x38 EN=+0x20
    · DSI0          0x32490000；CMDQ0=+0x400、CMDQ_SIZE=+0x44、INTSTA=+0x0C(bit31 busy)
    · GOP Mode 結構 FrameBufferSize 用 0x00D98000（= 相鄰兩個 framebuffer 的間距，
                    比 1280*2772*4 = 0xD89000 多出尾端 padding，與原映像一致）

  這支驅動做的四件事
  ------------------
    1. 開機畫面：頂端四色帶 + 標題 + 一個 40 行的診斷文字環（自己用點陣字型畫）
    2. 安裝 GOP —— 重點：是跟一個 vendor device path **一起**裝在同一個 handle 上。
       少了 DevicePath 有兩個消費者會直接跳過我們：
         · PBM Light 的 BeforeConsole 對每個 GOP handle 做 DevicePathFromHandle()
           再加進 ConOut／ErrOut，拿不到就印 "device path not found" 跳過
         · GraphicsConsoleDxe 的 Supported() 以 BY_DRIVER 開 DevicePath，失敗就
           goto Error，不綁定
    3. 一個 33ms 週期 timer：dirty 就送幀。command mode 面板不會自己更新，
       這就是 UEFI 期的「持續送幀」解法。
    4. 自我診斷 + **自我修補**：開機後約 12 秒（或 ReadyToBoot 後 4 秒）做一次
       PROBE，測 gST->ConOut->OutputString 有沒有讓 Blt 計數增加；沒有的話就
       把自己的 device path 追加進 ConOut NV 變數，再 ConnectController 一次。

  版本
  ----
    · V8   —— 由反編譯還原，功能與 m4v13p 相同（klimt-gop1-boot.img 實機：
              UEFI 文字主控台上螢幕、CONOUT TEST 綠、PROBE 全過）
    · V8.1 —— 只修畫面重疊：心跳列與診斷環改用不透明繪字；診斷環滿了改成
              環狀繞回＋空白游標列；PROBE 的 SPLIT 行補印目前模式；標題改 V8.1。
              GOP／送幀／事件／修補邏輯一行都沒動。
              （klimt-gop2-boot.img 實機：兩處疊字消失，CUR=1 80x50）
    · V8.2 —— marker protocol 介面加上 PrintLine／Revision（Include/Protocol/
              KlimtDiag.h），讓 UFS／觸控等其他驅動能印大字診斷列；標題改 V8.2。
    · V8.5（2026-09-26）—— 診斷環擴展：40 行→53 行、每行 71→76 字（繪字函式
      上限 0x4C 本來就是 76）；心跳列 y 0x802→0xA0A（2570，避開底部 BDS 進度條）；
      心跳列下方原 IMGMAP 小字區（End-of-DXE 畫、隨即被 BDS 全螢幕清除，實機從未
      看得到）改預設不畫，讓給診斷環；以 STATIC_ASSERT 保證版面不重疊。PrintLine
      介面與 Revision 不變，舊驅動的 71 字行照常顯示。
    · V8.4（2026-09-26）—— 複審 V8.3 後的加固，不改任何已實機驗證的路徑：
      KLIMT_GOP_SPEC_STRICT_BLT 改 1（BltBuffer 側座標照 UEFI 規格計入，Delta=0
      配非 0 緩衝座標回 INVALID_PARAMETER；GraphicsConsole 一律傳 0 故不受影響，
      為 Windows Boot Manager 預備）；Blt 邊界檢查改成防 UINTN 溢位的寫法；
      64-bit 列複製快速路徑加上呼叫者緩衝 8-byte 對齊條件；FlushTick 改成先清
      mDirty 再送幀。
    · V8.3（2026-09-25）—— 修 TPL 重入：KlimtFlushFrame 與 KlimtDiag 本體以
      RaiseTPL(TPL_NOTIFY) 包起來。原本 APPLICATION 等級的 PrintLine（UFS4、
      TP2）會被 TPL_CALLBACK 的 33 ms flush timer 插在 CMDQ0 與 START 之間，
      造成送幀序列交錯、打斷傳輸中的幀；兩行也可能搶到同一個環狀槽位

  注意
  ----
    · 這支自己管畫面、自己送幀，和 KlimtDisplayDxe 是二選一，不要同時裝。
    · depex = TRUE，DXE 第一輪就跑。
    · 它不碰看門狗（WDT 仍由 KlimtWdtDxe 管）。
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/DevicePath.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleTextOut.h>
#include <Protocol/SimpleFileSystem.h>        // V8.9：log.txt
#include <Protocol/BlockIo.h>                 // V8.9：略過唯讀媒體
#include <Guid/GlobalVariable.h>
#include <Guid/EventGroup.h>
#include <Guid/ConsoleOutDevice.h>
#include <Guid/StandardErrorDevice.h>
#include <Protocol/KlimtDiag.h>
#include <KlimtQuiet.h>
#include <KlimtBuildTag.h>                    // V9.1：建置指令依映像名稱產生（klimt-<tag>-boot.img → <tag>）

#include "KlimtGopFont.h"

// ---------------------------------------------------------------------------
//  硬體常數
// ---------------------------------------------------------------------------

#define KLIMT_FB_BASE            0xFC990000ULL
#define KLIMT_FB_WIDTH           0x500      // 1280
#define KLIMT_FB_HEIGHT          0xAD4      // 2772
#define KLIMT_FB_STRIDE_PX       0x500      // 每列 1280 dwords（= 5120 bytes）
#define KLIMT_FB_SIZE            0x00D98000ULL

#define KLIMT_DSI0_BASE          0x32490000
#define KLIMT_DSI_START          (KLIMT_DSI0_BASE + 0x000)
#define KLIMT_DSI_INTSTA         (KLIMT_DSI0_BASE + 0x00C)
#define KLIMT_DSI_CMDQ_SIZE      (KLIMT_DSI0_BASE + 0x044)
#define KLIMT_DSI_CMDQ0          (KLIMT_DSI0_BASE + 0x400)
#define KLIMT_DSI_CMDQ_WMS       0x002C3909  // DCS long write, 0x2C = write_memory_start
#define KLIMT_DSI_BUSY_WAIT      0x200000

#define KLIMT_MUTEX_BASES        4
#define KLIMT_MUTEX_PER_BASE     5
#define KLIMT_MUTEX_EN(B, I)     ((B) + 0x20 + (I) * 0x20)
#define KLIMT_MUTEX_MOD0(B, I)   ((B) + 0x34 + (I) * 0x20)
#define KLIMT_MUTEX_MOD1(B, I)   ((B) + 0x38 + (I) * 0x20)

#define KLIMT_FLUSH_PERIOD_100NS 330000     // 33 ms

// V9.2 送幀核心（CR）
#define KLIMT_CR_MPIDR           0x300      // cpu3（小核），不列入 Windows 的 MADT
#define KLIMT_CR_START_DELAY_S   15         // ReadyToBoot 後幾秒接手（PM 探針的次核心測試早已結束）
#define KLIMT_CR_FPS             30
#define KLIMT_CR_P               0x800      // 參數區在頁內的位移
#define KLIMT_CR_MAGIC           0x3152434BU  // 'KCR1'
//
// V9.4：送幀頁面的設定表 GUID（KlimtUsbDxe V4.4 用同一值找頁面、上膛 USB 代理）。表格指標＝頁面實體位址。
//
STATIC EFI_GUID  mKlimtCrTableGuid = { 0x6b1f3c2a, 0x9d4e, 0x4f7a, { 0x8c, 0x21, 0x5e, 0x0b, 0x73, 0xa4, 0xd9, 0x16 } };

// 診斷文字環
#define KLIMT_LOG_LINES          0x35       // V8.5：53 行（原 40）
#define KLIMT_LOG_WIDTH          0x4D       // V8.5：每行 77 bytes（原 72）
#define KLIMT_LOG_X              0x18
#define KLIMT_LOG_Y              0x150
#define KLIMT_LOG_PITCH          0x2A
#define KLIMT_LOG_SCALE          2
#define KLIMT_LOG_CHARS          (KLIMT_LOG_WIDTH - 1)   // 一行最多 76 個可見字元（= 繪字上限 0x4C）
#define KLIMT_BG_SAMPLE_X        4                       // 取背景色的位置：左邊界，永遠在文字與主控台框之外

// 心跳列 / IMGMAP 列
#define KLIMT_HB_Y               0xA0A      // V8.5：2570（原 0x802＝2050）
#define KLIMT_HB_CHARS           48     // "UP=4294967295s BLT=4294967295 FL=4294967295" 最長 44 字
#define KLIMT_IMGMAP_Y           0x83E
#define KLIMT_IMGMAP_PITCH       0x15
#define KLIMT_IMGMAP_DRAW        0          // V8.5：小字映像地圖不再畫（該區歸診斷環；比對結果仍走 KlimtDiag）

//
// V8.5 版面保證：最後一行診斷環（字高 16*SCALE）不壓到心跳列；心跳列（方塊高 0x26）
// 不壓到 BDS 進度條（BootLogo：y = 2772*48/50 = 2661，標題字再往上 ~20 px ≈ 2641）；
// 最長一行不超出畫面寬。
//
STATIC_ASSERT (KLIMT_LOG_Y + (KLIMT_LOG_LINES - 1) * KLIMT_LOG_PITCH + 16 * KLIMT_LOG_SCALE < KLIMT_HB_Y, "log ring overlaps heartbeat");
STATIC_ASSERT (KLIMT_HB_Y + 0x26 < 2640, "heartbeat overlaps BDS progress bar");
STATIC_ASSERT (KLIMT_LOG_X + (KLIMT_LOG_WIDTH - 1) * 8 * KLIMT_LOG_SCALE <= KLIMT_FB_WIDTH, "log line wider than screen");
STATIC_ASSERT (KLIMT_LOG_WIDTH - 1 <= 0x4C, "log width exceeds KlimtDrawText cap");

//
// 兩顆參考映像在 Blt 上唯一的實質差異，就是這個開關：
//
//   0 = m4v13p 的行為。VideoToBltBuffer / BufferToVideo 直接忽略 BltBuffer
//       那一側的座標（op1 的 DestX/Y、op2 的 SourceX/Y），只用 Delta 逐列推進。
//   1 = m4v6fix2 的行為。它把 0x3B1C 改成一條 "b FUN_0000d014" 跳板，新的 Blt
//       改為讀 This->Mode->Info 驗證，並且會把 BltBuffer 側的座標算進偏移，
//       Delta==0 時若那組座標非 0 還會直接回 EFI_INVALID_PARAMETER
//       —— 語意與 EDK2 自己的 FrameBufferBltLib 一致。
//
// GraphicsConsoleDxe 呼叫時 BltBuffer 側一律是 0，所以兩者在 UEFI 文字主控台
// 這條路上完全等價。先以 0 保持與 m4v13p 逐項相同；之後若有別的取用者
// （例如 Windows Boot Manager 的 BGRT 路徑）傳非 0 偏移，再改成 1。
//
// V8.4：矩形是否超出 [0, Max)。寫成 W > Max || X > Max - W，避免 X + W 在
// UINTN 上溢位繞回而通過檢查（呼叫者傳極大 Width 時會寫出 framebuffer）。
//
#define KLIMT_RECT_OUT(X, W, Max)  (((W) > (Max)) || ((X) > ((Max) - (W))))

#define KLIMT_GOP_SPEC_STRICT_BLT  1           // V8.4：改 1（見檔頭 V8.4）

// ---------------------------------------------------------------------------
//  靜態資料（對應反編譯的 .data / .rodata）
// ---------------------------------------------------------------------------

// DAT_00008888：四個 mmsys mutex base
STATIC CONST UINT32  mMutexBase[KLIMT_MUTEX_BASES] = {
  0x32020000, 0x32420000, 0x32820000, 0x32C20000
};

STATIC CONST UINT32  mCrBlob[] = {   // source: tools/blobsrc/refresh_v1_2.S
  0x10000014, 0x91200295, 0x52800020, 0xB90032A0, 0xD5033F9F, 0xD50B7E35, 0xD5033F9F, 0xD53BE056,
  0xB94042A0, 0x34000E00, 0xF94026A1, 0x8B0102D6, 0xD53BE042, 0xEB16005F, 0x54FFFFC3, 0xCB160043,
  0xEB01007F, 0x54000043, 0xAA0203F6, 0x910142A6, 0xD2800004, 0xF86478C5, 0xB4000185, 0xD2800007,
  0x8B0714A8, 0xB9403509, 0xB940390A, 0x2A0A0129, 0x34000069, 0x5280002B, 0xB900210B, 0x910004E7,
  0xF10014FF, 0x54FFFEE3, 0x91000484, 0xF100109F, 0x54FFFE23, 0xF9403AAC, 0x52A0040D, 0xB9400D8E,
  0x36F800EE, 0x710005AD, 0x54FFFFA1, 0xF94012AF, 0x910005EF, 0xF90012AF, 0x1400000D, 0xD5033F9F,
  0x52872130, 0x72A00590, 0xB9040190, 0x52900030, 0xB9004590, 0xB900019F, 0x52800030, 0xB9000190,
  0xF9400EAF, 0x910005EF, 0xF9000EAF, 0xF90016A2, 0xB94082A0, 0x34000700, 0xB94036A3, 0x7100107F,
  0x540006A2, 0xB9403AA4, 0x11000484, 0xF94046A5, 0xB94000A6, 0x35000083, 0x52800023, 0x52800004,
  0x1400002B, 0x7100047F, 0x540000A1, 0x370001E6, 0x52800043, 0x52800004, 0x14000025, 0x7100087F,
  0x540000A1, 0x36000126, 0x52800063, 0x52800004, 0x1400001F, 0xB940A2A7, 0x6B07009F, 0x54000383,
  0x52800083, 0x14000005, 0xB940A6A7, 0x6B07009F, 0x540002E3, 0x528000A3, 0xF9404AA8, 0x52A00209,
  0xB948A90A, 0x721F095F, 0x540000A0, 0x71000529, 0x54FFFF81, 0x528000C3, 0x1400000D, 0xB9409EAB,
  0xB908850B, 0xB9409AAB, 0xB908810B, 0xD5033F9F, 0x52A00209, 0xB948A90A, 0x721F095F, 0x54000080,
  0x71000529, 0x54FFFF81, 0x528000C3, 0xB90036A3, 0xB9003AA4, 0xD5033F9F, 0xD50B7E35, 0xD5033F9F,
  0x17FFFF90, 0x52800040, 0xB90032A0, 0xD5033F9F, 0xD50B7E35, 0xD5033F9F, 0xD2800040, 0xF2B08000,
  0xD4000003, 0xD503205F, 0x17FFFFFF,
};

STATIC BOOLEAN               mCoreRefresh = FALSE;   // TRUE＝畫面由 cpu3（V9.5：或 GCE）送幀
STATIC BOOLEAN               mGceRefresh  = FALSE;   // V9.5：TRUE＝畫面由 GCE 送幀
STATIC BOOLEAN               mCrTried     = FALSE;
STATIC EFI_PHYSICAL_ADDRESS  mCrPa        = 0;
STATIC UINT64                mCrLast      = 0;
STATIC UINT32                mCrStall     = 0;

// DAT_00008898：開機色帶（紅 綠 藍 白）
STATIC CONST UINT32  mBootBars[4] = {
  0x00FF0000, 0x0000FF00, 0x000000FF, 0x00FFFFFF
};

//
// DAT_00008F30：vendor device path（20 bytes 節點 + 4 bytes END），共 0x18。
// GUID 35dab5bc-b714-40b6-a604-3622f0fe9cc1。
// 這份東西有兩個用途：裝 GOP 時一起裝、以及塞進 ConOut 變數。
//
#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} KLIMT_GOP_DEVICE_PATH;
#pragma pack()

STATIC CONST KLIMT_GOP_DEVICE_PATH  mKlimtGopDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } },
    { 0x35dab5bc, 0xb714, 0x40b6, { 0xa6, 0x04, 0x36, 0x22, 0xf0, 0xfe, 0x9c, 0xc1 } }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

//
// 原映像 0x00008F30 起就是 0x18 bytes：
//   01 04 14 00 bc b5 da 35 14 b7 b6 40 a6 04 36 22 f0 fe 9c c1 7f ff 04 00
// 這行保證我們的結構定義沒被 padding 破壞（ConOut 變數的追加長度依賴它）。
//
STATIC_ASSERT (sizeof (KLIMT_GOP_DEVICE_PATH) == 0x18, "KlimtGop device path must be 24 bytes");

// vendor GUID 的前 4 個 bytes，用來在 ConOut 變數裡找自己（FUN_00001cb4）
#define KLIMT_DP_SIG0  0xBC
#define KLIMT_DP_SIG1  0xB5
#define KLIMT_DP_SIG2  0xDA
#define KLIMT_DP_SIG3  0x35

// DAT_0000B058：marker protocol GUID
STATIC CONST EFI_GUID  mKlimtGopMarkerGuid = KLIMT_DIAG_PROTOCOL_GUID;

// ---------------------------------------------------------------------------
//  執行期狀態（對應反編譯的 DAT_0000Bxxx）
// ---------------------------------------------------------------------------

STATIC EFI_HANDLE  mGopHandle    = NULL;    // DAT_0000B098
STATIC EFI_HANDLE  mMarkerHandle = NULL;    // DAT_0000BD20

STATIC EFI_EVENT   mFlushEvent   = NULL;    // DAT_0000B0A0  33ms timer
STATIC EFI_EVENT   mEodxeEvent   = NULL;    // DAT_0000B0A8
STATIC EFI_EVENT   mRtbEvent     = NULL;    // DAT_0000B0B0
STATIC EFI_EVENT   mStoEvent     = NULL;    // DAT_0000B0B8
STATIC VOID        *mStoReg      = NULL;    // DAT_0000B0C0
STATIC EFI_EVENT   mCodvEvent    = NULL;    // DAT_0000B0C8
STATIC VOID        *mCodvReg     = NULL;    // DAT_0000B0D0
STATIC EFI_EVENT   mEodxe2Event  = NULL;    // DAT_0000B0D8  End-of-DXE + 2s
STATIC EFI_EVENT   mSerrEvent    = NULL;    // DAT_0000B120
STATIC VOID        *mSerrReg     = NULL;    // DAT_0000B128

STATIC BOOLEAN     mDirty        = FALSE;   // DAT_0000B0E2
STATIC BOOLEAN     mStoExitDone  = FALSE;   // DAT_0000B0E3
STATIC BOOLEAN     mCodvExitDone = FALSE;   // DAT_0000B0E4
STATIC BOOLEAN     mSerrExitDone = FALSE;   // DAT_0000B0E5
STATIC BOOLEAN     mTickAlive    = FALSE;   // DAT_0000B0E6
STATIC BOOLEAN     mEodxe2Done   = FALSE;   // DAT_0000B0E1
STATIC BOOLEAN     mCodvOnGop    = FALSE;   // DAT_0000B0E0
STATIC BOOLEAN     mSerrOnGop    = FALSE;   // DAT_0000B130
STATIC BOOLEAN     mStoBound     = FALSE;   // DAT_0000B10D
STATIC BOOLEAN     mRtbSeen      = FALSE;   // DAT_0000B104
STATIC BOOLEAN     mProbeDone    = FALSE;   // DAT_0000B10C

STATIC UINT32      mTickCount    = 0;       // DAT_0000B0E8
STATIC UINT32      mUptime       = 0;       // DAT_0000B0F0（每 30 tick +1，≈ 秒）
STATIC UINT32      mRtbUptime    = 0;       // DAT_0000B108
STATIC UINT32      mBltCount     = 0;       // DAT_0000B0F4
STATIC UINT32      mQueryCount   = 0;       // DAT_0000B0F8
STATIC UINT32      mSetModeCount = 0;       // DAT_0000B0FC
STATIC UINT32      mFlushCount   = 0;       // DAT_0000B100
STATIC UINT32      mDsiBusyTimeout = 0;     // V8.6 G04：DSI 等忙逾時次數
STATIC UINT32      mStoOther     = 0;       // DAT_0000B110
STATIC UINT32      mCodvOther    = 0;       // DAT_0000B114
STATIC UINT32      mSerrOther    = 0;       // DAT_0000B118

// QueryMode 前 8 次的呼叫者返回位址（DAT_0000BD28），用來認出是誰在用 GOP
STATIC VOID        *mQueryFrom[8];

// 診斷文字環（DAT_0000B138 文字、DAT_0000BC78 顏色、DAT_0000BD18 目前行）
STATIC CHAR8       mLogText[KLIMT_LOG_LINES][KLIMT_LOG_WIDTH];
STATIC UINT32      mLogColor[KLIMT_LOG_LINES];
STATIC UINT32      mDiagMode = KLIMT_DIAG_MODE_PENDING;   // V9.6
STATIC BOOLEAN     mDiagModeSet = FALSE;                  // V9.6：有人呼叫過 SetMode
#define KLIMT_DIAG_WATCHDOG_S  60                         // V9.6：這麼久沒人設模式就自動 DEBUG
STATIC UINTN       mLogCount = 0;    // 總共寫過幾行；槽位 = mLogCount % KLIMT_LOG_LINES（V8.1 起改成環狀）
STATIC BOOLEAN     mLogRepaint  = FALSE;   // V8.8 G07：大面積填色後，由 flush tick 重畫診斷環
STATIC UINT32      mLogRepaints = 0;

//
// V8.9：所有顯示過的診斷行另存一份到記憶體緩衝，定期寫到 USB 隨身碟根目錄的 \log.txt。
//
#define KLIMT_LOGBUF_SIZE     0x100000          // 1 MiB（約 1.2 萬行）
#define KLIMT_LOGFILE_PERIOD  90                // 每 90 tick（≈3 s）同步一次
#ifndef KLIMT_BUILD_TAG
#define KLIMT_BUILD_TAG       ""
#endif
#define KLIMT_TAG_MARK        "KLIMT-TAG:" KLIMT_BUILD_TAG   // 建置後可用 strings 核對
#define KLIMT_LOG_FULL        160               // V9.1：log.txt 保留完整一行；畫面只取前 KLIMT_LOG_WIDTH-1 字
STATIC CHAR16      mLogFileName[48];            // V9.1：\<tag>_log.txt（tag 空＝\log.txt）
STATIC CHAR8       *mLogBuf          = NULL;    // 第一次 KlimtDiag 時配置
STATIC BOOLEAN     mLogAllocTried    = FALSE;
STATIC UINTN       mLogLen           = 0;       // 緩衝內 bytes
STATIC UINT32      mLogDropped       = 0;       // 緩衝滿後丟掉的行數
STATIC UINTN       mLogWritten       = 0;       // 已寫進目前 log.txt 的 bytes
STATIC EFI_HANDLE  mLogFsHandle      = NULL;    // 目前寫入的 USB 檔案系統（NULL＝下次整份重寫）
STATIC UINT32      mLogFileErr       = 0;
STATIC BOOLEAN     mLogFileAnnounced = FALSE;
STATIC BOOLEAN     mLogWriting       = FALSE;
STATIC UINT64      mLogT0            = 0;       // 第一行的 CNTVCT
STATIC UINT64      mLogFreq          = 0;

STATIC CONST CHAR8  mLogFullNote[] = "[log buffer full, later lines dropped]\r\n";   // V9.0：40 bytes < 預留 64

STATIC VOID KlimtLogAppend (IN UINT32 Color, IN CONST CHAR8 *Text);

// ---------------------------------------------------------------------------
//  送幀（實證配方）
// ---------------------------------------------------------------------------

/**
  掃過全部 4 x 5 個 mmsys mutex，MOD0/MOD1 任一非 0 就對它的 EN 寫 1。
  LK 交接時會留下一個 live 的 mutex，這是自我探測的作法。
  對應 FUN_00001A10。
**/
STATIC
VOID
KlimtKickMutex (
  VOID
  )
{
  UINT32  B;
  UINT32  I;

  for (B = 0; B < KLIMT_MUTEX_BASES; B++) {
    for (I = 0; I < KLIMT_MUTEX_PER_BASE; I++) {
      if ((MmioRead32 (KLIMT_MUTEX_MOD0 (mMutexBase[B], I)) != 0) ||
          (MmioRead32 (KLIMT_MUTEX_MOD1 (mMutexBase[B], I)) != 0))
      {
        MmioWrite32 (KLIMT_MUTEX_EN (mMutexBase[B], I), 1);
      }
    }
  }
}

/**
  等 DSI 不忙，然後下 write_memory_start 並觸發 START。
  對應 FUN_00001AF4。注意忙碌判斷是「INTSTA 當成有號數 < 0」，也就是 bit31。
**/
STATIC
BOOLEAN
KlimtKickDsi (
  VOID
  )
{
  UINT32  Wait;

  for (Wait = 0; Wait < KLIMT_DSI_BUSY_WAIT; Wait++) {
    if ((INT32)MmioRead32 (KLIMT_DSI_INTSTA) >= 0) {
      break;
    }
  }

  if (Wait == KLIMT_DSI_BUSY_WAIT) {
    mDsiBusyTimeout++;                               // V8.6 G04：仍在忙 → 不啟動新傳輸，下一幀再送
    return FALSE;
  }

  // framebuffer 的寫入必須先對 display engine 可見
  ArmDataSynchronizationBarrier ();

  MmioWrite32 (KLIMT_DSI_CMDQ0,     KLIMT_DSI_CMDQ_WMS);
  MmioWrite32 (KLIMT_DSI_CMDQ_SIZE, 0x8001);
  MmioWrite32 (KLIMT_DSI_START,     0);
  MmioWrite32 (KLIMT_DSI_START,     1);
  return TRUE;
}

/**
  送一幀 = mutex + DSI。對應 FUN_00001B88。
**/
STATIC
VOID
KlimtFlushFrame (
  VOID
  )
{
  EFI_TPL  OldTpl;

  //
  // V8.3：送幀序列（mutex EN → CMDQ0 → SIZE → START 0→1）必須不可分割。
  // 33 ms flush timer 跑在 TPL_CALLBACK，而 PrintLine／Blt 的呼叫者可能在
  // TPL_APPLICATION；沒有這層保護時，timer 可能插在 CMDQ0 與 START 之間
  // 先送一幀，回來後再寫 START 0→1 就會打斷正在傳輸的那一幀。
  // 用 TPL_NOTIFY：GraphicsConsole 的輸出路徑本身就在 NOTIFY，同級提升合法。
  //
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (mCoreRefresh) {                                // V9.2：cpu3 接手送幀，主核心不再碰 DSI
    gBS->RestoreTPL (OldTpl);
    return;
  }

  KlimtKickMutex ();
  (VOID)KlimtKickDsi ();                             // V8.6：逾時已計入 DT
  gBS->RestoreTPL (OldTpl);
}


STATIC
VOID
EFIAPI
KlimtDiag (
  IN UINT32        Color,
  IN CONST CHAR8   *Fmt,
  ...
  );

// ---------------------------------------------------------------------------
//  V9.2 送幀核心（CR）
// ---------------------------------------------------------------------------

STATIC
UINT64
KlimtPsci (
  IN UINT64  Fn,
  IN UINT64  A1,
  IN UINT64  A2,
  IN UINT64  A3
  )
{
  register UINT64  x0 __asm__ ("x0") = Fn;
  register UINT64  x1 __asm__ ("x1") = A1;
  register UINT64  x2 __asm__ ("x2") = A2;
  register UINT64  x3 __asm__ ("x3") = A3;

  __asm__ volatile (
    "smc #0"
    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3)
    :
    : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory"
    );
  return x0;
}

/**
  把 [Addr, Addr+Len) 清除並無效到 PoC（cpu3 MMU 關閉，直接讀寫記憶體）。
**/
STATIC
VOID
KlimtCrFlush (
  IN UINTN  Addr,
  IN UINTN  Len
  )
{
  UINTN  Line;
  UINTN  a;

  Line = ArmDataCacheLineLength ();
  for (a = Addr & ~(Line - 1); a < Addr + Len; a += Line) {
    ArmCleanInvalidateDataCacheEntryByMVA (a);
  }

  ArmDataSynchronizationBarrier ();
}

STATIC
UINT64
KlimtCrRead64 (
  IN UINTN  Off
  )
{
  KlimtCrFlush ((UINTN)mCrPa + KLIMT_CR_P, 0x40);
  return *(volatile UINT64 *)(UINTN)(mCrPa + KLIMT_CR_P + Off);
}

/**
  停掉 cpu3 並切回軟體送幀（安全網）。
**/
STATIC
VOID
KlimtCoreRefreshStop (
  IN CONST CHAR8  *Why
  )
{
  UINTN   t;
  UINT32  State;

  *(volatile UINT32 *)(UINTN)(mCrPa + KLIMT_CR_P + 0x40) = 0;   // control 在第二條快取線（只有主核心寫）
  KlimtCrFlush ((UINTN)mCrPa + KLIMT_CR_P + 0x40, 0x40);
  State = 0;
  for (t = 0; t < 100; t++) {
    State = (UINT32)KlimtCrRead64 (0x30);
    if (State == 2) {
      break;
    }

    gBS->Stall (1000);
  }

  mCoreRefresh = FALSE;
  mDirty       = TRUE;
  KlimtDiag (0x00FFFF00, "GOP CR stopped (%a) state=%u frames=%lu", Why, State, KlimtCrRead64 (0x18));
}

/**
  喚醒 cpu3 跑送幀迴圈；回報「執行中」後主核心停止送幀。
**/
STATIC
VOID
KlimtCoreRefreshStart (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT8       *Pg;
  UINT64      Freq;
  INT64       On;
  UINTN       t;
  UINT32      State;
  UINTN       i;
  EFI_TPL     OldTpl;

  Status = gBS->AllocatePages (AllocateAnyPages, EfiReservedMemoryType, 1, &mCrPa);
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "GOP CR no page %r", Status);
    return;
  }

  Pg = (UINT8 *)(UINTN)mCrPa;
  SetMem (Pg, EFI_PAGE_SIZE, 0);
  CopyMem (Pg, mCrBlob, sizeof (mCrBlob));
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (Freq));
  *(UINT32 *)(Pg + KLIMT_CR_P + 0x00) = KLIMT_CR_MAGIC;
  //
  // 參數區依寫入者分快取線：+0x00～+0x3F 只由 cpu3 寫（計數器、state），+0x40 起只由主核心寫。
  //
  *(UINT32 *)(Pg + KLIMT_CR_P + 0x40) = 1;
  *(UINT64 *)(Pg + KLIMT_CR_P + 0x48) = Freq / KLIMT_CR_FPS;
  for (i = 0; i < KLIMT_MUTEX_BASES; i++) {
    *(UINT64 *)(Pg + KLIMT_CR_P + 0x50 + i * 8) = mMutexBase[i];
  }

  *(UINT64 *)(Pg + KLIMT_CR_P + 0x70) = KLIMT_DSI0_BASE;
  KlimtCrFlush ((UINTN)Pg, EFI_PAGE_SIZE);

  //
  // 在 TPL_NOTIFY 下交接：此刻沒有任何 KlimtFlushFrame 進行中，也不會插進來。
  //
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  On     = (INT64)KlimtPsci (0xC4000003ULL, KLIMT_CR_MPIDR, mCrPa, 0);
  State  = 0;
  for (t = 0; (t < 50) && (On == 0); t++) {
    State = (UINT32)KlimtCrRead64 (0x30);
    if (State == 1) {
      break;
    }

    gBS->Stall (1000);
  }

  if (State == 1) {
    mCoreRefresh = TRUE;
  }

  gBS->RestoreTPL (OldTpl);
  if (State == 1) {
    Status = gBS->InstallConfigurationTable (&mKlimtCrTableGuid, (VOID *)(UINTN)mCrPa);   // V9.4
    KlimtDiag (EFI_ERROR (Status) ? 0x00FF0000 : 0x0000FF00, "GOP CR table %r (usb agent v1.2, %u B code)", Status,
               (UINT32)sizeof (mCrBlob));
  }
  KlimtDiag ((State == 1) ? 0x0000FF00 : 0x00FF0000, "GOP CR cpu3 on=%d state=%u page=%lx ivl=%lu (%u fps)", (INT32)On, State,
             mCrPa, Freq / KLIMT_CR_FPS, KLIMT_CR_FPS);
  mCrLast  = 0;
  mCrStall = 0;
}

/**
  每秒一次：幀數連 2 秒不動 → 停掉 cpu3、切回軟體送幀；每 10 秒印一行狀態。
**/
STATIC
VOID
KlimtCoreRefreshMonitor (
  VOID
  )
{
  UINT64  Frames;

  if (!mCoreRefresh || mGceRefresh) {               // V9.5：GCE 模式由 KlimtGceRefreshMonitor 看
    return;
  }

  Frames = KlimtCrRead64 (0x18);
  if (Frames == mCrLast) {
    if (++mCrStall >= 2) {
      KlimtCoreRefreshStop ("stalled");
      return;
    }
  } else {
    mCrStall = 0;
  }

  mCrLast = Frames;
  if ((mUptime % 10) == 0) {
    KlimtDiag (0x00FFFFFF, "GOP CR frames=%lu busy=%lu", Frames, KlimtCrRead64 (0x20));
  }
}

// ---------------------------------------------------------------------------
//  V9.5 GCE 送幀（GCE thread 3 硬體 trigger loop，取代 cpu3）
//  gce7／gce8 實證（2026-11-26）：mminfra_ao+0x418 bit0（gce-ddr-sel-wla）打開後 GCE 才會抓指令；
//  gce8 以下面同一支程式 5 s 送 600 幀（120 fps，每個 TE 一幀）。程式照原廠 mtk_crtc_start_trig_loop＋
//  mtk_dsi_config_trigger（MiCode MTK_kernel_device_modules bsp-dali-v-oss）：
//    L: CLEAR dsi0_eof ; CLEAR TE ; WFE TE ; 每個 live mutex EN=1 ; DSI CMDQ0=0x002C3909 ; CMDQ_CON=0x8001 ;
//       START 0,1,0 ; WFE dsi0_eof ; SET token 0x2F0 ; JUMP L
//  指令放在 EfiReservedMemoryType 的一頁（< 4 GB），ExitBootServices 後 GCE 繼續跑，Windows 不會動到它。
//  啟動失敗（100 ms 內沒有任何一幀完成）→ 還原 GCE 設定，改走 V9.4 的 cpu3 送幀。
// ---------------------------------------------------------------------------
#define KLIMT_GCE_REFRESH        1          // 1＝先試 GCE；0＝維持 V9.4（cpu3）
#define KLIMT_GCE_BASE           0x300C0000ULL
#define KLIMT_GCE_THR            (KLIMT_GCE_BASE + 0x100 + 0x80 * 3)    // thread 3（DT：TRIG_LOOP0）
#define KLIMT_GCE_MMINFRA        0x80000000ULL
#define KLIMT_GCE_SHIFT          3
#define KLIMT_GCE_TOKEN          0x2F0      // 每完成一幀 GCE 設一次（DT 未使用的軟體 token）
#define KLIMT_GCE_EV_TE          0xB3       // disp_wait_dsi0_te
#define KLIMT_GCE_EV_EOF         0x48       // disp_dsi0_eof
#define KLIMT_GCE_WLA            0x30080418ULL   // mminfra_ao gce-ddr-sel-wla
#define KLIMT_GCE_MAX_INSN       64

#define GI_WFE(ev)               (0x2000000080008001ULL | ((UINT64)(ev) << 32))
#define GI_CLEAR(ev)             (0x2000000080000000ULL | ((UINT64)(ev) << 32))
#define GI_SET(ev)               (0x2000000080010000ULL | ((UINT64)(ev) << 32))
#define GI_ASSIGN0(v)            (0xA080000000000000ULL | (UINT32)(v))
#define GI_WRITE0(a, v)          (0x9000000000000000ULL | ((UINT64)((((UINT32)(a)) & 0xFFFF) | BIT1) << 32) | (UINT32)(v))
#define GI_JUMP(g)               (0x1000000100000000ULL | (UINT32)(g))

STATIC EFI_PHYSICAL_ADDRESS  mGcePa       = 0;
STATIC UINT32                mGceAlive    = 0;       // 有幀完成的秒數
STATIC UINT32                mGceStall    = 0;
STATIC UINT32                mGceOld40    = 0;
STATIC UINT32                mGceOldD0    = 0;
STATIC UINT32                mGceOldWla   = 0;

STATIC
UINT32
KlimtGceToken (
  VOID
  )
{
  MmioWrite32 (KLIMT_GCE_BASE + 0x60, KLIMT_GCE_TOKEN);
  return MmioRead32 (KLIMT_GCE_BASE + 0x64);
}

STATIC
VOID
KlimtGceTokenClear (
  IN UINT32  Id
  )
{
  MmioWrite32 (KLIMT_GCE_BASE + 0x68, Id & 0x3FF);
}

STATIC
BOOLEAN
KlimtGceThreadReset (
  VOID
  )
{
  UINTN  i;

  MmioWrite32 (KLIMT_GCE_THR + 0x00, 1);
  for (i = 0; i < 10000; i++) {
    if ((MmioRead32 (KLIMT_GCE_THR + 0x00) & 1) == 0) {
      MmioWrite32 (KLIMT_GCE_BASE + 0x30, 0x3200);               // THR_SLOT_CYCLES（原廠 cmdq_thread_reset）
      return TRUE;
    }

    gBS->Stall (1);
  }

  return FALSE;
}

/**
  停 GCE thread 3、還原全域設定（失敗或停住時用）。
**/
STATIC
VOID
KlimtGceThreadStop (
  VOID
  )
{
  UINTN  i;

  MmioWrite32 (KLIMT_GCE_THR + 0x08, 1);                           // SUSPEND
  for (i = 0; (i < 1000) && ((MmioRead32 (KLIMT_GCE_THR + 0x0C) & BIT1) == 0); i++) {
    gBS->Stall (10);
  }

  (VOID)KlimtGceThreadReset ();
  MmioWrite32 (KLIMT_GCE_THR + 0x04, 0);                           // ENABLE 0
  KlimtGceTokenClear (KLIMT_GCE_TOKEN);
  MmioWrite32 (KLIMT_GCE_WLA, mGceOldWla);
  MmioWrite32 (KLIMT_GCE_BASE + 0xD0, mGceOldD0);
  MmioWrite32 (KLIMT_GCE_BASE + 0x40, mGceOld40);
}

/**
  建立並啟動 GCE trigger loop。成功（100 ms 內至少一幀完成）回 TRUE，之後 CPU 不再送幀。
**/
STATIC
BOOLEAN
KlimtGceRefreshStart (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT64      *P;
  UINT32      N, B, I, Hi, LastHi, Live, Cur, Wait, Pri;
  UINTN       t;
  BOOLEAN     Ok;
  EFI_TPL     OldTpl;

  if ((MmioRead32 (KLIMT_GCE_THR + 0x04) & 1) != 0) {
    KlimtDiag (0x00FF0000, "GOP GCE thread 3 already in use -> cpu3 path");
    return FALSE;
  }

  //
  // VM 分區：thread 全部歸 host（原廠 cmdq_mbox_enable）。之後確認 thread 4 PRIORITY 可寫（gce3 判據）。
  //
  MmioWrite32 (KLIMT_GCE_BASE + 0x50C4, MmioRead32 (KLIMT_GCE_BASE + 0x50C4) | 0xF);
  MmioWrite32 (KLIMT_GCE_BASE + 0x5018, 0x3FFFFFFF);
  MmioWrite32 (KLIMT_GCE_BASE + 0x501C, 0x3FFFFFFF);
  MmioWrite32 (KLIMT_GCE_BASE + 0x5020, 0x3FFFFFFF);
  MmioWrite32 (KLIMT_GCE_BASE + 0x5024, 0x3F);
  Pri = MmioRead32 (KLIMT_GCE_BASE + 0x100 + 0x80 * 4 + 0x40);
  MmioWrite32 (KLIMT_GCE_BASE + 0x100 + 0x80 * 4 + 0x40, 1);
  Ok = (MmioRead32 (KLIMT_GCE_BASE + 0x100 + 0x80 * 4 + 0x40) == 1);
  MmioWrite32 (KLIMT_GCE_BASE + 0x100 + 0x80 * 4 + 0x40, Pri);
  if (!Ok) {
    KlimtDiag (0x00FF0000, "GOP GCE VM map not effective -> cpu3 path");
    return FALSE;
  }

  mGcePa = 0xFFFFFFFF;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType, 1, &mGcePa);
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "GOP GCE no page %r -> cpu3 path", Status);
    mGcePa = 0;
    return FALSE;
  }

  P = (UINT64 *)(UINTN)mGcePa;
  SetMem (P, EFI_PAGE_SIZE, 0);
  Cur  = (UINT32)((mGcePa + KLIMT_GCE_MMINFRA) >> KLIMT_GCE_SHIFT);
  N    = 0;
  P[N++] = GI_CLEAR (KLIMT_GCE_EV_EOF);
  P[N++] = GI_CLEAR (KLIMT_GCE_EV_TE);
  P[N++] = GI_WFE (KLIMT_GCE_EV_TE);
  Live   = 0;
  LastHi = 0;
  for (B = 0; B < KLIMT_MUTEX_BASES; B++) {
    for (I = 0; I < KLIMT_MUTEX_PER_BASE; I++) {
      if ((MmioRead32 (KLIMT_MUTEX_MOD0 (mMutexBase[B], I)) == 0) &&
          (MmioRead32 (KLIMT_MUTEX_MOD1 (mMutexBase[B], I)) == 0))
      {
        continue;
      }

      if (N > KLIMT_GCE_MAX_INSN - 12) {
        break;
      }

      Hi = mMutexBase[B] >> 16;
      if (Hi != LastHi) {
        P[N++] = GI_ASSIGN0 (Hi);
        LastHi = Hi;
      }

      P[N++] = GI_WRITE0 (KLIMT_MUTEX_EN (mMutexBase[B], I), 1);
      Live++;
    }
  }

  P[N++] = GI_ASSIGN0 (KLIMT_DSI0_BASE >> 16);
  P[N++] = GI_WRITE0 (KLIMT_DSI_CMDQ0, KLIMT_DSI_CMDQ_WMS);
  P[N++] = GI_WRITE0 (KLIMT_DSI_CMDQ_SIZE, 0x8001);
  P[N++] = GI_WRITE0 (KLIMT_DSI_START, 0);
  P[N++] = GI_WRITE0 (KLIMT_DSI_START, 1);
  P[N++] = GI_WRITE0 (KLIMT_DSI_START, 0);
  P[N++] = GI_WFE (KLIMT_GCE_EV_EOF);
  P[N++] = GI_SET (KLIMT_GCE_TOKEN);
  P[N++] = GI_JUMP (Cur);
  if (Live == 0) {
    KlimtDiag (0x00FF0000, "GOP GCE no live mutex -> cpu3 path");
    gBS->FreePages (mGcePa, 1);
    mGcePa = 0;
    return FALSE;
  }

  KlimtCrFlush ((UINTN)P, N * sizeof (UINT64));

  mGceOld40  = MmioRead32 (KLIMT_GCE_BASE + 0x40);
  mGceOldD0  = MmioRead32 (KLIMT_GCE_BASE + 0xD0);
  mGceOldWla = MmioRead32 (KLIMT_GCE_WLA);

  //
  // 交接在 TPL_NOTIFY：此刻不會有 KlimtFlushFrame 進行中。先等 CPU 送的最後一幀傳完。
  //
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  for (Wait = 0; (Wait < KLIMT_DSI_BUSY_WAIT) && ((INT32)MmioRead32 (KLIMT_DSI_INTSTA) < 0); Wait++) {
  }

  MmioWrite32 (KLIMT_GCE_BASE + 0x40, mGceOld40 | 1);               // bus_gctl
  MmioWrite32 (KLIMT_GCE_BASE + 0xD0, 0x80000000);                  // mask
  MmioWrite32 (KLIMT_GCE_WLA, mGceOldWla | 1);                      // GCE DDR select WLA（gce7 關鍵）
  KlimtGceTokenClear (KLIMT_GCE_TOKEN);
  KlimtGceTokenClear (KLIMT_GCE_EV_EOF);
  Ok = KlimtGceThreadReset ();
  if (Ok) {
    MmioWrite32 (KLIMT_GCE_THR + 0x50, 0);
    MmioWrite32 (KLIMT_GCE_THR + 0x20, Cur);                        // CURR_ADDR
    MmioWrite32 (KLIMT_GCE_THR + 0x24, Cur + N);                    // END_ADDR
    MmioWrite32 (KLIMT_GCE_THR + 0x40, 2);                          // PRIORITY
    MmioWrite32 (KLIMT_GCE_THR + 0x14, 0);                          // IRQ_EN
    MmioWrite32 (KLIMT_GCE_THR + 0x04, 1);                          // ENABLE
    Ok = FALSE;
    for (t = 0; t < 100; t++) {                                     // 等第一幀完成（120 Hz → 約 8～17 ms）
      gBS->Stall (1000);
      if (KlimtGceToken () != 0) {
        Ok = TRUE;
        break;
      }
    }
  }

  if (Ok) {
    KlimtGceTokenClear (KLIMT_GCE_TOKEN);
    mGceRefresh  = TRUE;
    mCoreRefresh = TRUE;                                            // 擋住 KlimtFlushFrame
  } else {
    KlimtGceThreadStop ();
  }

  gBS->RestoreTPL (OldTpl);
  if (!Ok) {
    gBS->FreePages (mGcePa, 1);
    mGcePa = 0;
    KlimtDiag (0x00FF0000, "GOP GCE no frame in 100 ms (busywait %u) -> cpu3 path", Wait);
    return FALSE;
  }

  mGceAlive = 0;
  mGceStall = 0;
  KlimtDiag (0x0000FF00, "GOP GCE refresh ON: thread 3 page=%lx n=%u live mutex=%u first frame %u ms (cpu3 stays off)",
             mGcePa, N, Live, (UINT32)(t + 1));
  return TRUE;
}

/**
  每秒一次：token 有被 GCE 設過＝這一秒有幀完成；連 2 秒沒有 → 停 GCE、切回 CPU 送幀。
**/
STATIC
VOID
KlimtGceRefreshMonitor (
  VOID
  )
{
  if (KlimtGceToken () != 0) {
    KlimtGceTokenClear (KLIMT_GCE_TOKEN);
    mGceAlive++;
    mGceStall = 0;
  } else if (++mGceStall >= 2) {
    KlimtGceThreadStop ();
    mGceRefresh  = FALSE;
    mCoreRefresh = FALSE;
    mDirty       = TRUE;
    KlimtDiag (0x00FFFF00, "GOP GCE stalled (pc=%08x st=%x) -> CPU frames", MmioRead32 (KLIMT_GCE_THR + 0x20),
               MmioRead32 (KLIMT_GCE_THR + 0x0C));
    return;
  }

  if ((mUptime % 10) == 0) {
    KlimtDiag (0x00FFFFFF, "GOP GCE alive=%us stall=%u pc=+%u", mGceAlive, mGceStall,
               MmioRead32 (KLIMT_GCE_THR + 0x20) - (UINT32)((mGcePa + KLIMT_GCE_MMINFRA) >> KLIMT_GCE_SHIFT));
  }
}

/**
  V9.5：ReadyToBoot（或 RTB+15 s 備援）時的送幀交接——先試 GCE，不行才喚醒 cpu3。
**/
STATIC
VOID
KlimtRefreshHandoff (
  VOID
  )
{
#if 1  // gpu5: was KLIMT_GCE_REFRESH, now tested below
  if (KLIMT_GCE_REFRESH && KlimtGceRefreshStart ()) {
    return;
  }
#endif
  KlimtCoreRefreshStart ();
}

/**
  數目前有幾個 live mutex（開機診斷用）。對應 FUN_00001BA4。
**/
STATIC
UINTN
KlimtCountLiveMutex (
  VOID
  )
{
  UINTN   Live;
  UINT32  B;
  UINT32  I;

  Live = 0;
  for (B = 0; B < KLIMT_MUTEX_BASES; B++) {
    for (I = 0; I < KLIMT_MUTEX_PER_BASE; I++) {
      if ((MmioRead32 (KLIMT_MUTEX_MOD0 (mMutexBase[B], I)) != 0) ||
          (MmioRead32 (KLIMT_MUTEX_MOD1 (mMutexBase[B], I)) != 0))
      {
        Live++;
      }
    }
  }

  return Live;
}

/**
  對 DSI CMDQ0 寫入再讀回，確認我們真的碰得到 DSI 暫存器。
  對應 FUN_00001C68。
**/
STATIC
BOOLEAN
KlimtDsiReadbackOk (
  VOID
  )
{
  MmioWrite32 (KLIMT_DSI_CMDQ0, KLIMT_DSI_CMDQ_WMS);
  ArmDataSynchronizationBarrier ();
  return (BOOLEAN)(MmioRead32 (KLIMT_DSI_CMDQ0) == KLIMT_DSI_CMDQ_WMS);
}

// ---------------------------------------------------------------------------
//  直接寫 framebuffer 的繪圖原語
// ---------------------------------------------------------------------------

/**
  實心矩形。對應 FUN_0000140C。
**/
STATIC
VOID
KlimtFillRect (
  IN UINTN   X,
  IN UINTN   Y,
  IN UINTN   W,
  IN UINTN   H,
  IN UINT32  Color
  )
{
  volatile UINT32  *Fb;
  UINTN            Row;
  UINTN            Col;

  Fb = (volatile UINT32 *)(UINTN)KLIMT_FB_BASE;
  for (Row = 0; Row < H; Row++) {
    for (Col = 0; Col < W; Col++) {
      Fb[(Y + Row) * KLIMT_FB_STRIDE_PX + (X + Col)] = Color;
    }
  }
}

/**
  用內建 8x19 點陣字型畫一段 ASCII 字串，每個點放大成 Scale x Scale。
  最多畫 0x4C 個字元。對應 FUN_000014CC。
**/
STATIC
VOID
KlimtDrawText (
  IN UINTN        X,
  IN UINTN        Y,
  IN UINT32       Color,
  IN UINTN        Scale,
  IN CONST CHAR8  *Str
  )
{
  UINTN  Idx;
  UINTN  GlyphRow;
  UINTN  Bit;
  UINT8  Ch;
  UINT8  RowBits;

  for (Idx = 0; (Idx < 0x4C) && (Str[Idx] != '\0'); Idx++) {
    Ch = (UINT8)Str[Idx];
    if ((Ch < KLIMT_FONT_FIRST_CHAR) || (Ch > KLIMT_FONT_LAST_CHAR)) {
      continue;
    }

    for (GlyphRow = 0; GlyphRow < KLIMT_FONT_HEIGHT; GlyphRow++) {
      RowBits = gKlimtFont8x19[(Ch - KLIMT_FONT_FIRST_CHAR) * KLIMT_FONT_HEIGHT + GlyphRow];
      if (RowBits == 0) {
        continue;
      }

      for (Bit = 0; Bit < KLIMT_FONT_WIDTH; Bit++) {
        if ((RowBits & (0x80 >> Bit)) != 0) {
          KlimtFillRect (
            X + (Idx * KLIMT_FONT_WIDTH + Bit) * Scale,
            Y + GlyphRow * Scale,
            Scale,
            Scale,
            Color
            );
        }
      }
    }
  }
}

/**
  取第 Y 列最左邊（x=KLIMT_BG_SAMPLE_X）目前的顏色當背景色。
  開機早期那裡是 0x202020 面板，主控台清屏之後是黑色；x=4 永遠在我們的文字
  （x 從 0x18 起）與 80x25 主控台框（x 320～960）之外。V8.1 新增。
**/
STATIC
UINT32
KlimtSampleBg (
  IN UINTN  Y
  )
{
  volatile UINT32  *Fb;

  Fb = (volatile UINT32 *)(UINTN)KLIMT_FB_BASE;
  return Fb[Y * KLIMT_FB_STRIDE_PX + KLIMT_BG_SAMPLE_X];
}

/**
  清掉一段文字列（Chars 個字元寬、一個字高），填背景色。V8.1 新增。
**/
STATIC
VOID
KlimtClearTextRow (
  IN UINTN   X,
  IN UINTN   Y,
  IN UINTN   Chars,
  IN UINTN   Scale,
  IN UINT32  Bg
  )
{
  if (Chars == 0) {
    return;
  }

  KlimtFillRect (X, Y, Chars * KLIMT_FONT_WIDTH * Scale, KLIMT_FONT_HEIGHT * Scale, Bg);
}

/**
  不透明繪字：每個字元格（8x19 放大 Scale 倍）的每一點都只寫一次，
  字形為 1 寫前景色、為 0 寫背景色 —— 同一位置重畫時舊字會被完整蓋掉，
  不會再像透明的 KlimtDrawText 那樣新舊疊成一團。無法顯示的字元當空白。
  回傳實際畫了幾個字元。V8.1 新增。
**/
STATIC
UINTN
KlimtDrawTextBg (
  IN UINTN        X,
  IN UINTN        Y,
  IN UINT32       Fg,
  IN UINT32       Bg,
  IN UINTN        Scale,
  IN CONST CHAR8  *Str
  )
{
  UINTN  Idx;
  UINTN  GlyphRow;
  UINTN  Bit;
  UINT8  Ch;
  UINT8  RowBits;

  for (Idx = 0; (Idx < 0x4C) && (Str[Idx] != '\0'); Idx++) {
    Ch = (UINT8)Str[Idx];
    if ((Ch < KLIMT_FONT_FIRST_CHAR) || (Ch > KLIMT_FONT_LAST_CHAR)) {
      Ch = ' ';
    }

    for (GlyphRow = 0; GlyphRow < KLIMT_FONT_HEIGHT; GlyphRow++) {
      RowBits = gKlimtFont8x19[(Ch - KLIMT_FONT_FIRST_CHAR) * KLIMT_FONT_HEIGHT + GlyphRow];
      for (Bit = 0; Bit < KLIMT_FONT_WIDTH; Bit++) {
        KlimtFillRect (
          X + (Idx * KLIMT_FONT_WIDTH + Bit) * Scale,
          Y + GlyphRow * Scale,
          Scale,
          Scale,
          ((RowBits & (0x80 >> Bit)) != 0) ? Fg : Bg
          );
      }
    }
  }

  return Idx;
}

/**
  寫一行診斷文字：存進 40 行的環、畫到螢幕、立刻送幀。
  UART 還沒到貨之前，這就是唯一的 log 管道。對應 FUN_000016E8。

  V8.1 改動（修照片裡第 39 行新舊字疊在一起的問題）：
    · 原版滿 40 行之後「全部壓在最後一行」，而且是透明繪製，後來的字會疊在
      前一行上面（實機：SPLIT MODE0 蓋住了 CONOUT TEST BLT+n）
    · 現在改成環狀：滿了繞回第 0 行。上方 0～18 行在 80x25 主控台框之外，
      而且主控台清屏後早就是空的，繞回去不會蓋到主控台的字
    · 重用的槽位先整列清掉再畫；並把下一格清成空白列，當作
      「最新一行就在這條空白的正上方」的游標
    · 一律用不透明繪字 KlimtDrawTextBg，背景色取該列左邊界的現況
**/
STATIC
VOID
EFIAPI
KlimtDiag (
  IN UINT32        Color,
  IN CONST CHAR8   *Fmt,
  ...
  )
{
  CHAR8    Buf[KLIMT_LOG_FULL];                // V9.1：完整一行（log.txt）；畫面另外截斷
  UINTN    Len;
  VA_LIST  Args;
  UINTN    Line;
  UINTN    Y;
  UINTN    NextY;
  BOOLEAN  Wrapped;
  EFI_TPL  OldTpl;

  VA_START (Args, Fmt);
  AsciiVSPrint (Buf, sizeof (Buf), Fmt, Args);
  VA_END (Args);

  //
  // V8.3：槽位分配（mLogCount）、繪字與送幀整段不可被其他 KlimtDiag／flush
  // 插隊，否則兩行可能搶到同一槽、或送幀序列交錯。見 KlimtFlushFrame。
  //
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);

  Line    = mLogCount % KLIMT_LOG_LINES;
  Wrapped = (BOOLEAN)(mLogCount >= KLIMT_LOG_LINES);
  mLogCount++;

  ZeroMem (mLogText[Line], KLIMT_LOG_WIDTH);
  Len = AsciiStrLen (Buf);                           // Buf ≤ 159 字，遠低於 PcdMaximumAsciiStringLength
  if (Len > KLIMT_LOG_WIDTH - 1) {
    Len = KLIMT_LOG_WIDTH - 1;                       // 畫面截斷；已 ZeroMem → 結尾 NUL
  }

  CopyMem (mLogText[Line], Buf, Len);
  mLogColor[Line] = Color;
  KlimtLogAppend (Color, Buf);                       // V8.9：另存一份，供 \log.txt
  if (mDiagMode != KLIMT_DIAG_MODE_DEBUG) {          // V9.6：只收進記憶體，切 DEBUG 時整環重畫
    mDirty = TRUE;                                   // V9.7：照樣讓 flush tick 送幀（同 V9.5 的送幀頻率）
    gBS->RestoreTPL (OldTpl);
    return;
  }

  Y = KLIMT_LOG_Y + Line * KLIMT_LOG_PITCH;
  if (Wrapped) {
    KlimtClearTextRow (KLIMT_LOG_X, Y, KLIMT_LOG_CHARS, KLIMT_LOG_SCALE, KlimtSampleBg (Y));
  }

  KlimtDrawTextBg (KLIMT_LOG_X, Y, Color, KlimtSampleBg (Y), KLIMT_LOG_SCALE, mLogText[Line]);

  if (Wrapped) {
    NextY = KLIMT_LOG_Y + ((Line + 1) % KLIMT_LOG_LINES) * KLIMT_LOG_PITCH;
    KlimtClearTextRow (KLIMT_LOG_X, NextY, KLIMT_LOG_CHARS, KLIMT_LOG_SCALE, KlimtSampleBg (NextY));
  }

  KlimtFlushFrame ();
  mFlushCount++;
  mDirty = FALSE;

  gBS->RestoreTPL (OldTpl);
}

/**
  V8.8 G07：主控台 ClearScreen 之類的大面積填色會把已畫上的診斷行抹掉——環裡的文字還在，但以前不會重畫，
  所以清屏前印的行（END-OF-DXE、FLUSH TIMER、WDT、早期 DXE 訊息）永遠看不到。由 flush tick 在填色後的下一拍
  呼叫一次，依各行固定槽位重畫；已繞回時保留游標空白列。
**/
STATIC
VOID
KlimtLogRepaint (
  VOID
  )
{
  UINTN    n;
  UINTN    Line;
  UINTN    Cursor;
  UINTN    Y;
  BOOLEAN  Wrapped;
  EFI_TPL  OldTpl;

  if (mDiagMode != KLIMT_DIAG_MODE_DEBUG) {          // V9.6
    return;
  }

  OldTpl  = gBS->RaiseTPL (TPL_NOTIFY);
  Wrapped = (BOOLEAN)(mLogCount >= KLIMT_LOG_LINES);
  n       = Wrapped ? KLIMT_LOG_LINES : mLogCount;
  Cursor  = mLogCount % KLIMT_LOG_LINES;
  for (Line = 0; Line < n; Line++) {
    Y = KLIMT_LOG_Y + Line * KLIMT_LOG_PITCH;
    KlimtClearTextRow (KLIMT_LOG_X, Y, KLIMT_LOG_CHARS, KLIMT_LOG_SCALE, KlimtSampleBg (Y));
    if (Wrapped && (Line == Cursor)) {
      continue;                                       // 游標空白列
    }

    KlimtDrawTextBg (KLIMT_LOG_X, Y, mLogColor[Line], KlimtSampleBg (Y), KLIMT_LOG_SCALE, mLogText[Line]);
  }

  mLogRepaints++;
  mDirty = TRUE;
  gBS->RestoreTPL (OldTpl);
  KlimtDiag (0x00AAAAAA, "LOG REPAINT #%u (%u lines)", mLogRepaints, (UINT32)n);
}

STATIC
VOID
KlimtDrawBootBars (
  VOID
  );

/**
  V9.6：DEBUG 面板（V9.5 開機畫面的樣子）／PENDING 的黑底小標題。
**/
STATIC
VOID
KlimtDrawDebugPanel (
  VOID
  )
{
  KlimtDrawBootBars ();
  KlimtFillRect (0, 0xF4,  KLIMT_FB_WIDTH, 0x00C, 0x00303030);
  KlimtFillRect (0, 0x108, KLIMT_FB_WIDTH, (KLIMT_HB_Y + 0x30) - 0x108, 0x00202020);   // V8.5：面板跟著診斷環延伸到心跳列
  KlimtDrawText (0x18, 0x118, 0x00FFFFFF, 2, "KLIMT GOP V9.7 DIAG 1280x2772 BGRX");
}

STATIC
VOID
KlimtDrawQuietScreen (
  VOID
  )
{
  KlimtFillRect (0, 0, KLIMT_FB_WIDTH, KLIMT_FB_HEIGHT, 0x00000000);
  KlimtDrawText (0x18, 0x500, 0x00C0C0C0, 3, "pIMP  WoA D9400+");
  KlimtDrawText (0x18, 0x560, 0x00808080, 2, "Xiaomi 15T Pro (klimt)  -  starting...");
}

/**
  V9.6：KlimtDiag.h SetMode。回傳切換前的模式。
**/
STATIC
UINT32
EFIAPI
KlimtDiagSetMode (
  IN UINT32  Mode
  )
{
  UINT32   Old;
  EFI_TPL  OldTpl;

  if (Mode > KLIMT_DIAG_MODE_MENU) {
    return mDiagMode;
  }

  OldTpl       = gBS->RaiseTPL (TPL_NOTIFY);
  Old          = mDiagMode;
  mDiagMode    = Mode;
  mDiagModeSet = TRUE;
  if ((Mode == KLIMT_DIAG_MODE_DEBUG) && (Old != KLIMT_DIAG_MODE_DEBUG)) {
    KlimtDrawDebugPanel ();
  } else if ((Mode == KLIMT_DIAG_MODE_QUIET) && (Old == KLIMT_DIAG_MODE_DEBUG)) {
    KlimtFillRect (0, 0, KLIMT_FB_WIDTH, KLIMT_FB_HEIGHT, 0x00000000);
  }

  mDirty = TRUE;
  gBS->RestoreTPL (OldTpl);
  if ((Mode == KLIMT_DIAG_MODE_DEBUG) && (Old != KLIMT_DIAG_MODE_DEBUG)) {
    KlimtLogRepaint ();                               // 整個環（含 PENDING 期間收的行）重畫
  }

  return Old;
}

// ---------------------------------------------------------------------------
//  V8.9：log.txt
// ---------------------------------------------------------------------------

STATIC
UINT64
KlimtCntvct (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("isb\n mrs %0, cntvct_el0" : "=r" (V) : : "memory");
  return V;
}

STATIC
UINT64
KlimtCntfrq (
  VOID
  )
{
  UINT64  V;

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (V));
  return V;
}

/**
  顏色 → 一個字的等級標記（E 紅錯誤、W 黃警告、+ 綠成功、* 青段落、M 洋紅，其他空白）。
**/
STATIC
CHAR8
KlimtLogTag (
  IN UINT32  Color
  )
{
  UINT32  R;
  UINT32  G;
  UINT32  B;

  R = (Color >> 16) & 0xFF;
  G = (Color >> 8) & 0xFF;
  B = Color & 0xFF;
  if ((R >= 0xC0) && (G < 0x80) && (B < 0xC0)) {
    return 'E';
  }

  if ((R >= 0xC0) && (G >= 0xC0) && (B < 0x80)) {
    return 'W';
  }

  if ((R < 0x80) && (G >= 0xC0) && (B < 0x80)) {
    return '+';
  }

  if ((R < 0x80) && (G >= 0xC0) && (B >= 0xC0)) {
    return '*';
  }

  if ((R >= 0xC0) && (G < 0x80) && (B >= 0xC0)) {
    return 'M';
  }

  return ' ';
}

/**
  把一行附上時間戳（第一行起算的秒.毫秒）與等級標記，追加到記憶體緩衝。
  呼叫者（KlimtDiag）已提升到 TPL_NOTIFY；AllocatePool 在 NOTIFY 以下可用。
**/
STATIC
VOID
KlimtLogAppend (
  IN UINT32       Color,
  IN CONST CHAR8  *Text
  )
{
  CHAR8   Line[KLIMT_LOG_FULL + 32];
  UINTN   n;
  UINT64  Ms;

  if (!mLogAllocTried) {
    mLogAllocTried = TRUE;
    mLogBuf        = AllocatePool (KLIMT_LOGBUF_SIZE);
    mLogT0         = KlimtCntvct ();
    mLogFreq       = KlimtCntfrq ();
    if (mLogBuf != NULL) {
      //
      // V9.0：PrintLib 的 BufferSize 不可大於 PcdMaximumAsciiStringLength（1,000,000）——
      // 否則 SAFE_PRINT_CONSTRAINT_CHECK 會 ASSERT，DEBUG 版就停在這裡（V8.9 卡在小米 Logo 的原因）。
      // 一律先印到小的區域緩衝，再 CopyMem 進 1 MiB 大緩衝。
      //
      if (KLIMT_BUILD_TAG[0] == 0) {
        UnicodeSPrint (mLogFileName, sizeof (mLogFileName), L"\\log.txt");
      } else {
        UnicodeSPrint (mLogFileName, sizeof (mLogFileName), L"\\%a_log.txt", KLIMT_BUILD_TAG);
      }

      n = AsciiSPrint (Line, sizeof (Line), "klimt UEFI log (KlimtGopDxe V9.5) " KLIMT_TAG_MARK " file=%s cntfrq=%lu\r\n",
                       mLogFileName, mLogFreq);
      CopyMem (mLogBuf, Line, n);
      mLogLen = n;
    }
  }

  if (mLogBuf == NULL) {
    return;
  }

  Ms = (mLogFreq != 0) ? DivU64x64Remainder (MultU64x32 (KlimtCntvct () - mLogT0, 1000), mLogFreq, NULL) : 0;
  n  = AsciiSPrint (Line, sizeof (Line), "[%5u.%03u] %c %a\r\n", (UINT32)DivU64x32 (Ms, 1000),
                    (UINT32)(Ms - MultU64x32 (DivU64x32 (Ms, 1000), 1000)), KlimtLogTag (Color), Text);
  if (mLogLen + n + 64 > KLIMT_LOGBUF_SIZE) {
    if (mLogDropped++ == 0) {                         // 預留的 64 bytes 放截斷註記（固定字串，不經 PrintLib）
      CopyMem (mLogBuf + mLogLen, mLogFullNote, sizeof (mLogFullNote) - 1);
      mLogLen += sizeof (mLogFullNote) - 1;
    }

    return;
  }

  CopyMem (mLogBuf + mLogLen, Line, n);
  mLogLen += n;
}

/**
  裝置路徑裡有 USB 節點才算 USB（只寫隨身碟，絕不碰 UFS）。
**/
STATIC
BOOLEAN
KlimtLogIsUsbPath (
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

STATIC
VOID
KlimtLogFileErr (
  IN CONST CHAR8  *What,
  IN EFI_STATUS   Status
  )
{
  mLogFsHandle = NULL;                                // 下次整份重寫
  if (mLogFileErr++ < 5) {
    KlimtDiag (0x00FFFF00, "LOGFILE %a %r", What, Status);
  }
}

/**
  由 33 ms flush tick（TPL_CALLBACK，檔案系統允許的最高 TPL）每 ~3 s 呼叫一次：
  找第一個可寫的 USB 檔案系統，把緩衝中尚未寫出的部分追加到 \log.txt。
  換了隨身碟、或檔案大小對不上（上次開機的舊檔）→ 刪掉重建、整份重寫。
**/
STATIC
VOID
KlimtLogFileTick (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            i;
  EFI_HANDLE                       Target;
  BOOLEAN                          KeepOld;
  EFI_DEVICE_PATH_PROTOCOL         *Dp;
  EFI_BLOCK_IO_PROTOCOL            *Bio;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  UINTN                            Snap;
  UINT64                           Size;
  UINTN                            Len;
  EFI_TPL                          OldTpl;

  if ((mLogBuf == NULL) || mLogWriting) {
    return;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  Snap   = mLogLen;
  gBS->RestoreTPL (OldTpl);
  if ((mLogFsHandle != NULL) && (Snap == mLogWritten)) {
    return;                                           // 已同步
  }

  mLogWriting = TRUE;
  Target      = NULL;
  KeepOld     = FALSE;
  Handles     = NULL;
  Count       = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles))) {
    for (i = 0; i < Count; i++) {
      if (EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiDevicePathProtocolGuid, (VOID **)&Dp)) ||
          !KlimtLogIsUsbPath (Dp))
      {
        continue;
      }

      if (!EFI_ERROR (gBS->HandleProtocol (Handles[i], &gEfiBlockIoProtocolGuid, (VOID **)&Bio)) &&
          (Bio->Media != NULL) && Bio->Media->ReadOnly)
      {
        continue;
      }

      if (Target == NULL) {
        Target = Handles[i];
      }

      if (Handles[i] == mLogFsHandle) {
        KeepOld = TRUE;                               // 優先沿用上次那顆
      }
    }

    gBS->FreePool (Handles);
  }

  if (KeepOld) {
    Target = mLogFsHandle;
  }

  if (Target == NULL) {
    mLogFsHandle = NULL;                              // 沒有（或拔掉了）→ 下次出現時整份重寫
    mLogWriting  = FALSE;
    return;
  }

  Root   = NULL;
  File   = NULL;
  Status = gBS->HandleProtocol (Target, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
  if (!EFI_ERROR (Status)) {
    Status = Sfs->OpenVolume (Sfs, &Root);
  }

  if (EFI_ERROR (Status)) {
    KlimtLogFileErr ("open volume", Status);
    mLogWriting = FALSE;
    return;
  }

  Status = Root->Open (Root, &File, mLogFileName, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
  if (EFI_ERROR (Status)) {
    Root->Close (Root);
    KlimtLogFileErr ("open log.txt", Status);
    mLogWriting = FALSE;
    return;
  }

  //
  // 檔案長度必須正好等於這次開機寫過的量；否則（新插入、上次開機的舊檔）刪掉重建。
  //
  Size = 0;
  if (!EFI_ERROR (File->SetPosition (File, MAX_UINT64))) {
    (VOID)File->GetPosition (File, &Size);
  }

  if (!KeepOld || (Size != (UINT64)mLogWritten)) {
    mLogWritten = 0;
    if (Size != 0) {
      Status = File->Delete (File);                   // 同時關閉 File
      File   = NULL;
      if (Status != EFI_SUCCESS) {                    // EFI_WARN_DELETE_FAILURE 也算失敗
        Root->Close (Root);
        KlimtLogFileErr ("delete old log.txt", Status);
        mLogWriting = FALSE;
        return;
      }

      Status = Root->Open (Root, &File, mLogFileName, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
      if (EFI_ERROR (Status)) {
        Root->Close (Root);
        KlimtLogFileErr ("recreate log.txt", Status);
        mLogWriting = FALSE;
        return;
      }
    }
  }

  Len    = Snap - mLogWritten;
  Status = File->SetPosition (File, mLogWritten);
  if (!EFI_ERROR (Status) && (Len != 0)) {
    Status = File->Write (File, &Len, mLogBuf + mLogWritten);
  }

  if (!EFI_ERROR (Status)) {
    mLogWritten += Len;
    Status       = File->Flush (File);
  }

  File->Close (File);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    KlimtLogFileErr ("write", Status);
    mLogWriting = FALSE;
    return;
  }

  mLogFsHandle = Target;
  mLogWriting  = FALSE;
  if (!mLogFileAnnounced) {
    mLogFileAnnounced = TRUE;
    KlimtDiag (0x0000FF00, "LOGFILE usb %s %u bytes (sync every 3s)", mLogFileName, (UINT32)mLogWritten);
  }
}

/**
  每秒一次的心跳：畫一行 uptime/Blt/flush 計數，外加一個會閃的小方塊，
  一眼就能看出韌體還活著。對應 FUN_0000190C。

  V8.1 改動（修照片最下面那行 "UP=..." 疊字）：原版用透明的 KlimtDrawText 每秒
  在同一位置重畫，數字一變、或 UP 多一位數整串右移一格，新舊字就疊成一團。
  現在改用不透明繪字，再把尾端清到 KLIMT_HB_CHARS 寬。
**/
STATIC
VOID
KlimtHeartbeat (
  VOID
  )
{
  CHAR8   Buf[0x50];
  UINT32  Bg;
  UINTN   Drawn;

  if (mGceRefresh) {                                 // V9.5：畫面由 GCE 送幀
    AsciiSPrint (Buf, sizeof (Buf), "UP=%us BLT=%u GCE=%us", mUptime, mBltCount, mGceAlive);
  } else if (mCoreRefresh) {                         // V9.2：畫面由 cpu3 送幀
    AsciiSPrint (Buf, sizeof (Buf), "UP=%us BLT=%u CR=%lu", mUptime, mBltCount, KlimtCrRead64 (0x18));
  } else if (mDsiBusyTimeout != 0) {                 // V8.6 G04：有逾時才顯示
    AsciiSPrint (Buf, sizeof (Buf), "UP=%us BLT=%u FL=%u DT=%u", mUptime, mBltCount, mFlushCount, mDsiBusyTimeout);
  } else {
    AsciiSPrint (Buf, sizeof (Buf), "UP=%us BLT=%u FL=%u", mUptime, mBltCount, mFlushCount);
  }
  KlimtFillRect (0x49C, KLIMT_HB_Y, 0x30, 0x26, ((mUptime & 1) != 0) ? 0x0000FF00 : 0x00202020);

  Bg    = KlimtSampleBg (KLIMT_HB_Y);
  Drawn = KlimtDrawTextBg (KLIMT_LOG_X, KLIMT_HB_Y, 0x00FFFFFF, Bg, 2, Buf);
  if (Drawn < KLIMT_HB_CHARS) {
    KlimtClearTextRow (KLIMT_LOG_X + Drawn * KLIMT_FONT_WIDTH * 2, KLIMT_HB_Y, KLIMT_HB_CHARS - Drawn, 2, Bg);
  }

  mDirty = TRUE;
}

// ---------------------------------------------------------------------------
//  ConOut 變數操作（自我修補用）
// ---------------------------------------------------------------------------

/**
  在一段 device path 位元組裡找我們的 vendor GUID 前 4 bytes。
  對應 FUN_00001CB4。
**/
//
// V8.6 G03：BltBuffer 側的位址運算：最後一列結尾＝Base＋(Y+H-1)×Delta＋(X+W)×4，任何一步溢位或不對齊都拒絕。
//
STATIC
BOOLEAN
KlimtBltSpanOk (
  IN UINTN  Base,
  IN UINTN  X,
  IN UINTN  Y,
  IN UINTN  W,
  IN UINTN  H,
  IN UINTN  Delta
  )
{
  UINTN  RowBytes;
  UINTN  Last;

  if ((Delta == 0) || (W == 0) || (H == 0) || ((Base & 3) != 0) || ((Delta & 3) != 0)) {
    return FALSE;
  }

  if ((X > MAX_UINTN - W) || ((X + W) > MAX_UINTN / sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL))) {
    return FALSE;
  }

  RowBytes = (X + W) * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  if ((Y > MAX_UINTN - (H - 1)) || ((Y + H - 1) > (MAX_UINTN - RowBytes) / Delta)) {
    return FALSE;
  }

  Last = (Y + H - 1) * Delta + RowBytes;
  return (BOOLEAN)(Last <= MAX_UINTN - Base);
}

STATIC
BOOLEAN
KlimtConOutHasOurDp (
  IN CONST UINT8  *Buf,
  IN UINTN        Size
  )
{
  UINTN  i;
  UINTN  Len;

  //
  // V8.6 G02：逐節點走訪（含多個 instance），整個 vendor 節點 20 bytes 相同才算；長度壞掉就視為不含。
  //
  i = 0;
  while ((Size >= sizeof (EFI_DEVICE_PATH_PROTOCOL)) && (i <= Size - sizeof (EFI_DEVICE_PATH_PROTOCOL))) {
    Len = (UINTN)Buf[i + 2] | ((UINTN)Buf[i + 3] << 8);
    if ((Len < sizeof (EFI_DEVICE_PATH_PROTOCOL)) || (Len > Size - i)) {
      return FALSE;
    }

    if ((Len == sizeof (VENDOR_DEVICE_PATH)) &&
        (CompareMem (&Buf[i], &mKlimtGopDevicePath.Vendor, sizeof (VENDOR_DEVICE_PATH)) == 0))
    {
      return TRUE;
    }

    i += Len;
  }

  return FALSE;
}

/**
  數一段 multi-instance device path 裡有幾個 instance（END_INSTANCE 個數 + 1）。
  純顯示用。對應 FUN_00001D68。
**/
STATIC
UINTN
KlimtConOutInstanceCount (
  IN CONST UINT8  *Buf,
  IN UINTN        Size
  )
{
  UINTN  Count;
  UINTN  i;

  if ((Buf == NULL) || (Size < 4)) {
    return 0;
  }

  Count = 1;
  for (i = 0; i + 4 <= Size; i++) {
    if ((Buf[i] == END_DEVICE_PATH_TYPE) && (Buf[i + 1] == END_INSTANCE_DEVICE_PATH_SUBTYPE) &&
        (Buf[i + 2] == 0x04) && (Buf[i + 3] == 0x00))
    {
      Count++;
    }
  }

  return Count;
}

/**
  把我們的 vendor device path 追加成 ConOut 變數的一個新 instance。

  作法（對應 FUN_00001E48）：
    · 讀 ConOut；讀不到就當成空的、屬性用 NV|BS|RT
    · 已經含有我們的 DP → 回 EFI_ALREADY_STARTED，什麼都不做
    · 否則把原本結尾的 END_ENTIRE (7F FF 04 00) 改成 END_INSTANCE (7F 01 04 00)，
      再把我們那 0x18 bytes 接在後面，寫回去
**/
STATIC
EFI_STATUS
KlimtAppendOurDpToConOut (
  VOID
  )
{
  EFI_STATUS  Status;
  UINTN       Size;
  UINT32      Attr;
  UINT8       *Old;
  UINT8       *New;
  UINTN       NewLen;

  Size = 0;
  Attr = 0;
  Old  = NULL;

  Status = gRT->GetVariable (L"ConOut", &gEfiGlobalVariableGuid, NULL, &Size, NULL);
  if (Status == EFI_BUFFER_TOO_SMALL) {
    Old = AllocatePool (Size);
    if (Old == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    Attr   = 0;
    Status = gRT->GetVariable (L"ConOut", &gEfiGlobalVariableGuid, &Attr, &Size, Old);
  }

  if (EFI_ERROR (Status)) {
    if (Old != NULL) {
      FreePool (Old);
      Old = NULL;
    }

    if (Status != EFI_NOT_FOUND) {
      return Status;                                 // V8.6 G01：讀不到（不是「不存在」）就不寫，避免蓋掉既有 ConOut
    }

    Size = 0;
    Attr = EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS;
  }

  if ((Old != NULL) && (Size >= 4) && KlimtConOutHasOurDp (Old, Size)) {
    FreePool (Old);
    return EFI_ALREADY_STARTED;
  }

  NewLen = Size + sizeof (mKlimtGopDevicePath);
  New    = AllocatePool (NewLen);
  if (New == NULL) {
    if (Old != NULL) {
      FreePool (Old);
    }

    return EFI_OUT_OF_RESOURCES;
  }

  if (Size < 4) {
    CopyMem (New, &mKlimtGopDevicePath, sizeof (mKlimtGopDevicePath));
    NewLen = sizeof (mKlimtGopDevicePath);
  } else {
    CopyMem (New, Old, Size);
    //
    // 原本結尾是 7F FF 04 00（END_ENTIRE）。把 subtype 那個 byte 改成 0x01
    // 就變成 END_INSTANCE，後面才接得上新的 instance。
    //
    New[Size - 3] = END_INSTANCE_DEVICE_PATH_SUBTYPE;
    CopyMem (New + Size, &mKlimtGopDevicePath, sizeof (mKlimtGopDevicePath));
  }

  Status = gRT->SetVariable (L"ConOut", &gEfiGlobalVariableGuid, Attr, NewLen, New);

  if (Old != NULL) {
    FreePool (Old);
  }

  FreePool (New);
  return Status;
}

// ---------------------------------------------------------------------------
//  GOP
// ---------------------------------------------------------------------------

STATIC EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  mGopInfo = {
  0,                                          // Version
  KLIMT_FB_WIDTH,                             // HorizontalResolution
  KLIMT_FB_HEIGHT,                            // VerticalResolution
  PixelBlueGreenRedReserved8BitPerColor,      // PixelFormat
  { 0, 0, 0, 0 },                             // PixelInformation
  KLIMT_FB_STRIDE_PX                          // PixelsPerScanLine
};

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE  mGopModeData = {
  1,                                          // MaxMode
  0,                                          // Mode
  &mGopInfo,                                  // Info
  sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION),
  KLIMT_FB_BASE,                              // FrameBufferBase
  KLIMT_FB_SIZE                               // FrameBufferSize
};

STATIC EFI_STATUS EFIAPI KlimtGopQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  IN  UINT32                                ModeNumber,
  OUT UINTN                                 *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  );

STATIC EFI_STATUS EFIAPI KlimtGopSetMode (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  IN UINT32                        ModeNumber
  );

STATIC EFI_STATUS EFIAPI KlimtGopBlt (
  IN     EFI_GRAPHICS_OUTPUT_PROTOCOL      *This,
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL     *BltBuffer   OPTIONAL,
  IN     EFI_GRAPHICS_OUTPUT_BLT_OPERATION BltOperation,
  IN     UINTN                             SourceX,
  IN     UINTN                             SourceY,
  IN     UINTN                             DestinationX,
  IN     UINTN                             DestinationY,
  IN     UINTN                             Width,
  IN     UINTN                             Height,
  IN     UINTN                             Delta        OPTIONAL
  );

STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL  mGop = {
  KlimtGopQueryMode,
  KlimtGopSetMode,
  KlimtGopBlt,
  &mGopModeData
};

/**
  QueryMode：只有 mode 0，回傳一份 0x24 bytes 的 ModeInfo 複本（呼叫者負責 FreePool）。
  順便記下前 8 次呼叫者的返回位址，好認出到底是誰在用這支 GOP。
  對應 FUN_00003880。
**/
STATIC
EFI_STATUS
EFIAPI
KlimtGopQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  IN  UINT32                                ModeNumber,
  OUT UINTN                                 *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  )
{
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  *Copy;

  if ((This == NULL) || (SizeOfInfo == NULL) || (Info == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (ModeNumber != 0) {
    return EFI_UNSUPPORTED;
  }

  Copy = AllocatePool (sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION));
  if (Copy == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  CopyMem (Copy, &mGopInfo, sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION));
  *SizeOfInfo = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  *Info       = Copy;

  if (mQueryCount < ARRAY_SIZE (mQueryFrom)) {
    mQueryFrom[mQueryCount] = RETURN_ADDRESS (0);
  }

  mQueryCount++;

  if (mQueryCount < 7) {
    KlimtDiag (0x00FFFFFF, "QMODE#%u FROM=%016lx", mQueryCount, (UINT64)(UINTN)mQueryFrom[mQueryCount - 1]);
  }

  return EFI_SUCCESS;
}

/**
  SetMode：只接受 mode 0，把整個 framebuffer 清成黑的（逐 qword，0xAD4 列 x 0x280）。
  對應 FUN_000039F4。
**/
STATIC
EFI_STATUS
EFIAPI
KlimtGopSetMode (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  IN UINT32                        ModeNumber
  )
{
  volatile UINT64  *Row;
  UINTN            y;
  UINTN            x;

  if ((This == NULL) || (ModeNumber != 0)) {
    return EFI_UNSUPPORTED;
  }

  for (y = 0; y < KLIMT_FB_HEIGHT; y++) {
    Row = (volatile UINT64 *)(UINTN)(KLIMT_FB_BASE + y * (KLIMT_FB_STRIDE_PX * 4));
    for (x = 0; x < (KLIMT_FB_STRIDE_PX / 2); x++) {
      Row[x] = 0;
    }
  }

  mDirty = TRUE;
  mSetModeCount++;

  if (mSetModeCount < 7) {
    KlimtDiag (0x00FF00FF, "SETMODE#%u CLEARED FROM=%016lx", mSetModeCount, (UINT64)(UINTN)RETURN_ADDRESS (0));
  }

  return EFI_SUCCESS;
}

/**
  framebuffer 內部的列複製。Reverse 為 TRUE 時由右往左，處理同列重疊。
  兩端與寬度都是偶數且不需反向時走 64-bit 複製。對應 FUN_00003514。
**/
STATIC
VOID
KlimtCopyVideoRow (
  IN UINTN    DstPx,
  IN UINTN    SrcPx,
  IN UINTN    Width,
  IN BOOLEAN  Reverse
  )
{
  volatile UINT32  *Dst32;
  volatile UINT32  *Src32;
  volatile UINT64  *Dst64;
  volatile UINT64  *Src64;
  UINTN            i;

  Dst32 = (volatile UINT32 *)(UINTN)(KLIMT_FB_BASE + DstPx * 4);
  Src32 = (volatile UINT32 *)(UINTN)(KLIMT_FB_BASE + SrcPx * 4);

  if (!Reverse && (((DstPx | SrcPx | Width) & 1) == 0)) {
    Dst64 = (volatile UINT64 *)Dst32;
    Src64 = (volatile UINT64 *)Src32;
    for (i = 0; i < (Width >> 1); i++) {
      Dst64[i] = Src64[i];
    }
  } else if (!Reverse) {
    for (i = 0; i < Width; i++) {
      Dst32[i] = Src32[i];
    }
  } else {
    for (i = Width; i != 0; i--) {
      Dst32[i - 1] = Src32[i - 1];
    }
  }
}

/**
  一般記憶體 → framebuffer 的列複製。對應 FUN_00003698。
**/
STATIC
VOID
KlimtCopyBufToVideoRow (
  IN UINTN        DstPx,
  IN CONST VOID   *Src,
  IN UINTN        Width
  )
{
  volatile UINT32  *Dst32;
  volatile UINT64  *Dst64;
  UINTN            i;

  Dst32 = (volatile UINT32 *)(UINTN)(KLIMT_FB_BASE + DstPx * 4);

  //
  // V8.4：64-bit 路徑也要求呼叫者緩衝 8-byte 對齊（Delta 或 SourceX 為奇數倍
  // 4 時 Src 只有 4-byte 對齊；若 SCTLR.A=1 未對齊的 ldr x 會 Alignment Fault）。
  //
  if ((((DstPx | Width) & 1) == 0) && (((UINTN)Src & 7) == 0)) {
    Dst64 = (volatile UINT64 *)Dst32;
    for (i = 0; i < (Width >> 1); i++) {
      Dst64[i] = ((CONST UINT64 *)Src)[i];
    }
  } else {
    for (i = 0; i < Width; i++) {
      Dst32[i] = ((CONST UINT32 *)Src)[i];
    }
  }
}

/**
  framebuffer → 一般記憶體的列複製。對應 FUN_0000378C。
**/
STATIC
VOID
KlimtCopyVideoToBufRow (
  IN VOID    *Dst,
  IN UINTN   SrcPx,
  IN UINTN   Width
  )
{
  volatile UINT32  *Src32;
  volatile UINT64  *Src64;
  UINTN            i;

  Src32 = (volatile UINT32 *)(UINTN)(KLIMT_FB_BASE + SrcPx * 4);

  if ((((SrcPx | Width) & 1) == 0) && (((UINTN)Dst & 7) == 0)) {   // V8.4：同上
    Src64 = (volatile UINT64 *)Src32;
    for (i = 0; i < (Width >> 1); i++) {
      ((UINT64 *)Dst)[i] = Src64[i];
    }
  } else {
    for (i = 0; i < Width; i++) {
      ((UINT32 *)Dst)[i] = Src32[i];
    }
  }
}

/**
  Blt：四種 op 全實作，逐列處理。對應 FUN_00003B1C。

  · VideoFill      DestX 與 Width 皆為偶數時用 64-bit 寫，否則 32-bit
  · BufferToVideo  逐列 KlimtCopyBufToVideoRow
  · VideoToBuffer  逐列 KlimtCopyVideoToBufRow
  · VideoToVideo   依 y 重疊方向決定正/反序掃列；同一列則看 x 決定是否反向

  m4v6fix2 把這段搬到 .fix 節並改用 mode-info 做上界檢查，行為等價。
**/
STATIC
EFI_STATUS
EFIAPI
KlimtGopBlt (
  IN     EFI_GRAPHICS_OUTPUT_PROTOCOL      *This,
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL     *BltBuffer   OPTIONAL,
  IN     EFI_GRAPHICS_OUTPUT_BLT_OPERATION BltOperation,
  IN     UINTN                             SourceX,
  IN     UINTN                             SourceY,
  IN     UINTN                             DestinationX,
  IN     UINTN                             DestinationY,
  IN     UINTN                             Width,
  IN     UINTN                             Height,
  IN     UINTN                             Delta        OPTIONAL
  )
{
  UINTN            Row;
  UINTN            Col;
  UINTN            Line;
  UINT8            *Buf;
  volatile UINT32  *Dst32;
  volatile UINT64  *Dst64;
  UINT32           Color;
  BOOLEAN          Reverse;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if ((Width == 0) || (Height == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  switch (BltOperation) {
    case EfiBltVideoFill:
      if ((BltBuffer == NULL) ||
          KLIMT_RECT_OUT (DestinationX, Width, KLIMT_FB_WIDTH) ||
          KLIMT_RECT_OUT (DestinationY, Height, KLIMT_FB_HEIGHT))
      {
        return EFI_INVALID_PARAMETER;
      }

      break;

    case EfiBltVideoToBltBuffer:
      if ((BltBuffer == NULL) ||
          KLIMT_RECT_OUT (SourceX, Width, KLIMT_FB_WIDTH) ||
          KLIMT_RECT_OUT (SourceY, Height, KLIMT_FB_HEIGHT))
      {
        return EFI_INVALID_PARAMETER;
      }

      break;

    case EfiBltBufferToVideo:
      if ((BltBuffer == NULL) ||
          KLIMT_RECT_OUT (DestinationX, Width, KLIMT_FB_WIDTH) ||
          KLIMT_RECT_OUT (DestinationY, Height, KLIMT_FB_HEIGHT))
      {
        return EFI_INVALID_PARAMETER;
      }

      break;

    case EfiBltVideoToVideo:
      if (KLIMT_RECT_OUT (SourceX, Width, KLIMT_FB_WIDTH) ||
          KLIMT_RECT_OUT (SourceY, Height, KLIMT_FB_HEIGHT) ||
          KLIMT_RECT_OUT (DestinationX, Width, KLIMT_FB_WIDTH) ||
          KLIMT_RECT_OUT (DestinationY, Height, KLIMT_FB_HEIGHT))
      {
        return EFI_INVALID_PARAMETER;
      }

      break;

    default:
      return EFI_INVALID_PARAMETER;
  }

  if (Delta == 0) {
 #if KLIMT_GOP_SPEC_STRICT_BLT
    //
    // V8.4：Delta 為 0 代表「整個 BltBuffer 就是 Width x Height」，此時 BltBuffer
    // 側的座標必須是 0；否則會用 Width*4 當列距去索引子矩形而讀寫越界。
    // 與 m4v6fix2 的行為一致。
    //
    if (((BltOperation == EfiBltVideoToBltBuffer) && ((DestinationX | DestinationY) != 0)) ||
        ((BltOperation == EfiBltBufferToVideo) && ((SourceX | SourceY) != 0)))
    {
      return EFI_INVALID_PARAMETER;
    }

 #endif
    Delta = Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
  }

  if ((BltOperation == EfiBltVideoToBltBuffer) || (BltOperation == EfiBltBufferToVideo)) {
    UINTN  Bx;
    UINTN  By;

 #if KLIMT_GOP_SPEC_STRICT_BLT
    Bx = (BltOperation == EfiBltVideoToBltBuffer) ? DestinationX : SourceX;
    By = (BltOperation == EfiBltVideoToBltBuffer) ? DestinationY : SourceY;
 #else
    Bx = 0;
    By = 0;
 #endif
    if (!KlimtBltSpanOk ((UINTN)BltBuffer, Bx, By, Width, Height, Delta)) {   // V8.6 G03
      return EFI_INVALID_PARAMETER;
    }
  }

  Buf = (UINT8 *)BltBuffer;

  switch (BltOperation) {
    case EfiBltVideoFill:
      Color = *(UINT32 *)BltBuffer;
      for (Row = 0; Row < Height; Row++) {
        Line  = (DestinationY + Row) * KLIMT_FB_STRIDE_PX + DestinationX;
        Dst32 = (volatile UINT32 *)(UINTN)(KLIMT_FB_BASE + Line * 4);
        if (((DestinationX & 1) == 0) && ((Width & 1) == 0)) {
          Dst64 = (volatile UINT64 *)Dst32;
          for (Col = 0; Col < (Width >> 1); Col++) {
            Dst64[Col] = ((UINT64)Color << 32) | Color;
          }
        } else {
          for (Col = 0; Col < Width; Col++) {
            Dst32[Col] = Color;
          }
        }
      }

      if ((DestinationX == 0) && (Width == KLIMT_FB_WIDTH) && (Height >= KLIMT_FB_HEIGHT / 2)) {
        mLogRepaint = TRUE;                           // V8.8 G07：像 ClearScreen 的大面積填色 → 下一拍重畫診斷環
      }

      break;

    case EfiBltVideoToBltBuffer:
      for (Row = 0; Row < Height; Row++) {
 #if KLIMT_GOP_SPEC_STRICT_BLT
        KlimtCopyVideoToBufRow (
          Buf + (DestinationY + Row) * Delta + DestinationX * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL),
          (SourceY + Row) * KLIMT_FB_STRIDE_PX + SourceX,
          Width
          );
 #else
        KlimtCopyVideoToBufRow (
          Buf + Row * Delta,
          (SourceY + Row) * KLIMT_FB_STRIDE_PX + SourceX,
          Width
          );
 #endif
      }

      break;

    case EfiBltBufferToVideo:
      for (Row = 0; Row < Height; Row++) {
 #if KLIMT_GOP_SPEC_STRICT_BLT
        KlimtCopyBufToVideoRow (
          (DestinationY + Row) * KLIMT_FB_STRIDE_PX + DestinationX,
          Buf + (SourceY + Row) * Delta + SourceX * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL),
          Width
          );
 #else
        KlimtCopyBufToVideoRow (
          (DestinationY + Row) * KLIMT_FB_STRIDE_PX + DestinationX,
          Buf + Row * Delta,
          Width
          );
 #endif
      }

      break;

    case EfiBltVideoToVideo:
      for (Row = 0; Row < Height; Row++) {
        //
        // 往下搬（DestY > SrcY）時要從最後一列往回做，否則會自己蓋到自己
        //
        Line    = (SourceY < DestinationY) ? (Height - Row - 1) : Row;
        Reverse = (BOOLEAN)((DestinationY == SourceY) && (SourceX < DestinationX));
        KlimtCopyVideoRow (
          (DestinationY + Line) * KLIMT_FB_STRIDE_PX + DestinationX,
          (SourceY + Line) * KLIMT_FB_STRIDE_PX + SourceX,
          Width,
          Reverse
          );
      }

      break;

    default:
      return EFI_INVALID_PARAMETER;
  }

  mDirty = TRUE;
  mBltCount++;

  if (mBltCount < 7) {
    KlimtDiag (
      0x00FFFFFF,
      "BLT#%u op=%u %ux%u FROM=%016lx",
      mBltCount,
      (UINT32)BltOperation,
      (UINT32)Width,
      (UINT32)Height,
      (UINT64)(UINTN)RETURN_ADDRESS (0)
      );
  }

  return EFI_SUCCESS;
}

// ---------------------------------------------------------------------------
//  診斷 / 自我修補
// ---------------------------------------------------------------------------

/**
  列出目前所有 LoadedImage 的 base+size，再把 QueryMode 記下來的呼叫者返回位址
  對應回它所屬的映像 —— 這樣就知道是哪一支驅動在用我們的 GOP。
  對應 FUN_00002A60。
**/
STATIC
VOID
KlimtImageMapDiag (
  VOID
  )
{
 #if KLIMT_IMGMAP_DRAW
  #define KLIMT_IMGMAP_TEXT(Y, L)  KlimtDrawText (KLIMT_LOG_X, (Y), 0x00AAAAAA, 1, (L))
 #else
  #define KLIMT_IMGMAP_TEXT(Y, L)  do { (VOID)(Y); (VOID)(L); } while (FALSE)
 #endif

  EFI_STATUS                 Status;
  EFI_HANDLE                 *Handles;
  UINTN                      Count;
  UINTN                      i;
  UINTN                      k;
  UINTN                      Col;
  UINTN                      LineNo;
  EFI_LOADED_IMAGE_PROTOCOL  *Li;
  CHAR8                      Line[0x60];
  CHAR8                      Tmp[0x18];
  UINT8                      *Caller;
  BOOLEAN                    Matched;

  Handles = NULL;
  Count   = 0;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiLoadedImageProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    KlimtDiag (0x00FF0000, "IMGMAP LOCATE FAIL %r", Status);
    return;
  }

  AsciiSPrint (Line, sizeof (Line), "IMGMAP n=%d", (UINT32)Count);
  KLIMT_IMGMAP_TEXT (KLIMT_IMGMAP_Y, Line);

  LineNo  = 1;
  Col     = 0;
  Line[0] = '\0';

  for (i = 0; i < Count; i++) {
    Li     = NULL;
    Status = gBS->HandleProtocol (Handles[i], &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
    if (EFI_ERROR (Status) || (Li == NULL)) {
      continue;
    }

    AsciiSPrint (Tmp, sizeof (Tmp), "%012lx+%06lx ", (UINT64)(UINTN)Li->ImageBase, (UINT64)Li->ImageSize);
    AsciiStrCatS (Line, sizeof (Line), Tmp);
    Col++;

    if (Col == 4) {
      if (LineNo > 0x1C) {
        break;
      }

      KLIMT_IMGMAP_TEXT (KLIMT_IMGMAP_Y + LineNo * KLIMT_IMGMAP_PITCH, Line);
      LineNo++;
      Col     = 0;
      Line[0] = '\0';
    }
  }

  if ((Col != 0) && (LineNo <= 0x1C)) {
    KLIMT_IMGMAP_TEXT (KLIMT_IMGMAP_Y + LineNo * KLIMT_IMGMAP_PITCH, Line);
  }

  for (k = 0; (k < ARRAY_SIZE (mQueryFrom)) && (k < mQueryCount); k++) {
    Caller  = (UINT8 *)mQueryFrom[k];
    Matched = FALSE;

    for (i = 0; i < Count; i++) {
      Li     = NULL;
      Status = gBS->HandleProtocol (Handles[i], &gEfiLoadedImageProtocolGuid, (VOID **)&Li);
      if (EFI_ERROR (Status) || (Li == NULL)) {
        continue;
      }

      if ((Caller >= (UINT8 *)Li->ImageBase) && (Caller < (UINT8 *)Li->ImageBase + Li->ImageSize)) {
        KlimtDiag (
          0x0000FF00,
          "Q%uCALLER=%012lx IN %012lx+%lx",
          (UINT32)(k + 1),
          (UINT64)(UINTN)Caller,
          (UINT64)(UINTN)Li->ImageBase,
          (UINT64)Li->ImageSize
          );
        Matched = TRUE;
        break;
      }
    }

    if (!Matched) {
      KlimtDiag (0x00FFFF00, "Q%uCALLER=%012lx NO-MATCH", (UINT32)(k + 1), (UINT64)(UINTN)Caller);
    }
  }

  FreePool (Handles);
  KlimtFlushFrame ();
  mFlushCount++;
}

/**
  一次性的大體檢（開機後約 12 秒，或 ReadyToBoot 之後 4 秒）。對應 FUN_000020A0。

  重點在後半段：往 gST->ConOut 寫一段字，看我們的 Blt 計數有沒有增加。
  沒增加 = 主控台根本沒走到我們的 GOP，於是：
      1. 若 ConOut 變數裡沒有我們的 DP，就追加進去
      2. gBS->ConnectController(mGopHandle) 再連一次
      3. 重測
  這段是「真的會修東西」的邏輯，不是單純的 log。
**/
STATIC
VOID
KlimtProbeAndRepair (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       i;
  BOOLEAN     OnGop;
  UINT8       *ConOutVar;
  UINTN       ConOutSize;
  UINT32      Attr;
  BOOLEAN     HasOurDp;
  UINT32      BltBefore;
  UINT32      BltDelta;
  UINTN       Columns;
  UINTN       Rows;
  INT32       CurMode;
  UINTN       CurCols;
  UINTN       CurRows;

  KlimtDiag (0x00FFFFFF, "PROBE UP=%u", mUptime);
  KlimtDiag (
    0x00FFFFFF,
    "GOPH=%012lx CONOUTH=%012lx",
    (UINT64)(UINTN)mGopHandle,
    (UINT64)(UINTN)gST->ConsoleOutHandle
    );
  KlimtFlushFrame ();
  mFlushCount++;

  //
  // 1. 目前有幾個 SimpleTextOut
  //
  Handles = NULL;
  Count   = 0;
  Status  = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleTextOutProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "STO LOCATE FAIL %r", Status);
  } else {
    KlimtDiag (0x00FFFFFF, "STO HANDLES=%d", (UINT32)Count);
    FreePool (Handles);
  }

  //
  // 2. ConsoleOutDevice 有沒有貼在我們的 handle 上
  //
  Handles = NULL;
  Count   = 0;
  OnGop   = FALSE;
  Status  = gBS->LocateHandleBuffer (ByProtocol, &gEfiConsoleOutDeviceGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FFFF00, "CODV LOCATE FAIL %r", Status);
  } else {
    for (i = 0; i < Count; i++) {
      if (Handles[i] == mGopHandle) {
        OnGop = TRUE;
      }
    }

    KlimtDiag (OnGop ? 0x0000FF00 : 0x00FFFF00, "CODV=%d ON-GOP=%a", (UINT32)Count, OnGop ? "Y" : "N");
    FreePool (Handles);
  }

  //
  // 3. ConOut 變數的內容
  //
  ConOutVar  = NULL;
  ConOutSize = 0;
  Attr       = 0;
  HasOurDp   = FALSE;

  Status = gRT->GetVariable (L"ConOut", &gEfiGlobalVariableGuid, NULL, &ConOutSize, NULL);
  if (Status == EFI_BUFFER_TOO_SMALL) {
    ConOutVar = AllocatePool (ConOutSize);
    if (ConOutVar != NULL) {
      Attr   = 0;
      Status = gRT->GetVariable (L"ConOut", &gEfiGlobalVariableGuid, &Attr, &ConOutSize, ConOutVar);
    }
  }

  if (EFI_ERROR (Status) || (ConOutVar == NULL)) {
    KlimtDiag (0x00FFFF00, "CONOUT VAR ABSENT %r", Status);
  } else {
    HasOurDp = KlimtConOutHasOurDp (ConOutVar, ConOutSize);
    KlimtDiag (
      0x00FFFFFF,
      "CONOUT VAR=%dB I=%d %a",
      (UINT32)ConOutSize,
      (UINT32)KlimtConOutInstanceCount (ConOutVar, ConOutSize),
      HasOurDp ? "OUR-DP" : "NO-OUR-DP"
      );
    FreePool (ConOutVar);
  }

  //
  // 4. 真的往主控台寫一段字，看我們的 Blt 有沒有被呼叫到
  //
  BltDelta = 0;
  if (gST->ConOut == NULL) {
    KlimtDiag (0x00FF0000, "gST->ConOut NULL!");
  } else {
    BltBefore = mBltCount;
    gST->ConOut->OutputString (gST->ConOut, L"\r\nKLIMT V8 CONOUT TEST OK\r\n");
    BltDelta = mBltCount - BltBefore;
    KlimtDiag ((BltDelta != 0) ? 0x0000FF00 : 0x00FF0000, "CONOUT TEST BLT+%u", BltDelta);
  }

  KlimtFlushFrame ();
  mFlushCount++;

  //
  // 5. 沒走到我們 → 修
  //
  if ((BltDelta == 0) && (gST->ConOut != NULL) && (mGopHandle != NULL)) {
    KlimtDiag (0x00AAAAAA, "REPAIR: APPEND-DP + CONNECT...");

    if (!HasOurDp) {
      KlimtDiag (0x00AAAAAA, "TRY APPEND-DP...");
      Status = KlimtAppendOurDpToConOut ();
      KlimtDiag (0x00AAAAAA, "APPEND-DP %r", Status);
    }

    KlimtDiag (0x00AAAAAA, "TRY CONNECT...");
    gBS->ConnectController (mGopHandle, NULL, NULL, TRUE);
    KlimtDiag (0x00AAAAAA, "CONNECT DONE");

    Handles = NULL;
    Count   = 0;
    OnGop   = FALSE;
    Status  = gBS->LocateHandleBuffer (ByProtocol, &gEfiConsoleOutDeviceGuid, NULL, &Count, &Handles);
    if (!EFI_ERROR (Status)) {
      for (i = 0; i < Count; i++) {
        if (Handles[i] == mGopHandle) {
          OnGop = TRUE;
        }
      }

      FreePool (Handles);
    }

    KlimtDiag (OnGop ? 0x0000FF00 : 0x00FFFF00, "RECONNECT CODV ON-GOP=%a", OnGop ? "Y" : "N");

    BltBefore = mBltCount;
    gST->ConOut->OutputString (gST->ConOut, L"\r\nKLIMT V8 CONOUT RETEST OK\r\n");
    BltDelta = mBltCount - BltBefore;
    KlimtDiag ((BltDelta != 0) ? 0x0000FF00 : 0x00FF0000, "CONOUT RETEST BLT+%u", BltDelta);
  }

  //
  // 6. 最後問 ConSplitter 它自己認為的文字模式大小
  //
  if (gST->ConOut != NULL) {
    Columns = 0;
    Rows    = 0;
    Status  = gST->ConOut->QueryMode (gST->ConOut, 0, &Columns, &Rows);
    if (EFI_ERROR (Status)) {
      KlimtDiag (0x00FFFF00, "SPLIT QMODE FAIL %r", Status);
    } else {
      //
      // V8.1：mode 0 依 UEFI 規格永遠是 80x25，只印它等於沒資訊；
      // 補印 ConSplitter 目前實際用的模式（CUR）
      //
      CurMode = (gST->ConOut->Mode != NULL) ? gST->ConOut->Mode->Mode : -1;
      CurCols = 0;
      CurRows = 0;
      if (CurMode >= 0) {
        gST->ConOut->QueryMode (gST->ConOut, (UINTN)CurMode, &CurCols, &CurRows);
      }

      KlimtDiag (
        0x00FFFFFF,
        "SPLIT MODE0 %dx%d CUR=%d %dx%d",
        (UINT32)Columns,
        (UINT32)Rows,
        CurMode,
        (UINT32)CurCols,
        (UINT32)CurRows
        );
    }
  }

  KlimtFlushFrame ();
  mFlushCount++;
}

// ---------------------------------------------------------------------------
//  事件回呼
// ---------------------------------------------------------------------------

/**
  33ms FLUSH TICK。command mode 面板不會自己更新，全靠這裡把畫面推出去。
  順便在第 12 秒（或 ReadyToBoot 後 4 秒）觸發一次 PROBE。對應 FUN_000028D4。
**/
STATIC
VOID
EFIAPI
KlimtFlushTick (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mStoBound && !mTickAlive) {
    mTickAlive = TRUE;
    KlimtDiag (0x0000FFFF, "FLUSH TICK ALIVE");
  }

  mTickCount++;
  if (((mTickCount % KLIMT_LOGFILE_PERIOD) == (KLIMT_LOGFILE_PERIOD / 2)) && (mDiagMode == KLIMT_DIAG_MODE_DEBUG) &&
      !KlimtQuietNow ())
  {
    KlimtLogFileTick ();                              // V8.9：與心跳錯開半週期（V9.6：只在 DEBUG）
  }

  if ((mTickCount % 30) == 0) {
    mUptime++;
    if (!mDiagModeSet && (mDiagMode == KLIMT_DIAG_MODE_PENDING) && (mUptime >= KLIMT_DIAG_WATCHDOG_S)) {
      (VOID)KlimtDiagSetMode (KLIMT_DIAG_MODE_DEBUG);  // V9.6：選單沒出來 → 開機多半卡住，打開 log
      mDiagModeSet = FALSE;                            //       （之後選單出來仍可改）
      KlimtDiag (0x00FFFF00, "DIAG no Boot Menu within %us -> debug display on", (UINT32)KLIMT_DIAG_WATCHDOG_S);
    }

    if (mDiagMode == KLIMT_DIAG_MODE_DEBUG) {
      KlimtHeartbeat ();
    }
    KlimtCoreRefreshMonitor ();                       // V9.2
    if (mGceRefresh) {
      KlimtGceRefreshMonitor ();                      // V9.5
    }

    if (!mCrTried && mRtbSeen && (mUptime >= mRtbUptime + KLIMT_CR_START_DELAY_S)) {
      mCrTried = TRUE;
      KlimtRefreshHandoff ();                         // V9.5：先 GCE、再 cpu3
    }
  }

  if (!mProbeDone &&
      ((mRtbSeen && (mUptime >= mRtbUptime + 4)) || (mUptime > 11)))
  {
    mProbeDone = TRUE;
    KlimtProbeAndRepair ();
  }

  if (mLogRepaint) {                                  // V8.8 G07
    mLogRepaint = FALSE;
    KlimtLogRepaint ();                               // V9.6：非 DEBUG 時直接返回
  }

  if (mDirty) {
    //
    // V8.4：先清再送。送幀會把整張 framebuffer 推出去；若送幀期間（RestoreTPL
    // 時派發的更高 TPL 事件）又有 Blt 設了 mDirty，先清後送才不會把它吃掉。
    //
    mDirty = FALSE;
    KlimtFlushFrame ();
    mFlushCount++;
  }
}

/**
  End-of-DXE + 2 秒的一次性回呼，證明 timer 在 BDS 期間仍在跑。對應 FUN_00003490。
**/
STATIC
VOID
EFIAPI
KlimtEodxePlus2s (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (!mEodxe2Done) {
    mEodxe2Done = TRUE;
    KlimtDiag (0x0000FFFF, "EODXE+2s ALIVE Q=%u S=%u B=%u", mQueryCount, mSetModeCount, mBltCount);
  }
}

/**
  End-of-DXE：重新武裝 flush timer、印映像表、再掛一個 +2s 的一次性事件。
  對應 FUN_00002EA4。
**/
STATIC
VOID
EFIAPI
KlimtEndOfDxe (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;

  KlimtDiag (0x0000FFFF, "END-OF-DXE");

  if (mFlushEvent != NULL) {
    Status = gBS->SetTimer (mFlushEvent, TimerPeriodic, KLIMT_FLUSH_PERIOD_100NS);
    if (EFI_ERROR (Status)) {                        // V8.6 G06
      KlimtDiag (0x00FF0000, "FLUSH TIMER REARM FAIL %r", Status);
    } else {
      KlimtDiag (0x00AAAAAA, "FLUSH TIMER REARMED");
    }
  }

  KlimtImageMapDiag ();

  if (mEodxe2Event == NULL) {
    Status = gBS->CreateEvent (
                    EVT_TIMER | EVT_NOTIFY_SIGNAL,
                    TPL_CALLBACK,
                    KlimtEodxePlus2s,
                    NULL,
                    &mEodxe2Event
                    );
    if (!EFI_ERROR (Status)) {
      gBS->SetTimer (mEodxe2Event, TimerRelative, 20000000);   // 2 秒
    }
  }
}

/**
  ReadyToBoot：畫一條綠帶、記下當時的 uptime（PROBE 會用來抓 +4 秒）。
  對應 FUN_00002FA4。
**/
STATIC
VOID
EFIAPI
KlimtReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (!mRtbSeen) {
    mRtbSeen   = TRUE;
    mRtbUptime = mUptime;
    if (mDiagMode == KLIMT_DIAG_MODE_DEBUG) {
      KlimtFillRect (0, 0xF4, KLIMT_FB_WIDTH, 0x0C, 0x0000FF00);
    }

    KlimtDiag (0x0000FF00, "READY-TO-BOOT! UP=%u", mUptime);
    if (!mCrTried) {                                 // V9.3：ReadyToBoot 當下就把畫面交給 cpu3
      mCrTried = TRUE;                               //       （BDS 隨後就啟動 OS 開機程式，EBS 時機不由我們控制）
      KlimtRefreshHandoff ();                        // V9.5：先試 GCE trigger loop，不行才 cpu3
    }
  }
}

/**
  三個 protocol notify 的共用內文：把註冊佇列抽乾，看看新出現的 handle
  是不是我們的 GOP handle。對應 FUN_00003034 / FUN_000031A8 / FUN_0000331C。
**/
STATIC
VOID
KlimtDrainNotify (
  IN     VOID           *Registration,
  IN OUT BOOLEAN        *SeenOnGop,
  IN OUT UINT32         *OtherCount,
  IN     UINT32         Color,
  IN     CONST CHAR8    *SeenMsg,
  IN     CONST CHAR8    *OtherFmt
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle;
  UINTN       Size;

  while (TRUE) {
    Size   = sizeof (EFI_HANDLE);
    Handle = NULL;
    Status = gBS->LocateHandle (ByRegisterNotify, NULL, Registration, &Size, &Handle);
    if (EFI_ERROR (Status)) {
      break;
    }

    if ((Handle == mGopHandle) && (mGopHandle != NULL)) {
      if (!*SeenOnGop) {
        *SeenOnGop = TRUE;
        KlimtDiag (Color, "%a", SeenMsg);
      }
    } else if (*OtherCount < 2) {
      (*OtherCount)++;
      KlimtDiag (0x00AAAAAA, OtherFmt, (UINT64)(UINTN)Handle);
    }
  }
}

STATIC
VOID
EFIAPI
KlimtStoNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  KlimtDrainNotify (
    mStoReg,
    &mStoBound,
    &mStoOther,
    0x00FFFF00,
    "STO-BOUND! CONSOLE ON GOP",
    "STO-OTHER h=%012lx"
    );

  if (mStoBound && !mStoExitDone) {
    mStoExitDone = TRUE;
    KlimtDiag (0x00FFFF00, "STO-EXIT OK");
  }
}

STATIC
VOID
EFIAPI
KlimtCodvNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  KlimtDrainNotify (
    mCodvReg,
    &mCodvOnGop,
    &mCodvOther,
    0x0000FF00,
    "CODV-SEEN ON-GOP",
    "CODV-OTHER h=%012lx"
    );

  if (mCodvOnGop && !mCodvExitDone) {
    mCodvExitDone = TRUE;
    KlimtDiag (0x0000FF00, "CODV-EXIT OK");
  }
}

STATIC
VOID
EFIAPI
KlimtSerrNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  KlimtDrainNotify (
    mSerrReg,
    &mSerrOnGop,
    &mSerrOther,
    0x0000FFFF,
    "SERR-SEEN ON-GOP",
    "SERR-OTHER h=%012lx"
    );

  if (mSerrOnGop && !mSerrExitDone) {
    mSerrExitDone = TRUE;
    KlimtDiag (0x0000FFFF, "SERR-EXIT OK");
  }
}

// ---------------------------------------------------------------------------
//  marker / 診斷 protocol（V8 起給外部工具認出這支驅動；V8.2 起開放 PrintLine）
// ---------------------------------------------------------------------------

STATIC
BOOLEAN
EFIAPI
KlimtGopMarkerIsOurHandle (
  IN UINT32      Tag,
  IN EFI_HANDLE  Handle
  )
{
  return (BOOLEAN)((mGopHandle != NULL) && (Handle == mGopHandle));
}

/**
  V8.2：讓其他驅動把一行字印進診斷文字環。見 Include/Protocol/KlimtDiag.h。
**/
STATIC
VOID
EFIAPI
KlimtGopMarkerPrintLine (
  IN UINT32       Color,
  IN CONST CHAR8  *Line
  )
{
  if (Line == NULL) {
    return;
  }

  KlimtDiag (Color, "%a", Line);
}

STATIC KLIMT_DIAG_PROTOCOL  mKlimtGopMarker = {
  KlimtGopMarkerIsOurHandle,
  KlimtGopMarkerPrintLine,
  KLIMT_DIAG_PROTOCOL_REVISION,
  KlimtDiagSetMode                                   // V9.6
};

// ---------------------------------------------------------------------------
//  開機畫面
// ---------------------------------------------------------------------------

/**
  頂端 0xF0 列畫成紅/綠/藍/白四條直帶。對應 FUN_00004158。
**/
STATIC
VOID
KlimtDrawBootBars (
  VOID
  )
{
  volatile UINT32  *Fb;
  UINTN            Row;
  UINTN            Col;

  Fb = (volatile UINT32 *)(UINTN)KLIMT_FB_BASE;
  for (Row = 0; Row < 0xF0; Row++) {
    for (Col = 0; Col < KLIMT_FB_WIDTH; Col++) {
      Fb[Row * KLIMT_FB_STRIDE_PX + Col] = mBootBars[(Col * 4) / KLIMT_FB_WIDTH];
    }
  }
}

// ---------------------------------------------------------------------------
//  進入點
// ---------------------------------------------------------------------------

/**
  KlimtGopDxe 進入點。對應 FUN_00004208。

  順序很重要：先把畫面立起來（這樣後面每一步失敗都看得見），再建 timer 與
  事件，最後才裝 GOP —— 裝 GOP 失敗就把前面建立的東西全部拆乾淨再回錯誤。
**/
EFI_STATUS
EFIAPI
KlimtGopDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINTN       LiveMutex;

  //
  // 1. 開機畫面
  //
  KlimtDrawQuietScreen ();                           // V9.6：PENDING＝黑底小標題；DEBUG 時才畫診斷面板
  KlimtFlushFrame ();                                // V9.7：LK 交接後頭幾幀可能失敗 → 多送兩幀
  gBS->Stall (20000);
  KlimtFlushFrame ();
  gBS->Stall (20000);

  LiveMutex = KlimtCountLiveMutex ();
  KlimtDiag (0x00FFFFFF, "ENTRY MUTEX LIVE=%d/20", (UINT32)LiveMutex);

  if (KlimtDsiReadbackOk ()) {
    KlimtDiag (0x00FFFFFF, "ENTRY DSI CMDQ %a", "RW OK");
  } else {
    KlimtDiag (0x00FF0000, "ENTRY DSI CMDQ %a", "READBACK FAIL");
  }

  KlimtFlushFrame ();
  mFlushCount++;
  mDirty = FALSE;

  //
  // 2. 33ms flush timer
  //
  Status = gBS->CreateEvent (
                  EVT_TIMER | EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  KlimtFlushTick,
                  NULL,
                  &mFlushEvent
                  );
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "CreateEvent FAIL %r", Status);
    KlimtFlushFrame ();
    return Status;
  }

  Status = gBS->SetTimer (mFlushEvent, TimerPeriodic, KLIMT_FLUSH_PERIOD_100NS);
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "SetTimer FAIL %r", Status);
    gBS->CloseEvent (mFlushEvent);                   // V8.6 G06：不留未武裝的事件
    mFlushEvent = NULL;
    KlimtFlushFrame ();
    return Status;
  }

  KlimtDiag (0x00AAAAAA, "FLUSH TIMER ARMED 33ms");

  //
  // 3. End-of-DXE / ReadyToBoot
  //
  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  KlimtEndOfDxe,
                  NULL,
                  &gEfiEndOfDxeEventGroupGuid,
                  &mEodxeEvent
                  );
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "EODXE CreateEventEx FAIL %r", Status);
  }

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  KlimtReadyToBoot,
                  NULL,
                  &gEfiEventReadyToBootGuid,
                  &mRtbEvent
                  );
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "RTB CreateEventEx FAIL %r", Status);
  }

  //
  // 4. 三個 protocol notify：SimpleTextOut / ConsoleOutDevice / StandardErrorDevice
  //    誰綁到我們的 handle 上，畫面上就會看到。
  //
  KlimtQuietInit ();
  Status = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, KlimtStoNotify, NULL, &mStoEvent);
  if (!EFI_ERROR (Status)) {
    Status = gBS->RegisterProtocolNotify (&gEfiSimpleTextOutProtocolGuid, mStoEvent, &mStoReg);
  }

  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "STO notify FAIL %r", Status);
  }

  Status = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, KlimtCodvNotify, NULL, &mCodvEvent);
  if (!EFI_ERROR (Status)) {
    Status = gBS->RegisterProtocolNotify (&gEfiConsoleOutDeviceGuid, mCodvEvent, &mCodvReg);
  }

  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "CODV notify FAIL %r", Status);
  }

  Status = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, KlimtSerrNotify, NULL, &mSerrEvent);
  if (!EFI_ERROR (Status)) {
    Status = gBS->RegisterProtocolNotify (&gEfiStandardErrorDeviceGuid, mSerrEvent, &mSerrReg);
  }

  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "SERR notify FAIL %r", Status);
  }

  //
  // 5. 裝 GOP —— DevicePath 與 GOP 必須在同一個 handle 上，否則 PBM Light 不會
  //    把我們加進 ConOut／ErrOut，GraphicsConsoleDxe 的 Supported() 也過不了。
  //
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mGopHandle,
                  &gEfiDevicePathProtocolGuid,
                  &mKlimtGopDevicePath,
                  &gEfiGraphicsOutputProtocolGuid,
                  &mGop,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    KlimtDiag (0x00FF0000, "GOP INSTALL FAIL %r", Status);
    KlimtFlushFrame ();

    if (mFlushEvent != NULL) {
      gBS->SetTimer (mFlushEvent, TimerCancel, 0);
      gBS->CloseEvent (mFlushEvent);
      mFlushEvent = NULL;
    }

    if (mEodxeEvent != NULL) {
      gBS->CloseEvent (mEodxeEvent);
      mEodxeEvent = NULL;
    }

    if (mRtbEvent != NULL) {
      gBS->CloseEvent (mRtbEvent);
      mRtbEvent = NULL;
    }

    if (mStoEvent != NULL) {
      gBS->CloseEvent (mStoEvent);
      mStoEvent = NULL;
      mStoReg   = NULL;
    }

    if (mCodvEvent != NULL) {
      gBS->CloseEvent (mCodvEvent);
      mCodvEvent = NULL;
      mCodvReg   = NULL;
    }

    if (mSerrEvent != NULL) {
      gBS->CloseEvent (mSerrEvent);
      mSerrEvent = NULL;
      mSerrReg   = NULL;
    }

    if (mEodxe2Event != NULL) {
      gBS->CloseEvent (mEodxe2Event);
      mEodxe2Event = NULL;
    }

    return Status;
  }

  KlimtDiag (0x00FFFFFF, "GOP INSTALLED OK");

  //
  // 6. marker protocol（獨立 handle）
  //
  Status = gBS->InstallProtocolInterface (
                  &mMarkerHandle,
                  (EFI_GUID *)&mKlimtGopMarkerGuid,
                  EFI_NATIVE_INTERFACE,
                  &mKlimtGopMarker
                  );
  KlimtDiag (EFI_ERROR (Status) ? 0x00FF0000 : 0x00FFFFFF, "MARKER INSTALL %r", Status);

  KlimtFlushFrame ();
  mFlushCount++;
  mDirty = FALSE;

  DEBUG ((DEBUG_INFO, "KlimtGopDxe: GOP installed on handle %p\n", mGopHandle));

  return EFI_SUCCESS;
}
