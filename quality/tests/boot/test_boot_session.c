/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "boot/adapters/fdt_adapter.h"
#include "boot/boot_errno.h"
#include "boot/boot_session.h"
#include "hal/hal_freshness.h"

/* What the machine has. 0: not this source */
static uint64_t g_random, g_counter, g_clock, g_ticks;

/* The identity comes into being once, so every start is another process */
typedef struct {
    uint64_t id;
    bh_boot_session_source_t source;
    char said[128];
} start_t;
static start_t *g_start;

bool arch_random_u64(uint64_t *out) { *out = g_random; return g_random != 0U; }
bool hal_boot_counter_read(uint64_t *out) { *out = g_counter; return g_counter != 0U; }
bool hal_wall_clock_bits(uint64_t *out) { *out = g_clock; return g_clock != 0U; }
uint64_t hal_timer_read_counter(void) { return g_ticks; }
void hal_serial_write(const char *text) { (void)text; }
size_t string_length(const char *text) { return strlen(text); }
void console_write_raw(const char *text, size_t length) {
    assert(length < sizeof(g_start->said));
    memcpy(g_start->said, text, length);
    g_start->said[length] = 0;
}

static uint64_t start(const boot_info_t *boot) {
    memset(g_start, 0, sizeof(*g_start));
    const pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        assert(bh_boot_session_id() == 0U && bh_boot_session_source() == BH_BOOT_SESSION_NONE);
        bh_boot_session_init(boot);
        const uint64_t id = bh_boot_session_id();
        ++g_ticks;
        bh_boot_session_init(boot);
        assert(id != 0U && bh_boot_session_id() == id);
        g_start->id = id;
        g_start->source = bh_boot_session_source();
        _exit(0);
    }
    int status = -1;
    assert(waitpid(child, &status, 0) == child && status == 0);
    return g_start->id;
}

/* ---- A device tree with /chosen/rng-seed ---- */

static uint8_t g_tree[256] __attribute__((aligned(8)));

static uint32_t big(uint32_t x) { return __builtin_bswap32(x); }

static void make_tree(uint32_t seed_length, boot_info_t *boot) {
    enum { HEADER = 40U };
    static const char names[] = "rng-seed";
    memset(g_tree, 0, sizeof(g_tree));
    uint32_t *at = (uint32_t *)(void *)(g_tree + HEADER);
    *at++ = big(1U); /* the root, without a name */
    *at++ = 0U;
    *at++ = big(1U);
    memcpy(at, "chosen", 7);
    at += 2;
    *at++ = big(3U);
    *at++ = big(seed_length);
    *at++ = 0U;
    for (uint32_t i = 0U; i < seed_length; ++i) ((uint8_t *)at)[i] = (uint8_t)(i * 7U + 1U);
    at += (seed_length + 3U) / 4U;
    *at++ = big(2U);
    *at++ = big(2U);
    *at++ = big(9U);
    const uint32_t size = (uint32_t)((uint8_t *)at - g_tree) - HEADER;
    memcpy(at, names, sizeof(names));
    uint32_t *header = (uint32_t *)(void *)g_tree;
    header[0] = big(0xd00dfeedU);
    header[1] = big(sizeof(g_tree));
    header[2] = big(HEADER);
    header[3] = big(HEADER + size);
    header[8] = big(sizeof(names));
    header[9] = big(size);
    assert(fdt_adapter_parse(g_tree, boot) == BOOT_OK);
}

static void test_order_of_sources(boot_info_t *boot) {
    make_tree(32U, boot);
    assert(boot->firmware.has_rng_seed && boot->firmware.rng_seed_size == 32U);
    assert(((const uint8_t *)(uintptr_t)boot->firmware.rng_seed_phys)[1] == 8U);

    g_counter = 1U;
    g_random = 2U;
    g_clock = 3U;
    (void)start(boot);
    assert(g_start->source == BH_BOOT_SESSION_BOOT_COUNTER);
    g_counter = 0U;
    (void)start(boot);
    assert(g_start->source == BH_BOOT_SESSION_RANDOM);
    g_random = 0U;
    (void)start(boot);
    assert(g_start->source == BH_BOOT_SESSION_FIRMWARE_SEED);
    (void)start(NULL);
    assert(g_start->source == BH_BOOT_SESSION_WALL_CLOCK);
    g_clock = 0U;
    (void)start(NULL);
    assert(g_start->source == BH_BOOT_SESSION_TIMER);
    /* Nobody may take this one for more than it is */
    assert(strstr(g_start->said, "may repeat") != NULL);
}

static void test_every_source_counts(boot_info_t *boot) {
    make_tree(32U, boot);
    const uint64_t first = start(boot);
    assert(start(boot) == first);
    uint8_t *seed = (uint8_t *)(uintptr_t)boot->firmware.rng_seed_phys;
    for (uint32_t i = 0U; i < 32U; ++i) {
        ++seed[i];
        assert(start(boot) != first);
        --seed[i];
    }
    ++g_ticks; /* also if the firmware always gives the same seed */
    assert(start(boot) != first);

    /* A seed that nobody filled in, or a few bytes, is none */
    memset(seed, 0, 32U);
    (void)start(boot);
    assert(g_start->source == BH_BOOT_SESSION_TIMER);
    make_tree(4U, boot);
    (void)start(boot);
    assert(boot->firmware.has_rng_seed && g_start->source == BH_BOOT_SESSION_TIMER);
    make_tree(0U, boot);
    assert(!boot->firmware.has_rng_seed);

    g_random = 5U;
    const uint64_t random = start(NULL);
    g_random = 6U;
    assert(start(NULL) != random);
    g_random = 0U;
    g_clock = 0x202701020304ULL;
    const uint64_t clock = start(NULL);
    ++g_clock;
    assert(start(NULL) != clock);
    g_clock = 0U;
}

/* Alone, whatever the timer says */
static void test_a_boot_counter_never_repeats(void) {
    enum { STARTS = 512 };
    uint64_t seen[STARTS];
    for (uint32_t i = 0U; i < STARTS; ++i) {
        g_counter = i + 1U;
        g_ticks = i % 3U;
        seen[i] = start(NULL);
        for (uint32_t k = 0U; k < i; ++k) assert(seen[k] != seen[i]);
    }
    g_ticks = 99U;
    assert(start(NULL) == seen[STARTS - 1U]);
    g_counter = 0U;
}

int main(void) {
    static boot_info_t boot;
    g_start = mmap(NULL, sizeof(*g_start), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(g_start != MAP_FAILED);
    test_order_of_sources(&boot);
    test_every_source_counts(&boot);
    test_a_boot_counter_never_repeats();
    puts("boot session: all tests passed");
    return 0;
}
