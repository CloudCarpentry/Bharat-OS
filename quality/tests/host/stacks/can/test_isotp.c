#include "stack/can/isotp.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "CHECK failed at line %d\n", __LINE__); return 1; } } while (0)

typedef struct {
    bh_isotp_session_t *target;
    can_frame_t last;
    uint64_t now;
    uint32_t submissions;
    uint32_t backpressure;
} bus_endpoint_t;

static bh_status_t endpoint_tx(const can_frame_t *frame, void *context)
{
    bus_endpoint_t *endpoint = (bus_endpoint_t *)context;
    if (endpoint->backpressure > 0U) {
        endpoint->backpressure--;
        return BH_ERR_BUFFER_FULL;
    }
    endpoint->last = *frame;
    endpoint->submissions++;
    bh_status_t status = bh_isotp_rx_feed(endpoint->target, frame, endpoint->now);
    if (status == BH_ERR_BAD_STATE || status == BH_ERR_INVALID_ARGUMENT ||
        status == BH_ERR_NOT_SUPPORTED || status == BH_ERR_RESOURCE_EXHAUSTED ||
        status == BH_ERR_OVERFLOW) {
        return status;
    }
    return BH_OK;
}

static void init_endpoint(bus_endpoint_t *endpoint,
                          bh_isotp_session_t *session,
                          bh_isotp_session_t *target,
                          uint32_t tx_id,
                          uint32_t rx_id,
                          uint8_t *rx_buffer,
                          uint32_t rx_size,
                          uint8_t block_size,
                          uint32_t stmin_us,
                          uint16_t max_wait)
{
    bh_isotp_config_t config;
    memset(&config, 0, sizeof(config));
    config.tx_can_id = tx_id;
    config.rx_can_id = rx_id;
    config.tx_is_extended = false;
    config.rx_is_extended = false;
    config.block_size = block_size;
    config.stmin_us = stmin_us;
    config.rx_timeout_us = 100000U;
    config.tx_timeout_us = 100000U;
    config.max_wait_frames = max_wait;
    config.max_message_length = BH_ISOTP_MAX_PAYLOAD;
    config.transmit = endpoint_tx;
    config.transmit_context = endpoint;
    assert(bh_isotp_init(session, &config, rx_buffer, rx_size) == BH_OK);
    endpoint->target = target;
    endpoint->now = 0U;
    endpoint->submissions = 0U;
    endpoint->backpressure = 0U;
}

static can_frame_t sf(uint32_t id, const uint8_t *payload, uint8_t length)
{
    can_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.id = id;
    frame.dlc = 8U;
    frame.data_len = 8U;
    frame.kind = CAN_FRAME_DATA;
    frame.data[0] = length;
    memcpy(&frame.data[1], payload, length);
    return frame;
}

static bh_status_t noop_tx(const can_frame_t *frame, void *context)
{
    (void)frame;
    (void)context;
    return BH_OK;
}

static int test_single_frame(void)
{
    bh_isotp_session_t tx;
    bh_isotp_session_t rx;
    uint8_t tx_rx[64];
    uint8_t rx_rx[64];
    uint8_t payload[] = {1, 2, 3, 4, 5, 6, 7};
    bus_endpoint_t tx_bus;
    bus_endpoint_t rx_bus;

    memset(&tx_bus, 0, sizeof(tx_bus));
    memset(&rx_bus, 0, sizeof(rx_bus));
    memset(tx_rx, 0, sizeof(tx_rx));
    memset(rx_rx, 0, sizeof(rx_rx));
    init_endpoint(&tx_bus, &tx, &rx, 0x7A0U, 0x7A1U, tx_rx, sizeof(tx_rx), 0U, 0U, 2U);
    tx_bus.target = &rx;
    init_endpoint(&rx_bus, &rx, &tx, 0x7A1U, 0x7A0U, rx_rx, sizeof(rx_rx), 0U, 0U, 2U);
    rx_bus.target = &tx;
    bh_status_t send_status = bh_isotp_tx_send(&tx, payload, sizeof(payload), 0U);
    if (send_status != BH_OK) {
        fprintf(stderr, "tx_send status=%d state=%d err=%d\n",
                (int)send_status, (int)bh_isotp_state(&tx),
                (int)bh_isotp_last_error(&tx));
        return 1;
    }
    tx.state = BH_ISOTP_STATE_TX_WAIT_FC;
    tx.tx_deadline_us = 1000U;
    if (!bh_isotp_rx_is_complete(&rx)) {
        fprintf(stderr, "rx incomplete state=%d offset=%u length=%u err=%d\n",
                (int)bh_isotp_state(&rx), rx.rx_offset, rx.rx_length,
                (int)bh_isotp_last_error(&rx));
        return 1;
    }
    CHECK(bh_isotp_rx_length(&rx) == sizeof(payload));
    CHECK(memcmp(bh_isotp_rx_buffer(&rx), payload, sizeof(payload)) == 0);

    bh_isotp_reset(&tx);
    CHECK(bh_isotp_state(&tx) == BH_ISOTP_STATE_IDLE);
    return 0;
}

