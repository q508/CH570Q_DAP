#include "rf/rf_message.h"
#include "dap/dap_config.h"
#include <string.h>

static bool RF_Valid(unsigned type, unsigned length, unsigned status) {
    if (status || length > 0xffffU) {
        return false;
    }
    if (type == RF_MESSAGE_DAP_COMMAND || type == RF_MESSAGE_DAP_RESPONSE) {
        return length >= 1U && length <= DAP_PACKET_SIZE;
    }
    if (type == RF_MESSAGE_DAP_ABORT) {
        return length == 0U;
    }
    return false;
}

bool RF_MessageHeader(uint8_t out[RF_MESSAGE_HEADER_SIZE], uint8_t type, uint32_t id,
                      unsigned length, unsigned status) {
    if (!RF_Valid(type, length, status)) {
        return false;
    }
    out[RF_MESSAGE_TYPE_OFFSET]       = type;
    out[RF_MESSAGE_CHANNEL_OFFSET]    = RF_MESSAGE_CHANNEL_DAP;
    out[RF_MESSAGE_FLAGS_OFFSET]      = 0U;
    out[RF_MESSAGE_VERSION_OFFSET]    = RF_MESSAGE_VERSION;
    for (unsigned i = 0; i < 4; i++) {
        out[RF_MESSAGE_ID_OFFSET + i] = (uint8_t)(id >> (8 * i));
    }
    out[RF_MESSAGE_LENGTH_OFFSET]     = (uint8_t)length;
    out[RF_MESSAGE_LENGTH_OFFSET + 1] = (uint8_t)(length >> 8);
    out[RF_MESSAGE_STATUS_OFFSET]     = (uint8_t)status;
    out[RF_MESSAGE_STATUS_OFFSET + 1] = (uint8_t)(status >> 8);
    return true;
}
