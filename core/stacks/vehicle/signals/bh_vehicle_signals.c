#include <bharat/vehicle/bh_vehicle_signals.h>

#include <stddef.h>

static void bytes_zero(void *destination, uint32_t length)
{
    uint8_t *out = (uint8_t *)destination;
    for (uint32_t i = 0U; i < length; i++) {
        out[i] = 0U;
    }
}

static bool multiply_i64(int64_t left, int64_t right, int64_t *result)
{
    if (left == 0 || right == 0) {
        *result = 0;
        return true;
    }
    if ((left == INT64_MIN && right == -1) ||
        (right == INT64_MIN && left == -1)) {
        return false;
    }
    if (left > 0) {
        if ((right > 0 && left > INT64_MAX / right) ||
            (right < 0 && right < INT64_MIN / left)) {
            return false;
        }
    } else {
        if ((right > 0 && left < INT64_MIN / right) ||
            (right < 0 && left < INT64_MAX / right)) {
            return false;
        }
    }
    *result = left * right;
    return true;
}

static bool add_i64(int64_t left, int64_t right, int64_t *result)
{
    if ((right > 0 && left > INT64_MAX - right) ||
        (right < 0 && left < INT64_MIN - right)) {
        return false;
    }
    *result = left + right;
    return true;
}

static bool valid_identifier(uint32_t id, bool is_extended)
{
    return id <= (is_extended ? 0x1FFFFFFFU : 0x7FFU);
}

static bool definition_valid(const bh_vehicle_signal_definition_t *definition)
{
    if (definition == NULL || definition->bit_length == 0U ||
        definition->bit_length > 64U ||
        definition->scale_denominator == 0U ||
        definition->minimum_value_numerator >
            definition->maximum_value_numerator ||
        !valid_identifier(definition->can_id, definition->can_id_extended)) {
        return false;
    }
    if (definition->byte_order == BH_VEHICLE_SIGNAL_LITTLE_ENDIAN) {
        return (uint16_t)definition->start_bit +
                   (uint16_t)definition->bit_length <= 64U;
    }
    if (definition->byte_order != BH_VEHICLE_SIGNAL_MOTOROLA_MSB_FIRST ||
        definition->start_bit >= 64U) {
        return false;
    }

    uint16_t position = definition->start_bit;
    for (uint8_t bit = 1U; bit < definition->bit_length; bit++) {
        if ((position % 8U) == 0U) {
            position = (uint16_t)(position + 15U);
        } else {
            position--;
        }
        if (position >= 64U) {
            return false;
        }
    }
    return true;
}

const bh_vehicle_signal_definition_t *bh_vehicle_signal_find(
    const bh_vehicle_signal_catalogue_t *catalogue,
    uint16_t signal_id)
{
    if (catalogue == NULL || catalogue->definitions == NULL ||
        catalogue->count > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS) {
        return NULL;
    }
    for (uint16_t i = 0U; i < catalogue->count; i++) {
        if (catalogue->definitions[i].signal_id == signal_id) {
            return &catalogue->definitions[i];
        }
    }
    return NULL;
}

