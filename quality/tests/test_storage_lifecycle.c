/*
 * BH-STORAGE-P0-001A
 * Block I/O request lifecycle, integrity and reliability host tests.
 *
 * Uses the memblk memory-backed driver for normal I/O, cross-device and
 * cross-channel coverage, plus a small controllable test driver for tracking
 * table exhaustion, batch edge cases and malformed completions.
 */
#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

#include <bharat/io/block.h>
#include <bharat/stacks/storage/block.h>
#include <bharat/stacks/storage/block_driver.h>
#include <bharat/stacks/storage/persistent/health.h>
#include "../../core/drivers/block/memblk/memblk.h"

extern void memblk_test_set_fault(io_device_id_t device_id, io_status_t fault_status);

void *g_stub_current_process = NULL;

#define MAX_TRACKED_FOR_TEST 256U

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static io_health_snapshot_t snap(io_device_id_t id) {
    io_health_snapshot_t s;
    memset(&s, 0, sizeof(s));
    assert(block_device_health_snapshot(id, &s) == IO_STATUS_OK);
    return s;
}

static void memblk_submit_one(io_device_id_t dev_id, void *channel, io_request_id_t id,
                              io_opcode_t opcode, uint64_t lba, uint32_t blocks,
                              io_sg_entry_t *sg) {
    io_request_t req = {
        .id = id,
        .device_id = dev_id,
        .opcode = opcode,
        .lba = lba,
        .block_count = blocks,
        .segments = sg,
        .segment_count = sg ? 1U : 0U,
        .completion_cookie = (void *)(uintptr_t)id
    };
    assert(block_submit(dev_id, channel, &req) == IO_STATUS_OK);
}

static void poll_one_ok(io_device_id_t dev_id, void *channel, io_request_id_t expected_id,
                        uint32_t expected_blocks) {
    io_completion_t comp;
    uint32_t count = 0U;
    assert(block_poll_completions(dev_id, channel, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U);
    assert(comp.id == expected_id);
    assert(comp.device_id == dev_id);
    assert(comp.status == IO_STATUS_OK);
    assert(comp.transferred_blocks == expected_blocks);
}

/* ------------------------------------------------------------------ */
/* Controllable test driver                                           */
/* ------------------------------------------------------------------ */

#define TD_MAX_CHANNELS 4U
#define TD_MAX_PENDING 320U
#define TD_MAX_COMPLETIONS 512U

typedef struct {
    bool in_use;
    io_request_t pending[TD_MAX_PENDING];
    uint32_t pending_count;
    io_completion_t completions[TD_MAX_COMPLETIONS];
    uint32_t comp_head;
    uint32_t comp_tail;
    uint32_t comp_count;
} td_channel_t;

typedef struct {
    io_device_id_t id;
    block_device_t dev;
    td_channel_t channels[TD_MAX_CHANNELS];
    bool batch_supported;
    bool invalid_accepted_report;
    uint32_t batch_limit; /* 0 means unlimited */
    uint32_t accepted_total;
} td_instance_t;

static td_instance_t g_td[3];

static bool td_find_channel(void *channel, td_instance_t **out_inst, td_channel_t **out_chan) {
    if (!channel) return false;
    for (uint32_t i = 0U; i < 3U; ++i) {
        for (uint32_t c = 0U; c < TD_MAX_CHANNELS; ++c) {
            if (&g_td[i].channels[c] == channel) {
                if (out_inst) *out_inst = &g_td[i];
                if (out_chan) *out_chan = &g_td[i].channels[c];
                return true;
            }
        }
    }
    return false;
}

static io_status_t td_probe(void *ctx) { (void)ctx; return IO_STATUS_OK; }
static io_status_t td_start(void *ctx) { (void)ctx; return IO_STATUS_OK; }
static io_status_t td_stop(void *ctx) { (void)ctx; return IO_STATUS_OK; }

static io_status_t td_get_caps(void *ctx, io_device_caps_t *out) {
    (void)ctx;
    if (!out) return IO_STATUS_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    out->media_class = IO_MEDIA_RAM;
    out->transport = IO_TRANSPORT_RAM;
    out->logical_block_size = 512U;
    out->physical_block_size = 512U;
    out->capacity_bytes = 512ULL * 512ULL * 512ULL;
    out->max_transfer_bytes = 512U * 32U;
    out->max_segments = 8U;
    out->max_hw_queues = TD_MAX_CHANNELS;
    out->max_queue_depth = (uint16_t)TD_MAX_PENDING;
    out->polling_supported = true;
    return IO_STATUS_OK;
}

static io_status_t td_open_channel(void *ctx, const io_channel_config_t *config, void **out_channel) {
    (void)config;
    if (!out_channel) return IO_STATUS_INVALID_ARGUMENT;
    td_instance_t *inst = (td_instance_t *)ctx;
    if (!inst) return IO_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0U; i < TD_MAX_CHANNELS; ++i) {
        if (!inst->channels[i].in_use) {
            memset(&inst->channels[i], 0, sizeof(inst->channels[i]));
            inst->channels[i].in_use = true;
            *out_channel = &inst->channels[i];
            return IO_STATUS_OK;
        }
    }
    return IO_STATUS_QUEUE_FULL;
}

static io_status_t td_close_channel(void *channel) {
    td_instance_t *inst = NULL;
    td_channel_t *chan = NULL;
    if (!td_find_channel(channel, &inst, &chan)) return IO_STATUS_INVALID_ARGUMENT;
    (void)inst;
    if (!chan->in_use) return IO_STATUS_INVALID_ARGUMENT;
    chan->in_use = false;
    return IO_STATUS_OK;
}

static io_status_t td_submit(void *channel, const io_request_t *request) {
    td_instance_t *inst = NULL;
    td_channel_t *chan = NULL;
    if (!td_find_channel(channel, &inst, &chan) || !request) return IO_STATUS_INVALID_ARGUMENT;
    if (!chan->in_use) return IO_STATUS_INVALID_ARGUMENT;
    if (chan->pending_count >= TD_MAX_PENDING) return IO_STATUS_QUEUE_FULL;
    chan->pending[chan->pending_count++] = *request;
    inst->accepted_total++;
    return IO_STATUS_OK;
}

