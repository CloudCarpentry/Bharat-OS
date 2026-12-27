---
title: "Watchdog and supervision of programs (`BH-SAFE-001`)"
status: Draft
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - architecture
  - kernel
see_also:
  - README.md
---
# Watchdog and supervision of programs (`BH-SAFE-001`)

Two things that work together, and that a build can have separately:

| Part | Question that it answers | Where |
|---|---|---|
| Supervision | Did one program end or go silent, and what follows? | `core/lib/supervision/` decides, `rt-supervisor` acts |
| Watchdog | Does the system still work at all? | `core/kernel/src/device/watchdog.c` and a device |

The kernel only provides the watchdog and decides who may use it. Which program is critical,
how often it may restart and what happens then is decided outside of the kernel.

## Supervision

A supervised program reports regularly. `bh_heartbeat_*` (`core/lib/include/heartbeat.h`) keeps
the time of its last report in the existing `bh_watchdog_heartbeat_t`; the watchdog of the
automotive tasks (`auto_watchdog.c`) uses the same code. The time is always that of the
watcher, never one that the program sent.

`bh_supervision_*` (`core/lib/include/service_supervision.h`) has a policy for each program:

| Setting | Meaning |
|---|---|
| `service_class` | critical or not |
| `start_ns`, `heartbeat_ns`, `allowed_misses` | when it counts as failed: never ready, or silent |
| `max_restarts`, `window_ns` | how often it may restart in how much time, at most 8 times |
| `first_backoff_ns`, `max_backoff_ns` | the wait before a restart, doubled for each further one |
| `escalation` | what follows when no restart is left |

| Program | At every failure | When no restart is left |
|---|---|---|
| not critical | is ended and restarted | stays off, the others go on |
| critical, `SAFE_STATE` | safe state first, then ended and restarted | stays off, the safe state remains |
| critical, `RESTART_MACHINE` | safe state first, then ended and restarted | the machine restarts |

A policy that contradicts itself is refused, such as a critical program that is simply left
off, or restarts without a time window.

`rt_services_poll()` in `rt-supervisor` carries this out for the static runtime. When it returns
false, its caller must stop kicking the watchdog. The other runtimes restart services with
`servicemgr`, which has policies of its own.

## Watchdog

Three operations of the bootstrap authority (`service_launch.h`):

| Operation | |
|---|---|
| `ARM_WATCHDOG` | starts it, once. Nothing stops it or changes its time until the next reset |
| `KICK_WATCHDOG` | the time starts again |
| `QUERY_WATCHDOG` | kind, limits, and why the machine started |

They need the right `CAP_RIGHT_BOOTSTRAP_WATCHDOG`, which the kernel gives to the first program
only. A program that got the authority to start others does not have it, so it can neither
arm the watchdog with a time of its own nor keep it quiet.

| Kind | Notices | Knows after the restart that it was the reason |
|---|---|---|
| `HARDWARE`: Intel 6300ESB, a PCI device that QEMU also has | everything that stops the kicks, also a kernel that hangs with interrupts off | yes |
| `VIRTUAL`: a timer of the kernel | programs that hang, only as long as the timer interrupt works | no, it says `UNKNOWN` |

**The virtual watchdog is for simulation.** It cannot recover a kernel that hangs or crashed.
A product needs a device. If a build has both, the device is used. The virtual one restarts
the machine with `hal_cpu_reboot()`. Where no firmware or device offers that, such as RISC-V
in machine mode and the Cortex-R52 board, the CPU stops instead.

The lock bit of the 6300ESB is set together with its start, so the kernel cannot stop it either.

## Switches

| Switch | |
|---|---|
| `BHARAT_ENABLE_WATCHDOG` | the operations. Needs at least one of the next two |
| `BHARAT_ENABLE_HW_WATCHDOG` | drivers for watchdog devices |
| `BHARAT_ENABLE_SW_WATCHDOG` | the virtual watchdog |
| `BHARAT_ENABLE_SERVICE_SUPERVISION` | supervision in `rt-supervisor` |
| `BHARAT_WATCHDOG_STALL_TEST` | test images only: the kernel hangs on purpose |

All are OFF unless a target or a pack turns them on. Without them an image has none of this
code, and the three operations fail.

## What the tests show

| Target | Shows |
|---|---|
| `arm64_rtos_mmu_lite_watchdog_headless`, `riscv32_rtos_mpu_watchdog_headless` | a kernel that hangs with interrupts off is restarted by the device, and the second start says why |
| `x86_64_rtos_mmu_lite_watchdog_headless` | the virtual watchdog restarts the machine when the kicks have no effect |

All three also show that a silent program is found (allowed: 200 ms, found after 200 to 207 ms in
QEMU), restarted twice and then left off, that a critical program asks for the safe state at
each failure, that a program which works is not touched meanwhile, and that a program with all
the authority that can be passed on cannot use the watchdog. `host_test_service_supervision` and
`host_test_watchdog` cover the rules and the limits.

Not shown: real hardware, and times on it. `RESTART_MACHINE` is shown by host tests only.
Nobody certified any of this for safety.
