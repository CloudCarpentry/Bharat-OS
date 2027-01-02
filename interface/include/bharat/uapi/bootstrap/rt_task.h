#ifndef BHARAT_BOOTSTRAP_RT_TASK_H
#define BHARAT_BOOTSTRAP_RT_TASK_H

/* Agreement between rt-supervisor and the programs it starts from services/rt_task.
 * The supervisor passes the role in the service id of the launch request. */
#define BH_RT_TASK_MODULE "services/rt_task"
#define BH_RT_TASK_ROLE_WORKER 1U
/* Reads memory outside its own block. The kernel must end it. */
#define BH_RT_TASK_ROLE_INTRUDER 2U
/* Computes without a pause and fails when a result is wrong. */
#define BH_RT_TASK_ROLE_COMPUTE 3U
/* Uses memory that the supervisor shares with it, see shared_memory_check.h. */
#define BH_RT_TASK_ROLE_SHARE 4U
/* Takes all the memory that it can get, see memory_limit_check.h. */
#define BH_RT_TASK_ROLE_GREEDY 5U
/* Uses memory that it only reserved, see private_memory_check.h. */
#define BH_RT_TASK_ROLE_PRIVATE 6U
/* Runs several threads, see thread_check.h. */
#define BH_RT_TASK_ROLE_THREADS 7U
/* Uses the C library, see libc_check.h. It is a program of its own, because the library
 * would make every rt_task too large for the small memory of an MPU build. */
#define BH_RT_LIBC_MODULE "services/rt_libc"
#define BH_RT_TASK_ROLE_LIBC 8U
/* Reports all the time, as a service that is supervised does */
#define BH_RT_TASK_ROLE_HEARTBEAT 9U
/* Tries to use the watchdog, which must be refused, reports for a while and then goes on
 * without a report, as a service that hangs does. */
#define BH_RT_TASK_ROLE_SILENT 10U
/* Takes all the capabilities that it can get, see reserved_objects_check.h. */
#define BH_RT_TASK_ROLE_CAPABILITIES 11U
/* Computes and never stops, and one with work in every period, see time_budget_check.h. */
#define BH_RT_TASK_ROLE_RUNAWAY 12U
#define BH_RT_TASK_ROLE_PERIODIC 13U
/* Benchmark builds: see quality/benchmarks/user/response_bench.h */
#define BH_RT_TASK_ROLE_RESPONSE 14U
/* Has a lock for which it waits itself, see lock_time_check.h. Only where the product keeps time
 * for locks. */
#define BH_RT_TASK_ROLE_LOCK 15U
/* As RUNAWAY, but makes one system call after the other */
#define BH_RT_TASK_ROLE_CALLS 16U
/* Asks the sensor hub of a machine for its latest sample, again and again. Only where programs can. */
#define BH_RT_TASK_ROLE_ASKS 17U
/* Checks who the kernel says it is, see service_identity_check.h. */
#define BH_RT_TASK_ROLE_IDENTITY 18U

#endif
