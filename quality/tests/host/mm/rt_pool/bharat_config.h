/* The configuration of the build, with objects reserved for real-time threads */
#include_next "bharat_config.h"
#undef BHARAT_KMEM_ALLOCATOR_SLAB
#undef BHARAT_KMEM_ALLOCATOR_RT_POOL
#define BHARAT_KMEM_ALLOCATOR_RT_POOL 1
#undef MAX_SUPPORTED_CORES
#define MAX_SUPPORTED_CORES 4
