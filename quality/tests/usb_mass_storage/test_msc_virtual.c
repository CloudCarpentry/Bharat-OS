// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "msc_test_fixtures.h"
#include "usb_msc_block.h"
#include "usb_msc_scsi.h"

static void test_verified_image_reads_and_noncontiguous(void)
{
    static msc_test_env_t env;
    bh_usb_msc_block_adapter_t adapter;
    bh_usb_msc_block_config_t cfg;
    memset(&adapter, 0, sizeof(adapter));
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    cfg.bot = &env.bot;
    cfg.lun = 0u;
    cfg.device_id = 20u;
    cfg.scratch = env.scratch;
    cfg.scratch_size = sizeof(env.scratch);
    cfg.max_transfer_bytes = 2048u;
    cfg.allow_writes = false;
    assert(bh_usb_msc_block_attach(&adapter, &cfg, NULL) == BH_USB_MSC_STATUS_OK);

    uint8_t blocks[4][512];
    for (size_t i = 0u; i < 4u; i++) {
        memset(blocks[i], 0, 512u);
    }
    const uint64_t lbs[4] = { 0u, 7u, 17u, 31u };
    for (size_t i = 0u; i < 4u; i++) {
        io_sg_entry_t seg = {
            .phys_addr = (uint64_t)(uintptr_t)blocks[i],
            .length = 512u
        };
        io_request_t req;
        memset(&req, 0, sizeof(req));
        req.id = 100u + (uint64_t)i;
        req.device_id = 20u;
        req.opcode = IO_OP_READ;
        req.lba = lbs[i];
        req.block_count = 1u;
        req.segments = &seg;
        req.segment_count = 1u;
        assert(bh_usb_msc_block_submit(&adapter, &req) == BH_USB_MSC_STATUS_OK);
        io_completion_t comp;
        uint32_t count = 0u;
        assert(bh_usb_msc_block_poll(&adapter, &comp, 1u, &count) ==
               BH_USB_MSC_STATUS_OK);
        assert(count == 1u && comp.status == IO_STATUS_OK);
        for (size_t b = 0u; b < 512u; b++) {
            uint8_t expected = msc_test_reference_byte((size_t)lbs[i] * 512u + b);
            assert(blocks[i][b] == expected);
        }
    }
    bh_usb_msc_block_detach(&adapter);
}

