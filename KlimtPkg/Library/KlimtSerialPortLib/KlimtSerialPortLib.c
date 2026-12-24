/* SPDX-License-Identifier: GPL-2.0-only AND BSD-2-Clause-Patent */ /* Copyright (c) 2026 Ko_KO_CHICKEN */ /* Copyright (c) 2006 - 2018, Intel Corporation. All rights reserved. */ /** @file
  KlimtSerialPortLib.c — klimt / MT6991 UART0 的最小 SerialPortLib

  為什麼不用 MdeModulePkg 的 BaseSerialPortLib16550:

  1. 它的 .inf 無條件宣告依賴 PciLib 與 PlatformHookLib(為了支援 PCI
     介面卡上的 UART)。PciLib 又拖出 PciExpressLib,而 ArmVirtPkg 指定
     的 BaseCachingPciExpressLib 不支援 DXE_CORE / UEFI_APPLICATION 等
     模組型別 —— 於是每個模組型別都要補一輪覆寫。我們一個都用不到。

  2. 它在 SerialPortInitialize() 會重寫 LCR/DLL/DLM 去設 baud。
     LK 很可能把這顆 UART 設在 MTK 的 highspeed 模式(26 MHz 除不出
     乾淨的 921600),被改掉反而可能不通。

  這一版只依賴 IoLib,而且**完全不碰任何設定**:只 poll LSR 然後寫 THR。
  沿用 LK 交接時的狀態。同樣的邏輯已經在 M0 payload 上於實機驗證過。

  暫存器佈局(來源見 Klimt.h):
    base    0x16000000        DTS serial@16000000 / iomem
    stride  4                 iomem 視窗 0x20 = 8 個暫存器 × 4 bytes
    時脈    26 MHz            kernel log base_baud 1625000 × 16

  接收端注意:因為我們不設 baud,實際速率是 LK 留下的值。
  先試 921600(MTK 慣例),再試 115200 / 460800 / 230400。

  v1.1（2026-10-04 全模組審查，以樹內版 ea5128890ccf7748 為基底）：
    S1 SerialPortWrite 等 THRE 原本沒有上限——UART 時脈被關或卡住時，任何 DEBUG() 都會讓整個韌體停住。
       改為最多輪詢 KUART_SPIN_MAX 次；逾時即標記 mUartDead，之後的輸出直接丟棄；回傳實際送出的位元組數。
    S2 SerialPortSetAttributes 遇到 0（＝用預設）時填回標稱值（921600／FIFO 16／1 s／無同位／8／1），
       只是回報，不動硬體（理由同上：不重設 LK 的 baud）。
**/

#include <Base.h>
#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/SerialPortLib.h>
#include <Protocol/SerialIo.h>

#include <Klimt.h>

//
// 16550 暫存器,已套用 stride
//
#define R_THR  (KLIMT_UART0_BASE + 0x00 * KLIMT_UART0_REG_STRIDE)  // 寫:傳送
#define R_RBR  (KLIMT_UART0_BASE + 0x00 * KLIMT_UART0_REG_STRIDE)  // 讀:接收
#define R_LSR  (KLIMT_UART0_BASE + 0x05 * KLIMT_UART0_REG_STRIDE)  // 線路狀態
#define R_MSR  (KLIMT_UART0_BASE + 0x06 * KLIMT_UART0_REG_STRIDE)  // 數據機狀態

#define LSR_DR    BIT0   // 收到資料
#define LSR_THRE  BIT5   // 傳送保持暫存器已空
#define LSR_TEMT  BIT6   // 傳送器完全空

#define KUART_SPIN_MAX  2000000U   // v1.1：數十～數百 ms，遠大於 FIFO 排空時間

STATIC BOOLEAN  mUartDead = FALSE;   // v1.1：THRE 等不到過一次，之後就丟棄輸出

#define MSR_CTS   BIT4
#define MSR_DSR   BIT5
#define MSR_RI    BIT6
#define MSR_DCD   BIT7

/**
  初始化序列埠。

  刻意什麼都不做 —— LK 已經把 UART0 設定好並 mux 好腳位
  (UTXD0 = GPIO160 mode 1、URXD0 = GPIO161 mode 1,且 Linux 從未更動)。
  在這裡重設 baud 反而有把它弄壞的風險。

  @retval RETURN_SUCCESS  永遠成功。
**/
RETURN_STATUS
EFIAPI
SerialPortInitialize (
  VOID
  )
{
  //
  // 【已停用 —— 移到 KlimtWdtDxe 了】
  //
  // 這裡原本會停用 MTK 看門狗。問題是本函式由 BaseDebugLibSerialPort 的
  // 建構子呼叫,而 PrePi.c 的 ProcessLibraryConstructorList()(第 60 行)
  // 在 MemoryPeim 之前就會跑到它 —— 於是 PrePi 內所有放在第 60 行之後的
  // 探針全部失效:不管探針有沒有執行到,手機都會卡住。
  // 實際上就因此讓兩輪測試的結論站不住腳。
  //
  // 停用看門狗改由 KlimtPkg/Drivers/KlimtWdtDxe 負責。放在 DXE 驅動裡,
  // 「卡住不重啟」才會等價於「DXE Core 已啟動並派發了該驅動」。
  //
  //MmioWrite32 (KLIMT_WDT_BASE + KLIMT_WDT_MODE_OFFSET,    KLIMT_WDT_MODE_KEY);
  //MmioWrite32 (KLIMT_WDT_BASE + KLIMT_WDT_RESTART_OFFSET, KLIMT_WDT_RESTART_KEY);
  //MmioWrite32 (KLIMT_WDT_BASE + KLIMT_WDT_MODE_OFFSET,    KLIMT_WDT_MODE_KEY);

  //
  // UART 本身不動 —— LK 已經設好,重設 baud 有把它弄壞的風險。
  //
  return RETURN_SUCCESS;
}

