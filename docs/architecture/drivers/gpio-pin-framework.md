---
title: GPIO, Pin Ownership, Interrupt and Debounce Framework
status: Implemented (host validated)
owner: Driver Architecture
last_updated: 2027-01-02
tags:
  - docs
  - architecture
  - drivers
  - gpio
see_also:
  - driver-model-baseline.md
  - ../driver-registry-contract.md
---
# GPIO, Pin Ownership, Interrupt and Debounce Framework (BH-GPIO-P0-002A)

## Purpose and architecture

This framework converts the GPIO and pinctrl skeletons in
`core/drivers/bus/gpio/` into a bounded, allocation-free hardware abstraction.
It reuses the existing device registry and driver lifecycle contracts. It does
not add a second global driver framework and it does not change kernel
interrupt routing, scheduler, timer or affinity policy.

![Bharat-OS GPIO framework flow](../../assets/architecture/gpio-pin-framework.svg)

## Layers and files

| File | Role |
|---|---|
| `gpio_config.h` | Compile-time bounds. All state is static. |
| `gpio_core.h`, `gpio_core.c` | Controller registry, pin ownership, generation handles, digital I/O, capability validation, safe release. |
| `pinctrl_core.h`, `pinctrl_core.c` | Portable pinmux and electrical configuration engine with conflict checks, rollback and fault marking. |
| `gpio_event.h`, `gpio_event.c` | Bounded per-subscription event queues, edge/level triggering, timestamps, coalescing, overflow and cancellation. |
| `gpio_debounce.h`, `gpio_debounce.c` | Per-pin software debounce with injected monotonic time and optional hardware debounce. |
| `gpio_virtual.h`, `gpio_virtual.c` | Reusable virtual GPIO controller and linked virtual pinctrl backend. |

Feature gates preserve the existing `BHARAT_ENABLE_GPIO` and
`BHARAT_ENABLE_PINCTRL` options and add:

- `BHARAT_ENABLE_GPIO_EVENTS`
- `BHARAT_ENABLE_GPIO_DEBOUNCE`
- `BHARAT_ENABLE_GPIO_VIRTUAL`

A core-only build compiles and links with `BHARAT_ENABLE_GPIO` alone.

## GPIO controller and pin ownership

Controllers register with an operations table and a capability mask. Each
controller has its own numbered pin space (`0..num_pins-1`), so multiple
controllers can use the same pin numbers independently.

`bh_gpio_pin_acquire()` validates controller identity, lifecycle state, pin
range, owner and backend capabilities before any backend call. It returns a
generation-aware handle:

```c
typedef struct {
    bh_gpio_controller_id_t controller_id;
    uint32_t pin;
    uint32_t generation;
    bh_gpio_owner_t owner;
} bh_gpio_handle_t;
```

Every operation re-validates the handle against the live pin record:

- Unknown controller or removed controller: `-SYS_ENODEV`
- Invalid pin number or argument: `-SYS_EINVAL`
- Pin already acquired or claimed: `-SYS_EBUSY`
- Forged owner on a live handle: `-SYS_EPERM`
- Released, stale or zeroed handle: `-SYS_ENOENT`
- Unsupported capability: `-SYS_ENOSYS`
- Backend failure: `-SYS_EIO`

Pin release restores a safe input state through `restore_safe` (or direction +
safe electrical defaults), bumps the generation and invalidates the handle. If
the backend cannot guarantee restoration, the pin is marked faulted and is not
returned to the free pool.

Active-high and active-low interpretation is done in the core. The backend
always sees raw electrical levels.

**Security boundary:** owner identifiers are internal coordination tokens.
They reject conflicting driver use and stale handles. They are NOT a
replacement for kernel capability authorization. The caller must authorize the
capability before calling this framework.

## Pin controller engine

`bh_pinctrl_pin_configure()` handles GPIO function 0, alternate functions,
input/output related electrical settings, pull-up, pull-down, high impedance,
open-drain and drive strength. Each controller advertises an electrical
capability mask; unsupported settings fail closed with `-SYS_ENOSYS` before
any backend call.

