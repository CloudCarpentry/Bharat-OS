#ifndef BHARAT_ARM32_CPU_START_H
#define BHARAT_ARM32_CPU_START_H

/* Byte offsets in bh_arm32_ap_context_t, which cpu_start.S reads */
#define BH_AP_STACK_TOP 0
#define BH_AP_CPU_LOCAL 4
#define BH_AP_TTBR0     8
#define BH_AP_TTBCR     12
#define BH_AP_DACR      16
#define BH_AP_SCTLR     20

#endif
