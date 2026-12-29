#include "mm/accel_mem.h"
#include "kernel/status.h"
#include "mm/iommu.h"
#include "mm/dma.h"
#include <stddef.h>

int accel_iova_bind(accel_buffer_t *buf, struct iova_domain *domain) {
    if (!buf || !domain || !domain->generic_domain || buf->state < ACCEL_BUF_STATE_SG_BUILT) {
        return K_ERR_INVALID_ARG;
    }

    if (buf->state >= ACCEL_BUF_STATE_IOVA_BOUND) {
        return K_ERR_ALREADY_EXISTS;
    }

    uint64_t iova = 0;
    int ret = iova_alloc(domain, buf->sg_table->total_length, &iova);
    if (ret != K_OK) {
        return ret;
    }

    buf->iova = (uintptr_t)iova;
    if (buf->iova != iova) { /* the mapping calls take the width of a pointer */
        buf->iova = 0;
        (void)iova_free(domain, iova, buf->sg_table->total_length);
        return K_ERR_UNSUPPORTED;
    }
    buf->iova_domain = domain;
    buf->state = ACCEL_BUF_STATE_IOVA_BOUND;

    uintptr_t next = buf->iova;
    for (accel_sg_entry_t *entry = buf->sg_table->head; entry; entry = entry->next) {
        ret = iommu_map(domain->generic_domain, next, entry->phys_addr, entry->length, 0);
        if (ret != K_OK) {
            (void)accel_iova_unbind(buf);
            return ret;
        }
        next += entry->length;
    }
    return K_OK;
}

int accel_iova_unbind(accel_buffer_t *buf) {
    if (!buf || buf->state < ACCEL_BUF_STATE_IOVA_BOUND ||
        buf->state >= ACCEL_BUF_STATE_DESTROYED || !buf->iova_domain) {
        return K_ERR_BAD_STATE;
    }

    /* An unmap that fails leaves everything bound, and all of it is unmapped again next time. */
    uintptr_t next = buf->iova;
    for (accel_sg_entry_t *entry = buf->sg_table->head; entry; entry = entry->next) {
        kstatus_t ret = iommu_unmap(buf->iova_domain->generic_domain, next, entry->length);
        if (ret != K_OK) {
            return ret;
        }
        next += entry->length;
    }

    int ret = iova_free(buf->iova_domain, buf->iova, buf->sg_table->total_length);
    if (ret != K_OK) {
        return ret;
    }

    buf->iova = 0;
    buf->iova_domain = NULL;
    buf->state = ACCEL_BUF_STATE_SG_BUILT;

    return K_OK;
}
