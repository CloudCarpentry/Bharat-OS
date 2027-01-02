#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bharat/stacks/storage/fs/fat32.h"
#include "bharat/stacks/storage/partition.h"
#include "bharat/stacks/storage/sd_block.h"
#include "bharat/stacks/storage/sd_protocol.h"
#include "bharat/stacks/storage/sd_virtual.h"
#include "bharat/stacks/storage/volume.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_EQ_U(a, b) do { \
    unsigned long long _va = (unsigned long long)(a); \
    unsigned long long _vb = (unsigned long long)(b); \
    if (_va == _vb) { g_pass++; } \
    else { g_fail++; printf("FAIL %s:%d: %s=%llu expected %llu\n", \
                            __FILE__, __LINE__, #a, _va, _vb); } \
} while (0)

static void section(const char *name) {
    printf("== %s ==\n", name);
}

/* ------------------------------------------------------------------ */
/* Deterministic PRNG                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    uint64_t state;
} rng_t;

static uint64_t rng_next(rng_t *r) {
    uint64_t x = r->state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    r->state = x;
    return x;
}

static uint32_t rng_range(rng_t *r, uint32_t n) {
    if (n == 0U) return 0U;
    return (uint32_t)(rng_next(r) % n);
}

/* ------------------------------------------------------------------ */
/* Fake monotonic clock                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    uint64_t now_ns;
    uint64_t step_ns;
    uint64_t calls;
} fake_clock_t;

static uint64_t fake_now(void *ctx) {
    fake_clock_t *c = (fake_clock_t *)ctx;
    uint64_t v = c->now_ns;
    c->now_ns += c->step_ns;
    c->calls++;
    return v;
}

static double wall_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* ------------------------------------------------------------------ */
/* Virtual card fixture                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    bh_sd_vcard_t vc;
    bh_sd_card_t card;
    bh_sd_transport_ops_t ops;
    fake_clock_t clk;
} fixture_t;

static void fixture_setup(fixture_t *fx,
                          const bh_sd_vcard_config_t *vcfg_in,
                          const bh_sd_config_t *cfg_in) {
    memset(fx, 0, sizeof(*fx));
    fx->clk.now_ns = 1000000ULL;
    fx->clk.step_ns = 1000000ULL; /* 1 ms of injected time per clock read */
    bh_sd_vcard_config_t vcfg;
    if (vcfg_in) vcfg = *vcfg_in;
    else bh_sd_vcard_config_default(&vcfg);
    if (!vcfg.clock.now_ns) {
        vcfg.clock.now_ns = fake_now;
        vcfg.clock.ctx = &fx->clk;
    }
    bh_sd_status_t st = bh_sd_vcard_init(&fx->vc, &vcfg);
    CHECK(st == BH_SD_OK);
    bh_sd_vcard_transport_init(&fx->vc, &fx->ops);
    bh_sd_config_t cfg;
    if (cfg_in) cfg = *cfg_in;
    else bh_sd_config_default(&cfg);
    bh_sd_clock_t ck = { fake_now, &fx->clk };
    st = bh_sd_card_init(&fx->card, &fx->ops, &ck, &cfg);
    CHECK(st == BH_SD_OK);
}

static bh_sd_status_t fixture_init(fixture_t *fx) {
    return bh_sd_init(&fx->card);
}

/* ------------------------------------------------------------------ */
/* Hex helpers                                                        */
/* ------------------------------------------------------------------ */

