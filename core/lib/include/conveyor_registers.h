#ifndef BHARAT_CONVEYOR_REGISTERS_H
#define BHARAT_CONVEYOR_REGISTERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The registers of a simulated conveyor belt. Each block is a page of its own, so that a
 * program can only reach the one that it needs:
 *
 *   drive    written by the actuator manager
 *   stop     written by rt-supervisor: the emergency stop, which needs no other program
 *   sensor   read by the sensor hub
 *   watch    read by the test: when the drive really went off
 *
 * Like real drives, this one goes off by itself when nobody writes to it for a while.
 */
#define BH_CONVEYOR_FULL_DRIVE 10000U /* drive.power for full speed */
#define BH_CONVEYOR_FULL_SPEED_UM_S 1000000
#define BH_CONVEYOR_DRIVE_TIMEOUT_NS (100ULL * 1000000ULL)

typedef struct {
    uint32_t power;
    uint32_t alive; /* another value at each write */
} bh_conveyor_drive_t;

/* Test only */
#define BH_CONVEYOR_SENSOR_WORKS 0U
#define BH_CONVEYOR_SENSOR_STOPS 1U
#define BH_CONVEYOR_SENSOR_LIES 2U

typedef struct {
    uint32_t stop;         /* not 0: the drive is off */
    uint32_t sensor_fault; /* BH_CONVEYOR_SENSOR_*: what the simulation breaks */
} bh_conveyor_stop_t;

/* sequence is odd while the simulator writes, and another even number after that */
typedef struct {
    uint32_t sequence;
    int32_t speed_um_s;
    uint64_t time_ns; /* when it was measured */
} bh_conveyor_sensor_t;

typedef struct {
    uint32_t sequence;
    uint32_t drive_is_on;
    uint64_t changed_ns; /* when the drive last went on or off */
    int32_t speed_um_s;
    uint32_t reserved;
} bh_conveyor_watch_t;

_Static_assert(sizeof(bh_conveyor_drive_t) == 8U, "conveyor drive layout");
_Static_assert(sizeof(bh_conveyor_stop_t) == 8U, "conveyor stop layout");
_Static_assert(sizeof(bh_conveyor_sensor_t) == 16U, "conveyor sensor layout");
_Static_assert(sizeof(bh_conveyor_watch_t) == 24U, "conveyor watch layout");

/* A copy that was not changed while it was made, or false */
static inline bool bh_conveyor_copy(const uint32_t *sequence, const void *from, void *to, uint32_t words) {
    for (uint32_t attempt = 0; attempt < 8U; ++attempt) {
        const uint32_t before = __atomic_load_n(sequence, __ATOMIC_ACQUIRE);
        if ((before & 1U) != 0U) continue;
        for (uint32_t i = 0; i < words; ++i)
            ((uint32_t *)to)[i] = __atomic_load_n(&((const uint32_t *)from)[i], __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(sequence, __ATOMIC_RELAXED) == before) return true;
    }
    return false;
}

static inline void bh_conveyor_publish(uint32_t *sequence, const void *from, void *to, uint32_t words) {
    const uint32_t next = __atomic_load_n(sequence, __ATOMIC_RELAXED) + 1U;
    __atomic_store_n(sequence, next, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (uint32_t i = 1; i < words; ++i) /* the first word is the sequence */
        __atomic_store_n(&((uint32_t *)to)[i], ((const uint32_t *)from)[i], __ATOMIC_RELAXED);
    __atomic_store_n(sequence, next + 1U, __ATOMIC_RELEASE);
}

#endif
