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
| `arm64_rtos_mmu_lite_conveyor_headless` | the belt runs, each of the five failures switches the drive off, it stays off when everything works again, and a release starts it |
| `arm64_industrial_conveyor_headless` | the same with an image that is built from the pack `industrial/conveyor` |
| `host_test_conveyor` | controller and belt together in simulated time |
| `host_test_actuator_mgr_universal`, `host_test_sensor_hub_universal` | the rules above |

## Not there yet

- Real sensors and drives, and times on real hardware.
- Other architectures and the MPU. An RTOS kernel has 16 endpoints for each CPU, which is just
  enough for these programs.
- Guaranteed CPU time (`BH-DOM-002`). Until then a busy program with a high priority can delay
  the others. The drive then goes off, because every limit works towards the safe state.
- Several machines or sensors at once.
