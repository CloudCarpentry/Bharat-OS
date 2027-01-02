# THEJAS32 / ARIES v3.0 Hardware Timer & Interrupt Architecture

![THEJAS32 Hardware Timer & PLIC Interrupt Flow](aries_v3_timer_interrupt_flow.svg)

## 1. Hardware Timekeeping Backend

The C-DAC THEJAS32 SoC (VEGA ET1031 RV32IM core at 100 MHz) provides a 3-channel memory-mapped timer block (`Timer0/1/2`) at `0x10000A00` (stride `0x14` bytes per channel).

| Register | Offset | Access | Description |
|---|---:|---|---|
| `LOAD(ch)` | `+0x00` | R/W | Reload value in 100 MHz clock cycles (`100,000` = 1 ms at 1 kHz) |
| `VALUE(ch)` | `+0x04` | R | Current descending counter value |
| `CTRL(ch)` | `+0x08` | R/W | Bit 0: `ENABLE`, Bit 1: `PERIODIC`, Bit 2: `INTR_EN` |
| `EOI(ch)` | `+0x0C` | R | Read-to-clear interrupt acknowledgement |
| `STAT(ch)` | `+0x10` | R | Bit 0: raw interrupt pending status |

### HAL Integration (`core/drivers/thejas32/thejas32_hal_glue.c`)
- `hal_timer_init()` calls `hal_timer_tick_start(1000)` to configure Timer0 at 1 kHz (`100,000` cycles/tick).
- `hal_timer_read_counter()` reads the 64-bit RISC-V `mcycle`/`mcycleh` CSR pair safely against 32-bit rollover (`thejas32_read_mcycle64()`).
- `hal_timer_monotonic_ns()` converts 100 MHz `mcycle` ticks to nanoseconds (`cycles * 10`).
- `hal_timer_isr()` acknowledges Timer0 via `thejas32_timer_clear_irq(0)`, records cycle-to-cycle drift (`thejas32_timer_record_irq_sample()`), and advances the compact runtime tick via `bh_rt_hw_tick_isr()`.

## 2. PLIC & Machine Trap Handling

- **PLIC Base**: `0x20010000` (64 sources, 1 M-mode context).
  - Priority: `0x20010000 + 4 * src`
  - Pending: `0x20011000 + 4 * (src / 32)`
  - Enable: `0x20012000 + 4 * (src / 32)`
  - Threshold: `0x20210000` (`+0x200000`)
  - Claim/Complete: `0x20210004` (`+0x200004`)
- **Trap Separation**:
  - `mcause` bit 31 = `1` (Interrupt):
    - `11` (`RISCV_M_IRQ_EXTERNAL`): Claims source from PLIC, dispatches registered handler (e.g., `THEJAS32_PLIC_SRC_TIMER0 = 7`), or logs & masks unexpected sources, then writes source ID back to `CLAIM_COMPLETE`.
    - `7` (`RISCV_M_IRQ_TIMER`): CLINT MTIP fallback; masked if unexpected.
  - `mcause` bit 31 = `0` (Synchronous Exception):
    - **Never advances `mepc` silently.** Logs exception name, `mcause`, `mepc`, `mtval`, and `mstatus`, disables `mstatus.MIE`, and halts in `wfi`.

## 3. Idle WFI & Masking Policy

- `bh_rt_sched_run_for_ms(duration_ms)` dispatches ready tasks and calls `wfi` when idle until hardware timer interrupts advance `bh_rt_now_ms()`.
- Masking Timer0 (`thejas32_timer_set_irq_enabled(0, false)` or `hal_irq_disable(THEJAS32_PLIC_SRC_TIMER0)`) stops periodic task releases.
- Restoring/restarting a software timer (`bh_rt_timer_restart()`) schedules the next expiry at `now + period_ms` (no catch-up burst).
