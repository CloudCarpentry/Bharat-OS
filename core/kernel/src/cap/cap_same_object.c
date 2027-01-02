#include "cap_internal.h"
#include "ipc_endpoint.h"
#include "syscall/usercopy.h"
#include <bharat/uapi/syscall_args.h>

/* A denial is an answer here and no attempt to use something, so it is not logged: clients
 * could fill the log of a service with it. */
kstatus_t cap_same_object_invoke(capability_table_t *table, uint64_t requester_pid,
                                 uint32_t own_cap, uintptr_t request, uintptr_t reserved) {
    bh_cap_same_object_t req;
    if (reserved != 0U) {
        return K_ERR_INVALID_ARG;
    }
    if (bh_copy_from_user(&req, (const void *)request, sizeof(req)) != BH_OK) {
        return K_ERR_FAULT; /* also if nothing is mapped there, or a kernel address is given */
    }
    if (req.version != BH_CAP_SAME_OBJECT_VERSION || req.struct_size != sizeof(req) ||
        req.flags != 0U) {
        return K_ERR_INVALID_ARG;
    }

    const cap_same_object_request_t compare = {
        .own_cap = own_cap, .presented_cap = req.presented_cap,
        .required_rights = req.required_rights, .requester_pid = requester_pid,
    };
    cap_type_t type = CAP_TYPE_NONE;
    uint64_t object = 0;
    const kstatus_t status = cap_same_object(table, &compare, &type, &object);
    /* A process exists as long as a capability to it, but a send capability can outlive the
     * endpoint. That never opens again, so this may come after the comparison. */
    if (status == K_OK && type == CAP_TYPE_ENDPOINT && ipc_endpoint_probe(object) != K_OK) {
        return K_ERR_DENIED;
    }
    return status;
}
