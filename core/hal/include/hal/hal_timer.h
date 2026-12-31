#ifndef BHARAT_HAL_TIMER_H
#define BHARAT_HAL_TIMER_H

#include <stdint.h>
#include <stdbool.h>

// Initialize timer source on boot core
void hal_timer_init(void);

// Initialize per-core timer event source
void hal_timer_init_cpu_local(uint32_t cpu_id);

// Set mode
void hal_timer_program_periodic(uint64_t ns);
void hal_timer_program_oneshot(uint64_t ns);

// Read time
uint64_t hal_timer_read_counter(void);
uint64_t hal_timer_read_freq(void);
/* Milliseconds since the counter was 0, whatever the name says. Neither ticks of the scheduler nor
 * steps of the counter. */
uint64_t hal_timer_monotonic_ticks(void);

// Absolute Monotonic Time
bool hal_timer_monotonic_ns(uint64_t *out_ns);
bool hal_timer_program_deadline_ns(uint64_t absolute_deadline_ns);

// Legacy compatibility
uint64_t hal_timer_read_ns(void);
void hal_timer_program_oneshot_ns(uint64_t ns_from_now);

// Trigger timer tick processing
void hal_timer_tick(void);

/* Start the periodic scheduler tick on the calling CPU. Returns nonzero when the
 * architecture does not provide one; scheduling is then cooperative only. */
int hal_timer_tick_start(uint32_t tick_hz);

/* Counter steps from now to the next tick, if the current one is served `late` steps after it was
 * due. Ticks stay on schedule by that. Counted from now instead, each delay would move all later
 * ticks too. Those that passed meanwhile do not interrupt any more, the scheduler counts them. */
static inline uint32_t hal_timer_next_tick(uint32_t interval, uint32_t late) {
    return interval - (late < interval ? late : late % interval);
}

bool hal_timer_is_per_cpu(void);

/* Where the rate of the counter comes from. Ports that do not say it have guessed. */
typedef enum {
    HAL_TIMER_RATE_GUESSED = 0, /* times can be wrong by any factor */
    HAL_TIMER_RATE_MEASURED,    /* against another timer at boot */
    HAL_TIMER_RATE_STATED       /* by the hardware, the firmware or the board */
} hal_timer_rate_t;

// Timer Capabilities
typedef struct {
    bool has_counter;
    bool has_monotonic_ns;
    bool has_precise_oneshot;
    bool has_native_absolute_deadline;
    bool is_per_cpu;
    bool may_change_rate; /* the hardware does not promise one rate in all power states */
    hal_timer_rate_t rate;
} hal_timer_caps_t;

const hal_timer_caps_t* hal_timer_get_capabilities(void);

/* Counter steps that last at least ns, UINT64_MAX if there are too many. False without a rate. */
bool hal_timer_ns_to_ticks_ceil(uint64_t ns, uint64_t hz, uint64_t *out_ticks);

#endif // BHARAT_HAL_TIMER_H