static int test_multiframe_and_rollover(void)
{
    bh_isotp_session_t tx;
    bh_isotp_session_t rx;
    uint8_t tx_rx[512];
    uint8_t rx_rx[512];
    uint8_t payload[409];
    bus_endpoint_t tx_bus;
    bus_endpoint_t rx_bus;

    memset(&tx_bus, 0, sizeof(tx_bus));
    memset(&rx_bus, 0, sizeof(rx_bus));
    for (uint32_t i = 0U; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)(i * 37U);
    }
    init_endpoint(&tx_bus, &tx, &rx, 0x700U, 0x701U, tx_rx, sizeof(tx_rx), 0U, 1000U, 3U);
    init_endpoint(&rx_bus, &rx, &tx, 0x701U, 0x700U, rx_rx, sizeof(rx_rx), 0U, 1000U, 3U);
    tx.config.tx_timeout_us = 1000000U;
    rx.config.rx_timeout_us = 1000000U;

    tx_bus.target = &rx;
    rx_bus.target = &tx;
    tx_bus.now = 0U;
    rx_bus.now = 0U;
    bh_status_t mf_send_status = bh_isotp_tx_send(&tx, payload, sizeof(payload), 0U);
    if (mf_send_status != BH_OK) {
        fprintf(stderr, "mf tx_send status=%d state=%d err=%d\n",
                (int)mf_send_status, (int)bh_isotp_state(&tx),
                (int)bh_isotp_last_error(&tx));
        return 1;
    }
    for (uint32_t us = 1000U; us <= 500000U && bh_isotp_state(&tx) != BH_ISOTP_STATE_IDLE; us += 1000U) {
        tx_bus.now = us;
        rx_bus.now = us;
        bh_status_t poll_status = bh_isotp_tx_poll(&tx, us);
        if (poll_status != BH_OK) {
            fprintf(stderr, "tx_poll us=%u status=%d state=%d err=%d\n",
                    us, (int)poll_status, (int)bh_isotp_state(&tx),
                    (int)bh_isotp_last_error(&tx));
            return 1;
        }
        bh_status_t rx_poll_status = bh_isotp_rx_poll(&rx, us);
        if (rx_poll_status != BH_OK && rx_poll_status != BH_ERR_TRY_AGAIN) {
            fprintf(stderr, "rx_poll us=%u status=%d state=%d err=%d\n",
                    us, (int)rx_poll_status, (int)bh_isotp_state(&rx),
                    (int)bh_isotp_last_error(&rx));
            return 1;
        }
        rx_bus.now = us;
    }
    if (!bh_isotp_rx_is_complete(&rx)) {
        fprintf(stderr, "mf rx incomplete state=%d offset=%u length=%u err=%d\n",
                (int)bh_isotp_state(&rx), rx.rx_offset, rx.rx_length,
                (int)bh_isotp_last_error(&rx));
        fprintf(stderr, "mf tx state=%d err=%d\n",
                (int)bh_isotp_state(&tx), (int)bh_isotp_last_error(&tx));
        return 1;
    }
    if (bh_isotp_rx_length(&rx) != sizeof(payload)) {
        fprintf(stderr, "rx length=%u expected=%u\n",
                bh_isotp_rx_length(&rx), (uint32_t)sizeof(payload));
        return 1;
    }
    if (memcmp(bh_isotp_rx_buffer(&rx), payload, sizeof(payload)) != 0) {
        fprintf(stderr, "rx payload mismatch\n");
        return 1;
    }
    return 0;
}