static void test_all_fault_injections(void)
{
    static msc_test_env_t env;
    uint8_t out[512];
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);

    /* Invalid status signature. */
    env.vdev.inject_invalid_csw_signature = true;
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) ==
           BH_USB_MSC_ERR_BAD_SIGNATURE);
    /* Incorrect command tag. */
    env.vdev.inject_wrong_csw_tag = true;
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_ERR_BAD_TAG);
    /* Invalid residue. */
    env.vdev.inject_invalid_residue = true;
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_ERR_BAD_RESIDUE);
    /* Short transfer. */
    env.vdev.inject_short_transfer = true;
    env.vdev.short_transfer_bytes = 32u;
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 1u, 512u, out, 512u) ==
           BH_USB_MSC_ERR_INCOMPLETE);
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_STATUS_OK);
    /* Endpoint stall on data phase triggers reset recovery. */
    env.vdev.inject_stall_next = true;
    env.vdev.inject_stall_phase = BH_USB_MSC_STALL_PHASE_DATA;
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 1u, 512u, out, 512u) ==
           BH_USB_MSC_ERR_STALLED);
    assert(env.vdev.resets >= 1u);
    /* Device not ready and medium not present. */
    env.vdev.target.not_ready = true;
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_ERR_NOT_READY);
    env.vdev.target.not_ready = false;
    env.vdev.target.medium_present = false;
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) ==
           BH_USB_MSC_ERR_MEDIUM_NOT_PRESENT);
    env.vdev.target.medium_present = true;
    /* Disconnect during transfer, then reconnect and read. */
    env.vdev.inject_disconnect_next = true;
    env.vdev.inject_disconnect_phase = BH_USB_MSC_STALL_PHASE_DATA;
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 1u, 512u, out, 512u) ==
           BH_USB_MSC_ERR_DISCONNECTED);
    assert(!env.vdev.connected);
    assert(bh_usb_msc_virtual_reconnect(&env.vdev) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_bot_on_reconnect(&env.bot) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 4u, 1u, 512u, out, 512u) ==
           BH_USB_MSC_STATUS_OK);
    for (size_t i = 0u; i < 512u; i++) {
        assert(out[i] == msc_test_reference_byte(4u * 512u + i));
    }
    /* Reset during transfer. */
    env.vdev.inject_reset_next = true;
    env.vdev.inject_reset_phase = BH_USB_MSC_STALL_PHASE_DATA;
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 1u, 512u, out, 512u) ==
           BH_USB_MSC_ERR_RESET);
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_STATUS_OK);
    /* Command timeout on an asynchronous transfer. */
    msc_test_env_set_async(&env, UINT64_C(10000000000), false);
    {
        uint8_t cdb[16];
        bh_usb_msc_command_t cmd;
        assert(bh_usb_msc_scsi_build_test_unit_ready(cdb) == BH_USB_MSC_STATUS_OK);
        memset(&cmd, 0, sizeof(cmd));
        cmd.cdb = cdb;
        cmd.cdb_length = 6u;
        cmd.data_direction = BH_USB_MSC_DIR_NONE;
        assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_IN_PROGRESS);
        bh_usb_msc_virtual_advance_ns(&env.vdev, UINT64_C(2000000000));
        assert(bh_usb_msc_virtual_step(&env.vdev, &env.bot) == BH_USB_MSC_ERR_TIMEOUT);
        assert(bh_usb_msc_bot_last_result(&env.bot)->status == BH_USB_MSC_ERR_TIMEOUT);
    }
    msc_test_env_set_async(&env, 0u, false);
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_STATUS_OK);
    /* Write-protected media. */
    env.vdev.target.write_protected = true;
    memset(out, 0x11, sizeof(out));
    assert(bh_usb_msc_scsi_write_blocks(&env.bot, 0u, 0u, 1u, 512u, out, 512u) ==
           BH_USB_MSC_ERR_WRITE_PROTECTED);
    assert(bh_usb_msc_scsi_read_blocks(&env.bot, 0u, 0u, 1u, 512u, out, 512u) ==
           BH_USB_MSC_STATUS_OK);
    env.vdev.target.write_protected = false;
    /* Stale completion after disconnect is ignored. */
    msc_test_env_set_async(&env, 1u, false);
    {
        uint8_t cdb[16];
        bh_usb_msc_command_t cmd;
        assert(bh_usb_msc_scsi_build_test_unit_ready(cdb) == BH_USB_MSC_STATUS_OK);
        memset(&cmd, 0, sizeof(cmd));
        cmd.cdb = cdb;
        cmd.cdb_length = 6u;
        cmd.data_direction = BH_USB_MSC_DIR_NONE;
        assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_IN_PROGRESS);
        bh_usb_msc_virtual_advance_ns(&env.vdev, 10u);
        bh_usb_msc_completion_t comp;
        assert(bh_usb_msc_virtual_take_completion(&env.vdev, env.vdev.now_ns, &comp));
        bh_usb_msc_bot_on_disconnect(&env.bot);
        uint64_t stale_before = env.bot.stale_completions;
        assert(bh_usb_msc_bot_on_completion(&env.bot, &comp) == BH_USB_MSC_ERR_STALE);
        assert(env.bot.stale_completions == stale_before + 1u);
        assert(bh_usb_msc_virtual_reconnect(&env.vdev) == BH_USB_MSC_STATUS_OK);
        assert(bh_usb_msc_bot_on_reconnect(&env.bot) == BH_USB_MSC_STATUS_OK);
    }
    msc_test_env_set_async(&env, 0u, false);
    assert(bh_usb_msc_scsi_test_unit_ready(&env.bot, 0u) == BH_USB_MSC_STATUS_OK);
}

