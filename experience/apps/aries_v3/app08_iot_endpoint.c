#include "rt/rt_sync.h"
#include "thejas32_uart.h"
#include "aries_app_common.h"

#define IOT_FRAME_VERSION 1U
#define IOT_FRAME_MAGIC   0xA55AU

typedef struct __attribute__((packed)) {
    uint16_t magic;
    uint8_t version;
    uint8_t msg_type;
    uint32_t seq;
    int32_t payload;
    uint32_t checksum;
} iot_telemetry_frame_t;

#define IOT_QUEUE_CAP 8U
static iot_telemetry_frame_t g_iot_buf[IOT_QUEUE_CAP];
static bh_rt_mqueue_t g_iot_q;
static uint32_t g_iot_seq = 0U;
static uint32_t g_tx_valid = 0U;
static uint32_t g_tx_invalid = 0U;

static uint32_t iot_checksum(const iot_telemetry_frame_t *f) {
    return (uint32_t)f->magic ^ (uint32_t)f->version ^ (uint32_t)f->msg_type ^ f->seq ^ (uint32_t)f->payload;
}

static bool iot_validate_frame(const iot_telemetry_frame_t *f) {
    if (!f) return false;
    if (f->magic != IOT_FRAME_MAGIC || f->version != IOT_FRAME_VERSION) return false;
    return f->checksum == iot_checksum(f);
}

static void task_iot_build(void *arg) {
    (void)arg;
    iot_telemetry_frame_t f;
    f.magic = IOT_FRAME_MAGIC;
    f.version = IOT_FRAME_VERSION;
    f.msg_type = 1U;
    f.seq = ++g_iot_seq;
    f.payload = (int32_t)(bh_rt_now_ms() & 0xFFFFU);
    f.checksum = iot_checksum(&f);
    (void)bh_rt_mqueue_send(&g_iot_q, &f);
}

static void task_iot_tx(void *arg) {
    (void)arg;
    iot_telemetry_frame_t f;
    if (bh_rt_mqueue_recv(&g_iot_q, &f) == BH_RT_OK) {
        if (iot_validate_frame(&f)) {
            g_tx_valid++;
            aries_log("[APP-008] TX v1 seq=");
            aries_log_u32(f.seq);
            aries_log(" payload=");
            aries_log_i32(f.payload);
            aries_log("\n");
        } else {
            g_tx_invalid++;
        }
    }
}

int bh_aries_app_main(void) {
    aries_log("[APP-008] Industrial IoT UART Telemetry Endpoint\n");
    thejas32_uart_init(THEJAS32_UART1_BASE, 100000000UL, 115200U);
    if (bh_rt_mqueue_init(&g_iot_q, g_iot_buf, (uint16_t)sizeof(iot_telemetry_frame_t), IOT_QUEUE_CAP) != BH_RT_OK) {
        return -1;
    }
    if (bh_rt_task_create("iot_build", task_iot_build, NULL, 1U, 100U, 500U) < 0 ||
        bh_rt_task_create("iot_tx", task_iot_tx, NULL, 2U, 200U, 1000U) < 0) {
        return -1;
    }

    bh_rt_sched_run_for_ms(700U);
    if (g_tx_valid < 2U || g_tx_invalid > 0U || g_iot_q.dropped > 0U) {
        aries_log("[APP-008] FAIL: frame validation or queue error\n");
        return -1;
    }
    aries_log("[APP-008] Industrial IoT endpoint verified (tx=");
    aries_log_u32(g_tx_valid);
    aries_log("): PASS\n");
    return 0;
}
