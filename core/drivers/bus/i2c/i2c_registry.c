#include "i2c_registry.h"
#include "i2c_device.h"
#include "i2c_core.h"
#include <stddef.h>
#include <stdint.h>

static i2c_registry_state_t g_registry = {0};

static i2c_registry_state_t *i2c_registry_state(void) {
    return &g_registry;
}

void i2c_registry_init_state(i2c_registry_state_t *state) {
    int i;
    if (!state) return;
    for (i = 0; i < BHARAT_I2C_MAX_CONTROLLERS; i++) {
        state->controllers[i] = NULL;
        state->gen_controllers[i] = 0;
    }
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        state->devices[i].controller = NULL;
        state->devices[i].addr = 0;
        state->devices[i].name[0] = '\0';
        state->devices[i].driver_data = NULL;
        state->devices[i].generation = 0;
        state->device_used[i] = 0;
        state->gen_devices[i] = 0;
    }
    state->num_controllers = 0;
    state->num_devices = 0;
}

void i2c_registry_init(void) {
    i2c_registry_init_state(i2c_registry_state());
}

/* --- Controller registration ownership ---------------------------------- */

int i2c_controller_register(i2c_controller_t *ctrl) {
    if (!ctrl || !ctrl->ops || !ctrl->ops->master_xfer) return -1;
    if (ctrl->bus_id < 0 || ctrl->bus_id >= BHARAT_I2C_MAX_CONTROLLERS) return -1;

    /* Reject a different controller using an occupied bus ID. */
    if (g_registry.controllers[ctrl->bus_id] != NULL &&
        g_registry.controllers[ctrl->bus_id] != ctrl) {
        return -1;
    }
    /* Already registered (idempotent re-register of same object is rejected). */
    if (g_registry.controllers[ctrl->bus_id] == ctrl) {
        return -1;
    }

    ctrl->removed = 0;
    /* Advance generation so stale references are detected. */
    g_registry.gen_controllers[ctrl->bus_id]++;
    if (g_registry.gen_controllers[ctrl->bus_id] == 0) {
        g_registry.gen_controllers[ctrl->bus_id] = 1;
    }
    ctrl->generation = g_registry.gen_controllers[ctrl->bus_id];

    g_registry.controllers[ctrl->bus_id] = ctrl;
    g_registry.num_controllers++;
    return 0;
}

void i2c_controller_unregister(i2c_controller_t *ctrl) {
    int i;
    if (!ctrl || ctrl->bus_id < 0 || ctrl->bus_id >= BHARAT_I2C_MAX_CONTROLLERS) return;

    /* Exact identity validation: only unregister if this exact object is registered. */
    if (g_registry.controllers[ctrl->bus_id] != ctrl) return;

    /* Refuse if devices still reference this controller. */
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && g_registry.devices[i].controller == ctrl) return;
    }

    g_registry.controllers[ctrl->bus_id] = NULL;
    if (g_registry.num_controllers > 0) g_registry.num_controllers--;
    /* Advance generation so stale references are detected. */
    g_registry.gen_controllers[ctrl->bus_id]++;
    if (g_registry.gen_controllers[ctrl->bus_id] == 0) {
        g_registry.gen_controllers[ctrl->bus_id] = 1;
    }
    ctrl->removed = 1;
    ctrl->generation = 0;
}

i2c_controller_t *i2c_get_controller(int bus_id) {
    if (bus_id < 0 || bus_id >= BHARAT_I2C_MAX_CONTROLLERS) return NULL;
    return g_registry.controllers[bus_id];
}

int i2c_controller_is_registered(const i2c_controller_t *ctrl) {
    if (!ctrl || !ctrl->ops) return 0;
    if (ctrl->bus_id < 0 || ctrl->bus_id >= BHARAT_I2C_MAX_CONTROLLERS) return 0;
    if (ctrl->removed) return 0;
    if (ctrl->generation == 0) return 0;
    /* Exact registered-controller identity validation against registry. */
    if (g_registry.controllers[ctrl->bus_id] != ctrl) return 0;
    if (g_registry.gen_controllers[ctrl->bus_id] != ctrl->generation) return 0;
    return 1;
}

/* --- Address validation -------------------------------------------------- */

int i2c_validate_addr(uint16_t addr) {
    /* 7-bit range: 0x00..0x7F (reserved handling is policy; tests accept 0x00 and 0x7F). */
    if (addr <= 0x7F) return 0;
    /* 10-bit range: 0x0000..0x03FF. */
    if (addr <= 0x03FF) return 0;
    return -1;
}

/* Capability bit definitions */
#define I2C_FUNC_TENBIT   0x00000001u
#define I2C_FUNC_RECV_LEN 0x00000002u
#define I2C_FUNC_NO_RD_ACK 0x00000004u
#define I2C_FUNC_IGNORE_NAK 0x00000008u
#define I2C_FUNC_REV_DIR_ADDR 0x00000010u
#define I2C_FUNC_NOSTART  0x00000020u
#define I2C_FUNC_STOP     0x00000040u

