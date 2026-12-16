/* CH570Q board support: clock, pins, LEDs, USB detach and one MS timebase. */
#include "ch572/ch572.h"
#include "ch572/attributes.h"
#include "ch572/watchdog.h"
#include "bsp/board.h"
#include "bsp/led_state.h"
#include "dap/dap.h"
#include "rf/rf_bridge.h"

volatile uint32_t BSP_ms;
volatile uint8_t  BSP_stopRequested;
volatile uint8_t  BSP_workMode;
volatile uint8_t  BSP_workReady;
char              BSP_serial[BSP_SERIAL_LENGTH + 1U];

static volatile led_state_t BSP_leds[2];
static volatile uint32_t    BSP_ledSample;

void BSP_ReleaseTarget(void) {
    R32_PA_DIR    &= ~PIN_TARGET;
    R32_PA_PU     &= ~PIN_TARGET;
    R32_PA_PD_DRV &= ~PIN_TARGET;
    R8_SPI_CTRL_MOD = 0;
}

void BSP_UsbDisconnect(void) {
    R8_USB_INT_EN = 0;
    PFIC_DisableIRQ(USB_IRQn);
    R8_USB_CTRL        = 0;
    R8_UDEV_CTRL       = 0;
    R16_PIN_ALTERNATE &= ~(RB_UDP_PU_EN | RB_PIN_USB_EN);
    R32_PA_DIR        &= ~3U;
    R32_PA_PU         &= ~3U;
    R32_PA_PD_DRV     &= ~3U;
}

void BSP_TargetPower(bool on) {
    (void)on; /* CH570Q DFN10 has no spare power-enable pin. */
}

bool BSP_TargetPowerEnabled(void) {
    return true;
}

uint64_t BSP_DiscoveryNonce(void) {
    uint32_t high = R32_RTC_CNT_DIV2;
    uint32_t low  = BSP_ms ^ (uint32_t)SysTick->CNT ^ R32_RTC_CNT_LSI;

    for (unsigned i = 0; i < BSP_SERIAL_LENGTH; i++) {
        high = (high << 5) ^ (high >> 27) ^ (uint8_t)BSP_serial[i];
        low  = (low << 3) ^ (low >> 29) ^ (uint8_t)BSP_serial[BSP_SERIAL_LENGTH - 1U - i];
    }
    uint64_t nonce = ((uint64_t)high << 32) | low;

    return nonce ? nonce : 1;
}

void BSP_Init(void) {
    BSP_stopRequested = 0;
    BSP_workReady     = 0;
    BSP_ReleaseTarget();

    R16_PIN_ALTERNATE &= ~RB_PIN_DEBUG_EN;

    CLK_SetHseCapacitance(BSP_HSE_CAP);
    CLK_SetSysClock(CLK_SOURCE_HSE_PLL_100MHz);

    /* PA2/PA3 are SWD: route UART0 alternate function to unbonded pins and
     * keep the UART transmitter off. */
    R16_PIN_ALTERNATE_H =
        (R16_PIN_ALTERNATE_H & ~(RB_UART_TXD | RB_UART_RXD)) | (7U << 3) | 7U;
    R8_UART_IER = 0;
    R8_UART_MCR = 0;
    R8_UART_FCR = 0;

    R32_PA_CLR     = PIN_LED; /* active-high LED off */
    R32_PA_PD_DRV &= ~PIN_LED;
    R32_PA_DIR    |= PIN_LED;

    uint8_t uid[BSP_UID_SIZE] __ALIGNED(4);
    static const char hex[] = "0123456789ABCDEF";

    BSP_ReadIdentity(uid);
    for (unsigned i = 0; i < BSP_UID_SIZE; i++) {
        BSP_serial[2 * i]     = hex[uid[i] >> 4];
        BSP_serial[2 * i + 1] = hex[uid[i] & 15];
    }
    BSP_serial[BSP_SERIAL_LENGTH] = 0;

    BSP_TimeInit();

    uint32_t interruptControl = read_csr(0x804);
    write_csr(0x804, (interruptControl & ~0xCU) | 0x4U);

    PFIC_SetPriority(BLEB_IRQn, 1);
    PFIC_SetPriority(BLEL_IRQn, 1);
    PFIC_SetPriority(USB_IRQn, 1);
    PFIC_SetPriority(SysTick_IRQn, 1);
}

__INTERRUPT __HIGH_CODE void SysTick_Handler(void) {
    BSP_TimeTick();
}

void BSP_DelayUs(uint32_t us) {
    while (us && !BSP_stopRequested) {
        WDOG_Feed();
        uint32_t part  = us > 10000U ? 10000U : us;
        uint32_t start = BSP_TimeUs();

        while ((uint32_t)(BSP_TimeUs() - start) < part && !BSP_stopRequested) {
        }
        us -= part;
    }
}

void BSP_LedStatus(unsigned index, uint8_t on) {
    if (index < 2) {
        BSP_leds[index].status = !!on;
    }
}

void BSP_LedActivity(unsigned index) {
    if (index < 2) {
        LED_SetActivity(&BSP_leds[index], BSP_ms);
    }
}

__HIGH_CODE bool BSP_LocalSelected(void) {
    return (BSP_workMode == RF_ROLE_LOCAL || BSP_workMode == RF_ROLE_TARGET) && BSP_workReady;
}

static __NO_INLINE void LED_Poll(void) {
    bool host = BSP_workMode == RF_ROLE_HOST;

    if (host && !RF_BridgePaired()) {
        BSP_ledSample = UINT32_MAX;
        R32_PA_CLR    = PIN_LED;
        return;
    }
    if (host || (BSP_workMode == RF_ROLE_TARGET && !RF_BridgePaired())) {
        uint32_t period = host ? 2000U : 1000U;
        uint32_t phase  = BSP_ms - BSP_ledSample;

        if (BSP_ledSample == UINT32_MAX) {
            BSP_ledSample = BSP_ms;
            phase         = 0;
        } else if (phase >= period) {
            phase         %= period;
            BSP_ledSample  = BSP_ms - phase;
        }
        uint32_t on = (host ? phase < 200U : phase < 500U) ? PIN_LED : 0;
        R32_PA_SET = on;
        R32_PA_CLR = PIN_LED & ~on;
        return;
    }

    bool on = false;
    for (unsigned i = 0; i < 2; i++) {
        led_state_t snapshot = BSP_leds[i];
        on |= LED_IsOn(&snapshot, BSP_ms);
    }
    if (on) {
        R32_PA_SET = PIN_LED;
    } else {
        R32_PA_CLR = PIN_LED;
    }
}

void BSP_Poll(void) {
    LED_Poll();
}

void BSP_Fault(void) {
    __asm__ volatile("csrci 0x800,8" ::: "memory");
    BSP_ReleaseTarget();
    R32_PA_SET = PIN_LED;
    while (1) {
    }
}

__INTERRUPT __HIGH_CODE void HardFault_Handler(void) {
    BSP_Fault();
}
