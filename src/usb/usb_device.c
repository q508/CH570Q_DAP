/* Minimal USB FS composite device: CMSIS-DAP v2 Bulk + CMSIS-DAP v1 HID.
 * Host-only role: DAP commands are forwarded over RF by rf_dap_host.c.
 * No CDC, DFU, WebUSB or suspend/sleep support. */
#include "ch572/ch572.h"
#include "ch572/attributes.h"
#include "usb/usb_device.h"
#include "usb/usb_descriptors.h"
#include "bsp/board.h"
#include "dap/dap_config.h"
#include "dap/dap.h"
#include "dap/dap_queue.h"
#include "rf/rf_bridge.h"
#include "rf/rf_dap.h"
#include "runtime.h"
#include <string.h>

volatile uint8_t USB_configured;
volatile uint8_t USB_hostPresent;

#define EP0_STORAGE_SIZE 64U

static uint8_t USB_ep0[EP0_STORAGE_SIZE] __ALIGNED(EP0_STORAGE_SIZE);
static uint8_t USB_ep1[128] __ALIGNED(128) __SECTION(MODE_LOCAL_SECTION("ep1"));

static struct {
    uint32_t         held_at, hid_held_at;
    volatile uint8_t in_busy, executing, held_length, hid_held_length;
    uint8_t          held_next, hid_idle, hid_control;
} DAP_transport __SECTION(MODE_LOCAL_SECTION("dap_transport"));

static volatile uint8_t USB_haltedIn, USB_haltedOut;
static uint8_t          USB_pendingAddress = 0xFF;
static uint8_t          USB_smallReply[8] __ALIGNED(4);

enum ep0_phase {
    EP0_IDLE,
    EP0_DATA_IN,
    EP0_STATUS_OUT,
    EP0_STATUS_IN,
    EP0_HID_REPORT_OUT
};
static enum ep0_phase  USB_controlPhase;
static const uint8_t  *USB_controlData;
static uint16_t        USB_controlRemaining;
static uint8_t         USB_controlZlp;

static void USB_StopIsr(void) {
    R8_UEP1_CTRL |= UEP_R_RES_NAK | UEP_T_RES_NAK;
    R8_UEP2_CTRL |= UEP_R_RES_NAK | UEP_T_RES_NAK;
    R8_UEP3_CTRL |= UEP_T_RES_NAK;
    RF_DapAbort(0);
}

static void USB_HidCancelControl(void) {
    if (DAP_transport.hid_control) {
        DAP_transport.hid_control     = 0;
        DAP_transport.hid_held_length = 0;
    }
}

static void USB_Ep0Stall(void) {
    USB_HidCancelControl();
    USB_controlPhase = EP0_IDLE;
    R8_UEP0_CTRL     = RB_UEP_T_TOG | RB_UEP_R_TOG | UEP_T_RES_STALL | UEP_R_RES_STALL;
}

static void USB_Ep0Status(void) {
    USB_controlPhase = EP0_STATUS_IN;
    R8_UEP0_T_LEN    = 0;
    R8_UEP0_CTRL     = RB_UEP_T_TOG | RB_UEP_R_TOG | UEP_T_RES_ACK | UEP_R_RES_NAK;
}

static void USB_Ep0Next(void) {
    unsigned n =
        USB_controlRemaining > USB_FS_PACKET_SIZE ? USB_FS_PACKET_SIZE : USB_controlRemaining;
    if (n) {
        memcpy(USB_ep0, USB_controlData, n);
    }
    USB_controlData      += n;
    USB_controlRemaining -= n;
    R8_UEP0_T_LEN         = n;
    R8_UEP0_CTRL =
        (R8_UEP0_CTRL & ~(MASK_UEP_T_RES | MASK_UEP_R_RES)) | UEP_T_RES_ACK | UEP_R_RES_NAK;
}

static void USB_Ep0Read(const uint8_t *p, uint16_t n, uint16_t requested) {
    if (!requested) {
        USB_controlPhase = EP0_STATUS_OUT;
        R8_UEP0_CTRL     = RB_UEP_R_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK;
        return;
    }
    USB_controlZlp       = (n < requested && !(n & 63));
    USB_controlData      = p;
    USB_controlRemaining = n > requested ? requested : n;
    USB_controlPhase     = EP0_DATA_IN;
    USB_Ep0Next();
}

