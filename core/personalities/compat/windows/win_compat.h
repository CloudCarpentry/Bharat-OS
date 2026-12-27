/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_WIN_COMPAT_H
#define BHARAT_WIN_COMPAT_H

#include <stdint.h>
#include "subsys.h"
#include "capability.h"
#include "personality_ops.h"

/*
 * Bharat-OS Windows/NT Compatibility Layer
 *
 * Maps NT handles, process/thread lifecycle, TEB/PEB, and synchronization
 * primitives onto Bharat-OS's native capability microkernel mechanisms.
 */

typedef struct {
    uint64_t nt_handle;
    uint32_t backing_capability;
} nt_handle_map_t;

int winnt_subsys_init(subsys_instance_t *env);
void windows_personality_init(void);
const personality_ops_t *personality_windows_get_ops(void);

/*
 * Register an NT Handle mapping backed by a Bharat-OS capability in the current process.
 */
int winnt_map_handle_to_capability(subsys_instance_t *env, uint64_t *out_handle, uint32_t cap);

/*
 * Handle NT LPC (Local Procedure Call) mapped through Bharat-OS Endpoint IPC.
 */
int winnt_handle_lpc(subsys_instance_t *env, uint64_t port_handle, void *message_buffer);

#endif /* BHARAT_WIN_COMPAT_H */
