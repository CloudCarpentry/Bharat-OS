#include "rvv_context.h"

#include <stdint.h>

#define RISCV_RVV_REGISTER_COUNT 32U
#define RISCV_RVV_CONTEXT_HEADER 48U

static bool is_power_of_two(size_t value) {
    return value != 0U && (value & (value - 1U)) == 0U;
}

static bool is_aligned(const void *pointer, size_t alignment) {
    uintptr_t value = (uintptr_t)pointer;
    return (value & (alignment - 1U)) == 0U;
}

riscv_rvv_status_t riscv_rvv_calculate_context_size(
    uint64_t vlenb,
    size_t alignment,
    size_t *out_size
) {
    if (!out_size) {
        return RISCV_RVV_INVALID_SIZE;
    }
    *out_size = 0U;
    if (!is_power_of_two(alignment) || alignment < 16U) {
        return RISCV_RVV_INVALID_ALIGNMENT;
    }
    if (vlenb == 0U || vlenb > (UINT64_C(1) << 16)) {
        return RISCV_RVV_INVALID_SIZE;
    }
    if (vlenb > (SIZE_MAX - RISCV_RVV_CONTEXT_HEADER) / RISCV_RVV_REGISTER_COUNT) {
        return RISCV_RVV_OVERFLOW;
    }
    size_t registers = (size_t)vlenb * RISCV_RVV_REGISTER_COUNT;
    size_t size = RISCV_RVV_CONTEXT_HEADER + registers;
    size_t remainder = size & (alignment - 1U);
    if (remainder != 0U) {
        if (size > SIZE_MAX - (alignment - remainder)) {
            return RISCV_RVV_OVERFLOW;
        }
        size += alignment - remainder;
    }
    *out_size = size;
    return RISCV_RVV_OK;
}

riscv_rvv_status_t riscv_rvv_context_validate(
    const void *buffer,
    size_t size,
    uint64_t vlenb
) {
    if (!buffer) {
        return RISCV_RVV_INVALID_SIZE;
    }
    if (!is_aligned(buffer, 16U)) {
        return RISCV_RVV_INVALID_ALIGNMENT;
    }
    size_t expected = 0U;
    riscv_rvv_status_t status =
        riscv_rvv_calculate_context_size(vlenb, 16U, &expected);
    if (status != RISCV_RVV_OK) {
        return status;
    }
    if (size != expected) {
        return RISCV_RVV_INVALID_SIZE;
    }
    const riscv_rvv_context_t *context =
        (const riscv_rvv_context_t *)buffer;
    if (context->size_bytes != (uint64_t)size || context->vlenb != vlenb) {
        return RISCV_RVV_INVALID_SIZE;
    }
    return RISCV_RVV_OK;
}

riscv_rvv_status_t riscv_rvv_context_init(
    void *buffer,
    size_t size,
    uint64_t vlenb
) {
    if (!buffer) {
        return RISCV_RVV_INVALID_SIZE;
    }
    if (!is_aligned(buffer, 16U)) {
        return RISCV_RVV_INVALID_ALIGNMENT;
    }
    size_t expected = 0U;
    riscv_rvv_status_t status =
        riscv_rvv_calculate_context_size(vlenb, 16U, &expected);
    if (status != RISCV_RVV_OK) {
        return status;
    }
    if (size != expected) {
        return RISCV_RVV_INVALID_SIZE;
    }
    riscv_rvv_context_clear(buffer, size);
    riscv_rvv_context_t *context = (riscv_rvv_context_t *)buffer;
    context->size_bytes = (uint64_t)size;
    context->vlenb = vlenb;
    context->initialized = 1U;
    return RISCV_RVV_OK;
}

void riscv_rvv_context_clear(void *buffer, size_t size) {
    volatile uint8_t *bytes = (volatile uint8_t *)buffer;
    for (size_t index = 0U; index < size; ++index) {
        bytes[index] = 0U;
    }
}