static bool hex_to_bytes(const char *hex, uint8_t *out, size_t out_len) {
    if (!hex || strlen(hex) != out_len * 2U) return false;
    for (size_t i = 0U; i < out_len; ++i) {
        unsigned int v = 0U;
        if (sscanf(hex + i * 2U, "%2x", &v) != 1) return false;
        out[i] = (uint8_t)v;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* CRC and command framing                                            */
/* ------------------------------------------------------------------ */

static void test_framing(void) {
    section("CRC and command framing");
    uint8_t f[6];
    bh_sd_command_encode(0, 0, f);
    uint8_t exp0[6] = { 0x40, 0x00, 0x00, 0x00, 0x00, 0x95 };
    CHECK(memcmp(f, exp0, 6) == 0);

    bh_sd_command_encode(8, 0x1AA, f);
    uint8_t exp8[6] = { 0x48, 0x00, 0x00, 0x01, 0xAA, 0x87 };
    CHECK(memcmp(f, exp8, 6) == 0);

    bh_sd_command_encode(55, 0, f);
    CHECK((f[0] & 0xC0U) == 0x40U);
    CHECK((f[5] & 0x01U) == 1U);
    CHECK(bh_sd_crc7(f, 5) == ((f[5] >> 1U) & 0x7FU));

    const uint8_t check[] = "123456789";
    CHECK_EQ_U(bh_sd_crc16(check, 9), 0x31C3U);
    CHECK(bh_sd_crc16_check(check, 9, 0x31C3U));
    CHECK(!bh_sd_crc16_check(check, 9, 0x31C2U));

    bh_sd_parse_spi_r1(0xFF, NULL);
    bh_sd_r1_t r1;
    CHECK(bh_sd_parse_spi_r1(0xFF, &r1) == BH_SD_ERR_UNEXPECTED_RESPONSE);
    CHECK(bh_sd_parse_spi_r1(0x01, &r1) == BH_SD_OK);
    CHECK(r1.idle && !r1.error);
    CHECK(bh_sd_parse_spi_r1(0x44, &r1) == BH_SD_OK);
    CHECK(r1.illegal_command && r1.parameter_error && r1.error);
    CHECK(bh_sd_parse_spi_r1(0x08, &r1) == BH_SD_OK);
    CHECK(r1.com_crc_error && r1.error);

    CHECK(bh_sd_parse_native_r1(0x80000000U, &r1) == BH_SD_OK);
    CHECK(r1.out_of_range && r1.error);
    CHECK(bh_sd_parse_native_r1(0x00400000U, &r1) == BH_SD_OK);
    CHECK(r1.illegal_command && r1.error);
    CHECK(bh_sd_parse_native_r1(0x00000001U, &r1) == BH_SD_OK);
    CHECK(r1.idle && !r1.error);
    CHECK(bh_sd_parse_native_r1(0x00000100U, &r1) == BH_SD_OK);
    CHECK(r1.ready_for_data && !r1.error);
    CHECK(bh_sd_parse_native_r1(0x00002400U, &r1) == BH_SD_OK);
    CHECK_EQ_U(r1.state, 2U);
}

/* ------------------------------------------------------------------ */
/* Independent fixtures                                               */
/* ------------------------------------------------------------------ */

static uint8_t g_valid_csd[8][16];
static size_t g_valid_csd_count = 0U;

static void test_fixtures(const char *dir) {
    section("independent metadata fixtures");
    char path[1024];
    snprintf(path, sizeof(path), "%s/sd_fixtures.txt", dir);
    FILE *fp = fopen(path, "r");
    if (!fp) {
        printf("FAIL cannot open %s\n", path);
        g_fail++;
        return;
    }
    char line[512];
    int csd_n = 0, cid_n = 0, ocr_n = 0, scr_n = 0, bad_n = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char tag[16], hex[128];
        if (sscanf(line, "%15[^|]|%127[^|]", tag, hex) != 2) continue;

        if (strcmp(tag, "CSD") == 0) {
            char mode[16];
            unsigned long long cap, bs, struct_, ccc, rbl;
            uint8_t raw[16];
            CHECK(hex_to_bytes(hex, raw, 16U));
            int n = sscanf(line, "CSD|%127[^|]|%llu|%llu|%15[^|]|%llu|%llu|%llu",
                           hex, &cap, &bs, mode, &struct_, &ccc, &rbl);
            CHECK(n == 7);
            bh_sd_csd_t csd;
            CHECK(bh_sd_parse_csd(raw, &csd) == BH_SD_OK);
            CHECK_EQ_U(csd.capacity_bytes, cap);
            CHECK_EQ_U(csd.block_size, bs);
            CHECK_EQ_U(csd.structure, struct_);
            CHECK_EQ_U(csd.ccc, ccc);
            CHECK_EQ_U(csd.read_bl_len, rbl);
            CHECK_EQ_U(csd.capacity_blocks, cap / 512ULL);
            CHECK(csd.supports_read);
            CHECK(csd.supports_app_cmd);
            if (strcmp(mode, "byte") == 0) {
                CHECK(csd.byte_addressed && !csd.block_addressed);
            } else {
                CHECK(csd.block_addressed && !csd.byte_addressed);
            }
            if (g_valid_csd_count < 8U) {
                memcpy(g_valid_csd[g_valid_csd_count++], raw, 16U);
            }
            csd_n++;
        } else if (strcmp(tag, "CID") == 0) {
            uint8_t raw[16];
            CHECK(hex_to_bytes(hex, raw, 16U));
            unsigned long long man, oem, rev, serial, year, month;
            char name[16];
            int n = sscanf(line, "CID|%127[^|]|%llu|%llu|%15[^|]|%llu|%llu|%llu|%llu",
                           hex, &man, &oem, name, &rev, &serial, &year, &month);
            CHECK(n == 8);
            bh_sd_cid_t cid;
            CHECK(bh_sd_parse_cid(raw, &cid) == BH_SD_OK);
            CHECK_EQ_U(cid.manufacturer_id, man);
            CHECK_EQ_U(cid.oem_id, oem);
            CHECK(strcmp(cid.product_name, name) == 0);
            CHECK_EQ_U(cid.product_revision, rev);
            CHECK_EQ_U(cid.serial_number, serial);
            CHECK_EQ_U(cid.manufacturing_year, year);
            CHECK_EQ_U(cid.manufacturing_month, month);
            cid_n++;
        } else if (strcmp(tag, "OCR") == 0) {
            char hex8[16];
            unsigned int raw, window, ccs, ready, s18a;
            int n = sscanf(line, "OCR|%15[^|]|%x|%u|%u|%u", hex8, &window, &ccs, &ready, &s18a);
            CHECK(n == 5);
            if (sscanf(hex8, "%x", &raw) != 1) raw = 0;
            bh_sd_ocr_t ocr;
            CHECK(bh_sd_parse_ocr(raw, &ocr) == BH_SD_OK);
            CHECK_EQ_U(ocr.voltage_window, window);
            CHECK_EQ_U(ocr.ccs, ccs);
            CHECK_EQ_U(ocr.power_up_status, ready);
            CHECK_EQ_U(ocr.s18a, s18a);
            ocr_n++;
        } else if (strcmp(tag, "SCR") == 0) {
            uint8_t raw[8];
            CHECK(hex_to_bytes(hex, raw, 8U));
            unsigned int spec, bw, wide, spec3;
            int n = sscanf(line, "SCR|%127[^|]|%u|%u|%u|%u", hex, &spec, &bw, &wide, &spec3);
            CHECK(n == 5);
            bh_sd_scr_t scr;
            CHECK(bh_sd_parse_scr(raw, &scr) == BH_SD_OK);
            CHECK_EQ_U(scr.sd_spec, spec);
            CHECK_EQ_U(scr.bus_width, bw);
            CHECK_EQ_U(scr.wide_bus, wide);
            CHECK_EQ_U(scr.spec3, spec3);
            scr_n++;
        } else if (strcmp(tag, "BADCSD") == 0) {
            uint8_t raw[16];
            CHECK(hex_to_bytes(hex, raw, 16U));
            bh_sd_csd_t csd;
            CHECK(bh_sd_parse_csd(raw, &csd) != BH_SD_OK);
            bad_n++;
        } else if (strcmp(tag, "BADCID") == 0) {
            uint8_t raw[16];
            CHECK(hex_to_bytes(hex, raw, 16U));
            bh_sd_cid_t cid;
            CHECK(bh_sd_parse_cid(raw, &cid) != BH_SD_OK);
            bad_n++;
        } else if (strcmp(tag, "BADSCR") == 0) {
            uint8_t raw[8];
            CHECK(hex_to_bytes(hex, raw, 8U));
            bh_sd_scr_t scr;
            CHECK(bh_sd_parse_scr(raw, &scr) != BH_SD_OK);
            bad_n++;
        }
    }
    fclose(fp);
    CHECK_EQ_U(csd_n, 7U);
    CHECK_EQ_U(cid_n, 1U);
    CHECK_EQ_U(ocr_n, 5U);
    CHECK_EQ_U(scr_n, 1U);
    CHECK_EQ_U(bad_n, 5U);
    CHECK(g_valid_csd_count >= 4U);
    printf("  fixtures: csd=%d cid=%d ocr=%d scr=%d bad=%d\n",
           csd_n, cid_n, ocr_n, scr_n, bad_n);
}

/* ------------------------------------------------------------------ */
/* Response parsing fixtures                                          */
/* ------------------------------------------------------------------ */

static void test_responses(void) {
    section("SPI and native response semantics");
    bh_sd_response_t resp;
    uint8_t raw[24];

    raw[0] = 0x01;
    CHECK(bh_sd_parse_spi_response(0, BH_SD_RTYPE_R1, raw, 1, &resp) == BH_SD_OK);
    CHECK(resp.r1.idle && resp.mode == BH_SD_MODE_SPI && !resp.has_payload);

    raw[0] = 0x00; raw[1] = 0x00; raw[2] = 0x00; raw[3] = 0x01; raw[4] = 0xAA;
    CHECK(bh_sd_parse_spi_response(8, BH_SD_RTYPE_R7, raw, 5, &resp) == BH_SD_OK);
    CHECK(resp.has_payload);
    CHECK_EQ_U(((uint32_t)resp.payload[2] << 8) | resp.payload[3], 0x1AAU);

    raw[0] = 0x04;
    CHECK(bh_sd_parse_spi_response(8, BH_SD_RTYPE_R7, raw, 1, &resp) == BH_SD_OK);
    CHECK(resp.r1.illegal_command && !resp.has_payload);

    raw[0] = 0x00;
    CHECK(bh_sd_parse_spi_response(8, BH_SD_RTYPE_R7, raw, 1, &resp) == BH_SD_ERR_UNEXPECTED_RESPONSE);
    CHECK(bh_sd_parse_spi_response(8, BH_SD_RTYPE_R7, raw, 0, &resp) == BH_SD_ERR_TIMEOUT);

    memset(raw, 0, sizeof(raw));
    raw[0] = 0x3F;
    raw[16] = 0x01;
    CHECK(bh_sd_parse_spi_response(9, BH_SD_RTYPE_R2, raw, 17, &resp) == BH_SD_OK);
    CHECK(resp.has_payload);
    raw[0] = 0x00;
    CHECK(bh_sd_parse_spi_response(9, BH_SD_RTYPE_R2, raw, 17, &resp) == BH_SD_ERR_UNEXPECTED_RESPONSE);
    raw[0] = 0x3F; raw[16] = 0x00;
    CHECK(bh_sd_parse_spi_response(9, BH_SD_RTYPE_R2, raw, 17, &resp) == BH_SD_ERR_CRC);
    CHECK(bh_sd_parse_spi_response(9, BH_SD_RTYPE_R2, raw, 16, &resp) == BH_SD_ERR_UNEXPECTED_RESPONSE);

    /* Native R1 frame: echo 13, status ready, CRC7, end bit. */
    uint8_t nraw[6];
    nraw[0] = 13;
    nraw[1] = 0; nraw[2] = 0; nraw[3] = 0x01; nraw[4] = 0x00;
    nraw[5] = (uint8_t)((bh_sd_crc7(nraw, 5) << 1) | 1);
    CHECK(bh_sd_parse_native_response(13, BH_SD_RTYPE_R1, nraw, 6, &resp) == BH_SD_OK);
    CHECK(resp.r1.ready_for_data);
    /* Wrong command index echo. */
    nraw[0] = 12;
    CHECK(bh_sd_parse_native_response(13, BH_SD_RTYPE_R1, nraw, 6, &resp) ==
          BH_SD_ERR_UNEXPECTED_RESPONSE);
    /* Bad CRC7. */
    nraw[0] = 13;
    nraw[5] ^= 0x02;
    CHECK(bh_sd_parse_native_response(13, BH_SD_RTYPE_R1, nraw, 6, &resp) == BH_SD_ERR_CRC);
    /* Wrong start/transmission bits. */
    nraw[5] = (uint8_t)((bh_sd_crc7(nraw, 5) << 1) | 1);
    nraw[0] = (uint8_t)(0x40 | 13);
    CHECK(bh_sd_parse_native_response(13, BH_SD_RTYPE_R1, nraw, 6, &resp) ==
          BH_SD_ERR_UNEXPECTED_RESPONSE);

    /* Native R3: echo 58, OCR payload, no CRC check. */
    nraw[0] = 58; nraw[1] = 0xC0; nraw[2] = 0xFF; nraw[3] = 0x80; nraw[4] = 0x00;
    nraw[5] = 0x01;
    CHECK(bh_sd_parse_native_response(58, BH_SD_RTYPE_R3, nraw, 6, &resp) == BH_SD_OK);
    CHECK(resp.has_payload);
    CHECK_EQ_U(((uint32_t)resp.payload[0] << 24) | ((uint32_t)resp.payload[1] << 16) |
               ((uint32_t)resp.payload[2] << 8) | (uint32_t)resp.payload[3], 0xC0FF8000U);
    /* Native R2 */
    memset(raw, 0, sizeof(raw));
    raw[0] = 0x3F; raw[16] = 0x01;
    CHECK(bh_sd_parse_native_response(9, BH_SD_RTYPE_R2, raw, 17, &resp) == BH_SD_OK);
    CHECK(resp.has_payload);
}

/* ------------------------------------------------------------------ */
/* Initialization tests                                               */
/* ------------------------------------------------------------------ */

static void test_initialization(void) {
    section("initialization state machine");

    {
        static fixture_t fx;
        fixture_setup(&fx, NULL, NULL);
        CHECK(fixture_init(&fx) == BH_SD_OK);
        CHECK(bh_sd_card_is_ready(&fx.card));
        CHECK(fx.card.state == BH_SD_STATE_READY);
        CHECK(!fx.card.detached);
        CHECK(!fx.card.block_addressed);
        CHECK(!fx.card.is_sdhc && !fx.card.is_sdxc);
        CHECK_EQ_U(fx.card.block_size, 512U);
        CHECK_EQ_U(fx.card.capacity_bytes, 64ULL * 1024ULL * 1024ULL);
        CHECK_EQ_U(fx.card.capacity_blocks, 131072ULL);
        CHECK_EQ_U(fx.card.csd.structure, 0U);
        CHECK_EQ_U(fx.vc.cmd16_calls, 1U);
        CHECK(fx.vc.initialized);
        CHECK_EQ_U(fx.card.acmd41_polls, 0U + 1U);
        CHECK_EQ_U(fx.card.retry_events, 0U);
        printf("  SDSC init: commands=%u polls=%u cmd16=%u\n",
               fx.card.init_commands, fx.card.acmd41_polls, fx.vc.cmd16_calls);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.type = BH_SD_VCARD_SDHC;
        vc.capacity_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
        fixture_setup(&fx, &vc, NULL);
        CHECK(fixture_init(&fx) == BH_SD_OK);
        CHECK(fx.card.block_addressed);
        CHECK(fx.card.is_sdhc && !fx.card.is_sdxc);
        CHECK(fx.card.csd.structure == 1U);
        CHECK_EQ_U(fx.card.capacity_bytes, 4ULL * 1024ULL * 1024ULL * 1024ULL);
        CHECK_EQ_U(fx.vc.cmd16_calls, 0U);
        CHECK_EQ_U(fx.card.block_size, 512U);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.type = BH_SD_VCARD_SDXC;
        vc.capacity_bytes = 64ULL * 1024ULL * 1024ULL * 1024ULL;
        fixture_setup(&fx, &vc, NULL);
        CHECK(fixture_init(&fx) == BH_SD_OK);
        CHECK(fx.card.block_addressed);
        CHECK(fx.card.is_sdxc && !fx.card.is_sdhc);
        CHECK(fx.card.csd.structure == 2U);
        CHECK_EQ_U(fx.card.capacity_blocks, 134217728ULL);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.init_poll_delay = 3U;
        fixture_setup(&fx, &vc, NULL);
        CHECK(fixture_init(&fx) == BH_SD_OK);
        CHECK(fx.card.acmd41_polls >= 4U);
        CHECK_EQ_U(fx.card.retry_events, 0U);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.init_delay_ns = 100000000ULL; /* 100 ms */
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.init_timeout_ns = 1000000000ULL;
        fx.clk.now_ns = 1000000ULL;
        fixture_setup(&fx, &vc, &cfg);
        fx.clk.step_ns = 10000000ULL; /* 10 ms per tick */
        CHECK(fixture_init(&fx) == BH_SD_OK);
        CHECK(fx.card.acmd41_polls >= 2U);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.init_delay_ns = 10000000000ULL; /* 10 s */
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.init_timeout_ns = 100000000ULL; /* 100 ms */
        fixture_setup(&fx, &vc, &cfg);
        fx.clk.step_ns = 10000000ULL;
        CHECK(fixture_init(&fx) == BH_SD_ERR_TIMEOUT);
        CHECK(fx.card.state == BH_SD_STATE_FAILED);
        CHECK(!bh_sd_card_is_ready(&fx.card));
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.init_poll_delay = 1000U;
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.max_acmd41_polls = 5U;
        fixture_setup(&fx, &vc, &cfg);
        CHECK(fixture_init(&fx) == BH_SD_ERR_TIMEOUT);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.ocr_voltage_window = 0x00200000U; /* 3.2-3.3 V only */
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.host_voltage_window = BH_SD_VOLTAGE_WINDOW_2V7_2V8;
        fixture_setup(&fx, &vc, &cfg);
        CHECK(fixture_init(&fx) == BH_SD_ERR_VOLTAGE);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.provide_cmd8 = false;
        fixture_setup(&fx, &vc, NULL);
        CHECK(fixture_init(&fx) == BH_SD_OK);
        CHECK(!fx.card.cmd8_ok);
        CHECK(!fx.card.block_addressed);
        CHECK_EQ_U(fx.vc.cmd16_calls, 1U);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.crc_at_cmd = 4U; /* first ACMD41 response */
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.max_retries = 2U;
        fixture_setup(&fx, &vc, &cfg);
        CHECK(fixture_init(&fx) == BH_SD_OK);
        CHECK(fx.card.retry_events >= 1U);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.persistent_crc_from_cmd = 5U; /* CMD58 onwards */
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.max_retries = 2U;
        fixture_setup(&fx, &vc, &cfg);
        CHECK(fixture_init(&fx) == BH_SD_ERR_RETRY_EXHAUSTED);
        CHECK(fx.card.retry_events >= 2U);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.unexpected_at_cmd = 2U; /* CMD8 malformed */
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.max_retries = 0U;
        fixture_setup(&fx, &vc, &cfg);
        CHECK(fixture_init(&fx) == BH_SD_ERR_UNEXPECTED_RESPONSE);
    }
    {
        static fixture_t fx;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.remove_after_command = 3U;
        fixture_setup(&fx, &vc, NULL);
        CHECK(fixture_init(&fx) == BH_SD_ERR_DETACHED);
        CHECK(fx.card.detached);
    }
    {
        static fixture_t fx;
        fixture_setup(&fx, NULL, NULL);
        CHECK(fixture_init(&fx) == BH_SD_OK);
        bh_sd_scr_t scr;
        CHECK(bh_sd_card_read_scr(&fx.card, &scr) == BH_SD_OK);
        CHECK_EQ_U(scr.sd_spec, 2U);
        CHECK(scr.wide_bus);
        bh_sd_r1_t r1;
        CHECK(bh_sd_card_status(&fx.card, &r1) == BH_SD_OK);
        CHECK(!r1.error);
    }
}

/* ------------------------------------------------------------------ */
/* Read path tests                                                    */
/* ------------------------------------------------------------------ */

static void test_reads(void) {
    section("block read path");
    static fixture_t fx;
    fixture_setup(&fx, NULL, NULL);
    CHECK(fixture_init(&fx) == BH_SD_OK);

    uint8_t sec[512];
    for (size_t i = 0U; i < sizeof(sec); ++i) sec[i] = (uint8_t)(i * 3U + 7U);
    CHECK(bh_sd_vcard_write_sector(&fx.vc, 7U, sec));
    uint8_t buf[4 * 512];
    CHECK(bh_sd_read_block(&fx.card, 7U, buf) == BH_SD_OK);
    CHECK(memcmp(buf, sec, 512U) == 0);
    /* Unprovisioned sector reads as zero (sparse storage). */
    CHECK(bh_sd_read_block(&fx.card, 100000U, buf) == BH_SD_OK);
    for (size_t i = 0U; i < 512U; ++i) CHECK(buf[i] == 0U);

    /* Multi-block read through CMD18. */
    uint8_t sec8[512];
    for (size_t i = 0U; i < sizeof(sec8); ++i) sec8[i] = (uint8_t)(0xA0U + i);
    CHECK(bh_sd_vcard_write_sector(&fx.vc, 8U, sec8));
    memset(buf, 0xEE, sizeof(buf));
    uint64_t cmds_before = fx.vc.cmd_count;
    CHECK(bh_sd_read_blocks(&fx.card, 7U, 2U, buf) == BH_SD_OK);
    CHECK(memcmp(buf, sec, 512U) == 0);
    CHECK(memcmp(buf + 512U, sec8, 512U) == 0);
    CHECK(fx.vc.cmd_count >= cmds_before + 2U);
    CHECK(fx.vc.cmd18_calls >= 1U);

    /* CMD18 fallback when the card rejects multiple-block reads. */
    {
        static fixture_t fx2;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.cmd18_supported = false;
        fixture_setup(&fx2, &vc, NULL);
        CHECK(fixture_init(&fx2) == BH_SD_OK);
        CHECK(bh_sd_vcard_write_sector(&fx2.vc, 2U, sec));
        CHECK(bh_sd_read_blocks(&fx2.card, 2U, 2U, buf) == BH_SD_OK);
        CHECK(memcmp(buf, sec, 512U) == 0);
    }

    /* Range and overflow checks. */
    CHECK(bh_sd_read_blocks(&fx.card, 131071U, 2U, buf) == BH_SD_ERR_OUT_OF_RANGE);
    CHECK(bh_sd_read_blocks(&fx.card, 131072U, 1U, buf) == BH_SD_ERR_OUT_OF_RANGE);
    CHECK(bh_sd_read_blocks(&fx.card, UINT64_MAX, 1U, buf) == BH_SD_ERR_OUT_OF_RANGE);
    CHECK(bh_sd_read_blocks(&fx.card, 0U, 0U, buf) == BH_SD_ERR_INVALID_ARGUMENT);
    CHECK(bh_sd_read_blocks(&fx.card, 0U, 1U, NULL) == BH_SD_ERR_INVALID_ARGUMENT);

    /* Byte vs block address translation. */
    uint32_t arg = 0U;
    CHECK(bh_sd_translate_block_address(&fx.card, 10U, &arg) == BH_SD_OK);
    CHECK_EQ_U(arg, 10U * 512U);
    CHECK(bh_sd_translate_block_address(&fx.card, 0x800000ULL + 1ULL, &arg) == BH_SD_ERR_OVERFLOW);

    /* CRC retry succeeds. */
    {
        static fixture_t fr;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.data_crc_at_block = 1U;
        fixture_setup(&fr, &vc, NULL);
        CHECK(fixture_init(&fr) == BH_SD_OK);
        CHECK(bh_sd_vcard_write_sector(&fr.vc, 0U, sec));
        CHECK(bh_sd_read_block(&fr.card, 0U, buf) == BH_SD_OK);
        CHECK(memcmp(buf, sec, 512U) == 0);
        CHECK(fr.card.retry_events >= 1U);
    }
    /* Persistent CRC fails with retry exhaustion. */
    {
        static fixture_t fr;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.persistent_data_crc_from_block = 1U;
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.max_retries = 2U;
        fixture_setup(&fr, &vc, &cfg);
        CHECK(fixture_init(&fr) == BH_SD_OK);
        CHECK(bh_sd_read_block(&fr.card, 0U, buf) == BH_SD_ERR_RETRY_EXHAUSTED);
        CHECK_EQ_U(fr.card.retry_events, 2U);
    }
    /* Data error token and retry. */
    {
        static fixture_t fr;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.data_error_token_at_block = 1U;
        fixture_setup(&fr, &vc, NULL);
        CHECK(fixture_init(&fr) == BH_SD_OK);
        CHECK(bh_sd_vcard_write_sector(&fr.vc, 3U, sec));
        CHECK(bh_sd_read_block(&fr.card, 3U, buf) == BH_SD_OK);
        CHECK(memcmp(buf, sec, 512U) == 0);
        CHECK(fr.card.retry_events >= 1U);
    }
    /* Persistent read error. */
    {
        static fixture_t fr;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.persistent_error_token_from_block = 1U;
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.max_retries = 1U;
        fixture_setup(&fr, &vc, &cfg);
        CHECK(fixture_init(&fr) == BH_SD_OK);
        CHECK(bh_sd_read_block(&fr.card, 0U, buf) == BH_SD_ERR_RETRY_EXHAUSTED);
    }
    /* Detach during data transfer. */
    {
        static fixture_t fr;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.remove_during_read_at_block = 1U;
        fixture_setup(&fr, &vc, NULL);
        CHECK(fixture_init(&fr) == BH_SD_OK);
        CHECK(bh_sd_read_block(&fr.card, 0U, buf) == BH_SD_ERR_DETACHED);
        CHECK(fr.card.detached);
        CHECK(bh_sd_read_block(&fr.card, 0U, buf) == BH_SD_ERR_DETACHED);
    }
    /* Multi-block error sends CMD12 and propagates. */
    {
        static fixture_t fr;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        vc.faults.data_error_token_at_block = 2U;
        fixture_setup(&fr, &vc, NULL);
        CHECK(fixture_init(&fr) == BH_SD_OK);
        uint64_t before = fr.vc.cmd_count;
        CHECK(bh_sd_read_blocks(&fr.card, 0U, 4U, buf) == BH_SD_ERR_IO);
        CHECK(fr.vc.cmd_count > before);
        CHECK(fr.vc.pending_kind == 0U);
    }
    /* CRC error on command response. */
    {
        static fixture_t fr;
        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.max_retries = 0U;
        fixture_setup(&fr, &vc, &cfg);
        CHECK(fixture_init(&fr) == BH_SD_OK);
        vc.faults.data_crc_at_block = 0U;
        fr.vc.config.faults.crc_at_cmd = (uint32_t)(fr.vc.cmd_count + 1U);
        CHECK(bh_sd_read_block(&fr.card, 0U, buf) == BH_SD_ERR_CRC);
    }
}

/* ------------------------------------------------------------------ */
/* Block adapter tests                                                */
/* ------------------------------------------------------------------ */

static void test_adapter(void) {
    section("block-device adapter");
    static fixture_t fx;
    bh_sd_vcard_config_t vc;
    bh_sd_vcard_config_default(&vc);
    vc.type = BH_SD_VCARD_SDHC;
    vc.capacity_bytes = 64ULL * 1024ULL * 1024ULL;
    fixture_setup(&fx, &vc, NULL);
    CHECK(fixture_init(&fx) == BH_SD_OK);

    bh_sd_block_t blk;
    bh_sd_block_config_t bcfg;
    bh_sd_block_config_default(&bcfg);
    bcfg.allow_multi_block = true;
    bcfg.max_blocks_per_read = 4U;
    CHECK(bh_sd_block_init(&blk, &fx.card, &bcfg) == BH_SD_OK);
    bh_block_device_t *dev = bh_sd_block_device(&blk);
    CHECK(dev != NULL);
    CHECK(dev->block_size == 512U);
    CHECK(dev->capacity_blocks == 131072ULL);
    CHECK(dev->read_only);
    CHECK(!dev->removed);
    CHECK_EQ_U(dev->generation, 1U);
    CHECK_EQ_U(bh_sd_block_capacity_bytes(&blk), 64ULL * 1024ULL * 1024ULL);

    uint8_t sec[512];
    memset(sec, 0x5A, sizeof(sec));
    CHECK(bh_sd_vcard_write_sector(&fx.vc, 4U, sec));
    uint8_t buf[6 * 512];
    CHECK(dev->read_blocks(dev->ctx, 4U, 1U, buf) == BH_PARTITION_OK);
    CHECK(memcmp(buf, sec, 512U) == 0);
    CHECK(dev->read_blocks(dev->ctx, 4U, 3U, buf) == BH_PARTITION_OK);
    CHECK(memcmp(buf, sec, 512U) == 0);
    CHECK(dev->read_blocks(dev->ctx, 0U, 6U, buf) == BH_PARTITION_OK);

    /* Write is rejected (read-only enforcement). */
    CHECK(dev->write_blocks(dev->ctx, 4U, 1U, sec) == BH_PARTITION_ERR_READ_ONLY);
    CHECK(dev->flush(dev->ctx) == BH_PARTITION_OK);
    /* Overflow-safe range validation. */
    CHECK(dev->read_blocks(dev->ctx, 131072ULL, 1U, buf) == BH_PARTITION_ERR_OUT_OF_RANGE);
    CHECK(dev->read_blocks(dev->ctx, 131071ULL, 2U, buf) == BH_PARTITION_ERR_OUT_OF_RANGE);
    CHECK(dev->read_blocks(dev->ctx, UINT64_MAX, 1U, buf) == BH_PARTITION_ERR_OUT_OF_RANGE);
    CHECK(dev->read_blocks(dev->ctx, 0U, 0U, buf) == BH_PARTITION_ERR_INVALID_ARGUMENT);
    CHECK(dev->read_blocks(dev->ctx, 0U, 1U, NULL) == BH_PARTITION_ERR_INVALID_ARGUMENT);

    /* Volume wrapper keeps read-only semantics. */
    bh_volume_t vol;
    CHECK(bh_volume_init(&vol, dev, 0U, 16U, false) == BH_PARTITION_OK);
    CHECK(vol.read_only);
    CHECK(bh_volume_write(&vol, 0U, 1U, sec) == BH_PARTITION_ERR_READ_ONLY);
    CHECK(bh_volume_read(&vol, 4U, 1U, buf) == BH_PARTITION_OK);
    CHECK(memcmp(buf, sec, 512U) == 0);

    /* Backend read error propagation. */
    uint64_t err_before = blk.error_count;
    fx.vc.config.faults.persistent_error_token_from_block = (uint32_t)(fx.vc.data_block_count + 1U);
    CHECK(dev->read_blocks(dev->ctx, 0U, 1U, buf) == BH_PARTITION_ERR_IO);
    CHECK(blk.error_count > err_before);
    fx.vc.config.faults = (bh_sd_vcard_faults_t){0};

    /* Removal during transfer updates generation and removed flag. */
    uint64_t gen_before = dev->generation;
    fx.vc.config.faults.remove_during_read_at_block = (uint32_t)(fx.vc.data_block_count + 1U);
    CHECK(dev->read_blocks(dev->ctx, 0U, 1U, buf) == BH_PARTITION_ERR_DEVICE_REMOVED);
    CHECK(dev->removed);
    CHECK(!blk.attached);
    CHECK(dev->generation > gen_before);
    fx.vc.config.faults = (bh_sd_vcard_faults_t){0};
    CHECK(dev->read_blocks(dev->ctx, 0U, 1U, buf) == BH_PARTITION_ERR_DEVICE_REMOVED);

    /* Reinsertion and generation handling. */
    bh_sd_vcard_reinsert(&fx.vc);
    bh_sd_config_t cfg;
    bh_sd_config_default(&cfg);
    bh_sd_clock_t ck = { fake_now, &fx.clk };
    CHECK(bh_sd_card_init(&fx.card, &fx.ops, &ck, &cfg) == BH_SD_OK);
    CHECK(fixture_init(&fx) == BH_SD_OK);
    uint64_t gen_removed = dev->generation;
    CHECK(bh_sd_block_notify_insert(&blk) == BH_SD_OK);
    CHECK(blk.attached && !dev->removed);
    CHECK(dev->generation > gen_removed);
    CHECK(dev->read_blocks(dev->ctx, 4U, 1U, buf) == BH_PARTITION_OK);
    CHECK(memcmp(buf, sec, 512U) == 0);

    /* Explicit removal notification. */
    uint64_t gen2 = dev->generation;
    bh_sd_block_notify_remove(&blk);
    CHECK(dev->removed && !blk.attached);
    CHECK(dev->generation > gen2);
    CHECK(dev->write_blocks(dev->ctx, 0U, 1U, sec) == BH_PARTITION_ERR_DEVICE_REMOVED);
}

/* ------------------------------------------------------------------ */
/* FAT32 over SD demonstration                                        */
/* ------------------------------------------------------------------ */

static void verify_fat_file(bh_fat32_t *fs,
                            const char *path,
                            const char *fixture_dir,
                            const char *ref_name) {
    char ref_path[1024];
    snprintf(ref_path, sizeof(ref_path), "%s/%s", fixture_dir, ref_name);
    FILE *fp = fopen(ref_path, "rb");
    CHECK(fp != NULL);
    if (!fp) return;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    CHECK(sz >= 0);
    uint8_t *want = (uint8_t *)malloc((size_t)sz + 1U);
    uint8_t *got = (uint8_t *)malloc((size_t)sz + 1U);
    CHECK(want != NULL && got != NULL);
    if (!want || !got) { free(want); free(got); fclose(fp); return; }
    CHECK(fread(want, 1U, (size_t)sz, fp) == (size_t)sz);
    fclose(fp);

    bh_fat32_file_t *file = NULL;
    CHECK(bh_fat32_open(fs, path, &file) == BH_FAT32_OK);
    size_t total = 0U;
    while (total < (size_t)sz) {
        size_t n = 0U;
        bh_fat32_status_t st = bh_fat32_read(fs, file, got + total,
                                             (size_t)sz - total, &n);
        CHECK(st == BH_FAT32_OK);
        if (st != BH_FAT32_OK || n == 0U) break;
        total += n;
    }
    CHECK(total == (size_t)sz);
    CHECK(memcmp(want, got, (size_t)sz) == 0);
    CHECK(bh_fat32_close(fs, file) == BH_FAT32_OK);
    free(want);
    free(got);
}

static void test_fat32_over_sd(const char *fixture_dir) {
    section("FAT32 image read over SD-backed block device");
    char img_path[1024];
    snprintf(img_path, sizeof(img_path), "%s/fat32.img", fixture_dir);
    FILE *fp = fopen(img_path, "rb");
    if (!fp) {
        printf("  SKIPPED: %s not present\n", img_path);
        return;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    CHECK(sz > 0 && (sz % 512) == 0);
    uint64_t total_sectors = (uint64_t)sz / 512ULL;
    CHECK(total_sectors < 131072ULL);

    static fixture_t fx;
    bh_sd_vcard_config_t vc;
    bh_sd_vcard_config_default(&vc);
    vc.type = BH_SD_VCARD_SDHC;
    vc.capacity_bytes = 64ULL * 1024ULL * 1024ULL;
    fixture_setup(&fx, &vc, NULL);

    uint8_t sec[512];
    uint64_t loaded = 0ULL;
    for (uint64_t lba = 0U; lba < total_sectors; ++lba) {
        size_t n = fread(sec, 1U, 512U, fp);
        CHECK(n == 512U);
        bool nonzero = false;
        for (size_t i = 0U; i < 512U; ++i) {
            if (sec[i] != 0U) { nonzero = true; break; }
        }
        if (nonzero) {
            CHECK(bh_sd_vcard_write_sector(&fx.vc, lba, sec));
            loaded++;
        }
    }
    fclose(fp);
    printf("  loaded %llu sparse sectors of %llu (pages=%u/%u)\n",
           (unsigned long long)loaded, (unsigned long long)total_sectors,
           bh_sd_vcard_sparse_pages_used(&fx.vc), BH_SD_VCARD_SPARSE_PAGES);
    CHECK(loaded <= BH_SD_VCARD_SPARSE_PAGES);

    CHECK(fixture_init(&fx) == BH_SD_OK);
    bh_sd_block_t blk;
    bh_sd_block_config_t bcfg;
    bh_sd_block_config_default(&bcfg);
    CHECK(bh_sd_block_init(&blk, &fx.card, &bcfg) == BH_SD_OK);
    bh_block_device_t *dev = bh_sd_block_device(&blk);

    bh_volume_t vol;
    CHECK(bh_volume_init(&vol, dev, 0U, total_sectors, true) == BH_PARTITION_OK);
    uint8_t sbuf[512];
    bh_fat32_t fs;
    CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
    verify_fat_file(&fs, "/REF.TXT", fixture_dir, "ref_readme.txt");
    verify_fat_file(&fs, "/DATA.BIN", fixture_dir, "ref_data.bin");
    verify_fat_file(&fs, "/donn\xc3\xa9" "es-\xcf\x80.txt", fixture_dir, "ref_unicode.txt");
    verify_fat_file(&fs, "/SUB/INNER.TXT", fixture_dir, "ref_inner.txt");
    bh_fat32_unmount(&fs);
    printf("  FAT32 reads through SD adapter: backend read calls=%llu\n",
           (unsigned long long)blk.read_calls);
}

/* ------------------------------------------------------------------ */
/* Native SD-mode init path (scripted transport)                      */
/* ------------------------------------------------------------------ */

typedef struct {
    uint8_t cid[16];
    uint8_t csd[16];
    uint16_t rca;
} native_mock_t;

static void native_r1(uint8_t cmd, uint32_t status, uint8_t raw[6]) {
    raw[0] = (uint8_t)(cmd & 0x3FU);
    raw[1] = (uint8_t)((status >> 24U) & 0xFFU);
    raw[2] = (uint8_t)((status >> 16U) & 0xFFU);
    raw[3] = (uint8_t)((status >> 8U) & 0xFFU);
    raw[4] = (uint8_t)(status & 0xFFU);
    raw[5] = (uint8_t)((bh_sd_crc7(raw, 5U) << 1) | 1U);
}

static bh_sd_status_t native_mock_command(void *ctx,
                                          const uint8_t frame[6],
                                          uint8_t cmd_index,
                                          bh_sd_rtype_t rtype,
                                          uint8_t *response,
                                          size_t response_cap,
                                          size_t *response_len) {
    (void)rtype;
    native_mock_t *m = (native_mock_t *)ctx;
    if (!m || !frame || !response || !response_len || response_cap < 17U) {
        return BH_SD_ERR_INVALID_ARGUMENT;
    }
    uint8_t idx = (uint8_t)(frame[0] & 0x3FU);
    uint32_t arg = ((uint32_t)frame[1] << 24U) | ((uint32_t)frame[2] << 16U) |
                   ((uint32_t)frame[3] << 8U) | frame[4];
    uint8_t raw[6];
    *response_len = 0U;

    if (idx == 2U || idx == 9U || idx == 10U) {
        if (idx != 2U && arg != ((uint32_t)m->rca << 16U)) {
            return BH_SD_ERR_UNEXPECTED_RESPONSE;
        }
        response[0] = 0x3FU;
        memcpy(response + 1U, idx == 9U ? m->csd : m->cid, 16U);
        *response_len = 17U;
        return BH_SD_OK;
    }
    switch (idx) {
    case 0:
        native_r1(idx, 0x00000001U, raw);
        break;
    case 8:
        raw[0] = 8U;
        raw[1] = 0x00U; raw[2] = 0x00U; raw[3] = 0x01U; raw[4] = 0xAAU;
        raw[5] = (uint8_t)((bh_sd_crc7(raw, 5U) << 1) | 1U);
        break;
    case 55:
        native_r1(idx, 0x00000000U, raw);
        break;
    case 41:
        raw[0] = 41U;
        raw[1] = 0xC0U; raw[2] = 0xFFU; raw[3] = 0x80U; raw[4] = 0x00U;
        raw[5] = (uint8_t)((bh_sd_crc7(raw, 5U) << 1) | 1U);
        break;
    case 3:
        raw[0] = 3U;
        raw[1] = (uint8_t)(m->rca >> 8U);
        raw[2] = (uint8_t)(m->rca & 0xFFU);
        raw[3] = 0x00U; raw[4] = 0x00U;
        raw[5] = (uint8_t)((bh_sd_crc7(raw, 5U) << 1) | 1U);
        break;
    case 7:
        if (arg != ((uint32_t)m->rca << 16U)) return BH_SD_ERR_UNEXPECTED_RESPONSE;
        native_r1(idx, 0x00000000U, raw);
        break;
    case 13:
        native_r1(idx, 0x00000100U, raw);
        break;
    default:
        native_r1(idx, 0x00400000U, raw);
        break;
    }
    (void)cmd_index;
    memcpy(response, raw, 6U);
    *response_len = 6U;
    return BH_SD_OK;
}

static bh_sd_status_t native_mock_read(void *ctx, uint8_t *data, size_t len,
                                       bool *token_ok, uint16_t *crc16) {
    (void)ctx; (void)data; (void)len; (void)token_ok; (void)crc16;
    return BH_SD_ERR_UNSUPPORTED;
}

static bool native_mock_present(void *ctx) { (void)ctx; return true; }

static void test_native_mode(void) {
    section("native SD-mode initialization (CMD2/CMD3/CMD7)");
    static bh_sd_vcard_t src;
    bh_sd_vcard_config_t vc;
    bh_sd_vcard_config_default(&vc);
    vc.type = BH_SD_VCARD_SDHC;
    vc.capacity_bytes = 64ULL * 1024ULL * 1024ULL;
    CHECK(bh_sd_vcard_init(&src, &vc) == BH_SD_OK);

    native_mock_t mock;
    memset(&mock, 0, sizeof(mock));
    memcpy(mock.cid, src.cid, 16U);
    memcpy(mock.csd, src.csd, 16U);
    mock.rca = 1U;
    bh_sd_transport_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.ctx = &mock;
    ops.command = native_mock_command;
    ops.read_data = native_mock_read;
    ops.card_present = native_mock_present;
    bh_sd_config_t cfg;
    bh_sd_config_default(&cfg);
    cfg.mode = BH_SD_MODE_NATIVE;
    bh_sd_clock_t ck = { NULL, NULL };
    bh_sd_card_t card;
    CHECK(bh_sd_card_init(&card, &ops, &ck, &cfg) == BH_SD_OK);
    CHECK(bh_sd_init(&card) == BH_SD_OK);
    CHECK(bh_sd_card_is_ready(&card));
    CHECK_EQ_U(card.rca, 1U);
    CHECK(card.block_addressed);
    CHECK(card.is_sdhc && !card.is_sdxc);
    CHECK_EQ_U(card.capacity_bytes, 64ULL * 1024ULL * 1024ULL);
    CHECK(strncmp(card.cid.product_name, "BH-OS", 5U) == 0);
}

/* ------------------------------------------------------------------ */
/* Malformed fuzz: 100,000 cases                                      */
/* ------------------------------------------------------------------ */

static bool csd_invariants_ok(const bh_sd_csd_t *csd) {
    if (csd->capacity_bytes == 0U) return false;
    if (csd->capacity_bytes > BH_SD_MAX_CAPACITY_BYTES) return false;
    if (csd->capacity_blocks != csd->capacity_bytes / 512ULL) return false;
    if (csd->block_size < 512U || csd->block_size > 2048U) return false;
    if ((csd->block_size & (csd->block_size - 1U)) != 0U) return false;
    if (csd->byte_addressed == csd->block_addressed) return false;
    return true;
}

static void test_malformed_fuzz(void) {
    section("100,000 malformed metadata/response cases");
    rng_t rng = { 0x9E3779B97F4A7C15ULL };
    const uint32_t csd_cases = 50000U;
    const uint32_t resp_cases = 50000U;
    uint32_t accepted_csd = 0U, rejected_csd = 0U;
    uint32_t accepted_resp = 0U, rejected_resp = 0U;

    for (uint32_t i = 0U; i < csd_cases; ++i) {
        uint8_t raw[16];
        memcpy(raw, g_valid_csd[rng_range(&rng, (uint32_t)g_valid_csd_count)], 16U);
        uint32_t muts = 1U + rng_range(&rng, 6U);
        for (uint32_t m = 0U; m < muts; ++m) {
            uint32_t pos = rng_range(&rng, 16U);
            raw[pos] ^= (uint8_t)(1U << rng_range(&rng, 8U));
            if (rng_range(&rng, 4U) == 0U) raw[pos] = (uint8_t)rng_next(&rng);
        }
        bh_sd_csd_t csd;
        bh_sd_status_t st = bh_sd_parse_csd(raw, &csd);
        if (st == BH_SD_OK) {
            accepted_csd++;
            if (!csd_invariants_ok(&csd)) {
                g_fail++;
                printf("FAIL CSD invariant case %u\n", i);
            } else {
                g_pass++;
            }
        } else {
            rejected_csd++;
            g_pass++;
            if (st == BH_SD_ERR_DISABLED) {
                g_fail++;
                printf("FAIL disabled csd parse\n");
            }
        }
    }

    for (uint32_t i = 0U; i < resp_cases; ++i) {
        uint8_t raw[24];
        size_t len = (size_t)rng_range(&rng, 25U);
        for (size_t b = 0U; b < sizeof(raw); ++b) {
            raw[b] = (uint8_t)(rng_next(&rng) & 0xFFU);
        }
        if (len > 0U && (rng_range(&rng, 2U) == 0U)) {
            /* Bias toward plausible start bytes so parsing goes deeper. */
            uint32_t pick = rng_range(&rng, 4U);
            raw[0] = (pick == 0U) ? 0x00U : (pick == 1U) ? 0x01U :
                     (pick == 2U) ? 0x3FU : (uint8_t)(rng_next(&rng) & 0x7FU);
            if (len >= 6U && rng_range(&rng, 2U) == 0U) {
                raw[5] = (uint8_t)((bh_sd_crc7(raw, 5U) << 1) | 1U);
            }
        }
        bh_sd_mode_t mode = (rng_range(&rng, 2U) == 0U) ?
                            BH_SD_MODE_SPI : BH_SD_MODE_NATIVE;
        bh_sd_rtype_t rtype = (bh_sd_rtype_t)rng_range(&rng, 7U);
        uint8_t cmd = (uint8_t)rng_range(&rng, 64U);
        bh_sd_response_t resp;
        bh_sd_status_t st = bh_sd_parse_response(mode, cmd, rtype, raw, len, &resp);
        if (st == BH_SD_OK) {
            accepted_resp++;
            if (resp.mode != mode || resp.rtype != rtype) {
                g_fail++;
                printf("FAIL response invariant case %u\n", i);
            } else if (rtype == BH_SD_RTYPE_R2 && len >= 17U && !resp.has_payload) {
                g_fail++;
                printf("FAIL R2 payload case %u\n", i);
            } else {
                g_pass++;
            }
        } else {
            rejected_resp++;
            g_pass++;
        }
        /* Also exercise CID and SCR parsers with derived slices. */
        if ((i % 5U) == 0U) {
            bh_sd_cid_t cid;
            (void)bh_sd_parse_cid(raw, &cid);
            bh_sd_scr_t scr;
            (void)bh_sd_parse_scr(raw, &scr);
            g_pass++;
        }
    }
    printf("  malformed fuzz: csd accepted=%u rejected=%u, response accepted=%u rejected=%u\n",
           accepted_csd, rejected_csd, accepted_resp, rejected_resp);
    CHECK(accepted_csd + rejected_csd == csd_cases);
    CHECK(accepted_resp + rejected_resp == resp_cases);
}

/* ------------------------------------------------------------------ */
/* Randomized operations: 20,000                                      */
/* ------------------------------------------------------------------ */

static void test_random_ops(void) {
    section("20,000 randomized init/read/detach operations");
    rng_t rng = { 0xA5A5F00D12345678ULL };
    static fixture_t fx;
    const uint32_t iterations = 20000U;
    uint32_t init_ok = 0U, init_fail = 0U, reads_ok = 0U, reads_err = 0U;
    uint32_t detached_ops = 0U;

    for (uint32_t it = 0U; it < iterations; ++it) {
        memset(&fx, 0, sizeof(fx));
        fx.clk.now_ns = 1000000ULL;
        fx.clk.step_ns = 1000000ULL;
        uint32_t scenario = rng_range(&rng, 7U);

        bh_sd_vcard_config_t vc;
        bh_sd_vcard_config_default(&vc);
        uint32_t type_pick = rng_range(&rng, 3U);
        vc.type = (type_pick == 0U) ? BH_SD_VCARD_SDSC :
                  (type_pick == 1U) ? BH_SD_VCARD_SDHC : BH_SD_VCARD_SDXC;
        if (vc.type == BH_SD_VCARD_SDHC) {
            vc.capacity_bytes = 64ULL * 1024ULL * 1024ULL * (1ULL + rng_range(&rng, 16U));
        } else if (vc.type == BH_SD_VCARD_SDXC) {
            vc.capacity_bytes = 64ULL * 1024ULL * 1024ULL * 1024ULL +
                                (uint64_t)rng_range(&rng, 65536U) * 524288ULL;
        }
        vc.init_poll_delay = rng_range(&rng, 4U);
        vc.provide_cmd8 = (rng_range(&rng, 8U) != 0U);
        vc.cmd18_supported = (rng_range(&rng, 4U) != 0U);
        vc.clock.now_ns = fake_now;
        vc.clock.ctx = &fx.clk;

        switch (scenario) {
        case 1:
            vc.faults.data_crc_at_block = 1U + rng_range(&rng, 3U);
            break;
        case 2:
            vc.faults.persistent_data_crc_from_block = 1U;
            break;
        case 3:
            vc.faults.persistent_error_token_from_block = 1U;
            break;
        case 4:
            vc.faults.remove_during_read_at_block = 1U + rng_range(&rng, 2U);
            break;
        case 5:
            vc.faults.crc_at_cmd = 1U + rng_range(&rng, 4U);
            break;
        case 6:
            vc.faults.no_response_at_cmd = 1U + rng_range(&rng, 4U);
            break;
        default:
            break;
        }
        bh_sd_vcard_init(&fx.vc, &vc);
        bh_sd_vcard_transport_init(&fx.vc, &fx.ops);

        bh_sd_config_t cfg;
        bh_sd_config_default(&cfg);
        cfg.max_retries = rng_range(&rng, 4U);
        cfg.enable_cmd18 = (rng_range(&rng, 2U) == 0U);
        bh_sd_clock_t ck = { fake_now, &fx.clk };
        bh_sd_card_init(&fx.card, &fx.ops, &ck, &cfg);

        bh_sd_status_t st = bh_sd_init(&fx.card);
        if (st == BH_SD_OK) {
            init_ok++;
            CHECK(bh_sd_card_is_ready(&fx.card));
            CHECK(!fx.card.detached);
        } else {
            init_fail++;
            CHECK(!bh_sd_card_is_ready(&fx.card));
        }

        /* Optionally provision a sparse sector. */
        uint8_t pattern[512];
        uint64_t prov_lba = 0U;
        bool provisioned = false;
        if (st == BH_SD_OK && rng_range(&rng, 2U) == 0U) {
            prov_lba = rng_range(&rng, 32U);
            if (prov_lba < fx.card.capacity_blocks) {
                for (size_t i = 0U; i < sizeof(pattern); ++i) {
                    pattern[i] = (uint8_t)((i + it) & 0xFFU);
                }
                bh_sd_vcard_write_sector(&fx.vc, prov_lba, pattern);
                provisioned = true;
            }
        }

        uint8_t buf[4 * 512];
        for (uint32_t op = 0U; op < 3U; ++op) {
            uint32_t count = 1U + rng_range(&rng, 4U);
            uint64_t lba;
            uint32_t lba_pick = rng_range(&rng, 8U);
            if (lba_pick == 0U) lba = fx.card.capacity_blocks + rng_range(&rng, 8U);
            else if (lba_pick == 1U) lba = UINT64_MAX - rng_range(&rng, 4U);
            else lba = rng_range(&rng, 64U);

            bh_sd_status_t rst = bh_sd_read_blocks(&fx.card, lba, count, buf);
            if (rst == BH_SD_OK) {
                reads_ok++;
                if (provisioned && lba == prov_lba && st == BH_SD_OK &&
                    scenario == 0 && vc.cmd18_supported) {
                    if (memcmp(buf, pattern, 512U) != 0) {
                        g_fail++;
                        printf("FAIL random data mismatch it=%u\n", it);
                    } else {
                        g_pass++;
                    }
                }
                if (fx.card.detached) {
                    g_fail++;
                    printf("FAIL read OK after detach it=%u\n", it);
                }
                g_pass++;
            } else {
                reads_err++;
                g_pass++;
                if (rst == BH_SD_ERR_DETACHED) detached_ops++;
                if (st != BH_SD_OK && rst == BH_SD_OK) {
                    g_fail++;
                    printf("FAIL read OK on failed init it=%u\n", it);
                }
            }

            /* Random early detach. */
            if (rng_range(&rng, 64U) == 0U) {
                bh_sd_vcard_remove(&fx.vc);
                bh_sd_status_t dst = bh_sd_read_block(&fx.card, 0U, buf);
                CHECK(dst == BH_SD_ERR_DETACHED);
                detached_ops++;
                break;
            }
        }
    }
    printf("  random ops: iters=%u init_ok=%u init_fail=%u reads_ok=%u reads_err=%u detached=%u\n",
           iterations, init_ok, init_fail, reads_ok, reads_err, detached_ops);
    CHECK(init_ok + init_fail == iterations);
    CHECK(reads_ok + reads_err > 0U);
}

/* ------------------------------------------------------------------ */
/* Performance and memory measurements                                */
/* ------------------------------------------------------------------ */

static void test_measurements(void) {
    section("memory, initialization work and block-processing overhead");
    printf("  memory: sizeof(card)=%zu src/card sizeof(vcard)=%u src/vcard sizeof(block)=%zu sparse_pages=%u bytes=%u\n",
           sizeof(bh_sd_card_t), (unsigned)bh_sd_vcard_memory_bytes(),
           sizeof(bh_sd_block_t), (unsigned)BH_SD_VCARD_SPARSE_PAGES,
           (unsigned)(BH_SD_VCARD_SPARSE_PAGES * sizeof(bh_sd_vcard_page_t)));

    static fixture_t fx;
    fixture_setup(&fx, NULL, NULL);
    double t0 = wall_seconds();
    CHECK(fixture_init(&fx) == BH_SD_OK);
    double init_s = wall_seconds() - t0;
    uint32_t init_cmds = fx.card.init_commands;
    uint32_t polls = fx.card.acmd41_polls;

    /* Init work on a card with poll delay. */
    static fixture_t fd;
    bh_sd_vcard_config_t vc;
    bh_sd_vcard_config_default(&vc);
    vc.init_poll_delay = 16U;
    fixture_setup(&fd, &vc, NULL);
    CHECK(fixture_init(&fd) == BH_SD_OK);
    printf("  init: clean commands=%u polls=%u in %.2f us; delayed polls=%u commands=%u\n",
           init_cmds, polls, init_s * 1e6, fd.card.acmd41_polls,
           fd.card.init_commands);

    /* Metadata + command processing throughput (100,000 iterations). */
    const uint32_t n = 100000U;
    uint8_t frame[6];
    bh_sd_command_encode(17, 0x12345678U, frame);
    rng_t rng = { 0x123456789ABCDEFULL };
    double t1 = wall_seconds();
    volatile uint32_t sink = 0U;
    for (uint32_t i = 0U; i < n; ++i) {
        uint8_t f2[6];
        bh_sd_command_encode((uint8_t)(i & 0x3FU), (uint32_t)rng_next(&rng), f2);
        uint8_t crc = bh_sd_crc7(f2, 5U);
        bh_sd_r1_t r1;
        (void)bh_sd_parse_spi_r1((uint8_t)(crc & 0x7FU), &r1);
        sink += r1.raw;
    }
    double cmd_s = wall_seconds() - t1;
    printf("  command encode+CRC7+parse: %u in %.3f ms = %.1f ns/op\n",
           n, cmd_s * 1e3, cmd_s * 1e9 / (double)n);

    /* Block read throughput with and without adapter. */
    uint8_t sec[512];
    memset(sec, 0x11, sizeof(sec));
    bh_sd_vcard_write_sector(&fx.vc, 10U, sec);
    uint8_t buf[512];
    const uint32_t reads = 20000U;
    bh_sd_block_t blk;
    bh_sd_block_config_t bcfg;
    bh_sd_block_config_default(&bcfg);
    CHECK(bh_sd_block_init(&blk, &fx.card, &bcfg) == BH_SD_OK);
    bh_block_device_t *dev = bh_sd_block_device(&blk);
    double direct_s = 1e9;
    double adapter_s = 1e9;
    for (int trial = 0; trial < 3; ++trial) {
        double t2 = wall_seconds();
        for (uint32_t i = 0U; i < reads; ++i) {
            CHECK(bh_sd_read_block(&fx.card, 10U, buf) == BH_SD_OK);
        }
        double d = wall_seconds() - t2;
        if (d < direct_s) direct_s = d;
        double t3 = wall_seconds();
        for (uint32_t i = 0U; i < reads; ++i) {
            CHECK(dev->read_blocks(dev->ctx, 10U, 1U, buf) == BH_PARTITION_OK);
        }
        double a = wall_seconds() - t3;
        if (a < adapter_s) adapter_s = a;
    }
    printf("  single-block read (best of 3): protocol %.2f us/block (%.0f blocks/s), adapter %.2f us/block, overhead %.2f us/block\n",
           direct_s * 1e6 / reads, reads / direct_s,
           adapter_s * 1e6 / reads,
           (adapter_s - direct_s) * 1e6 / reads);
    printf("  adapter telemetry: reads=%llu blocks=%llu errors=%llu\n",
           (unsigned long long)blk.read_calls,
           (unsigned long long)blk.blocks_read,
           (unsigned long long)blk.error_count);
    (void)sink;
}

int main(int argc, char **argv) {
    printf("=== SD protocol host test suite ===\n");
    const char *dir = (argc >= 2) ? argv[1] : ".";
    test_framing();
    test_fixtures(dir);
    test_responses();
    test_initialization();
    test_reads();
    test_adapter();
    test_native_mode();
    test_malformed_fuzz();
    test_random_ops();
    test_fat32_over_sd(dir);
    test_measurements();

    printf("RESULT: %s (passed=%d failed=%d)\n",
           g_fail == 0 ? "PASS" : "FAIL", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
