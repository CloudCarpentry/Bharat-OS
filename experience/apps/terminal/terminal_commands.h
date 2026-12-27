/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_TERMINAL_COMMANDS_H
#define BHARAT_TERMINAL_COMMANDS_H

#include <stddef.h>
#include <stdint.h>
#include <bharat/system_info/client.h>

/* The longest answer, with the zero at its end */
#define TERMINAL_ANSWER_SIZE 1280U

/* Starts again as a user with no special rights */
void terminal_commands_init(void);

/* Runs one line with the commands of core/services/system/shell. The answer has a new line after
 * each of its lines, and is empty for an empty line. system is what is known about the system. */
void terminal_run(const char *line, const bh_system_info_view_t *system, uint64_t uptime_ms,
                  char out[TERMINAL_ANSWER_SIZE]);

#endif
