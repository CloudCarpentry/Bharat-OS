/* The configuration of the build, with objects reserved for real-time threads */
#include_next "bharat_config.h"
#undef BHARAT_KMEM_ALLOCATOR_SLAB
#undef BHARAT_KMEM_ALLOCATOR_RT_POOL
#define BHARAT_KMEM_ALLOCATOR_RT_POOL 1
#if defined(BHARAT_KMEM_RT_STRICT)
/* CPU 0 with its own sizes, CPU 1 and all further ones with others. Some have none. */
#undef BHARAT_CONFIG_KMEM_RT_GROUPS
#undef BHARAT_CONFIG_KMEM_RT_OBJECTS
#undef BHARAT_CONFIG_KMEM_RT_WORDS
#define BHARAT_CONFIG_KMEM_RT_GROUPS 2
#define BHARAT_CONFIG_KMEM_RT_OBJECTS {{128, 0, 32, 256, 8, 4, 2, 1}, {256, 64, 64, 0, 16, 8, 4, 8}}
#define BHARAT_CONFIG_KMEM_RT_WORDS 8
#define BHARAT_KMEM_RT_REPORT 1
#endif
#undef MAX_SUPPORTED_CORES
#define MAX_SUPPORTED_CORES 4
