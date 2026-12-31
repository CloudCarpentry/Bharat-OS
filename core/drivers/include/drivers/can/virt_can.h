#pragma once

#include "drivers/can/can_controller.h"

#define VIRT_CAN_RX_QUEUE_DEPTH 128U

/* Host/development simulation only; this is not a production device binding. */
int virt_can_register(void);
int virt_can_unregister(void);
can_controller_t *virt_can_get_controller(void);
int virt_can_poll_rx(can_controller_t *ctrl, can_frame_t *out_frame);
int virt_can_force_bus_off(can_controller_t *ctrl);
uint16_t virt_can_rx_depth(const can_controller_t *ctrl);
