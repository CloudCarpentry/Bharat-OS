#include <bharat/capability.h>
#include <bharat/os.h>

/* HOST-runnable example. Capability query is unavailable in SDK v0.1. */
int main(void) {
    bh_cap_info_t info = {.struct_size = sizeof(info)};
    if (bh_cap_query(1u, &info) == BH_ERR_UNSUPPORTED)
        return bh_log("capability: unavailable on hosted v0.1 backend\n") != BH_OK;
    return 0;
}
