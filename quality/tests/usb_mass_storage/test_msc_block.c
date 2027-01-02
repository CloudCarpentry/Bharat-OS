// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "msc_test_fixtures.h"
#include "usb_msc_block.h"

static void test_attach_geometry_and_caps(void)
{
    static msc_test_env_t env;
    bh_usb_msc_block_adapter_t adapter;
    bh_usb_msc_geometry_t geom;
    bh_usb_msc_block_config_t cfg;
    memset(&adapter, 0, sizeof(adapter));
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    cfg.bot = &env.bot;
    cfg.lun = 0u;
    cfg.device_id = 7u;
    cfg.scratch = env.scratch;
    cfg.scratch_size = sizeof(env.scratch);
    cfg.max_transfer_bytes = 2048u;
    cfg.allow_writes = false;
    assert(bh_usb_msc_block_attach(&adapter, &cfg, &geom) == BH_USB_MSC_STATUS_OK);
    assert(geom.block_size == MSC_TEST_BLOCK_SIZE);
    assert(geom.block_count == MSC_TEST_BLOCK_COUNT);
    assert(geom.capacity_bytes == MSC_TEST_DISK_BYTES);
    assert(geom.read_only);
    assert(geom.removable);
    assert(geom.device_type == 0u);
    assert(strcmp(geom.vendor, "BHARAT") == 0);
    assert(strcmp(geom.product, "USB MSC DISK") == 0);
    assert(strcmp(geom.revision, "0001") == 0);
    assert(bh_usb_msc_block_generation(&adapter) == 1u);
    assert(bh_usb_msc_block_geometry(&adapter) != NULL);

    const block_driver_ops_t *ops = bh_usb_msc_block_driver_ops();
    io_device_caps_t caps;
    assert(ops->probe(&adapter) == IO_STATUS_OK);
    assert(ops->start(&adapter) == IO_STATUS_OK);
    assert(ops->stop(&adapter) == IO_STATUS_OK);
    assert(ops->get_caps(&adapter, &caps) == IO_STATUS_OK);
    assert(caps.logical_block_size == MSC_TEST_BLOCK_SIZE);
    assert(caps.physical_block_size == MSC_TEST_BLOCK_SIZE);
    assert(caps.capacity_bytes == MSC_TEST_DISK_BYTES);
    assert(caps.read_only);
    assert(caps.removable);
    assert(caps.flush_supported);
    assert(caps.polling_supported);
    assert(ops->get_caps(&adapter, NULL) == IO_STATUS_INVALID_ARGUMENT);

    /* Second attach without detach is rejected. */
    assert(bh_usb_msc_block_attach(&adapter, &cfg, &geom) == BH_USB_MSC_ERR_BAD_STATE);
    bh_usb_msc_block_detach(&adapter);
    assert(bh_usb_msc_block_generation(&adapter) == 2u);
    assert(!adapter.attached);
}