static volatile uint8_t *USB_EndpointControl(uint8_t address) {
    switch (address) {
        case DAP_BULK_OUT_EP:
            return &R8_UEP2_CTRL;
        case DAP_BULK_IN_EP:
            return &R8_UEP3_CTRL;
        case DAP_HID_OUT_EP:
        case DAP_HID_IN_EP:
            return &R8_UEP1_CTRL;
        default:
            return 0;
    }
}

static __NO_INLINE void USB_ResetEndpoints(void) {
    USB_haltedIn = USB_haltedOut = 0;
    R8_UEP2_CTRL  = UEP_R_RES_NAK | UEP_T_RES_NAK;
    R8_UEP1_CTRL  = UEP_R_RES_NAK | UEP_T_RES_NAK;
    R8_UEP3_CTRL  = UEP_R_RES_NAK | UEP_T_RES_NAK;
    R8_UEP2_T_LEN = R8_UEP1_T_LEN = R8_UEP3_T_LEN = 0;
    memset(&DAP_transport, 0, sizeof(DAP_transport));
    memset(USB_ep1 + USB_HID_REPORT_SIZE, 0, USB_HID_REPORT_SIZE);
}

static __NO_INLINE void DAP_Receive(uint8_t source, uint8_t n) {
    volatile uint8_t *ctrl = source == DAP_SOURCE_HID ? &R8_UEP1_CTRL : &R8_UEP2_CTRL;
    uint8_t          *packet =
        source == DAP_SOURCE_HID ? USB_ep1 : DAP_queue.data[DAP_queue.bulk_rx];
    if (!USB_configured || BSP_stopRequested || !BSP_workReady) {
        *ctrl = (*ctrl & ~MASK_UEP_R_RES) | UEP_R_RES_NAK;
        return;
    }
    if (n > DAP_PACKET_SIZE || (source == DAP_SOURCE_HID && n != USB_HID_REPORT_SIZE)) {
        USB_StopIsr();
    } else if (n && packet[0] == ID_DAP_TransferAbort) {
        if (BSP_workMode == RF_ROLE_HOST) {
            RF_DapAbort(source);
        } else if (DAP_transport.executing == source) {
            DAP_transferAbort = 1;
        }
    } else if (n && ((source == DAP_SOURCE_HID ? DAP_transport.held_length
                                                 : DAP_transport.hid_held_length) ||
                     !(source == DAP_SOURCE_HID
                           ? DAP_QueuePushSource(&DAP_queue, packet, n, BSP_ms, source)
                           : DAP_QueueAcceptSource(&DAP_queue, n, BSP_ms, DAP_SOURCE_BULK)))) {
        if (!DAP_transport.held_length && !DAP_transport.hid_held_length) {
            DAP_transport.held_next = source;
        }
        if (source == DAP_SOURCE_HID) {
            DAP_transport.hid_held_at     = BSP_ms;
            DAP_transport.hid_held_length = n;
        } else {
            DAP_transport.held_at     = BSP_ms;
            DAP_transport.held_length = n;
        }
    }
    if (source == DAP_SOURCE_BULK) {
        R16_UEP2_DMA = (uint16_t)(uintptr_t)DAP_queue.data[DAP_queue.bulk_rx];
    }
    if (BSP_stopRequested ||
        (source == DAP_SOURCE_HID ? DAP_transport.hid_held_length : DAP_transport.held_length)) {
        *ctrl = (*ctrl & ~MASK_UEP_R_RES) | UEP_R_RES_NAK;
    }
}

