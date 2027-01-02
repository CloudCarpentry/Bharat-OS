#ifndef BHARAT_THEJAS32_IRQ_H
#define BHARAT_THEJAS32_IRQ_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* THEJAS32 PLIC base and standard register offsets */
#define THEJAS32_PLIC_BASE            0x20010000UL
#define THEJAS32_PLIC_NUM_SOURCES     64U
#define THEJAS32_PLIC_PRIORITY(src)    (THEJAS32_PLIC_BASE + ((uint32_t)(src) * 4U))
#define THEJAS32_PLIC_PENDING(word)    (THEJAS32_PLIC_BASE + 0x1000UL + ((uint32_t)(word) * 4U))
#define THEJAS32_PLIC_ENABLE(src)      (THEJAS32_PLIC_BASE + 0x2000UL + (((uint32_t)(src) / 32U) * 4U))
#define THEJAS32_PLIC_THRESHOLD       (THEJAS32_PLIC_BASE + 0x200000UL)
#define THEJAS32_PLIC_CLAIM_COMPLETE  (THEJAS32_PLIC_BASE + 0x200004UL)

/* THEJAS32 PLIC peripheral interrupt source IDs (distinct from RISC-V mcause) */
#define THEJAS32_PLIC_SRC_UART0       1U
#define THEJAS32_PLIC_SRC_UART1       2U
#define THEJAS32_PLIC_SRC_UART2       3U
#define THEJAS32_PLIC_SRC_TIMER0      7U
#define THEJAS32_PLIC_SRC_TIMER1      8U
#define THEJAS32_PLIC_SRC_TIMER2      9U

/* RISC-V Machine-mode mcause interrupt numbers */
#define RISCV_M_IRQ_SOFT              3U
#define RISCV_M_IRQ_TIMER             7U
#define RISCV_M_IRQ_EXTERNAL          11U

typedef void (*thejas32_irq_handler_t)(uint32_t source, void *arg);

typedef struct {
    uint64_t timer_irqs;
    uint64_t external_irqs;
    uint64_t unexpected_irqs;
    uint64_t spurious_plic_claims;
    uint32_t last_unexpected_cause;
    uint32_t last_unexpected_source;
} thejas32_irq_stats_t;

void thejas32_plic_set_priority(uint32_t source, uint32_t prio);
void thejas32_plic_enable_source(uint32_t source);
void thejas32_plic_disable_source(uint32_t source);
void thejas32_plic_set_threshold(uint32_t threshold);
uint32_t thejas32_plic_claim(void);
void thejas32_plic_complete(uint32_t source);

int thejas32_irq_register(uint32_t source, thejas32_irq_handler_t handler, void *arg);
void thejas32_irq_get_stats(thejas32_irq_stats_t *out);

void thejas32_cpu_enable_global_irq(void);
void thejas32_cpu_disable_global_irq(void);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_IRQ_H */