static io_status_t td_submit_batch(void *channel, const io_request_t *requests,
                                   uint32_t request_count, uint32_t *accepted_count) {
    td_instance_t *inst = NULL;
    td_channel_t *chan = NULL;
    if (!td_find_channel(channel, &inst, &chan) || !requests || !accepted_count) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (!chan->in_use) return IO_STATUS_INVALID_ARGUMENT;

    uint32_t room = TD_MAX_PENDING - chan->pending_count;
    uint32_t accepted = request_count;
    if (accepted > room) accepted = room;
    if (inst->batch_limit != 0U && accepted > inst->batch_limit) accepted = inst->batch_limit;

    for (uint32_t i = 0U; i < accepted; ++i) {
        chan->pending[chan->pending_count++] = requests[i];
        inst->accepted_total++;
    }
    if (inst->invalid_accepted_report) {
        *accepted_count = request_count + 7U;
    } else {
        *accepted_count = accepted;
    }
    return (accepted == request_count) ? IO_STATUS_OK : IO_STATUS_QUEUE_FULL;
}

static io_status_t td_poll(void *channel, io_completion_t *completions,
                           uint32_t capacity, uint32_t *completion_count) {
    td_instance_t *inst = NULL;
    td_channel_t *chan = NULL;
    if (!td_find_channel(channel, &inst, &chan) || !completion_count) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    (void)inst;
    if (!chan->in_use) return IO_STATUS_INVALID_ARGUMENT;
    uint32_t count = 0U;
    while (count < capacity && chan->comp_count > 0U) {
        completions[count++] = chan->completions[chan->comp_head];
        chan->comp_head = (chan->comp_head + 1U) % TD_MAX_COMPLETIONS;
        chan->comp_count--;
    }
    *completion_count = count;
    return IO_STATUS_OK;
}

static io_status_t td_cancel(void *channel, io_request_id_t request_id) {
    td_instance_t *inst = NULL;
    td_channel_t *chan = NULL;
    if (!td_find_channel(channel, &inst, &chan)) return IO_STATUS_INVALID_ARGUMENT;
    if (!chan->in_use) return IO_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0U; i < chan->pending_count; ++i) {
        if (chan->pending[i].id == request_id) {
            io_request_t req = chan->pending[i];
            for (uint32_t j = i + 1U; j < chan->pending_count; ++j) {
                chan->pending[j - 1U] = chan->pending[j];
            }
            chan->pending_count--;
            if (chan->comp_count < TD_MAX_COMPLETIONS) {
                io_completion_t comp = {
                    .id = req.id,
                    .device_id = inst->id,
                    .status = IO_STATUS_CANCELLED,
                    .transferred_blocks = 0U,
                    .completion_cookie = req.completion_cookie
                };
                chan->completions[chan->comp_tail] = comp;
                chan->comp_tail = (chan->comp_tail + 1U) % TD_MAX_COMPLETIONS;
                chan->comp_count++;
            }
            return IO_STATUS_OK;
        }
    }
    return IO_STATUS_INVALID_ARGUMENT;
}

static io_status_t td_reset(void *ctx) {
    td_instance_t *inst = (td_instance_t *)ctx;
    if (!inst) return IO_STATUS_INVALID_ARGUMENT;
    for (uint32_t c = 0U; c < TD_MAX_CHANNELS; ++c) {
        inst->channels[c].pending_count = 0U;
        inst->channels[c].comp_head = 0U;
        inst->channels[c].comp_tail = 0U;
        inst->channels[c].comp_count = 0U;
    }
    return IO_STATUS_OK;
}

static const block_driver_ops_t g_td_ops_batch = {
    .probe = td_probe,
    .start = td_start,
    .stop = td_stop,
    .get_caps = td_get_caps,
    .open_channel = td_open_channel,
    .close_channel = td_close_channel,
    .submit = td_submit,
    .submit_batch = td_submit_batch,
    .poll_completions = td_poll,
    .cancel = td_cancel,
    .reset = td_reset
};

static const block_driver_ops_t g_td_ops_indiv = {
    .probe = td_probe,
    .start = td_start,
    .stop = td_stop,
    .get_caps = td_get_caps,
    .open_channel = td_open_channel,
    .close_channel = td_close_channel,
    .submit = td_submit,
    .submit_batch = NULL,
    .poll_completions = td_poll,
    .cancel = td_cancel,
    .reset = td_reset
};

static void td_init_device(td_instance_t *inst, io_device_id_t id,
                           const block_driver_ops_t *ops, bool batch) {
    memset(inst, 0, sizeof(*inst));
    inst->id = id;
    inst->batch_supported = batch;
    inst->dev.id = id;
    inst->dev.name = batch ? "td-batch" : "td-indiv";
    inst->dev.ops = ops;
    inst->dev.driver_context = inst;
    inst->dev.role = IO_DEVICE_ROLE_TEST;
    td_get_caps(inst, &inst->dev.caps);
    inst->dev.state = IO_DEV_STATE_READY;
}

static void td_init_driver(void) {
    assert(block_driver_register(&g_td_ops_batch) == IO_STATUS_OK);
    assert(block_driver_register(&g_td_ops_indiv) == IO_STATUS_OK);
    td_init_device(&g_td[0], 200U, &g_td_ops_batch, true);
    td_init_device(&g_td[1], 201U, &g_td_ops_indiv, false);
    assert(block_device_register(&g_td[0].dev) == IO_STATUS_OK);
    assert(block_device_register(&g_td[1].dev) == IO_STATUS_OK);
}

static void td_deinit_driver(void) {
    (void)block_device_unregister(200U);
    (void)block_device_unregister(201U);
    (void)block_driver_unregister(&g_td_ops_batch);
    (void)block_driver_unregister(&g_td_ops_indiv);
}

static void td_push_raw(td_channel_t *chan, io_completion_t comp) {
    assert(chan->comp_count < TD_MAX_COMPLETIONS);
    chan->completions[chan->comp_tail] = comp;
    chan->comp_tail = (chan->comp_tail + 1U) % TD_MAX_COMPLETIONS;
    chan->comp_count++;
}