static __NO_INLINE void USB_Ep0Setup(void) {
    USB_HidCancelControl();

    uint8_t  type = USB_ep0[USB_SETUP_TYPE_OFFSET], req = USB_ep0[USB_SETUP_REQUEST_OFFSET];
    uint16_t value = (uint16_t)USB_ep0[USB_SETUP_VALUE_OFFSET] |
                     ((uint16_t)USB_ep0[USB_SETUP_VALUE_OFFSET + 1] << 8),
             index = (uint16_t)USB_ep0[USB_SETUP_INDEX_OFFSET] |
                     ((uint16_t)USB_ep0[USB_SETUP_INDEX_OFFSET + 1] << 8),
             length = (uint16_t)USB_ep0[USB_SETUP_LENGTH_OFFSET] |
                      ((uint16_t)USB_ep0[USB_SETUP_LENGTH_OFFSET + 1] << 8);
    USB_pendingAddress = 0xFF;
    USB_controlPhase   = EP0_IDLE;
    USB_controlZlp     = 0;
    R8_UEP0_CTRL       = RB_UEP_T_TOG | RB_UEP_R_TOG | UEP_T_RES_NAK | UEP_R_RES_NAK;

    if (type == USB_RT_IN_STANDARD_DEVICE && req == USB_REQ_GET_DESCRIPTOR) {
        uint16_t       n = 0;
        const uint8_t *p = USB_Descriptor(value >> 8, value & 255, index, &n);
        if (p) {
            USB_Ep0Read(p, n, length);
            return;
        }
    } else if (type == USB_RT_IN_STANDARD_INTERFACE && req == USB_REQ_GET_DESCRIPTOR) {
        uint16_t       n = 0;
        const uint8_t *p = USB_HidDescriptor(value >> 8, value & 255, index, &n);
        if (p) {
            USB_Ep0Read(p, n, length);
            return;
        }
    } else if ((type == USB_RT_IN_VENDOR_DEVICE || type == USB_RT_IN_VENDOR_INTERFACE) &&
               req == USB_OS_VENDOR_CODE &&
               ((index == USB_MS_OS10_COMPAT_INDEX && type == USB_RT_IN_VENDOR_DEVICE &&
                 value == 0) ||
                (index == USB_MS_OS10_PROPERTIES_INDEX && type == USB_RT_IN_VENDOR_INTERFACE &&
                 value < USB_INTERFACE_COUNT) ||
                (index == USB_MS_OS20_SET_INDEX && type == USB_RT_IN_VENDOR_DEVICE &&
                 value == 0))) {
        uint16_t       n = 0;
        const uint8_t *p = USB_OsDescriptor(index, value, &n);
        if (p) {
            USB_Ep0Read(p, n, length);
            return;
        }
    } else if (type == USB_RT_OUT_STANDARD_DEVICE && req == USB_REQ_SET_ADDRESS &&
               value < USB_ADDRESS_LIMIT && !index && !length && !USB_configured) {
        USB_pendingAddress = (uint8_t)value;
        USB_Ep0Status();
        return;
    } else if (type == USB_RT_OUT_STANDARD_DEVICE && req == USB_REQ_SET_CONFIGURATION &&
               value <= USB_CONFIG_DEFAULT && !index && !length) {
        USB_StopIsr();
        USB_ResetEndpoints();
        USB_configured = (uint8_t)value;
        USB_Ep0Status();
        return;
    } else if (type == USB_RT_IN_STANDARD_DEVICE && req == USB_REQ_GET_CONFIGURATION && !value &&
               !index && length == 1) {
        USB_smallReply[0] = USB_configured;
        USB_Ep0Read(USB_smallReply, 1, length);
        return;
    } else if (type == USB_RT_IN_STANDARD_INTERFACE && req == USB_REQ_GET_INTERFACE && !value &&
               index < USB_INTERFACE_COUNT && length == 1 && USB_configured) {
        USB_smallReply[0] = 0;
        USB_Ep0Read(USB_smallReply, 1, length);
        return;
    } else if (type == USB_RT_OUT_STANDARD_INTERFACE && req == USB_REQ_SET_INTERFACE && !value &&
               index < USB_INTERFACE_COUNT && !length && USB_configured) {
        USB_Ep0Status();
        return;
    } else if (req == USB_REQ_GET_STATUS && !value && length == USB_STATUS_SIZE) {
        USB_smallReply[0] = USB_smallReply[1] = 0;
        if ((type == USB_RT_IN_STANDARD_DEVICE && index == 0) ||
            (type == USB_RT_IN_STANDARD_INTERFACE && USB_configured &&
             index < USB_INTERFACE_COUNT)) {
            USB_Ep0Read(USB_smallReply, 2, length);
            return;
        }
        if (type == USB_RT_IN_STANDARD_ENDPOINT && !(index & USB_EP_INDEX_RESERVED_MASK)) {
            if (index == 0 || index == USB_EP_IN) {
                USB_Ep0Read(USB_smallReply, 2, length);
                return;
            }
            if (USB_configured && USB_EndpointControl((uint8_t)index)) {
                USB_smallReply[0] = !!((index & USB_EP_IN ? USB_haltedIn : USB_haltedOut) &
                                       (1U << (index & USB_EP_NUMBER_MASK)));
                USB_Ep0Read(USB_smallReply, 2, length);
                return;
            }
        }
    } else if (type == USB_RT_OUT_STANDARD_ENDPOINT &&
               (req == USB_REQ_CLEAR_FEATURE || req == USB_REQ_SET_FEATURE) && !value && !length &&
               USB_configured && !(index & USB_EP_INDEX_RESERVED_MASK)) {
        volatile uint8_t *ctrl = USB_EndpointControl((uint8_t)index);
        if (ctrl) {
            uint8_t bit = 1U << (index & USB_EP_NUMBER_MASK);

            if (index & USB_EP_IN) {
                if (req == USB_REQ_SET_FEATURE) {
                    USB_haltedIn |= bit;
                    *ctrl         = (*ctrl & ~MASK_UEP_T_RES) | UEP_T_RES_STALL;
                } else {
                    USB_haltedIn &= ~bit;
                    *ctrl         = (*ctrl & ~(MASK_UEP_T_RES | RB_UEP_T_TOG)) | UEP_T_RES_NAK;
                    if (index == DAP_BULK_IN_EP || index == DAP_HID_IN_EP) {
                        uint8_t source = index == DAP_BULK_IN_EP ? DAP_SOURCE_BULK : DAP_SOURCE_HID;
                        DAP_QueueRetrySource(&DAP_queue, source);
                        DAP_transport.in_busy &= ~(1U << source);
                    }
                }
            } else {
                if (req == USB_REQ_SET_FEATURE) {
                    USB_haltedOut |= bit;
                    *ctrl          = (*ctrl & ~MASK_UEP_R_RES) | UEP_R_RES_STALL;
                } else {
                    USB_haltedOut &= ~bit;
                    *ctrl          = (*ctrl & ~(MASK_UEP_R_RES | RB_UEP_R_TOG)) | UEP_R_RES_NAK;
                }
            }
            USB_Ep0Status();
            return;
        }
    }

    if (index == DAP_HID_IF && USB_configured) {
        if (type == USB_RT_IN_CLASS_INTERFACE && req == USB_HID_GET_REPORT &&
            value == USB_HID_REPORT_INPUT && length) {
            USB_Ep0Read(USB_ep1 + USB_HID_REPORT_SIZE, USB_HID_REPORT_SIZE, length);
            return;
        }
        if (type == USB_RT_OUT_CLASS_INTERFACE && req == USB_HID_SET_REPORT &&
            value == USB_HID_REPORT_OUTPUT && length == USB_HID_REPORT_SIZE &&
            !DAP_transport.hid_held_length && !BSP_stopRequested && BSP_workReady) {
            DAP_transport.hid_control = 1;
            R8_UEP1_CTRL              = (R8_UEP1_CTRL & ~MASK_UEP_R_RES) | UEP_R_RES_NAK;
            USB_controlPhase          = EP0_HID_REPORT_OUT;
            R8_UEP0_CTRL              = RB_UEP_R_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK;
            return;
        }
        if (type == USB_RT_IN_CLASS_INTERFACE && req == USB_HID_GET_IDLE && !value && length == 1) {
            USB_smallReply[0] = DAP_transport.hid_idle;
            USB_Ep0Read(USB_smallReply, 1, length);
            return;
        }
        if (type == USB_RT_OUT_CLASS_INTERFACE && req == USB_HID_SET_IDLE && !(value & 255) &&
            !length) {
            DAP_transport.hid_idle = value >> 8;
            USB_Ep0Status();
            return;
        }
        if (type == USB_RT_IN_CLASS_INTERFACE && req == USB_HID_GET_PROTOCOL && !value &&
            length == 1) {
            USB_smallReply[0] = USB_HID_PROTOCOL_REPORT;
            USB_Ep0Read(USB_smallReply, 1, length);
            return;
        }
        if (type == USB_RT_OUT_CLASS_INTERFACE && req == USB_HID_SET_PROTOCOL &&
            value == USB_HID_PROTOCOL_REPORT && !length) {
            USB_Ep0Status();
            return;
        }
    }
    USB_Ep0Stall();
}

