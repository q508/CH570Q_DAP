#ifndef RF_DAP_H
#define RF_DAP_H

#include <stdint.h>
#include <stdbool.h>
#include "dap/dap_queue.h"

extern dap_queue_t DAP_queue;
extern volatile uint8_t RF_dapReceiving;

void RF_DapReset(void);

/* Host: USB DAP queue <-> RF; Target: RF commands -> local SWD DAP engine. */
void RF_DapAbort(uint8_t source);
void RF_DapTransmit(void);
void RF_DapHostPoll(bool beforeReply);
void RF_DapTargetPoll(bool beforeReply);
#endif
