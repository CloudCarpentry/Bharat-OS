#include "i2c_registry.h"
#include "i2c_device.h"
#include "i2c_core.h"
#include <stddef.h>

static i2c_registry_state_t g_registry = {0};

static i2c_registry_state_t *i2c_registry_state(void) {
    return &g_registry;
}

void i2c_registry_init_state(i2c_registry_state_t *state) {
    int i;
    if (!state) return;
    for (i = 0; i < BHARAT_I2C_MAX_CONTROLLERS; i++) {
        state->controllers[i] = NULL;
    }
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        state->devices[i].controller = NULL;
        state->devices[i].addr = 0;
        state->devices[i].name[0] = '\0';
        state->devices[i].driver_data = NULL;
        state->device_used[i] = 0;
    }
    state->num_controllers = 0;
    state->num_devices = 0;
}

void i2c_registry_init(void) {
    i2c_registry_init_state(i2c_registry_state());
}

int i2c_controller_register(i2c_controller_t *ctrl) {
    if (!ctrl || !ctrl->ops || !ctrl->ops->master_xfer) return -1;
    if (ctrl->bus_id < 0 || ctrl->bus_id >= BHARAT_I2C_MAX_CONTROLLERS) return -1;
    if (i2c_get_controller(ctrl->bus_id) != NULL) return -1;
    ctrl->removed = 0;
    g_registry.controllers[ctrl->bus_id] = ctrl;
    g_registry.num_controllers++;
    return 0;
}

void i2c_controller_unregister(i2c_controller_t *ctrl) {
    int i;
    if (!ctrl || ctrl->bus_id < 0 || ctrl->bus_id >= BHARAT_I2C_MAX_CONTROLLERS) return;
    /* Refuse if devices still reference this controller. */
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && g_registry.devices[i].controller == ctrl) return;
    }
    if (g_registry.controllers[ctrl->bus_id] == ctrl) {
        g_registry.controllers[ctrl->bus_id] = NULL;
        g_registry.num_controllers--;
    }
    ctrl->removed = 1;
}

i2c_controller_t *i2c_get_controller(int bus_id) {
    if (bus_id < 0 || bus_id >= BHARAT_I2C_MAX_CONTROLLERS) return NULL;
    return g_registry.controllers[bus_id];
}

int i2c_validate_addr(uint16_t addr) {
    /* 7-bit: 0x08..0x77 (common); accept 0..0x7F except reserved for now */
    if (addr <= 0x7F) return 0;
    /* 10-bit: 0x0000..0x03FF with top bits set */
    if (addr <= 0x03FF) return 0;
    return -1;
}

int i2c_validate_msg_flags(i2c_controller_t *ctrl, uint16_t flags) {
    /* Basic flag validation without capability query. */
    if (flags & ~(I2C_M_RD | I2C_M_TEN | I2C_M_RECV_LEN | I2C_M_NO_RD_ACK |
                  I2C_M_IGNORE_NAK | I2C_M_REV_DIR_ADDR | I2C_M_NOSTART | I2C_M_STOP)) {
        return -1;
    }
    if ((flags & I2C_M_TEN) && (flags & I2C_M_REV_DIR_ADDR)) {
        /* Combined 10-bit reverse direction not allowed */
        return -1;
    }
    (void)ctrl;
    return 0;
}

static int find_free_device_slot(void) {
    int i;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (!g_registry.device_used[i]) return i;
    }
    return -1;
}

static int device_duplicate(i2c_controller_t *ctrl, uint16_t addr) {
    int i;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && g_registry.devices[i].controller == ctrl &&
            g_registry.devices[i].addr == addr) {
            return 1;
        }
    }
    return 0;
}

i2c_device_t *i2c_device_create(i2c_controller_t *ctrl, uint16_t addr, const char *name) {
    int slot;
    if (!ctrl || !name || name[0] == '\0') return NULL;
    if (i2c_validate_addr(addr) != 0) return NULL;
    if (device_duplicate(ctrl, addr)) return NULL;
    slot = find_free_device_slot();
    if (slot < 0) return NULL;
    /* controller must still be registered */
    if (i2c_get_controller(ctrl->bus_id) != ctrl) return NULL;

    g_registry.devices[slot].controller = ctrl;
    g_registry.devices[slot].addr = addr;
    {
        int i = 0;
        while (name[i] && i < 31) {
            g_registry.devices[slot].name[i] = name[i];
            i++;
        }
        g_registry.devices[slot].name[i] = '\0';
    }
    g_registry.devices[slot].driver_data = NULL;
    g_registry.device_used[slot] = 1;
    g_registry.num_devices++;
    return &g_registry.devices[slot];
}

void i2c_device_destroy(i2c_device_t *device) {
    int i;
    if (!device) return;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && &g_registry.devices[i] == device) {
            g_registry.devices[i].controller = NULL;
            g_registry.devices[i].addr = 0;
            g_registry.devices[i].name[0] = '\0';
            g_registry.devices[i].driver_data = NULL;
            g_registry.device_used[i] = 0;
            g_registry.num_devices--;
            return;
        }
    }
}

void i2c_device_destroy_all_on_ctrl(i2c_controller_t *ctrl) {
    int i;
    if (!ctrl) return;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && g_registry.devices[i].controller == ctrl) {
            g_registry.devices[i].controller = NULL;
            g_registry.devices[i].addr = 0;
            g_registry.devices[i].name[0] = '\0';
            g_registry.devices[i].driver_data = NULL;
            g_registry.device_used[i] = 0;
            g_registry.num_devices--;
        }
    }
}

int i2c_device_is_valid(const i2c_device_t *device) {
    int i;
    if (!device) return 0;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && &g_registry.devices[i] == device) return 1;
    }
    /* Legacy compatibility: manually constructed clients with a registered controller. */
    if (device->controller && i2c_controller_is_registered(device->controller)) return 1;
    return 0;
}

int i2c_controller_is_registered(const i2c_controller_t *ctrl) {
    if (!ctrl || !ctrl->ops) return 0;
    if (ctrl->bus_id < 0 || ctrl->bus_id >= BHARAT_I2C_MAX_CONTROLLERS) return 0;
    if (ctrl->removed) return 0;
    return 1;
}

i2c_device_t *i2c_device_lookup(i2c_controller_t *ctrl, uint16_t addr) {
    int i;
    if (!ctrl) return NULL;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && g_registry.devices[i].controller == ctrl &&
            g_registry.devices[i].addr == addr) {
            return &g_registry.devices[i];
        }
    }
    return NULL;
}