static __NO_INLINE void USB_Ep0In(bool setupPending) {
    if (USB_controlPhase == EP0_DATA_IN) {
        if (setupPending) {
            USB_controlPhase = EP0_IDLE;
            return;
        }
        R8_UEP0_CTRL ^= RB_UEP_T_TOG;
        if (USB_controlRemaining) {
            USB_Ep0Next();
        } else if (USB_controlZlp) {
            USB_controlZlp = 0;
            USB_Ep0Next();
        } else {
            USB_controlPhase = EP0_STATUS_OUT;
            R8_UEP0_CTRL     = RB_UEP_R_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK;
        }
    } else if (USB_controlPhase == EP0_STATUS_IN) {
        if (!setupPending && DAP_transport.hid_control == 2) {
            DAP_transport.hid_control = 0;
            DAP_Receive(DAP_SOURCE_HID, USB_HID_REPORT_SIZE);
        }
        if (USB_pendingAddress != 0xFF) {
            R8_USB_DEV_AD = USB_pendingAddress;
            USB_pendingAddress = 0xFF;
        }
        USB_controlPhase = EP0_IDLE;
        R8_UEP0_CTRL     = UEP_R_RES_ACK | UEP_T_RES_NAK;
    }
}

static __NO_INLINE void USB_Ep0Out(void) {
    if (USB_controlPhase == EP0_HID_REPORT_OUT) {
        if (R8_USB_RX_LEN != USB_HID_REPORT_SIZE || BSP_stopRequested) {
            USB_Ep0Stall();
            return;
        }
        runtime_word_t       *dst = (runtime_word_t *)USB_ep1;
        const runtime_word_t *src = (const runtime_word_t *)USB_ep0;
        for (unsigned i = 0; i < 16; ++i) {
            dst[i] = src[i];
        }
        __asm__ volatile("" ::: "memory");
        DAP_transport.hid_control = 2;
        USB_Ep0Status();
        return;
    }
    if (USB_controlPhase == EP0_STATUS_OUT && R8_USB_RX_LEN == 0) {
        USB_controlPhase = EP0_IDLE;
        R8_UEP0_CTRL     = UEP_R_RES_ACK | UEP_T_RES_NAK;
    } else {
        USB_Ep0Stall();
    }
}