static void test_reads_ranges_and_readonly(void)
{
    static msc_test_env_t env;
    bh_usb_msc_block_adapter_t adapter;
    bh_usb_msc_block_config_t cfg;
    memset(&adapter, 0, sizeof(adapter));
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    cfg.bot = &env.bot;
    cfg.lun = 0u;
    cfg.device_id = 7u;
    cfg.scratch = env.scratch;
    cfg.scratch_size = sizeof(env.scratch);
    cfg.max_transfer_bytes = 2048u;
    cfg.allow_writes = false;
    assert(bh_usb_msc_block_attach(&adapter, &cfg, NULL) == BH_USB_MSC_STATUS_OK);
    const block_driver_ops_t *ops = bh_usb_msc_block_driver_ops();
    io_channel_config_t chcfg = { 0u, 1u, true };
    void *channel = NULL;
    assert(ops->open_channel(&adapter, &chcfg, &channel) == IO_STATUS_OK);
    assert(channel == &adapter);
    assert(ops->open_channel(&adapter, &chcfg, &channel) == IO_STATUS_QUEUE_FULL);

    uint8_t buf[2048];
    memset(buf, 0, sizeof(buf));
    io_sg_entry_t seg = { .phys_addr = (uint64_t)(uintptr_t)buf, .length = 512u };
    io_request_t req;
    memset(&req, 0, sizeof(req));
    req.id = 1u;
    req.device_id = 7u;
    req.opcode = IO_OP_READ;
    req.lba = 3u;
    req.block_count = 1u;
    req.segments = &seg;
    req.segment_count = 1u;
    assert(ops->submit(channel, &req) == IO_STATUS_OK);
    io_completion_t comp;
    uint32_t count = 0u;
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.id == 1u && comp.device_id == 7u);
    assert(comp.status == IO_STATUS_OK && comp.transferred_blocks == 1u);
    for (size_t i = 0u; i < 512u; i++) {
        assert(buf[i] == msc_test_reference_byte(3u * MSC_TEST_BLOCK_SIZE + i));
    }

    /* Multi-segment noncontiguous read across four blocks. */
    uint8_t b0[512], b1[1024], b2[512];
    memset(b0, 0, sizeof(b0));
    memset(b1, 0, sizeof(b1));
    memset(b2, 0, sizeof(b2));
    io_sg_entry_t segs[3] = {
        { .phys_addr = (uint64_t)(uintptr_t)b0, .length = 512u },
        { .phys_addr = (uint64_t)(uintptr_t)b1, .length = 1024u },
        { .phys_addr = (uint64_t)(uintptr_t)b2, .length = 512u }
    };
    req.id = 2u;
    req.lba = 5u;
    req.block_count = 4u;
    req.segments = segs;
    req.segment_count = 3u;
    assert(ops->submit(channel, &req) == IO_STATUS_OK);
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK && comp.transferred_blocks == 4u);
    for (size_t i = 0u; i < 512u; i++) {
        assert(b0[i] == msc_test_reference_byte(5u * 512u + i));
    }
    for (size_t i = 0u; i < 1024u; i++) {
        assert(b1[i] == msc_test_reference_byte(6u * 512u + i));
    }
    for (size_t i = 0u; i < 512u; i++) {
        assert(b2[i] == msc_test_reference_byte(8u * 512u + i));
    }

    /* Range, overflow and alignment failures are rejected before transport. */
    req.id = 3u;
    req.block_count = 1u;
    req.segments = &seg;
    req.segment_count = 1u;
    req.lba = MSC_TEST_BLOCK_COUNT;
    assert(ops->submit(channel, &req) == IO_STATUS_INVALID_ARGUMENT);
    req.lba = UINT64_MAX;
    assert(ops->submit(channel, &req) == IO_STATUS_INVALID_ARGUMENT);
    req.lba = MSC_TEST_BLOCK_COUNT - 1u;
    req.block_count = 2u;
    assert(ops->submit(channel, &req) == IO_STATUS_INVALID_ARGUMENT);
    req.lba = 0u;
    req.block_count = 1u;
    seg.length = 256u;
    assert(ops->submit(channel, &req) == IO_STATUS_INVALID_ARGUMENT);
    seg.length = 512u;
    req.block_count = 2u;
    assert(ops->submit(channel, &req) == IO_STATUS_INVALID_ARGUMENT); /* segment size mismatch */
    req.block_count = 1u;
    req.block_count = 8u;
    seg.length = 512u;
    assert(ops->submit(channel, &req) == IO_STATUS_INVALID_ARGUMENT); /* > max transfer */
    req.block_count = 1u;

    /* Writes are rejected by default read-only capability. */
    req.id = 4u;
    req.opcode = IO_OP_WRITE;
    assert(ops->submit(channel, &req) == IO_STATUS_PERMISSION_DENIED);
    req.opcode = IO_OP_DISCARD;
    assert(ops->submit(channel, &req) == IO_STATUS_NOT_SUPPORTED);

    /* Flush maps to SYNCHRONIZE CACHE and completes. */
    assert(ops->flush(channel, 5u) == IO_STATUS_OK);
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.id == 5u && comp.status == IO_STATUS_OK);

    /* Cancel a queued completion. */
    req.id = 6u;
    req.opcode = IO_OP_READ;
    assert(ops->submit(channel, &req) == IO_STATUS_OK);
    assert(ops->cancel(channel, 6u) == IO_STATUS_OK);
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_CANCELLED);

    /* Empty poll returns no completion. */
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 0u);
    assert(ops->poll_completions(channel, NULL, 0u, &count) == IO_STATUS_OK);
    assert(ops->close_channel(channel) == IO_STATUS_OK);
    assert(ops->close_channel(channel) == IO_STATUS_INVALID_ARGUMENT);
    assert(ops->reset(&adapter) == IO_STATUS_OK);
}