static int test_boundary_and_max(void)
{
    bh_isotp_session_t rx;
    uint8_t buffer[4095];
    bh_isotp_config_t config;
    memset(&config, 0, sizeof(config));
    config.tx_can_id = 0x123U;
    config.rx_can_id = 0x123U;
    config.block_size = 0U;
    config.stmin_us = 0U;
    config.rx_timeout_us = 1000U;
    config.tx_timeout_us = 1000U;
    config.max_wait_frames = 2U;
    config.max_message_length = BH_ISOTP_MAX_PAYLOAD;
    config.transmit = noop_tx;
    CHECK(bh_isotp_init(&rx, &config, buffer, sizeof(buffer)) == BH_OK);

    uint8_t payload7[7] = {1,2,3,4,5,6,7};
    can_frame_t frame = sf(0x123U, payload7, 7U);
    CHECK(bh_isotp_rx_feed(&rx, &frame, 0U) == BH_OK);
    CHECK(bh_isotp_rx_is_complete(&rx));
    CHECK(bh_isotp_rx_length(&rx) == 7U);

    bh_isotp_reset(&rx);
    CHECK(bh_isotp_init(&rx, &config, buffer, sizeof(buffer)) == BH_OK);
    can_frame_t ff;
    memset(&ff, 0, sizeof(ff));
    ff.id = 0x123U;
    ff.dlc = 8U;
    ff.data_len = 8U;
    ff.kind = CAN_FRAME_DATA;
    ff.data[0] = 0x10U;
    ff.data[1] = 8U;
    memset(&ff.data[2], 0xA5, 6U);
    CHECK(bh_isotp_rx_feed(&rx, &ff, 0U) == BH_OK);
    CHECK(bh_isotp_rx_feed(&rx, &ff, 0U) == BH_ERR_BAD_STATE);

    bh_isotp_reset(&rx);
    CHECK(bh_isotp_init(&rx, &config, buffer, sizeof(buffer)) == BH_OK);
    memset(&ff, 0, sizeof(ff));
    ff.id = 0x123U;
    ff.dlc = 8U;
    ff.data_len = 8U;
    ff.kind = CAN_FRAME_DATA;
    ff.data[0] = 0x10U;
    ff.data[1] = 7U;
    CHECK(bh_isotp_rx_feed(&rx, &ff, 0U) == BH_ERR_INVALID_ARGUMENT);

    bh_isotp_reset(&rx);
    CHECK(bh_isotp_init(&rx, &config, buffer, 7U) == BH_OK);
    frame = sf(0x123U, payload7, 7U);
    CHECK(bh_isotp_rx_feed(&rx, &frame, 0U) == BH_OK);
    frame.data[0] = 8U;
    CHECK(bh_isotp_rx_feed(&rx, &frame, 0U) == BH_ERR_INVALID_ARGUMENT);
    return 0;
}

static int test_wait_overflow_sequence_timeout(void)
{
    bh_isotp_session_t tx;
    bh_isotp_session_t rx;
    uint8_t tx_rx[512];
    uint8_t rx_rx[512];
    uint8_t payload[20] = {0};
    bus_endpoint_t tx_bus;
    bus_endpoint_t rx_bus;

    init_endpoint(&tx_bus, &tx, &rx, 0x600U, 0x601U, tx_rx, sizeof(tx_rx), 0U, 0U, 2U);
    init_endpoint(&rx_bus, &rx, &tx, 0x601U, 0x600U, rx_rx, sizeof(rx_rx), 0U, 0U, 2U);
    tx_bus.target = &rx;
    rx_bus.target = &tx;
    CHECK(bh_isotp_tx_send(&tx, payload, sizeof(payload), 0U) == BH_OK);
    tx.state = BH_ISOTP_STATE_TX_WAIT_FC;
    tx.tx_deadline_us = 1000U;

    can_frame_t fc_wait;
    memset(&fc_wait, 0, sizeof(fc_wait));
    fc_wait.id = 0x601U;
    fc_wait.dlc = 8U;
    fc_wait.data_len = 8U;
    fc_wait.kind = CAN_FRAME_DATA;
    fc_wait.data[0] = 0x31U;
    fc_wait.data[1] = 0U;
    fc_wait.data[2] = 0U;
    bh_status_t wait1 = bh_isotp_rx_feed(&tx, &fc_wait, 100U);
    if (wait1 != BH_OK) {
        fprintf(stderr, "wait1 status=%d state=%d err=%d\n",
                (int)wait1, (int)bh_isotp_state(&tx),
                (int)bh_isotp_last_error(&tx));
        return 1;
    }
    CHECK(bh_isotp_rx_feed(&tx, &fc_wait, 200U) == BH_OK);
    CHECK(bh_isotp_rx_feed(&tx, &fc_wait, 300U) ==
          BH_ERR_OVERFLOW);

    bh_isotp_reset(&tx);
    tx.state = BH_ISOTP_STATE_TX_WAIT_FC;
    tx.tx_deadline_us = 1000U;
    CHECK(bh_isotp_tx_poll(&tx, 100001U) == BH_ERR_TIMEOUT);

    can_frame_t bad_sf = sf(0x601U, payload, 1U);
    CHECK(bh_isotp_rx_feed(&rx, &bad_sf, 0U) == BH_OK);
    return 0;
}

