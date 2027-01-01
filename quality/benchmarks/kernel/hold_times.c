#include "hold_times.h"
#include "hold_histogram.h"

#include <bharat/uapi/bootstrap/service_launch.h>

#include "arch/user_entry.h"
#include "console/console_core.h"
#include "hal/hal.h"
#include "hal/hal_cpu.h"
#include "hal/hal_ipi.h"
#include "hal/hal_timer.h"
#include "sched/sched.h"
#include "sched_internal.h"
#include "time/ktime.h"
#include "trap/syscall_context.h"
#include "trap/syscall_regs.h"
#include "trap_api.h"

/*
 * The linker leads the calls of the functions below to their __wrap_ versions (see
 * core/kernel/CMakeLists.txt), so the kernel itself has no code for this. Only the spinlocks,
 * which are inline, call it.
 *
 * Every CPU writes its own records. A report adds them up after all have stopped, and a record
 * that is just being written may be missing in it. Times are read from the clock of the kernel.
 * The recorder makes every section a little longer, and an emulator may stop a CPU anywhere, so
 * these are observed values and no bounds.
 */
#define LOCKS 12U /* held at the same time by one CPU */

enum {
  HOLD_INTERRUPTS,
  HOLD_LOCK,
  HOLD_KERNEL,
  /* What an interrupt takes from a program with a real-time priority, until the program goes on or
   * another thread does. It is charged to that program. */
  HOLD_TICK,
  HOLD_EVENT,   /* the timer between two ticks, for a sleep, a wait or a time budget */
  HOLD_MESSAGE, /* of another CPU */
  HOLD_DEVICE,
  HOLD_WINDOW, /* all of these together in HOLD_WINDOW_NS, where anything was taken */
  HOLD_OVER,   /* how much longer than its budget a program ran in one period */
  HOLD_LATE,   /* how long after the start of its period a program ran again */
  HOLD_KINDS
};

#define HOLD_WINDOW_NS 10000000U

typedef struct {
  uint32_t samples[HOLD_PLACES];
  uint64_t longest;
  uintptr_t where; /* of the longest: an address of the kernel, or what the CPU was asked for */
} hold_record_t;

/* Why a CPU is in the kernel, see where. 0 to 0xFFF is the number of a system call. */
#define FOR_INTERRUPT 0x1000U
#define FOR_FAULT 0x1001U
#define FOR_THREAD 0x1002U /* a thread that waited in the kernel goes on */
#define FOR_CAPABILITY 0x10000U /* and the operation, because that system call has many */

typedef struct {
  uint32_t round; /* of the recording that the records belong to */
  hold_record_t records[HOLD_KINDS];
  uint64_t interrupts_off; /* since when, or 0 */
  uint64_t in_kernel;      /* the same */
  uintptr_t reason;
  uint64_t taken_since; /* from a program with a real-time priority, or 0 */
  uint32_t taken_by;    /* HOLD_TICK to HOLD_DEVICE */
  uint64_t window;      /* number of the current one */
  uint64_t taken_in_window;
  uint32_t locks;
  struct {
    const void *lock;
    uint64_t since;
  } held[LOCKS];
} __attribute__((aligned(64))) hold_cpu_t;

static hold_cpu_t g_cpus[MAX_SUPPORTED_CORES];
static uint32_t g_round; /* odd while the CPUs record */

static uint32_t recording(void) {
  const uint32_t round = __atomic_load_n(&g_round, __ATOMIC_ACQUIRE);
  return (round & 1U) != 0U ? round : 0U;
}

/* NULL unless the CPUs record. Interrupts are off, or whoever arrives leaves all as it was. */
static hold_cpu_t *my_records(void) {
  const uint32_t round = recording();
  if (round == 0U) return NULL;
  hold_cpu_t *cpu = &g_cpus[hal_cpu_get_id()];
  if (cpu->round != round) {
    /* What began before the recording has no known length */
    uint8_t *bytes = (uint8_t *)cpu;
    for (uint32_t i = 0; i < sizeof(*cpu); ++i) ((volatile uint8_t *)bytes)[i] = 0U;
    cpu->round = round;
  }
  return cpu;
}

