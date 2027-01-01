#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <bharat/io/block.h>
#include <bharat/stacks/storage/block.h>
#include <bharat/stacks/storage/block_driver.h>
#include <bharat/stacks/storage/cache/cache.h>
#include "bharat/stacks/storage/persistent/config_store.h"
#include "bharat/stacks/storage/persistent/event_log.h"
#include "bharat/stacks/storage/persistent/health.h"
#include "bharat/stacks/storage/persistent/keystore.h"
#include "bharat/stacks/storage/persistent/rollback.h"
#include "crypto_service.h"

void *g_stub_current_process = NULL;

/* Deterministic test-only entropy source for config_store nonce generation. */
static uint32_t g_entropy_seq = 1u;
static int test_entropy(uint8_t *out, size_t len, void *ctx) {
    (void)ctx;
    uint32_t v = g_entropy_seq++;
    for (size_t i = 0; i < len; ++i) {
        out[i] = (uint8_t)((v * 17u + (uint32_t)i * 29u) ^ 0x5Cu);
        if (out[i] == 0u && i == 0u) {
            out[i] = 0x33u;
        }
    }
    return 0;
}

/*
 * Recording block device that tracks a durable image plus a volatile write
 * cache and can simulate power loss after the N-th write (including torn
 * half-sector writes).
 */
#define SIM_DEV_ID     77u
#define SIM_SECTORS    1024u
#define SIM_SECTOR_SZ  512u
#define SIM_MAX_WRITES 16u

typedef struct {
    uint64_t lba;
    uint8_t  old_sector[SIM_SECTOR_SZ];
    uint8_t  new_sector[SIM_SECTOR_SZ];
} write_record_t;

typedef struct {
    uint8_t  disk[SIM_SECTORS][SIM_SECTOR_SZ];
    uint8_t  durable[SIM_SECTORS][SIM_SECTOR_SZ];
    bool     record_writes;
    bool     fail_write_complete;
    bool     fail_flush_complete;
    uint32_t write_count;
    write_record_t writes[SIM_MAX_WRITES];
    bool     has_comp;
    io_completion_t comp;
} sim_pl_dev_t;

static sim_pl_dev_t g_sim;
static block_device_t g_sim_bdev;
static bool g_sim_registered = false;

static io_status_t sim_open_channel(void *ctx, const io_channel_config_t *cfg, void **out_ch) {
    (void)cfg;
    *out_ch = ctx;
    return IO_STATUS_OK;
}

static io_status_t sim_close_channel(void *ch) {
    (void)ch;
    return IO_STATUS_OK;
}

static const void *sim_request_buffer(const io_request_t *req) {
    if (req->segment_count == 1U && req->segments) {
        return (const void *)(uintptr_t)req->segments[0].phys_addr;
    }
    if (req->completion_cookie) {
        const block_request_t *legacy = (const block_request_t *)req->completion_cookie;
        return legacy->buffer;
    }
    return NULL;
}

static io_status_t sim_submit(void *ch, const io_request_t *req) {
    sim_pl_dev_t *s = (sim_pl_dev_t *)ch;
    io_status_t st = IO_STATUS_OK;

    if (req->opcode == IO_OP_FLUSH) {
        if (s->fail_flush_complete) {
            st = IO_STATUS_IO_ERROR;
        } else {
            memcpy(s->durable, s->disk, sizeof(s->disk));
        }
    } else if (req->opcode == IO_OP_READ) {
        void *dst = (void *)sim_request_buffer(req);
        if (req->lba >= SIM_SECTORS || !dst) {
            st = IO_STATUS_IO_ERROR;
        } else {
            memcpy(dst, s->disk[req->lba], SIM_SECTOR_SZ);
        }
    } else if (req->opcode == IO_OP_WRITE) {
        const uint8_t *src = (const uint8_t *)sim_request_buffer(req);
        if (req->lba >= SIM_SECTORS || !src) {
            st = IO_STATUS_IO_ERROR;
        } else if (s->fail_write_complete) {
            st = IO_STATUS_IO_ERROR;
        } else {
            if (s->record_writes && s->write_count < SIM_MAX_WRITES) {
                write_record_t *w = &s->writes[s->write_count++];
                w->lba = req->lba;
                memcpy(w->old_sector, s->disk[req->lba], SIM_SECTOR_SZ);
                memcpy(w->new_sector, src, SIM_SECTOR_SZ);
            }
            memcpy(s->disk[req->lba], src, SIM_SECTOR_SZ);
        }
    } else {
        st = IO_STATUS_NOT_SUPPORTED;
    }

    s->has_comp = true;
    s->comp.id = req->id;
    s->comp.device_id = req->device_id;
    s->comp.status = st;
    s->comp.transferred_blocks = (st == IO_STATUS_OK) ? req->block_count : 0u;
    s->comp.completion_time_ns = 0u;
    s->comp.completion_cookie = req->completion_cookie;
    return IO_STATUS_OK;
}

