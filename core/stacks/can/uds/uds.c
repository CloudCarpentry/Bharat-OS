#include "stack/can/uds.h"

static void bytes_zero(void *destination, size_t length)
{
    uint8_t *out = (uint8_t *)destination;
    for (size_t i = 0U; i < length; i++) {
        out[i] = 0U;
    }
}

static bool negative_response(uint8_t *response,
                              uint32_t response_capacity,
                              uint32_t *response_length,
                              uint8_t service,
                              uint8_t nrc)
{
    if (response == NULL || response_capacity < 3U) {
        if (response_length != NULL) {
            *response_length = 0U;
        }
        return false;
    }
    response[0] = 0x7FU;
    response[1] = service;
    response[2] = nrc;
    if (response_length != NULL) {
        *response_length = 3U;
    }
    return true;
}

bh_status_t bh_uds_did_registry_init(bh_uds_did_registry_t *registry,
                                      bh_uds_did_t *entries,
                                      uint16_t capacity)
{
    if (registry == NULL || entries == NULL || capacity == 0U) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    registry->entries = entries;
    registry->capacity = capacity;
    registry->count = 0U;
    for (uint16_t i = 0U; i < capacity; i++) {
        bytes_zero(&entries[i], sizeof(entries[i]));
    }
    return BH_OK;
}

bh_status_t bh_uds_did_registry_register(bh_uds_did_registry_t *registry,
                                          const bh_uds_did_t *entry)
{
    if (registry == NULL || entry == NULL || entry->read == NULL ||
        entry->max_response_length == 0U) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (bh_uds_did_registry_find(registry, entry->did) != NULL) {
        return BH_ERR_RESOURCE_EXHAUSTED;
    }
    if (registry->count >= registry->capacity) {
        return BH_ERR_RESOURCE_EXHAUSTED;
    }
    registry->entries[registry->count] = *entry;
    registry->count++;
    return BH_OK;
}

uint16_t bh_uds_did_registry_count(const bh_uds_did_registry_t *registry)
{
    return registry == NULL ? 0U : registry->count;
}

const bh_uds_did_t *bh_uds_did_registry_find(
    const bh_uds_did_registry_t *registry,
    uint16_t did)
{
    if (registry == NULL || registry->entries == NULL) {
        return NULL;
    }
    for (uint16_t i = 0U; i < registry->count; i++) {
        if (registry->entries[i].did == did) {
            return &registry->entries[i];
        }
    }
    return NULL;
}

bh_status_t bh_uds_dtc_registry_init(bh_uds_dtc_registry_t *registry,
                                      bh_uds_dtc_t *entries,
                                      uint16_t capacity)
{
    if (registry == NULL || entries == NULL || capacity == 0U) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    registry->entries = entries;
    registry->capacity = capacity;
    registry->count = 0U;
    for (uint16_t i = 0U; i < capacity; i++) {
        bytes_zero(&entries[i], sizeof(entries[i]));
    }
    return BH_OK;
}

bh_status_t bh_uds_dtc_registry_add(bh_uds_dtc_registry_t *registry,
                                     const bh_uds_dtc_t *entry)
{
    if (registry == NULL || entry == NULL ||
        entry->dtc_identifier > 0xFFFFFFU) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (registry->count >= registry->capacity) {
        return BH_ERR_RESOURCE_EXHAUSTED;
    }
    uint16_t insert = registry->count;
    while (insert > 0U &&
           registry->entries[insert - 1U].dtc_identifier >
           entry->dtc_identifier) {
        registry->entries[insert] = registry->entries[insert - 1U];
        insert--;
    }
    registry->entries[insert] = *entry;
    registry->count++;
    return BH_OK;
}

uint16_t bh_uds_dtc_registry_count(const bh_uds_dtc_registry_t *registry)
{
    return registry == NULL ? 0U : registry->count;
}

bh_status_t bh_uds_context_init(bh_uds_context_t *context,
                                 bh_uds_did_registry_t *dids,
                                 bh_uds_dtc_registry_t *dtcs)
{
    if (context == NULL || dids == NULL || dtcs == NULL) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    bytes_zero(context, sizeof(*context));
    context->dids = dids;
    context->dtcs = dtcs;
    return BH_OK;
}