/* Release/retire DAP endpoint grants before an RF generation change. */
bool RF_BridgeTransportReset(void) {
    if (BSP_workMode != RF_ROLE_HOST) {
        return true;
    }
    R8_UEP1_CTRL |= UEP_R_RES_NAK | UEP_T_RES_NAK;
    R8_UEP2_CTRL |= UEP_R_RES_NAK;
    R8_UEP3_CTRL |= UEP_T_RES_NAK;

    uint32_t snapshot = R32_USB_STATUS;
    bool     ready    = USB_controlPhase == EP0_IDLE &&
                 (snapshot & ((uint32_t)RB_UMS_SIE_FREE << 8)) &&
                 !((snapshot >> 16) & (RB_UIF_TRANSFER | RB_UIF_BUS_RST | RB_UIF_SUSPEND));
    ready = ready && !RF_dapReceiving;
    if (ready) {
        RF_DapReset();
        memset(&DAP_transport, 0, sizeof(DAP_transport));
        R8_UEP1_T_LEN = R8_UEP3_T_LEN = 0;
        R16_UEP2_DMA                  = (uint16_t)(uintptr_t)DAP_queue.data[DAP_queue.bulk_rx];
        R16_UEP3_DMA                  = (uint16_t)(uintptr_t)DAP_queue.data[DAP_queue.spare];
    }
    return ready;
}

static __NO_INLINE void DAP_Complete(uint8_t source) {
    volatile uint8_t *ctrl = source == DAP_SOURCE_HID ? &R8_UEP1_CTRL : &R8_UEP3_CTRL;
    *ctrl                  = (*ctrl & ~MASK_UEP_T_RES) | UEP_T_RES_NAK;
    if (DAP_transport.in_busy & (1U << source)) {
        *ctrl ^= RB_UEP_T_TOG;
        DAP_QueueRetireSource(&DAP_queue, source);
        DAP_transport.in_busy &= ~(1U << source);
    }
}