static void record(hold_cpu_t *cpu, uint32_t kind, uint64_t since, uint64_t now, uintptr_t where) {
  hold_record_t *to = &cpu->records[kind];
  const uint64_t ns = now > since ? now - since : 0U;
  to->samples[hold_place_of(ns)]++;
  if (ns > to->longest) {
    to->longest = ns;
    to->where = where;
  }
}

/* ---- Interrupts ---- */

static bool are_on(hal_irq_state_t state) {
#if defined(__aarch64__)
  return (state & (1UL << 7)) == 0U;
#elif defined(__arm__)
  return (state & (1UL << 7)) == 0U;
#elif defined(__x86_64__)
  return (state & (1UL << 9)) != 0U;
#elif defined(__riscv)
  return (state & (1UL << 1)) != 0U;
#else
#error "Which bit of hal_irq_state_t says that interrupts are on?"
#endif
}

static void interrupts_went_off(void) {
  hold_cpu_t *cpu = my_records();
  if (cpu) cpu->interrupts_off = bh_ktime_now();
}

/* Before they go on */
static void interrupts_go_on(uintptr_t where) {
  hold_cpu_t *cpu = my_records();
  if (!cpu || cpu->interrupts_off == 0U) return;
  record(cpu, HOLD_INTERRUPTS, cpu->interrupts_off, bh_ktime_now(), where);
  cpu->interrupts_off = 0U;
}

hal_irq_state_t __real_hal_irq_save_disable(void);
hal_irq_state_t __wrap_hal_irq_save_disable(void);
hal_irq_state_t __wrap_hal_irq_save_disable(void) {
  const hal_irq_state_t state = __real_hal_irq_save_disable();
  if (are_on(state)) interrupts_went_off();
  return state;
}

void __real_hal_irq_restore(hal_irq_state_t state);
void __wrap_hal_irq_restore(hal_irq_state_t state);
void __wrap_hal_irq_restore(hal_irq_state_t state) {
  if (are_on(state)) interrupts_go_on((uintptr_t)__builtin_return_address(0));
  __real_hal_irq_restore(state);
}

void __real_hal_cpu_disable_interrupts(void);
void __wrap_hal_cpu_disable_interrupts(void);
void __wrap_hal_cpu_disable_interrupts(void) {
  const hal_irq_state_t state = __real_hal_irq_save_disable();
  if (are_on(state)) interrupts_went_off();
}

void __real_hal_cpu_enable_interrupts(void);
void __wrap_hal_cpu_enable_interrupts(void);
void __wrap_hal_cpu_enable_interrupts(void) {
  interrupts_go_on((uintptr_t)__builtin_return_address(0));
  __real_hal_cpu_enable_interrupts();
}

/* An idle CPU waits with interrupts off, and that keeps nobody waiting */
void __real_hal_cpu_wait_for_interrupt(void);
void __wrap_hal_cpu_wait_for_interrupt(void);
void __wrap_hal_cpu_wait_for_interrupt(void) {
  interrupts_go_on((uintptr_t)__builtin_return_address(0));
  __real_hal_cpu_wait_for_interrupt();
}

/* ---- Locks ---- */

void bh_hold_locked(const void *lock) {
  hold_cpu_t *cpu = my_records();
  if (!cpu) return;
  /* An interrupt here takes the next place and gives it back */
  const uint32_t at = cpu->locks++;
  if (at < LOCKS) {
    cpu->held[at].lock = lock;
    cpu->held[at].since = bh_ktime_now();
  }
}

