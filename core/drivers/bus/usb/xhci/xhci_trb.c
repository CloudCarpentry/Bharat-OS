// SPDX-License-Identifier: MIT
#include "xhci_trb.h"

/* ------------------------------------------------------------------------- */
/* Common helpers                                                             */
/* ------------------------------------------------------------------------- */

static void trb_zero(bh_xhci_trb_t *trb)
{
    for (size_t i = 0u; i < BH_XHCI_TRB_BYTES; i++) {
        trb->bytes[i] = 0u;
    }
}

static void trb_put_dw0(bh_xhci_trb_t *trb, uint32_t v)
{
    bh_xhci_write_le32(trb->bytes + 0u, v);
}

static void trb_put_dw1(bh_xhci_trb_t *trb, uint32_t v)
{
    bh_xhci_write_le32(trb->bytes + 4u, v);
}

static void trb_put_dw2(bh_xhci_trb_t *trb, uint32_t v)
{
    bh_xhci_write_le32(trb->bytes + 8u, v);
}

static void trb_put_dw3(bh_xhci_trb_t *trb, uint32_t v)
{
    bh_xhci_write_le32(trb->bytes + 12u, v);
}

static void trb_put_param(bh_xhci_trb_t *trb, uint64_t v)
{
    trb_put_dw0(trb, (uint32_t)(v & 0xFFFFFFFFu));
    trb_put_dw1(trb, (uint32_t)(v >> 32));
}

static uint32_t trb_type_bits(uint32_t type)
{
    return (type & 0x3Fu) << 10u;
}

static bh_xhci_status_t check_cycle(uint8_t cycle)
{
    return (cycle <= 1u) ? BH_XHCI_OK : BH_XHCI_ERR_CYCLE;
}

static bh_xhci_status_t check_interrupter(uint16_t target)
{
    return (target <= BH_XHCI_MAX_INTERRUPTER_TARGET) ? BH_XHCI_OK
                                                       : BH_XHCI_ERR_INVALID_ARG;
}

static bh_xhci_status_t check_length(uint32_t length)
{
    return (length <= BH_XHCI_MAX_TRANSFER_LENGTH) ? BH_XHCI_OK
                                                   : BH_XHCI_ERR_LENGTH;
}

static bh_xhci_status_t check_data_buffer(uint64_t buffer, uint32_t length,
                                          bool immediate)
{
    if (immediate) {
        return (length <= 8u) ? BH_XHCI_OK : BH_XHCI_ERR_LENGTH;
    }
    if (!bh_xhci_range_ok(buffer, length)) {
        return BH_XHCI_ERR_OVERFLOW;
    }
    return BH_XHCI_OK;
}