static __NO_INLINE void DAP_HeldPoll(void) {
    uint8_t source = DAP_transport.held_next == DAP_SOURCE_HID ? DAP_SOURCE_HID : DAP_SOURCE_BULK;

    for (unsigned i = 0; i < 2; ++i) {
        volatile uint8_t *n =
            source == DAP_SOURCE_HID ? &DAP_transport.hid_held_length : &DAP_transport.held_length;
        uint32_t time =
            source == DAP_SOURCE_HID ? DAP_transport.hid_held_at : DAP_transport.held_at;
        if (*n && (source == DAP_SOURCE_HID
                       ? DAP_QueuePushSource(&DAP_queue, USB_ep1, *n, time, source)
                       : DAP_QueueAcceptSource(&DAP_queue, *n, time, DAP_SOURCE_BULK))) {
            if (source == DAP_SOURCE_BULK) {
                R16_UEP2_DMA = (uint16_t)(uintptr_t)DAP_queue.data[DAP_queue.bulk_rx];
            }
            *n                      = 0;
            DAP_transport.held_next = source == DAP_SOURCE_HID ? DAP_SOURCE_BULK : DAP_SOURCE_HID;
        }
        source = source == DAP_SOURCE_HID ? DAP_SOURCE_BULK : DAP_SOURCE_HID;
    }
}

static __NO_INLINE void DAP_HidReport(const uint8_t *reply, uint8_t n) {
    memcpy(USB_ep1 + USB_HID_REPORT_SIZE, reply, n);
    memset(USB_ep1 + USB_HID_REPORT_SIZE + n, 0, USB_HID_REPORT_SIZE - n);
}

static __NO_INLINE void USB_RfPublish(void) {
    RF_DapTransmit();
}

static void DAP_UsbPoll(void) {
    if (BSP_workMode == RF_ROLE_HOST) {
        if (!RF_BridgeActive()) {
            R8_UEP1_CTRL |= UEP_R_RES_NAK;
            R8_UEP2_CTRL |= UEP_R_RES_NAK;
            return;
        }
    } else if (BSP_workMode != RF_ROLE_LOCAL) {
        return;
    }
    if (DAP_transport.held_length || DAP_transport.hid_held_length) {
        DAP_HeldPoll();
    }
    if (BSP_workMode == RF_ROLE_HOST) {
        USB_RfPublish();
    }

    uint32_t executed = DAP_queue.executed;
    __asm__ volatile("" ::: "memory");
    for (uint32_t id = DAP_queue.retired; id != executed; ++id) {
        dap_slot_meta_t *meta   = &DAP_queue.meta[id & (DAP_PACKET_COUNT - 1)];
        uint8_t          source = meta->source;
        unsigned inEp = source == DAP_SOURCE_HID ? DAP_HID_EP_NUMBER : DAP_BULK_IN_EP_NUMBER;

        if (meta->state == SLOT_RESPONSE && !(DAP_transport.in_busy & (1U << source)) &&
            !(USB_haltedIn & (1U << inEp))) {
            volatile uint8_t *ctrl   = source == DAP_SOURCE_HID ? &R8_UEP1_CTRL : &R8_UEP3_CTRL;
            volatile uint8_t *length = source == DAP_SOURCE_HID ? &R8_UEP1_T_LEN : &R8_UEP3_T_LEN;
            const uint8_t    *reply  = DAP_queue.data[meta->buffer_index];
            uint8_t           n      = meta->response_length;

            meta->state = SLOT_TRANSPORT_IN;
            if (source == DAP_SOURCE_HID) {
                DAP_HidReport(reply, n);
                n = USB_HID_REPORT_SIZE;
            } else {
                R16_UEP3_DMA = (uint16_t)(uintptr_t)reply;
            }
            *length                = n;
            DAP_transport.in_busy |= 1U << source;
            *ctrl                  = (*ctrl & ~MASK_UEP_T_RES) | UEP_T_RES_ACK;
            if (DAP_transport.in_busy == ((1U << DAP_SOURCE_BULK) | (1U << DAP_SOURCE_HID))) {
                break;
            }
        }
    }

    if (!DAP_transport.held_length &&
        !(USB_haltedOut & (1U << DAP_BULK_OUT_EP)) &&
        (R8_UEP2_CTRL & MASK_UEP_R_RES) == UEP_R_RES_NAK) {
        R8_UEP2_CTRL &= ~MASK_UEP_R_RES;
    }
    if (!DAP_transport.hid_held_length && !DAP_transport.hid_control &&
        !(USB_haltedOut & (1U << DAP_HID_EP_NUMBER)) &&
        (R8_UEP1_CTRL & MASK_UEP_R_RES) == UEP_R_RES_NAK) {
        R8_UEP1_CTRL &= ~MASK_UEP_R_RES;
    }
}

