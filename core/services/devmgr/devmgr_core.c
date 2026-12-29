#include "devmgr_core.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <bharat/cap/cap_validate.h>
#include <bharat/ipc/ipc.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/ipc/status.h>

#define DEVMGR_CAP_RETRY_INTERVAL_TICKS 500U

typedef struct {
    uint32_t registry_id;
    uint32_t generation;
    uint32_t bus;
    uint32_t device_id;
    uint32_t vendor_id;
    uint32_t class_id;
    uint32_t origin;
    uint32_t flags;
    uint32_t state;
    uint32_t binding_state;
    uint64_t owner_process_id;
    uint64_t bound_owner_process_id;
    int32_t last_fault_code;
    uint32_t fault_count;
    char name[DEVMGR_NAME_MAX];
    char compatible[DEVMGR_COMPAT_MAX];
    char bound_driver[DEVMGR_DRIVER_NAME_MAX];
    bool in_use;
} devmgr_device_t;

static devmgr_device_t g_devices[DEVMGR_MAX_DEVICES];
static uint32_t g_slot_generations[DEVMGR_MAX_DEVICES];
static uint32_t g_next_registry_id = 1U;
static uint32_t g_unreleased_caps[DEVMGR_MAX_UNRELEASED_CAPS];
static uint32_t g_unreleased_caps_count = 0U;

static devmgr_driver_backend_ops_t g_backend_ops;
static devmgr_authority_ops_t g_authority_ops;

/* Local freestanding helpers */
static void devmgr_memzero(void *dst, size_t n) {
    unsigned char *p = (unsigned char *)dst;
    while (n--) {
        *p++ = 0U;
    }
}

static bool devmgr_copy_ascii_field(char *dst, size_t dst_cap, const char *src, size_t src_cap, bool allow_empty) {
    if (!dst || dst_cap == 0U || !src || src_cap == 0U) {
        return false;
    }
    size_t len = 0U;
    while (len < src_cap && src[len] != '\0') {
        unsigned char ch = (unsigned char)src[len];
        /* Reject ASCII control characters and non-ASCII bytes in untrusted IPC strings */
        if (ch < 0x20U || ch > 0x7EU) {
            return false;
        }
        len++;
    }
    /* Reject strings that lack a NUL terminator within the wire field */
    if (len == src_cap) {
        return false;
    }
    if (!allow_empty && len == 0U) {
        return false;
    }
    if (len >= dst_cap) {
        return false;
    }
    for (size_t i = 0U; i < len; i++) {
        dst[i] = src[i];
    }
    dst[len] = '\0';
    return true;
}

static void devmgr_fill_view(const devmgr_device_t *dev, devmgr_device_view_t *out_view) {
    devmgr_memzero(out_view, sizeof(*out_view));
    out_view->registry_id = dev->registry_id;
    out_view->generation = dev->generation;
    out_view->bus = dev->bus;
    out_view->device_id = dev->device_id;
    out_view->vendor_id = dev->vendor_id;
    out_view->class_id = dev->class_id;
    out_view->origin = dev->origin;
    out_view->flags = dev->flags;
    out_view->state = dev->state;
    out_view->binding_state = dev->binding_state;
    out_view->owner_process_id = dev->owner_process_id;
    out_view->bound_owner_process_id = dev->bound_owner_process_id;
    out_view->last_fault_code = dev->last_fault_code;
    out_view->fault_count = dev->fault_count;
    for (size_t i = 0U; i < DEVMGR_NAME_MAX; i++) {
        out_view->name[i] = dev->name[i];
    }
    for (size_t i = 0U; i < DEVMGR_COMPAT_MAX; i++) {
        out_view->compatible[i] = dev->compatible[i];
    }
    for (size_t i = 0U; i < DEVMGR_DRIVER_NAME_MAX; i++) {
        out_view->bound_driver[i] = dev->bound_driver[i];
    }
}

