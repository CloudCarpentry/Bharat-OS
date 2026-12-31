#include <bharat/actuator.h>
#include <bharat/os.h>

/* HOST-runnable example. The v0.1 HOST SDK has no actuator backend, so it
 * reports BH_ERR_UNSUPPORTED. This is not native runtime execution. */
int main(void) {
    bh_actuator_handle_t actuator = 0u;
    if (bh_actuator_open(BH_ACTUATOR_MOTOR, 0u, &actuator) == BH_ERR_UNSUPPORTED)
        return bh_log("actuator: unavailable on hosted v0.1 backend\n") != BH_OK;
    if (actuator == 0u)
        return 1;
    bh_actuator_command_t command = {
        .abi_version = BH_ACTUATOR_ABI_VERSION,
        .flags = BH_ACTUATOR_COMMAND_NORMALIZED,
        .request_id = 1u,
        .value = 0.25f,
        .reserved = 0u,
    };
    if (bh_actuator_write(actuator, &command) == BH_ERR_UNSUPPORTED)
        return bh_log("actuator: command unavailable on hosted v0.1 backend\n") != BH_OK;
    return 0;
}