Pinmux tables are board/product data. The core only provides
`bh_pinmux_safe_default()`. Boards pass their tables to
`bh_pinctrl_apply_table()`.

Conflict rules:

- A pin reserved for an alternate function (`function != 0`) rejects GPIO
  acquisition with `-SYS_EBUSY`.
- A GPIO-owned pin rejects alternate-function configuration with `-SYS_EBUSY`.
- A different alternate owner is rejected with `-SYS_EBUSY`.
- The same owner can switch its alternate claim back to GPIO function 0,
  which releases the reservation.

On configuration failure the previous shadow configuration (or the safe
default) is restored. If rollback fails, the pin and its GPIO record are marked
faulted. A faulted pin rejects further configuration and acquisition until
explicit recovery (`bh_gpio_internal_clear_fault`).

## Interrupt and event engine

Subscriptions bind a validated pin handle to a trigger mask and an optional
coalescing flag. Each subscription owns a fixed ring queue of
`BH_GPIO_EVENT_QUEUE_DEPTH` events.

- Triggers: rising, falling, level high, level low.
- Events include pin, pin generation, timestamp, sequence number and kind.
- Timestamps are injected by the caller (monotonic HAL tick).
- Duplicate adjacent pin+kind events coalesce when enabled; the coalesced
  counter is incremented.
- A full queue drops the new event and increments the dropped counter.
- Cancellation deactivates the subscription. `bh_gpio_event_poll()` returns
  `-SYS_ENOENT` for cancelled, stale-pin or removed-controller subscriptions.
- Queued events from an old pin generation are discarded on poll or notify.
- `bh_gpio_event_publish()` lets a consumer publish a validated transition
  (for example after debounce) and re-validates handle ownership.

`bh_gpio_event_irq_notify()` is the interrupt-facing entry. It is bounded by
`BH_GPIO_MAX_SUBSCRIPTIONS`, does not allocate, does not loop without a bound
and does not block. It only looks up the pin snapshot and records matching
events.

### Execution-context and synchronization contract

- Control-plane calls (registration, acquire, release, configure, subscribe,
  poll, unsubscribe, debounce feed) run in thread context, single writer, or
  under the board GPIO framework lock.
- `bh_gpio_event_irq_notify()` runs in the GPIO ISR (or a deferred producer
  with the same single-producer guarantee).
- On targets where the consumer can be preempted by the GPIO ISR, the board
  must mask that interrupt or use a short critical section around shared ring
  access in poll/unsubscribe. No kernel locking primitive is embedded in the
  portable framework.

## Debounce engine

Per-controller, per-pin state. Time is injected as a 32-bit monotonic tick.
Elapsed time uses unsigned subtraction, so a counter wraparound is safe as long
as the interval is less than 2^31 ticks.

Rules:

- A new raw level is a candidate from its first continuous observation.
- A rapid transition to another level restarts the candidate timer.
- The candidate becomes stable only when `elapsed >= interval_ticks`.
- Disabled debounce accepts the level immediately.
- If the controller advertises `BH_GPIO_CAP_HW_DEBOUNCE` and accepts the
  backend `set_debounce` operation, the engine marks the pin hardware-debounced;
  otherwise it always uses the software engine.
- No busy waiting, no heap allocation, independent state per pin.

## Virtual controller

`bh_gpio_virtual_t` is caller-allocated (static storage). It supports:

- Configurable pin count and capability mask
- Simulated input and output levels, direction tracking
- `bh_gpio_virtual_set_input_at()` transitions with edge/level notifications
- `bh_gpio_virtual_simulate_bounce()` mechanical bounce generation
- `bh_gpio_virtual_irq_burst()` interrupt burst injection
- Injected configuration/direction failures and rollback failure
- `bh_gpio_virtual_set_disappeared()` device disappearance
- Linked virtual pinctrl backend (`bh_gpio_virtual_pinctrl_ops`)
- Backend call counters to prove invalid operations never reach the backend

## Demonstration

`quality/tests/gpio/gpio_button_led_demo.c` runs the production interface:
virtual push button bounce -> raw edge events -> consumer feeds debounce ->
debounced transition is validated and published as a GPIO event -> consumer
writes the LED output. It prints `GPIO_BUTTON_LED_DEMO_PASS` on success.