/* Wired Local role: execute queued USB DAP commands on the local SWD port. */
static __NO_INLINE bool DAP_LocalPoll(void) {
    uint32_t started = SysTick->CNTL;
    uint32_t budget  = BSP_clockHz / 1000U;

    for (unsigned batch = 0; batch < DAP_PACKET_COUNT; ++batch) {
        uint8_t n = 0;
        uint8_t *resp = 0;

        if (DAP_transport.held_length || DAP_transport.hid_held_length) {
            PFIC_SetPendingIRQ(USB_IRQn);
        }
        const uint8_t *p = 0;

        if (BSP_DapEnter()) {
            p = DAP_QueueBegin(&DAP_queue, &n, &resp);
            if (!p) {
                BSP_DapLeave();
            }
        }
        if (p) {
            bool management = p[0] == ID_DAP_Info || p[0] == ID_DAP_Connect ||
                              p[0] == ID_DAP_Disconnect || p[0] == ID_DAP_HostStatus;
            if (!management && !BSP_LocalSelected()) {
                resp[0] = ID_DAP_Invalid;
                n       = 1;
            } else if ((p[0] == ID_DAP_SWD_Sequence && DAP_data.debug_port != DAP_PORT_SWD) ||
                       (p[0] == ID_DAP_JTAG_Sequence && DAP_data.debug_port != DAP_PORT_JTAG)) {
                resp[0] = p[0];
                resp[1] = DAP_ERROR;
                n       = 2;
            } else {
                DAP_transferAbort = 0;
                DAP_transport.executing =
                    (p[0] == ID_DAP_Transfer || p[0] == ID_DAP_TransferBlock ||
                     (DAP_ATOMIC_COMMANDS && p[0] == ID_DAP_ExecuteCommands))
                        ? DAP_queue.meta[DAP_queue.executed & (DAP_PACKET_COUNT - 1)].source
                        : 0;
                uint16_t responseLength = DAP_ProcessCommand(p, resp);
                DAP_transport.executing = 0;
                n                       = (uint8_t)responseLength;
            }

            if (BSP_stopRequested) {
                BSP_DapLeave();
                return false;
            }
            DAP_QueueFinish(&DAP_queue, n);
            BSP_DapLeave();
        }
        PFIC_SetPendingIRQ(USB_IRQn);
        if (!p || DAP_transferAbort || (uint32_t)(SysTick->CNTL - started) >= budget ||
            DAP_queue.executed == DAP_queue.produced) {
            break;
        }
    }
    return true;
}

void USB_Poll(void) {
    /* Host DAP publication runs in the USB ISR tail and RF_DapHostPoll kicks.
     * Local wired role executes queued DAP commands here. */
    if (BSP_workMode == RF_ROLE_LOCAL && USB_configured && !BSP_stopRequested &&
        BSP_workReady) {
        (void)DAP_LocalPoll();
    }
}

