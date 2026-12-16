#ifndef USB_DEVICE_H
#define USB_DEVICE_H

#include <stdint.h>

extern volatile uint8_t USB_configured;
/* Set once any USB bus reset / transfer / setup has been observed. */
extern volatile uint8_t USB_hostPresent;

void USB_Init(void);

/* Kept for main-loop symmetry; Host DAP work is driven by USB/RF IRQs. */
void USB_Poll(void);
#endif