bh_status_t bh_vehicle_signal_catalogue_init(
    bh_vehicle_signal_catalogue_t *catalogue,
    const bh_vehicle_signal_definition_t *definitions,
    uint16_t count)
{
    if (catalogue == NULL || definitions == NULL || count == 0U ||
        count > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    for (uint16_t i = 0U; i < count; i++) {
        if (!definition_valid(&definitions[i])) {
            return BH_ERR_INVALID_ARGUMENT;
        }
        for (uint16_t j = 0U; j < i; j++) {
            if (definitions[i].signal_id == definitions[j].signal_id) {
                return BH_ERR_INVALID_ARGUMENT;
            }
        }
    }

    catalogue->definitions = definitions;
    catalogue->count = count;
    return BH_OK;
}

bh_status_t bh_vehicle_signal_store_init(
    bh_vehicle_signal_store_t *store,
    const bh_vehicle_signal_catalogue_t *catalogue,
    bh_vehicle_signal_sample_t *samples,
    uint16_t capacity)
{
    if (store == NULL || catalogue == NULL || samples == NULL ||
        catalogue->definitions == NULL ||
        catalogue->count > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS ||
        capacity < catalogue->count ||
        capacity > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    bytes_zero(samples, (uint32_t)capacity * (uint32_t)sizeof(*samples));
    for (uint16_t i = 0U; i < catalogue->count; i++) {
        samples[i].signal_id = catalogue->definitions[i].signal_id;
        samples[i].validity = BH_VEHICLE_SIGNAL_NEVER_RECEIVED;
    }
    store->samples = samples;
    store->count = catalogue->count;
    store->capacity = capacity;
    return BH_OK;
}

static uint64_t extract_raw(const bh_vehicle_signal_definition_t *definition,
                            const uint8_t *data)
{
    uint64_t raw = 0U;
    if (definition->byte_order == BH_VEHICLE_SIGNAL_LITTLE_ENDIAN) {
        for (uint8_t bit = 0U; bit < definition->bit_length; bit++) {
            uint16_t position = (uint16_t)definition->start_bit + bit;
            uint64_t value =
                (uint64_t)((data[position / 8U] >> (position % 8U)) & 1U);
            raw |= value << bit;
        }
    } else {
        uint16_t position = definition->start_bit;
        for (uint8_t bit = 0U; bit < definition->bit_length; bit++) {
            uint8_t within_byte = (uint8_t)(position % 8U);
            uint64_t value =
                (uint64_t)((data[position / 8U] >> within_byte) & 1U);
            raw = (raw << 1U) | value;
            if (bit + 1U < definition->bit_length) {
                position = (within_byte == 0U)
                    ? (uint16_t)(position + 15U)
                    : (uint16_t)(position - 1U);
            }
        }
    }
    return raw;
}

static bool signed_raw_value(uint64_t raw,
                             uint8_t bit_length,
                             bool is_signed,
                             int64_t *value)
{
    if (!is_signed) {
        if (raw > (uint64_t)INT64_MAX) {
            return false;
        }
        *value = (int64_t)raw;
        return true;
    }
    uint64_t sign_bit = (uint64_t)1U << (bit_length - 1U);
    if ((raw & sign_bit) == 0U) {
        *value = (int64_t)raw;
        return true;
    }
    if (bit_length < 64U) {
        raw |= ~(((uint64_t)1U << bit_length) - 1U);
    }
    *value = -1 - (int64_t)(~raw);
    return true;
}

static bool scale_value(const bh_vehicle_signal_definition_t *definition,
                        uint64_t raw,
                        int64_t *value_numerator)
{
    int64_t signed_raw;
    int64_t scaled;
    int64_t offset;
    if (!signed_raw_value(raw, definition->bit_length,
                         definition->is_signed, &signed_raw) ||
        !multiply_i64(signed_raw, definition->scale_numerator, &scaled) ||
        !multiply_i64(definition->physical_offset,
                      (int64_t)definition->scale_denominator, &offset) ||
        !add_i64(scaled, offset, value_numerator)) {
        return false;
    }
    return true;
}

static bool frame_matches(const bh_vehicle_signal_definition_t *definition,
                          const can_frame_t *frame)
{
    return definition->source_bus_id == frame->controller_id &&
           definition->can_id == frame->id &&
           definition->can_id_extended == frame->is_extended;
}

static bool frame_well_formed(const can_frame_t *frame)
{
    if (frame->kind != CAN_FRAME_DATA || frame->is_fd ||
        frame->dlc == 0U || frame->dlc > 8U ||
        frame->data_len != frame->dlc) {
        return false;
    }
    return valid_identifier(frame->id, frame->is_extended);
}

static bool definition_fits_frame(
    const bh_vehicle_signal_definition_t *definition,
    uint8_t data_length)
{
    uint16_t highest_bit;
    if (definition->byte_order == BH_VEHICLE_SIGNAL_LITTLE_ENDIAN) {
        highest_bit = (uint16_t)definition->start_bit +
                      (uint16_t)definition->bit_length - 1U;
    } else {
        uint16_t position = definition->start_bit;
        for (uint8_t bit = 1U; bit < definition->bit_length; bit++) {
            if ((position % 8U) == 0U) {
                position = (uint16_t)(position + 15U);
            } else {
                position--;
            }
        }
        highest_bit = position;
        if (definition->start_bit > highest_bit) {
            highest_bit = definition->start_bit;
        }
    }
    return highest_bit / 8U < data_length;
}

bh_status_t bh_vehicle_signal_decode_frame(
    const bh_vehicle_signal_catalogue_t *catalogue,
    bh_vehicle_signal_store_t *store,
    const can_frame_t *frame,
    uint64_t now_us)
{
    if (catalogue == NULL || store == NULL || frame == NULL ||
        catalogue->definitions == NULL || store->samples == NULL ||
        catalogue->count > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS ||
        store->count < catalogue->count ||
        store->count > store->capacity ||
        store->capacity > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    for (uint16_t i = 0U; i < catalogue->count; i++) {
        if (store->samples[i].signal_id !=
            catalogue->definitions[i].signal_id) {
            return BH_ERR_BAD_STATE;
        }
    }

    bool matched = false;
    bool frame_valid = frame_well_formed(frame);
    bh_status_t result = BH_OK;
    for (uint16_t i = 0U; i < catalogue->count; i++) {
        const bh_vehicle_signal_definition_t *definition =
            &catalogue->definitions[i];
        if (!frame_matches(definition, frame)) {
            continue;
        }
        matched = true;
        bh_vehicle_signal_sample_t *sample = &store->samples[i];
        bool valid = frame_valid &&
                     definition_fits_frame(definition, frame->data_len);
        if (!valid) {
            sample->validity = frame->is_fd
                ? BH_VEHICLE_SIGNAL_UNSUPPORTED
                : BH_VEHICLE_SIGNAL_MALFORMED;
            sample->timestamp_us = now_us;
            result = frame->is_fd ? BH_ERR_NOT_SUPPORTED
                                  : BH_ERR_INVALID_ARGUMENT;
            continue;
        }

        uint64_t raw = extract_raw(definition, frame->data);
        int64_t value_numerator;
        if (!scale_value(definition, raw, &value_numerator)) {
            sample->validity = BH_VEHICLE_SIGNAL_MALFORMED;
            sample->timestamp_us = now_us;
            result = BH_ERR_OVERFLOW;
            continue;
        }

        sample->timestamp_us = now_us;
        sample->value_denominator = definition->scale_denominator;
        if (value_numerator < definition->minimum_value_numerator ||
            value_numerator > definition->maximum_value_numerator) {
            sample->validity = BH_VEHICLE_SIGNAL_OUT_OF_RANGE;
            result = BH_ERR_INVALID_ARGUMENT;
            continue;
        }
        sample->value_numerator = value_numerator;
        sample->validity = BH_VEHICLE_SIGNAL_VALID;
    }
    if (!matched) {
        return BH_ERR_NOT_FOUND;
    }
    return result;
}

bh_status_t bh_vehicle_signal_store_get(
    const bh_vehicle_signal_catalogue_t *catalogue,
    bh_vehicle_signal_store_t *store,
    uint16_t signal_id,
    uint64_t now_us,
    const bh_vehicle_signal_sample_t **sample_out)
{
    if (catalogue == NULL || store == NULL || sample_out == NULL ||
        catalogue->definitions == NULL || store->samples == NULL) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (catalogue->count > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS ||
        store->count > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS ||
        store->count > store->capacity ||
        store->capacity > BH_VEHICLE_SIGNAL_MAX_DEFINITIONS) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    *sample_out = NULL;
    for (uint16_t i = 0U; i < catalogue->count; i++) {
        const bh_vehicle_signal_definition_t *definition =
            &catalogue->definitions[i];
        if (definition->signal_id != signal_id) {
            continue;
        }
        if (i >= store->count) {
            return BH_ERR_BAD_STATE;
        }
        bh_vehicle_signal_sample_t *sample = &store->samples[i];
        if (sample->signal_id != definition->signal_id) {
            return BH_ERR_BAD_STATE;
        }
        if (sample->validity == BH_VEHICLE_SIGNAL_VALID) {
            if (now_us < sample->timestamp_us) {
                sample->validity = BH_VEHICLE_SIGNAL_MALFORMED;
                return BH_ERR_INVALID_ARGUMENT;
            }
            if (now_us - sample->timestamp_us >
                definition->max_sample_age_us) {
                sample->validity = BH_VEHICLE_SIGNAL_STALE;
            }
        }
        *sample_out = sample;
        return sample->validity == BH_VEHICLE_SIGNAL_VALID
            ? BH_OK : BH_ERR_TRY_AGAIN;
    }
    return BH_ERR_NOT_FOUND;
}