static bh_xhci_status_t check_control_reserved(uint32_t control,
                                               uint32_t allowed_mask)
{
    if ((control & ~allowed_mask) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    return BH_XHCI_OK;
}

static uint32_t normal_allowed_control(void)
{
    return BH_XHCI_TRB_CYCLE_BIT | BH_XHCI_TRB_ENT_BIT | BH_XHCI_TRB_ISP_BIT |
           BH_XHCI_TRB_NS_BIT | BH_XHCI_TRB_CH_BIT | BH_XHCI_TRB_IOC_BIT |
           BH_XHCI_TRB_IDT_BIT | BH_XHCI_TRB_BEI_BIT |
           trb_type_bits((uint32_t)BH_XHCI_TRB_NORMAL);
}

static uint32_t data_allowed_control(void)
{
    return BH_XHCI_TRB_CYCLE_BIT | BH_XHCI_TRB_ENT_BIT | BH_XHCI_TRB_ISP_BIT |
           BH_XHCI_TRB_NS_BIT | BH_XHCI_TRB_CH_BIT | BH_XHCI_TRB_IOC_BIT |
           BH_XHCI_TRB_IDT_BIT | BH_XHCI_TRB_BEI_BIT |
           trb_type_bits((uint32_t)BH_XHCI_TRB_DATA_STAGE) |
           BH_XHCI_TRB_DIR_BIT;
}

static uint32_t setup_allowed_control(void)
{
    return BH_XHCI_TRB_CYCLE_BIT | BH_XHCI_TRB_IOC_BIT | BH_XHCI_TRB_IDT_BIT |
           trb_type_bits((uint32_t)BH_XHCI_TRB_SETUP_STAGE) | 0x00030000u;
}

static uint32_t status_allowed_control(void)
{
    return BH_XHCI_TRB_CYCLE_BIT | BH_XHCI_TRB_ENT_BIT | BH_XHCI_TRB_CH_BIT |
           BH_XHCI_TRB_IOC_BIT | BH_XHCI_TRB_DIR_BIT |
           trb_type_bits((uint32_t)BH_XHCI_TRB_STATUS_STAGE);
}

static uint32_t link_allowed_control(void)
{
    return BH_XHCI_TRB_CYCLE_BIT | BH_XHCI_TRB_TC_BIT | BH_XHCI_TRB_CH_BIT |
           BH_XHCI_TRB_IOC_BIT | trb_type_bits((uint32_t)BH_XHCI_TRB_LINK);
}

/* ------------------------------------------------------------------------- */
/* Generic accessors                                                          */
/* ------------------------------------------------------------------------- */

uint8_t bh_xhci_trb_type(const bh_xhci_trb_t *trb)
{
    if (trb == NULL) {
        return 0u;
    }
    return (uint8_t)((bh_xhci_read_le32(trb->bytes + 12u) >> 10u) & 0x3Fu);
}

uint8_t bh_xhci_trb_cycle(const bh_xhci_trb_t *trb)
{
    if (trb == NULL) {
        return 0u;
    }
    return (uint8_t)(bh_xhci_read_le32(trb->bytes + 12u) & 1u);
}

void bh_xhci_trb_set_cycle(bh_xhci_trb_t *trb, uint8_t cycle)
{
    if (trb == NULL) {
        return;
    }
    uint32_t control = bh_xhci_read_le32(trb->bytes + 12u);
    control &= ~1u;
    control |= (uint32_t)(cycle & 1u);
    bh_xhci_write_le32(trb->bytes + 12u, control);
}

uint64_t bh_xhci_trb_parameter(const bh_xhci_trb_t *trb)
{
    if (trb == NULL) {
        return 0u;
    }
    return bh_xhci_read_le64(trb->bytes);
}

uint32_t bh_xhci_trb_status(const bh_xhci_trb_t *trb)
{
    if (trb == NULL) {
        return 0u;
    }
    return bh_xhci_read_le32(trb->bytes + 8u);
}

uint32_t bh_xhci_trb_control(const bh_xhci_trb_t *trb)
{
    if (trb == NULL) {
        return 0u;
    }
    return bh_xhci_read_le32(trb->bytes + 12u);
}

/* ------------------------------------------------------------------------- */
/* Normal TRB                                                                 */
/* ------------------------------------------------------------------------- */

bh_xhci_status_t bh_xhci_trb_encode_normal(const bh_xhci_normal_trb_t *in,
                                           uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t status;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    st = check_length(in->length);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->td_size > 31u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_interrupter(in->interrupter_target);
    if (st != BH_XHCI_OK) {
        return st;
    }
    st = check_data_buffer(in->data_buffer, in->length, in->idt);
    if (st != BH_XHCI_OK) {
        return st;
    }

    status = (in->length & 0x1FFFFu) |
             ((uint32_t)in->td_size << 17u) |
             ((uint32_t)in->interrupter_target << 22u);
    control = (uint32_t)cycle |
              (in->ent ? BH_XHCI_TRB_ENT_BIT : 0u) |
              (in->isp ? BH_XHCI_TRB_ISP_BIT : 0u) |
              (in->ns ? BH_XHCI_TRB_NS_BIT : 0u) |
              (in->chain ? BH_XHCI_TRB_CH_BIT : 0u) |
              (in->ioc ? BH_XHCI_TRB_IOC_BIT : 0u) |
              (in->idt ? BH_XHCI_TRB_IDT_BIT : 0u) |
              (in->bei ? BH_XHCI_TRB_BEI_BIT : 0u) |
              trb_type_bits((uint32_t)BH_XHCI_TRB_NORMAL);

    trb_zero(out);
    trb_put_param(out, in->data_buffer);
    trb_put_dw2(out, status);
    trb_put_dw3(out, control);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_normal(const bh_xhci_trb_t *in,
                                           bh_xhci_normal_trb_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;
    uint32_t status;
    uint32_t control;
    uint32_t length;
    uint8_t type;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = bh_xhci_read_le64(in->bytes);
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    type = (uint8_t)((control >> 10u) & 0x3Fu);
    if (type != (uint8_t)BH_XHCI_TRB_NORMAL) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control, normal_allowed_control());
    if (st != BH_XHCI_OK) {
        return st;
    }
    length = status & 0x1FFFFu;
    st = check_length(length);
    if (st != BH_XHCI_OK) {
        return st;
    }
    out->data_buffer = param;
    out->length = length;
    out->td_size = (uint8_t)((status >> 17u) & 0x1Fu);
    out->interrupter_target = (uint16_t)((status >> 22u) & 0x3FFu);
    out->ent = (control & BH_XHCI_TRB_ENT_BIT) != 0u;
    out->isp = (control & BH_XHCI_TRB_ISP_BIT) != 0u;
    out->ns = (control & BH_XHCI_TRB_NS_BIT) != 0u;
    out->chain = (control & BH_XHCI_TRB_CH_BIT) != 0u;
    out->ioc = (control & BH_XHCI_TRB_IOC_BIT) != 0u;
    out->idt = (control & BH_XHCI_TRB_IDT_BIT) != 0u;
    out->bei = (control & BH_XHCI_TRB_BEI_BIT) != 0u;
    return check_data_buffer(out->data_buffer, out->length, out->idt);
}

/* ------------------------------------------------------------------------- */
/* Setup Stage TRB                                                            */
/* ------------------------------------------------------------------------- */

bh_xhci_status_t bh_xhci_trb_encode_setup_stage(const bh_xhci_setup_stage_trb_t *in,
                                                uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    st = check_interrupter(in->interrupter_target);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->trt != (uint8_t)BH_XHCI_TRT_NO_DATA &&
        in->trt != (uint8_t)BH_XHCI_TRT_OUT &&
        in->trt != (uint8_t)BH_XHCI_TRT_IN) {
        return BH_XHCI_ERR_TYPE;
    }

    control = (uint32_t)cycle |
              (in->ioc ? BH_XHCI_TRB_IOC_BIT : 0u) |
              BH_XHCI_TRB_IDT_BIT |
              trb_type_bits((uint32_t)BH_XHCI_TRB_SETUP_STAGE) |
              ((uint32_t)in->trt << 16u);

    trb_zero(out);
    for (size_t i = 0u; i < 8u; i++) {
        out->bytes[i] = in->setup[i];
    }
    trb_put_dw2(out, 8u | ((uint32_t)in->interrupter_target << 22u));
    trb_put_dw3(out, control);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_setup_stage(const bh_xhci_trb_t *in,
                                                bh_xhci_setup_stage_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t status;
    uint32_t control;
    uint16_t trt;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_SETUP_STAGE) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control, setup_allowed_control());
    if (st != BH_XHCI_OK) {
        return st;
    }
    if ((control & BH_XHCI_TRB_IDT_BIT) == 0u) {
        return BH_XHCI_ERR_PROTOCOL;
    }
    if ((status & 0x1FFFFu) != 8u) {
        return BH_XHCI_ERR_LENGTH;
    }
    if ((status & 0x003E0000u) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    trt = (uint16_t)((control >> 16u) & 0x3u);
    if (trt != 0u && trt != 2u && trt != 3u) {
        return BH_XHCI_ERR_TYPE;
    }
    for (size_t i = 0u; i < 8u; i++) {
        out->setup[i] = in->bytes[i];
    }
    out->interrupter_target = (uint16_t)((status >> 22u) & 0x3FFu);
    out->ioc = (control & BH_XHCI_TRB_IOC_BIT) != 0u;
    out->trt = (uint8_t)trt;
    return BH_XHCI_OK;
}

