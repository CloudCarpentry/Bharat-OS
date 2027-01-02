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
| `sensor_hub` | sensor, read only | controller, or only [who asks it](#the-controller-asks-the-sensor-hub) |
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

### Missed deadlines

With a budget the controller has work in every period: it takes the samples that are there, gives its command and tells the kernel that
[the work of this period is done](../kernel/scheduler/realtime.md#work-in-every-period). The end of the period is its deadline. The kernel
counts the periods in which that did not come in time. The supervisor reads the count and writes new ones to the log, at most once a second:

![The controller is late in three periods, the supervisor reports it and the belt runs on](../../assets/architecture/services/conveyor-missed-deadlines.svg)

- **The supervisor only reports them.** One late command does no harm. When no command comes for 100 ms, the drive goes off without the
  supervisor, as in the table above. Another reaction is a decision of the product.
- **Only the controller has a deadline.** The hub and the actuator manager react to messages, so their limits are the ages above.
- **The test makes the controller late.** It computes for 25 ms once, and with its budget it misses three deadlines by that. The supervisor has
  to hear of at least two within 200 ms, and the belt has to run on. In QEMU that took 14 to 30 ms.
- **With counted instructions the log has only the three deadlines of the test**, in both products, also under overload (one boot each).
- **In real time QEMU adds many more**: 15 to 37 in three boots with one CPU, and from 124 to about 2,500 in boots with four. Nearly all of them are
  periods in which the budget of the controller ran out. A budget is time of the clock, and when the host holds the emulator up, that counts as
  time of the program. These numbers say nothing about a board, where a budget has to be chosen from measurements.

### Beside other programs, on four CPUs

`arm64_edge_smp_conveyor_headless` is a MIX product with required budgets. The machine is one part of it:

| CPU | What runs there | Class |
|---|---|---|
| 0 | `init`, `namesvc`, `process_manager`, `vm_manager` | Trusted system services, priority 24 and higher |
| 1 | `machine_supervisor` and the four programs of the machine | Real-time with a budget |
| 2 | nothing here, for further real-time programs | |
| 3 | all other programs | Background |

`init` starts `machine_supervisor` as an ordinary program. It is not trusted: the kernel refuses it a real-time priority until
it has a budget. `init` then gives it 8.8 ms in every 10 ms of CPU 1 and priority 15. The supervisor takes the budgets of the four
programs, 4.95 ms together, out of its own, and so the machine never gets more than was given to it, whatever the supervisor
does. 1 ms stays with the kernel. No time is kept for threads that have a lock, because these programs share none with others.

The supervisor breaks each part once, as in the table above, with the same overload on CPU 1 but 3 ms for the urgent program.
Then `init` tests the product as a whole:

- For two seconds nothing else runs. Then four programs without a pause run on CPU 3 for two seconds: two compute, one makes system
  calls and one sends requests to the name service. The kernel refuses each of them a real-time priority.
- The belt runs all the time, and the name service and the process manager answer `init` within 500 ms. In QEMU the longest
  answer took 3 to 5 ms without the load and 3 to 7 ms with it.
- `init` ends the four programs and the machine and starts the machine again with the same budget. That fails if any program kept
  a part of it.

*What this does not limit.* A service works with its own priority and on its own CPU for whoever asks, and nobody is charged for
it. A program in the background that asks without a pause can therefore keep CPU 0 busy. One thread asks once
at a time and waits for the answer, so others get their turn, but they wait longer the more of them there are. The machine is not affected, because it uses no service on that CPU.
If the machine supervisor itself crashes, its programs go on without it and keep their budgets, and nobody restarts the machine.
The belt still stops when one of them fails.

*A crowded computer.* The kernel charges by the clock, so time that the host takes away from the emulator counts as used by the
program that was running. That program then rests, sometimes for several periods, and the belt stops, as it should. The supervisor
sees that a budget was used up, says so and releases the belt again, and the test repeats the two seconds, at most five times
(`USER_INIT: MACHINE_WAS_HELD_UP`). A belt that stops for another reason fails the test.

### The controller asks the sensor hub

Only in `arm64_edge_smp_conveyor_headless`, which is built with `BHARAT_IPC_URGENT_REQUESTS` and `BHARAT_IPC_CALLER_PAYS`
([how it works](../kernel/scheduler/realtime.md#the-caller-pays)). There the hub does not send its samples to the controller. The controller
asks for the latest one in each cycle, and waits for at most one cycle. So other programs can ask for the speed of the belt as well, such as a
display. The supervisor decides who may ask, because only who has the right to send to the hub can.

- **While the hub answers the controller, it works on the time of the controller and with its priority.** So the controller has 1.45 ms in
  every 10 ms here: 1 ms for its own work, and three times 0.15 ms, for its request and for two that may be ahead. These numbers are chosen, not
  measured on a board. The supervisor checks them with `bharat/rt_response.h` before it starts the overload.
- **Nothing changes for safety.** The controller takes an answer only from the process that the supervisor named, and no answer makes the last
  sample older until the drive goes off.
- **One more round of the overload**: three programs in the background ask the hub without a pause. The belt has to run on.

The controller tells the supervisor every 50 ms how long its longest answer took. In that round, in QEMU:

| | Only urgent requests first | The caller pays too |
|---|---:|---:|
| Counted instructions, one boot: the longest answer | 0.26 ms | 0.07 ms |
| Real time, three boots: reports with an answer that took more than 5 ms | 107 of 135 | 27 of 139 |
| The same for each boot | 33 of 37, 40 of 61, 34 of 37 | 1 of 36, 3 of 35, 23 of 68 |
| Periods in which the time of the controller ran out while the hub worked | not counted | 1, 1 and 13 |

The belt ran on in both. In real time the longest answer took a whole cycle or nearly that in most boots, also with the loan: the host holds the
emulator up, and the urgent program of the load takes 3 ms first. With counted instructions both took 0.04 ms.

Without other askers these boots show no clear difference between the two. 1,496 requests of this round, in nine boots with a trace of the scheduler:

| | Only urgent requests first | The caller pays too |
|---|---:|---:|
| Boots, requests | 4, 697 | 5, 799 |
| The urgent program of the load ran in the middle of the request | 10.5 % | 14.4 % |
| The answer took more than 2 ms | 11.6 % | 13.9 % |
| The longest answer of each boot | 7.0 to 12.1 ms | 6.2 to 13.5 ms |

Of the 192 slow answers, 170 have that program in the middle. It goes before everything here and takes 3 ms, so no loan can help. Whether it meets a request
depends on when its periods start. The few boots of the first comparison, with 4.2 to 4.5 ms at most against 0.6 to 4.0 ms, were not enough to see that.

### Without required budgets

As in the image of the pack, the programs run with the priority of the supervisor, and nothing limits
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
| `arm64_rtos_mmu_lite_conveyor_headless` | the belt runs, each of the five failures switches the drive off, a late controller [is reported](#missed-deadlines), the drive stays off when everything works again, and a release starts it. With required [time budgets](#time-budgets), also under overload |
| `arm64_edge_smp_conveyor_headless` | the same on one of four CPUs, [beside services and programs in the background](#beside-other-programs-on-four-cpus) |
| `arm64_industrial_conveyor_headless` | the same as the first with an image that is built from the pack `industrial/conveyor` |
| `host_test_conveyor` | controller and belt together in simulated time |
| `host_test_actuator_mgr_universal`, `host_test_sensor_hub_universal` | the rules above |

## Not there yet

- Real sensors and drives, and times on real hardware.
- Other architectures and the MPU. An RTOS kernel has 16 endpoints for each CPU, which is just
  enough for these programs.
- Proven times. The [budgets](#time-budgets) limit what others can take, but interrupts on a [shared CPU](../kernel/scheduler/execution-mode-and-cpu-partition-contract.md#interrupts-of-devices) are not limited, and the longest
  time of each program is not known. If a program is late, the drive goes off, because every limit works towards the safe state.
- Required budgets in the image of the pack. That product is a change of its own.
- Several machines or sensors at once.
- A restart of `machine_supervisor`, and an end for its programs when it crashes.
