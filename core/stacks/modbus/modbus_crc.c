#include "bharat/stacks/modbus/modbus.h"

uint16_t bh_modbus_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFFu;
    if (!data && len > 0u) {
        return crc;
    }
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i];
        for (int b = 0; b < 8; b++) {
            if ((crc & 0x0001u) != 0u) {
                crc = (uint16_t)((crc >> 1) ^ 0xA001u);
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}
