#pragma once
#define CFG_TUSB_MCU OPT_MCU_STM32H7
#define CFG_TUSB_OS OPT_OS_NONE
#define CFG_TUSB_RHPORT1_MODE (OPT_MODE_HOST | OPT_MODE_FULL_SPEED)
#define CFG_TUH_ENABLED 1
#define CFG_TUH_MSC 1
#define CFG_TUH_DEVICE_MAX 1
#define CFG_TUH_HUB 0
/* OTG_HS internal DMA bypasses the 0.20.0 slave-mode OUT FIFO loop.
 * The GIGA test uses AXI SRAM for host buffers with the M7 D-cache off.
 */
#define CFG_TUH_DWC2_DMA_ENABLE 1
#define CFG_TUH_MEM_ALIGN TU_ATTR_ALIGNED(32)
#define CFG_TUH_ENUMERATION_BUFSIZE 512
