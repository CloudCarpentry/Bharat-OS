#ifndef BHARAT_PROGRAM_PRIORITY_H
#define BHARAT_PROGRAM_PRIORITY_H

#include <bharat/uapi/bootstrap/service_launch.h>

/* The priority for a program that has no time budget. Products with BHARAT_SCHED_BUDGET_REQUIRED
 * give such programs no real-time priority, so there it does background work. */
#ifndef BH_BUDGET_REQUIRED
#define BH_BUDGET_REQUIRED 0
#endif
#if BH_BUDGET_REQUIRED
#define BH_PROGRAM_PRIORITY BH_PROCESS_PRIORITY_BACKGROUND
#else
#define BH_PROGRAM_PRIORITY BH_PROCESS_PRIORITY_TASK
#endif

#endif