static int test_malformed_random(void)
{
    bh_isotp_session_t rx;
    uint8_t buffer[4095];
    bh_isotp_config_t config;
    memset(&config, 0, sizeof(config));
    config.tx_can_id = 0x222U;
    config.rx_can_id = 0x222U;
    config.block_size = 1U;
    config.stmin_us = 100U;
    config.rx_timeout_us = 100U;
    config.tx_timeout_us = 100U;
    config.max_wait_frames = 2U;
    config.max_message_length = 4095U;
    CHECK(bh_isotp_init(&rx, &config, buffer, sizeof(buffer)) == BH_OK);

    uint32_t seed = 0xA5A5A5A5U;
    for (uint32_t i = 0U; i < 10000U; i++) {
        seed = seed * 1664525U + 1013904223U;
        can_frame_t frame;
        memset(&frame, 0, sizeof(frame));
        frame.id = (seed & 1U) ? 0x222U : 0x223U;
        frame.dlc = (uint8_t)((seed >> 8U) & 15U);
        frame.data_len = frame.dlc > 8U ? 8U : frame.dlc;
        frame.kind = (seed & 2U) ? CAN_FRAME_REMOTE : CAN_FRAME_DATA;
        frame.is_fd = (seed & 4U) != 0U;
        for (uint32_t j = 0U; j < CAN_MAX_DATA_LEN; j++) {
            seed = seed * 1664525U + 1013904223U;
            frame.data[j] = (uint8_t)seed;
        }
        bh_status_t status = bh_isotp_rx_feed(&rx, &frame, i);
        (void)status;
        bh_isotp_rx_poll(&rx, i);
    }
    return 0;
}

static int test_backpressure_reset_cancel(void)
{
    bh_isotp_session_t tx;
    bh_isotp_session_t rx;
    uint8_t tx_rx[64];
    uint8_t rx_rx[64];
    uint8_t payload[7] = {1,2,3,4,5,6,7};
    bus_endpoint_t tx_bus;
    bus_endpoint_t rx_bus;

    memset(&tx_bus, 0, sizeof(tx_bus));
    memset(&rx_bus, 0, sizeof(rx_bus));
    init_endpoint(&tx_bus, &tx, &rx, 0x500U, 0x501U, tx_rx, sizeof(tx_rx), 0U, 0U, 2U);
    init_endpoint(&rx_bus, &rx, &tx, 0x501U, 0x500U, rx_rx, sizeof(rx_rx), 0U, 0U, 2U);
    tx_bus.target = &rx;
    rx_bus.target = &tx;
    tx_bus.backpressure = 2U;

    CHECK(bh_isotp_tx_send(&tx, payload, sizeof(payload), 0U) ==
          BH_ERR_BUFFER_FULL);
    CHECK(bh_isotp_tx_poll(&tx, 1U) == BH_ERR_BUFFER_FULL);
    CHECK(bh_isotp_tx_poll(&tx, 2U) == BH_OK);
    CHECK(bh_isotp_rx_is_complete(&rx));

    bh_isotp_cancel(&tx);
    bh_isotp_reset(&rx);
    CHECK(bh_isotp_state(&tx) == BH_ISOTP_STATE_IDLE);
    CHECK(!bh_isotp_rx_is_complete(&rx));
    return 0;
}

int main(void)
{
    if (test_single_frame()) return 1;
    if (test_multiframe_and_rollover()) return 1;
    if (test_boundary_and_max()) return 1;
    if (test_wait_overflow_sequence_timeout()) return 1;
    if (test_malformed_random()) return 1;
    if (test_backpressure_reset_cancel()) return 1;
    puts("test_isotp passed.");
    return 0;
}