int i2c_validate_msg_flags(i2c_controller_t *ctrl, uint16_t flags) {
    /* Bitmask check: reject any flag not in the canonical set. */
    if (flags & ~(I2C_M_RD | I2C_M_TEN | I2C_M_RECV_LEN | I2C_M_NO_RD_ACK |
                  I2C_M_IGNORE_NAK | I2C_M_REV_DIR_ADDR | I2C_M_NOSTART | I2C_M_STOP)) {
        return -1;
    }
    if ((flags & I2C_M_TEN) && (flags & I2C_M_REV_DIR_ADDR)) {
        /* Combined 10-bit reverse direction not allowed */
        return -1;
    }
    /* Capability query from backend. */
    uint32_t caps = 0;
    if (ctrl && ctrl->ops && ctrl->ops->functionality) {
        caps = ctrl->ops->functionality(ctrl);
    }
    /* Enforce that advanced flags are only allowed when the backend
     * explicitly advertises and correctly implements them. */
    if (flags & I2C_M_TEN) {
        if (!(caps & I2C_FUNC_TENBIT)) return -1;
    }
    if (flags & I2C_M_RECV_LEN) {
        if (!(caps & I2C_FUNC_RECV_LEN)) return -1;
    }
    if (flags & I2C_M_NO_RD_ACK) {
        if (!(caps & I2C_FUNC_NO_RD_ACK)) return -1;
    }
    if (flags & I2C_M_IGNORE_NAK) {
        if (!(caps & I2C_FUNC_IGNORE_NAK)) return -1;
    }
    if (flags & I2C_M_REV_DIR_ADDR) {
        if (!(caps & I2C_FUNC_REV_DIR_ADDR)) return -1;
    }
    if (flags & I2C_M_NOSTART) {
        if (!(caps & I2C_FUNC_NOSTART)) return -1;
    }
    if (flags & I2C_M_STOP) {
        if (!(caps & I2C_FUNC_STOP)) return -1;
    }
    return 0;
}

/* --- Device lifecycle with generation tracking --------------------------- */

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
    if (!i2c_controller_is_registered(ctrl)) return NULL;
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
    /* Advance generation for this slot. */
    g_registry.gen_devices[slot]++;
    if (g_registry.gen_devices[slot] == 0) {
        g_registry.gen_devices[slot] = 1;
    }
    g_registry.devices[slot].generation = g_registry.gen_devices[slot];
    g_registry.device_used[slot] = 1;
    g_registry.num_devices++;
    return &g_registry.devices[slot];
}

void i2c_device_destroy(i2c_device_t *device) {
    int i;
    if (!device) return;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && &g_registry.devices[i] == device) {
            /* Advance generation so stale references are rejected. */
            g_registry.gen_devices[i]++;
            if (g_registry.gen_devices[i] == 0) {
                g_registry.gen_devices[i] = 1;
            }
            g_registry.devices[i].controller = NULL;
            g_registry.devices[i].addr = 0;
            g_registry.devices[i].name[0] = '\0';
            g_registry.devices[i].driver_data = NULL;
            g_registry.devices[i].generation = 0;
            g_registry.device_used[i] = 0;
            if (g_registry.num_devices > 0) g_registry.num_devices--;
            return;
        }
    }
}

void i2c_device_destroy_all_on_ctrl(i2c_controller_t *ctrl) {
    int i;
    if (!ctrl) return;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && g_registry.devices[i].controller == ctrl) {
            g_registry.gen_devices[i]++;
            if (g_registry.gen_devices[i] == 0) {
                g_registry.gen_devices[i] = 1;
            }
            g_registry.devices[i].controller = NULL;
            g_registry.devices[i].addr = 0;
            g_registry.devices[i].name[0] = '\0';
            g_registry.devices[i].driver_data = NULL;
            g_registry.devices[i].generation = 0;
            g_registry.device_used[i] = 0;
            if (g_registry.num_devices > 0) g_registry.num_devices--;
        }
    }
}

int i2c_device_is_valid(const i2c_device_t *device) {
    int i;
    if (!device) return 0;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && &g_registry.devices[i] == device) {
            /* Generation must match to reject stale references. */
            if (device->generation == 0) return 0;
            if (g_registry.gen_devices[i] != device->generation) return 0;
            /* Controller must still be registered. */
            if (device->controller && !i2c_controller_is_registered(device->controller)) return 0;
            return 1;
        }
    }
    /* Legacy compatibility: manually constructed clients with a registered controller.
     * This path does not provide generation safety; callers should migrate to
     * i2c_device_create() for full stale-reference protection. */
    if (device->controller && i2c_controller_is_registered(device->controller)) return 1;
    return 0;
}

i2c_device_t *i2c_device_lookup(i2c_controller_t *ctrl, uint16_t addr) {
    int i;
    if (!ctrl || !i2c_controller_is_registered(ctrl)) return NULL;
    for (i = 0; i < BHARAT_I2C_MAX_DEVICES; i++) {
        if (g_registry.device_used[i] && g_registry.devices[i].controller == ctrl &&
            g_registry.devices[i].addr == addr) {
            return &g_registry.devices[i];
        }
    }
    return NULL;
}