/* Default fail-closed capability & envelope verifier */
static bharat_status_t default_authorize(void *ctx,
                                         const bh_ipc_receive_envelope_v1_t *env,
                                         uint32_t opcode,
                                         uint32_t target_registry_id,
                                         uint64_t required_rights,
                                         uint64_t *out_principal_id) {
    (void)ctx;
    (void)opcode;

    if (!env || !out_principal_id) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    if (env->version != BH_IPC_RECEIVE_ENVELOPE_VERSION_V1 ||
        env->struct_size != sizeof(bh_ipc_receive_envelope_v1_t)) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    const uint64_t required_fields =
        BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT | BH_IPC_ENVELOPE_F_AUTHORITY_CAP;
    if ((env->valid_fields & required_fields) != required_fields) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    if (env->sender_process_object_id == 0U || env->authority_cap == 0U) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    if ((env->authority_rights & required_rights) != required_rights) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    bharat_cap_scope_t scope = {
        .kind = (target_registry_id == 0U) ? BHARAT_CAP_SCOPE_SERVICE : BHARAT_CAP_SCOPE_OBJECT,
        .scope_id = (target_registry_id == 0U) ? (uint64_t)DEVMGR_SERVICE_ID : (uint64_t)target_registry_id,
    };

    bharat_cap_validation_result_t vr;
    devmgr_memzero(&vr, sizeof(vr));

    bharat_cap_status_t cap_st = bharat_cap_validate(
        (bharat_cap_handle_t)env->authority_cap,
        BHARAT_CAP_OBJ_DEVICE,
        (uint64_t)target_registry_id,
        required_rights,
        &scope,
        &vr);

    if (cap_st != BHARAT_CAP_OK || !vr.allowed || vr.status != BHARAT_CAP_OK) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    if (vr.descriptor.object_type != BHARAT_CAP_OBJ_DEVICE) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    if ((vr.descriptor.rights & required_rights) != required_rights) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    /* Reject spoofed client identity if descriptor binds an owning principal */
    if (vr.descriptor.owner_principal_id != 0U &&
        vr.descriptor.owner_principal_id != env->sender_process_object_id) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    /* Reject cross-device authority escalation on object-scoped capabilities */
    if (target_registry_id != 0U &&
        vr.descriptor.scope.kind == BHARAT_CAP_SCOPE_OBJECT &&
        vr.descriptor.object_id != (uint64_t)target_registry_id) {
        return BHARAT_IPC_STATUS_ERR_PERM;
    }

    *out_principal_id = env->sender_process_object_id;
    return BHARAT_STATUS_OK;
}

static devmgr_cap_release_t default_release_cap(void *ctx, uint32_t cap_handle) {
    (void)ctx;
    if (cap_handle == 0U) {
        return DEVMGR_CAP_RELEASE_DONE;
    }
    int32_t st = bharat_ipc_endpoint_close((bharat_ipc_endpoint_t)cap_handle);
    if (st == BHARAT_IPC_STATUS_OK || st == BHARAT_IPC_STATUS_ERR_NOT_FOUND ||
        st == BHARAT_IPC_STATUS_ERR_ENDPOINT) {
        return DEVMGR_CAP_RELEASE_DONE;
    }
    if (st == BHARAT_IPC_STATUS_ERR_BUSY || st == BHARAT_IPC_STATUS_ERR_TIMEOUT) {
        return DEVMGR_CAP_RELEASE_RETRY;
    }
    return DEVMGR_CAP_RELEASE_FAILED;
}

static void devmgr_track_unreleased_cap(uint32_t cap_handle) {
    if (cap_handle == 0U) {
        return;
    }
    for (uint32_t i = 0U; i < g_unreleased_caps_count; i++) {
        if (g_unreleased_caps[i] == cap_handle) {
            return;
        }
    }
    if (g_unreleased_caps_count < DEVMGR_MAX_UNRELEASED_CAPS) {
        g_unreleased_caps[g_unreleased_caps_count++] = cap_handle;
    }
}

static void devmgr_release_cap(uint32_t cap_handle) {
    if (cap_handle == 0U) {
        return;
    }
    devmgr_cap_release_t (*fn)(void *, uint32_t) =
        g_authority_ops.release_cap ? g_authority_ops.release_cap : default_release_cap;
    devmgr_cap_release_t res = fn(g_authority_ops.ctx, cap_handle);
    if (res == DEVMGR_CAP_RELEASE_RETRY) {
        devmgr_track_unreleased_cap(cap_handle);
    }
}

void devmgr_sweep_unreleased_caps(void) {
    devmgr_cap_release_t (*fn)(void *, uint32_t) =
        g_authority_ops.release_cap ? g_authority_ops.release_cap : default_release_cap;
    uint32_t dst = 0U;
    for (uint32_t i = 0U; i < g_unreleased_caps_count; i++) {
        uint32_t cap = g_unreleased_caps[i];
        devmgr_cap_release_t res = fn(g_authority_ops.ctx, cap);
        if (res == DEVMGR_CAP_RELEASE_RETRY) {
            g_unreleased_caps[dst++] = cap;
        }
    }
    g_unreleased_caps_count = dst;
}

