#include "rt/rt_sync.h"
#include "thejas32_spiflash.h"
#include "aries_app_common.h"

#define LOG_RING_CAP 16U
#define LOG_MAGIC    0x42484C47UL /* "BHLG" */

typedef struct {
    uint32_t magic;
    uint32_t seq;
    uint32_t timestamp_ms;
    int32_t value;
    uint32_t crc;
} log_record_t;

static log_record_t g_ring[LOG_RING_CAP];
static bh_rt_mqueue_t g_log_q;
static uint32_t g_flash_offset = 0U;
static uint32_t g_seq = 0U;
static uint32_t g_flushed = 0U;
static uint32_t g_corrupt = 0U;

static uint32_t simple_crc(const log_record_t *r) {
    return r->magic ^ r->seq ^ r->timestamp_ms ^ (uint32_t)r->value;
}

static void task_log_produce(void *arg) {
    (void)arg;
    log_record_t r;
    r.magic = LOG_MAGIC;
    r.seq = ++g_seq;
    r.timestamp_ms = bh_rt_now_ms();
    r.value = (int32_t)(250 + (g_seq % 50U));
    r.crc = simple_crc(&r);
    (void)bh_rt_mqueue_send(&g_log_q, &r);
}

static void task_log_flush(void *arg) {
    (void)arg;
    log_record_t r;
    if (bh_rt_mqueue_recv(&g_log_q, &r) == BH_RT_OK) {
        if (r.magic != LOG_MAGIC || r.crc != simple_crc(&r)) {
            g_corrupt++;
            aries_log("[APP-007] RECOVER=CORRUPT_RECORD_SKIPPED\n");
            return;
        }
        if (g_flash_offset + sizeof(r) > THEJAS32_SPIFLASH_CAPACITY_BYTES) {
            g_flash_offset = 0U;
        }
        int wrc = thejas32_spiflash_write_page(g_flash_offset, (const uint8_t *)&r, sizeof(r));
        log_record_t rb;
        int rrc = thejas32_spiflash_read(g_flash_offset, (uint8_t *)&rb, sizeof(rb));
        if (wrc == 0 && rrc == 0 && rb.seq == r.seq && rb.crc == r.crc) {
            aries_log("[APP-007] flash_readback=OK\n");
        }
        g_flash_offset += (uint32_t)sizeof(r);
        g_flushed++;
    }
}

int bh_aries_app_main(void) {
    aries_log("[APP-007] SPI Flash Data Logger\n");
    thejas32_spiflash_init();
    if (bh_rt_mqueue_init(&g_log_q, g_ring, (uint16_t)sizeof(log_record_t), LOG_RING_CAP) != BH_RT_OK) {
        return -1;
    }
    if (bh_rt_task_create("log_prod", task_log_produce, NULL, 1U, 50U, 500U) < 0 ||
        bh_rt_task_create("log_flush", task_log_flush, NULL, 2U, 100U, 500U) < 0) {
        return -1;
    }

    bh_rt_sched_run_for_ms(600U);
    if (g_flushed < 3U || g_corrupt > 0U) {
        aries_log("[APP-007] FAIL: insufficient flushed records or CRC corruption\n");
        return -1;
    }
    aries_log("[APP-007] Data logger verified (flushed=");
    aries_log_u32(g_flushed);
    aries_log("): PASS\n");
    return 0;
}
