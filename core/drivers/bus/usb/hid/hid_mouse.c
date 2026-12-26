// SPDX-License-Identifier: MIT
#include "hid_mouse.h"

static void zero_mem(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static size_t popcount_mask(uint32_t v)
{
    size_t count = 0u;
    for (uint8_t bit = 0u; bit < 32u; bit++) {
        if ((v & ((uint32_t)1u << bit)) != 0u) {
            count++;
        }
    }
    return count;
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

static bool mouse_axis_is_event(uint16_t usage, uint16_t flags, int32_t value)
{
    if (usage == HID_USAGE_GD_WHEEL) {
        return value != 0;
    }
    if (usage == HID_USAGE_GD_X || usage == HID_USAGE_GD_Y) {
        if ((flags & HID_FIELD_FLAG_RELATIVE) != 0u) {
            return value != 0;
        }
        return true;
    }
    return false;
}

void hid_mouse_state_init(hid_mouse_state_t *state)
{
    if (!state) {
        return;
    }
    zero_mem(state, sizeof(*state));
    state->initialized = true;
}

void hid_mouse_state_reset(hid_mouse_state_t *state)
{
    if (!state) {
        return;
    }
    zero_mem(state, sizeof(*state));
    state->initialized = true;
}

hid_status_t hid_mouse_release_all(hid_mouse_state_t *state,
                                   hid_event_t *events, size_t capacity,
                                   size_t *out_count)
{
    if (!state || !events) {
        return HID_ERR_INVALID_ARG;
    }
    if (!state->initialized) {
        hid_mouse_state_init(state);
    }
    size_t needed = popcount_mask(state->button_mask);
    if (out_count) {
        *out_count = needed;
    }
    if (needed > capacity) {
        return HID_ERR_NO_SPACE;
    }
    size_t idx = 0u;
    for (uint8_t bit = 0u; bit < 32u; bit++) {
        uint32_t mask = (uint32_t)1u << bit;
        if ((state->button_mask & mask) == 0u) {
            continue;
        }
        hid_event_t *ev = &events[idx++];
        zero_mem(ev, sizeof(*ev));
        ev->type = HID_EVENT_BUTTON_UP;
        ev->usage_page = HID_USAGE_PAGE_BUTTON;
        ev->usage = (uint16_t)(bit + 1u);
        ev->value = 0;
    }
    state->button_mask = 0u;
    if (out_count) {
        *out_count = idx;
    }
    return HID_OK;
}

hid_status_t hid_mouse_decode_boot(hid_mouse_state_t *state,
                                   const uint8_t *report, size_t report_len,
                                   hid_event_t *events, size_t capacity,
                                   size_t *out_count)
{
    if (!state || !report || !events) {
        return HID_ERR_INVALID_ARG;
    }
    if (report_len < 3u) {
        return HID_ERR_TRUNCATED;
    }
    if (report_len > 3u) {
        return HID_ERR_REPORT_LENGTH;
    }
    if (!state->initialized) {
        hid_mouse_state_init(state);
    }
    state->boot_mode = true;

    /* Boot mouse: 3 buttons in bits 0..2, signed relative X and Y bytes. */
    uint32_t new_mask = (uint32_t)(report[0] & 0x07u);
    int32_t dx = (int8_t)report[1];
    int32_t dy = (int8_t)report[2];

    size_t button_changes = popcount_mask(state->button_mask ^ new_mask);
    size_t total = button_changes + (dx != 0 ? 1u : 0u) + (dy != 0 ? 1u : 0u);
    if (out_count) {
        *out_count = total;
    }
    if (total > capacity) {
        return HID_ERR_NO_SPACE;
    }
    size_t idx = 0u;
    for (uint8_t bit = 0u; bit < 32u; bit++) {
        uint32_t mask = (uint32_t)1u << bit;
        bool was = (state->button_mask & mask) != 0u;
        bool now = (new_mask & mask) != 0u;
        if (was == now) {
            continue;
        }
        hid_event_t *ev = &events[idx++];
        zero_mem(ev, sizeof(*ev));
        ev->type = now ? HID_EVENT_BUTTON_DOWN : HID_EVENT_BUTTON_UP;
        ev->usage_page = HID_USAGE_PAGE_BUTTON;
        ev->usage = (uint16_t)(bit + 1u);
        ev->value = now ? 1 : 0;
    }
    if (dx != 0) {
        hid_event_t *ev = &events[idx++];
        zero_mem(ev, sizeof(*ev));
        ev->type = HID_EVENT_REL_MOTION;
        ev->usage_page = HID_USAGE_PAGE_GENERIC_DESKTOP;
        ev->usage = HID_USAGE_GD_X;
        ev->value = dx;
    }
    if (dy != 0) {
        hid_event_t *ev = &events[idx++];
        zero_mem(ev, sizeof(*ev));
        ev->type = HID_EVENT_REL_MOTION;
        ev->usage_page = HID_USAGE_PAGE_GENERIC_DESKTOP;
        ev->usage = HID_USAGE_GD_Y;
        ev->value = dy;
    }
    state->button_mask = new_mask;
    if (out_count) {
        *out_count = idx;
    }
    return HID_OK;
}

static hid_status_t mouse_collect(const hid_report_desc_t *desc, uint8_t report_id,
                                  const uint8_t *payload, size_t payload_len,
                                  uint32_t *out_mask, size_t *out_axis_events)
{
    uint32_t mask = 0u;
    size_t axis_events = 0u;
    for (uint8_t fi = 0u; fi < desc->field_count; fi++) {
        const hid_field_t *f = &desc->fields[fi];
        if (f->kind != (uint8_t)HID_FIELD_INPUT ||
            f->report_id != report_id ||
            (f->flags & HID_FIELD_FLAG_CONSTANT) != 0u ||
            (f->flags & HID_FIELD_FLAG_VARIABLE) == 0u) {
            continue;
        }
        for (uint16_t inst = 0u; inst < f->count; inst++) {
            int32_t value = 0;
            hid_status_t st = extract_value(f, inst, payload, payload_len, &value);
            if (st != HID_OK) {
                return st;
            }
            uint32_t full = 0u;
            if (!hid_field_usage_at(f, inst, &full)) {
                continue;
            }
            uint16_t page = hid_usage_page(full);
            uint16_t usage = hid_usage_id(full);
            if (page == HID_USAGE_PAGE_BUTTON) {
                if (usage >= 1u && usage <= HID_MOUSE_MAX_BUTTONS && value != 0) {
                    mask |= (uint32_t)1u << (usage - 1u);
                }
            } else if (page == HID_USAGE_PAGE_GENERIC_DESKTOP) {
                if (mouse_axis_is_event(usage, f->flags, value)) {
                    axis_events++;
                }
            }
        }
    }
    *out_mask = mask;
    *out_axis_events = axis_events;
    return HID_OK;
}

hid_status_t hid_mouse_decode_report(hid_mouse_state_t *state,
                                     const hid_report_desc_t *desc,
                                     const uint8_t *report, size_t report_len,
                                     hid_event_t *events, size_t capacity,
                                     size_t *out_count)
{
    if (!state || !desc || !report || !events) {
        return HID_ERR_INVALID_ARG;
    }
    if (!state->initialized) {
        hid_mouse_state_init(state);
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

    uint32_t new_mask = 0u;
    size_t axis_events = 0u;
    st = mouse_collect(desc, report_id, payload, payload_len, &new_mask, &axis_events);
    if (st != HID_OK) {
        return st;
    }
    size_t total = popcount_mask(state->button_mask ^ new_mask) + axis_events;
    if (out_count) {
        *out_count = total;
    }
    if (total > capacity) {
        return HID_ERR_NO_SPACE;
    }

    size_t idx = 0u;
    for (uint8_t bit = 0u; bit < 32u; bit++) {
        uint32_t mask = (uint32_t)1u << bit;
        bool was = (state->button_mask & mask) != 0u;
        bool now = (new_mask & mask) != 0u;
        if (was == now) {
            continue;
        }
        hid_event_t *ev = &events[idx++];
        zero_mem(ev, sizeof(*ev));
        ev->type = now ? HID_EVENT_BUTTON_DOWN : HID_EVENT_BUTTON_UP;
        ev->usage_page = HID_USAGE_PAGE_BUTTON;
        ev->usage = (uint16_t)(bit + 1u);
        ev->value = now ? 1 : 0;
        ev->report_id = report_id;
    }
    for (uint8_t fi = 0u; fi < desc->field_count; fi++) {
        const hid_field_t *f = &desc->fields[fi];
        if (f->kind != (uint8_t)HID_FIELD_INPUT ||
            f->report_id != report_id ||
            (f->flags & HID_FIELD_FLAG_CONSTANT) != 0u ||
            (f->flags & HID_FIELD_FLAG_VARIABLE) == 0u) {
            continue;
        }
        for (uint16_t inst = 0u; inst < f->count; inst++) {
            int32_t value = 0;
            st = extract_value(f, inst, payload, payload_len, &value);
            if (st != HID_OK) {
                return st;
            }
            uint32_t full = 0u;
            if (!hid_field_usage_at(f, inst, &full)) {
                continue;
            }
            if (hid_usage_page(full) != HID_USAGE_PAGE_GENERIC_DESKTOP) {
                continue;
            }
            uint16_t usage = hid_usage_id(full);
            if (!mouse_axis_is_event(usage, f->flags, value)) {
                continue;
            }
            hid_event_t *ev = &events[idx++];
            zero_mem(ev, sizeof(*ev));
            ev->usage_page = HID_USAGE_PAGE_GENERIC_DESKTOP;
            ev->usage = usage;
            ev->value = value;
            ev->report_id = report_id;
            if (usage == HID_USAGE_GD_WHEEL) {
                ev->type = HID_EVENT_WHEEL;
            } else if ((f->flags & HID_FIELD_FLAG_RELATIVE) != 0u) {
                ev->type = HID_EVENT_REL_MOTION;
            } else {
                ev->type = HID_EVENT_ABS_AXIS;
            }
        }
    }
    if (idx != total) {
        return HID_ERR_BAD_STATE;
    }
    state->button_mask = new_mask;
    if (out_count) {
        *out_count = idx;
    }
    return HID_OK;
}
