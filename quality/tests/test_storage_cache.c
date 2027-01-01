/*
 * BH-STORAGE-P0-002A
 * Block cache lifetime, dirty writeback and flush integrity host tests.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <bharat/io/block.h>
#include <bharat/stacks/storage/block.h>
#include <bharat/stacks/storage/block_driver.h>
#include <bharat/stacks/storage/cache/cache.h>

void *g_stub_current_process = NULL;

#define CD_BLOCK_SIZE 512U
#define CD_LBA_COUNT 64U
#define CD_DEV0_ID 70U
#define CD_DEV1_ID 71U

typedef struct {
    uint8_t disk[CD_LBA_COUNT][CD_BLOCK_SIZE];
    uint8_t durable[CD_LBA_COUNT][CD_BLOCK_SIZE];
    uint32_t read_ops;
    uint32_t write_ops;
    uint32_t flush_ops;
    bool fail_read_submit;
    bool fail_read_complete;
    bool fail_write_submit;
    bool fail_write_complete;
    bool fail_flush_submit;
    bool fail_flush_complete;
    bool has_comp;
    io_completion_t comp;
} cd_dev_t;

static cd_dev_t g_cd[2];
static block_device_t g_cd_bdev[2];
static bool g_cd_registered = false;

static cd_dev_t* cd_from_channel(void *channel) {
    return (cd_dev_t *)channel;
}

static void* cd_req_buffer(const io_request_t *req) {
    if (req->segment_count > 0U && req->segments) {
        return (void *)(uintptr_t)req->segments[0].phys_addr;
    }
    if (req->buffer_cap != 0U) {
        return (void *)(uintptr_t)req->buffer_cap;
    }
    if (req->completion_cookie) {
        const block_request_t *legacy = (const block_request_t *)req->completion_cookie;
        return legacy->buffer;
    }
    return NULL;
}

static io_status_t cd_open_channel(void *ctx, const io_channel_config_t *config, void **out_channel) {
    (void)config;
    if (!ctx || !out_channel) return IO_STATUS_INVALID_ARGUMENT;
    *out_channel = ctx;
    return IO_STATUS_OK;
}

static io_status_t cd_close_channel(void *channel) {
    (void)channel;
    return IO_STATUS_OK;
}

static void cd_queue_completion(cd_dev_t *dev, const io_request_t *req, io_status_t status, uint32_t transferred) {
    dev->comp.id = req->id;
    dev->comp.device_id = req->device_id;
    dev->comp.status = status;
    dev->comp.transferred_blocks = transferred;
    dev->comp.completion_time_ns = 1ULL;
    dev->comp.completion_cookie = req->completion_cookie;
    dev->has_comp = true;
}

static io_status_t cd_submit(void *channel, const io_request_t *req) {
    cd_dev_t *dev = cd_from_channel(channel);
    if (!dev || !req) return IO_STATUS_INVALID_ARGUMENT;

    if (req->opcode == IO_OP_READ) {
        dev->read_ops++;
        if (dev->fail_read_submit) return IO_STATUS_IO_ERROR;
        if (dev->fail_read_complete) {
            cd_queue_completion(dev, req, IO_STATUS_IO_ERROR, 0U);
            return IO_STATUS_OK;
        }
        void *buf = cd_req_buffer(req);
        if (!buf || req->lba >= CD_LBA_COUNT || req->block_count != 1U) {
            cd_queue_completion(dev, req, IO_STATUS_IO_ERROR, 0U);
            return IO_STATUS_OK;
        }
        memcpy(buf, dev->disk[req->lba], CD_BLOCK_SIZE);
        cd_queue_completion(dev, req, IO_STATUS_OK, 1U);
        return IO_STATUS_OK;
    }

    if (req->opcode == IO_OP_WRITE) {
        dev->write_ops++;
        if (dev->fail_write_submit) return IO_STATUS_IO_ERROR;
        if (dev->fail_write_complete) {
            cd_queue_completion(dev, req, IO_STATUS_IO_ERROR, 0U);
            return IO_STATUS_OK;
        }
        const void *buf = cd_req_buffer(req);
        if (!buf || req->lba >= CD_LBA_COUNT || req->block_count != 1U) {
            cd_queue_completion(dev, req, IO_STATUS_IO_ERROR, 0U);
            return IO_STATUS_OK;
        }
        memcpy(dev->disk[req->lba], buf, CD_BLOCK_SIZE);
        cd_queue_completion(dev, req, IO_STATUS_OK, 1U);
        return IO_STATUS_OK;
    }

    if (req->opcode == IO_OP_FLUSH) {
        dev->flush_ops++;
        if (dev->fail_flush_submit) return IO_STATUS_IO_ERROR;
        if (dev->fail_flush_complete) {
            cd_queue_completion(dev, req, IO_STATUS_IO_ERROR, 0U);
            return IO_STATUS_OK;
        }
        memcpy(dev->durable, dev->disk, sizeof(dev->disk));
        cd_queue_completion(dev, req, IO_STATUS_OK, 0U);
        return IO_STATUS_OK;
    }

    cd_queue_completion(dev, req, IO_STATUS_NOT_SUPPORTED, 0U);
    return IO_STATUS_OK;
}

static io_status_t cd_poll(void *channel, io_completion_t *completions, uint32_t capacity, uint32_t *count) {
    cd_dev_t *dev = cd_from_channel(channel);
    if (!dev || !completions || !count) return IO_STATUS_INVALID_ARGUMENT;
    if (capacity > 0U && dev->has_comp) {
        completions[0] = dev->comp;
        dev->has_comp = false;
        *count = 1U;
    } else {
        *count = 0U;
    }
    return IO_STATUS_OK;
}

static const block_driver_ops_t g_cd_ops = {
    .open_channel = cd_open_channel,
    .close_channel = cd_close_channel,
    .submit = cd_submit,
    .poll_completions = cd_poll,
};

static void cd_reset_state(void) {
    memset(g_cd, 0, sizeof(g_cd));
}

static void cd_setup_registry(void) {
    if (g_cd_registered) {
        return;
    }
    assert(block_driver_register(&g_cd_ops) == IO_STATUS_OK);
    for (uint32_t i = 0U; i < 2U; ++i) {
        g_cd_bdev[i].id = (i == 0U) ? CD_DEV0_ID : CD_DEV1_ID;
        g_cd_bdev[i].name = (i == 0U) ? "cache-test0" : "cache-test1";
        g_cd_bdev[i].ops = &g_cd_ops;
        g_cd_bdev[i].driver_context = &g_cd[i];
        g_cd_bdev[i].caps.logical_block_size = CD_BLOCK_SIZE;
        g_cd_bdev[i].caps.physical_block_size = CD_BLOCK_SIZE;
        g_cd_bdev[i].caps.capacity_bytes = (uint64_t)CD_LBA_COUNT * CD_BLOCK_SIZE;
        g_cd_bdev[i].caps.flush_supported = true;
        g_cd_bdev[i].state = IO_DEV_STATE_READY;
        g_cd_bdev[i].role = IO_DEVICE_ROLE_DATA;
        assert(block_device_register(&g_cd_bdev[i]) == IO_STATUS_OK);
    }
    g_cd_registered = true;
}

static storage_profile_config_t make_cfg(uint32_t budget, storage_cache_policy_t policy) {
    storage_profile_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.app_profile = STORAGE_APP_PROFILE_EDGE;
    cfg.cache_policy = policy;
    cfg.cache_block_budget = budget;
    return cfg;
}

static void fill_pattern(void *buffer, uint8_t value) {
    memset(buffer, value, CD_BLOCK_SIZE);
}

static void check_pattern(const void *buffer, uint8_t value) {
    const uint8_t *bytes = (const uint8_t *)buffer;
    for (uint32_t i = 0U; i < CD_BLOCK_SIZE; ++i) {
        assert(bytes[i] == value);
    }
}

static void test_failed_dirty_writeback(void) {
    printf("test_failed_dirty_writeback...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(4U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *block = NULL;
    assert(cache_get_block(CD_DEV0_ID, 3U, &block) == 0);
    assert(block != NULL && block->buffer != NULL);
    assert((block->flags & CACHE_BLOCK_VALID) != 0U);
    fill_pattern(block->buffer, 0xA5U);
    assert(cache_mark_dirty(block) == 0);
    assert(cache_put_block(block) == 0);

    g_cd[0].fail_write_submit = true;
    assert(cache_sync(CD_DEV0_ID) != 0);
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.writeback_attempts >= 1U);
    assert(stats.writeback_errors >= 1U);
    assert(stats.writebacks == 0U);
    assert(stats.entries_dirty == 1U);
    assert(g_cd[0].durable[3][0] == 0U);

    g_cd[0].fail_write_submit = false;
    g_cd[0].fail_write_complete = true;
    assert(cache_sync(CD_DEV0_ID) != 0);
    cache_get_stats(&stats);
    assert(stats.writeback_errors >= 2U);
    assert(stats.writebacks == 0U);
    assert(stats.entries_dirty == 1U);
    assert(g_cd[0].durable[3][0] == 0U);

    cache_block_t *still = NULL;
    assert(cache_get_block(CD_DEV0_ID, 3U, &still) == 0);
    assert(still == block);
    assert((still->flags & CACHE_BLOCK_DIRTY) != 0U);
    check_pattern(still->buffer, 0xA5U);
    assert(cache_put_block(still) == 0);

    g_cd[0].fail_write_complete = false;
    assert(cache_sync(CD_DEV0_ID) == 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    assert(stats.flush_completions >= 1U);
    check_pattern(g_cd[0].durable[3], 0xA5U);
    assert(g_cd[0].disk[3][0] == 0xA5U);

    assert(cache_get_block(CD_DEV0_ID, 3U, &still) == 0);
    assert((still->flags & CACHE_BLOCK_DIRTY) == 0U);
    check_pattern(still->buffer, 0xA5U);
    assert(cache_put_block(still) == 0);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_failed_dirty_eviction(void) {
    printf("test_failed_dirty_eviction...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(2U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *b0 = NULL;
    cache_block_t *b1 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &b0) == 0);
    fill_pattern(b0->buffer, 0x11U);
    assert(cache_mark_dirty(b0) == 0);
    assert(cache_put_block(b0) == 0);

    assert(cache_get_block(CD_DEV0_ID, 1U, &b1) == 0);
    fill_pattern(b1->buffer, 0x22U);
    assert(cache_mark_dirty(b1) == 0);
    assert(cache_put_block(b1) == 0);

    g_cd[0].fail_write_complete = true;
    cache_block_t *b2 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 2U, &b2) != 0);
    assert(b2 == NULL);

    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 2U);
    assert(stats.eviction_failures >= 1U);

    cache_block_t *check = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &check) == 0);
    assert(check == b0 && (check->flags & CACHE_BLOCK_DIRTY) != 0U);
    check_pattern(check->buffer, 0x11U);
    assert(cache_put_block(check) == 0);
    assert(cache_get_block(CD_DEV0_ID, 1U, &check) == 0);
    assert(check == b1 && (check->flags & CACHE_BLOCK_DIRTY) != 0U);
    check_pattern(check->buffer, 0x22U);
    assert(cache_put_block(check) == 0);

    g_cd[0].fail_write_complete = false;
    assert(cache_get_block(CD_DEV0_ID, 2U, &b2) == 0);
    assert(b2 != NULL);
    assert(cache_put_block(b2) == 0);
    assert(cache_sync(CD_DEV0_ID) == 0);
    check_pattern(g_cd[0].durable[0], 0x11U);
    check_pattern(g_cd[0].durable[1], 0x22U);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_failed_dirty_eviction_flush(void) {
    printf("test_failed_dirty_eviction_flush...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(1U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *b0 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &b0) == 0);
    fill_pattern(b0->buffer, 0x31U);
    assert(cache_mark_dirty(b0) == 0);
    assert(cache_put_block(b0) == 0);

    g_cd[0].fail_flush_complete = true;
    cache_block_t *b1 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 1U, &b1) != 0);
    assert(b1 == NULL);
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 1U);
    assert(stats.flush_errors >= 1U);
    assert(stats.writebacks >= 1U);
    assert(stats.eviction_failures >= 1U);

    cache_block_t *still = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &still) == 0);
    assert(still == b0 && (still->flags & CACHE_BLOCK_DIRTY) != 0U);
    check_pattern(still->buffer, 0x31U);
    assert(cache_put_block(still) == 0);

    g_cd[0].fail_flush_complete = false;
    assert(cache_sync(CD_DEV0_ID) == 0);
    check_pattern(g_cd[0].durable[0], 0x31U);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_failed_flush_preserves_dirty(void) {
    printf("test_failed_flush_preserves_dirty...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(4U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *b4 = NULL;
    cache_block_t *b5 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 4U, &b4) == 0);
    fill_pattern(b4->buffer, 0x44U);
    assert(cache_mark_dirty(b4) == 0);
    assert(cache_put_block(b4) == 0);
    assert(cache_get_block(CD_DEV0_ID, 5U, &b5) == 0);
    fill_pattern(b5->buffer, 0x55U);
    assert(cache_mark_dirty(b5) == 0);
    assert(cache_put_block(b5) == 0);

    g_cd[0].fail_flush_submit = true;
    assert(cache_sync(CD_DEV0_ID) != 0);
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.writebacks >= 2U);
    assert(stats.flush_errors == 1U);
    assert(stats.flush_completions == 0U);
    assert(stats.entries_dirty == 2U);
    assert(g_cd[0].durable[4][0] == 0U);
    assert(g_cd[0].durable[5][0] == 0U);

    g_cd[0].fail_flush_submit = false;
    g_cd[0].fail_flush_complete = true;
    assert(cache_sync(CD_DEV0_ID) != 0);
    cache_get_stats(&stats);
    assert(stats.writebacks >= 4U);
    assert(stats.flush_errors == 2U);
    assert(stats.flush_completions == 0U);
    assert(stats.entries_dirty == 2U);
    assert(g_cd[0].durable[4][0] == 0U);
    assert(g_cd[0].durable[5][0] == 0U);

    cache_block_t *check = NULL;
    assert(cache_get_block(CD_DEV0_ID, 4U, &check) == 0);
    assert((check->flags & CACHE_BLOCK_DIRTY) != 0U);
    check_pattern(check->buffer, 0x44U);
    assert(cache_put_block(check) == 0);
    assert(cache_get_block(CD_DEV0_ID, 5U, &check) == 0);
    assert((check->flags & CACHE_BLOCK_DIRTY) != 0U);
    check_pattern(check->buffer, 0x55U);
    assert(cache_put_block(check) == 0);

    g_cd[0].fail_flush_complete = false;
    assert(cache_sync(CD_DEV0_ID) == 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    check_pattern(g_cd[0].durable[4], 0x44U);
    check_pattern(g_cd[0].durable[5], 0x55U);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_successful_write_and_flush(void) {
    printf("test_successful_write_and_flush...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(4U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *block = NULL;
    assert(cache_get_block(CD_DEV0_ID, 6U, &block) == 0);
    fill_pattern(block->buffer, 0x66U);
    assert(cache_mark_dirty(block) == 0);
    assert(cache_put_block(block) == 0);
    assert(cache_sync(CD_DEV0_ID) == 0);
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    assert(stats.flush_completions == 1U);
    check_pattern(g_cd[0].durable[6], 0x66U);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_all_entries_pinned(void) {
    printf("test_all_entries_pinned...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(2U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *b0 = NULL;
    cache_block_t *b1 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &b0) == 0);
    assert(cache_get_block(CD_DEV0_ID, 1U, &b1) == 0);

    cache_block_t *b2 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 2U, &b2) != 0);
    assert(b2 == NULL);
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.entries_pinned == 2U);
    assert(stats.entries_in_use == 2U);
    assert(stats.eviction_failures >= 1U);

    cache_block_t *same = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &same) == 0);
    assert(same == b0);
    assert(cache_put_block(same) == 0);
    assert(cache_put_block(b0) == 0);
    assert(cache_put_block(b1) == 0);

    assert(cache_get_block(CD_DEV0_ID, 2U, &b2) == 0);
    assert(cache_put_block(b2) == 0);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_pin_overflow_and_duplicate_unpin(void) {
    printf("test_pin_overflow_and_duplicate_unpin...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(1U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *block = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &block) == 0);

    uint32_t extra_pins = 0U;
    for (uint32_t i = 0U; i < (uint32_t)CACHE_PIN_MAX + 4U; ++i) {
        cache_block_t *same = NULL;
        if (cache_get_block(CD_DEV0_ID, 0U, &same) == 0) {
            assert(same == block);
            extra_pins++;
        } else {
            assert(same == NULL);
            break;
        }
    }
    assert(extra_pins == (uint32_t)CACHE_PIN_MAX - 1U);

    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.pin_saturations == 1U);
    assert(stats.entries_pinned == 1U);

    for (uint32_t i = 0U; i < (uint32_t)CACHE_PIN_MAX; ++i) {
        assert(cache_put_block(block) == 0);
    }
    assert(cache_put_block(block) != 0);
    cache_get_stats(&stats);
    assert(stats.duplicate_unpins == 1U);

    cache_block_t *again = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &again) == 0);
    assert(again == block);
    assert(cache_put_block(again) == 0);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_invalid_block_and_buffer(void) {
    printf("test_invalid_block_and_buffer...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(4U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *block = NULL;
    assert(cache_get_block(CD_DEV0_ID, CD_LBA_COUNT, &block) != 0);
    assert(block == NULL);
    assert(cache_get_block(999U, 0U, &block) != 0);
    assert(cache_get_block(CD_DEV0_ID, 0U, NULL) != 0);
    cache_block_t fake;
    memset(&fake, 0, sizeof(fake));
    assert(cache_put_block(NULL) != 0);
    assert(cache_put_block(&fake) != 0);
    assert(cache_mark_dirty(&fake) != 0);

    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.invalid_references >= 4U);

    g_cd[0].fail_read_complete = true;
    assert(cache_get_block(CD_DEV0_ID, 0U, &block) != 0);
    assert(block == NULL);
    cache_get_stats(&stats);
    assert(stats.read_errors == 1U);
    assert(stats.entries_in_use == 0U);

    g_cd[0].fail_read_complete = false;
    assert(cache_get_block(CD_DEV0_ID, 0U, &block) == 0);
    assert(block != NULL && block->buffer != NULL);
    assert((block->flags & CACHE_BLOCK_VALID) != 0U);
    check_pattern(block->buffer, 0U);

    void *saved_buffer = block->buffer;
    block->buffer = NULL;
    assert(cache_mark_dirty(block) != 0);
    block->flags |= CACHE_BLOCK_DIRTY;
    assert(cache_sync(CD_DEV0_ID) != 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 1U);
    assert(stats.writeback_errors >= 1U);

    block->buffer = saved_buffer;
    assert(cache_sync(CD_DEV0_ID) == 0);
    assert(cache_put_block(block) == 0);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_multiple_devices(void) {
    printf("test_multiple_devices...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(4U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *b70 = NULL;
    cache_block_t *b71 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 9U, &b70) == 0);
    fill_pattern(b70->buffer, 0x70U);
    assert(cache_mark_dirty(b70) == 0);
    assert(cache_put_block(b70) == 0);

    assert(cache_get_block(CD_DEV1_ID, 9U, &b71) == 0);
    fill_pattern(b71->buffer, 0x71U);
    assert(cache_mark_dirty(b71) == 0);
    assert(cache_put_block(b71) == 0);

    assert(cache_sync(CD_DEV0_ID) == 0);
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 1U);
    check_pattern(g_cd[0].durable[9], 0x70U);
    check_pattern(g_cd[1].durable[9], 0U);

    cache_block_t *still = NULL;
    assert(cache_get_block(CD_DEV1_ID, 9U, &still) == 0);
    assert(still == b71 && (still->flags & CACHE_BLOCK_DIRTY) != 0U);
    check_pattern(still->buffer, 0x71U);
    assert(cache_put_block(still) == 0);

    assert(cache_sync(CD_DEV1_ID) == 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    check_pattern(g_cd[0].durable[9], 0x70U);
    check_pattern(g_cd[1].durable[9], 0x71U);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_capacity_exhaustion(void) {
    printf("test_capacity_exhaustion...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(2U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.capacity == 2U);

    cache_block_t *b0 = NULL;
    cache_block_t *b1 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 0U, &b0) == 0);
    assert(cache_put_block(b0) == 0);
    assert(cache_get_block(CD_DEV0_ID, 1U, &b1) == 0);
    assert(cache_put_block(b1) == 0);
    cache_get_stats(&stats);
    assert(stats.entries_in_use == 2U);

    cache_block_t *b2 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 2U, &b2) == 0);
    assert(b2 != NULL);
    assert(cache_put_block(b2) == 0);
    cache_get_stats(&stats);
    assert(stats.evictions >= 1U);
    assert(stats.entries_in_use == 2U);

    cache_block_t *b3 = NULL;
    assert(cache_get_block(CD_DEV0_ID, 3U, &b3) == 0);
    assert(cache_put_block(b3) == 0);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_reinit_with_dirty_entries(void) {
    printf("test_reinit_with_dirty_entries...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(4U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *block = NULL;
    assert(cache_get_block(CD_DEV0_ID, 12U, &block) == 0);
    fill_pattern(block->buffer, 0xCCU);
    assert(cache_mark_dirty(block) == 0);
    assert(cache_put_block(block) == 0);

    storage_profile_config_t cfg2 = make_cfg(2U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg2) != 0);
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.capacity == 4U);
    assert(stats.entries_dirty == 1U);

    cache_block_t *still = NULL;
    assert(cache_get_block(CD_DEV0_ID, 12U, &still) == 0);
    assert(still == block && (still->flags & CACHE_BLOCK_DIRTY) != 0U);
    assert(cache_init_with_profile(&cfg2) != 0);
    assert(cache_put_block(still) == 0);

    assert(cache_sync(CD_DEV0_ID) == 0);

    cache_block_t *pinned = NULL;
    assert(cache_get_block(CD_DEV0_ID, 12U, &pinned) == 0);
    assert(cache_init_with_profile(&cfg2) != 0);
    assert(cache_deinit() != 0);
    assert(cache_put_block(pinned) == 0);

    assert(cache_init_with_profile(&cfg2) == 0);
    cache_get_stats(&stats);
    assert(stats.capacity == 2U);
    assert(stats.entries_in_use == 0U);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_write_through_policy(void) {
    printf("test_write_through_policy...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(4U, STORAGE_CACHE_WRITETHROUGH);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *block = NULL;
    assert(cache_get_block(CD_DEV0_ID, 3U, &block) == 0);
    fill_pattern(block->buffer, 0x33U);
    assert(cache_mark_dirty(block) == 0);
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    assert(stats.flush_completions >= 1U);
    check_pattern(g_cd[0].durable[3], 0x33U);
    assert(cache_put_block(block) == 0);

    assert(cache_get_block(CD_DEV0_ID, 4U, &block) == 0);
    fill_pattern(block->buffer, 0x44U);
    block->flags |= CACHE_BLOCK_DIRTY;
    assert(cache_put_block(block) == 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    check_pattern(g_cd[0].durable[4], 0x44U);

    assert(cache_get_block(CD_DEV0_ID, 5U, &block) == 0);
    fill_pattern(block->buffer, 0x55U);
    block->flags |= CACHE_BLOCK_DIRTY;
    g_cd[0].fail_flush_complete = true;
    assert(cache_put_block(block) != 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 1U);
    assert(stats.entries_pinned == 1U);
    assert(g_cd[0].durable[5][0] == 0U);

    g_cd[0].fail_flush_complete = false;
    assert(cache_put_block(block) == 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    check_pattern(g_cd[0].durable[5], 0x55U);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

static void test_power_loss_between_write_and_flush(void) {
    printf("test_power_loss_between_write_and_flush...\n");
    cd_reset_state();
    storage_profile_config_t cfg = make_cfg(4U, STORAGE_CACHE_WRITEBACK);
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *block = NULL;
    assert(cache_get_block(CD_DEV0_ID, 7U, &block) == 0);
    fill_pattern(block->buffer, 0xAAU);
    assert(cache_mark_dirty(block) == 0);
    assert(cache_put_block(block) == 0);
    assert(cache_sync(CD_DEV0_ID) == 0);
    check_pattern(g_cd[0].durable[7], 0xAAU);

    assert(cache_get_block(CD_DEV0_ID, 7U, &block) == 0);
    fill_pattern(block->buffer, 0xBBU);
    assert(cache_mark_dirty(block) == 0);
    assert(cache_put_block(block) == 0);

    g_cd[0].fail_flush_complete = true;
    assert(cache_sync(CD_DEV0_ID) != 0);
    check_pattern(g_cd[0].disk[7], 0xBBU);
    check_pattern(g_cd[0].durable[7], 0xAAU);

    /* Power loss discards the volatile disk write cache. */
    memcpy(g_cd[0].disk, g_cd[0].durable, sizeof(g_cd[0].disk));
    g_cd[0].has_comp = false;
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 1U);
    check_pattern(g_cd[0].disk[7], 0xAAU);

    g_cd[0].fail_flush_complete = false;
    assert(cache_sync(CD_DEV0_ID) == 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    check_pattern(g_cd[0].durable[7], 0xBBU);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

int main(void) {
    printf("Starting BH-STORAGE-P0-002A cache integrity tests...\n");
    cd_setup_registry();

    test_failed_dirty_writeback();
    test_failed_dirty_eviction();
    test_failed_dirty_eviction_flush();
    test_failed_flush_preserves_dirty();
    test_successful_write_and_flush();
    test_all_entries_pinned();
    test_pin_overflow_and_duplicate_unpin();
    test_invalid_block_and_buffer();
    test_multiple_devices();
    test_capacity_exhaustion();
    test_reinit_with_dirty_entries();
    test_write_through_policy();
    test_power_loss_between_write_and_flush();

    printf("All storage cache integrity tests PASSED!\n");
    return 0;
}