void devmgr_registry_init(void) {
    devmgr_memzero(g_devices, sizeof(g_devices));
    /* Bump slot generations across clean restarts so pre-restart handles stay stale */
    for (uint32_t i = 0U; i < DEVMGR_MAX_DEVICES; i++) {
        g_slot_generations[i]++;
        if (g_slot_generations[i] == 0U) {
            g_slot_generations[i] = 1U;
        }
    }
    g_next_registry_id = 1U;
    devmgr_memzero(g_unreleased_caps, sizeof(g_unreleased_caps));
    g_unreleased_caps_count = 0U;
    devmgr_memzero(&g_backend_ops, sizeof(g_backend_ops));
    devmgr_memzero(&g_authority_ops, sizeof(g_authority_ops));
    g_authority_ops.authorize = default_authorize;
    g_authority_ops.release_cap = default_release_cap;
}

void devmgr_set_driver_backend_ops(const devmgr_driver_backend_ops_t *ops) {
    if (!ops) {
        devmgr_memzero(&g_backend_ops, sizeof(g_backend_ops));
        return;
    }
    g_backend_ops = *ops;
}

void devmgr_set_authority_ops(const devmgr_authority_ops_t *ops) {
    devmgr_memzero(&g_authority_ops, sizeof(g_authority_ops));
    if (ops) {
        g_authority_ops = *ops;
    }
    if (!g_authority_ops.authorize) {
        g_authority_ops.authorize = default_authorize;
    }
    if (!g_authority_ops.release_cap) {
        g_authority_ops.release_cap = default_release_cap;
    }
}

uint32_t devmgr_get_active_device_count(void) {
    uint32_t count = 0U;
    for (uint32_t i = 0U; i < DEVMGR_MAX_DEVICES; i++) {
        if (g_devices[i].in_use) {
            count++;
        }
    }
    return count;
}

uint32_t devmgr_get_unreleased_caps_count(void) {
    return g_unreleased_caps_count;
}

static devmgr_device_t *find_device_by_identity(uint32_t bus, uint32_t device_id) {
    for (uint32_t i = 0U; i < DEVMGR_MAX_DEVICES; i++) {
        if (g_devices[i].in_use && g_devices[i].bus == bus && g_devices[i].device_id == device_id) {
            return &g_devices[i];
        }
    }
    return NULL;
}

static devmgr_device_t *find_device_by_registry_id(uint32_t id, uint32_t *out_slot_index) {
    if (id == 0U) {
        return NULL;
    }
    for (uint32_t i = 0U; i < DEVMGR_MAX_DEVICES; i++) {
        if (g_devices[i].in_use && g_devices[i].registry_id == id) {
            if (out_slot_index) {
                *out_slot_index = i;
            }
            return &g_devices[i];
        }
    }
    return NULL;
}

bool devmgr_lookup_device_view(uint32_t registry_id, devmgr_device_view_t *out_view) {
    if (!out_view) {
        return false;
    }
    devmgr_device_t *dev = find_device_by_registry_id(registry_id, NULL);
    if (!dev) {
        return false;
    }
    devmgr_fill_view(dev, out_view);
    return true;
}

static devmgr_device_t *allocate_device(void) {
    for (uint32_t i = 0U; i < DEVMGR_MAX_DEVICES; i++) {
        if (!g_devices[i].in_use) {
            devmgr_memzero(&g_devices[i], sizeof(g_devices[i]));
            g_slot_generations[i]++;
            if (g_slot_generations[i] == 0U) {
                g_slot_generations[i] = 1U;
            }
            if (g_next_registry_id == 0U) {
                g_next_registry_id = 1U;
            }
            g_devices[i].in_use = true;
            g_devices[i].registry_id = g_next_registry_id++;
            g_devices[i].generation = g_slot_generations[i];
            g_devices[i].state = DEVMGR_STATE_DISCOVERED;
            g_devices[i].binding_state = DEVMGR_BINDING_UNBOUND;
            return &g_devices[i];
        }
    }
    return NULL;
}

static bharat_status_t authorize_request(const bh_msg_t *msg,
                                         uint32_t opcode,
                                         uint32_t target_registry_id,
                                         uint64_t required_rights,
                                         uint64_t *out_principal_id) {
    bharat_status_t (*auth_fn)(void *, const bh_ipc_receive_envelope_v1_t *, uint32_t, uint32_t, uint64_t, uint64_t *) =
        g_authority_ops.authorize ? g_authority_ops.authorize : default_authorize;
    return auth_fn(g_authority_ops.ctx, &msg->envelope, opcode, target_registry_id, required_rights, out_principal_id);
}

