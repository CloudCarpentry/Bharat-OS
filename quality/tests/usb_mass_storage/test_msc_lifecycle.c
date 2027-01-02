// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "msc_test_fixtures.h"
#include "usb_msc_block.h"

int main(void)
{
    static msc_test_env_t env;
    bh_usb_msc_block_adapter_t adapter;
    bh_usb_msc_block_config_t cfg;
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    memset(&adapter, 0, sizeof(adapter));
    cfg.bot = &env.bot;
    cfg.lun = 0u;
    cfg.device_id = 40u;
    cfg.scratch = env.scratch;
    cfg.scratch_size = sizeof(env.scratch);
    cfg.max_transfer_bytes = 2048u;
    cfg.allow_writes = false;

    uint64_t lifecycle_ops = 0u;
    uint64_t reads = 0u;
    uint64_t last_generation = bh_usb_msc_block_generation(&adapter);
    uint8_t buf[512];
    io_sg_entry_t seg = { .phys_addr = (uint64_t)(uintptr_t)buf, .length = 512u };

    for (uint32_t i = 0u; i < 10000u; i++) {
        assert(bh_usb_msc_block_attach(&adapter, &cfg, NULL) == BH_USB_MSC_STATUS_OK);
        lifecycle_ops++; /* attach */
        assert(bh_usb_msc_block_generation(&adapter) != last_generation);
        last_generation = bh_usb_msc_block_generation(&adapter);
        if ((i % 100u) == 0u) {
            io_request_t req;
            memset(&req, 0, sizeof(req));
            req.id = (uint64_t)i + 1u;
            req.device_id = 40u;
            req.opcode = IO_OP_READ;
            req.lba = i % MSC_TEST_BLOCK_COUNT;
            req.block_count = 1u;
            req.segments = &seg;
            req.segment_count = 1u;
            assert(bh_usb_msc_block_submit(&adapter, &req) == BH_USB_MSC_STATUS_OK);
            io_completion_t comp;
            uint32_t count = 0u;
            assert(bh_usb_msc_block_poll(&adapter, &comp, 1u, &count) ==
                   BH_USB_MSC_STATUS_OK);
            assert(count == 1u && comp.status == IO_STATUS_OK);
            uint64_t lba = i % MSC_TEST_BLOCK_COUNT;
            for (size_t b = 0u; b < 512u; b++) {
                assert(buf[b] == msc_test_reference_byte((size_t)lba * 512u + b));
            }
            reads++;
        }
        bh_usb_msc_block_detach(&adapter);
        lifecycle_ops++; /* detach */
    }
    assert(lifecycle_ops >= 20000u);
    assert(bh_usb_msc_bot_last_result(&env.bot) != NULL);
    printf("PASS: test_msc_lifecycle (%llu lifecycle ops, %llu reads)\n",
           (unsigned long long)lifecycle_ops, (unsigned long long)reads);
    return 0;
}