static bh_status_t dispatch_read_data(bh_uds_context_t *context,
                                      const uint8_t *request,
                                      uint32_t request_length,
                                      uint8_t *response,
                                      uint32_t response_capacity,
                                      uint32_t *response_length,
                                      bh_uds_error_t *diagnostic_error)
{
    if (request_length < 3U || ((request_length - 1U) % 2U) != 0U) {
        if (diagnostic_error != NULL) {
            *diagnostic_error = BH_UDS_ERROR_REQUEST_LENGTH;
        }
        negative_response(response, response_capacity, response_length,
                          BH_UDS_SID_READ_DATA_BY_IDENTIFIER,
                          BH_UDS_NRC_INCORRECT_MESSAGE_LENGTH);
        return BH_OK;
    }

    uint32_t identifier_count = (request_length - 1U) / 2U;
    if (identifier_count > 32U) {
        if (diagnostic_error != NULL) {
            *diagnostic_error = BH_UDS_ERROR_REQUEST_LENGTH;
        }
        negative_response(response, response_capacity, response_length,
                          BH_UDS_SID_READ_DATA_BY_IDENTIFIER,
                          BH_UDS_NRC_REQUEST_OUT_OF_RANGE);
        return BH_OK;
    }

    if (response_capacity < 1U) {
        if (diagnostic_error != NULL) {
            *diagnostic_error = BH_UDS_ERROR_RESPONSE_BUFFER;
        }
        if (response_length != NULL) {
            *response_length = 0U;
        }
        return BH_ERR_OVERFLOW;
    }

    response[0] = BH_UDS_SID_READ_DATA_BY_IDENTIFIER +
                  BH_UDS_POSITIVE_RESPONSE_OFFSET;
    uint32_t used = 1U;

    for (uint32_t i = 0U; i < identifier_count; i++) {
        uint32_t offset = 1U + (i * 2U);
        uint16_t did = ((uint16_t)request[offset] << 8U) |
                       (uint16_t)request[offset + 1U];
        const bh_uds_did_t *entry =
            bh_uds_did_registry_find(context->dids, did);
        if (entry == NULL) {
            if (diagnostic_error != NULL) {
                *diagnostic_error = BH_UDS_ERROR_UNSUPPORTED_IDENTIFIER;
            }
            negative_response(response, response_capacity, response_length,
                              BH_UDS_SID_READ_DATA_BY_IDENTIFIER,
                              BH_UDS_NRC_REQUEST_OUT_OF_RANGE);
            return BH_OK;
        }

        if (used + 2U > response_capacity) {
            if (diagnostic_error != NULL) {
                *diagnostic_error = BH_UDS_ERROR_RESPONSE_BUFFER;
            }
            if (response_length != NULL) {
                *response_length = 0U;
            }
            return BH_ERR_OVERFLOW;
        }
        response[used++] = (uint8_t)(did >> 8U);
        response[used++] = (uint8_t)did;

        uint16_t value_length = 0U;
        uint32_t value_capacity =
            response_capacity - used;
        if (value_capacity > entry->max_response_length) {
            value_capacity = entry->max_response_length;
        }
        if (value_capacity > 0xFFFFU) {
            value_capacity = 0xFFFFU;
        }
        bh_status_t callback_status = entry->read(
            did,
            entry->context,
            &response[used],
            (uint16_t)value_capacity,
            &value_length);
        if (callback_status != BH_OK || value_length >
            entry->max_response_length ||
            value_length > (response_capacity - used)) {
            if (diagnostic_error != NULL) {
                *diagnostic_error = BH_UDS_ERROR_CALLBACK;
            }
            if (response_length != NULL) {
                *response_length = 0U;
            }
            return BH_ERR_OVERFLOW;
        }
        used += value_length;
    }

    if (response_length != NULL) {
        *response_length = used;
    }
    if (diagnostic_error != NULL) {
        *diagnostic_error = BH_UDS_ERROR_NONE;
    }
    return BH_OK;
}

