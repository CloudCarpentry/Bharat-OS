#include "services/sensor_hub/sensor_hub_protocol.h"
#include <stdbool.h>
#include <stdint.h>

#define SENSOR_HUB_MAX_SENSORS 16U

typedef struct {
    bool in_use;
    uint32_t sensor_id;
    sensor_type_t type;
} sensor_entry_t;

static sensor_entry_t g_registry[SENSOR_HUB_MAX_SENSORS];

void sensor_hub_registry_reset(void) {
    for (uint32_t i = 0; i < SENSOR_HUB_MAX_SENSORS; i++) {
        g_registry[i].in_use = false;
        g_registry[i].sensor_id = 0U;
        g_registry[i].type = SENSOR_TYPE_WHEEL_SPEED;
    }
}

int sensor_hub_register(uint32_t sensor_id, sensor_type_t type) {
    for (uint32_t i = 0; i < SENSOR_HUB_MAX_SENSORS; i++) {
        if (g_registry[i].in_use && g_registry[i].sensor_id == sensor_id) {
            return -1; /* Duplicate sensor_id */
        }
    }
    for (uint32_t i = 0; i < SENSOR_HUB_MAX_SENSORS; i++) {
        if (!g_registry[i].in_use) {
            g_registry[i].in_use = true;
            g_registry[i].sensor_id = sensor_id;
            g_registry[i].type = type;
            return 0;
        }
    }
    return -1;
}

int sensor_hub_unregister(uint32_t sensor_id) {
    for (uint32_t i = 0; i < SENSOR_HUB_MAX_SENSORS; i++) {
        if (g_registry[i].in_use && g_registry[i].sensor_id == sensor_id) {
            g_registry[i].in_use = false;
            return 0;
        }
    }
    return -1;
}

bool sensor_hub_is_registered(uint32_t sensor_id, sensor_type_t type) {
    for (uint32_t i = 0; i < SENSOR_HUB_MAX_SENSORS; i++) {
        if (g_registry[i].in_use &&
            g_registry[i].sensor_id == sensor_id &&
            g_registry[i].type == type) {
            return true;
        }
    }
    return false;
}
