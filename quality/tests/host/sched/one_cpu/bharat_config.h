/* The configuration of the build, for a kernel that supports one CPU */
#include_next "bharat_config.h"
#undef MAX_SUPPORTED_CORES
#define MAX_SUPPORTED_CORES 1
