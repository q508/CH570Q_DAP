#ifndef RF_MESSAGE_H
#define RF_MESSAGE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Typed DAP records over the reliable RF byte stream. UART records are not
 * compiled in the unified SWD-only firmware. */

#define RF_MESSAGE_TYPE_OFFSET        0U
#define RF_MESSAGE_CHANNEL_OFFSET     1U
#define RF_MESSAGE_FLAGS_OFFSET       2U
#define RF_MESSAGE_VERSION_OFFSET     3U
#define RF_MESSAGE_ID_OFFSET          4U
#define RF_MESSAGE_LENGTH_OFFSET      8U
#define RF_MESSAGE_STATUS_OFFSET      10U
#define RF_MESSAGE_CHANNEL_DAP        1U
#define RF_MESSAGE_HEADER_SIZE        12U
#define RF_MESSAGE_VERSION            2U
#define RF_MESSAGE_DAP_COMMAND        5
#define RF_MESSAGE_DAP_RESPONSE       6
#define RF_MESSAGE_DAP_ABORT          7

enum rf_message_status {
    RF_MESSAGE_OK = 0,
    RF_MESSAGE_INVALID,
    RF_MESSAGE_BUSY,
    RF_MESSAGE_REPLAY
};

bool RF_MessageHeader(uint8_t out[RF_MESSAGE_HEADER_SIZE], uint8_t type, uint32_t id,
                      unsigned length, unsigned status);
#endif
