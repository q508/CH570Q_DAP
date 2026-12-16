#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* CH570Q unified SWD probe: one image, two roles selected at boot.
 *   USB host present -> RF Host (USB CMSIS-DAP <-> 2.4G)
 *   no USB host      -> RF Target (2.4G <-> SWD on PA2/PA3)
 * No UART, no JTAG, no DFU, no USB CDC, no WebUSB, no SPI-SWD. */

#define CPU_CLOCK 100000000U
#define FREQ_SYS  CPU_CLOCK
#define STACK_SIZE 2048U

#define BSP_HSE_CAP           HSECap_18p
#define BSP_HAS_TARGET_POWER  0
#define BSP_HAS_TARGET_RESET  0
#define BSP_HAS_LED2          0
#define BSP_LED_PULSE_MS      30U

/* Unified feature profile (kept for modules that still test these macros). */
#define APP_HAS_USB       1
#define APP_HAS_DAP       1
#define APP_HAS_RF        1
#define APP_HAS_RF_DAP    1
#define APP_HAS_RF_USB    1
#define APP_HAS_RF_UART   0
#define APP_HAS_UART      0
#define USB_HAS_DAP       1
#define USB_HAS_CDC       0
#define USB_DFU_ENABLE    0

/* Role constants are also the wire role values in rf_control_protocol.h. */
#define RF_ROLE_LOCAL     0
#define RF_ROLE_HOST      1
#define RF_ROLE_TARGET    2

#define USB_VID           0x1209U
#define USB_PID           0x572DU
#define USB_MAX_POWER_MA  100U

/* UART module is not built; values only satisfy dormant header macros. */
#define UART_RX_SIZE      64U
#define UART_TX_SIZE      64U
#define UART_CDC_IN_PACKET_LIMIT 64U

#define MODE_LOCAL_SECTION(name) ".bss." name
#define MODE_RF_SECTION(name)    ".bss." name

/* RF protocol parameters. */
#define RF_DEFAULT_CHANNEL      36U
#define RF_PAIR_ACCESS_ADDRESS  0x71764129U
#define RF_DMA_SIZE             264U
#define RF_USB_QUEUE_SIZE       512U
#define RF_USB_RX_QUEUE_SIZE    512U
#define RF_TX_POWER_CODE        0x12U
#define RF_REPLY_BURST          2U
#define RF_USB_DATA_SIZE        229U
#define RF_USB_IDLE_MS          1U
#define RF_USB_TIMEOUT_MS       3U

/* Both roles use dedicated TX DMA. Host keeps its prefill optimization. */
#define RF_DMA_SHARED_TX        0
#define RF_TX_PREFILL           1
#define RF_PREFILL_EXTEND       1
#define RF_HOST_FRAME_LIMIT     RF_USB_DATA_SIZE

/* Placement: polling and radio submission run from SRAM for timing. */
#define RF_POLL_RAM             1
#define RF_UART_RADIO_TX_RAM    1
#define RF_SPACE_RAM            0
#define RF_RETRY_DELAY_US       0U
#define RF_USB_TX_WAIT_US       60U

#endif