/**
  把資料寫到序列埠。

  @param[in] Buffer          要送出的位元組。
  @param[in] NumberOfBytes   位元組數。

  @return  實際送出的位元組數。
**/
UINTN
EFIAPI
SerialPortWrite (
  IN UINT8  *Buffer,
  IN UINTN  NumberOfBytes
  )
{
  UINTN  Index;
  UINTN  Spin;

  if (Buffer == NULL) {
    return 0;
  }

  for (Index = 0; Index < NumberOfBytes; Index++) {
    if (mUartDead) {
      break;                                        // v1.1 S1：UART 已判定不動 → 丟棄
    }

    // 等到傳送保持暫存器空出來（v1.1：有上限）
    for (Spin = 0; (MmioRead32 (R_LSR) & LSR_THRE) == 0; Spin++) {
      if (Spin >= KUART_SPIN_MAX) {
        mUartDead = TRUE;
        return Index;
      }

      CpuPause ();
    }

    MmioWrite32 (R_THR, Buffer[Index]);
  }

  return Index;
}

/**
  從序列埠讀資料。會等到讀滿為止。

  @param[out] Buffer         接收緩衝區。
  @param[in]  NumberOfBytes  要讀的位元組數。

  @return  實際讀到的位元組數。
**/
UINTN
EFIAPI
SerialPortRead (
  OUT UINT8  *Buffer,
  IN  UINTN  NumberOfBytes
  )
{
  UINTN  Index;

  if (Buffer == NULL) {
    return 0;
  }

  for (Index = 0; Index < NumberOfBytes; Index++) {
    while ((MmioRead32 (R_LSR) & LSR_DR) == 0) {
      CpuPause ();
    }

    Buffer[Index] = (UINT8)MmioRead32 (R_RBR);
  }

  return NumberOfBytes;
}

/**
  查詢是否有資料可讀。

  @retval TRUE   有資料。
  @retval FALSE  沒有。
**/
BOOLEAN
EFIAPI
SerialPortPoll (
  VOID
  )
{
  return (BOOLEAN)((MmioRead32 (R_LSR) & LSR_DR) != 0);
}

/**
  設定控制位元。這裡不支援任何控制線操作。

  @param[in] Control  要設定的控制位元。

  @retval RETURN_UNSUPPORTED  一律回報不支援。
**/
RETURN_STATUS
EFIAPI
SerialPortSetControl (
  IN UINT32  Control
  )
{
  return RETURN_UNSUPPORTED;
}

/**
  讀取控制位元的目前狀態。

  @param[out] Control  回填目前狀態。

  @retval RETURN_SUCCESS            成功。
  @retval RETURN_INVALID_PARAMETER  Control 為 NULL。
**/
RETURN_STATUS
EFIAPI
SerialPortGetControl (
  OUT UINT32  *Control
  )
{
  UINT32  Lsr;
  UINT32  Msr;

  if (Control == NULL) {
    return RETURN_INVALID_PARAMETER;
  }

  *Control = 0;

  Lsr = MmioRead32 (R_LSR);
  Msr = MmioRead32 (R_MSR);

  if ((Lsr & LSR_DR) == 0) {
    *Control |= EFI_SERIAL_INPUT_BUFFER_EMPTY;
  }

  if ((Lsr & LSR_TEMT) != 0) {
    *Control |= EFI_SERIAL_OUTPUT_BUFFER_EMPTY;
  }

  if ((Msr & MSR_CTS) != 0) {
    *Control |= EFI_SERIAL_CLEAR_TO_SEND;
  }

  if ((Msr & MSR_DSR) != 0) {
    *Control |= EFI_SERIAL_DATA_SET_READY;
  }

  if ((Msr & MSR_RI) != 0) {
    *Control |= EFI_SERIAL_RING_INDICATE;
  }

  if ((Msr & MSR_DCD) != 0) {
    *Control |= EFI_SERIAL_CARRIER_DETECT;
  }

  return RETURN_SUCCESS;
}

/**
  設定 baud rate 等屬性。

  刻意不實作 —— 見檔頭說明,重設 baud 有把 LK 的設定弄壞的風險。
  回填呼叫端傳進來的值並回報成功,讓上層不會因此中止。

  @retval RETURN_SUCCESS  永遠成功(但實際上什麼都沒改)。
**/
RETURN_STATUS
EFIAPI
SerialPortSetAttributes (
  IN OUT UINT64              *BaudRate,
  IN OUT UINT32              *ReceiveFifoDepth,
  IN OUT UINT32              *Timeout,
  IN OUT EFI_PARITY_TYPE     *Parity,
  IN OUT UINT8               *DataBits,
  IN OUT EFI_STOP_BITS_TYPE  *StopBits
  )
{
  //
  // v1.1 S2：0／Default 代表「用預設」——填回標稱值給上層（只是回報，硬體不動）。
  //
  if ((BaudRate != NULL) && (*BaudRate == 0)) {
    *BaudRate = 921600;
  }

  if ((ReceiveFifoDepth != NULL) && (*ReceiveFifoDepth == 0)) {
    *ReceiveFifoDepth = 16;
  }

  if ((Timeout != NULL) && (*Timeout == 0)) {
    *Timeout = 1000000;
  }

  if ((Parity != NULL) && (*Parity == DefaultParity)) {
    *Parity = NoParity;
  }

  if ((DataBits != NULL) && (*DataBits == 0)) {
    *DataBits = 8;
  }

  if ((StopBits != NULL) && (*StopBits == DefaultStopBits)) {
    *StopBits = OneStopBit;
  }

  return RETURN_SUCCESS;
}
