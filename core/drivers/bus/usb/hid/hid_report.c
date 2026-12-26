// SPDX-License-Identifier: MIT
#include "hid_report.h"

const char *hid_event_type_string(hid_event_type_t type)
{
    switch (type) {
    case HID_EVENT_NONE:
        return "NONE";
    case HID_EVENT_KEY_DOWN:
        return "KEY_DOWN";
    case HID_EVENT_KEY_UP:
        return "KEY_UP";
    case HID_EVENT_BUTTON_DOWN:
        return "BUTTON_DOWN";
    case HID_EVENT_BUTTON_UP:
        return "BUTTON_UP";
    case HID_EVENT_REL_MOTION:
        return "REL_MOTION";
    case HID_EVENT_ABS_AXIS:
        return "ABS_AXIS";
    case HID_EVENT_WHEEL:
        return "WHEEL";
    case HID_EVENT_CONSUMER:
        return "CONSUMER";
    }
    return "UNKNOWN";
}

typedef struct {
    uint32_t usage_page;
    int32_t logical_min;
    int32_t logical_max;
    int32_t physical_min;
    int32_t physical_max;
    uint32_t unit;
    int8_t unit_exponent;
    uint32_t report_size;
    uint32_t report_count;
    uint32_t report_id;
} hid_global_state_t;

typedef struct {
    uint32_t usages[HID_MAX_FIELD_USAGES];
    uint8_t usage_count;
    bool has_usage_min;
    bool has_usage_max;
    uint32_t usage_min;
    uint32_t usage_max;
} hid_local_state_t;

