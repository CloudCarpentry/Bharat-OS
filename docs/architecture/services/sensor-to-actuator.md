---
title: "From Sensor to Actuator (`BH-DOM-003` to `005`)"
status: Draft
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - architecture
  - services
see_also:
  - README.md
---
# From Sensor to Actuator (`BH-DOM-003` to `005`)

Three programs measure, decide and act. When the sensor or one of them fails, the drive goes
off by itself, and only a release by a person starts the machine again.

The machine is a **simulated** conveyor belt. This shows the programs and their time limits in
QEMU. It says nothing about a real machine, and nobody certified it for safety.

## The programs

```text
conveyor_simulator   plays the hardware: a speed sensor, a drive, an emergency stop
      | registers, read only
sensor_hub           checks range, order and age, adds nothing that was not measured
      | sample with the time of its measurement
machine_controller   works out the power
      | command with the time of that sample
actuator_manager     limits, ramp, dead-man time, safe state
      | registers
conveyor_simulator   goes off when nobody writes to the drive
```

`rt-supervisor` starts them with nothing but an endpoint and connects them with messages
(`core/lib/include/machine_link.h`). What each program can reach:

| Program | Registers | May send to |
|---|---|---|
| `sensor_hub` | sensor, read only | controller |
| `machine_controller` | none | actuator manager |
| `actuator_manager` | drive | nobody |
| `rt-supervisor` | emergency stop, read only view of the belt | all three |

Programs take samples and commands only from the process that the supervisor named. The kernel
says who sent a message, so a message cannot claim another sender.

## Time limits

The time of the measurement travels with the sample and then with the command. Passing an old
value on does not make it new.

| Limit | Value | Who checks it |
|---|---:|---|
| Cycle of each program | 10 ms | |
| Age of a sample | 50 ms | sensor hub, controller |
| Age of the sample behind a command | 100 ms | actuator manager |
| No write to the drive | 100 ms | the drive |
| No report of a program | 1 s | supervisor |

## What happens at a failure

| Failure | Who switches the drive off | Off after |
|---|---|---:|
| The sensor stops | hub reports it, controller asks for the safe state | 51 ms |
| The sensor says nonsense | hub refuses the value, then as above | 53 ms |
| The sensor hub ends | controller, because the last sample is too old | 54 ms |
| The controller ends | actuator manager, because the last command is too old | 102 ms |
| The actuator manager ends | the drive itself | 93 ms |

These are the times of one boot of `arm64_rtos_mmu_lite_conveyor_headless` in QEMU. The test
allows 500 ms, because a simulation can be held up by its host. In this test the supervisor does
nothing until the drive is off, so the times are those of the programs alone. Otherwise it also
presses the emergency stop, ends all three programs and starts them again
([supervision](../kernel/watchdog-and-supervision.md)).

The safe state is latched. Neither a new command nor a restart leaves it. The supervisor clears
it with the message that stands for the release button.

## Time budgets

`arm64_rtos_mmu_lite_conveyor_headless` is built with `BHARAT_SCHED_BUDGET_REQUIRED`
([rules](../kernel/scheduler/realtime.md#a-budget-as-a-condition)), so nothing gets a real-time priority without a budget. Each
program belongs to one of three classes:

| Class | Program | Priority | Time in every 10 ms |
|---|---|---:|---:|
| Trusted system service | `rt-supervisor`, with the kernel | 24 | 1 ms kept, `BHARAT_SCHED_SYSTEM_BUDGET_US` |
| Real-time with a budget | `conveyor_simulator`, stands for the hardware | 13 | 1.5 ms |
| Real-time with a budget | `actuator_manager` | 12 | 1 ms |
| Real-time with a budget | `machine_controller` | 11 | 1 ms |
| Real-time with a budget | `sensor_hub` | 10 | 1 ms |
| Background | all others | up to 7 | what is left |

The one that can switch the drive off goes first. The supervisor gives the budget and then the priority, before the program gets
its first message, and does the same at every restart. The numbers are chosen for this test and not measured on a board.

**Overload.** While the belt runs, the supervisor starts a program that never stops computing, with priority 14 and a budget of
4 ms, and one in the background that never stops computing or, in a second round, making system calls. The test checks that

- the background program gets no real-time priority, and the first one no budget that others already have;
- the belt runs for two seconds with them, no program of the machine fails, and the supervisor comes back in time;
- the load was there: it used up its budget in at least half of the periods;
- in the second round the controller ends, the drive goes off within the limit, and the controller gets its budget again;
- the second round finds the time that the first one had, so an ended program gives it back.

If the kernel does not hold the first program to its budget, the test fails. An emulator can be held up by its host. If the belt
stops and the supervisor was late too, the test tries again, at most three times.

Without required budgets, as in the image of the pack, the programs run with the priority of the supervisor, and nothing limits
another program with a high priority.

## Rules of the two services

The checks are plain C without a kernel (`policy.c`, `hub_core.c`), so host tests cover them:

- The actuator manager limits the speed of a change from the first command on. A long pause does
  not add up to a jump.
- If the drive refuses the safe value, it is written again in every cycle.
- An actuator that nobody owns is watched too.
- The sensor hub refuses samples that are repeated, older than the last one, or from another
  publisher than the one that was named.
- Values that are not finite numbers are refused everywhere.

## Pack and tests

| What | Shows |
|---|---|
| `arm64_rtos_mmu_lite_conveyor_headless` | the belt runs, each of the five failures switches the drive off, it stays off when everything works again, and a release starts it. With required [time budgets](#time-budgets), also under overload |
| `arm64_industrial_conveyor_headless` | the same with an image that is built from the pack `industrial/conveyor` |
| `host_test_conveyor` | controller and belt together in simulated time |
| `host_test_actuator_mgr_universal`, `host_test_sensor_hub_universal` | the rules above |

## Not there yet

- Real sensors and drives, and times on real hardware.
- Other architectures and the MPU. An RTOS kernel has 16 endpoints for each CPU, which is just
  enough for these programs.
- Proven times. The [budgets](#time-budgets) limit what others can take, but interrupts are not limited, and the longest
  time of each program is not known. If a program is late, the drive goes off, because every limit works towards the safe state.
- Required budgets in the image of the pack. That product is a change of its own.
- Several machines or sensors at once.
