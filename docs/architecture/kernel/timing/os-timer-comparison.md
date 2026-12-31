---
title: Operating system timer comparison and benchmark method
status: Proposed
owner: Architecture Working Group
last_updated: 2026-12-31
tags:
  - architecture
  - timers
  - benchmarks
see_also:
  - README.md
  - ../hardware-adaptive/KTIMER-001-deadline-engine.md
  - ../../../roadmap/TIME-PRODUCTION-ROADMAP.md
---
# Timer comparison: Bharat-OS, desktop/mobile systems and RTOS peers

Comparison of **documented mechanisms**, checked 2026-12-31; not measured rankings. Resolution means the clock/event granularity, not a guaranteed execution time. OS version, board, power mode, scheduling policy, kernel configuration, clocksource and workload must accompany every result.

| OS / profile | Timestamp path / resolution representation | Wakeup / timer mechanism | Idle / RT caveat |
|---|---|---|---|
| Bharat Native (current) | Monotonic ns via native time syscall; discovered counter | Periodic board ticks (1 ms or 2 ms on named QEMU boards); relative one-shot idle; wait conversion to ticks | Tickless idle, partial RT budget enforcement; physical bounds unqualified |
| Bharat Linux personality (current) | Monotonic ns via translated syscall | nanosleep/clock_nanosleep, timerfd/futex use shared wait path; no full high-resolution wait or clock_getres dispatch established | Same kernel constraints as Native; not a separate Linux kernel |
| Bharat Android / Windows personalities (current) | Partial compatibility; no production timing claims | Shared mechanisms where implemented | Not ordinary application compatibility |
| Bharat proposed | Verified source, absolute deadlines, optional fast time page | Per-core bounded queue and earliest one-shot; periodic fallback | GP/RT/MIX and small profiles; requires measurement |
| Linux | POSIX monotonic/realtime clock, ns API | hrtimers separate from coarse timers, NO_HZ configurations | Actual high-resolution events depend on hardware/config; PREEMPT_RT latency needs platform evidence |
| Windows | QueryPerformanceCounter, documented sub-µs timestamp resolution | Waitable timers incl. high-resolution option where supported; driver high-resolution timers | Timer accuracy and application execution differ; power/coalescing policy |
| Android (native Android OS) | Linux timing foundation; elapsedRealtimeNanos incl. deep sleep | AlarmManager / elapsed and RTC alarms; app policy and exact alarm restrictions | Mobile background/power policy, not an RT task release guarantee |
| macOS | Mach absolute clock and timebase conversion; dispatch clock APIs | Dispatch sources with deadline, interval and leeway | Even zero leeway may have latency; not certified hard RT |
| FreeRTOS | Kernel tick; optional board timer for precise capture | Tick-based delays / unblock; port-specific tickless idle | Small MCU baseline; hardware compare or ISR for finer timing |
| Zephyr | Uptime ticks/ms and hardware cycle access | Kernel timeouts and timer driver, tickless support | Board cycle granularity and timeout quantization differ |
| RTEMS | Clock manager tick plus optional higher-resolution timecounter | Tick-driven primitives and board clock driver | BSP and application configuration determine timing |
| QNX Neutrino | Clock APIs and cycle counter | Timer tolerance and high-resolution timers where supported | Profile and hardware qualification, not universal jitter bound |
| Bare-metal / industrial MCU | SysTick/AON/general-purpose timer or capture compare | Hardware interrupts, DMA/PWM/compare, static loop | No general-purpose task scheduler implied; measured IRQ/control latency |

### What the comparison means

![Clock granularity and latency](../../../assets/architecture/timing/clock-resolution-vs-latency.svg)

Windows' documented QPC resolution, Linux hrtimers and macOS/Android ns APIs measure or request different things. FreeRTOS/Zephyr/RTEMS may have a fine hardware counter while kernel timeout resolution is tick-based. QNX offers explicit timer tolerance. Bharat-OS should combine an appropriately small deterministic queue with an optional high-resolution comparator, not claim parity from ns APIs or increase tick rate across all cores.

## Matched benchmark matrix

| Workload | Native Bharat | Bharat Linux | Peer |
|---|---|---|---|
| Clock read cost and minimum nonzero delta | Native userspace | same Linux binary where ABI supports | Linux, Windows QPC, macOS Mach/POSIX, Android native, RTOS counter |
| Sleep / timer at 10 µs, 100 µs, 1 ms, 10 ms | Same duration, same no-early rule | Same POSIX stimulus | Peer timer documented semantics; unsupported explicit |
| Absolute recurring period / accumulated phase error | RT/GP/MIX | mapped scheduling policy | Linux normal/RT; QNX/RTOS equivalent if available |
| Event / IRQ to runnable and to first execution | same and remote core | same stimulus | Comparable peer instrumentation |
| Budget overrun and deadline miss | native budget | only meaningful equivalent | peer reservation or unsupported |
| 1 / 16 / 64 / 1000 live timers | only where capacity allows | same capacity | matched resources, report refusal |
| Cancel/expire race, migration, CPU fault | ownership tests | wait cancellation | equivalent scenario, no forced comparison |
| Idle interrupt rate, power and memory | actual build and active count | same | matched board and workload; energy on hardware only |
| RTC/NTP/PTP | after implemented | same clock domain | independent reference; offset, uncertainty, drift and holdover |

Record exact peer version, target and CPU, ISA, memory/protection profile, timer frequency/source, compiler, emulation mode or physical board, policy, priority, affinity, background load, IRQ mask and power states. Run repeated boots, adequate samples for tail estimates, and retain raw signed error. Publish p50/p95/p99/p99.9 (when sample count supports it), maximum observed, early wake count, deadline misses and memory usage. Label simulated/physical separately. Compare time readings against an independent reference where possible; measure clock/read overhead separately. No numeric speedup or superiority until equivalent benchmarks exist.

For current QEMU evidence use the [RT benchmark](../../../../quality/benchmarks/kernel/rt_bench.c); it measures wakeup and periodic error but does not prove physical timing. RTOS peers should use supported boards/ports and report ticks/clock settings.

## Primary references (mechanism descriptions)

- [Linux hrtimers](https://docs.kernel.org/timers/hrtimers.html), [NO_HZ](https://docs.kernel.org/timers/no_hz.html).
- [Windows QueryPerformanceCounter](https://learn.microsoft.com/en-us/windows/win32/api/profileapi/nf-profileapi-queryperformancecounter), [high-resolution kernel timers](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/high-resolution-timers), [waitable timer creation](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw).
- [Android SystemClock](https://developer.android.com/reference/android/os/SystemClock), [alarm scheduling](https://developer.android.com/develop/background-work/services/alarms/schedule).
- [Apple Mach time](https://developer.apple.com/documentation/kernel/mach), [dispatch timer leeway](https://developer.apple.com/documentation/dispatch/dispatch_source_set_timer).
- [FreeRTOS tick](https://www.freertos.org/Documentation/02-Kernel/05-RTOS-implementation-tutorial/02-Building-blocks/03-The-RTOS-tick).
- [Zephyr clocks and timeouts](https://docs.zephyrproject.org/latest/kernel/services/timing/clocks.html).
- [RTEMS Clock Driver](https://docs.rtems.org/docs/6.3/bsp-howto/clock.html).
- [QNX timer tolerance](https://qnx.com/developers/docs/7.1/com.qnx.doc.neutrino.prog/topic/timing_tolerance.html).
