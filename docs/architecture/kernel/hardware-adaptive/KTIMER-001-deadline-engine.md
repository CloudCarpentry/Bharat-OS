---
title: KTIMER-001 - Hardware-adaptive deadline engine
status: Proposed
owner: Kernel Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - kernel
  - timers
  - real-time
see_also:
  - ../../../adr/ADR-060-hardware-adaptive-time-and-deadlines.md
  - ../scheduler/time-accounting.md
  - ../../../roadmap/TIME-PRODUCTION-ROADMAP.md
---
# KTIMER-001: Hardware-adaptive deadline engine

**Accepted, and its first two steps are built** ([what a port says about its clock](#what-a-port-says-about-its-clock) and [how the timer is set](#how-the-timer-is-set)). It is not an implemented high-resolution scheduling guarantee. Source snapshot: [developer c8643c22](https://github.com/CloudCarpentry/Bharat-OS/tree/c8643c2258ea1998cb1e1b21cafc1c86914af5b9). Preserve [ADR-026](../../../adr/ADR-026-native-monotonic-time-path.md) and [ADR-057](../../../adr/ADR-057-time-budgets.md); the proposed changes are tracked by [ADR-060](../../../adr/ADR-060-hardware-adaptive-time-and-deadlines.md).

## 1. Clock resolution is not deadline latency

![Counter granularity, clock reading, IRQ and scheduler latency](../../../assets/architecture/timing/clock-resolution-vs-latency.svg)

| Measurement | Definition | Evidence required |
|---|---|---|
| Counter granularity | Nominal step = 1/frequency | Verified clock rate and observed increments |
| Read cost | Duration of clock access and conversion | Raw counter, native and compatibility paths |
| Event resolution | Minimum programmable interval, maximum range and rounding | Hardware comparator and independent reference |
| Interrupt lateness | IRQ arrival minus absolute target | Interrupt masking, firmware, power and load |
| Dispatch lateness | First execution minus target | Scheduler, affinity, priority, lock and IRQ interference |
| Accuracy / drift / skew | Difference from independent reference or other core | Physical board, temperature and sleep states |

A common nanosecond representation does not imply nanosecond wakeup. For example, a 62.5 MHz counter has a nominal 16 ns step, 10 MHz has 100 ns and 32.768 kHz has about 30.5 µs. These are arithmetic examples, not observed Bharat-OS precision.

## 2. Current source-backed boundary

| Area | Baseline (not a new maturity classification) | Gap |
|---|---|---|
| Clock | Common HAL and monotonic time API | Frequency provenance, wrap, cross-core skew, suspend, failure |
| Events | One absolute time for each CPU, in steps of the counter | x86_64 counts down, TSC-deadline is not used |
| Idle | Tick suppression and catch-up; capped at one second | Active-core deadline scheduling not established |
| Waits | Wait sets, one queue of deadlines for each CPU, and timeouts | Absolute ns often converted to ticks; audit millisecond/tick assumptions |
| RT | Counter-based accounting, priority inheritance, budget ticks | Period floor and budget exhaustion detection still tick-influenced; no worst-case bound |
| Compatibility | Native monotonic API, Linux monotonic time and timerfd | Shared coarse timeout path; complete clock resolution API and realtime absent |
| Diagnostics | Timer report contract and RT benchmark | Real provider, hardware qualification and complete distributions required |

See [HAL](../../../../core/hal/common/hal_timer_common.c), [ktime](../../../../core/kernel/src/time/ktime.c), [idle scheduler](../../../../core/kernel/src/sched/sched_idle.c), [waits](../../../../core/kernel/src/sched/sched_wait.c), [budget](../../../../core/kernel/src/sched/sched_budget.c), [wait sets](../../../../core/kernel/src/sched/wait_source.c), and [RT benchmark](../../../../quality/benchmarks/kernel/rt_bench.c). `sched_sleep()` takes ticks, and so does its system call. Tick-to-ns conversions add guard ticks. The budget period floor is tied to tick frequency. This does not establish a measured regression or hard bound.

![Conceptual periodic versus deadline wakeup](../../../assets/architecture/timing/tick-vs-deadline.svg)

### What a port says about its clock

`hal_timer_get_capabilities()->rate` tells where the rate of the counter comes from:

| Rate | Meaning | Where |
|---|---|---|
| `STATED` | By the hardware, the firmware or the board | ARM: the frequency register, else the board. RISC-V: the device tree. x86_64: CPUID leaf 0x15 |
| `MEASURED` | At boot, against a timer with a known rate | x86_64: the interval timer, for 10 ms |
| `GUESSED` | Nobody said it. Times can be wrong by any factor | What is left. Also ports that say nothing |

With a guessed rate the kernel prints `CLOCK_RATE_GUESSED` and runs programs as usual, but refuses every budget of CPU time with
`K_ERR_UNSUPPORTED`. A program that must have a budget then does not start. A firmware that states a wrong rate is not found out.

`may_change_rate` is set on x86_64 if the processor does not promise a constant rate. QEMU does not promise it. Nothing depends on
it yet.

Times become counter steps with `hal_timer_ns_to_ticks_ceil()`, which rounds up, and the largest number stands for all that do not
fit.

### How the timer is set

`hal_timer_set_deadline(when)` interrupts the own CPU once its counter has reached `when`. A time in the past interrupts at once,
and `UINT64_MAX` never does. There is one such time for each CPU, and a new one replaces it.

| Port | How | Too early? |
|---|---|---|
| ARM64, ARM32 | The 64-bit comparator of the generic timer | No |
| RISC-V, supervisor mode | The comparator `stimecmp`, if the device tree names `sstc` for every CPU. Otherwise the firmware is asked, which also takes an absolute time | No |
| RISC-V 32, machine mode | The comparator of the CLINT | No |
| x86_64 | The countdown of the local APIC. The distance is converted with the measured ratio of both clocks, plus 60 of a million | Possible, if the measured ratio is wrong by more, or the time too far for 32 bits. Then it is set again |

`has_native_absolute_deadline` is true for all but x86_64. TSC-deadline is not used there: QEMU offers it only with the
virtualization of the host, and here nothing could test it.

The tick stands on top of that, in one place for all ports. `hal_timer_set_next_tick(when)` sets the next one, and
`hal_timer_isr()` the ones after it, at whole ticks from there. An interrupt before its time is no tick. An idle CPU sets its next tick
to the end of its sleep. When the CPU has work again, the tick returns to the schedule that it had, and does not start a new one.

`SMP_TIMER_MASK` in the boot log shows the CPUs whose timer came for a time that is near, far and past, not before it, and
not for an endless one. Every four-CPU target needs it. How late the interrupt comes is not checked.

### How a CPU keeps its deadlines

Each CPU has one queue for the threads that sleep or wait for a message with a limit (`sched_deadline.h`). Only that CPU touches it, so
it has no lock. Another CPU that wants to wake a thread sends a request, as before. A thread cannot move while it waits, so its
entry is always in the queue of the CPU that has it.

- **It cannot be full.** The entry is a part of the thread.
- **A tick looks at the first entry only.** If its time has not come, that is all. Before, each tick went through all threads that
  sleep or wait.
- **Equal times wake in the order in which the waits began.**
- **Small kernels** (MPU and MMU-Lite) have an ordered list, others the balanced tree of the kernel. In the list, a new time is
  compared with those after it, beginning at the last one, so at most with 127 others. The tree needs at most 16 steps.
- **A message that comes in time wins.** The CPU that sends it takes the limit away. If the limit ends before the request to
  wake arrives, the entry goes, and the thread wakes with the message.

The times are values of the counter of the clock. The timer interrupts for the first one, also between two ticks
(`sched_set_timer()`, `hal_timer_set_event()`):

| Who waits | When it ends |
|---|---|
| Linux sleeps, futexes, `poll`, `epoll_wait` and signals with a limit. Windows sleeps and waits. Sets of wait sources. The start of a period | At the time, in steps of the clock, rounded up |
| Who counts ticks: native sleeps, native waits for a word of memory, messages, locks with priority inheritance | At that tick, as before |

- **Nothing ends early.** A time in nanoseconds becomes steps in one place, `sched_time_at_ns()`, and is rounded up.
- **At most 16 threads wake in one interrupt.** The timer interrupts again at once for the others, so that the interrupts are
  not off for long.
- **Only a better thread interrupts the running one.** An equal one waits for the end of the turn. Turns still count ticks.
- **Kernel code is not interrupted.** The time is then served when the thread leaves the kernel, sleeps or pauses long work.
- **A lost interrupt does no harm.** The next tick wakes who is due.
- **Without a clock** the times are ticks, and the timer has no events.

The requests that CPU 0 serves for all, and the watchdog have their own ways still, in ticks.

### How budgets end

In kernels with time budgets (profiles RT and MIX) the timer also interrupts before the next tick for the first of these times:

- the running thread has used up its budget, the time for the system or the time for locks,
- a period starts.

`sched_budget_set_timer()` works it out after each switch and each tick, from a few numbers of the own CPU. The timer is only
touched if that time is before the next tick, which has to look at the budgets anyway. An idle CPU without a tick wakes only for a
program that wants to run or has a deadline.

- **The tick stays as it is.** An event does not move it, counts no time and ends no turn.
- **A lost or early interrupt does no harm.** The next tick finds a budget that is used up. After an early one the timer is set
  again.

## 3. Hardware capabilities and fallback

| Target family | Current backend / nominal QEMU board tick policy | Candidate fast path | Fallback / limitations |
|---|---|---|---|
| x86_64 | TSC + LAPIC countdown, set from an absolute time; 1000 Hz (1 ms) | Verified invariant and synchronized TSC + TSC-deadline | Calibrated APIC, qualified reference clock (e.g. HPET/PIT where available); never assume nominal TSC |
| ARM64 | Generic Timer comparator; 1000 Hz | Absolute physical/virtual comparator as permitted | Qualified relative compare; validate frequency and interrupt routing |
| ARM32 / Cortex-R52 | Generic Timer; 500 Hz (2 ms) on named QEMU boards | Absolute comparator where present; board-specific MCU compare/capture | SysTick/general-purpose timer where applicable; no assumed Generic Timer on all ARM32 parts |
| RISC-V 64 | Time counter + Sstc, else SBI; 1000 Hz | Sstc where discovered, or firmware absolute timer | SBI time extension; check result and timebase |
| RISC-V 32 | Split counter and SBI/machine path; 500 Hz | Qualified local timer or Sstc when available | Atomic split reads/writes; board-specific compare and frequency |
| Other MCU/SoC | Not qualified by these five backends | AON timer, PWM/capture/compare or independent watchdog | Static tick/relative timing with explicit limited capability |

Source: [x86](../../../../core/arch/x86/x86_64/hal_timer.c), [ARM64](../../../../core/arch/arm/arm64/hal_timer.c), [ARM32](../../../../core/arch/arm/arm32/hal_timer.c), [RV64](../../../../core/arch/riscv/riscv64/hal_timer.c), [RV32](../../../../core/arch/riscv/riscv32/hal_timer.c), and [board policies](../../../../core/platform/boards/). Board/profile selection can change these frequencies.

Report clocksource and event capabilities separately: frequency provenance (firmware register, DT, measured reference, degraded guess), width, wrap horizon, read cost, comparator min/max, actual expiry rounding, ability to stop/wake, suspend/DVFS behavior, IRQ affinity and skew. Unknown/failing hardware must not advertise precise service. Development fallback is explicitly degraded; production RT admission must refuse unqualified timing. Check arithmetic overflow (including multiply/add, counter rollover, signed countdown limits and sentinel infinity), round deadlines up, and handle long deadlines by staged rearm when necessary. Validate backend errors, not just successful register writes.

## 4. Proposed unified deadline engine

![Per-core deadline ownership](../../../assets/architecture/timing/per-core-deadline-engine.svg)

- Keep one monotonic scheduling domain, using absolute fixed-width ns internally. Separate raw counter, presentation units, and scheduler policy. Keep conversions overflow-checked and bounded.
- Local CPU owns its bounded queue and comparator. Cancellation, expiry, migration and rearm use generations/IDs and existing bounded cross-core requests; no raw pointer crosses a wire or remote queue mutation. Transfer timed thread ownership with an explicit acknowledgement; do not lose or duplicate expiry if a CPU fails.
- Select the earliest eligible deadline among sleeps, wait sets, IPC/futex, timeslice, budget exhaustion, replenishment, maintenance and device timeout. Preserve budgets and affinity independently of timer backend. Timer IRQ acknowledges, handles bounded work, schedules a ready thread or defers policy; a long burst must not create unbounded interrupt work. Use existing waiting semantics and recheck both predicate and elapsed time.
- Race-safe arming: publish queue state before rearm, recheck due items after programming and on IRQ, distinguish cancelled/stale event, never declare success on unavailable hardware. Round up if no earlier expiry permitted; define missed-period behavior and absolute periodic release to avoid drift. No busy polling for normal sleeps.
- Keep existing periodic mode as a qualified fallback; do not globally raise tick rate or assume kernel preemption. Strict RT needs IRQ/lock/firmware interference measured and accounted for; no hard bound without board evidence. Timing wheel remains optional for coarse noncritical timers only after benchmark demonstrates benefit.

| Device timing composition | Queue | Why |
|---|---|---|
| T0 tiny MCU | Fixed slots or intrusive ordered list; bounded capacity | Small RAM, predictable allocation |
| T1 embedded/RT | Bounded min-heap or ordered queue | Deterministic capacity and known operations |
| T2 edge/MIX | Per-core bounded min-heap | SMP and timed waits |
| T3 industrial/telecom | Reserved RT capacity; separate coarse/best-effort timers | Protect critical releases from GP bursts |
| T4 server | Per-core heap/tree; optional long-lived timing wheel | Scale only after measured need |

These T tiers are composition categories, not new CMake flags or substitutes for MPU/MMU-Lite/Full MMU, GP/RT/MIX or H0–H4 compute tiers. See [timing platform architecture](../timing/README.md).

## 5. GP, RT, MIX and personalities

![Illustrative mixed-criticality timing assignment](../../../assets/architecture/timing/mixed-criticality-timing.svg)

| Policy | Target benefit | Qualification condition |
|---|---|---|
| GP | Coalesce explicitly tolerant timers; fewer idle and maintenance interrupts | No regressions in responsiveness, fairness or energy under load |
| RT | Absolute release and budget exhaustion events | Bounded IRQ/lock path; measured miss, overrun and wakeup error |
| MIX | Separate deadline capacity/IRQ affinity from GP work | Prove containment across cores, memory, DMA and interrupts |
| Native | Existing time syscall; optional future clock capability and fast read page | Separate ABI review, no new syscall required here |
| Linux / other personalities | Same internal deadline mechanism with translated timeout semantics | Compare clock IDs, cancellation, interruption, timerfd and wait behavior; unsupported stays explicit |

PWM, capture/compare and fast control loops can be implemented in dedicated hardware under authorized driver control; scheduler deadlines are not a substitute for hardware waveform timing. Civil time and network clock policy remain separate in [time synchronization architecture](../../services/time-synchronization.md).

## 6. Qualification

Measure counter granularity, read cost, comparator programming error, IRQ lateness, wakeup lateness, cross-core skew, periodic drift, budget overrun, queue throughput/memory and timer IRQ rate. Use real clock and timer paths, not solely mocked waits. Record clocksource, rate, event mode, CPU count, protection model, frequency changes, idle state, contention and raw signed errors. Publish p50/p95/p99/p99.9/max observed and misses/early wakes with adequate sample counts. QEMU functional tests are not physical bounds. See [comparison and test design](../timing/os-timer-comparison.md) and [work packages](../../../roadmap/TIME-PRODUCTION-ROADMAP.md).
