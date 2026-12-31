#ifndef BHARAT_INIT_MANIFEST_H
#define BHARAT_INIT_MANIFEST_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define INIT_SERVICE_ID_MAX 64

typedef enum {
    INIT_SERVICE_DISABLED = 0,
    INIT_SERVICE_OPTIONAL,
    INIT_SERVICE_REQUIRED,
} init_service_policy_t;

#include "init_status.h"
#include <bharat/uapi/init/init_boot_context.h>
#ifdef BHARAT_PERSONALITY_NATIVE
#undef BHARAT_PERSONALITY_NATIVE
#endif
#include <bharat/uapi/personality/personality.h>

#include <bharat/uapi/init/init_capability.h>

typedef uint64_t bharat_init_profile_mask_t;
typedef uint64_t bharat_init_board_mask_t;
typedef uint64_t bharat_init_personality_mask_t;

// Profile mask flags (mapped to shared uapi profile enum values)
#ifndef BHARAT_INIT_PROFILE_TINY
#define BHARAT_INIT_PROFILE_TINY            ((bharat_init_profile_mask_t)INIT_PROFILE_TINY)
#endif
#ifndef BHARAT_INIT_PROFILE_SMALL
#define BHARAT_INIT_PROFILE_SMALL           ((bharat_init_profile_mask_t)INIT_PROFILE_SMALL)
#endif
#ifndef BHARAT_INIT_PROFILE_EMBEDDED_RICH
#define BHARAT_INIT_PROFILE_EMBEDDED_RICH   ((bharat_init_profile_mask_t)INIT_PROFILE_EMBEDDED_RICH)
#endif
#ifndef BHARAT_INIT_PROFILE_RT
#define BHARAT_INIT_PROFILE_RT              ((bharat_init_profile_mask_t)INIT_PROFILE_RT)
#endif
#ifndef BHARAT_INIT_PROFILE_MOBILE
#define BHARAT_INIT_PROFILE_MOBILE          ((bharat_init_profile_mask_t)INIT_PROFILE_MOBILE)
#endif
#ifndef BHARAT_INIT_PROFILE_DESKTOP
#define BHARAT_INIT_PROFILE_DESKTOP         ((bharat_init_profile_mask_t)INIT_PROFILE_DESKTOP)
#endif
#ifndef BHARAT_INIT_PROFILE_DRONE
#define BHARAT_INIT_PROFILE_DRONE           ((bharat_init_profile_mask_t)INIT_PROFILE_DRONE)
#endif
#ifndef BHARAT_INIT_PROFILE_CLOUD
#define BHARAT_INIT_PROFILE_CLOUD           ((bharat_init_profile_mask_t)INIT_PROFILE_CLOUD)
#endif
#ifndef BHARAT_INIT_PROFILE_AUTOMOTIVE
#define BHARAT_INIT_PROFILE_AUTOMOTIVE      ((bharat_init_profile_mask_t)INIT_PROFILE_AUTOMOTIVE)
#endif
#ifndef BHARAT_INIT_PROFILE_TV
#define BHARAT_INIT_PROFILE_TV              ((bharat_init_profile_mask_t)INIT_PROFILE_TV)
#endif
#ifndef BHARAT_INIT_PROFILE_APPLIANCE
#define BHARAT_INIT_PROFILE_APPLIANCE       ((bharat_init_profile_mask_t)INIT_PROFILE_APPLIANCE)
#endif
#ifndef BHARAT_INIT_PROFILE_WATCH
#define BHARAT_INIT_PROFILE_WATCH           ((bharat_init_profile_mask_t)INIT_PROFILE_WATCH)
#endif

