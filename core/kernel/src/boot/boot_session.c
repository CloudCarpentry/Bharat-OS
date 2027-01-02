#include "boot/boot_session.h"

#include <boot/boot_info.h>
#include "console/console_core.h"
#include "hal/hal_freshness.h"
#include "hal/hal_timer.h"
#include "lib/base/string.h"

#define KPRINT(s) console_write_raw(s, string_length(s))

/* More of the seed adds nothing to 64 bits */
#define SEED_BYTES 32U

/* Written once before any other CPU or program runs, and only read afterwards */
static uint64_t g_id;
static bh_boot_session_source_t g_source;

__attribute__((weak)) bool arch_random_u64(uint64_t *out) {
    (void)out;
    return false;
}

__attribute__((weak)) bool hal_boot_counter_read(uint64_t *out) {
    (void)out;
    return false;
}

__attribute__((weak)) bool hal_wall_clock_bits(uint64_t *out) {
    (void)out;
    return false;
}

/* Two different numbers stay different (the last step of SplitMix64) */
static uint64_t mix(uint64_t x) {
    x ^= x >> 30;
    x *= UINT64_C(0xBF58476D1CE4E5B9);
    x ^= x >> 27;
    x *= UINT64_C(0x94D049BB133111EB);
    return x ^ x >> 31;
}

/* The bytes that the firmware left in the device tree. They are not aligned. */
static bool read_seed(const boot_firmware_info_t *firmware, uint64_t *out) {
    if (!firmware->has_rng_seed || firmware->rng_seed_phys == 0U ||
        firmware->rng_seed_size < sizeof(uint64_t)) return false;
    const uint8_t *seed = (const uint8_t *)(uintptr_t)firmware->rng_seed_phys;
    const uint32_t size =
        firmware->rng_seed_size < SEED_BYTES ? firmware->rng_seed_size : SEED_BYTES;
    uint64_t sum = 0U;
    uint64_t word = 0U;
    uint8_t any = 0U;
    for (uint32_t i = 0U; i < size; ++i) {
        any |= seed[i];
        word = word << 8 | seed[i];
        if (i % sizeof(word) == sizeof(word) - 1U) sum = mix(sum ^ word);
    }
    *out = sum;
    return any != 0U; /* nobody filled it in */
}

void bh_boot_session_init(const struct boot_info *boot) {
    if (g_source != BH_BOOT_SESSION_NONE) return;
    uint64_t value = 0U;
    const char *said;
    if (hal_boot_counter_read(&value)) {
        g_source = BH_BOOT_SESSION_BOOT_COUNTER;
        said = "BOOT_SESSION: BOOT_COUNTER\n";
    } else if (arch_random_u64(&value)) {
        g_source = BH_BOOT_SESSION_RANDOM;
        said = "BOOT_SESSION: CPU_RANDOM\n";
    } else if (boot && read_seed(&boot->firmware, &value)) {
        g_source = BH_BOOT_SESSION_FIRMWARE_SEED;
        said = "BOOT_SESSION: FIRMWARE_SEED\n";
    } else if (hal_wall_clock_bits(&value)) {
        g_source = BH_BOOT_SESSION_WALL_CLOCK;
        said = "BOOT_SESSION: WALL_CLOCK\n";
    } else {
        g_source = BH_BOOT_SESSION_TIMER;
        said = "BOOT_SESSION: TIMER_ONLY, may repeat after a restart\n";
    }
    /* Helps if the source is worse than it says. A counter needs no help, and alone it cannot
     * repeat. */
    if (g_source != BH_BOOT_SESSION_BOOT_COUNTER) value = mix(value) ^ hal_timer_read_counter();
    value = mix(value);
    g_id = value != 0U ? value : 1U; /* 0 means that there is none */
    KPRINT(said);
}

uint64_t bh_boot_session_id(void) {
    return g_id;
}

bh_boot_session_source_t bh_boot_session_source(void) {
    return g_source;
}