static bool has_reply_cap(const bh_ipc_receive_envelope_v1_t *env) {
    return env &&
           (env->valid_fields & BH_IPC_ENVELOPE_F_REPLY_SEND_CAP) != 0U &&
           env->reply_send_cap != 0U;
}

static void send_reply_and_cleanup(const bh_msg_t *msg,
                                   bharat_status_t status,
                                   const void *payload,
                                   uint32_t payload_size) {
    if (has_reply_cap(&msg->envelope)) {
        bharat_ipc_msg_header_t reply_hdr;
        devmgr_memzero(&reply_hdr, sizeof(reply_hdr));
        reply_hdr.header_version = BHARAT_IPC_HEADER_VERSION_V1;
        reply_hdr.service_id = DEVMGR_SERVICE_ID;
        reply_hdr.interface_version = DEVMGR_INTERFACE_VERSION_V1;
        reply_hdr.opcode = msg->header.opcode;
        reply_hdr.status = status;
        reply_hdr.message_id = msg->header.message_id;
        reply_hdr.payload_size = payload ? payload_size : 0U;
        (void)bharat_ipc_send_ex((bharat_ipc_endpoint_t)msg->envelope.reply_send_cap,
                                 &reply_hdr,
                                 payload,
                                 0U);
        devmgr_release_cap(msg->envelope.reply_send_cap);
    }

    if ((msg->envelope.valid_fields & BH_IPC_ENVELOPE_F_AUTHORITY_CAP) != 0U &&
        msg->envelope.authority_cap != 0U) {
        devmgr_release_cap(msg->envelope.authority_cap);
    }
}

static bharat_status_t check_generation(const devmgr_device_t *dev, uint32_t expected_generation) {
    if (expected_generation != 0U && dev->generation != expected_generation) {
        return BHARAT_STATUS_ERR_BAD_STATE;
    }
    return BHARAT_STATUS_OK;
}

