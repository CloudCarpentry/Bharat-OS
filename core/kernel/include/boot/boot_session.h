#ifndef BHARAT_BOOT_SESSION_H
#define BHARAT_BOOT_SESSION_H

#include <stdint.h>

struct boot_info;

/* The identity of this start of the kernel. A message or a record that carries another one is
 * from an earlier start. It is not a secret: programs see it, and no key is made from it.
 *
 * The first source that the machine has is used. Only BOOT_COUNTER never repeats an identity.
 * With RANDOM and FIRMWARE_SEED a repetition is as unlikely as the source is good, which the
 * kernel cannot check. WALL_CLOCK repeats if the clock stands at the same second again, because
 * it was set back or has no battery, and the CPU came here after the same number of cycles. With
 * TIMER two starts may well have the same identity, on a simple board that always takes the same
 * time to come here. */
typedef enum {
    BH_BOOT_SESSION_NONE = 0, /* before bh_boot_session_init() */
    BH_BOOT_SESSION_BOOT_COUNTER,
    BH_BOOT_SESSION_RANDOM,
    BH_BOOT_SESSION_FIRMWARE_SEED,
    BH_BOOT_SESSION_WALL_CLOCK,
    BH_BOOT_SESSION_TIMER,
} bh_boot_session_source_t;

/* Once, on the boot CPU, before there is a program or another CPU. Then the identity stays. */
void bh_boot_session_init(const struct boot_info *boot);

/* Never 0 after bh_boot_session_init() */
uint64_t bh_boot_session_id(void);
bh_boot_session_source_t bh_boot_session_source(void);

#endif /* BHARAT_BOOT_SESSION_H */