static io_status_t sim_poll(void *ch, io_completion_t *comps, uint32_t cap, uint32_t *out_cnt) {
    sim_pl_dev_t *s = (sim_pl_dev_t *)ch;
    if (s->has_comp && cap > 0u) {
        comps[0] = s->comp;
        s->has_comp = false;
        *out_cnt = 1u;
    } else {
        *out_cnt = 0u;
    }
    return IO_STATUS_OK;
}

static const block_driver_ops_t g_sim_ops = {
    .open_channel = sim_open_channel,
    .close_channel = sim_close_channel,
    .submit = sim_submit,
    .poll_completions = sim_poll
};

static void sim_dev_setup(void) {
    memset(&g_sim, 0, sizeof(g_sim));
    if (!g_sim_registered) {
        g_sim_bdev.id = SIM_DEV_ID;
        g_sim_bdev.name = "sim-pl0";
        g_sim_bdev.ops = &g_sim_ops;
        g_sim_bdev.driver_context = &g_sim;
        g_sim_bdev.caps.logical_block_size = SIM_SECTOR_SZ;
        g_sim_bdev.caps.physical_block_size = SIM_SECTOR_SZ;
        g_sim_bdev.caps.capacity_bytes = (uint64_t)SIM_SECTORS * SIM_SECTOR_SZ;
        g_sim_bdev.caps.flush_supported = true;
        g_sim_bdev.state = IO_DEV_STATE_READY;
        g_sim_bdev.role = IO_DEVICE_ROLE_DATA;
        assert(block_driver_register(&g_sim_ops) == IO_STATUS_OK);
        assert(block_device_register(&g_sim_bdev) == IO_STATUS_OK);
        g_sim_registered = true;
    }
}

static void sim_snapshot_save(uint8_t out[SIM_SECTORS][SIM_SECTOR_SZ]) {
    memcpy(out, g_sim.disk, sizeof(g_sim.disk));
}

static void sim_snapshot_restore(const uint8_t in[SIM_SECTORS][SIM_SECTOR_SZ]) {
    memcpy(g_sim.disk, in, sizeof(g_sim.disk));
    memcpy(g_sim.durable, in, sizeof(g_sim.durable));
    g_sim.has_comp = false;
}