static void test_multiple_independent_contexts(void)
{
    static msc_test_env_t env_a;
    static msc_test_env_t env_b;
    bh_usb_msc_block_adapter_t a;
    bh_usb_msc_block_adapter_t b;
    bh_usb_msc_block_config_t ca;
    bh_usb_msc_block_config_t cb;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    assert(msc_test_env_init(&env_a, false, true) == BH_USB_MSC_STATUS_OK);
    assert(msc_test_env_init(&env_b, false, true) == BH_USB_MSC_STATUS_OK);
    /* Give each synthetic disk a different image. */
    for (size_t i = 0u; i < sizeof(env_b.disk); i++) {
        env_b.disk[i] = (uint8_t)(msc_test_reference_byte(i) ^ 0x5Au);
    }
    ca.bot = &env_a.bot;
    ca.lun = 0u;
    ca.device_id = 31u;
    ca.scratch = env_a.scratch;
    ca.scratch_size = sizeof(env_a.scratch);
    ca.max_transfer_bytes = 2048u;
    ca.allow_writes = true;
    cb = ca;
    cb.bot = &env_b.bot;
    cb.device_id = 32u;
    cb.scratch = env_b.scratch;
    cb.scratch_size = sizeof(env_b.scratch);
    assert(bh_usb_msc_block_attach(&a, &ca, NULL) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_attach(&b, &cb, NULL) == BH_USB_MSC_STATUS_OK);

    uint8_t buf_a[512];
    uint8_t buf_b[512];
    uint8_t new_a[512];
    uint8_t new_b[512];
    for (size_t i = 0u; i < 512u; i++) {
        new_a[i] = (uint8_t)(0xA0u + (i & 0x0Fu));
        new_b[i] = (uint8_t)(0x50u + (i & 0x0Fu));
    }
    io_sg_entry_t seg_a = { .phys_addr = (uint64_t)(uintptr_t)new_a, .length = 512u };
    io_sg_entry_t seg_b = { .phys_addr = (uint64_t)(uintptr_t)new_b, .length = 512u };
    io_request_t req;
    io_completion_t comp;
    uint32_t count = 0u;
    memset(&req, 0, sizeof(req));
    req.device_id = 31u;
    req.opcode = IO_OP_WRITE;
    req.lba = 1u;
    req.block_count = 1u;
    req.segments = &seg_a;
    req.segment_count = 1u;
    req.id = 1u;
    assert(bh_usb_msc_block_submit(&a, &req) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_poll(&a, &comp, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK);
    req.device_id = 32u;
    req.segments = &seg_b;
    req.id = 2u;
    assert(bh_usb_msc_block_submit(&b, &req) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_poll(&b, &comp, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK);

    /* Read each context and verify there is no cross-talk. */
    io_sg_entry_t ra = { .phys_addr = (uint64_t)(uintptr_t)buf_a, .length = 512u };
    io_sg_entry_t rb = { .phys_addr = (uint64_t)(uintptr_t)buf_b, .length = 512u };
    memset(&req, 0, sizeof(req));
    req.device_id = 31u;
    req.opcode = IO_OP_READ;
    req.lba = 1u;
    req.block_count = 1u;
    req.segments = &ra;
    req.segment_count = 1u;
    req.id = 3u;
    assert(bh_usb_msc_block_submit(&a, &req) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_poll(&a, &comp, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK);
    req.device_id = 32u;
    req.segments = &rb;
    req.id = 4u;
    assert(bh_usb_msc_block_submit(&b, &req) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_poll(&b, &comp, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK);
    assert(memcmp(buf_a, new_a, 512u) == 0);
    assert(memcmp(buf_b, new_b, 512u) == 0);
    assert(memcmp(buf_a, buf_b, 512u) != 0);
    assert(memcmp(&env_a.disk[512], new_a, 512u) == 0);
    assert(memcmp(&env_b.disk[512], new_b, 512u) == 0);
    bh_usb_msc_block_detach(&a);
    /* Detaching A does not disturb B. */
    memset(buf_b, 0, sizeof(buf_b));
    assert(bh_usb_msc_block_submit(&b, &req) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_poll(&b, &comp, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK);
    assert(memcmp(buf_b, new_b, 512u) == 0);
    bh_usb_msc_block_detach(&b);
}

int main(void)
{
    test_verified_image_reads_and_noncontiguous();
    test_all_fault_injections();
    test_multiple_independent_contexts();
    printf("PASS: test_msc_virtual\n");
    return 0;
}