/* Still holds the lock */
void bh_hold_unlocked(const void *lock) {
  hold_cpu_t *cpu = my_records();
  if (!cpu) return;
  for (uint32_t at = cpu->locks < LOCKS ? cpu->locks : LOCKS; at-- != 0U;) {
    if (cpu->held[at].lock != lock) continue;
    record(cpu, HOLD_LOCK, cpu->held[at].since, bh_ktime_now(),
           (uintptr_t)__builtin_return_address(0));
    for (uint32_t i = at; i + 1U < cpu->locks && i + 1U < LOCKS; ++i) cpu->held[i] = cpu->held[i + 1U];
    cpu->locks--;
    return;
  }
}

/* ---- Time in the kernel ---- */

static void enter_kernel(uintptr_t reason) {
  hold_cpu_t *cpu = my_records();
  if (!cpu) return;
  cpu->in_kernel = bh_ktime_now();
  cpu->reason = reason;
}

static void leave_kernel(void) {
  hold_cpu_t *cpu = my_records();
  if (!cpu || cpu->in_kernel == 0U) return;
  record(cpu, HOLD_KERNEL, cpu->in_kernel, bh_ktime_now(), cpu->reason);
  cpu->in_kernel = 0U;
}

/* ---- Time that interrupts take ---- */

static void record_window(hold_cpu_t *cpu) {
  if (cpu->taken_in_window != 0U) record(cpu, HOLD_WINDOW, 0U, cpu->taken_in_window, 0U);
  cpu->taken_in_window = 0U;
}

static void interrupt_takes_time(void) {
  hold_cpu_t *cpu = my_records();
  const bh_thread_t *thread = g_cpu_locals[hal_cpu_get_id()].runqueue.current_thread;
  if (!cpu || !thread || thread->first_user_entry_valid == 0U ||
      thread->priority <= SCHED_PRIORITY_BACKGROUND_MAX || thread->priority >= SCHED_PRIORITY_SYSTEM_MIN) return;
  cpu->taken_by = HOLD_DEVICE;
  cpu->taken_since = bh_ktime_now();
}

static void interrupt_took_time(void) {
  hold_cpu_t *cpu = my_records();
  if (!cpu || cpu->taken_since == 0U) return;
  const uint64_t now = bh_ktime_now();
  const uint64_t window = cpu->taken_since / HOLD_WINDOW_NS;
  if (window != cpu->window) {
    record_window(cpu);
    cpu->window = window;
  }
  record(cpu, cpu->taken_by, cpu->taken_since, now, 0U);
  cpu->taken_in_window += now - cpu->taken_since;
  cpu->taken_since = 0U;
}

static void interrupt_is(uint32_t kind) {
  hold_cpu_t *cpu = my_records();
  if (cpu && cpu->taken_since != 0U) cpu->taken_by = kind;
}

void __real_sched_on_timer_tick(void);
void __wrap_sched_on_timer_tick(void);
void __wrap_sched_on_timer_tick(void) {
  interrupt_is(HOLD_TICK);
  __real_sched_on_timer_tick();
}

void __real_sched_on_timer_event(void);
void __wrap_sched_on_timer_event(void);
void __wrap_sched_on_timer_event(void) {
  interrupt_is(HOLD_EVENT);
  __real_sched_on_timer_event();
}

void __real_sched_handle_ipi(hal_ipi_reason_t reason);
void __wrap_sched_handle_ipi(hal_ipi_reason_t reason);
void __wrap_sched_handle_ipi(hal_ipi_reason_t reason) {
  interrupt_is(HOLD_MESSAGE);
  __real_sched_handle_ipi(reason);
}

static void record_steps(uint32_t kind, uint64_t steps) {
  hold_cpu_t *cpu = my_records();
  const uint64_t freq = hal_timer_read_freq();
  if (cpu && freq != 0U) record(cpu, kind, 0U, steps * 1000000U / freq * 1000U, 0U);
}

void bh_hold_ran_over(uint64_t steps) { record_steps(HOLD_OVER, steps); }
void bh_hold_started_late(uint64_t steps) { record_steps(HOLD_LATE, steps); }

