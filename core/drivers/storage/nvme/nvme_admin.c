#include "nvme_core.h"

/*
 * Legacy admin scaffolding. No controller transport exists in this layer, so
 * these entry points fail closed instead of fabricating Identify data or
 * advancing fake queue pointers.
 */
int nvme_admin_identify(nvme_controller_t *ctrl, void *buffer, size_t len) {
    (void)ctrl;
    (void)buffer;
    (void)len;
    return -1;
}

int nvme_submit_mock_cmd(nvme_controller_t *ctrl, uint32_t qid, uint8_t opcode) {
    (void)ctrl;
    (void)qid;
    (void)opcode;
    return -1;
}