static bharat_status_t handle_hotplug(const bh_msg_t *msg, devmgr_resp_hotplug_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_hotplug_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(msg, DEVMGR_OP_HOTPLUG_DEVICE, 0U, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    const devmgr_req_hotplug_t *req = (const devmgr_req_hotplug_t *)msg->payload;

    if (req->origin != DEVMGR_ORIGIN_PHYSICAL && req->origin != DEVMGR_ORIGIN_SIMULATED) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    char clean_name[DEVMGR_NAME_MAX];
    char clean_compat[DEVMGR_COMPAT_MAX];
    if (!devmgr_copy_ascii_field(clean_name, sizeof(clean_name), req->name, sizeof(req->name), false) ||
        !devmgr_copy_ascii_field(clean_compat, sizeof(clean_compat), req->compatible, sizeof(req->compatible), true)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    if (find_device_by_identity(req->bus, req->device_id) != NULL) {
        resp->status = BHARAT_STATUS_ERR_ALREADY_EXISTS;
        return resp->status;
    }

    devmgr_device_t *dev = allocate_device();
    if (!dev) {
        resp->status = BHARAT_STATUS_ERR_NO_MEMORY;
        return resp->status;
    }

    dev->bus = req->bus;
    dev->device_id = req->device_id;
    dev->vendor_id = req->vendor_id;
    dev->class_id = req->class_id;
    dev->origin = req->origin;
    dev->flags = req->flags;
    dev->owner_process_id = principal;
    for (size_t i = 0U; i < DEVMGR_NAME_MAX; i++) {
        dev->name[i] = clean_name[i];
    }
    for (size_t i = 0U; i < DEVMGR_COMPAT_MAX; i++) {
        dev->compatible[i] = clean_compat[i];
    }

    /* DISCOVERED -> AVAILABLE once descriptor validation passes */
    dev->state = DEVMGR_STATE_AVAILABLE;

    resp->status = BHARAT_STATUS_OK;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    return BHARAT_STATUS_OK;
}

static bharat_status_t handle_bind(const bh_msg_t *msg, devmgr_resp_status_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_bind_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_bind_t *req = (const devmgr_req_bind_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_BIND_DRIVER, req->device_registry_id, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    char clean_driver[DEVMGR_DRIVER_NAME_MAX];
    if (!devmgr_copy_ascii_field(clean_driver, sizeof(clean_driver),
                                 req->driver_name, sizeof(req->driver_name), false)) {
        resp->status = BHARAT_IPC_STATUS_ERR_INVALID;
        return resp->status;
    }

    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, NULL);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    if (dev->state != DEVMGR_STATE_AVAILABLE) {
        resp->status = BHARAT_STATUS_ERR_BAD_STATE;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    /* Fail closed: never simulate driver binding when no backend is installed */
    if (!g_backend_ops.bind) {
        resp->status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    dev->state = DEVMGR_STATE_BINDING;
    dev->binding_state = DEVMGR_BINDING_IN_PROGRESS;

    devmgr_device_view_t view;
    devmgr_fill_view(dev, &view);

    bharat_status_t rc = g_backend_ops.bind(g_backend_ops.ctx, &view, clean_driver);
    if (rc == BHARAT_STATUS_OK) {
        for (size_t i = 0U; i < DEVMGR_DRIVER_NAME_MAX; i++) {
            dev->bound_driver[i] = clean_driver[i];
        }
        dev->bound_owner_process_id = principal;
        dev->binding_state = DEVMGR_BINDING_BOUND;
        dev->state = DEVMGR_STATE_BOUND;
    } else if (rc == BHARAT_IPC_STATUS_ERR_UNSUPPORTED) {
        /* Unsupported binding rolls back cleanly to AVAILABLE */
        dev->bound_driver[0] = '\0';
        dev->bound_owner_process_id = 0U;
        dev->binding_state = DEVMGR_BINDING_UNBOUND;
        dev->state = DEVMGR_STATE_AVAILABLE;
    } else {
        /* Failed driver bind rolls back binding metadata and marks FAILED */
        dev->bound_driver[0] = '\0';
        dev->bound_owner_process_id = 0U;
        dev->binding_state = DEVMGR_BINDING_FAILED;
        dev->last_fault_code = rc;
        dev->fault_count++;
        dev->state = DEVMGR_STATE_FAILED;
    }

    resp->status = rc;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    return rc;
}

static bharat_status_t handle_unbind(const bh_msg_t *msg, devmgr_resp_status_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_device_op_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_device_op_t *req = (const devmgr_req_device_op_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_UNBIND_DRIVER, req->device_registry_id, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, NULL);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    if (dev->state != DEVMGR_STATE_BOUND) {
        resp->status = BHARAT_STATUS_ERR_BAD_STATE;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    if (!g_backend_ops.unbind) {
        resp->status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    devmgr_device_view_t view;
    devmgr_fill_view(dev, &view);
    bharat_status_t rc = g_backend_ops.unbind(g_backend_ops.ctx, &view, dev->bound_driver);
    if (rc == BHARAT_STATUS_OK) {
        dev->bound_driver[0] = '\0';
        dev->bound_owner_process_id = 0U;
        dev->binding_state = DEVMGR_BINDING_UNBOUND;
        dev->state = DEVMGR_STATE_AVAILABLE;
    } else if (rc != BHARAT_IPC_STATUS_ERR_UNSUPPORTED) {
        dev->last_fault_code = rc;
        dev->fault_count++;
        dev->state = DEVMGR_STATE_FAILED;
        dev->binding_state = DEVMGR_BINDING_FAILED;
    }

    resp->status = rc;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    return rc;
}

static bharat_status_t handle_remove(const bh_msg_t *msg, devmgr_resp_status_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_remove_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_remove_t *req = (const devmgr_req_remove_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_REMOVE_DEVICE, req->device_registry_id, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    uint32_t slot_idx = 0U;
    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, &slot_idx);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    if (dev->state != DEVMGR_STATE_AVAILABLE &&
        dev->state != DEVMGR_STATE_BOUND &&
        dev->state != DEVMGR_STATE_FAILED &&
        dev->state != DEVMGR_STATE_SUSPENDED) {
        resp->status = BHARAT_STATUS_ERR_BAD_STATE;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    uint32_t removed_id = dev->registry_id;
    uint32_t removed_gen = dev->generation;
    bool was_bound = (dev->bound_driver[0] != '\0');

    dev->state = DEVMGR_STATE_REMOVING;

    /* Release driver resources if bound and a backend unbind callback exists */
    if (was_bound && g_backend_ops.unbind) {
        devmgr_device_view_t view;
        devmgr_fill_view(dev, &view);
        (void)g_backend_ops.unbind(g_backend_ops.ctx, &view, dev->bound_driver);
    }

    /* Revoke device access authority so removed handles retain no stale rights */
    if (g_authority_ops.revoke_device) {
        g_authority_ops.revoke_device(g_authority_ops.ctx, removed_id, removed_gen);
    }

    /* Bump slot generation on removal so stale handles can never alias */
    g_slot_generations[slot_idx]++;
    if (g_slot_generations[slot_idx] == 0U) {
        g_slot_generations[slot_idx] = 1U;
    }

    devmgr_memzero(dev, sizeof(*dev));
    dev->state = DEVMGR_STATE_REMOVED;
    dev->in_use = false;

    resp->status = BHARAT_STATUS_OK;
    resp->device_registry_id = removed_id;
    resp->generation = removed_gen;
    resp->state = DEVMGR_STATE_REMOVED;
    return BHARAT_STATUS_OK;
}

static bharat_status_t handle_suspend(const bh_msg_t *msg, devmgr_resp_status_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_device_op_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_device_op_t *req = (const devmgr_req_device_op_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_SUSPEND_DEVICE, req->device_registry_id, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, NULL);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    if (dev->state != DEVMGR_STATE_BOUND) {
        resp->status = BHARAT_STATUS_ERR_BAD_STATE;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    /* Fail closed when no real power management backend is installed */
    if (!g_backend_ops.suspend) {
        resp->status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    dev->state = DEVMGR_STATE_SUSPENDING;
    devmgr_device_view_t view;
    devmgr_fill_view(dev, &view);

    bharat_status_t rc = g_backend_ops.suspend(g_backend_ops.ctx, &view);
    if (rc == BHARAT_STATUS_OK) {
        dev->state = DEVMGR_STATE_SUSPENDED;
    } else if (rc == BHARAT_IPC_STATUS_ERR_UNSUPPORTED) {
        dev->state = DEVMGR_STATE_BOUND;
    } else {
        dev->last_fault_code = rc;
        dev->fault_count++;
        dev->state = DEVMGR_STATE_FAILED;
        dev->binding_state = DEVMGR_BINDING_FAILED;
    }

    resp->status = rc;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    return rc;
}

static bharat_status_t handle_resume(const bh_msg_t *msg, devmgr_resp_status_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_device_op_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_device_op_t *req = (const devmgr_req_device_op_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_RESUME_DEVICE, req->device_registry_id, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, NULL);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    if (dev->state != DEVMGR_STATE_SUSPENDED) {
        resp->status = BHARAT_STATUS_ERR_BAD_STATE;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    if (!g_backend_ops.resume) {
        resp->status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    dev->state = DEVMGR_STATE_RESUMING;
    devmgr_device_view_t view;
    devmgr_fill_view(dev, &view);

    bharat_status_t rc = g_backend_ops.resume(g_backend_ops.ctx, &view);
    if (rc == BHARAT_STATUS_OK) {
        dev->state = DEVMGR_STATE_BOUND;
    } else if (rc == BHARAT_IPC_STATUS_ERR_UNSUPPORTED) {
        dev->state = DEVMGR_STATE_SUSPENDED;
    } else {
        dev->last_fault_code = rc;
        dev->fault_count++;
        dev->state = DEVMGR_STATE_FAILED;
        dev->binding_state = DEVMGR_BINDING_FAILED;
    }

    resp->status = rc;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    return rc;
}

static bharat_status_t handle_report_fault(const bh_msg_t *msg, devmgr_resp_status_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_device_op_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_device_op_t *req = (const devmgr_req_device_op_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_REPORT_FAULT, req->device_registry_id, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, NULL);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    if (dev->state != DEVMGR_STATE_BOUND &&
        dev->state != DEVMGR_STATE_SUSPENDED &&
        dev->state != DEVMGR_STATE_AVAILABLE) {
        resp->status = BHARAT_STATUS_ERR_BAD_STATE;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    dev->last_fault_code = (req->fault_code != 0) ? req->fault_code : BHARAT_STATUS_ERR_INTERNAL;
    dev->fault_count++;
    dev->state = DEVMGR_STATE_FAILED;
    if (dev->bound_driver[0] != '\0') {
        dev->binding_state = DEVMGR_BINDING_FAILED;
    }

    resp->status = BHARAT_STATUS_OK;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    return BHARAT_STATUS_OK;
}

static bharat_status_t handle_recover(const bh_msg_t *msg, devmgr_resp_status_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_device_op_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_device_op_t *req = (const devmgr_req_device_op_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_RECOVER_DEVICE, req->device_registry_id, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, NULL);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    if (dev->state != DEVMGR_STATE_FAILED) {
        resp->status = BHARAT_STATUS_ERR_BAD_STATE;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    if ((req->op_flags & DEVMGR_OP_FLAG_RESET_HW) != 0U) {
        if (!g_backend_ops.reset) {
            resp->status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
            resp->device_registry_id = dev->registry_id;
            resp->generation = dev->generation;
            resp->state = dev->state;
            return resp->status;
        }
        devmgr_device_view_t view;
        devmgr_fill_view(dev, &view);
        bharat_status_t rc = g_backend_ops.reset(g_backend_ops.ctx, &view);
        if (rc != BHARAT_STATUS_OK) {
            dev->last_fault_code = rc;
            dev->fault_count++;
            resp->status = rc;
            resp->device_registry_id = dev->registry_id;
            resp->generation = dev->generation;
            resp->state = dev->state;
            return rc;
        }
    }

    dev->bound_driver[0] = '\0';
    dev->bound_owner_process_id = 0U;
    dev->binding_state = DEVMGR_BINDING_UNBOUND;
    dev->state = DEVMGR_STATE_AVAILABLE;

    resp->status = BHARAT_STATUS_OK;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    return BHARAT_STATUS_OK;
}

static bharat_status_t handle_reset(const bh_msg_t *msg, devmgr_resp_status_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_device_op_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_device_op_t *req = (const devmgr_req_device_op_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_RESET_DEVICE, req->device_registry_id, BH_CAP_RIGHT_WRITE, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, NULL);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    if (dev->state != DEVMGR_STATE_AVAILABLE &&
        dev->state != DEVMGR_STATE_BOUND &&
        dev->state != DEVMGR_STATE_FAILED) {
        resp->status = BHARAT_STATUS_ERR_BAD_STATE;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    if (!g_backend_ops.reset) {
        resp->status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
        resp->device_registry_id = dev->registry_id;
        resp->generation = dev->generation;
        resp->state = dev->state;
        return resp->status;
    }

    devmgr_device_view_t view;
    devmgr_fill_view(dev, &view);
    bharat_status_t rc = g_backend_ops.reset(g_backend_ops.ctx, &view);
    if (rc == BHARAT_STATUS_OK) {
        if (dev->state == DEVMGR_STATE_FAILED) {
            dev->bound_driver[0] = '\0';
            dev->bound_owner_process_id = 0U;
            dev->binding_state = DEVMGR_BINDING_UNBOUND;
            dev->state = DEVMGR_STATE_AVAILABLE;
        }
    } else if (rc != BHARAT_IPC_STATUS_ERR_UNSUPPORTED) {
        dev->last_fault_code = rc;
        dev->fault_count++;
        dev->state = DEVMGR_STATE_FAILED;
        dev->binding_state = DEVMGR_BINDING_FAILED;
    }

    resp->status = rc;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    return rc;
}

static bharat_status_t handle_query(const bh_msg_t *msg, devmgr_resp_query_t *resp) {
    devmgr_memzero(resp, sizeof(*resp));

    if (!msg->payload || msg->payload_size != sizeof(devmgr_req_device_op_t)) {
        resp->status = BHARAT_IPC_STATUS_ERR_LENGTH;
        return resp->status;
    }

    const devmgr_req_device_op_t *req = (const devmgr_req_device_op_t *)msg->payload;

    uint64_t principal = 0U;
    bharat_status_t auth_st = authorize_request(
        msg, DEVMGR_OP_QUERY_DEVICE, req->device_registry_id, BH_CAP_RIGHT_QUERY, &principal);
    if (auth_st != BHARAT_STATUS_OK) {
        resp->status = auth_st;
        return auth_st;
    }

    devmgr_device_t *dev = find_device_by_registry_id(req->device_registry_id, NULL);
    if (!dev) {
        resp->status = BHARAT_IPC_STATUS_ERR_NOT_FOUND;
        return resp->status;
    }

    bharat_status_t gen_st = check_generation(dev, req->expected_generation);
    if (gen_st != BHARAT_STATUS_OK) {
        resp->status = gen_st;
        return gen_st;
    }

    resp->status = BHARAT_STATUS_OK;
    resp->device_registry_id = dev->registry_id;
    resp->generation = dev->generation;
    resp->state = dev->state;
    resp->bus = dev->bus;
    resp->device_id = dev->device_id;
    resp->vendor_id = dev->vendor_id;
    resp->class_id = dev->class_id;
    resp->origin = dev->origin;
    resp->flags = dev->flags;
    resp->last_fault_code = dev->last_fault_code;
    resp->fault_count = dev->fault_count;
    for (size_t i = 0U; i < DEVMGR_DRIVER_NAME_MAX; i++) {
        resp->bound_driver[i] = dev->bound_driver[i];
    }
    return BHARAT_STATUS_OK;
}

bharat_status_t devmgr_handle_message(bh_service_ctx_t *ctx, const bh_msg_t *msg) {
    if (!ctx || !msg) {
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    devmgr_sweep_unreleased_caps();

    if (msg->header.header_version != BHARAT_IPC_HEADER_VERSION_V1) {
        send_reply_and_cleanup(msg, BHARAT_IPC_STATUS_ERR_VERSION, NULL, 0U);
        return BHARAT_IPC_STATUS_ERR_VERSION;
    }

    if (msg->header.service_id != DEVMGR_SERVICE_ID) {
        send_reply_and_cleanup(msg, BHARAT_IPC_STATUS_ERR_INVALID, NULL, 0U);
        return BHARAT_IPC_STATUS_ERR_INVALID;
    }

    if (msg->payload_size != msg->header.payload_size) {
        send_reply_and_cleanup(msg, BHARAT_IPC_STATUS_ERR_LENGTH, NULL, 0U);
        return BHARAT_IPC_STATUS_ERR_LENGTH;
    }

    bharat_status_t status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;

    switch (msg->header.opcode) {
        case DEVMGR_OP_HOTPLUG_DEVICE: {
            devmgr_resp_hotplug_t resp;
            status = handle_hotplug(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_BIND_DRIVER: {
            devmgr_resp_status_t resp;
            status = handle_bind(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_UNBIND_DRIVER: {
            devmgr_resp_status_t resp;
            status = handle_unbind(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_REMOVE_DEVICE: {
            devmgr_resp_status_t resp;
            status = handle_remove(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_RESET_DEVICE: {
            devmgr_resp_status_t resp;
            status = handle_reset(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_QUERY_DEVICE: {
            devmgr_resp_query_t resp;
            status = handle_query(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_SUSPEND_DEVICE: {
            devmgr_resp_status_t resp;
            status = handle_suspend(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_RESUME_DEVICE: {
            devmgr_resp_status_t resp;
            status = handle_resume(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_REPORT_FAULT: {
            devmgr_resp_status_t resp;
            status = handle_report_fault(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        case DEVMGR_OP_RECOVER_DEVICE: {
            devmgr_resp_status_t resp;
            status = handle_recover(msg, &resp);
            send_reply_and_cleanup(msg, status, &resp, (uint32_t)sizeof(resp));
            return status;
        }
        default: {
            devmgr_resp_status_t resp;
            devmgr_memzero(&resp, sizeof(resp));
            resp.status = BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
            send_reply_and_cleanup(msg, BHARAT_IPC_STATUS_ERR_UNSUPPORTED, &resp, (uint32_t)sizeof(resp));
            return BHARAT_IPC_STATUS_ERR_UNSUPPORTED;
        }
    }
}

bharat_status_t devmgr_poll_once(bharat_ipc_endpoint_t endpoint) {
    bharat_ipc_msg_header_t header;
    bh_ipc_receive_envelope_v1_t env;
    uint8_t req_buf[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];

    devmgr_memzero(&header, sizeof(header));
    devmgr_memzero(&env, sizeof(env));
    devmgr_memzero(req_buf, sizeof(req_buf));

    /* Sleep indefinitely when idle with no pending capability retries */
    const uint64_t timeout =
        (g_unreleased_caps_count == 0U) ? UINT64_MAX : DEVMGR_CAP_RETRY_INTERVAL_TICKS;

    int32_t recv_st = bharat_ipc_recv_envelope_ex(
        endpoint, &header, req_buf, (uint32_t)sizeof(req_buf), timeout, &env);
    if (recv_st != BHARAT_IPC_STATUS_OK) {
        devmgr_sweep_unreleased_caps();
        return recv_st;
    }

    bh_service_ctx_t ctx;
    devmgr_memzero(&ctx, sizeof(ctx));
    ctx.service_id = DEVMGR_SERVICE_ID;
    ctx.endpoint = endpoint;

    bh_msg_t msg = {
        .header = header,
        .envelope = env,
        .payload = req_buf,
        .payload_size = header.payload_size,
    };

    return devmgr_handle_message(&ctx, &msg);
}