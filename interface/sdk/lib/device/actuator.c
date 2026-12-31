#include <bharat/actuator.h>

bh_status_t bh_actuator_open(bh_actuator_type_t type, uint32_t instance,
                             bh_actuator_handle_t *actuator) {
    (void)type;
    (void)instance;
    (void)actuator;
    return BH_ERR_UNSUPPORTED;
}

bh_status_t bh_actuator_write(bh_actuator_handle_t actuator,
                              const bh_actuator_command_t *command) {
    (void)actuator;
    (void)command;
    return BH_ERR_UNSUPPORTED;
}
