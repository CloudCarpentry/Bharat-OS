#ifndef BHARAT_ARM32_MPU_H
#define BHARAT_ARM32_MPU_H

#include <stdint.h>

/* Turns protection on for the calling CPU, each of which has its own registers.
 * Returns the number of regions left for programs; zero is a failure. */
uint32_t arm32_mpu_enable_local(void);

#endif
