#ifndef BHARAT_RISCV_MMODE_FIRMWARE_H
#define BHARAT_RISCV_MMODE_FIRMWARE_H

#include <stdint.h>
#include "../include/riscv_priv.h"

/*
 * What sbi.h offers, for a kernel that runs in machine mode with no firmware below
 * it. Addresses are those of the QEMU virt board (CLINT and NS16550 UART).
 */
#define BH_CLINT_MSIP(hart) ((volatile uint32_t *)(uintptr_t)(0x02000000UL + 4UL * (hart)))
#define BH_CLINT_MTIMECMP(hart) \
  ((volatile uint32_t *)(uintptr_t)(0x02004000UL + 8UL * (hart)))
#define BH_MMODE_UART_THR ((volatile uint8_t *)(uintptr_t)0x10000000UL)
#define BH_MMODE_UART_LSR ((volatile uint8_t *)(uintptr_t)0x10000005UL)
#define BH_MMODE_NOT_SUPPORTED (-2)

static inline void sbi_console_putchar(int ch) {
  while ((*BH_MMODE_UART_LSR & 0x20U) == 0U) {
  }
  *BH_MMODE_UART_THR = (uint8_t)ch;
}

static inline void sbi_set_timer(uint64_t deadline) {
  unsigned long hart;
  __asm__ volatile("csrr %0, mhartid" : "=r"(hart));
  /* High word first and out of reach, so that no half-written value can fire. */
  BH_CLINT_MTIMECMP(hart)[1] = UINT32_MAX;
  BH_CLINT_MTIMECMP(hart)[0] = (uint32_t)deadline;
  BH_CLINT_MTIMECMP(hart)[1] = (uint32_t)(deadline >> 32);
}

static inline void sbi_send_ipi(unsigned long hart_mask, unsigned long hart_mask_base) {
  for (unsigned long i = 0; i < sizeof(hart_mask) * 8U; ++i) {
    if ((hart_mask & (1UL << i)) != 0U) {
      *BH_CLINT_MSIP(hart_mask_base + i) = 1U;
    }
  }
}

static inline void sbi_send_ipi_payload(const unsigned long *hart_mask, uint64_t payload) {
  (void)payload;
  sbi_send_ipi(*hart_mask, 0);
}

static inline void sbi_system_reset(uint32_t reset_type, uint32_t reset_reason) {
  (void)reset_type;
  (void)reset_reason; /* no reset device is known here; the caller halts */
}

static inline int sbi_hart_start(unsigned long hartid, unsigned long start_addr,
                                 unsigned long opaque) {
  extern volatile uint32_t g_mmode_hart_mailbox[BH_MMODE_MAX_HARTS][2];
  if (hartid >= BH_MMODE_MAX_HARTS) {
    return BH_MMODE_NOT_SUPPORTED;
  }
  g_mmode_hart_mailbox[hartid][1] = (uint32_t)opaque;
  __asm__ volatile("fence" ::: "memory");
  g_mmode_hart_mailbox[hartid][0] = (uint32_t)start_addr;
  __asm__ volatile("fence" ::: "memory");
  *BH_CLINT_MSIP(hartid) = 1U; /* riscv_hart_park() waits for this */
  return 0;
}

#endif /* BHARAT_RISCV_MMODE_FIRMWARE_H */