## Static memory footprint (default configuration)

Measured by `test_gpio_framework` with no optimization assumptions (host x86_64
GCC 13, `sizeof`):

| Component | Units | Bytes each | Total |
|---|---:|---:|---:|
| GPIO controller slot | 4 | 40 | 160 |
| GPIO pin record | 4 x 64 | 32 | 8192 |
| GPIO core total | - | - | 8352 |
| Event subscription (queue depth 8) | 16 | 256 | 4096 |
| Debounce state table | 4 x 64 | 12 | 6144 |
| Pinctrl slot/table | 4 | 1840 | 7360 |
| Virtual controller instance | 1 | 476 | 476 |

Boards reduce these figures by overriding `BH_GPIO_MAX_CONTROLLERS`,
`BH_GPIO_MAX_PINS_PER_CONTROLLER`, `BH_GPIO_MAX_SUBSCRIPTIONS`,
`BH_GPIO_EVENT_QUEUE_DEPTH`, `BH_GPIO_MAX_PINCTRL_CONTROLLERS` and
`BH_GPIO_MAX_PIN_FUNCTIONS` in `gpio_config.h`.

## Freestanding and dependency safety

- Production files include only `<stdint.h>`, `<stddef.h>`, `<stdbool.h>`,
  local GPIO headers and `bharat/uapi/sys_errno.h`.
- No `<string.h>`, no kernel-private string headers, no manual runtime
  `extern` declarations, no weak memory-function replacements.
- Production code does not use string operations. Controller identity is
  numeric.
- Compiled with `-std=c11 -ffreestanding -fno-builtin -Wall -Wextra -Werror
  -Werror=implicit-function-declaration`.
- `nm -u` on the GCC 13 object files (`-O0` and `-O2`) shows only framework
  internal calls plus the legacy shim references `device_register` and
  `driver_register` from the existing driver core. No `memcpy`, `memset`,
  `memmove`, libc or 64-bit division helpers are referenced.
- `ld -r` combined-object audit: zero undefined symbols after host stubs.
- Host test stubs (`host_driver_stubs.c`) exist only in the host test target and
  are not part of the production library.

## Validation status

| Item | Status | Evidence |
|---|---|---|
| GPIO core, ownership, caps validation | PASS | `test_gpio_framework` |
| Pinctrl engine, conflicts, rollback, fault | PASS | `test_gpio_framework` |
| Event engine, overflow, coalescing, cancellation | PASS | `test_gpio_framework` |
| Debounce bounce suppression, wraparound, independence | PASS | `test_gpio_framework` |
| Virtual controller, failures, disappearance | PASS | `test_gpio_framework` |
| Button-to-LED host demo | PASS | `gpio_button_led_demo` |
| 28 required host test scenarios | PASS | `test_gpio_framework` (100,000-iteration pin/event stress) |
| ASan/UBSan | PASS | GCC 13 `-fsanitize=address,undefined` |
| Freestanding compile and symbol audit | PASS | GCC 13 `-ffreestanding -fno-builtin` |
| Feature-disabled GPIO core-only build | PASS | `test_gpio_core_only` |
| CMake test target registration | NOT_RUN | CMake not available in agent environment |
| Cross-architecture runtime (x86_64 native, ARM64, ARM32, RISC-V64/32) | BLOCKED | Cross compilers/QEMU/Renode unavailable in agent environment |
| Legacy baseline test `test_driver_baseline` | NOT_RUN | CMake not available in agent environment |
| Physical board GPIO qualification | NOT_RUN | Requires real hardware; virtual tests do not qualify physical pins |

## Future hardware integration

- Wire `thejas32_gpio.c` to the controller ops interface (no board driver rewrite
  was required for this task).
- Provide board pinmux tables through `bh_pinctrl_apply_table()`.
- Connect real GPIO IRQ handlers to `bh_gpio_event_irq_notify()` and a HAL
  monotonic clock to event timestamps.
- Add board-specific locks/critical sections around ring access only where the
  target preempts consumers from the GPIO ISR.