static bool is_idle(void) {
  const sched_rq_t *rq = &g_cpu_locals[hal_cpu_get_id()].runqueue;
  return rq->current_thread == rq->idle_thread;
}

long __real_trap_handle(trap_frame_t *frame);
long __wrap_trap_handle(trap_frame_t *frame);
long __wrap_trap_handle(trap_frame_t *frame) {
  bh_trap_context_t trap;
  if (recording() == 0U || !frame || bh_trap_decode(frame, &trap) != K_OK)
    return __real_trap_handle(frame);

  const bool interrupt = trap.class_id == TRAP_CLASS_INTERRUPT ||
                         trap.class_id == TRAP_CLASS_TIMER || trap.class_id == TRAP_CLASS_IPI;
  const bool from_program = trap.origin == TRAP_ORIGIN_USER;
  uintptr_t reason = interrupt ? FOR_INTERRUPT : FOR_FAULT;
  bh_syscall_regs_t call;
  if (trap.class_id == TRAP_CLASS_SYSCALL && arch_trap_extract_syscall(frame, &call) == K_OK)
    reason = call.nr < FOR_INTERRUPT ? call.nr : FOR_FAULT;

  /* The hardware switched interrupts off just now */
  if (from_program || interrupt) interrupts_went_off();
  if (from_program || is_idle()) enter_kernel(reason);
  if (from_program && interrupt) interrupt_takes_time();
  const long result = __real_trap_handle(frame);
  interrupt_took_time();
  if (from_program || is_idle()) leave_kernel();
  if (from_program || interrupt) interrupts_go_on((uintptr_t)__wrap_trap_handle);
  return result;
}

/* The other way into the kernel, on x86_64 */
kstatus_t __real_bh_syscall_entry_dispatch(trap_frame_t *frame, bh_syscall_return_context_t *ret);
kstatus_t __wrap_bh_syscall_entry_dispatch(trap_frame_t *frame, bh_syscall_return_context_t *ret);
kstatus_t __wrap_bh_syscall_entry_dispatch(trap_frame_t *frame, bh_syscall_return_context_t *ret) {
  bh_syscall_regs_t call;
  interrupts_went_off();
  enter_kernel(frame && arch_trap_extract_syscall(frame, &call) == K_OK && call.nr < FOR_INTERRUPT
                   ? call.nr : FOR_FAULT);
  const kstatus_t status = __real_bh_syscall_entry_dispatch(frame, ret);
  leave_kernel();
  interrupts_go_on((uintptr_t)__wrap_bh_syscall_entry_dispatch);
  return status;
}

/* Between two steps of long work a more urgent thread may run, whether there is one or not. So
 * the time that it would have to wait starts again. */
void __real_sched_pause_long_work(void);
void __wrap_sched_pause_long_work(void);
void __wrap_sched_pause_long_work(void) {
  hold_cpu_t *cpu = sched_current_thread() && sched_current_thread()->long_work ? my_records() : NULL;
  const uintptr_t reason = cpu ? cpu->reason : 0U;
  if (cpu) leave_kernel();
  __real_sched_pause_long_work();
  if (cpu) enter_kernel(reason);
}

/* A new program or thread leaves the kernel here */
void __real_arch_enter_user(const arch_user_entry_t *entry);
void __wrap_arch_enter_user(const arch_user_entry_t *entry);
void __wrap_arch_enter_user(const arch_user_entry_t *entry) {
  leave_kernel();
  interrupts_go_on((uintptr_t)__wrap_arch_enter_user);
  __real_arch_enter_user(entry);
}

/* Interrupts are off, and the next thread is already the current one */
void __real_arch_context_switch(cpu_context_t *prev, cpu_context_t *next);
void __wrap_arch_context_switch(cpu_context_t *prev, cpu_context_t *next);
void __wrap_arch_context_switch(cpu_context_t *prev, cpu_context_t *next) {
  interrupt_took_time();
  leave_kernel();
  if (!is_idle()) enter_kernel(FOR_THREAD);
  __real_arch_context_switch(prev, next);
}