static void zero_bytes(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static int32_t item_data_signed(uint32_t raw, uint8_t bytes)
{
    if (bytes == 0u) {
        return 0;
    }
    if (bytes >= 4u) {
        return (int32_t)raw;
    }
    uint32_t bits = (uint32_t)bytes * 8u;
    uint32_t sign = (uint32_t)1u << (bits - 1u);
    if ((raw & sign) != 0u) {
        raw |= ~(((uint32_t)1u << bits) - 1u);
    }
    return (int32_t)raw;
}

static bool full_usage_from_item(hid_global_state_t *g, uint32_t raw, uint8_t bytes,
                                 uint32_t *out_usage)
{
    if (bytes == 4u) {
        *out_usage = raw;
        return true;
    }
    if (raw > 0xFFFFu) {
        return false;
    }
    *out_usage = hid_usage_make((uint16_t)g->usage_page, (uint16_t)raw);
    return true;
}

static void reset_local(hid_local_state_t *local)
{
    zero_bytes(local, sizeof(*local));
}

static hid_status_t find_report_id_index(const hid_report_desc_t *desc,
                                         uint8_t report_id, uint8_t *out_index)
{
    for (uint8_t i = 0u; i < desc->report_id_count; i++) {
        if (desc->report_ids[i].id == report_id) {
            if (out_index) {
                *out_index = i;
            }
            return HID_OK;
        }
    }
    return HID_ERR_BAD_REPORT_ID;
}

static hid_status_t register_report_id(hid_report_desc_t *desc, uint32_t raw)
{
    if (raw == 0u || raw > 255u) {
        return HID_ERR_BAD_REPORT_ID;
    }
    uint8_t id = (uint8_t)raw;
    for (uint8_t i = 0u; i < desc->report_id_count; i++) {
        if (desc->report_ids[i].id == id) {
            return HID_ERR_CONFLICT;
        }
    }
    if (desc->report_id_count >= HID_MAX_REPORT_IDS) {
        return HID_ERR_LIMIT;
    }
    uint8_t idx = desc->report_id_count;
    desc->report_ids[idx].id = id;
    desc->report_ids[idx].declared = true;
    desc->report_id_count++;
    desc->uses_report_ids = true;
    return HID_OK;
}

static hid_status_t add_field(hid_report_desc_t *desc, const hid_global_state_t *g,
                              const hid_local_state_t *local, uint8_t kind,
                              uint16_t flags, bool *has_id0_field)
{
    if (g->report_size == 0u || g->report_size > 32u) {
        return g->report_size == 0u ? HID_ERR_BAD_ITEM : HID_ERR_LIMIT;
    }
    if (g->report_count == 0u || g->report_count > 65535u) {
        return g->report_count == 0u ? HID_ERR_BAD_ITEM : HID_ERR_LIMIT;
    }
    if (g->logical_min > g->logical_max) {
        return HID_ERR_BAD_ITEM;
    }
    if ((flags & (uint16_t)~0x01FFu) != 0u) {
        return HID_ERR_BAD_ITEM;
    }
    if (local->has_usage_min != local->has_usage_max) {
        return HID_ERR_INVALID_USAGE;
    }
    if (local->has_usage_min && local->usage_min > local->usage_max) {
        return HID_ERR_INVALID_USAGE;
    }
    if (local->has_usage_min && local->usage_count > 0u) {
        return HID_ERR_CONFLICT;
    }
    if (desc->field_count >= HID_MAX_FIELDS) {
        return HID_ERR_LIMIT;
    }

    uint32_t total_bits = 0u;
    if (hid_mul_u32_checked(g->report_size, g->report_count, &total_bits) != HID_BIT_OK) {
        return HID_ERR_OVERFLOW;
    }

    uint8_t id_index = 0u;
    hid_status_t st = find_report_id_index(desc, (uint8_t)g->report_id, &id_index);
    if (st != HID_OK) {
        return st;
    }
    hid_report_id_info_t *info = &desc->report_ids[id_index];
    uint32_t current_bits = info->bit_length[kind];
    if (total_bits > HID_MAX_REPORT_BITS - current_bits) {
        return HID_ERR_LIMIT;
    }
    if (info->field_count[kind] >= 255u) {
        return HID_ERR_LIMIT;
    }

    hid_field_t *field = &desc->fields[desc->field_count];
    zero_bytes(field, sizeof(*field));
    field->kind = kind;
    field->report_id = (uint8_t)g->report_id;
    field->flags = flags;
    field->size_bits = (uint8_t)g->report_size;
    field->count = (uint16_t)g->report_count;
    field->bit_offset = (uint16_t)current_bits;
    field->logical_min = g->logical_min;
    field->logical_max = g->logical_max;
    field->physical_min = g->physical_min;
    field->physical_max = g->physical_max;
    field->unit = g->unit;
    field->unit_exponent = g->unit_exponent;
    field->usage_page = g->usage_page;
    if (local->has_usage_min) {
        field->has_usage_range = 1u;
        field->usage_min = local->usage_min;
        field->usage_max = local->usage_max;
    } else if (local->usage_count > 0u) {
        field->usage_count = local->usage_count;
        for (uint8_t i = 0u; i < local->usage_count; i++) {
            field->usages[i] = local->usages[i];
        }
    }
    info->bit_length[kind] = (uint16_t)(current_bits + total_bits);
    info->field_count[kind]++;
    desc->field_count++;
    if (g->report_id == 0u) {
        *has_id0_field = true;
    }
    return HID_OK;
}

hid_status_t hid_report_parse(const uint8_t *desc, size_t len,
                              hid_report_desc_t *out)
{
    if (!desc || !out) {
        return HID_ERR_INVALID_ARG;
    }
    if (len == 0u) {
        return HID_ERR_TRUNCATED;
    }
    if (len > (size_t)HID_MAX_REPORT_DESC_LEN) {
        return HID_ERR_LIMIT;
    }

    zero_bytes(out, sizeof(*out));
    out->report_ids[0].id = 0u;
    out->report_ids[0].declared = false;
    out->report_id_count = 1u;

    hid_global_state_t g;
    zero_bytes(&g, sizeof(g));
    hid_local_state_t local;
    reset_local(&local);
    hid_global_state_t stack[HID_MAX_GLOBAL_STACK];
    uint8_t stack_depth = 0u;
    uint8_t collection_depth = 0u;
    bool has_id0_field = false;

    size_t offset = 0u;
    while (offset < len) {
        uint8_t b = desc[offset++];
        if (b == 0xFEu) {
            /* Long item prefix: explicitly unsupported. */
            return HID_ERR_UNSUPPORTED;
        }
        uint8_t size_code = (uint8_t)(b & 0x03u);
        uint8_t type = (uint8_t)((b >> 2) & 0x03u);
        uint8_t tag = (uint8_t)((b >> 4) & 0x0Fu);
        uint8_t data_len = (size_code == 3u) ? 4u : size_code;
        if ((size_t)data_len > len - offset) {
            return HID_ERR_TRUNCATED;
        }
        uint32_t raw = 0u;
        for (uint8_t i = 0u; i < data_len; i++) {
            raw |= ((uint32_t)desc[offset + i] << ((uint32_t)i * 8u));
        }
        offset += (size_t)data_len;

        if (type == 0u) {
            /* Main items. */
            switch (tag) {
            case 0x8u:
            case 0x9u:
            case 0xBu: {
                uint8_t kind;
                if (tag == 0x8u) {
                    kind = (uint8_t)HID_FIELD_INPUT;
                } else if (tag == 0x9u) {
                    kind = (uint8_t)HID_FIELD_OUTPUT;
                } else {
                    kind = (uint8_t)HID_FIELD_FEATURE;
                }
                if ((raw & ~0x1FFu) != 0u) {
                    return HID_ERR_BAD_ITEM;
                }
                hid_status_t st = add_field(out, &g, &local, kind, (uint16_t)raw,
                                            &has_id0_field);
                if (st != HID_OK) {
                    return st;
                }
                reset_local(&local);
                break;
            }
            case 0xAu: {
                if (raw > 0xFFu) {
                    return HID_ERR_BAD_ITEM;
                }
                uint32_t usage = 0u;
                if (local.has_usage_min) {
                    usage = local.usage_min;
                } else if (local.usage_count > 0u) {
                    usage = local.usages[0];
                } else {
                    return HID_ERR_INVALID_USAGE;
                }
                if (collection_depth >= HID_MAX_COLLECTION_DEPTH) {
                    return HID_ERR_NESTING;
                }
                if (out->collection_count >= HID_MAX_COLLECTIONS) {
                    return HID_ERR_LIMIT;
                }
                collection_depth++;
                hid_collection_t *col = &out->collections[out->collection_count++];
                col->type = (uint8_t)raw;
                col->depth = collection_depth;
                col->usage_page = hid_usage_page(usage);
                col->usage = hid_usage_id(usage);
                if (collection_depth > out->max_collection_depth) {
                    out->max_collection_depth = collection_depth;
                }
                reset_local(&local);
                break;
            }
            case 0xCu:
                if (raw != 0u || data_len != 0u) {
                    return HID_ERR_BAD_ITEM;
                }
                if (collection_depth == 0u) {
                    return HID_ERR_COLLECTION_UNDERFLOW;
                }
                collection_depth--;
                reset_local(&local);
                break;
            default:
                return HID_ERR_UNSUPPORTED;
            }
        } else if (type == 1u) {
            /* Global items. */
            switch (tag) {
            case 0x0u: /* Usage Page */
                if (raw > 0xFFFFu) {
                    return HID_ERR_BAD_ITEM;
                }
                g.usage_page = raw;
                break;
            case 0x1u: /* Logical Minimum */
                g.logical_min = item_data_signed(raw, data_len);
                break;
            case 0x2u: /* Logical Maximum */
                g.logical_max = item_data_signed(raw, data_len);
                break;
            case 0x3u: /* Physical Minimum */
                g.physical_min = item_data_signed(raw, data_len);
                break;
            case 0x4u: /* Physical Maximum */
                g.physical_max = item_data_signed(raw, data_len);
                break;
            case 0x5u: /* Unit Exponent */
                if (raw > 0x0Fu) {
                    return HID_ERR_BAD_ITEM;
                }
                {
                    int8_t exp = (int8_t)(raw & 0x0Fu);
                    if (exp > 7) {
                        exp = (int8_t)(exp - 16);
                    }
                    g.unit_exponent = exp;
                }
                break;
            case 0x6u: /* Unit */
                g.unit = raw;
                break;
            case 0x7u: /* Report Size */
                if (raw == 0u) {
                    return HID_ERR_BAD_ITEM;
                }
                if (raw > 32u) {
                    return HID_ERR_LIMIT;
                }
                g.report_size = raw;
                break;
            case 0x8u: { /* Report ID */
                hid_status_t st = register_report_id(out, raw);
                if (st != HID_OK) {
                    return st;
                }
                g.report_id = raw;
                break;
            }
            case 0x9u: /* Report Count */
                if (raw == 0u) {
                    return HID_ERR_BAD_ITEM;
                }
                if (raw > 65535u) {
                    return HID_ERR_LIMIT;
                }
                g.report_count = raw;
                break;
            case 0xAu: /* PUSH */
                if (data_len != 0u) {
                    return HID_ERR_BAD_ITEM;
                }
                if (stack_depth >= HID_MAX_GLOBAL_STACK) {
                    return HID_ERR_GLOBAL_STACK;
                }
                stack[stack_depth++] = g;
                break;
            case 0xBu: /* POP */
                if (data_len != 0u || stack_depth == 0u) {
                    return HID_ERR_GLOBAL_STACK;
                }
                g = stack[--stack_depth];
                break;
            default:
                return HID_ERR_UNSUPPORTED;
            }
        } else if (type == 2u) {
            /* Local items. */
            switch (tag) {
            case 0x0u: { /* Usage */
                uint32_t usage = 0u;
                if (!full_usage_from_item(&g, raw, data_len, &usage)) {
                    return HID_ERR_BAD_ITEM;
                }
                if (local.usage_count >= HID_MAX_FIELD_USAGES) {
                    return HID_ERR_LIMIT;
                }
                local.usages[local.usage_count++] = usage;
                break;
            }
            case 0x1u: { /* Usage Minimum */
                uint32_t usage = 0u;
                if (!full_usage_from_item(&g, raw, data_len, &usage)) {
                    return HID_ERR_BAD_ITEM;
                }
                local.has_usage_min = true;
                local.usage_min = usage;
                if (local.has_usage_max && local.usage_min > local.usage_max) {
                    return HID_ERR_INVALID_USAGE;
                }
                break;
            }
            case 0x2u: { /* Usage Maximum */
                uint32_t usage = 0u;
                if (!full_usage_from_item(&g, raw, data_len, &usage)) {
                    return HID_ERR_BAD_ITEM;
                }
                local.has_usage_max = true;
                local.usage_max = usage;
                if (local.has_usage_min && local.usage_min > local.usage_max) {
                    return HID_ERR_INVALID_USAGE;
                }
                break;
            }
            default:
                return HID_ERR_UNSUPPORTED;
            }
        } else {
            return HID_ERR_UNSUPPORTED;
        }
    }

    if (collection_depth != 0u) {
        return HID_ERR_NESTING;
    }
    if (stack_depth != 0u) {
        return HID_ERR_GLOBAL_STACK;
    }
    if (out->field_count == 0u) {
        return HID_ERR_BAD_DESCRIPTOR;
    }
    if (out->uses_report_ids && has_id0_field) {
        return HID_ERR_CONFLICT;
    }
    return HID_OK;
}

bool hid_field_is_signed(const hid_field_t *field)
{
    return field && field->logical_min < 0;
}

bool hid_field_usage_at(const hid_field_t *field, uint16_t instance,
                        uint32_t *out_full_usage)
{
    if (!field || !out_full_usage) {
        return false;
    }
    if (field->has_usage_range) {
        if (field->usage_max < field->usage_min) {
            return false;
        }
        uint64_t u = (uint64_t)field->usage_min + (uint64_t)instance;
        if (u > (uint64_t)field->usage_max) {
            *out_full_usage = field->usage_max;
        } else {
            *out_full_usage = (uint32_t)u;
        }
        return true;
    }
    if (field->usage_count > 0u) {
        uint8_t idx = (instance < (uint16_t)field->usage_count)
                          ? (uint8_t)instance
                          : (uint8_t)(field->usage_count - 1u);
        *out_full_usage = field->usages[idx];
        return true;
    }
    return false;
}

hid_status_t hid_report_get_id_index(const hid_report_desc_t *desc,
                                     uint8_t report_id, uint8_t *out_index)
{
    if (!desc || !out_index) {
        return HID_ERR_INVALID_ARG;
    }
    return find_report_id_index(desc, report_id, out_index);
}

hid_status_t hid_report_layout(const hid_report_desc_t *desc,
                               hid_field_kind_t kind, uint8_t report_id,
                               uint16_t *out_bits, uint8_t *out_fields)
{
    if (!desc) {
        return HID_ERR_INVALID_ARG;
    }
    uint8_t idx = 0u;
    hid_status_t st = find_report_id_index(desc, report_id, &idx);
    if (st != HID_OK) {
        return st;
    }
    if (out_bits) {
        *out_bits = desc->report_ids[idx].bit_length[kind];
    }
    if (out_fields) {
        *out_fields = desc->report_ids[idx].field_count[kind];
    }
    return HID_OK;
}

hid_status_t hid_report_payload_info(const hid_report_desc_t *desc,
                                     hid_field_kind_t kind,
                                     const uint8_t *report, size_t report_len,
                                     uint8_t *out_report_id,
                                     const uint8_t **out_payload,
                                     size_t *out_payload_len,
                                     uint16_t *out_bits)
{
    if (!desc || !report || kind > HID_FIELD_FEATURE) {
        return HID_ERR_INVALID_ARG;
    }
    uint8_t report_id = 0u;
    const uint8_t *payload = report;
    size_t payload_len = report_len;
    if (desc->uses_report_ids) {
        if (report_len < 1u) {
            return HID_ERR_TRUNCATED;
        }
        report_id = report[0];
        payload = report + 1u;
        payload_len = report_len - 1u;
    }
    uint8_t idx = 0u;
    hid_status_t st = find_report_id_index(desc, report_id, &idx);
    if (st != HID_OK) {
        return st;
    }
    uint16_t bits = desc->report_ids[idx].bit_length[kind];
    uint16_t required_bytes = 0u;
    if (hid_bits_to_bytes(bits, &required_bytes) != HID_BIT_OK) {
        return HID_ERR_OVERFLOW;
    }
    if (payload_len < (size_t)required_bytes) {
        return HID_ERR_TRUNCATED;
    }
    if (payload_len > (size_t)required_bytes) {
        return HID_ERR_REPORT_LENGTH;
    }
    if (out_report_id) {
        *out_report_id = report_id;
    }
    if (out_payload) {
        *out_payload = payload;
    }
    if (out_payload_len) {
        *out_payload_len = payload_len;
    }
    if (out_bits) {
        *out_bits = bits;
    }
    return HID_OK;
}

static hid_status_t extract_field_instance(const hid_field_t *field,
                                           uint16_t instance,
                                           const uint8_t *payload,
                                           size_t payload_len,
                                           int32_t *out_value)
{
    if (!field || !payload || !out_value || instance >= field->count) {
        return HID_ERR_INVALID_ARG;
    }
    size_t offset = (size_t)field->bit_offset + (size_t)instance * field->size_bits;
    if (hid_field_is_signed(field)) {
        int32_t v = 0;
        hid_bit_status_t bs = hid_bits_extract_signed(payload, payload_len,
                                                      offset, field->size_bits, &v);
        if (bs != HID_BIT_OK) {
            return HID_ERR_REPORT_LENGTH;
        }
        *out_value = v;
        return HID_OK;
    }
    uint32_t v = 0u;
    hid_bit_status_t bs = hid_bits_extract(payload, payload_len, offset,
                                           field->size_bits, &v);
    if (bs != HID_BIT_OK) {
        return HID_ERR_REPORT_LENGTH;
    }
    *out_value = (int32_t)v;
    return HID_OK;
}

hid_status_t hid_report_decode_values(const hid_report_desc_t *desc,
                                      hid_field_kind_t kind,
                                      const uint8_t *report, size_t report_len,
                                      hid_decoded_value_t *values,
                                      size_t capacity, size_t *out_count)
{
    if (!desc || !report || kind > HID_FIELD_FEATURE) {
        return HID_ERR_INVALID_ARG;
    }
    uint8_t report_id = 0u;
    const uint8_t *payload = NULL;
    size_t payload_len = 0u;
    uint16_t bits = 0u;
    hid_status_t st = hid_report_payload_info(desc, kind, report, report_len,
                                              &report_id, &payload, &payload_len,
                                              &bits);
    if (st != HID_OK) {
        return st;
    }
    (void)bits;

    size_t total = 0u;
    for (uint8_t i = 0u; i < desc->field_count; i++) {
        const hid_field_t *f = &desc->fields[i];
        if (f->kind != (uint8_t)kind || f->report_id != report_id) {
            continue;
        }
        total += (size_t)f->count;
    }
    if (out_count) {
        *out_count = total;
    }
    if (total > capacity) {
        return HID_ERR_NO_SPACE;
    }
    if (total > 0u && !values) {
        return HID_ERR_INVALID_ARG;
    }

    size_t written = 0u;
    for (uint8_t i = 0u; i < desc->field_count; i++) {
        const hid_field_t *f = &desc->fields[i];
        if (f->kind != (uint8_t)kind || f->report_id != report_id) {
            continue;
        }
        bool is_array = (f->flags & HID_FIELD_FLAG_VARIABLE) == 0u;
        for (uint16_t inst = 0u; inst < f->count; inst++) {
            int32_t val = 0;
            st = extract_field_instance(f, inst, payload, payload_len, &val);
            if (st != HID_OK) {
                return st;
            }
            hid_decoded_value_t *dv = &values[written];
            zero_bytes(dv, sizeof(*dv));
            dv->field_index = i;
            dv->instance = inst;
            dv->kind = (uint8_t)kind;
            dv->report_id = report_id;
            dv->value = val;
            dv->is_signed = hid_field_is_signed(f);
            dv->is_array = is_array;
            dv->is_constant = (f->flags & HID_FIELD_FLAG_CONSTANT) != 0u;
            if (is_array) {
                if (f->has_usage_range && val >= f->logical_min) {
                    uint32_t delta = (uint32_t)(val - f->logical_min);
                    uint64_t mapped = (uint64_t)f->usage_min + (uint64_t)delta;
                    if (mapped <= (uint64_t)f->usage_max) {
                        uint32_t full = (uint32_t)mapped;
                        dv->usage_page = hid_usage_page(full);
                        dv->usage = hid_usage_id(full);
                    }
                }
            } else {
                uint32_t full = 0u;
                if (hid_field_usage_at(f, inst, &full)) {
                    dv->usage_page = hid_usage_page(full);
                    dv->usage = hid_usage_id(full);
                }
            }
            written++;
        }
    }
    if (out_count) {
        *out_count = written;
    }
    return HID_OK;
}

void hid_generic_state_init(hid_generic_state_t *state)
{
    if (!state) {
        return;
    }
    zero_bytes(state, sizeof(*state));
    state->initialized = true;
}

void hid_generic_state_reset(hid_generic_state_t *state)
{
    if (!state) {
        return;
    }
    zero_bytes(state, sizeof(*state));
    state->initialized = true;
}

static bool consumer_list_contains(const uint32_t *list, uint8_t count, uint32_t usage)
{
    for (uint8_t i = 0u; i < count; i++) {
        if (list[i] == usage) {
            return true;
        }
    }
    return false;
}

static hid_status_t consumer_list_add(uint32_t *list, uint8_t *count, uint32_t usage)
{
    if (consumer_list_contains(list, *count, usage)) {
        return HID_OK;
    }
    if (*count >= HID_MAX_HELD_CONSUMER_USAGES) {
        return HID_ERR_LIMIT;
    }
    list[(*count)++] = usage;
    return HID_OK;
}

static hid_status_t parse_generic_pass(const hid_report_desc_t *desc,
                                       uint8_t report_id,
                                       const uint8_t *payload, size_t payload_len,
                                       const hid_generic_state_t *state,
                                       uint32_t *new_button_mask,
                                       uint32_t *new_consumer,
                                       uint8_t *new_consumer_count,
                                       size_t *axis_event_count,
                                       bool emit,
                                       hid_event_t *events,
                                       size_t capacity,
                                       size_t *event_index)
{
    uint32_t buttons = 0u;
    uint8_t consumer_count = 0u;
    uint32_t consumer[HID_MAX_HELD_CONSUMER_USAGES];
    zero_bytes(consumer, sizeof(consumer));
    for (uint8_t i = 0u; i < desc->field_count; i++) {
        const hid_field_t *f = &desc->fields[i];
        if (f->kind != (uint8_t)HID_FIELD_INPUT || f->report_id != report_id) {
            continue;
        }
        if ((f->flags & HID_FIELD_FLAG_CONSTANT) != 0u) {
            continue;
        }
        bool is_array = (f->flags & HID_FIELD_FLAG_VARIABLE) == 0u;
        for (uint16_t inst = 0u; inst < f->count; inst++) {
            int32_t value = 0;
            hid_status_t st = extract_field_instance(f, inst, payload,
                                                     payload_len, &value);
            if (st != HID_OK) {
                return st;
            }
            if (is_array) {
                if (f->usage_page != HID_USAGE_PAGE_CONSUMER ||
                    !f->has_usage_range) {
                    continue;
                }
                if (value == f->logical_min) {
                    continue;
                }
                if (value < f->logical_min) {
                    return HID_ERR_INVALID_USAGE;
                }
                uint64_t mapped = (uint64_t)f->usage_min +
                                  (uint64_t)(value - f->logical_min);
                if (mapped > (uint64_t)f->usage_max) {
                    return HID_ERR_INVALID_USAGE;
                }
                st = consumer_list_add(consumer, &consumer_count, (uint32_t)mapped);
                if (st != HID_OK) {
                    return st;
                }
                continue;
            }
            uint32_t full = 0u;
            if (!hid_field_usage_at(f, inst, &full)) {
                continue;
            }
            uint16_t page = hid_usage_page(full);
            uint16_t usage = hid_usage_id(full);
            if (page == HID_USAGE_PAGE_BUTTON) {
                if (usage >= 1u && usage <= 32u && value != 0) {
                    buttons |= (uint32_t)1u << (usage - 1u);
                }
            } else if (page == HID_USAGE_PAGE_CONSUMER) {
                if (value != 0) {
                    st = consumer_list_add(consumer, &consumer_count, full);
                    if (st != HID_OK) {
                        return st;
                    }
                }
            } else if (page == HID_USAGE_PAGE_GENERIC_DESKTOP) {
                if (usage == HID_USAGE_GD_WHEEL) {
                    if (!emit && value != 0) {
                        (*axis_event_count)++;
                    }
                } else if (usage == HID_USAGE_GD_HAT_SWITCH) {
                    if ((f->flags & HID_FIELD_FLAG_NULL_STATE) != 0u &&
                        (value < f->logical_min || value > f->logical_max)) {
                        continue;
                    }
                    if (!emit) {
                        (*axis_event_count)++;
                    }
                } else if (usage >= HID_USAGE_GD_X && usage <= HID_USAGE_GD_DIAL) {
                    bool relative = (f->flags & HID_FIELD_FLAG_RELATIVE) != 0u;
                    if (!emit && (!relative || value != 0)) {
                        (*axis_event_count)++;
                    }
                }
            }
        }
    }

    *new_button_mask = buttons;
    for (uint8_t i = 0u; i < consumer_count; i++) {
        new_consumer[i] = consumer[i];
    }
    *new_consumer_count = consumer_count;
    (void)state;
    (void)capacity; /* event count is prevalidated before the emit pass */

    if (!emit) {
        return HID_OK;
    }

    /* Emit button transitions. */
    for (uint8_t bit = 0u; bit < 32u; bit++) {
        uint32_t mask = (uint32_t)1u << bit;
        bool was = (state->button_mask & mask) != 0u;
        bool now = (buttons & mask) != 0u;
        if (was == now) {
            continue;
        }
        hid_event_t *ev = &events[(*event_index)++];
        zero_bytes(ev, sizeof(*ev));
        ev->type = now ? HID_EVENT_BUTTON_DOWN : HID_EVENT_BUTTON_UP;
        ev->usage_page = HID_USAGE_PAGE_BUTTON;
        ev->usage = (uint16_t)(bit + 1u);
        ev->value = now ? 1 : 0;
        ev->report_id = report_id;
    }
    /* Emit consumer releases then presses. */
    for (uint8_t i = 0u; i < state->held_consumer_count; i++) {
        uint32_t full = state->held_consumer[i];
        if (!consumer_list_contains(consumer, consumer_count, full)) {
            hid_event_t *ev = &events[(*event_index)++];
            zero_bytes(ev, sizeof(*ev));
            ev->type = HID_EVENT_CONSUMER;
            ev->usage_page = hid_usage_page(full);
            ev->usage = hid_usage_id(full);
            ev->value = 0;
            ev->report_id = report_id;
        }
    }
    for (uint8_t i = 0u; i < consumer_count; i++) {
        uint32_t full = consumer[i];
        if (!consumer_list_contains(state->held_consumer,
                                    state->held_consumer_count, full)) {
            hid_event_t *ev = &events[(*event_index)++];
            zero_bytes(ev, sizeof(*ev));
            ev->type = HID_EVENT_CONSUMER;
            ev->usage_page = hid_usage_page(full);
            ev->usage = hid_usage_id(full);
            ev->value = 1;
            ev->report_id = report_id;
        }
    }
    /* Emit axes/wheel. */
    for (uint8_t i = 0u; i < desc->field_count; i++) {
        const hid_field_t *f = &desc->fields[i];
        if (f->kind != (uint8_t)HID_FIELD_INPUT || f->report_id != report_id) {
            continue;
        }
        if ((f->flags & HID_FIELD_FLAG_CONSTANT) != 0u ||
            (f->flags & HID_FIELD_FLAG_VARIABLE) == 0u ||
            f->usage_page != HID_USAGE_PAGE_GENERIC_DESKTOP) {
            continue;
        }
        for (uint16_t inst = 0u; inst < f->count; inst++) {
            int32_t value = 0;
            hid_status_t st = extract_field_instance(f, inst, payload,
                                                     payload_len, &value);
            if (st != HID_OK) {
                return st;
            }
            uint32_t full = 0u;
            if (!hid_field_usage_at(f, inst, &full)) {
                continue;
            }
            uint16_t usage = hid_usage_id(full);
            hid_event_type_t etype = HID_EVENT_NONE;
            if (usage == HID_USAGE_GD_WHEEL) {
                if (value == 0) {
                    continue;
                }
                etype = HID_EVENT_WHEEL;
            } else if (usage == HID_USAGE_GD_HAT_SWITCH) {
                if ((f->flags & HID_FIELD_FLAG_NULL_STATE) != 0u &&
                    (value < f->logical_min || value > f->logical_max)) {
                    continue;
                }
                etype = HID_EVENT_ABS_AXIS;
            } else if (usage >= HID_USAGE_GD_X && usage <= HID_USAGE_GD_DIAL) {
                bool relative = (f->flags & HID_FIELD_FLAG_RELATIVE) != 0u;
                if (relative && value == 0) {
                    continue;
                }
                etype = relative ? HID_EVENT_REL_MOTION : HID_EVENT_ABS_AXIS;
            } else {
                continue;
            }
            hid_event_t *ev = &events[(*event_index)++];
            zero_bytes(ev, sizeof(*ev));
            ev->type = etype;
            ev->usage_page = HID_USAGE_PAGE_GENERIC_DESKTOP;
            ev->usage = usage;
            ev->value = value;
            ev->report_id = report_id;
        }
    }
    return HID_OK;
}

hid_status_t hid_generic_decode_report(const hid_report_desc_t *desc,
                                       const uint8_t *report, size_t report_len,
                                       hid_generic_state_t *state,
                                       hid_event_t *events, size_t capacity,
                                       size_t *out_count)
{
    if (!desc || !report || !state || !events) {
        return HID_ERR_INVALID_ARG;
    }
    if (!state->initialized) {
        hid_generic_state_init(state);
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

    uint32_t new_buttons = 0u;
    uint32_t new_consumer[HID_MAX_HELD_CONSUMER_USAGES];
    zero_bytes(new_consumer, sizeof(new_consumer));
    uint8_t new_consumer_count = 0u;
    size_t axis_events = 0u;
    st = parse_generic_pass(desc, report_id, payload, payload_len, state,
                            &new_buttons, new_consumer, &new_consumer_count,
                            &axis_events, false, NULL, 0u, NULL);
    if (st != HID_OK) {
        return st;
    }

    size_t total_events = axis_events;
    for (uint8_t bit = 0u; bit < 32u; bit++) {
        uint32_t mask = (uint32_t)1u << bit;
        bool was = (state->button_mask & mask) != 0u;
        bool now = (new_buttons & mask) != 0u;
        if (was != now) {
            total_events++;
        }
    }
    for (uint8_t i = 0u; i < state->held_consumer_count; i++) {
        if (!consumer_list_contains(new_consumer, new_consumer_count,
                                    state->held_consumer[i])) {
            total_events++;
        }
    }
    for (uint8_t i = 0u; i < new_consumer_count; i++) {
        if (!consumer_list_contains(state->held_consumer,
                                    state->held_consumer_count, new_consumer[i])) {
            total_events++;
        }
    }
    if (out_count) {
        *out_count = total_events;
    }
    if (total_events > capacity) {
        return HID_ERR_NO_SPACE;
    }

    size_t event_index = 0u;
    st = parse_generic_pass(desc, report_id, payload, payload_len, state,
                            &new_buttons, new_consumer, &new_consumer_count,
                            &axis_events, true, events, capacity, &event_index);
    if (st != HID_OK) {
        return st;
    }
    if (event_index != total_events) {
        return HID_ERR_BAD_STATE;
    }
    state->button_mask = new_buttons;
    state->held_consumer_count = new_consumer_count;
    for (uint8_t i = 0u; i < new_consumer_count; i++) {
        state->held_consumer[i] = new_consumer[i];
    }
    if (out_count) {
        *out_count = event_index;
    }
    return HID_OK;
}

hid_status_t hid_keyboard_parse_led_layout(const hid_report_desc_t *desc,
                                           hid_keyboard_led_layout_t *out_layout)
{
    if (!desc || !out_layout) {
        return HID_ERR_INVALID_ARG;
    }
    zero_bytes(out_layout, sizeof(*out_layout));
    for (uint8_t i = 0u; i < HID_LED_USAGE_COUNT; i++) {
        out_layout->bit_offset[i] = -1;
    }
    uint8_t led_report_id = 0u;
    bool have_report = false;
    for (uint8_t i = 0u; i < desc->field_count; i++) {
        const hid_field_t *f = &desc->fields[i];
        if (f->kind != (uint8_t)HID_FIELD_OUTPUT ||
            (f->flags & HID_FIELD_FLAG_CONSTANT) != 0u ||
            (f->flags & HID_FIELD_FLAG_VARIABLE) == 0u ||
            f->usage_page != HID_USAGE_PAGE_LED) {
            continue;
        }
        if (have_report && f->report_id != led_report_id) {
            return HID_ERR_CONFLICT;
        }
        led_report_id = f->report_id;
        have_report = true;
        for (uint16_t inst = 0u; inst < f->count; inst++) {
            uint32_t full = 0u;
            if (!hid_field_usage_at(f, inst, &full)) {
                continue;
            }
            if (hid_usage_page(full) != HID_USAGE_PAGE_LED) {
                continue;
            }
            uint16_t usage = hid_usage_id(full);
            if (usage < 1u || usage > HID_LED_USAGE_COUNT) {
                continue;
            }
            uint8_t idx = (uint8_t)(usage - 1u);
            if (out_layout->bit_offset[idx] >= 0) {
                return HID_ERR_CONFLICT;
            }
            out_layout->bit_offset[idx] =
                (int16_t)(f->bit_offset + inst * f->size_bits);
            out_layout->led_count++;
        }
    }
    if (!have_report || out_layout->led_count == 0u) {
        out_layout->valid = false;
        return HID_OK;
    }
    uint16_t bits = 0u;
    hid_status_t st = hid_report_layout(desc, HID_FIELD_OUTPUT, led_report_id,
                                        &bits, NULL);
    if (st != HID_OK) {
        return st;
    }
    uint16_t payload_bytes = 0u;
    if (hid_bits_to_bytes(bits, &payload_bytes) != HID_BIT_OK) {
        return HID_ERR_OVERFLOW;
    }
    out_layout->valid = true;
    out_layout->report_id = led_report_id;
    out_layout->bit_length = bits;
    out_layout->length_bytes = payload_bytes;
    return HID_OK;
}

hid_status_t hid_keyboard_build_led_report(const hid_report_desc_t *desc,
                                           uint8_t led_mask,
                                           uint8_t *out, size_t out_capacity,
                                           uint16_t *out_length)
{
    if (!desc || !out || !out_length) {
        return HID_ERR_INVALID_ARG;
    }
    hid_keyboard_led_layout_t layout;
    hid_status_t st = hid_keyboard_parse_led_layout(desc, &layout);
    if (st != HID_OK) {
        return st;
    }
    if (!layout.valid) {
        return HID_ERR_UNSUPPORTED;
    }
    size_t prefix = desc->uses_report_ids ? 1u : 0u;
    size_t total_bytes = prefix + (size_t)layout.length_bytes;
    if (out_capacity < total_bytes || total_bytes == 0u) {
        return HID_ERR_NO_SPACE;
    }
    for (size_t i = 0u; i < total_bytes; i++) {
        out[i] = 0u;
    }
    if (prefix != 0u) {
        out[0] = layout.report_id;
    }
    for (uint8_t led = 0u; led < HID_LED_USAGE_COUNT; led++) {
        if ((led_mask & (uint8_t)(1u << led)) == 0u) {
            continue;
        }
        int16_t bit_offset = layout.bit_offset[led];
        if (bit_offset < 0) {
            continue;
        }
        size_t byte_index = prefix + ((size_t)bit_offset >> 3);
        uint8_t bit = (uint8_t)((uint16_t)bit_offset & 7u);
        out[byte_index] |= (uint8_t)(1u << bit);
    }
    *out_length = (uint16_t)total_bytes;
    return HID_OK;
}