/* Replays writes [0..k] onto base image and tests reading config_store */
static void test_config_store_power_loss_every_write(void) {
    printf("test_config_store_power_loss_every_write...\n");
    sim_dev_setup();
    test_keystore_clear();

    keystore_key_cap_t cap = { .cap_handle = 0x5151u, .allowed_op = 3u, .key_id = 77u };
    test_keystore_register_cap(&cap);

    uint8_t uuid[16] = { 0x10, 0x20, 0x30, 0x40 };
    assert(config_store_init(SIM_DEV_ID, uuid) == IO_STATUS_OK);

    const char *v1 = "CONFIG_VERSION_ONE_SAFE";
    const char *v2 = "CONFIG_VERSION_TWO_NEXT";
    assert(config_store_write(SIM_DEV_ID, 0x5151u, 1u, v1, (uint32_t)strlen(v1)) == IO_STATUS_OK);

    /* Save baseline disk image holding committed V1 */
    static uint8_t base_img[SIM_SECTORS][SIM_SECTOR_SZ];
    sim_snapshot_save(base_img);

    /* Record every write performed by V2 commit */
    g_sim.record_writes = true;
    g_sim.write_count = 0u;
    assert(config_store_write(SIM_DEV_ID, 0x5151u, 1u, v2, (uint32_t)strlen(v2)) == IO_STATUS_OK);
    g_sim.record_writes = false;
    assert(g_sim.write_count >= 2u); /* inactive slot + selector */

    write_record_t recorded[SIM_MAX_WRITES];
    uint32_t nwrites = g_sim.write_count;
    memcpy(recorded, g_sim.writes, sizeof(recorded));

    char buf[128];
    uint32_t out_len = 0u;

    /* Test crash after each write k (both torn half-sector AND full sector) */
    for (uint32_t k = 0u; k < nwrites; ++k) {
        for (int torn = 1; torn >= 0; --torn) {
            sim_snapshot_restore(base_img);
            /* Apply completed writes before k */
            for (uint32_t j = 0u; j < k; ++j) {
                memcpy(g_sim.disk[recorded[j].lba], recorded[j].new_sector, SIM_SECTOR_SZ);
            }
            if (torn) {
                /* First half new, second half old */
                memcpy(g_sim.disk[recorded[k].lba], recorded[k].new_sector, SIM_SECTOR_SZ / 2u);
                memcpy(g_sim.disk[recorded[k].lba] + SIM_SECTOR_SZ / 2u,
                       recorded[k].old_sector + SIM_SECTOR_SZ / 2u, SIM_SECTOR_SZ / 2u);
            } else {
                memcpy(g_sim.disk[recorded[k].lba], recorded[k].new_sector, SIM_SECTOR_SZ);
            }

            io_status_t st = config_store_read(SIM_DEV_ID, 0x5151u, 1u, buf, sizeof(buf), &out_len);
            if (st == IO_STATUS_OK) {
                bool is_v1 = (out_len == strlen(v1) && memcmp(buf, v1, out_len) == 0);
                bool is_v2 = (out_len == strlen(v2) && memcmp(buf, v2, out_len) == 0);
                assert(is_v1 || is_v2);
            } else {
                /* Only a torn selector write may fail read closed with IO_STATUS_IO_ERROR */
                assert(torn && recorded[k].lba == 0u && st == IO_STATUS_IO_ERROR);
            }
        }
    }

    printf("  -> PASS (%u writes x torn/full checked)\n", nwrites);
}

/* Replays power loss during event_log_append and verifies earlier records survive */
static void test_event_log_power_loss_every_write(void) {
    printf("test_event_log_power_loss_every_write...\n");
    sim_dev_setup();
    assert(event_log_init(SIM_DEV_ID) == IO_STATUS_OK);

    const char *msgs[3] = { "BOOT_OK", "NET_UP", "STORAGE_OK" };
    for (int i = 0; i < 3; ++i) {
        assert(event_log_append(SIM_DEV_ID, (uint16_t)(i + 1), msgs[i], (uint32_t)strlen(msgs[i])) == IO_STATUS_OK);
    }

    static uint8_t base_img[SIM_SECTORS][SIM_SECTOR_SZ];
    sim_snapshot_save(base_img);

    const char *msg4 = "POWER_LOSS_TARGET_RECORD";
    g_sim.record_writes = true;
    g_sim.write_count = 0u;
    assert(event_log_append(SIM_DEV_ID, 4u, msg4, (uint32_t)strlen(msg4)) == IO_STATUS_OK);
    g_sim.record_writes = false;
    assert(g_sim.write_count >= 1u);

    write_record_t recorded[SIM_MAX_WRITES];
    uint32_t nwrites = g_sim.write_count;
    memcpy(recorded, g_sim.writes, sizeof(recorded));

    for (uint32_t k = 0u; k < nwrites; ++k) {
        for (int torn = 1; torn >= 0; --torn) {
            sim_snapshot_restore(base_img);
            for (uint32_t j = 0u; j < k; ++j) {
                memcpy(g_sim.disk[recorded[j].lba], recorded[j].new_sector, SIM_SECTOR_SZ);
            }
            if (torn) {
                memcpy(g_sim.disk[recorded[k].lba], recorded[k].new_sector, 32u);
                memcpy(g_sim.disk[recorded[k].lba] + 32u,
                       recorded[k].old_sector + 32u, SIM_SECTOR_SZ - 32u);
            } else {
                memcpy(g_sim.disk[recorded[k].lba], recorded[k].new_sector, SIM_SECTOR_SZ);
            }

            uint64_t last_seq = 0u;
            assert(event_log_recover(SIM_DEV_ID, &last_seq) == IO_STATUS_OK);
            assert(last_seq == 3u || last_seq == 4u);

            /* All previously committed records 1..3 must be intact */
            for (uint64_t seq = 1u; seq <= 3u; ++seq) {
                char rbuf[64];
                uint32_t rlen = 0u;
                assert(event_log_read_record(SIM_DEV_ID, seq, rbuf, sizeof(rbuf), &rlen) == IO_STATUS_OK);
                assert(rlen == strlen(msgs[seq - 1u]));
                assert(memcmp(rbuf, msgs[seq - 1u], rlen) == 0);
            }
            if (last_seq == 4u) {
                char rbuf[64];
                uint32_t rlen = 0u;
                assert(event_log_read_record(SIM_DEV_ID, 4u, rbuf, sizeof(rbuf), &rlen) == IO_STATUS_OK);
                assert(rlen == strlen(msg4) && memcmp(rbuf, msg4, rlen) == 0);
            }
        }
    }

    printf("  -> PASS (%u writes x torn/full checked)\n", nwrites);
}

