#ifndef BHARAT_RT_ENERGY_H
#define BHARAT_RT_ENERGY_H

#include <stdbool.h>

/* Starts the native energy logger and its simulated meter in separate processes,
 * connects them with the two halves of two IPC endpoints, and waits until the
 * logger has executed and verified every acceptance step. False if a program
 * failed, disappeared, or did not finish in time. */
bool rt_energy_check(void);

#endif /* BHARAT_RT_ENERGY_H */