static void td_complete_index(td_instance_t *inst, td_channel_t *chan, uint32_t idx,
                              io_status_t status, uint32_t transferred) {
    assert(idx < chan->pending_count);
    io_request_t req = chan->pending[idx];
    for (uint32_t j = idx + 1U; j < chan->pending_count; ++j) {
        chan->pending[j - 1U] = chan->pending[j];
    }
    chan->pending_count--;
    io_completion_t comp = {
        .id = req.id,
        .device_id = inst->id,
        .status = status,
        .transferred_blocks = transferred,
        .completion_cookie = req.completion_cookie
    };
    td_push_raw(chan, comp);
}

static void td_drain_all(io_device_id_t dev_id, void *channel, uint32_t expected) {
    uint32_t got = 0U;
    io_completion_t comps[16];
    while (got < expected) {
        uint32_t n = 0U;
        assert(block_poll_completions(dev_id, channel, comps, 16U, &n) == IO_STATUS_OK);
        if (n == 0U) break;
        got += n;
    }
    assert(got == expected);
}

static td_channel_t *td_open(td_instance_t *inst) {
    io_channel_config_t cfg = {0};
    void *ch = NULL;
    assert(block_channel_open(inst->id, &cfg, &ch) == IO_STATUS_OK);
    assert(ch != NULL);
    return (td_channel_t *)ch;
}