/* ---- What programs ask for ---- */

static size_t put_text(char *line, size_t n, const char *text) {
  while (*text != '\0') line[n++] = *text++;
  return n;
}

static size_t put_number(char *line, size_t n, uint64_t value, uint32_t base) {
  char digits[20];
  uint32_t used = 0U;
  do {
    digits[used++] = "0123456789abcdef"[value % base];
    value /= base;
  } while (value != 0U);
  line[n++] = ' ';
  while (used != 0U) line[n++] = digits[--used];
  return n;
}

/* Name, samples, p50, p95, p99 and the longest in nanoseconds, and where in hexadecimal */
static void report(uint32_t kind, uint32_t round) {
  static const char *const names[HOLD_KINDS] = {"interrupts_off", "lock_held", "in_kernel", "tick",
                                                 "event", "message", "device", "window", "over_budget",
                                                 "late_start"};
  static const uint32_t percents[] = {50U, 95U, 99U};
  static uint64_t samples[HOLD_PLACES];
  uint64_t count = 0U, longest = 0U;
  uintptr_t where = 0U;
  for (uint32_t i = 0; i < HOLD_PLACES; ++i) samples[i] = 0U;
  for (uint32_t cpu = 0; cpu < MAX_SUPPORTED_CORES; ++cpu) {
    const hold_record_t *from = &g_cpus[cpu].records[kind];
    if (g_cpus[cpu].round != round) continue;
    for (uint32_t i = 0; i < HOLD_PLACES; ++i) {
      samples[i] += from->samples[i];
      count += from->samples[i];
    }
    if (from->longest >= longest) {
      longest = from->longest;
      where = from->where;
    }
  }

  char line[160];
  size_t n = put_text(line, 0U, "RESPONSE_BENCH_HOLD: ");
  n = put_text(line, n, names[kind]);
  n = put_number(line, n, count, 10U);
  for (uint32_t i = 0; i < 3U; ++i) {
    const uint64_t ns = count != 0U ? hold_percentile(samples, count, percents[i]) : 0U;
    n = put_number(line, n, ns < longest ? ns : longest, 10U);
  }
  n = put_number(line, n, longest, 10U);
  n = put_number(line, n, where, 16U);
  line[n++] = '\n';
  console_write_raw(line, n);
}

int __real_cap_invoke(uintptr_t cap_id, uintptr_t opcode, uintptr_t arg0, uintptr_t arg1);
int __wrap_cap_invoke(uintptr_t cap_id, uintptr_t opcode, uintptr_t arg0, uintptr_t arg1);
int __wrap_cap_invoke(uintptr_t cap_id, uintptr_t opcode, uintptr_t arg0, uintptr_t arg1) {
  if (opcode != BH_HOLD_OP_START && opcode != BH_HOLD_OP_REPORT) {
    hold_cpu_t *cpu = my_records();
    if (cpu && opcode < FOR_CAPABILITY) cpu->reason = FOR_CAPABILITY + opcode;
    return __real_cap_invoke(cap_id, opcode, arg0, arg1);
  }
  const int allowed = __real_cap_invoke(cap_id, BH_BOOTSTRAP_OP_PROBE, 0U, 0U);
  if (allowed != K_OK) return allowed;
  const uint32_t round = __atomic_load_n(&g_round, __ATOMIC_ACQUIRE);
  if (((round & 1U) != 0U) != (opcode == BH_HOLD_OP_REPORT)) return K_ERR_BAD_STATE;
  __atomic_store_n(&g_round, round + 1U, __ATOMIC_RELEASE);
  if (opcode == BH_HOLD_OP_REPORT) {
    for (uint32_t kind = 0; kind < HOLD_KINDS; ++kind) report(kind, round);
  }
  return K_OK;
}
