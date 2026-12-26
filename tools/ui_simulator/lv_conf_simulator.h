/* SPDX-License-Identifier: MIT */
#ifndef LV_CONF_SIMULATOR_H
#define LV_CONF_SIMULATOR_H

/* The configuration of the real system, so that the simulator draws the same pixels. */
#include "lv_conf_bharat.h"

/* The host compiler may not have the macros that lv_bharat_inttypes.h needs. */
#undef LV_INTTYPES_INCLUDE
#define LV_INTTYPES_INCLUDE <inttypes.h>

#endif /* LV_CONF_SIMULATOR_H */
