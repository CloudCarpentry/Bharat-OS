#ifndef MOCK_SAME_OBJECT_H
#define MOCK_SAME_OBJECT_H

/* The kernel as the basic services see it when they ask about a capability (ADR-056). A handle
 * names an object and has rights until it is closed or revoked, and an object can end. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include <bharat/uapi/capability/rights.h>
#include <ipc_user.h>

#define MOCK_CAPS 1024U

typedef struct {
    uint32_t object; /* 0: the handle names nothing */
    uint64_t rights;
} mock_cap_t;

/* Weak, so that all files of a test share them */
__attribute__((weak)) mock_cap_t g_mock_caps[MOCK_CAPS];
__attribute__((weak)) uint32_t g_mock_closed; /* handles that were closed and named something */

static inline uint32_t mock_cap(uint32_t handle, uint32_t object, uint64_t rights) {
    assert(handle != 0U && handle < MOCK_CAPS);
    g_mock_caps[handle] = (mock_cap_t){.object = object, .rights = rights};
    return handle;
}

static inline void mock_revoke(uint32_t handle) { g_mock_caps[handle].object = 0U; }

static inline void mock_end_object(uint32_t object) {
    for (uint32_t i = 0; i < MOCK_CAPS; ++i)
        if (g_mock_caps[i].object == object) g_mock_caps[i].object = 0U;
}

static inline long mock_invoke(const bharat_sys_cap_invoke_args_t *args) {
    assert(args->cap_id < MOCK_CAPS);
    mock_cap_t *own = &g_mock_caps[args->cap_id];
    if (args->opcode == BH_CAP_OP_CLOSE) {
        if (own->object == 0U) return -1;
        own->object = 0U;
        ++g_mock_closed;
        return 0;
    }
    assert(args->opcode == BH_CAP_OP_SAME_OBJECT && args->arg1 == 0U);
    const bh_cap_same_object_t *request = (const void *)(uintptr_t)args->arg0;
    assert(request->version == BH_CAP_SAME_OBJECT_VERSION && request->flags == 0U &&
           request->struct_size == sizeof(*request) && request->required_rights != 0U &&
           request->presented_cap < MOCK_CAPS);
    const mock_cap_t *presented = &g_mock_caps[request->presented_cap];
    return own->object != 0U && own->object == presented->object &&
           (presented->rights & request->required_rights) == request->required_rights ? 0 : -1;
}

#endif
