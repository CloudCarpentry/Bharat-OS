#include "actuator_policy.h"
#include <conveyor_registers.h>
#include <machine_link.h>

/* The actuator manager of the static runtime: one drive, which one program may command. It
 * starts in the safe state, and goes back there when commands stop, are too old, or ask for
 * it. Only the supervisor can release it again. */

#define DRIVE 1U
/* Who sent a message, in the numbers of the policy */
#define SUPERVISOR 1U
#define CONTROLLER 2U

static bh_conveyor_drive_t *g_drive;

static int write_drive(uint32_t actuator, float output, bool safe, void *context) {
    (void)actuator;
    (void)context;
    if (g_drive == NULL) return safe ? 0 : -1; /* nobody has written to the drive yet: it is off */
    const uint32_t power = safe ? 0U : (uint32_t)(output * (float)BH_CONVEYOR_FULL_DRIVE);
    __atomic_store_n(&g_drive->power, power, __ATOMIC_RELEASE);
    return __atomic_load_n(&g_drive->power, __ATOMIC_ACQUIRE) == power ? 0 : -1;
}

void _start(const bharat_user_startup_t *startup) {
    bh_machine_program_t self = bh_machine_begin(startup);
    static bh_act_policy_mgr_t policy;
    const bh_act_caller_t supervisor = {.caller_id = SUPERVISOR,
        .rights = BH_ACT_RIGHT_REGISTER | BH_ACT_RIGHT_SAFE_STATE | BH_ACT_RIGHT_FAULT_ADMIN};
    const bh_act_caller_t controller = {.caller_id = CONTROLLER,
        .rights = BH_ACT_RIGHT_OWN | BH_ACT_RIGHT_CONTROL | BH_ACT_RIGHT_SAFE_STATE};
    const bh_act_policy_cfg_t drive = {.min_output = 0.0f, .max_output = 1.0f, .safe_output = 0.0f,
        .max_rate_per_sec = 2.0f, .max_rate_interval_ns = 2ULL * BH_MACHINE_CYCLE_TICKS * 1000000ULL,
        .heartbeat_timeout_ns = BH_MACHINE_COMMAND_AGE_NS, .exclusive_ownership = true};
    bh_act_policy_init(&policy, write_drive, NULL);
    if (bh_act_policy_register(&policy, &supervisor, DRIVE, "belt", BH_ACT_KIND_MOTOR, &drive) != BH_ACT_OK ||
        bh_act_policy_acquire(&policy, &controller, DRIVE, bh_machine_now()) != BH_ACT_OK ||
        bh_act_policy_enter_safe_state(&policy, &supervisor, DRIVE, BH_ACT_FAULT_REQUESTED) != BH_ACT_OK)
        bh_machine_stop(&self, 2);
    const bh_act_slot_t *state = bh_act_policy_get(&policy, DRIVE);

    uint64_t controller_process = 0;
    for (;;) {
        bh_machine_message_t message;
        uint64_t sender = 0;
        uint32_t cap = 0;
        const uint32_t length = bh_machine_receive(&self, BH_MACHINE_CYCLE_TICKS, &message, &sender, &cap);
        const uint64_t now = bh_machine_now();
        if (bh_machine_is_link(&self, &message, length, sender)) {
            void *address = NULL;
            if (message.link.kind == BH_MACHINE_LINK_REGISTERS && g_drive == NULL) {
                if (bh_shared_map(self.process_cap, cap, BH_MACHINE_REGISTERS_ADDRESS,
                                  BH_MACHINE_REGISTERS_LENGTH, BH_VM_PROT_READ | BH_VM_PROT_WRITE,
                                  &address) != 0) bh_machine_stop(&self, 3);
                g_drive = address;
                cap = 0;
                (void)bh_act_policy_enter_safe_state(&policy, &supervisor, DRIVE, BH_ACT_FAULT_REQUESTED);
            } else if (message.link.kind == BH_MACHINE_LINK_CONTROLLER && controller_process == 0U) {
                controller_process = message.link.value;
            } else if (message.link.kind == BH_MACHINE_LINK_START) {
                (void)bh_act_policy_clear_fault(&policy, &supervisor, DRIVE);
            }
        } else if (length == sizeof(message.command) && sender != 0U && sender == controller_process &&
                   message.command.abi_version == BH_ACTUATOR_ABI_VERSION) {
            const bh_actuator_command_t *command = &message.command;
            if (command->flags == BH_ACTUATOR_COMMAND_NORMALIZED) {
                (void)bh_act_policy_command(&policy, &controller, DRIVE,
                    bh_act_policy_ramp(&policy, DRIVE, command->value, now), now,
                    (command->request_id < now ? command->request_id : now) + BH_MACHINE_COMMAND_AGE_NS);
            } else if (!state->fault_latched) {
                /* To go off, or something that this drive does not know */
                (void)bh_act_policy_enter_safe_state(&policy, &controller, DRIVE, BH_ACT_FAULT_REQUESTED);
            }
        }
        if (cap != 0U) (void)ipc_endpoint_close(cap);

        (void)bh_act_policy_tick(&policy, now);
        if (g_drive != NULL) __atomic_fetch_add(&g_drive->alive, 1U, __ATOMIC_RELEASE);
        bh_machine_alive(&self, now);
    }
}
