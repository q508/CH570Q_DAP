/* SPDX-License-Identifier: Apache-2.0 */

#ifndef DEBUG_PINS_H
#define DEBUG_PINS_H

/* Include after ch572.h. These helpers are inlined into SRAM callers.
 * CH570Q SWD-only port: PA2 = SWCLK, PA3 = SWDIO (no TDI/TDO/nRESET). */
#include "bsp/board.h"

#define PIN_DEBUG (PIN_CLK | PIN_DIO)

static inline void SWJ_DebugPinsSetup(unsigned port) {
    (void)port;
    /* Release both pins first so direction changes cannot fight a pull. */
    R32_PA_DIR    &= ~PIN_DEBUG;
    R32_PA_PD_DRV &= ~PIN_DEBUG;
    R32_PA_PU      = (R32_PA_PU & ~PIN_DEBUG) | PIN_DIO;
    /* Drive SWDIO high before enabling it; then release SWCLK high. */
    R32_PA_SET = PIN_DIO;
    R32_PA_DIR |= PIN_DIO;
    R32_PA_SET = PIN_CLK;
    R32_PA_DIR |= PIN_CLK;
}
#endif