/* ------------------------------------------------------------------------- */
/* Data Stage TRB                                                             */
/* ------------------------------------------------------------------------- */

bh_xhci_status_t bh_xhci_trb_encode_data_stage(const bh_xhci_data_stage_trb_t *in,
                                               uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_normal_trb_t tmp;
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    tmp.data_buffer = in->data_buffer;
    tmp.length = in->length;
    tmp.td_size = in->td_size;
    tmp.interrupter_target = in->interrupter_target;
    tmp.ent = in->ent;
    tmp.isp = in->isp;
    tmp.ns = in->ns;
    tmp.chain = in->chain;
    tmp.ioc = in->ioc;
    tmp.idt = in->idt;
    tmp.bei = in->bei;
    st = bh_xhci_trb_encode_normal(&tmp, cycle, out);
    if (st != BH_XHCI_OK) {
        return st;
    }
    {
        uint32_t control = bh_xhci_read_le32(out->bytes + 12u);
        control &= ~trb_type_bits(0x3Fu);
        control |= trb_type_bits((uint32_t)BH_XHCI_TRB_DATA_STAGE);
        if (in->dir_in) {
            control |= BH_XHCI_TRB_DIR_BIT;
        }
        trb_put_dw3(out, control);
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_data_stage(const bh_xhci_trb_t *in,
                                               bh_xhci_data_stage_trb_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;
    uint32_t status;
    uint32_t control;
    uint32_t length;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = bh_xhci_read_le64(in->bytes);
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_DATA_STAGE) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control, data_allowed_control());
    if (st != BH_XHCI_OK) {
        return st;
    }
    length = status & 0x1FFFFu;
    st = check_length(length);
    if (st != BH_XHCI_OK) {
        return st;
    }
    out->data_buffer = param;
    out->length = length;
    out->td_size = (uint8_t)((status >> 17u) & 0x1Fu);
    out->interrupter_target = (uint16_t)((status >> 22u) & 0x3FFu);
    out->ent = (control & BH_XHCI_TRB_ENT_BIT) != 0u;
    out->isp = (control & BH_XHCI_TRB_ISP_BIT) != 0u;
    out->ns = (control & BH_XHCI_TRB_NS_BIT) != 0u;
    out->chain = (control & BH_XHCI_TRB_CH_BIT) != 0u;
    out->ioc = (control & BH_XHCI_TRB_IOC_BIT) != 0u;
    out->idt = (control & BH_XHCI_TRB_IDT_BIT) != 0u;
    out->bei = (control & BH_XHCI_TRB_BEI_BIT) != 0u;
    out->dir_in = (control & BH_XHCI_TRB_DIR_BIT) != 0u;
    return check_data_buffer(out->data_buffer, out->length, out->idt);
}

