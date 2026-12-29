/* The configuration of the build, for as many CPUs and the memory profile that a test names */
#include_next "bharat_config.h"
#undef MAX_SUPPORTED_CORES
#define MAX_SUPPORTED_CORES TEST_SUPPORTED_CORES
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
