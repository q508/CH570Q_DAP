/* CH570Q single-image wireless/wired CMSIS-DAP probe.
 *   USB host + RF Target found within 2.5 s -> RF Host
 *   USB host but no RF Target              -> Local wired SWD DAP
 *   no USB host (standalone power)         -> RF Target */
#include "ch572/ch572.h"
#include "ch572/watchdog.h"
#include "app_config.h"
#include "bsp/board.h"
#include "dap/dap_config.h"
#include "dap/swj.h"
#include "dap/dap.h"
#include "rf/rf_bridge.h"
#include "rf/rf_dap.h"
#include "usb/usb_device.h"

/* Long enough for a PC to reset/enumerate after the device attaches. */
#define BOOT_USB_PROBE_MS    2000U
/* Give a powered RF Target time to start advertising (it also probes USB
 * for 2 s before entering RF Target), then fall back to wired Local mode. */
#define HOST_PAIR_WINDOW_MS  2500U

int main(void) {
    WDOG_Feed();

    BSP_UsbDisconnect();
    BSP_Init();
    SWJ_Init();
    DAP_Setup();
    USB_Init(); /* attach; detached below when no USB host is present */
    WDOG_Feed();

    uint32_t start = BSP_ms;
    while (!USB_hostPresent && (uint32_t)(BSP_ms - start) < BOOT_USB_PROBE_MS) {
        WDOG_Feed();
    }

    bool host = USB_hostPresent != 0;
    if (!host) {
        BSP_UsbDisconnect(); /* standalone: release PA0/PA1 and USB SIE */
    }

    BSP_workMode  = host ? RF_ROLE_HOST : RF_ROLE_TARGET;
    BSP_workReady = 0;
    WDOG_Feed();

    bool     rfReady = RF_BridgeStart(BSP_workMode);
    bool     local   = false;
    bool     paired  = false;
    uint32_t hostAt  = BSP_ms;

    BSP_workReady = rfReady;
    RF_DapReset();
    if (rfReady) {
        RF_BridgeDiscover(BSP_DiscoveryNonce());
    }
    if (host) {
        PFIC_SetPendingIRQ(USB_IRQn); /* let USB owner see role/state */
    }
    WDOG_Feed();

    while (1) {
        WDOG_Feed();
        BSP_Poll();

        if (host && !local) {
            if (rfReady && !RF_BridgeDiscovering()) {
                RF_BridgeDiscover(BSP_DiscoveryNonce());
            }
            if (!BSP_stopRequested) {
                RF_BridgePoll();
                RF_DapHostPoll(false);
#if RF_TX_PREFILL
                RF_BridgePrefill();
#endif
            }
            if (RF_BridgePaired()) {
                paired = true;
            }
            if (!paired && (uint32_t)(BSP_ms - hostAt) >= HOST_PAIR_WINDOW_MS) {
                /* No wireless Target: become a normal wired CMSIS-DAP probe. */
                RF_BridgeStop();
                BSP_workMode  = RF_ROLE_LOCAL;
                BSP_workReady = 1;
                local         = true;
                RF_DapReset();
                PFIC_SetPendingIRQ(USB_IRQn);
            }
        } else if (host) {
            USB_Poll();
        } else {
            if (!BSP_stopRequested) {
                RF_BridgePoll();
                RF_DapTargetPoll(false);
            }
        }
    }
}
