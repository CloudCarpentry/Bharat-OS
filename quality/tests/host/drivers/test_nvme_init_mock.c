#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "nvme_core.h"
#include "nvme_regs.h"
#include "nvme_mock.h"

/* The historical mock controller must fail closed: it must not fabricate
 * queue memory or Identify success without a real transport. */

static __attribute__((aligned(8))) uint8_t mock_mmio[4096];

static void mock_write32(volatile uint8_t *base, uint32_t offset, uint32_t value) {
    *(uint32_t *)(base + offset) = value;
}

static void mock_write64(volatile uint8_t *base, uint32_t offset, uint64_t value) {
    *(uint64_t *)(base + offset) = value;
}

int main(void) {
    printf("Running NVMe honest-failure init tests...\n");

    nvme_controller_t ctrl;
    memset(&ctrl, 0, sizeof(ctrl));
    memset(mock_mmio, 0, sizeof(mock_mmio));

    int ret = nvme_controller_init(NULL, mock_mmio);
    assert(ret != 0);
    ret = nvme_controller_init(&ctrl, NULL);
    assert(ret != 0);

    ret = nvme_controller_init(&ctrl, mock_mmio);
    assert(ret != 0);

    mock_write32(mock_mmio, NVME_REG_VS, 0x00010200);
    mock_write64(mock_mmio, NVME_REG_CAP, 0x000000000000FFFFULL);
    mock_write32(mock_mmio, NVME_REG_CC, 0);
    mock_write32(mock_mmio, NVME_REG_CSTS, NVME_CSTS_RDY);

    /* Plausible MMIO is still not a controller binding. */
    ret = nvme_controller_init(&ctrl, mock_mmio);
    assert(ret != 0);
    assert(ctrl.state == 0);

    uint8_t buffer[4096];
    memset(buffer, 0, sizeof(buffer));
    assert(nvme_admin_identify(&ctrl, buffer, sizeof(buffer)) != 0);
    assert(nvme_submit_mock_cmd(&ctrl, 0, 0x01) != 0);

    nvme_controller_shutdown(&ctrl);
    assert(ctrl.state == 0);
    printf("NVMe scaffold correctly fails closed.\n");
    return 0;
}
