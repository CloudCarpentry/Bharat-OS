/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_SYSTEM_INFO_CLIENT_H
#define BHARAT_SYSTEM_INFO_CLIENT_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/uapi/boot/boot_events.h>

/* What the system reports about itself: processors, memory, programs, devices and the boot. For
 * programs that show it, and that cannot wait. */

#define BH_SYSTEM_INFO_PROGRAMS 32U
#define BH_SYSTEM_INFO_DEVICES 16U
#define BH_SYSTEM_INFO_EVENTS 16U

typedef struct {
    char name[32];
    uint32_t memory_kib;
} bh_system_program_t;

typedef struct {
    uint16_t vendor;
    uint16_t device;
    const char *kind; /* such as "Network card" */
    bool is_network;
} bh_system_found_device_t;

typedef struct {
    uint32_t stage;  /* bh_boot_stage_t */
    uint32_t status; /* bh_boot_status_t */
    char component[16];
    char message[40];
} bh_system_boot_step_t;

typedef struct {
    bool known;      /* all below, except for the load */
    bool load_known; /* needs two answers */
    uint32_t cpus;
    uint32_t load_percent; /* of all CPUs together, since the answer before */
    uint32_t memory_total_kib;
    uint32_t memory_used_kib;
    uint32_t program_count;
    uint32_t device_count;
    uint32_t event_count;
    bh_system_program_t programs[BH_SYSTEM_INFO_PROGRAMS];
    bh_system_found_device_t devices[BH_SYSTEM_INFO_DEVICES];
    bh_system_boot_step_t events[BH_SYSTEM_INFO_EVENTS];
} bh_system_info_view_t;

/* Asks and collects answers, and never waits. now_ms is any clock that goes on. Returns after how
 * many milliseconds to call it again. */
uint32_t bh_system_info_poll(uint32_t now_ms);

/* The last complete answer. Changes only in bh_system_info_poll(). */
const bh_system_info_view_t *bh_system_info_view(void);
/* How often it changed, to see if there is something new to show */
uint32_t bh_system_info_revision(void);

#endif