// Personality mask flags
#define BHARAT_INIT_PERSONALITY_NATIVE      (1ULL << BH_PERSONALITY_NATIVE)
#define BHARAT_INIT_PERSONALITY_LINUX       (1ULL << BH_PERSONALITY_LINUX)
#define BHARAT_INIT_PERSONALITY_ANDROID     (1ULL << BH_PERSONALITY_ANDROID)
#define BHARAT_INIT_PERSONALITY_POSIX_LITE  (1ULL << BH_PERSONALITY_POSIX_LITE)
#define BHARAT_INIT_PERSONALITY_AUTOMOTIVE  (1ULL << BH_PERSONALITY_AUTOMOTIVE)
#define BHARAT_INIT_PERSONALITY_ROBOTICS    (1ULL << BH_PERSONALITY_ROBOTICS)

// Platform mask placeholders (example)
#define BHARAT_INIT_BOARD_ANY           (0xFFFFFFFFU)
#define BHARAT_INIT_PERSONALITY_ANY     (0xFFFFFFFFU)

// Service IDs
typedef enum {
    INIT_SVC_NONE = 0,
    INIT_SVC_NAMESVC = 1,
    INIT_SVC_PROCESS_MANAGER = 2,
    INIT_SVC_VM_MANAGER = 3,
    INIT_SVC_DEVMGR = 4,
    INIT_SVC_FAULTMGR = 5,
    INIT_SVC_SERVICEMGR = 6,
    INIT_SVC_BOOT_DISPLAYD = 7,
    INIT_SVC_TELEMETRYMGR = 8,
    INIT_SVC_STORAGEMGR = 9,
    INIT_SVC_ACCELMGR = 10,
    INIT_SVC_APP_PAYLOAD = 11,
    INIT_SVC_DISPLAY_BROKER = 12,
    INIT_SVC_DESKTOP = 13,
    INIT_SVC_INPUT = 14,
    INIT_SVC_MOBILE_TELEPHONY = 30,
    INIT_SVC_DEVICE_POWER = 31,
    INIT_SVC_NOTES = BH_PROGRAM_NOTES,
    INIT_SVC_UPTIME = BH_PROGRAM_UPTIME,
    INIT_SVC_PICTURES = BH_PROGRAM_PICTURES,
    INIT_SVC_MONITOR = BH_PROGRAM_MONITOR,
    INIT_SVC_TERMINAL = BH_PROGRAM_TERMINAL,
    INIT_SVC_NATIVE_AI_DEMO = 32, /* not next to the programs, which get the numbers after the last one */
    // Add more as needed
} init_service_id_t;

typedef struct {
    init_service_id_t service_id;
    int status_code;
} init_launch_result_t;

typedef struct {
    uint64_t executable_handle;
    const char *module_name;
} bh_boot_executable_desc_t;

typedef struct init_service_desc_s {
    init_service_id_t id;
    const char *name;
    init_boot_class_t boot_class;
    uint32_t start_deadline_ms;
    uint32_t ready_deadline_ms;
    int (*start_fn)(void *ctx);      // legacy direct start
    bool (*probe_fn)(const init_boot_context_t *ctx); // updated
    int (*bootstrap_hint_fn)(const init_boot_context_t *ctx, init_launch_result_t *out);
    /* Compensates a successful start if a later required boot step fails. */
    int (*rollback_fn)(void *ctx);
    const init_service_id_t *deps;
    uint8_t dep_count;
    uint8_t retry_limit;
    init_service_policy_t policy; // leaving for compatibility for now
    bharat_init_profile_mask_t profile_mask;
    bharat_init_board_mask_t board_mask;
    bharat_init_personality_mask_t personality_mask;
    bharat_init_cap_mask_t required_caps;
    bh_boot_executable_desc_t executable_desc;
} init_service_desc_t;

/* For what start_fn has started with the process manager. The first is true once the program has
 * ended, and then nothing is left of it. The second ends it. */
bool init_program_has_ended(init_service_runtime_t *sr);
void init_program_stop(const init_service_runtime_t *sr);

// Generic manifest declaration
extern const init_service_desc_t g_init_manifest[];
extern const size_t g_init_manifest_count;

void init_grant_mobile_services_for_desktop(void);

#endif // BHARAT_INIT_MANIFEST_H
