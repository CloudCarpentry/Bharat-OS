// SPDX-License-Identifier: MIT
#include "hid_keyboard.h"

static void zero_mem(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static bool usage_in_set(const uint32_t *set, uint8_t count, uint32_t usage)
{
    for (uint8_t i = 0u; i < count; i++) {
        if (set[i] == usage) {
            return true;
        }
    }
    return false;
}

static hid_status_t add_usage(uint32_t *set, uint8_t *count, uint32_t usage)
{
    if (usage_in_set(set, *count, usage)) {
        return HID_OK;
    }
    if (*count >= HID_MAX_HELD_KEYS) {
        return HID_ERR_LIMIT;
    }
    set[(*count)++] = usage;
    return HID_OK;
}

static hid_status_t extract_value(const hid_field_t *f, uint16_t instance,
                                  const uint8_t *payload, size_t payload_len,
                                  int32_t *out_value)
{
    size_t offset = (size_t)f->bit_offset + (size_t)instance * f->size_bits;
    if (hid_field_is_signed(f)) {
        int32_t v = 0;
        hid_bit_status_t bs = hid_bits_extract_signed(payload, payload_len,
                                                      offset, f->size_bits, &v);
        if (bs != HID_BIT_OK) {
            return HID_ERR_REPORT_LENGTH;
        }
        *out_value = v;
        return HID_OK;
    }
    uint32_t v = 0u;
    hid_bit_status_t bs = hid_bits_extract(payload, payload_len, offset,
                                           f->size_bits, &v);
    if (bs != HID_BIT_OK) {
        return HID_ERR_REPORT_LENGTH;
    }
    *out_value = (int32_t)v;
    return HID_OK;
}

static bool is_keyboard_error_usage(uint16_t usage)
{
    return usage == HID_USAGE_KEY_ERROR_ROLLOVER ||
           usage == HID_USAGE_KEY_POST_FAIL ||
           usage == HID_USAGE_KEY_ERROR_UNDEFINED;
}

static hid_status_t commit_key_set(hid_keyboard_state_t *state,
                                   const uint32_t *new_set, uint8_t new_count,
                                   uint8_t error_usage,
                                   hid_event_t *events, size_t capacity,
                                   size_t *out_count)
{
    if (error_usage != 0u) {
        new_count = 0u;
    }
    size_t releases = 0u;
    size_t presses = 0u;
    for (uint8_t i = 0u; i < state->held_count; i++) {
        if (!usage_in_set(new_set, new_count, state->held[i])) {
            releases++;
        }
    }
    for (uint8_t i = 0u; i < new_count; i++) {
        if (!usage_in_set(state->held, state->held_count, new_set[i])) {
            presses++;
        }
    }
    size_t total = releases + presses;
    if (out_count) {
        *out_count = total;
    }
    if (total > capacity) {
        return HID_ERR_NO_SPACE;
    }

    size_t idx = 0u;
    for (uint8_t i = 0u; i < state->held_count; i++) {
        uint32_t usage = state->held[i];
        if (usage_in_set(new_set, new_count, usage)) {
            continue;
        }
        hid_event_t *ev = &events[idx++];
        zero_mem(ev, sizeof(*ev));
        ev->type = HID_EVENT_KEY_UP;
        ev->usage_page = hid_usage_page(usage);
        ev->usage = hid_usage_id(usage);
        ev->value = 0;
    }
    for (uint8_t i = 0u; i < new_count; i++) {
        uint32_t usage = new_set[i];
        if (usage_in_set(state->held, state->held_count, usage)) {
            continue;
        }
        hid_event_t *ev = &events[idx++];
        zero_mem(ev, sizeof(*ev));
        ev->type = HID_EVENT_KEY_DOWN;
        ev->usage_page = hid_usage_page(usage);
        ev->usage = hid_usage_id(usage);
        ev->value = 1;
    }

    state->held_count = new_count;
    for (uint8_t i = 0u; i < new_count; i++) {
        state->held[i] = new_set[i];
    }
    state->error_usage = error_usage;
    if (out_count) {
        *out_count = idx;
    }
    return HID_OK;
}

void hid_keyboard_state_init(hid_keyboard_state_t *state)
{
    if (!state) {
        return;
    }
    zero_mem(state, sizeof(*state));
    state->initialized = true;
}

void hid_keyboard_state_reset(hid_keyboard_state_t *state)
{
    if (!state) {
        return;
    }
    zero_mem(state, sizeof(*state));
    state->initialized = true;
}

hid_status_t hid_keyboard_release_all(hid_keyboard_state_t *state,
                                      hid_event_t *events, size_t capacity,
                                      size_t *out_count)
{
    if (!state || !events) {
        return HID_ERR_INVALID_ARG;
    }
    if (!state->initialized) {
        hid_keyboard_state_init(state);
    }
    if ((size_t)state->held_count > capacity) {
        if (out_count) {
            *out_count = state->held_count;
        }
        return HID_ERR_NO_SPACE;
    }
    for (uint8_t i = 0u; i < state->held_count; i++) {
        uint32_t usage = state->held[i];
        hid_event_t *ev = &events[i];
        zero_mem(ev, sizeof(*ev));
        ev->type = HID_EVENT_KEY_UP;
        ev->usage_page = hid_usage_page(usage);
        ev->usage = hid_usage_id(usage);
        ev->value = 0;
    }
    size_t count = state->held_count;
    state->held_count = 0u;
    state->error_usage = 0u;
    if (out_count) {
        *out_count = count;
    }
    return HID_OK;
}

hid_status_t hid_keyboard_decode_boot(hid_keyboard_state_t *state,
                                      const uint8_t *report, size_t report_len,
                                      hid_event_t *events, size_t capacity,
                                      size_t *out_count)
{
    if (!state || !report || !events) {
        return HID_ERR_INVALID_ARG;
    }
    if (report_len < 8u) {
        return HID_ERR_TRUNCATED;
    }
    if (report_len > 8u) {
        return HID_ERR_REPORT_LENGTH;
    }
    if (!state->initialized) {
        hid_keyboard_state_init(state);
    }
    state->boot_mode = true;

    uint32_t new_set[HID_MAX_HELD_KEYS];
    zero_mem(new_set, sizeof(new_set));
    uint8_t new_count = 0u;
    uint8_t error = 0u;

    for (uint8_t bit = 0u; bit < 8u; bit++) {
        if ((report[0] & (uint8_t)(1u << bit)) != 0u) {
            uint32_t usage = hid_usage_make(HID_USAGE_PAGE_KEYBOARD,
                                            (uint16_t)(HID_USAGE_KEY_LEFT_CTRL + bit));
            hid_status_t st = add_usage(new_set, &new_count, usage);
            if (st != HID_OK) {
                return st;
            }
        }
    }
    for (uint8_t i = 0u; i < 6u; i++) {
        uint8_t key = report[2u + i];
        if (key == 0u) {
            continue;
        }
        if (is_keyboard_error_usage(key)) {
            error = key;
            break;
        }
        uint32_t usage = hid_usage_make(HID_USAGE_PAGE_KEYBOARD, key);
        hid_status_t st = add_usage(new_set, &new_count, usage);
        if (st != HID_OK) {
            return st;
        }
    }
    return commit_key_set(state, new_set, new_count, error,
                          events, capacity, out_count);
}

hid_status_t hid_keyboard_decode_report(hid_keyboard_state_t *state,
                                        const hid_report_desc_t *desc,
                                        const uint8_t *report, size_t report_len,
                                        hid_event_t *events, size_t capacity,
                                        size_t *out_count)
{
    if (!state || !desc || !report || !events) {
        return HID_ERR_INVALID_ARG;
    }
    if (!state->initialized) {
        hid_keyboard_state_init(state);
    }
    uint8_t report_id = 0u;
    const uint8_t *payload = NULL;
    size_t payload_len = 0u;
    uint16_t bits = 0u;
    hid_status_t st = hid_report_payload_info(desc, HID_FIELD_INPUT, report,
                                              report_len, &report_id, &payload,
                                              &payload_len, &bits);
    if (st != HID_OK) {
        return st;
    }
    (void)bits;
    state->boot_mode = false;

    uint32_t new_set[HID_MAX_HELD_KEYS];
    zero_mem(new_set, sizeof(new_set));
    uint8_t new_count = 0u;
    uint8_t error = 0u;

    for (uint8_t fi = 0u; fi < desc->field_count; fi++) {
        const hid_field_t *f = &desc->fields[fi];
        if (f->kind != (uint8_t)HID_FIELD_INPUT ||
            f->report_id != report_id ||
            (f->flags & HID_FIELD_FLAG_CONSTANT) != 0u) {
            continue;
        }
        bool is_array = (f->flags & HID_FIELD_FLAG_VARIABLE) == 0u;
        for (uint16_t inst = 0u; inst < f->count; inst++) {
            int32_t value = 0;
            st = extract_value(f, inst, payload, payload_len, &value);
            if (st != HID_OK) {
                return st;
            }
            if (is_array) {
                if (value == f->logical_min) {
                    continue;
                }
                if (value < f->logical_min) {
                    return HID_ERR_INVALID_USAGE;
                }
                uint32_t full = 0u;
                if (f->has_usage_range) {
                    uint64_t mapped = (uint64_t)f->usage_min +
                                      (uint64_t)(value - f->logical_min);
                    if (mapped > (uint64_t)f->usage_max) {
                        return HID_ERR_INVALID_USAGE;
                    }
                    full = (uint32_t)mapped;
                } else if (f->usage_count > 0u) {
                    uint32_t idx = (uint32_t)(value - f->logical_min);
                    if (idx >= (uint32_t)f->usage_count) {
                        return HID_ERR_INVALID_USAGE;
                    }
                    full = f->usages[idx];
                } else {
                    continue;
                }
                if (hid_usage_page(full) != HID_USAGE_PAGE_KEYBOARD) {
                    continue;
                }
                uint16_t usage = hid_usage_id(full);
                if (is_keyboard_error_usage(usage)) {
                    if (usage == HID_USAGE_KEY_ERROR_ROLLOVER ||
                        usage == HID_USAGE_KEY_POST_FAIL) {
                        error = (uint8_t)usage;
                        break;
                    }
                    continue;
                }
                st = add_usage(new_set, &new_count, full);
                if (st != HID_OK) {
                    return st;
                }
            } else {
                uint32_t full = 0u;
                if (!hid_field_usage_at(f, inst, &full)) {
                    continue;
                }
                if (hid_usage_page(full) != HID_USAGE_PAGE_KEYBOARD) {
                    continue;
                }
                uint16_t usage = hid_usage_id(full);
                if (is_keyboard_error_usage(usage)) {
                    if (value != 0) {
                        error = (uint8_t)usage;
                    }
                    continue;
                }
                if (value == 0) {
                    continue;
                }
                st = add_usage(new_set, &new_count, full);
                if (st != HID_OK) {
                    return st;
                }
            }
        }
        if (error != 0u) {
            break;
        }
    }
    return commit_key_set(state, new_set, new_count, error,
                          events, capacity, out_count);
}