/* ------------------------------------------------------------------ */
/* 1. Normal block read/write                                         */
/* ------------------------------------------------------------------ */
static void test_normal_read_write(void) {
    printf("test_normal_read_write...\n");
    io_channel_config_t cfg = {0};
    void *ch = NULL;
    assert(block_channel_open(42U, &cfg, &ch) == IO_STATUS_OK);

    uint8_t wbuf[1024];
    uint8_t rbuf[1024];
    for (uint32_t i = 0U; i < sizeof(wbuf); ++i) wbuf[i] = (uint8_t)(i ^ 0x5AU);
    memset(rbuf, 0, sizeof(rbuf));

    io_sg_entry_t wsg = { .phys_addr = (uintptr_t)wbuf, .length = sizeof(wbuf) };
    memblk_submit_one(42U, ch, 1ULL, IO_OP_WRITE, 20ULL, 2U, &wsg);
    memblk_tick();
    poll_one_ok(42U, ch, 1ULL, 2U);

    io_sg_entry_t rsg = { .phys_addr = (uintptr_t)rbuf, .length = sizeof(rbuf) };
    memblk_submit_one(42U, ch, 2ULL, IO_OP_READ, 20ULL, 2U, &rsg);
    memblk_tick();
    poll_one_ok(42U, ch, 2ULL, 2U);
    assert(memcmp(wbuf, rbuf, sizeof(wbuf)) == 0);

    assert(snap(42U).counters.requests_active == 0U);
    assert(block_channel_close(42U, ch) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 2. Multiple devices using identical request IDs                    */
/* ------------------------------------------------------------------ */
static void test_multiple_devices_same_id(void) {
    printf("test_multiple_devices_same_id...\n");
    io_channel_config_t cfg = {0};
    void *ch_a = NULL;
    void *ch_b = NULL;
    assert(block_channel_open(42U, &cfg, &ch_a) == IO_STATUS_OK);
    assert(block_channel_open(43U, &cfg, &ch_b) == IO_STATUS_OK);

    uint8_t buf42[512];
    uint8_t buf43[512];
    memset(buf42, 0x42, sizeof(buf42));
    memset(buf43, 0x43, sizeof(buf43));
    io_sg_entry_t sg42 = { .phys_addr = (uintptr_t)buf42, .length = 512U };
    io_sg_entry_t sg43 = { .phys_addr = (uintptr_t)buf43, .length = 512U };

    memblk_submit_one(42U, ch_a, 7001ULL, IO_OP_WRITE, 30ULL, 1U, &sg42);
    memblk_submit_one(43U, ch_b, 7001ULL, IO_OP_WRITE, 30ULL, 1U, &sg43);
    assert(snap(42U).counters.requests_active == 1U);
    assert(snap(43U).counters.requests_active == 1U);

    memblk_tick();
    poll_one_ok(42U, ch_a, 7001ULL, 1U);
    poll_one_ok(43U, ch_b, 7001ULL, 1U);

    /* Verify each device kept its own data. */
    uint8_t verify[512];
    memset(verify, 0, sizeof(verify));
    io_sg_entry_t vsg = { .phys_addr = (uintptr_t)verify, .length = 512U };
    memblk_submit_one(43U, ch_b, 7002ULL, IO_OP_READ, 30ULL, 1U, &vsg);
    memblk_tick();
    poll_one_ok(43U, ch_b, 7002ULL, 1U);
    assert(memcmp(verify, buf43, 512U) == 0);

    assert(snap(42U).counters.requests_active == 0U);
    assert(snap(43U).counters.requests_active == 0U);
    assert(block_channel_close(42U, ch_a) == IO_STATUS_OK);
    assert(block_channel_close(43U, ch_b) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 3. Multiple channels using identical request IDs                   */
/* ------------------------------------------------------------------ */
static void test_multiple_channels_same_id(void) {
    printf("test_multiple_channels_same_id...\n");
    io_channel_config_t cfg = {0};
    void *ch_a = NULL;
    void *ch_b = NULL;
    assert(block_channel_open(42U, &cfg, &ch_a) == IO_STATUS_OK);
    assert(block_channel_open(42U, &cfg, &ch_b) == IO_STATUS_OK);
    assert(ch_a != ch_b);

    uint8_t a[512];
    uint8_t b[512];
    memset(a, 0xA1, sizeof(a));
    memset(b, 0xB2, sizeof(b));
    io_sg_entry_t sga = { .phys_addr = (uintptr_t)a, .length = 512U };
    io_sg_entry_t sgb = { .phys_addr = (uintptr_t)b, .length = 512U };

    memblk_submit_one(42U, ch_a, 7101ULL, IO_OP_WRITE, 40ULL, 1U, &sga);
    memblk_submit_one(42U, ch_b, 7101ULL, IO_OP_WRITE, 41ULL, 1U, &sgb);
    assert(snap(42U).counters.requests_active == 2U);

    memblk_tick();
    poll_one_ok(42U, ch_a, 7101ULL, 1U);
    assert(snap(42U).counters.requests_active == 1U);
    poll_one_ok(42U, ch_b, 7101ULL, 1U);
    assert(snap(42U).counters.requests_active == 0U);

    assert(block_channel_close(42U, ch_a) == IO_STATUS_OK);
    assert(block_channel_close(42U, ch_b) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 4. Duplicate active request rejection                              */
/* ------------------------------------------------------------------ */
static void test_duplicate_active_request(void) {
    printf("test_duplicate_active_request...\n");
    io_channel_config_t cfg = {0};
    void *ch = NULL;
    assert(block_channel_open(42U, &cfg, &ch) == IO_STATUS_OK);

    uint8_t buf[512];
    memset(buf, 0x11, sizeof(buf));
    io_sg_entry_t sg = { .phys_addr = (uintptr_t)buf, .length = 512U };
    memblk_submit_one(42U, ch, 7201ULL, IO_OP_WRITE, 50ULL, 1U, &sg);

    uint32_t rejected_before = (uint32_t)snap(42U).counters.requests_rejected;
    io_request_t dup = {
        .id = 7201ULL, .device_id = 42U, .opcode = IO_OP_WRITE,
        .lba = 51ULL, .block_count = 1U, .segments = &sg, .segment_count = 1U
    };
    assert(block_submit(42U, ch, &dup) == IO_STATUS_INVALID_ARGUMENT);
    assert(snap(42U).counters.requests_rejected == rejected_before + 1U);
    assert(snap(42U).counters.requests_active == 1U);

    memblk_tick();
    poll_one_ok(42U, ch, 7201ULL, 1U);

    /* Identifier is reusable once the previous request completed. */
    assert(block_submit(42U, ch, &dup) == IO_STATUS_OK);
    memblk_tick();
    poll_one_ok(42U, ch, 7201ULL, 1U);
    assert(snap(42U).counters.requests_active == 0U);
    assert(block_channel_close(42U, ch) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 5 & 6. Tracking table exhaustion and recovery                      */
/* ------------------------------------------------------------------ */
static void test_tracking_exhaustion_and_recovery(void) {
    printf("test_tracking_exhaustion_and_recovery...\n");
    td_channel_t *ch = td_open(&g_td[0]);

    io_sg_entry_t unused_sg = {0};
    for (uint32_t i = 0U; i < MAX_TRACKED_FOR_TEST; ++i) {
        io_request_t req = {
            .id = 7300ULL + i,
            .device_id = 200U,
            .opcode = IO_OP_READ,
            .lba = 0ULL,
            .block_count = 1U,
            .segments = &unused_sg,
            .segment_count = 1U
        };
        assert(block_submit(200U, ch, &req) == IO_STATUS_OK);
    }
    assert(ch->pending_count == MAX_TRACKED_FOR_TEST);
    assert(snap(200U).counters.requests_active == MAX_TRACKED_FOR_TEST);

    io_health_snapshot_t before = snap(200U);
    io_request_t extra = {
        .id = 99999ULL, .device_id = 200U, .opcode = IO_OP_READ,
        .lba = 0ULL, .block_count = 1U, .segments = &unused_sg, .segment_count = 1U
    };
    assert(block_submit(200U, ch, &extra) == IO_STATUS_QUEUE_FULL);
    io_health_snapshot_t after = snap(200U);
    assert(after.counters.tracking_exhaustion_events == before.counters.tracking_exhaustion_events + 1U);
    assert(after.counters.queue_full_events == before.counters.queue_full_events + 1U);
    assert(after.counters.requests_active == MAX_TRACKED_FOR_TEST);
    assert(ch->pending_count == MAX_TRACKED_FOR_TEST); /* rejected before driver */

    /* Recovery: complete one entry out of order, then submit again. */
    td_complete_index(&g_td[0], ch, 100U, IO_STATUS_OK, 1U);
    io_completion_t comp;
    uint32_t count = 0U;
    assert(block_poll_completions(200U, ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U && comp.status == IO_STATUS_OK);
    assert(snap(200U).counters.requests_active == MAX_TRACKED_FOR_TEST - 1U);

    assert(block_submit(200U, ch, &extra) == IO_STATUS_OK);
    assert(ch->pending_count == MAX_TRACKED_FOR_TEST);

    /* Complete all remaining outstanding requests. */
    uint32_t total_pending = ch->pending_count;
    for (uint32_t i = 0U; i < total_pending; ++i) {
        td_complete_index(&g_td[0], ch, 0U, IO_STATUS_OK, 1U);
    }
    td_drain_all(200U, ch, total_pending);
    assert(snap(200U).counters.requests_active == 0U);
    assert(block_channel_close(200U, ch) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 7. Partial batch acceptance                                        */
/* ------------------------------------------------------------------ */
static void test_partial_batch_acceptance(void) {
    printf("test_partial_batch_acceptance...\n");

    /* Fallback (individual) path on memblk: 14 existing + 4 batch -> 2 accepted. */
    io_channel_config_t cfg = {0};
    void *ch = NULL;
    assert(block_channel_open(42U, &cfg, &ch) == IO_STATUS_OK);
    io_request_t pre[14];
    memset(pre, 0, sizeof(pre));
    for (uint32_t i = 0U; i < 14U; ++i) {
        pre[i].id = 7400ULL + i;
        pre[i].device_id = 42U;
        pre[i].opcode = IO_OP_FLUSH;
        assert(block_submit(42U, ch, &pre[i]) == IO_STATUS_OK);
    }
    io_request_t batch[4];
    memset(batch, 0, sizeof(batch));
    for (uint32_t i = 0U; i < 4U; ++i) {
        batch[i].id = 7420ULL + i;
        batch[i].device_id = 42U;
        batch[i].opcode = IO_OP_FLUSH;
    }
    uint32_t accepted = 0U;
    io_status_t st = block_submit_batch(42U, ch, batch, 4U, &accepted);
    assert(accepted == 2U);
    assert(st == IO_STATUS_QUEUE_FULL);
    assert(snap(42U).counters.requests_active == 16U);

    memblk_tick();
    td_drain_all(42U, (void *)ch, 16U);
    assert(snap(42U).counters.requests_active == 0U);

    /* The two rejected suffix entries were never accepted by the driver. */
    memblk_tick();
    uint32_t zero = 99U;
    io_completion_t dummy;
    assert(block_poll_completions(42U, ch, &dummy, 0U, &zero) == IO_STATUS_OK);
    assert(zero == 0U);
    assert(block_channel_close(42U, ch) == IO_STATUS_OK);

    /* Native submit_batch partial prefix plus invalid accepted_count clamp. */
    td_channel_t *tdc = td_open(&g_td[0]);
    g_td[0].batch_limit = 2U;
    g_td[0].invalid_accepted_report = false;
    io_request_t tb[5];
    memset(tb, 0, sizeof(tb));
    for (uint32_t i = 0U; i < 5U; ++i) {
        tb[i].id = 7450ULL + i;
        tb[i].device_id = 200U;
        tb[i].opcode = IO_OP_READ;
        tb[i].block_count = 1U;
    }
    accepted = 0U;
    st = block_submit_batch(200U, tdc, tb, 5U, &accepted);
    assert(accepted == 2U);
    assert(st == IO_STATUS_QUEUE_FULL);
    assert(tdc->pending_count == 2U);
    assert(snap(200U).counters.requests_active == 2U);
    td_complete_index(&g_td[0], tdc, 0U, IO_STATUS_OK, 1U);
    td_complete_index(&g_td[0], tdc, 0U, IO_STATUS_OK, 1U);
    td_drain_all(200U, tdc, 2U);
    assert(snap(200U).counters.requests_active == 0U);

    /* Driver reports accepted_count > submitted: must clamp, never OOB. */
    g_td[0].batch_limit = 0U;
    g_td[0].invalid_accepted_report = true;
    io_request_t bad_report[3];
    memset(bad_report, 0, sizeof(bad_report));
    for (uint32_t i = 0U; i < 3U; ++i) {
        bad_report[i].id = 7480ULL + i;
        bad_report[i].device_id = 200U;
        bad_report[i].opcode = IO_OP_READ;
        bad_report[i].block_count = 1U;
    }
    accepted = 0U;
    st = block_submit_batch(200U, tdc, bad_report, 3U, &accepted);
    assert(accepted == 3U);
    assert(st == IO_STATUS_IO_ERROR);
    g_td[0].invalid_accepted_report = false;
    assert(snap(200U).counters.requests_active == 3U);
    for (uint32_t i = 0U; i < 3U; ++i) {
        td_complete_index(&g_td[0], tdc, 0U, IO_STATUS_OK, 1U);
    }
    td_drain_all(200U, tdc, 3U);
    assert(snap(200U).counters.requests_active == 0U);
    assert(block_channel_close(200U, tdc) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 8. Rejected and unsubmitted batch suffix cleanup                   */
/* ------------------------------------------------------------------ */
static void test_batch_suffix_cleanup(void) {
    printf("test_batch_suffix_cleanup...\n");
    td_channel_t *ch = td_open(&g_td[1]); /* no submit_batch -> individual fallback */

    io_request_t batch[4];
    memset(batch, 0, sizeof(batch));
    batch[0].id = 7501ULL; batch[0].device_id = 201U; batch[0].opcode = IO_OP_FLUSH;
    batch[1].id = 7502ULL; batch[1].device_id = 201U; batch[1].opcode = IO_OP_FLUSH;
    batch[2].id = 7503ULL; batch[2].device_id = 201U; batch[2].opcode = 99U; /* invalid */
    batch[3].id = 7504ULL; batch[3].device_id = 201U; batch[3].opcode = IO_OP_FLUSH;

    uint32_t accepted = 0U;
    io_status_t st = block_submit_batch(201U, ch, batch, 4U, &accepted);
    assert(accepted == 2U);
    assert(st == IO_STATUS_INVALID_ARGUMENT);
    assert(ch->pending_count == 2U);
    assert(snap(201U).counters.requests_active == 2U);

    /* The invalid entry and the suffix were not tracked and cannot appear later. */
    batch[3].opcode = IO_OP_FLUSH;
    io_request_t single = batch[3];
    assert(block_submit(201U, ch, &single) == IO_STATUS_OK);
    assert(ch->pending_count == 3U);
    assert(snap(201U).counters.requests_active == 3U);

    /* First entry invalid: complete rejection, zero tracking entries. */
    io_request_t bad_first[2];
    memset(bad_first, 0, sizeof(bad_first));
    bad_first[0].id = 7510ULL; bad_first[0].device_id = 201U; bad_first[0].opcode = 0U;
    bad_first[1].id = 7511ULL; bad_first[1].device_id = 201U; bad_first[1].opcode = IO_OP_FLUSH;
    accepted = 77U;
    st = block_submit_batch(201U, ch, bad_first, 2U, &accepted);
    assert(accepted == 0U);
    assert(st == IO_STATUS_INVALID_ARGUMENT);
    assert(ch->pending_count == 3U);
    assert(snap(201U).counters.requests_active == 3U);

    /* Duplicate id inside a batch truncates the prefix before the duplicate. */
    io_request_t dup_batch[2];
    memset(dup_batch, 0, sizeof(dup_batch));
    dup_batch[0].id = 7520ULL; dup_batch[0].device_id = 201U; dup_batch[0].opcode = IO_OP_FLUSH;
    dup_batch[1] = dup_batch[0];
    accepted = 0U;
    st = block_submit_batch(201U, ch, dup_batch, 2U, &accepted);
    assert(accepted == 1U);
    assert(st == IO_STATUS_INVALID_ARGUMENT);
    assert(ch->pending_count == 4U);
    assert(snap(201U).counters.requests_active == 4U);

    for (uint32_t i = 0U; i < 4U; ++i) {
        td_complete_index(&g_td[1], ch, 0U, IO_STATUS_OK, 0U);
    }
    td_drain_all(201U, ch, 4U);
    assert(snap(201U).counters.requests_active == 0U);
    assert(block_channel_close(201U, ch) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 9. Unknown and duplicate completions                               */
/* ------------------------------------------------------------------ */
static void test_unknown_and_duplicate_completions(void) {
    printf("test_unknown_and_duplicate_completions...\n");
    td_channel_t *ch = td_open(&g_td[0]);
    io_sg_entry_t sg = {0};
    io_request_t req = {
        .id = 7601ULL, .device_id = 200U, .opcode = IO_OP_READ,
        .lba = 0ULL, .block_count = 2U, .segments = &sg, .segment_count = 1U
    };
    assert(block_submit(200U, ch, &req) == IO_STATUS_OK);
    io_health_snapshot_t before = snap(200U);

    io_completion_t unknown = {
        .id = 9999ULL, .device_id = 200U, .status = IO_STATUS_OK, .transferred_blocks = 2U
    };
    td_push_raw(ch, unknown);
    io_completion_t comp;
    uint32_t count = 0U;
    assert(block_poll_completions(200U, ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U);
    io_health_snapshot_t mid = snap(200U);
    assert(mid.counters.invalid_completion_count == before.counters.invalid_completion_count + 1U);
    assert(mid.counters.requests_completed == before.counters.requests_completed);
    assert(mid.counters.reads_completed == before.counters.reads_completed);
    assert(mid.counters.bytes_read == before.counters.bytes_read);
    assert(mid.counters.requests_active == 1U);

    /* Duplicate completion for the same id: only one completion is accounted. */
    td_complete_index(&g_td[0], ch, 0U, IO_STATUS_OK, 2U);
    io_completion_t duplicate = {
        .id = 7601ULL, .device_id = 200U, .status = IO_STATUS_OK, .transferred_blocks = 2U
    };
    assert(ch->comp_count >= 1U);
    td_push_raw(ch, duplicate);
    io_completion_t comps[2];
    assert(block_poll_completions(200U, ch, comps, 2U, &count) == IO_STATUS_OK);
    assert(count == 2U);
    io_health_snapshot_t after = snap(200U);
    assert(after.counters.requests_completed == before.counters.requests_completed + 1U);
    assert(after.counters.reads_completed == before.counters.reads_completed + 1U);
    assert(after.counters.bytes_read == before.counters.bytes_read + 2ULL * 512ULL);
    assert(after.counters.invalid_completion_count == before.counters.invalid_completion_count + 2U);
    assert(after.counters.requests_active == 0U);
    assert(block_channel_close(200U, ch) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 10. Incorrect completion identity                                  */
/* ------------------------------------------------------------------ */
static void test_incorrect_completion_identity(void) {
    printf("test_incorrect_completion_identity...\n");
    td_channel_t *ch_a = td_open(&g_td[0]);
    td_channel_t *ch_b = td_open(&g_td[0]);
    td_channel_t *other_ch = td_open(&g_td[1]);

    io_sg_entry_t sg = {0};
    io_request_t req = {
        .id = 7701ULL, .device_id = 200U, .opcode = IO_OP_READ,
        .lba = 0ULL, .block_count = 1U, .segments = &sg, .segment_count = 1U
    };
    assert(block_submit(200U, ch_a, &req) == IO_STATUS_OK);
    io_health_snapshot_t before = snap(200U);

    /* Wrong device id in completion. */
    io_completion_t wrong_dev = {
        .id = 7701ULL, .device_id = 201U, .status = IO_STATUS_OK, .transferred_blocks = 1U
    };
    td_push_raw(ch_a, wrong_dev);
    io_completion_t comp;
    uint32_t count = 0U;
    assert(block_poll_completions(200U, ch_a, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U);
    assert(snap(200U).counters.invalid_completion_count == before.counters.invalid_completion_count + 1U);
    assert(snap(200U).counters.requests_active == 1U);

    /* Same request id on another channel: wrong-channel completion must not match. */
    io_request_t req_b = req;
    req_b.id = 7702ULL;
    assert(block_submit(200U, ch_b, &req_b) == IO_STATUS_OK);
    io_completion_t wrong_chan = {
        .id = 7702ULL, .device_id = 200U, .status = IO_STATUS_OK, .transferred_blocks = 1U
    };
    td_push_raw(ch_a, wrong_chan); /* delivered on channel A, belongs to B */
    assert(block_poll_completions(200U, ch_a, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U);
    assert(snap(200U).counters.requests_active == 2U);

    /* And a completion on the other device must not release device 200's entry. */
    io_request_t req_other = req;
    req_other.id = 7701ULL;
    req_other.device_id = 201U;
    assert(block_submit(201U, other_ch, &req_other) == IO_STATUS_OK);
    io_completion_t cross = {
        .id = 7701ULL, .device_id = 200U, .status = IO_STATUS_OK, .transferred_blocks = 1U
    };
    td_push_raw(other_ch, cross);
    assert(block_poll_completions(201U, other_ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U);
    assert(snap(200U).counters.requests_active == 2U);
    assert(snap(201U).counters.requests_active == 1U);

    /* Proper completions release each entry exactly once. */
    td_complete_index(&g_td[0], ch_a, 0U, IO_STATUS_OK, 1U);
    td_complete_index(&g_td[0], ch_b, 0U, IO_STATUS_OK, 1U);
    td_complete_index(&g_td[1], other_ch, 0U, IO_STATUS_OK, 1U);
    td_drain_all(200U, ch_a, 1U);
    td_drain_all(200U, ch_b, 1U);
    td_drain_all(201U, other_ch, 1U);
    assert(snap(200U).counters.requests_active == 0U);
    assert(snap(201U).counters.requests_active == 0U);
    assert(block_channel_close(200U, ch_a) == IO_STATUS_OK);
    assert(block_channel_close(200U, ch_b) == IO_STATUS_OK);
    assert(block_channel_close(201U, other_ch) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 11. Short read/write and impossible transfer accounting            */
/* ------------------------------------------------------------------ */
static void test_short_io_accounting(void) {
    printf("test_short_io_accounting...\n");
    td_channel_t *ch = td_open(&g_td[0]);
    io_sg_entry_t sg = {0};

    io_health_snapshot_t before = snap(200U);
    io_request_t rd = {
        .id = 7801ULL, .device_id = 200U, .opcode = IO_OP_READ,
        .lba = 0ULL, .block_count = 4U, .segments = &sg, .segment_count = 1U
    };
    assert(block_submit(200U, ch, &rd) == IO_STATUS_OK);
    td_complete_index(&g_td[0], ch, 0U, IO_STATUS_OK, 2U);
    io_completion_t comp;
    uint32_t count = 0U;
    assert(block_poll_completions(200U, ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U && comp.status == IO_STATUS_OK && comp.transferred_blocks == 2U);

    io_health_snapshot_t after = snap(200U);
    assert(after.counters.short_io_count == before.counters.short_io_count + 1U);
    assert(after.counters.reads_completed == before.counters.reads_completed + 1U);
    assert(after.counters.bytes_read == before.counters.bytes_read + 2ULL * 512ULL);

    io_request_t wr = {
        .id = 7802ULL, .device_id = 200U, .opcode = IO_OP_WRITE,
        .lba = 0ULL, .block_count = 3U, .segments = &sg, .segment_count = 1U
    };
    assert(block_submit(200U, ch, &wr) == IO_STATUS_OK);
    td_complete_index(&g_td[0], ch, 0U, IO_STATUS_OK, 1U);
    assert(block_poll_completions(200U, ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U);
    io_health_snapshot_t after_wr = snap(200U);
    assert(after_wr.counters.short_io_count == before.counters.short_io_count + 2U);
    assert(after_wr.counters.writes_completed == before.counters.writes_completed + 1U);
    assert(after_wr.counters.bytes_written == before.counters.bytes_written + 1ULL * 512ULL);

    /* Impossible completion: transferred_blocks exceeds requested blocks. */
    io_request_t bad = {
        .id = 7803ULL, .device_id = 200U, .opcode = IO_OP_READ,
        .lba = 0ULL, .block_count = 2U, .segments = &sg, .segment_count = 1U
    };
    assert(block_submit(200U, ch, &bad) == IO_STATUS_OK);
    td_complete_index(&g_td[0], ch, 0U, IO_STATUS_OK, 5U);
    assert(block_poll_completions(200U, ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U);
    io_health_snapshot_t after_bad = snap(200U);
    assert(after_bad.counters.invalid_completion_count == before.counters.invalid_completion_count + 1U);
    assert(after_bad.counters.requests_failed == before.counters.requests_failed + 1U);
    assert(after_bad.counters.reads_completed == after_wr.counters.reads_completed);
    assert(after_bad.counters.bytes_read == after_wr.counters.bytes_read);
    assert(after_bad.counters.requests_active == 0U);
    assert(block_channel_close(200U, ch) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 12. Cancellation, racing completion and late completion            */
/* ------------------------------------------------------------------ */
static void test_cancellation_and_late_completion(void) {
    printf("test_cancellation_and_late_completion...\n");
    td_channel_t *ch = td_open(&g_td[0]);
    io_sg_entry_t sg = {0};

    io_health_snapshot_t before = snap(200U);
    io_request_t req = {
        .id = 7901ULL, .device_id = 200U, .opcode = IO_OP_READ,
        .lba = 0ULL, .block_count = 1U, .segments = &sg, .segment_count = 1U
    };
    assert(block_submit(200U, ch, &req) == IO_STATUS_OK);
    assert(block_cancel(200U, ch, 7901ULL) == IO_STATUS_OK);
    io_completion_t comp;
    uint32_t count = 0U;
    assert(block_poll_completions(200U, ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U && comp.id == 7901ULL && comp.status == IO_STATUS_CANCELLED);
    assert(snap(200U).counters.requests_cancelled == before.counters.requests_cancelled + 1U);
    assert(snap(200U).counters.requests_active == 0U);

    /* Late completion after cancellation: invalid, never a second completion. */
    io_completion_t late = {
        .id = 7901ULL, .device_id = 200U, .status = IO_STATUS_OK, .transferred_blocks = 1U
    };
    td_push_raw(ch, late);
    assert(block_poll_completions(200U, ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U);
    assert(snap(200U).counters.invalid_completion_count == before.counters.invalid_completion_count + 1U);
    assert(snap(200U).counters.requests_completed == before.counters.requests_completed);

    /* Cancel raced with an already finished request: completion wins. */
    io_request_t race = req;
    race.id = 7902ULL;
    assert(block_submit(200U, ch, &race) == IO_STATUS_OK);
    td_complete_index(&g_td[0], ch, 0U, IO_STATUS_OK, 1U);
    assert(block_cancel(200U, ch, 7902ULL) == IO_STATUS_INVALID_ARGUMENT);
    assert(block_poll_completions(200U, ch, &comp, 1U, &count) == IO_STATUS_OK);
    assert(count == 1U && comp.id == 7902ULL && comp.status == IO_STATUS_OK);
    assert(snap(200U).counters.requests_active == 0U);
    assert(block_channel_close(200U, ch) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 13. Device removal and channel teardown with outstanding requests  */
/* ------------------------------------------------------------------ */
static void test_device_removal_and_channel_close(void) {
    printf("test_device_removal_and_channel_close...\n");
    td_init_device(&g_td[2], 202U, &g_td_ops_batch, true);
    assert(block_device_register(&g_td[2].dev) == IO_STATUS_OK);
    td_channel_t *ch = td_open(&g_td[2]);

    io_sg_entry_t sg = {0};
    for (uint32_t i = 0U; i < 3U; ++i) {
        io_request_t req = {
            .id = 8000ULL + i, .device_id = 202U, .opcode = IO_OP_READ,
            .lba = 0ULL, .block_count = 1U, .segments = &sg, .segment_count = 1U
        };
        assert(block_submit(202U, ch, &req) == IO_STATUS_OK);
    }
    io_health_snapshot_t before = snap(202U);
    assert(before.counters.requests_active == 3U);

    /* Unregister with outstanding requests purges tracking entries. */
    assert(block_device_unregister(202U) == IO_STATUS_OK);
    /* Snapshot requires a registered device; counters are checked after re-register. */
    assert(block_submit(202U, ch, &(io_request_t){
        .id = 8050ULL, .device_id = 202U, .opcode = IO_OP_READ,
        .block_count = 1U, .segments = &sg, .segment_count = 1U
    }) == IO_STATUS_INVALID_ARGUMENT);

    /* Re-register same id: no stale entries from the removed device. */
    td_init_device(&g_td[2], 202U, &g_td_ops_batch, true);
    assert(block_device_register(&g_td[2].dev) == IO_STATUS_OK);
    io_health_snapshot_t after = snap(202U);
    assert(after.counters.requests_active == 0U);
    assert(after.counters.requests_cancelled == before.counters.requests_cancelled + 3U);
    assert(after.counters.device_removal_count == before.counters.device_removal_count + 1U);

    /* The old id can be used immediately on the re-registered device. */
    td_channel_t *ch2 = td_open(&g_td[2]);
    io_request_t reuse = {
        .id = 8000ULL, .device_id = 202U, .opcode = IO_OP_READ,
        .lba = 0ULL, .block_count = 1U, .segments = &sg, .segment_count = 1U
    };
    assert(block_submit(202U, ch2, &reuse) == IO_STATUS_OK);
    assert(snap(202U).counters.requests_active == 1U);

    /* Closing a channel with pending requests releases tracking entries. */
    io_request_t pending = reuse;
    pending.id = 8001ULL;
    assert(block_submit(202U, ch2, &pending) == IO_STATUS_OK);
    assert(snap(202U).counters.requests_active == 2U);
    assert(block_channel_close(202U, ch2) == IO_STATUS_OK);
    assert(snap(202U).counters.requests_active == 0U);

    /* Reopen channel and reuse the identifiers: nothing stale blocks them. */
    td_channel_t *ch3 = td_open(&g_td[2]);
    assert(block_submit(202U, ch3, &reuse) == IO_STATUS_OK);
    td_complete_index(&g_td[2], ch3, 0U, IO_STATUS_OK, 1U);
    td_drain_all(202U, ch3, 1U);
    assert(block_channel_close(202U, ch3) == IO_STATUS_OK);
    assert(block_device_unregister(202U) == IO_STATUS_OK);
    printf("  -> PASS\n");
}

/* ------------------------------------------------------------------ */
/* 14 & 15. Repeated lifecycle operations and 10,000-op stress         */
/* ------------------------------------------------------------------ */
static void test_repeated_and_10000_operations(void) {
    printf("test_repeated_allocation_and_completion...\n");
    io_channel_config_t cfg = {0};
    void *ch = NULL;
    assert(block_channel_open(42U, &cfg, &ch) == IO_STATUS_OK);

    uint8_t buf[512];
    memset(buf, 0x7C, sizeof(buf));
    io_sg_entry_t sg = { .phys_addr = (uintptr_t)buf, .length = 512U };

    for (uint32_t i = 0U; i < 500U; ++i) {
        memblk_submit_one(42U, ch, 8100ULL, IO_OP_WRITE, (uint64_t)(i % 64U), 1U, &sg);
        assert(snap(42U).counters.requests_active == 1U);
        memblk_tick();
        poll_one_ok(42U, ch, 8100ULL, 1U);
        assert(snap(42U).counters.requests_active == 0U);
    }
    assert(block_channel_close(42U, ch) == IO_STATUS_OK);
    printf("  -> PASS\n");

    printf("test_10000_lifecycle_operations...\n");
    io_channel_config_t cfg_a = {0};
    void *ch0 = NULL;
    void *ch1 = NULL;
    void *ch2 = NULL;
    assert(block_channel_open(42U, &cfg_a, &ch0) == IO_STATUS_OK);
    assert(block_channel_open(43U, &cfg_a, &ch1) == IO_STATUS_OK);
    assert(block_channel_open(42U, &cfg_a, &ch2) == IO_STATUS_OK);

    io_health_snapshot_t start = snap(42U);
    uint64_t t0 = now_ns();
    for (uint32_t i = 0U; i < 10000U; ++i) {
        io_device_id_t dev_id = (i & 1U) ? 43U : 42U;
        void *channel = (i % 3U == 0U) ? ch0 : ((i % 3U == 1U) ? ch1 : ch2);
        io_opcode_t op = (i % 5U == 0U) ? IO_OP_READ : IO_OP_WRITE;
        uint32_t blocks = (op == IO_OP_READ) ? 1U : 1U;
        uint64_t lba = (uint64_t)(i % 128U);
        uint8_t local[512];
        memset(local, (int)(i & 0xFFU), sizeof(local));
        io_sg_entry_t lsg = { .phys_addr = (uintptr_t)local, .length = 512U };
        io_request_t req = {
            .id = 100000ULL + i,
            .device_id = dev_id,
            .opcode = op,
            .lba = lba,
            .block_count = blocks,
            .segments = &lsg,
            .segment_count = 1U,
            .completion_cookie = (void *)(uintptr_t)i
        };
        assert(block_submit(dev_id, channel, &req) == IO_STATUS_OK);
        memblk_tick();
        io_completion_t comp;
        uint32_t count = 0U;
        assert(block_poll_completions(dev_id, channel, &comp, 1U, &count) == IO_STATUS_OK);
        assert(count == 1U);
        assert(comp.id == req.id);
        assert(comp.status == IO_STATUS_OK);
        assert(comp.transferred_blocks == blocks);
        assert(comp.completion_cookie == req.completion_cookie);
    }
    uint64_t t1 = now_ns();
    io_health_snapshot_t finish = snap(42U);
    assert(finish.counters.requests_active == 0U);
    assert(finish.counters.requests_completed >= start.counters.requests_completed + 5000U);

    assert(block_channel_close(42U, ch0) == IO_STATUS_OK);
    assert(block_channel_close(43U, ch1) == IO_STATUS_OK);
    assert(block_channel_close(42U, ch2) == IO_STATUS_OK);

    double ns_per_op = (double)(t1 - t0) / 10000.0;
    printf("  -> 10000 submit+tick+poll in %.3f ms (%.1f ns/op)\n",
           (double)(t1 - t0) / 1e6, ns_per_op);
    printf("  -> PASS\n");
}

int main(void) {
    printf("Starting BH-STORAGE-P0-001A storage lifecycle tests...\n");
    memblk_init();
    td_init_driver();

    test_normal_read_write();
    test_multiple_devices_same_id();
    test_multiple_channels_same_id();
    test_duplicate_active_request();
    test_tracking_exhaustion_and_recovery();
    test_partial_batch_acceptance();
    test_batch_suffix_cleanup();
    test_unknown_and_duplicate_completions();
    test_incorrect_completion_identity();
    test_short_io_accounting();
    test_cancellation_and_late_completion();
    test_device_removal_and_channel_close();
    test_repeated_and_10000_operations();

    td_deinit_driver();
    memblk_deinit();
    printf("All storage lifecycle tests PASSED!\n");
    return 0;
}