static void test_write_policy_and_timeout_failure(void)
{
    static msc_test_env_t env;
    bh_usb_msc_block_adapter_t adapter;
    bh_usb_msc_block_config_t cfg;
    memset(&adapter, 0, sizeof(adapter));
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    cfg.bot = &env.bot;
    cfg.lun = 0u;
    cfg.device_id = 8u;
    cfg.scratch = env.scratch;
    cfg.scratch_size = sizeof(env.scratch);
    cfg.max_transfer_bytes = 2048u;
    cfg.allow_writes = true;
    assert(bh_usb_msc_block_attach(&adapter, &cfg, NULL) == BH_USB_MSC_STATUS_OK);
    assert(!adapter.geometry.read_only);
    const block_driver_ops_t *ops = bh_usb_msc_block_driver_ops();
    io_channel_config_t chcfg = { 0u, 1u, true };
    void *channel = NULL;
    assert(ops->open_channel(&adapter, &chcfg, &channel) == IO_STATUS_OK);

    uint8_t wbuf[512];
    uint8_t rbuf[512];
    for (size_t i = 0u; i < sizeof(wbuf); i++) {
        wbuf[i] = (uint8_t)(i * 7u + 3u);
    }
    io_sg_entry_t wseg = { .phys_addr = (uint64_t)(uintptr_t)wbuf, .length = 512u };
    io_request_t req;
    memset(&req, 0, sizeof(req));
    req.id = 20u;
    req.device_id = 8u;
    req.opcode = IO_OP_WRITE;
    req.lba = 2u;
    req.block_count = 1u;
    req.segments = &wseg;
    req.segment_count = 1u;
    assert(ops->submit(channel, &req) == IO_STATUS_OK);
    io_completion_t comp;
    uint32_t count = 0u;
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK);
    for (size_t i = 0u; i < 512u; i++) {
        assert(env.disk[2u * 512u + i] == wbuf[i]);
    }
    io_sg_entry_t rseg = { .phys_addr = (uint64_t)(uintptr_t)rbuf, .length = 512u };
    req.id = 21u;
    req.opcode = IO_OP_READ;
    req.segments = &rseg;
    assert(ops->submit(channel, &req) == IO_STATUS_OK);
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK);
    assert(memcmp(wbuf, rbuf, 512u) == 0);

    /* Explicit timeout transport result maps to IO_STATUS_TIMEOUT. */
    env.vdev.inject_transport_status_next = BH_USB_MSC_ERR_TIMEOUT;
    req.id = 22u;
    req.opcode = IO_OP_READ;
    req.segments = &rseg;
    assert(ops->submit(channel, &req) == IO_STATUS_OK);
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_TIMEOUT);

    /* Device failure (medium removed) maps to IO_STATUS_NOT_READY. */
    env.vdev.target.medium_present = false;
    req.id = 23u;
    assert(ops->submit(channel, &req) == IO_STATUS_OK);
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_NOT_READY);
    env.vdev.target.medium_present = true;

    /* Disconnect transport result maps to IO_STATUS_DEVICE_REMOVED. */
    env.vdev.inject_transport_status_next = BH_USB_MSC_ERR_DISCONNECTED;
    req.id = 24u;
    assert(ops->submit(channel, &req) == IO_STATUS_OK);
    assert(ops->poll_completions(channel, &comp, 1u, &count) == IO_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_DEVICE_REMOVED);

    assert(ops->close_channel(channel) == IO_STATUS_OK);
    bh_usb_msc_block_detach(&adapter);

    /* Write-protected media stays read-only even if writes are allowed. */
    memset(&adapter, 0, sizeof(adapter));
    env.vdev.target.medium_present = true;
    env.vdev.target.write_protected = true;
    env.vdev.target.not_ready = false;
    assert(bh_usb_msc_bot_on_reconnect(&env.bot) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_virtual_reconnect(&env.vdev) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_attach(&adapter, &cfg, NULL) == BH_USB_MSC_STATUS_OK);
    assert(adapter.geometry.read_only);
    assert(adapter.geometry.write_protected);
    assert(ops->open_channel(&adapter, &chcfg, &channel) == IO_STATUS_OK);
    req.id = 25u;
    req.opcode = IO_OP_WRITE;
    assert(ops->submit(channel, &req) == IO_STATUS_PERMISSION_DENIED);
    assert(ops->close_channel(channel) == IO_STATUS_OK);
    bh_usb_msc_block_detach(&adapter);
}

