#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/drivers/sensor/replay/sensor_trace_replay.h"
#include "core/drivers/sensor/virtual/virtual_sensors.h"

static void read_file(const char *path, unsigned char **out, size_t *size)
{
    FILE *f = fopen(path, "rb");
    long sz;
    if (f == 0) {
        fprintf(stderr, "cannot open %s\n", path);
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    *out = (unsigned char *)malloc((size_t)sz);
    if (*out == 0) {
        fclose(f);
        exit(1);
    }
    fread(*out, 1, (size_t)sz, f);
    *size = (size_t)sz;
    fclose(f);
}

static void test_validate_malformed(void)
{
    unsigned char buf[64];
    memset(buf, 0, sizeof(buf));
    /* truncated header */
    assert(bh_sensor_trace_validate(buf, 4) == BH_ERR_FAULT);
    /* bad magic */
    memcpy(buf, "XXXXXXXX", 8);
    assert(bh_sensor_trace_validate(buf, BH_SENSOR_TRACE_HEADER_SIZE) != BH_OK);
}

static void test_validate_truncated_record(void)
{
    /* valid header claiming 1 record but no record bytes */
    unsigned char buf[BH_SENSOR_TRACE_HEADER_SIZE];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BHSENS01", 8);
    buf[8] = 1; /* version */
    /* record_count = 1 */
    buf[12] = 1;
    /* record_size = 40 */
    buf[16] = 40;
    assert(bh_sensor_trace_validate(buf, sizeof(buf)) == BH_ERR_FAULT);
}

static void test_invalid_sensor_type(void)
{
    /* Build a minimal trace with one record of invalid type 99 */
    unsigned char buf[BH_SENSOR_TRACE_HEADER_SIZE + BH_SENSOR_TRACE_RECORD_SIZE];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BHSENS01", 8);
    buf[8] = 1;
    buf[12] = 1;
    buf[16] = 40;
    /* record type = 99 */
    buf[24] = 99;
    buf[25] = 1; /* value_count */
    assert(bh_sensor_trace_validate(buf, sizeof(buf)) == BH_OK); /* header valid */
    bh_sensor_trace_replay_t r;
    bh_sensor_trace_replay_init(&r, buf, sizeof(buf));
    bh_sensor_sample_t s;
    assert(bh_sensor_trace_replay_next(&r, &s) != BH_OK);
}

static void test_unsupported_value_count(void)
{
    unsigned char buf[BH_SENSOR_TRACE_HEADER_SIZE + BH_SENSOR_TRACE_RECORD_SIZE];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BHSENS01", 8);
    buf[8] = 1;
    buf[12] = 1;
    buf[16] = 40;
    buf[24] = 1; /* IMU */
    buf[25] = 5; /* unsupported count */
    bh_sensor_trace_replay_t r;
    bh_sensor_trace_replay_init(&r, buf, sizeof(buf));
    bh_sensor_sample_t s;
    assert(bh_sensor_trace_replay_next(&r, &s) != BH_OK);
}

static void test_end_of_trace(void)
{
    unsigned char buf[BH_SENSOR_TRACE_HEADER_SIZE + BH_SENSOR_TRACE_RECORD_SIZE];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BHSENS01", 8);
    buf[8] = 1;
    buf[12] = 1;
    buf[16] = 40;
    buf[24] = 1; /* IMU */
    buf[25] = 3;
    /* set end-of-trace flag in record trace_flags */
    buf[24 + 20] = 1;
    bh_sensor_trace_replay_t r;
    bh_sensor_trace_replay_init(&r, buf, sizeof(buf));
    bh_sensor_sample_t s;
    assert(bh_sensor_trace_replay_next(&r, &s) == BH_OK);
    assert(bh_sensor_trace_replay_eof(&r));
    assert(bh_sensor_trace_replay_next(&r, &s) == BH_ERR_NOT_FOUND);
}

static void test_normal_fixture(void)
{
    unsigned char *data = 0;
    size_t size = 0;
    read_file("tools/simulation/sensors/compact/01_normal_stationary.bin", &data, &size);
    assert(bh_sensor_trace_validate(data, size) == BH_OK);
    bh_sensor_trace_replay_t r;
    bh_sensor_trace_replay_init(&r, data, size);
    bh_sensor_sample_t s;
    int count = 0;
    while (bh_sensor_trace_replay_next(&r, &s) == BH_OK) {
        assert(s.type >= BH_SENSOR_IMU && s.type <= BH_SENSOR_SPEED);
        assert(s.value_count <= BH_SENSOR_MAX_VALUES);
        count++;
    }
    assert(count > 0);
    assert(bh_sensor_trace_replay_eof(&r));
    free(data);
}

static void test_virtual_backward_compat(void)
{
    bh_virtual_sensor_bank_t bank;
    bh_virtual_sensors_init(&bank);
    bh_sensor_sample_t s;
    assert(bh_virtual_sensor_read(&bank, BH_SENSOR_IMU, &s) == BH_OK);
    assert(s.type == BH_SENSOR_IMU);
    assert(bh_virtual_sensors_trace_enabled(&bank) == 0);
}

static void test_trace_backed_virtual(void)
{
    unsigned char *data = 0;
    size_t size = 0;
    read_file("tools/simulation/sensors/compact/01_normal_stationary.bin", &data, &size);
    bh_sensor_trace_replay_t r;
    bh_sensor_trace_replay_init(&r, data, size);
    bh_virtual_sensor_bank_t bank;
    bh_virtual_sensors_init_with_trace(&bank, &r);
    assert(bh_virtual_sensors_trace_enabled(&bank) == 1);
    bh_sensor_sample_t s;
    /* may or may not find IMU depending fixture; should not crash */
    (void)bh_virtual_sensor_read(&bank, BH_SENSOR_IMU, &s);
    free(data);
}

static void test_timestamp_overflow_large(void)
{
    unsigned char buf[BH_SENSOR_TRACE_HEADER_SIZE + BH_SENSOR_TRACE_RECORD_SIZE];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BHSENS01", 8);
    buf[8] = 1;
    buf[12] = 1;
    buf[16] = 40;
    buf[24] = 1;
    buf[25] = 1;
    /* timestamp = max uint64 */
    for (int i = 0; i < 8; i++) buf[24 + 8 + i] = 0xFF;
    bh_sensor_trace_replay_t r;
    bh_sensor_trace_replay_init(&r, buf, sizeof(buf));
    bh_sensor_sample_t s;
    assert(bh_sensor_trace_replay_next(&r, &s) == BH_OK);
    assert(s.timestamp_ns == 0xFFFFFFFFFFFFFFFFULL);
}

static void test_poll_with_clock(void)
{
    unsigned char buf[BH_SENSOR_TRACE_HEADER_SIZE + BH_SENSOR_TRACE_RECORD_SIZE];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BHSENS01", 8);
    buf[8] = 1;
    buf[12] = 1;
    buf[16] = 40;
    buf[24] = 1;
    buf[25] = 1;
    /* timestamp 1000 */
    buf[24 + 8] = 0xE8;
    buf[24 + 8 + 1] = 0x03;
    uint64_t clock = 0;
    bh_sensor_trace_replay_t r;
    bh_sensor_trace_replay_init_with_clock_ptr(&r, buf, sizeof(buf), &clock);
    bh_sensor_sample_t s;
    assert(bh_sensor_trace_replay_poll(&r, &s) == BH_ERR_TRY_AGAIN);
    clock = 2000;
    assert(bh_sensor_trace_replay_poll(&r, &s) == BH_OK);
}

static void test_duplicate_detection(void)
{
    /* two records same timestamp for same sensor */
    unsigned char buf[BH_SENSOR_TRACE_HEADER_SIZE + 2 * BH_SENSOR_TRACE_RECORD_SIZE];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BHSENS01", 8);
    buf[8] = 1;
    buf[12] = 2;
    buf[16] = 40;
    for (int r = 0; r < 2; r++) {
        int off = BH_SENSOR_TRACE_HEADER_SIZE + r * BH_SENSOR_TRACE_RECORD_SIZE;
        buf[off] = 1; /* IMU */
        buf[off + 1] = 1;
        buf[off + 8] = 10; /* timestamp 10 */
    }
    bh_sensor_trace_replay_t r;
    bh_sensor_trace_replay_init(&r, buf, sizeof(buf));
    bh_sensor_sample_t s;
    assert(bh_sensor_trace_replay_next(&r, &s) == BH_OK);
    assert(bh_sensor_trace_replay_last_duplicate(&r) == 0);
    assert(bh_sensor_trace_replay_next(&r, &s) == BH_OK);
    assert(bh_sensor_trace_replay_last_duplicate(&r) == 1);
}

int main(void)
{
    test_validate_malformed();
    test_validate_truncated_record();
    test_invalid_sensor_type();
    test_unsupported_value_count();
    test_end_of_trace();
    test_normal_fixture();
    test_virtual_backward_compat();
    test_trace_backed_virtual();
    test_timestamp_overflow_large();
    test_poll_with_clock();
    test_duplicate_detection();
    printf("test_sensor_trace_replay passed.\\n");
    return 0;
}
