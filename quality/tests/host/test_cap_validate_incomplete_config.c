#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <bharat/cap/cap_authz.h>
#include <bharat/cap/cap_validate.h>
#include <bharat/uapi/ipc/status.h>

int main(void) {
    const bharat_cap_scope_t scope = {
        .kind = BHARAT_CAP_SCOPE_OBJECT,
        .scope_id = UINT64_MAX,
    };
    const bharat_cap_object_type_t object_types[] = {
        BHARAT_CAP_OBJ_ENDPOINT,
        BHARAT_CAP_OBJ_PROCESS,
        BHARAT_CAP_OBJ_DEVICE,
        BHARAT_CAP_OBJ_SERVICE,
    };
    const bharat_cap_handle_t handles[] = {
        BHARAT_CAP_INVALID_HANDLE,
        (bharat_cap_handle_t)1U,
        (bharat_cap_handle_t)UINT32_MAX,
    };

    for (size_t h = 0; h < sizeof(handles) / sizeof(handles[0]); ++h) {
        for (size_t t = 0; t < sizeof(object_types) / sizeof(object_types[0]); ++t) {
            bharat_cap_validation_result_t result = {
                .allowed = true,
                .status = BHARAT_CAP_OK,
            };
            bharat_cap_status_t status = bharat_cap_validate(
                handles[h],
                object_types[t],
                UINT64_MAX,
                UINT64_MAX,
                &scope,
                &result);
            assert(status == BHARAT_CAP_UNSUPPORTED);
            assert(!result.allowed);
            assert(result.status == BHARAT_CAP_UNSUPPORTED);
        }
    }

    const bharat_service_authz_desc_t desc = {
        .opcode = 7U,
        .object_type = BHARAT_CAP_OBJ_DEVICE,
        .required_rights = BHARAT_CAP_RIGHT_WRITE,
    };
    assert(bharat_service_dispatch_authorize(
               9U, 7U, &desc, 1U, (bharat_cap_handle_t)1U, 0U) ==
           BHARAT_IPC_STATUS_ERR_PERM);

    puts("capability validation rejects incomplete production configuration");
    return 0;
}
