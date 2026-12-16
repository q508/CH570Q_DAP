/* SWD GPIO backend for CH570Q: SWCLK=PA2, SWDIO=PA3. No JTAG, no SPI-SWD. */
#include "ch572/ch572.h"
#include "dap/dap_config.h"
#include "bsp/board.h"
#include "dap/swj.h"
#include "dap/dap.h"
#include "dap/debug_pins.h"

volatile uint32_t SWJ_delayLoops[GPIO_TIMING_COUNT];
uint32_t          SWJ_requestedHz = DAP_DEFAULT_SWJ_CLOCK, SWJ_actualHz;
enum swj_backend  SWJ_backend = SWJ_NONE;
uint8_t           SWJ_spiDiv;
uint32_t          SWJ_spiBudgetCycles;
uint32_t          SWJ_spiTimeouts;
static uint8_t    SWJ_currentPort;

bool SWJ_Clock(uint32_t hz) {
    if (!hz) {
        return false;
    }
    SWJ_requestedHz     = hz;
    SWJ_spiBudgetCycles = BSP_clockHz / 1000U;
    uint32_t target = hz > SWJ_MAX_GPIO_HZ ? SWJ_MAX_GPIO_HZ : hz;
    uint32_t half   = (BSP_clockHz / 2U + target - 1U) / target;

    SWJ_delayLoops[GPIO_TIMING_SHIFT] =
        GPIO_DelayLoops(half, GPIO_SHIFT_HALF_BASE, GPIO_SHIFT_DELAY_BASE);
    SWJ_delayLoops[GPIO_TIMING_CLOCK] =
        GPIO_DelayLoops(half, GPIO_CLOCK_HALF_BASE, GPIO_CLOCK_DELAY_BASE);
    SWJ_delayLoops[GPIO_TIMING_ACK] =
        GPIO_DelayLoops(half, GPIO_ACK_HALF_BASE, GPIO_ACK_DELAY_BASE);
    SWJ_delayLoops[GPIO_TIMING_JTAG] = 0;
    SWJ_backend                      = SWJ_GPIO_SWD;
    SWJ_actualHz = BSP_clockHz / GPIO_BitCycles(GPIO_SHIFT_HALF_BASE, GPIO_SHIFT_DELAY_BASE,
                                                SWJ_delayLoops[GPIO_TIMING_SHIFT]);
    return true;
}

void SWJ_Init(void) {
    SWJ_Off();
    SWJ_Clock(DAP_DEFAULT_SWJ_CLOCK);
}

void SWJ_Port(uint8_t port) {
    if (port != 1 || !BSP_LocalSelected() || BSP_stopRequested) {
        DAP_data.debug_port = 0;
        return;
    }
    SWJ_currentPort = port;
    SWJ_Clock(SWJ_requestedHz);
    if (BSP_stopRequested) {
        DAP_data.debug_port = 0;
        return;
    }
    SWJ_DebugPinsSetup(port);
}

void SWJ_Off(void) {
    SWJ_currentPort = 0;
    R32_PA_DIR     &= ~PIN_DEBUG;
    R32_PA_PU      &= ~PIN_DEBUG;
    R32_PA_PD_DRV  &= ~PIN_DEBUG;
    R8_SPI_CTRL_MOD = 0;
}

__HIGH_CODE uint32_t SWJ_GpioInput(uint32_t mask) {
    return !!(R32_PA_PIN & mask);
}

__HIGH_CODE void SWJ_GpioOutput(uint32_t mask, uint32_t bit) {
    if (bit & 1) {
        R32_PA_SET = mask;
    } else {
        R32_PA_CLR = mask;
    }
}

__HIGH_CODE void SWJ_DioEnable(bool on) {
    if (on && SWJ_currentPort && !BSP_stopRequested) {
        R32_PA_DIR |= PIN_DIO;
    } else {
        R32_PA_DIR &= ~PIN_DIO;
    }
    if (BSP_stopRequested) {
        SWJ_Off();
    }
}

void SWJ_ResetOutput(uint32_t bit) {
    (void)bit; /* no nRESET pin on CH570Q */
    if (BSP_stopRequested) {
        SWJ_Off();
    }
}

void SWJ_Sequence(uint32_t count, const uint8_t *data) {
    while (count && !BSP_stopRequested) {
        uint32_t n = count > 32 ? 32 : count, bytes = (n + 7) / 8;
        uint32_t value = 0;

        for (unsigned i = 0; i < bytes; i++) {
            value |= (uint32_t)data[i] << (8 * i);
        }
        GPIO_Shift(value, n, PIN_DIO, 0);
        data  += bytes;
        count -= n;
    }
}

void SWD_Sequence(uint32_t info, const uint8_t *tx, uint8_t *rx) {
    if (!BSP_stopRequested && SWJ_currentPort == 1) {
        SWD_GpioSequence(info, tx, rx);
    }
}

__HIGH_CODE uint8_t SWD_Transfer(uint32_t req, const uint8_t *tx, uint8_t *rx) {
    if (BSP_stopRequested || SWJ_currentPort != 1) {
        return DAP_TRANSFER_ERROR;
    }
    return SWD_GpioTransfer(req, tx, rx);
}

/* Very low requested clocks use bounded C delays, not the fast bit loop. */
uint32_t GPIO_ShiftSlow(uint32_t tx, uint32_t bits, uint32_t drive, uint32_t sample) {
    uint32_t half  = (500000U + SWJ_requestedHz - 1U) / SWJ_requestedHz;
    uint32_t value = 0;

    for (uint32_t bit = 0; bit < bits && !BSP_stopRequested; ++bit) {
        R32_PA_CLR = PIN_CLK | drive;
        if (tx & 1U)
            R32_PA_SET = drive;
        tx >>= 1;
        BSP_DelayUs(half);
        if (sample && (R32_PA_PIN & sample))
            value |= 1U << bit;
        R32_PA_SET = PIN_CLK;
        BSP_DelayUs(half);
    }
    return value;
}