static bh_status_t dispatch_read_dtc(bh_uds_context_t *context,
                                      const uint8_t *request,
                                      uint32_t request_length,
                                      uint8_t *response,
                                      uint32_t response_capacity,
                                      uint32_t *response_length,
                                      bh_uds_error_t *diagnostic_error)
{
    if (request_length != 3U) {
        if (diagnostic_error != NULL) {
            *diagnostic_error = BH_UDS_ERROR_REQUEST_LENGTH;
        }
        negative_response(response, response_capacity, response_length,
                          BH_UDS_SID_READ_DTC_INFORMATION,
                          BH_UDS_NRC_INCORRECT_MESSAGE_LENGTH);
        return BH_OK;
    }
    if (request[1] != 0x02U) {
        if (diagnostic_error != NULL) {
            *diagnostic_error = BH_UDS_ERROR_UNSUPPORTED_SUB_FUNCTION;
        }
        negative_response(response, response_capacity, response_length,
                          BH_UDS_SID_READ_DTC_INFORMATION,
                          BH_UDS_NRC_SUB_FUNCTION_NOT_SUPPORTED);
        return BH_OK;
    }

    uint8_t status_mask = request[2];
    uint32_t used = 3U;
    if (response_capacity < used) {
        if (diagnostic_error != NULL) {
            *diagnostic_error = BH_UDS_ERROR_RESPONSE_BUFFER;
        }
        if (response_length != NULL) {
            *response_length = 0U;
        }
        return BH_ERR_OVERFLOW;
    }
    response[0] = BH_UDS_SID_READ_DTC_INFORMATION +
                  BH_UDS_POSITIVE_RESPONSE_OFFSET;
    response[1] = 0x02U;
    response[2] = 0x09U;

    for (uint16_t i = 0U; i < context->dtcs->count; i++) {
        bh_uds_dtc_t dtc = context->dtcs->entries[i];
        if ((dtc.status & status_mask) == 0U) {
            continue;
        }
        if (used + 4U > response_capacity) {
            if (diagnostic_error != NULL) {
                *diagnostic_error = BH_UDS_ERROR_RESPONSE_BUFFER;
            }
            if (response_length != NULL) {
                *response_length = 0U;
            }
            return BH_ERR_OVERFLOW;
        }
        response[used++] = (uint8_t)(dtc.dtc_identifier >> 16U);
        response[used++] = (uint8_t)(dtc.dtc_identifier >> 8U);
        response[used++] = (uint8_t)dtc.dtc_identifier;
        response[used++] = dtc.status;
    }

    if (response_length != NULL) {
        *response_length = used;
    }
    if (diagnostic_error != NULL) {
        *diagnostic_error = BH_UDS_ERROR_NONE;
    }
    return BH_OK;
}

bh_status_t bh_uds_dispatch(bh_uds_context_t *context,
                             const uint8_t *request,
                             uint32_t request_length,
                             uint8_t *response,
                             uint32_t response_capacity,
                             uint32_t *response_length,
                             bh_uds_error_t *diagnostic_error)
{
    if (context == NULL || request == NULL || response == NULL ||
        response_length == NULL || response_capacity == 0U) {
        if (diagnostic_error != NULL) {
            *diagnostic_error = BH_UDS_ERROR_INVALID_ARGUMENT;
        }
        return BH_ERR_INVALID_ARGUMENT;
    }
    *response_length = 0U;
    if (diagnostic_error != NULL) {
        *diagnostic_error = BH_UDS_ERROR_NONE;
    }
    if (request_length == 0U) {
        *diagnostic_error = BH_UDS_ERROR_REQUEST_LENGTH;
        negative_response(response, response_capacity, response_length,
                          0U, BH_UDS_NRC_INCORRECT_MESSAGE_LENGTH);
        return BH_OK;
    }

    if (request[0] == BH_UDS_SID_READ_DATA_BY_IDENTIFIER) {
        return dispatch_read_data(context, request, request_length,
                                  response, response_capacity,
                                  response_length, diagnostic_error);
    }
    if (request[0] == BH_UDS_SID_READ_DTC_INFORMATION) {
        return dispatch_read_dtc(context, request, request_length,
                                 response, response_capacity,
                                 response_length, diagnostic_error);
    }

    if (diagnostic_error != NULL) {
        *diagnostic_error = BH_UDS_ERROR_UNSUPPORTED_SERVICE;
    }
    negative_response(response, response_capacity, response_length,
                      request[0], BH_UDS_NRC_SERVICE_NOT_SUPPORTED);
    return BH_OK;
}
