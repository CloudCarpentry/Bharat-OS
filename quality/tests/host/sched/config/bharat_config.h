/* The configuration of the build, for as many CPUs and the memory profile that a test names */
#include_next "bharat_config.h"
#undef MAX_SUPPORTED_CORES
#define MAX_SUPPORTED_CORES TEST_SUPPORTED_CORES
#if defined(TEST_SYSTEM_BUDGET_US)
#undef BHARAT_SCHED_KEEPS_SYSTEM_TIME
#define BHARAT_SCHED_KEEPS_SYSTEM_TIME 1
#undef BHARAT_SCHED_SYSTEM_BUDGET_US
#define BHARAT_SCHED_SYSTEM_BUDGET_US TEST_SYSTEM_BUDGET_US
#endif
#undef BHARAT_PROFILE_MPU_ONLY
#undef BHARAT_PROFILE_MMU_LITE
#undef BHARAT_PROFILE_MMU_FULL
#if defined(TEST_PROFILE_MPU_ONLY)
#define BHARAT_PROFILE_MPU_ONLY 1
#elif defined(TEST_PROFILE_MMU_LITE)
#define BHARAT_PROFILE_MMU_LITE 1
#elif defined(TEST_PROFILE_MMU_FULL)
#define BHARAT_PROFILE_MMU_FULL 1
#else
#error "no memory profile"
#endif
