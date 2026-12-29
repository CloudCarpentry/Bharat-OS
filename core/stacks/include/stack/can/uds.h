#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "bharat/uapi/syscall/bh_syscall_status.h"

#define BH_UDS_SID_READ_DATA_BY_IDENTIFIER 0x22U
#define BH_UDS_SID_READ_DTC_INFORMATION 0x19U

#define BH_UDS_POSITIVE_RESPONSE_OFFSET 0x40U

#define BH_UDS_NRC_GENERAL_REJECT 0x10U
#define BH_UDS_NRC_SERVICE_NOT_SUPPORTED 0x11U
#define BH_UDS_NRC_SUB_FUNCTION_NOT_SUPPORTED 0x12U
#define BH_UDS_NRC_INCORRECT_MESSAGE_LENGTH 0x13U
#define BH_UDS_NRC_REQUEST_OUT_OF_RANGE 0x31U
#define BH_UDS_NRC_RESPONSE_TOO_LONG 0x14U

typedef enum {
    BH_UDS_ERROR_NONE = 0,
    BH_UDS_ERROR_INVALID_ARGUMENT,
    BH_UDS_ERROR_REQUEST_LENGTH,
    BH_UDS_ERROR_UNSUPPORTED_SERVICE,
    BH_UDS_ERROR_UNSUPPORTED_SUB_FUNCTION,
    BH_UDS_ERROR_UNSUPPORTED_IDENTIFIER,
    BH_UDS_ERROR_RESPONSE_BUFFER,
    BH_UDS_ERROR_CALLBACK,
    BH_UDS_ERROR_DUPLICATE_IDENTIFIER,
    BH_UDS_ERROR_REGISTRY_FULL,
    BH_UDS_ERROR_TRANSPORT
} bh_uds_error_t;

typedef bh_status_t (*bh_uds_read_fn_t)(uint16_t did,
                                         void *context,
                                         uint8_t *output,
                                         uint16_t output_capacity,
                                         uint16_t *output_length);

typedef struct {
    uint16_t did;
    uint16_t max_response_length;
    bh_uds_read_fn_t read;
    void *context;
} bh_uds_did_t;

typedef struct {
    bh_uds_did_t *entries;
    uint16_t capacity;
    uint16_t count;
} bh_uds_did_registry_t;

typedef struct {
    uint32_t dtc_identifier;
    uint8_t status;
} bh_uds_dtc_t;

typedef struct {
    bh_uds_dtc_t *entries;
    uint16_t capacity;
    uint16_t count;
} bh_uds_dtc_registry_t;

typedef struct {
    bh_uds_did_registry_t *dids;
    bh_uds_dtc_registry_t *dtcs;
} bh_uds_context_t;

bh_status_t bh_uds_did_registry_init(bh_uds_did_registry_t *registry,
                                      bh_uds_did_t *entries,
                                      uint16_t capacity);
bh_status_t bh_uds_did_registry_register(bh_uds_did_registry_t *registry,
                                          const bh_uds_did_t *entry);
uint16_t bh_uds_did_registry_count(const bh_uds_did_registry_t *registry);
const bh_uds_did_t *bh_uds_did_registry_find(
    const bh_uds_did_registry_t *registry,
    uint16_t did);

bh_status_t bh_uds_dtc_registry_init(bh_uds_dtc_registry_t *registry,
                                      bh_uds_dtc_t *entries,
                                      uint16_t capacity);
bh_status_t bh_uds_dtc_registry_add(bh_uds_dtc_registry_t *registry,
                                     const bh_uds_dtc_t *entry);
uint16_t bh_uds_dtc_registry_count(const bh_uds_dtc_registry_t *registry);

bh_status_t bh_uds_context_init(bh_uds_context_t *context,
                                 bh_uds_did_registry_t *dids,
                                 bh_uds_dtc_registry_t *dtcs);
bh_status_t bh_uds_dispatch(bh_uds_context_t *context,
                             const uint8_t *request,
                             uint32_t request_length,
                             uint8_t *response,
                             uint32_t response_capacity,
                             uint32_t *response_length,
                             bh_uds_error_t *diagnostic_error);