void USB_Init(void) {
    R8_USB_CTRL   = RB_UC_RESET_SIE | RB_UC_CLR_ALL;
    R8_USB_CTRL   = 0;
    R8_UEP4_1_MOD = 0;
    R8_UEP2_3_MOD = 0;
    R8_UEP567_MOD = 0;
    R16_UEP0_DMA  = (uint16_t)(uintptr_t)USB_ep0;

    R8_UEP4_1_MOD = RB_UEP1_RX_EN | RB_UEP1_TX_EN;
    R8_UEP2_3_MOD = RB_UEP2_RX_EN | RB_UEP3_TX_EN;
    R16_UEP1_DMA  = (uint16_t)(uintptr_t)USB_ep1;
    DAP_QueueInit(&DAP_queue);
    R16_UEP2_DMA = (uint16_t)(uintptr_t)DAP_queue.data[DAP_queue.bulk_rx];
    R16_UEP3_DMA = (uint16_t)(uintptr_t)DAP_queue.data[DAP_queue.spare];

    USB_ResetEndpoints();
    R8_UEP0_CTRL  = UEP_R_RES_ACK | UEP_T_RES_NAK;
    R8_USB_DEV_AD = 0;
    R8_USB_INT_FG = 0xFF;
    R8_USB_CTRL   = RB_UC_INT_BUSY | RB_UC_DMA_EN | RB_UC_DEV_PU_EN;
    R16_PIN_ALTERNATE |= RB_PIN_USB_EN;
    R16_PIN_ALTERNATE &= ~RB_UDP_PU_EN;
    R8_UDEV_CTRL       = RB_UD_PD_DIS | RB_UD_PORT_EN;
    R8_USB_INT_EN      = RB_UIE_BUS_RST | RB_UIE_TRANSFER;
    PFIC_EnableIRQ(USB_IRQn);
}

static __NO_INLINE void USB_ResetEvent(void) {
    USB_configured = 0;
    USB_pendingAddress = 0xFF;
    USB_controlPhase   = EP0_IDLE;
    R8_USB_DEV_AD      = 0;
    USB_StopIsr();
    USB_ResetEndpoints();
    R8_UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
}

__INTERRUPT void USB_IRQHandler(void) {
    uint8_t flags = R8_USB_INT_FG;

    USB_hostPresent = 1;
    if (flags & RB_UIF_BUS_RST) {
        USB_ResetEvent();
        R8_USB_INT_FG = RB_UIF_BUS_RST | RB_UIF_TRANSFER;
        return;
    }
    if (flags & RB_UIF_SUSPEND) {
        R8_USB_INT_FG = RB_UIF_SUSPEND;
    }
    if (flags & RB_UIF_TRANSFER) {
        uint8_t status = R8_USB_INT_ST, ep = status & MASK_UIS_ENDP,
                token = status & MASK_UIS_TOKEN;

        if (ep == USB_CONTROL_EP && token == UIS_TOKEN_IN) {
            USB_Ep0In(!!(status & RB_UIS_SETUP_ACT));
        } else if (ep == USB_CONTROL_EP && token == UIS_TOKEN_OUT && (status & RB_UIS_TOG_OK)) {
            if (!(status & RB_UIS_SETUP_ACT)) {
                USB_Ep0Out();
            }
        } else if ((BSP_workMode == RF_ROLE_HOST || BSP_workMode == RF_ROLE_LOCAL) &&
                   (ep == DAP_BULK_OUT_EP || ep == DAP_HID_EP_NUMBER) && token == UIS_TOKEN_OUT &&
                   (status & RB_UIS_TOG_OK)) {
            if (ep == DAP_HID_EP_NUMBER) {
                R8_UEP1_CTRL ^= RB_UEP_R_TOG;
            } else {
                R8_UEP2_CTRL ^= RB_UEP_R_TOG;
            }
            DAP_Receive(ep == DAP_BULK_OUT_EP ? DAP_SOURCE_BULK : DAP_SOURCE_HID, R8_USB_RX_LEN);
        } else if ((BSP_workMode == RF_ROLE_HOST || BSP_workMode == RF_ROLE_LOCAL) &&
                   (ep == DAP_BULK_IN_EP_NUMBER || ep == DAP_HID_EP_NUMBER) &&
                   token == UIS_TOKEN_IN) {
            DAP_Complete(ep == DAP_BULK_IN_EP_NUMBER ? DAP_SOURCE_BULK : DAP_SOURCE_HID);
        }
        if (token != MASK_UIS_TOKEN) {
            R8_USB_INT_FG = RB_UIF_TRANSFER;
        }
        if (R8_USB_INT_ST & RB_UIS_SETUP_ACT) {
            USB_Ep0Setup();
            R8_USB_INT_FG = RB_UIF_TRANSFER;
        }
    }

    if (!(R8_USB_INT_FG & (RB_UIF_TRANSFER | RB_UIF_BUS_RST | RB_UIF_SUSPEND)) &&
        (BSP_workMode == RF_ROLE_HOST || BSP_workMode == RF_ROLE_LOCAL) && USB_configured &&
        !BSP_stopRequested && BSP_workReady) {
        DAP_UsbPoll();
    }
}
