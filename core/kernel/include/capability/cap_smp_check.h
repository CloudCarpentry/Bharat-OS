#ifndef BHARAT_CAP_SMP_CHECK_H
#define BHARAT_CAP_SMP_CHECK_H

#include <stdbool.h>
#include <stdint.h>

/* Runs on every online CPU at the same time, from a thread that may sleep. True if
 * capabilities could be shared with this CPU and none of them outlived a revoke. */
bool cap_smp_check_run(uint32_t core, uint32_t online);

#endif