/* Cache-level dirty writeback: a failed flush must not make volatile data durable. */
static void test_cache_power_loss_write_flush(void) {
    printf("test_cache_power_loss_write_flush...\n");
    sim_dev_setup();
    memset(g_sim.disk, 0, sizeof(g_sim.disk));
    memset(g_sim.durable, 0, sizeof(g_sim.durable));

    storage_profile_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.app_profile = STORAGE_APP_PROFILE_EDGE;
    cfg.cache_policy = STORAGE_CACHE_WRITEBACK;
    cfg.cache_block_budget = 4U;
    assert(cache_init_with_profile(&cfg) == 0);

    cache_block_t *block = NULL;
    assert(cache_get_block(SIM_DEV_ID, 10U, &block) == 0);
    assert(block != NULL && block->buffer != NULL);
    memset(block->buffer, 0x11, SIM_SECTOR_SZ);
    assert(cache_mark_dirty(block) == 0);
    assert(cache_put_block(block) == 0);
    assert(cache_sync(SIM_DEV_ID) == 0);
    assert(g_sim.durable[10][0] == 0x11U);

    assert(cache_get_block(SIM_DEV_ID, 10U, &block) == 0);
    memset(block->buffer, 0x22, SIM_SECTOR_SZ);
    assert(cache_mark_dirty(block) == 0);
    assert(cache_put_block(block) == 0);

    g_sim.fail_flush_complete = true;
    assert(cache_sync(SIM_DEV_ID) != 0);
    assert(g_sim.disk[10][0] == 0x22U);
    assert(g_sim.durable[10][0] == 0x11U);

    /* Power loss between write and flush: volatile disk cache is lost. */
    memcpy(g_sim.disk, g_sim.durable, sizeof(g_sim.disk));
    g_sim.has_comp = false;
    cache_stats_t stats;
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 1U);
    assert(g_sim.disk[10][0] == 0x11U);

    g_sim.fail_flush_complete = false;
    assert(cache_sync(SIM_DEV_ID) == 0);
    cache_get_stats(&stats);
    assert(stats.entries_dirty == 0U);
    assert(g_sim.durable[10][0] == 0x22U);
    assert(cache_deinit() == 0);
    printf("  -> PASS\n");
}

int main(void) {
    drbg_set_entropy_source(test_entropy, NULL);
    drbg_init();

    test_config_store_power_loss_every_write();
    test_event_log_power_loss_every_write();
    test_cache_power_loss_write_flush();

    drbg_set_entropy_source(NULL, NULL);
    printf("ALL test_storage_power_loss tests PASSED\n");
    return 0;
}