static void test_safe_detach_and_stale_completion(void)
{
    static msc_test_env_t env;
    bh_usb_msc_block_adapter_t adapter;
    bh_usb_msc_block_config_t cfg;
    memset(&adapter, 0, sizeof(adapter));
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    cfg.bot = &env.bot;
    cfg.lun = 0u;
    cfg.device_id = 9u;
    cfg.scratch = env.scratch;
    cfg.scratch_size = sizeof(env.scratch);
    cfg.max_transfer_bytes = 2048u;
    cfg.allow_writes = false;
    assert(bh_usb_msc_block_attach(&adapter, &cfg, NULL) == BH_USB_MSC_STATUS_OK);
    uint64_t old_gen = bh_usb_msc_block_generation(&adapter);

    uint8_t buf[512];
    io_sg_entry_t seg = { .phys_addr = (uint64_t)(uintptr_t)buf, .length = 512u };
    io_request_t req;
    memset(&req, 0, sizeof(req));
    req.id = 30u;
    req.device_id = 9u;
    req.opcode = IO_OP_READ;
    req.lba = 1u;
    req.block_count = 1u;
    req.segments = &seg;
    req.segment_count = 1u;

    msc_test_env_set_async(&env, 5u, false);
    assert(bh_usb_msc_block_submit(&adapter, &req) == BH_USB_MSC_STATUS_OK);
    assert(adapter.request_active);
    bh_usb_msc_virtual_advance_ns(&env.vdev, 10u);
    bh_usb_msc_completion_t stale;
    assert(bh_usb_msc_virtual_take_completion(&env.vdev, env.vdev.now_ns, &stale));
    bh_usb_msc_block_detach(&adapter);
    assert(!adapter.attached);
    assert(bh_usb_msc_block_generation(&adapter) != old_gen);
    io_completion_t comp;
    uint32_t count = 0u;
    assert(bh_usb_msc_block_poll(&adapter, &comp, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && comp.id == 30u && comp.status == IO_STATUS_DEVICE_REMOVED);
    /* Stale completion from the detached generation is rejected. */
    assert(bh_usb_msc_block_on_bot_completion(&adapter, &stale) == BH_USB_MSC_ERR_STALE);
    assert(adapter.stale_completions >= 1u);
    assert(bh_usb_msc_block_poll(&adapter, &comp, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 0u);

    /* Reattach gives a new generation and works again. */
    msc_test_env_set_async(&env, 0u, false);
    env.vdev.inject_stall_next = false;
    env.vdev.inject_disconnect_next = false;
    assert(bh_usb_msc_virtual_reset(&env.vdev) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_attach(&adapter, &cfg, NULL) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_generation(&adapter) != old_gen);
    assert(bh_usb_msc_block_submit(&adapter, &req) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_block_poll(&adapter, &comp, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && comp.status == IO_STATUS_OK);
    for (size_t i = 0u; i < 512u; i++) {
        assert(buf[i] == msc_test_reference_byte(512u + i));
    }
    bh_usb_msc_block_detach(&adapter);
}

static void test_async_adapter_completion_path(void)
{
    static msc_test_env_t env;
    bh_usb_msc_block_adapter_t adapter;
    bh_usb_msc_block_config_t cfg;
    memset(&adapter, 0, sizeof(adapter));
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    cfg.bot = &env.bot;
    cfg.lun = 0u;
    cfg.device_id = 10u;
    cfg.scratch = env.scratch;
    cfg.scratch_size = sizeof(env.scratch);
    cfg.max_transfer_bytes = 2048u;
    cfg.allow_writes = false;
    assert(bh_usb_msc_block_attach(&adapter, &cfg, NULL) == BH_USB_MSC_STATUS_OK);
    msc_test_env_set_async(&env, 5u, false);

    uint8_t b0[512], b1[512];
    io_sg_entry_t segs[2] = {
        { .phys_addr = (uint64_t)(uintptr_t)b0, .length = 512u },
        { .phys_addr = (uint64_t)(uintptr_t)b1, .length = 512u }
    };
    io_request_t req;
    memset(&req, 0, sizeof(req));
    req.id = 41u;
    req.device_id = 10u;
    req.opcode = IO_OP_READ;
    req.lba = 6u;
    req.block_count = 2u;
    req.segments = segs;
    req.segment_count = 2u;
    assert(bh_usb_msc_block_submit(&adapter, &req) == BH_USB_MSC_STATUS_OK);
    assert(adapter.request_active);
    bh_usb_msc_completion_t comp;
    uint32_t delivered = 0u;
    for (uint32_t i = 0u; i < 32u && adapter.request_active; i++) {
        bh_usb_msc_virtual_advance_ns(&env.vdev, 5u);
        while (bh_usb_msc_virtual_take_completion(&env.vdev, env.vdev.now_ns, &comp)) {
            (void)bh_usb_msc_block_on_bot_completion(&adapter, &comp);
            delivered++;
        }
    }
    assert(delivered >= 3u);
    assert(!adapter.request_active);
    io_completion_t done;
    uint32_t count = 0u;
    assert(bh_usb_msc_block_poll(&adapter, &done, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && done.id == 41u && done.status == IO_STATUS_OK);
    for (size_t i = 0u; i < 512u; i++) {
        assert(b0[i] == msc_test_reference_byte(6u * 512u + i));
        assert(b1[i] == msc_test_reference_byte(7u * 512u + i));
    }

    /* Async timeout produces IO_STATUS_TIMEOUT through the adapter tick. */
    env.vdev.async_delay_ns = UINT64_C(10000000000);
    req.id = 42u;
    assert(bh_usb_msc_block_submit(&adapter, &req) == BH_USB_MSC_STATUS_OK);
    assert(adapter.request_active);
    bh_usb_msc_virtual_advance_ns(&env.vdev, UINT64_C(2000000000));
    assert(bh_usb_msc_block_tick(&adapter, env.vdev.now_ns) == BH_USB_MSC_ERR_TIMEOUT);
    assert(bh_usb_msc_block_poll(&adapter, &done, 1u, &count) == BH_USB_MSC_STATUS_OK);
    assert(count == 1u && done.id == 42u && done.status == IO_STATUS_TIMEOUT);
    msc_test_env_set_async(&env, 0u, false);
    bh_usb_msc_block_detach(&adapter);
}

int main(void)
{
    test_attach_geometry_and_caps();
    test_reads_ranges_and_readonly();
    test_write_policy_and_timeout_failure();
    test_safe_detach_and_stale_completion();
    test_async_adapter_completion_path();
    printf("PASS: test_msc_block\n");
    return 0;
}
