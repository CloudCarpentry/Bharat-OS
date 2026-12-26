/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_UAPI_INPUT_SERVICE_H
#define BHARAT_UAPI_INPUT_SERVICE_H

#include <stddef.h>
#include <stdint.h>

#include <bharat/uapi/services/service_ids.h>

#define BH_INPUT_SERVICE_NAME "inputmgr"
/* Version 1 was never served: its answer was longer than a message can be. */
#define BH_INPUT_SERVICE_INTERFACE_VERSION UINT32_C(2)

/* Takes the oldest events out of the queue. The first program that asks is the only one
 * that may read. Fewer events than asked for means that the queue is empty. */
#define BH_INPUT_SERVICE_OP_DRAIN UINT32_C(1)
/* Both once for each device, in this order, and only from the first program that does it.
 * DEVICE comes with the memory capability of the registers, and QUEUE has no payload and
 * comes with the capability of the memory that the device can write. */
#define BH_INPUT_SERVICE_OP_PROVIDE_DEVICE UINT32_C(2)
#define BH_INPUT_SERVICE_OP_PROVIDE_QUEUE UINT32_C(3)
#define BH_INPUT_SERVICE_MAX_EVENTS UINT32_C(8)

/* Types and codes are those of Linux input events (EV_*, KEY_*, BTN_*, REL_*) */
#define BH_INPUT_EVENT_KEY 1U
#define BH_INPUT_EVENT_RELATIVE 2U
#define BH_INPUT_EVENT_ABSOLUTE 3U
#define BH_INPUT_AXIS_X 0U
#define BH_INPUT_AXIS_Y 1U
/* An absolute position goes from 0 to this, whatever the device and the display are */
#define BH_INPUT_ABSOLUTE_MAX 65535

typedef struct {
  uint16_t type;
  uint16_t code;
  int32_t value;
} bh_input_service_event_t;

typedef struct {
  uint32_t max_events;
  uint32_t reserved;
} bh_input_service_drain_request_t;

typedef struct {
  uint32_t event_count;
  uint32_t reserved;
  bh_input_service_event_t events[BH_INPUT_SERVICE_MAX_EVENTS];
} bh_input_service_drain_response_t;

/* See bh_boot_input_device_t, which has the same fields */
typedef struct {
  uint64_t registers_length;
  uint64_t dma_address;
  uint32_t common_offset;
  uint32_t notify_offset;
  uint32_t notify_multiplier;
  uint32_t config_offset;
  uint32_t dma_length;
  uint32_t reserved;
} bh_input_service_provide_device_t;

_Static_assert(sizeof(bh_input_service_event_t) == 8, "input event ABI size");
_Static_assert(sizeof(bh_input_service_drain_request_t) == 8,
               "input drain request ABI size");
_Static_assert(offsetof(bh_input_service_drain_response_t, events) == 8,
               "input drain response event offset");
_Static_assert(sizeof(bh_input_service_drain_response_t) == 72,
               "input drain response ABI size");
_Static_assert(sizeof(bh_input_service_provide_device_t) == 40,
               "input device ABI size");

#endif /* BHARAT_UAPI_INPUT_SERVICE_H */
