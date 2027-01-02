#ifndef BHARAT_PROCESS_LIMITS_H
#define BHARAT_PROCESS_LIMITS_H

/* What the kernel has room for. No interface depends on these numbers, and a launcher can set
 * less for a program. */
#if defined(BHARAT_COMPACT_RT_PROFILE)
#define PROCESS_MAX_PER_CPU 4U
#define THREAD_MAX_PER_CPU 16U
#define PROCESS_MAX_EXECUTABLES 0U
#define EXECUTABLE_MAX_BYTES (250U * 1024U)
#elif defined(BHARAT_PROFILE_MPU_ONLY)
#define PROCESS_MAX_PER_CPU 32U
#define THREAD_MAX_PER_CPU 128U /* with those of the kernel */
#define PROCESS_MAX_EXECUTABLES 0U /* that one program may start in its place */
#define EXECUTABLE_MAX_BYTES (1024U * 1024U)
#elif defined(BHARAT_PROFILE_MMU_LITE)
#define PROCESS_MAX_PER_CPU 32U
#define THREAD_MAX_PER_CPU 128U
#define PROCESS_MAX_EXECUTABLES 16U
#define EXECUTABLE_MAX_BYTES (2U * 1024U * 1024U)
#else
#define PROCESS_MAX_PER_CPU 128U
#define THREAD_MAX_PER_CPU 256U
#define PROCESS_MAX_EXECUTABLES 64U
/* The largest block that the page allocator has: an image is in one piece */
#define EXECUTABLE_MAX_BYTES (8U * 1024U * 1024U)
#endif

#define BH_EXECUTABLE_PATH_BYTES 112U /* path in bh_executable_offer_t */

#endif