/* ------------------------------------------------------------------------- */
/* Status Stage TRB                                                           */
/* ------------------------------------------------------------------------- */

bh_xhci_status_t bh_xhci_trb_encode_status_stage(const bh_xhci_status_stage_trb_t *in,
                                                 uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    st = check_interrupter(in->interrupter_target);
    if (st != BH_XHCI_OK) {
        return st;
    }
    control = (uint32_t)cycle |
              (in->ent ? BH_XHCI_TRB_ENT_BIT : 0u) |
              (in->chain ? BH_XHCI_TRB_CH_BIT : 0u) |
              (in->ioc ? BH_XHCI_TRB_IOC_BIT : 0u) |
              (in->dir_in ? BH_XHCI_TRB_DIR_BIT : 0u) |
              trb_type_bits((uint32_t)BH_XHCI_TRB_STATUS_STAGE);

    trb_zero(out);
    trb_put_dw2(out, (uint32_t)in->interrupter_target << 22u);
    trb_put_dw3(out, control);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_status_stage(const bh_xhci_trb_t *in,
                                                 bh_xhci_status_stage_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t status;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_STATUS_STAGE) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control, status_allowed_control());
    if (st != BH_XHCI_OK) {
        return st;
    }
    if ((status & 0x003FFFFFu) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    if (bh_xhci_read_le64(in->bytes) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    out->interrupter_target = (uint16_t)((status >> 22u) & 0x3FFu);
    out->ent = (control & BH_XHCI_TRB_ENT_BIT) != 0u;
    out->chain = (control & BH_XHCI_TRB_CH_BIT) != 0u;
    out->ioc = (control & BH_XHCI_TRB_IOC_BIT) != 0u;
    out->dir_in = (control & BH_XHCI_TRB_DIR_BIT) != 0u;
    return BH_XHCI_OK;
}

/* ------------------------------------------------------------------------- */
/* Link TRB                                                                   */
/* ------------------------------------------------------------------------- */

bh_xhci_status_t bh_xhci_trb_encode_link(const bh_xhci_link_trb_t *in,
                                         uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    st = check_interrupter(in->interrupter_target);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->segment_pointer == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!bh_xhci_is_aligned(in->segment_pointer, 16u)) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    control = (uint32_t)cycle |
              (in->tc ? BH_XHCI_TRB_TC_BIT : 0u) |
              (in->chain ? BH_XHCI_TRB_CH_BIT : 0u) |
              (in->ioc ? BH_XHCI_TRB_IOC_BIT : 0u) |
              trb_type_bits((uint32_t)BH_XHCI_TRB_LINK);

    trb_zero(out);
    trb_put_param(out, in->segment_pointer & ~(uint64_t)0xFu);
    trb_put_dw2(out, (uint32_t)in->interrupter_target << 22u);
    trb_put_dw3(out, control);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_link(const bh_xhci_trb_t *in,
                                         bh_xhci_link_trb_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;
    uint32_t status;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = bh_xhci_read_le64(in->bytes);
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_LINK) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control, link_allowed_control());
    if (st != BH_XHCI_OK) {
        return st;
    }
    if ((status & 0x003FFFFFu) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    if ((param & 0xFu) != 0u) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    if (param == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    out->segment_pointer = param;
    out->interrupter_target = (uint16_t)((status >> 22u) & 0x3FFu);
    out->tc = (control & BH_XHCI_TRB_TC_BIT) != 0u;
    out->chain = (control & BH_XHCI_TRB_CH_BIT) != 0u;
    out->ioc = (control & BH_XHCI_TRB_IOC_BIT) != 0u;
    return BH_XHCI_OK;
}

/* ------------------------------------------------------------------------- */
/* Command TRBs                                                               */
/* ------------------------------------------------------------------------- */

bh_xhci_status_t bh_xhci_trb_encode_enable_slot(const bh_xhci_enable_slot_trb_t *in,
                                                uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->slot_type > 31u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    trb_zero(out);
    trb_put_dw3(out, (uint32_t)cycle |
                         trb_type_bits((uint32_t)BH_XHCI_TRB_ENABLE_SLOT) |
                         ((uint32_t)in->slot_type << 16u));
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_enable_slot(const bh_xhci_trb_t *in,
                                                bh_xhci_enable_slot_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_ENABLE_SLOT) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control,
                                BH_XHCI_TRB_CYCLE_BIT |
                                    trb_type_bits((uint32_t)BH_XHCI_TRB_ENABLE_SLOT) |
                                    0x001F0000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (bh_xhci_read_le64(in->bytes) != 0u ||
        bh_xhci_read_le32(in->bytes + 8u) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    out->slot_type = (uint8_t)((control >> 16u) & 0x1Fu);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_encode_disable_slot(const bh_xhci_disable_slot_trb_t *in,
                                                 uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    trb_zero(out);
    trb_put_dw3(out, (uint32_t)cycle |
                         trb_type_bits((uint32_t)BH_XHCI_TRB_DISABLE_SLOT) |
                         ((uint32_t)in->slot_id << 24u));
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_disable_slot(const bh_xhci_trb_t *in,
                                                 bh_xhci_disable_slot_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_DISABLE_SLOT) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control,
                                BH_XHCI_TRB_CYCLE_BIT |
                                    trb_type_bits((uint32_t)BH_XHCI_TRB_DISABLE_SLOT) |
                                    0xFF000000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (bh_xhci_read_le64(in->bytes) != 0u ||
        bh_xhci_read_le32(in->bytes + 8u) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    out->slot_id = (uint8_t)((control >> 24u) & 0xFFu);
    if (out->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_encode_address_device(const bh_xhci_address_device_trb_t *in,
                                                   uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (in->input_context == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!bh_xhci_is_aligned(in->input_context, 16u)) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    trb_zero(out);
    trb_put_param(out, in->input_context);
    trb_put_dw3(out, (uint32_t)cycle |
                         (in->bsr ? BH_XHCI_TRB_BSR_BIT : 0u) |
                         trb_type_bits((uint32_t)BH_XHCI_TRB_ADDRESS_DEVICE) |
                         ((uint32_t)in->slot_id << 24u));
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_address_device(const bh_xhci_trb_t *in,
                                                   bh_xhci_address_device_trb_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = bh_xhci_read_le64(in->bytes);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_ADDRESS_DEVICE) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control,
                                BH_XHCI_TRB_CYCLE_BIT | BH_XHCI_TRB_BSR_BIT |
                                    trb_type_bits((uint32_t)BH_XHCI_TRB_ADDRESS_DEVICE) |
                                    0xFF000000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (bh_xhci_read_le32(in->bytes + 8u) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    if (param == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if ((param & 0xFu) != 0u) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    out->input_context = param;
    out->bsr = (control & BH_XHCI_TRB_BSR_BIT) != 0u;
    out->slot_id = (uint8_t)((control >> 24u) & 0xFFu);
    if (out->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_encode_configure_endpoint(
    const bh_xhci_configure_endpoint_trb_t *in, uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (in->input_context == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!bh_xhci_is_aligned(in->input_context, 16u)) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    trb_zero(out);
    trb_put_param(out, in->input_context);
    trb_put_dw3(out, (uint32_t)cycle |
                         (in->dc ? BH_XHCI_TRB_DC_BIT : 0u) |
                         trb_type_bits((uint32_t)BH_XHCI_TRB_CONFIGURE_ENDPOINT) |
                         ((uint32_t)in->slot_id << 24u));
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_configure_endpoint(
    const bh_xhci_trb_t *in, bh_xhci_configure_endpoint_trb_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = bh_xhci_read_le64(in->bytes);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_CONFIGURE_ENDPOINT) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(
        control, BH_XHCI_TRB_CYCLE_BIT | BH_XHCI_TRB_DC_BIT |
                     trb_type_bits((uint32_t)BH_XHCI_TRB_CONFIGURE_ENDPOINT) |
                     0xFF000000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (bh_xhci_read_le32(in->bytes + 8u) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    if (param == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if ((param & 0xFu) != 0u) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    out->input_context = param;
    out->dc = (control & BH_XHCI_TRB_DC_BIT) != 0u;
    out->slot_id = (uint8_t)((control >> 24u) & 0xFFu);
    if (out->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_encode_stop_endpoint(const bh_xhci_stop_endpoint_trb_t *in,
                                                  uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (in->endpoint_id == 0u || in->endpoint_id > BH_XHCI_MAX_ENDPOINT_ID) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    trb_zero(out);
    trb_put_dw3(out, (uint32_t)cycle |
                         trb_type_bits((uint32_t)BH_XHCI_TRB_STOP_ENDPOINT) |
                         ((uint32_t)in->endpoint_id << 16u) |
                         (in->suspend ? BH_XHCI_TRB_SP_BIT : 0u) |
                         ((uint32_t)in->slot_id << 24u));
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_stop_endpoint(const bh_xhci_trb_t *in,
                                                  bh_xhci_stop_endpoint_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_STOP_ENDPOINT) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control,
                                BH_XHCI_TRB_CYCLE_BIT | 0x001F0000u |
                                    BH_XHCI_TRB_SP_BIT |
                                    trb_type_bits((uint32_t)BH_XHCI_TRB_STOP_ENDPOINT) |
                                    0xFF000000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (bh_xhci_read_le64(in->bytes) != 0u ||
        bh_xhci_read_le32(in->bytes + 8u) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    out->endpoint_id = (uint8_t)((control >> 16u) & 0x1Fu);
    out->suspend = (control & BH_XHCI_TRB_SP_BIT) != 0u;
    out->slot_id = (uint8_t)((control >> 24u) & 0xFFu);
    if (out->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (out->endpoint_id == 0u) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_encode_reset_endpoint(const bh_xhci_reset_endpoint_trb_t *in,
                                                   uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (in->endpoint_id == 0u || in->endpoint_id > BH_XHCI_MAX_ENDPOINT_ID) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    trb_zero(out);
    trb_put_dw3(out, (uint32_t)cycle |
                         (in->tsp ? BH_XHCI_TRB_TSP_BIT : 0u) |
                         trb_type_bits((uint32_t)BH_XHCI_TRB_RESET_ENDPOINT) |
                         ((uint32_t)in->endpoint_id << 16u) |
                         ((uint32_t)in->slot_id << 24u));
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_reset_endpoint(const bh_xhci_trb_t *in,
                                                   bh_xhci_reset_endpoint_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_RESET_ENDPOINT) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control,
                                BH_XHCI_TRB_CYCLE_BIT | BH_XHCI_TRB_TSP_BIT |
                                    trb_type_bits((uint32_t)BH_XHCI_TRB_RESET_ENDPOINT) |
                                    0x001F0000u | 0xFF000000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (bh_xhci_read_le64(in->bytes) != 0u ||
        bh_xhci_read_le32(in->bytes + 8u) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    out->endpoint_id = (uint8_t)((control >> 16u) & 0x1Fu);
    out->tsp = (control & BH_XHCI_TRB_TSP_BIT) != 0u;
    out->slot_id = (uint8_t)((control >> 24u) & 0xFFu);
    if (out->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (out->endpoint_id == 0u) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_encode_set_tr_dequeue(const bh_xhci_set_tr_dequeue_trb_t *in,
                                                   uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (in->endpoint_id == 0u || in->endpoint_id > BH_XHCI_MAX_ENDPOINT_ID) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    if (in->dequeue_pointer == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!bh_xhci_is_aligned(in->dequeue_pointer, 16u)) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    if (in->sct > 1u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (in->sct == 0u && in->stream_id != 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = (in->dequeue_pointer & ~(uint64_t)0xFu) |
            ((uint64_t)(in->sct & 7u) << 1u) |
            (in->dcs ? 1u : 0u);

    trb_zero(out);
    trb_put_param(out, param);
    trb_put_dw2(out, (uint32_t)in->stream_id << 16u);
    trb_put_dw3(out, (uint32_t)cycle |
                         trb_type_bits((uint32_t)BH_XHCI_TRB_SET_TR_DEQUEUE) |
                         ((uint32_t)in->endpoint_id << 16u) |
                         ((uint32_t)in->slot_id << 24u));
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_set_tr_dequeue(const bh_xhci_trb_t *in,
                                                   bh_xhci_set_tr_dequeue_trb_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;
    uint32_t status;
    uint32_t control;
    uint16_t stream_id;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = bh_xhci_read_le64(in->bytes);
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_SET_TR_DEQUEUE) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(control,
                                BH_XHCI_TRB_CYCLE_BIT | 0x001F0000u |
                                    trb_type_bits((uint32_t)BH_XHCI_TRB_SET_TR_DEQUEUE) |
                                    0xFF000000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if ((status & 0x0000FFFFu) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    stream_id = (uint16_t)((status >> 16u) & 0xFFFFu);
    out->sct = (uint8_t)((param >> 1u) & 0x7u);
    out->dcs = (param & 1u) != 0u;
    out->dequeue_pointer = param & ~(uint64_t)0xFu;
    out->stream_id = stream_id;
    out->endpoint_id = (uint8_t)((control >> 16u) & 0x1Fu);
    out->slot_id = (uint8_t)((control >> 24u) & 0xFFu);
    if (out->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (out->endpoint_id == 0u) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    if (out->sct > 1u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (out->sct == 0u && out->stream_id != 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (out->dequeue_pointer == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    return BH_XHCI_OK;
}

/* ------------------------------------------------------------------------- */
/* Event TRBs                                                                 */
/* ------------------------------------------------------------------------- */

bh_xhci_status_t bh_xhci_trb_encode_command_completion_event(
    const bh_xhci_command_completion_event_t *in, uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t status;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->command_trb_pointer == 0u ||
        !bh_xhci_is_aligned(in->command_trb_pointer, 16u)) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    if (in->completion_parameter > 0xFFFFFFu) {
        return BH_XHCI_ERR_LENGTH;
    }
    if (!bh_xhci_completion_code_known(in->completion_code)) {
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
    status = (in->completion_parameter & 0xFFFFFFu) |
             ((uint32_t)in->completion_code << 24u);
    control = (uint32_t)cycle |
              trb_type_bits((uint32_t)BH_XHCI_TRB_COMMAND_COMPLETION_EVENT) |
              ((uint32_t)in->vf_id << 16u) |
              ((uint32_t)in->slot_id << 24u);

    trb_zero(out);
    trb_put_param(out, in->command_trb_pointer);
    trb_put_dw2(out, status);
    trb_put_dw3(out, control);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_command_completion_event(
    const bh_xhci_trb_t *in, bh_xhci_command_completion_event_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;
    uint32_t status;
    uint32_t control;
    uint8_t code;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = bh_xhci_read_le64(in->bytes);
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) !=
        (uint32_t)BH_XHCI_TRB_COMMAND_COMPLETION_EVENT) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(
        control, BH_XHCI_TRB_CYCLE_BIT |
                     trb_type_bits((uint32_t)BH_XHCI_TRB_COMMAND_COMPLETION_EVENT) |
                     0xFFFF0000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if ((param & 0xFu) != 0u) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    if (param == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    code = (uint8_t)((status >> 24u) & 0xFFu);
    if (!bh_xhci_completion_code_known(code)) {
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
    out->command_trb_pointer = param;
    out->completion_parameter = status & 0xFFFFFFu;
    out->completion_code = code;
    out->vf_id = (uint8_t)((control >> 16u) & 0xFFu);
    out->slot_id = (uint8_t)((control >> 24u) & 0xFFu);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_encode_transfer_event(
    const bh_xhci_transfer_event_t *in, uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;
    uint32_t status;
    uint32_t control;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (in->endpoint_id == 0u ||
        in->endpoint_id > BH_XHCI_MAX_ENDPOINT_ID) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    if (in->transfer_length > 0xFFFFFFu) {
        return BH_XHCI_ERR_LENGTH;
    }
    if (!bh_xhci_completion_code_known(in->completion_code)) {
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
    if (!in->event_data) {
        if (in->trb_pointer == 0u ||
            !bh_xhci_is_aligned(in->trb_pointer, 16u)) {
            return BH_XHCI_ERR_ALIGNMENT;
        }
    }
    status = (in->transfer_length & 0xFFFFFFu) |
             ((uint32_t)in->completion_code << 24u);
    control = (uint32_t)cycle |
              (in->event_data ? 0x00000004u : 0u) |
              trb_type_bits((uint32_t)BH_XHCI_TRB_TRANSFER_EVENT) |
              ((uint32_t)in->endpoint_id << 16u) |
              ((uint32_t)in->slot_id << 24u);

    trb_zero(out);
    trb_put_param(out, in->trb_pointer);
    trb_put_dw2(out, status);
    trb_put_dw3(out, control);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_transfer_event(
    const bh_xhci_trb_t *in, bh_xhci_transfer_event_t *out)
{
    bh_xhci_status_t st;
    uint64_t param;
    uint32_t status;
    uint32_t control;
    uint8_t code;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    param = bh_xhci_read_le64(in->bytes);
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) != (uint32_t)BH_XHCI_TRB_TRANSFER_EVENT) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(
        control, BH_XHCI_TRB_CYCLE_BIT | 0x00000004u |
                     trb_type_bits((uint32_t)BH_XHCI_TRB_TRANSFER_EVENT) |
                     0x001F0000u | 0xFF000000u);
    if (st != BH_XHCI_OK) {
        return st;
    }
    code = (uint8_t)((status >> 24u) & 0xFFu);
    if (!bh_xhci_completion_code_known(code)) {
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
    out->trb_pointer = param;
    out->transfer_length = status & 0xFFFFFFu;
    out->completion_code = code;
    out->endpoint_id = (uint8_t)((control >> 16u) & 0x1Fu);
    out->slot_id = (uint8_t)((control >> 24u) & 0xFFu);
    out->event_data = (control & 0x00000004u) != 0u;
    if (out->slot_id == 0u) {
        return BH_XHCI_ERR_SLOT;
    }
    if (out->endpoint_id == 0u) {
        return BH_XHCI_ERR_ENDPOINT;
    }
    if (!out->event_data) {
        if ((param & 0xFu) != 0u) {
            return BH_XHCI_ERR_ALIGNMENT;
        }
        if (param == 0u) {
            return BH_XHCI_ERR_INVALID_ARG;
        }
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_encode_port_status_change_event(
    const bh_xhci_port_status_change_event_t *in, uint8_t cycle, bh_xhci_trb_t *out)
{
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = check_cycle(cycle);
    if (st != BH_XHCI_OK) {
        return st;
    }
    if (in->port_id == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!bh_xhci_completion_code_known(in->completion_code)) {
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
    trb_zero(out);
    trb_put_dw0(out, (uint32_t)in->port_id << 24u);
    trb_put_dw2(out, (uint32_t)in->completion_code << 24u);
    trb_put_dw3(out, (uint32_t)cycle |
                         trb_type_bits((uint32_t)BH_XHCI_TRB_PORT_STATUS_CHANGE_EVENT));
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_trb_decode_port_status_change_event(
    const bh_xhci_trb_t *in, bh_xhci_port_status_change_event_t *out)
{
    bh_xhci_status_t st;
    uint32_t dw0;
    uint32_t status;
    uint32_t control;
    uint8_t code;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    dw0 = bh_xhci_read_le32(in->bytes + 0u);
    status = bh_xhci_read_le32(in->bytes + 8u);
    control = bh_xhci_read_le32(in->bytes + 12u);
    if (((control >> 10u) & 0x3Fu) !=
        (uint32_t)BH_XHCI_TRB_PORT_STATUS_CHANGE_EVENT) {
        return BH_XHCI_ERR_TYPE;
    }
    st = check_control_reserved(
        control, BH_XHCI_TRB_CYCLE_BIT |
                     trb_type_bits((uint32_t)BH_XHCI_TRB_PORT_STATUS_CHANGE_EVENT));
    if (st != BH_XHCI_OK) {
        return st;
    }
    if ((dw0 & 0x00FFFFFFu) != 0u ||
        bh_xhci_read_le32(in->bytes + 4u) != 0u ||
        (status & 0x00FFFFFFu) != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    out->port_id = (uint8_t)((dw0 >> 24u) & 0xFFu);
    if (out->port_id == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    code = (uint8_t)((status >> 24u) & 0xFFu);
    if (!bh_xhci_completion_code_known(code)) {
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
    out->completion_code = code;
    return BH_XHCI_OK;
}

/* ------------------------------------------------------------------------- */
/* Event Ring Segment Table entry                                             */
/* ------------------------------------------------------------------------- */

static bh_xhci_status_t erst_validate(uint64_t base, uint32_t count)
{
    if (base == 0u) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    if (!bh_xhci_is_aligned(base, 64u)) {
        return BH_XHCI_ERR_ALIGNMENT;
    }
    if (count < BH_XHCI_EVENT_MIN_SEGMENT_TRBS ||
        count > BH_XHCI_EVENT_MAX_SEGMENT_TRBS) {
        return BH_XHCI_ERR_LENGTH;
    }
    if (!bh_xhci_range_ok(base, count * BH_XHCI_TRB_BYTES)) {
        return BH_XHCI_ERR_OVERFLOW;
    }
    {
        uint64_t offset = base & 0xFFFFu;
        uint64_t bytes = (uint64_t)count * (uint64_t)BH_XHCI_TRB_BYTES;
        if (offset + bytes > 0x10000u) {
            return BH_XHCI_ERR_ALIGNMENT;
        }
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_erst_entry_encode(const bh_xhci_erst_entry_t *in,
                                           uint8_t out[16])
{
    bh_xhci_status_t st;
    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    st = erst_validate(in->segment_base, in->trb_count);
    if (st != BH_XHCI_OK) {
        return st;
    }
    bh_xhci_write_le64(out, in->segment_base);
    bh_xhci_write_le32(out + 8u, (uint32_t)in->trb_count & 0xFFFFu);
    bh_xhci_write_le32(out + 12u, 0u);
    return BH_XHCI_OK;
}

bh_xhci_status_t bh_xhci_erst_entry_decode(const uint8_t in[16],
                                           bh_xhci_erst_entry_t *out)
{
    uint64_t base;
    uint32_t dw2;
    uint32_t dw3;
    bh_xhci_status_t st;

    if (in == NULL || out == NULL) {
        return BH_XHCI_ERR_INVALID_ARG;
    }
    base = bh_xhci_read_le64(in);
    dw2 = bh_xhci_read_le32(in + 8u);
    dw3 = bh_xhci_read_le32(in + 12u);
    if ((dw2 & 0xFFFF0000u) != 0u || dw3 != 0u) {
        return BH_XHCI_ERR_RESERVED;
    }
    st = erst_validate(base, dw2 & 0xFFFFu);
    if (st != BH_XHCI_OK) {
        return st;
    }
    out->segment_base = base;
    out->trb_count = (uint16_t)(dw2 & 0xFFFFu);
    return BH_XHCI_OK;
}
