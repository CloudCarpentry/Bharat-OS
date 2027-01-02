#ifndef BHARATOS_NVME_REGS_H
#define BHARATOS_NVME_REGS_H

#include <stdint.h>

// NVMe MMIO Register Offsets
#define NVME_REG_CAP    0x00U // Controller Capabilities
#define NVME_REG_VS     0x08U // Version
#define NVME_REG_INTMS  0x0cU // Interrupt Mask Set
#define NVME_REG_INTMC  0x10U // Interrupt Mask Clear
#define NVME_REG_CC     0x14U // Controller Configuration
#define NVME_REG_CSTS   0x1cU // Controller Status
#define NVME_REG_AQA    0x24U // Admin Queue Attributes
#define NVME_REG_ASQ    0x28U // Admin Submission Queue Base Address
#define NVME_REG_ACQ    0x30U // Admin Completion Queue Base Address

// Controller Configuration (CC) Bits
#define NVME_CC_EN      (1U << 0)  // Enable
#define NVME_CSTS_RDY   (1U << 0)  // Ready

#endif /* BHARATOS_NVME_REGS_H */
