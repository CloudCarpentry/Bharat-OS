#ifndef BHARAT_DRIVER_GPIO_CONFIG_H
#define BHARAT_DRIVER_GPIO_CONFIG_H

/*
 * Compile-time bounds for the Bharat-OS GPIO framework.
 *
 * Every macro can be overridden by the board/product build. All state is
 * statically allocated from these limits. There is no heap allocation.
 *
 * Synchronization contract:
 *   - Registration, acquisition, release and configuration are control-plane
 *     operations. Call them from thread context (single writer) or protect the
 *     call with the board's GPIO framework lock.
 *   - bh_gpio_event_irq_notify() is the only interrupt-facing entry point.
 *     It is bounded, does not block and does not allocate. The consumer side
 *     (poll/unsubscribe/configuration) must mask the matching interrupt or use
 *     a single-core critical section around shared ring access on SMP/MPU
 *     targets where an interrupt can preempt the consumer.
 */

#ifndef BH_GPIO_MAX_CONTROLLERS
#define BH_GPIO_MAX_CONTROLLERS 4u
#endif

#ifndef BH_GPIO_MAX_PINS_PER_CONTROLLER
#define BH_GPIO_MAX_PINS_PER_CONTROLLER 64u
#endif

#ifndef BH_GPIO_MAX_SUBSCRIPTIONS
#define BH_GPIO_MAX_SUBSCRIPTIONS 16u
#endif

#ifndef BH_GPIO_EVENT_QUEUE_DEPTH
#define BH_GPIO_EVENT_QUEUE_DEPTH 8u
#endif

#ifndef BH_GPIO_MAX_PINCTRL_CONTROLLERS
#define BH_GPIO_MAX_PINCTRL_CONTROLLERS 4u
#endif

#ifndef BH_GPIO_MAX_PIN_FUNCTIONS
#define BH_GPIO_MAX_PIN_FUNCTIONS 8u
#endif

#if (BH_GPIO_MAX_PINS_PER_CONTROLLER > 32u)
#define BH_GPIO_VIRTUAL_MAX_PINS 32u
#else
#define BH_GPIO_VIRTUAL_MAX_PINS BH_GPIO_MAX_PINS_PER_CONTROLLER
#endif

#endif /* BHARAT_DRIVER_GPIO_CONFIG_H */
