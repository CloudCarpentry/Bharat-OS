#ifndef BHARAT_MACHINE_LINK_H
#define BHARAT_MACHINE_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/device/actuator.h>
#include <bharat/uapi/device/sensor.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/vm/memory.h>
#include <thread_user.h>

/*
 * How rt-supervisor connects the programs of a machine. Each program is started with nothing
 * but an endpoint, and gets what it needs in messages:
 *
 *   sensor hub          the registers of the sensor (read only), and who gets the samples
 *   machine controller  where its commands go
 *   actuator manager    the registers of the drive, and who may send commands
 *
 * The samples go one of two ways. The hub sends each one to the controller. Or, where the kernel takes
 * urgent requests first (BHARAT_IPC_URGENT_REQUESTS), the controller asks the hub for it, and other
 * programs can ask for the speed of the belt as well.
 *
 * Only the supervisor can send to a new program, so the sender of the first message is the
 * supervisor. The kernel says who sent a message; nothing in the message does.
 */

#define BH_MACHINE_REGISTERS_LENGTH 0x1000U
#define BH_MACHINE_REGISTERS_ADDRESS 0x6A000000U

/* The service ids of the programs, also the names of their modules */
#define BH_MACHINE_ID_SENSOR_HUB 21U
#define BH_MACHINE_ID_ACTUATOR_MANAGER 22U
#define BH_MACHINE_ID_CONTROLLER 23U
#define BH_MACHINE_ID_CONVEYOR 24U
#define BH_MACHINE_ID_SUPERVISOR 25U

/* One time budget, used by all of them. A command counts for as long as the sample that led
 * to it is not older than this. */
#define BH_MACHINE_CYCLE_TICKS 10U
#define BH_MACHINE_SAMPLE_AGE_NS (50ULL * 1000000ULL)
#define BH_MACHINE_COMMAND_AGE_NS (100ULL * 1000000ULL)
#define BH_MACHINE_REPORT_NS (50ULL * 1000000ULL)

typedef enum {
    BH_MACHINE_LINK_REGISTERS = 1, /* with a memory capability; value: a number of the program */
    BH_MACHINE_LINK_SEND_TO = 2,   /* with a send capability */
    BH_MACHINE_LINK_CONTROLLER = 3, /* value: the process that may send commands */
    BH_MACHINE_LINK_START = 4,     /* a person released the machine */
    BH_MACHINE_LINK_END = 5,       /* to machine_supervisor: end all programs and then yourself */
    BH_MACHINE_LINK_ASK = 6,       /* with a send capability: ask there for samples. value: the process */
    BH_MACHINE_LINK_SAMPLE = 7,    /* to the sensor hub, from whoever can send to it, with a right to
                                    * answer: what is the latest sample? */
    BH_MACHINE_LINK_BE_LATE = 8,   /* to the controller, for a test: compute for so many microseconds once,
                                    * at most BH_MACHINE_LATE_MAX_US */
} bh_machine_link_kind_t;

typedef struct {
    uint32_t version;
    uint32_t kind;
    uint64_t value;
} bh_machine_link_t;

#define BH_MACHINE_LINK_VERSION 1U
#define BH_MACHINE_LATE_MAX_US 50000U

/* The value of START for machine_supervisor, which gets it from init, once it has its budget */
#define BH_MACHINE_START_ONLY 0U
#define BH_MACHINE_START_AND_CHECK 1U /* breaks each part once */

/* What machine_supervisor says with READY, as the status */
#define BH_MACHINE_WAITS 0
#define BH_MACHINE_BELT_RUNS 1
#define BH_MACHINE_BELT_STANDS 2
#define BH_MACHINE_ENDED 3
#define BH_MACHINE_HELD_UP 4 /* a program used up its budget or the CPU was late, and the belt had to be
                                * released again */
_Static_assert(sizeof(bh_machine_link_t) == 16U, "machine link wire size");
_Static_assert(offsetof(bh_machine_link_t, value) == 8U, "machine link value offset");
/* The length of a message tells what it is */
_Static_assert(sizeof(bh_machine_link_t) != sizeof(bh_sensor_sample_t) &&
               sizeof(bh_machine_link_t) != sizeof(bh_actuator_command_t) &&
               sizeof(bh_actuator_command_t) != sizeof(bh_sensor_sample_t), "message lengths differ");

typedef union {
    bh_machine_link_t link;
    bh_sensor_sample_t sample;
    bh_actuator_command_t command;
} bh_machine_message_t;

/* What a program of a machine knows about itself */
typedef struct {
    uint32_t id;
    uint32_t process_cap;
    uint32_t receive_cap;
    uint32_t event_cap;
    uint64_t supervisor; /* 0 until its first message */
    uint64_t reported_ns;
    int32_t status; /* what it says with its next report */
} bh_machine_program_t;

static inline uint64_t bh_machine_now(void) {
    uint64_t now = 0;
    (void)bh_syscall(SYSCALL_TIME_GET, 1, (long)(uintptr_t)&now, 0, 0, 0, 0);
    return now;
}

static inline void bh_machine_report(bh_machine_program_t *self, uint32_t type, int32_t status) {
    const bh_bootstrap_service_event_t event = {.version = BH_BOOTSTRAP_SERVICE_ABI,
        .type = type, .service_id = self->id, .status = status};
    (void)ipc_endpoint_send(self->event_cap, &event, sizeof(event), 0, 0, 0);
}

static inline __attribute__((noreturn)) void bh_machine_stop(bh_machine_program_t *self, int32_t status) {
    bh_machine_report(self, BH_BOOTSTRAP_EVENT_FAILED, status);
    bh_process_exit(self->process_cap, status);
}

static inline bh_machine_program_t bh_machine_begin(const bharat_user_startup_t *startup) {
    if (!startup || startup->abi_version != 1U || startup->struct_size != sizeof(*startup)) {
        for (;;) (void)bh_syscall(SYSCALL_THREAD_EXIT, 1, 0, 0, 0, 0, 0);
    }
    return (bh_machine_program_t){.id = startup->bootstrap.flags,
        .process_cap = (uint32_t)startup->bootstrap.self_process_cap,
        .receive_cap = (uint32_t)startup->bootstrap.service_receive_endpoint,
        .event_cap = (uint32_t)startup->bootstrap.system_control_endpoint};
}

/* Tells the supervisor from time to time that the program still goes round its loop */
static inline void bh_machine_alive(bh_machine_program_t *self, uint64_t now_ns) {
    if (self->reported_ns != 0U && now_ns - self->reported_ns < BH_MACHINE_REPORT_NS) return;
    self->reported_ns = now_ns;
    bh_machine_report(self, BH_BOOTSTRAP_EVENT_READY, self->status);
    self->status = 0;
}

/* For a program with work in every period: that of this one is done. Sleeps until the next, or returns at
 * once if that has begun already, which the kernel counts as a missed deadline. False if the program has
 * no time budget, and then it has to wait in another way. */
static inline bool bh_machine_end_period(const bh_machine_program_t *self) {
    const long status = bh_shared_invoke(self->process_cap, BH_PROCESS_OP_END_PERIOD, 0, 0);
    return status == 0 || status == BH_ERR_TIMEOUT;
}

/* The length of the next message, or 0 if none came in time. *out_cap is a capability that
 * came with it, which the caller owns then, or 0. */
static inline uint32_t bh_machine_receive(bh_machine_program_t *self, uint64_t ticks,
                                          bh_machine_message_t *out, uint64_t *out_sender,
                                          uint32_t *out_cap) {
    bh_ipc_receive_envelope_v1_t envelope = {0};
    uint32_t length = 0;
    *out_cap = 0;
    *out_sender = 0;
    if (ipc_endpoint_receive_envelope(self->receive_cap, out, sizeof(*out), &length, ticks,
                                      &envelope) != 0) return 0;
    /* Only one is ever sent. A right to send arrives in the place for replies. */
    *out_cap = envelope.authority_cap != 0U ? envelope.authority_cap : envelope.reply_send_cap;
    *out_sender = envelope.sender_pid;
    if (self->supervisor == 0U) self->supervisor = envelope.sender_pid;
    return length;
}

/* Whether the message is from the supervisor and connects or starts something */
static inline bool bh_machine_is_link(const bh_machine_program_t *self, const bh_machine_message_t *message,
                                      uint32_t length, uint64_t sender) {
    return length == sizeof(message->link) && sender != 0U && sender == self->supervisor &&
           message->link.version == BH_MACHINE_LINK_VERSION;
}

/* Who asks the sensor hub, and the endpoint of its own where it waits for the answer */
typedef struct {
    uint32_t hub_cap;
    uint32_t answer_cap;
    uint32_t receive_cap;
} bh_machine_asker_t;

static inline bool bh_machine_ask(const bh_machine_asker_t *asker, uint64_t ticks, bh_sensor_sample_t *out,
                                  uint64_t *out_sender) {
    const bh_machine_link_t request = {.version = BH_MACHINE_LINK_VERSION, .kind = BH_MACHINE_LINK_SAMPLE};
    bh_ipc_receive_envelope_v1_t envelope = {0};
    uint32_t length = 0;
    /* An answer that came too late for the last request */
    while (ipc_endpoint_receive(asker->receive_cap, out, sizeof(*out), &length, 0, 0) == 0) {}
    bharat_sys_endpoint_call_args_t args = {.send_cap = asker->hub_cap, .payload_ptr = (uintptr_t)&request,
        .payload_len = sizeof(request), .reply_cap_to_send = asker->answer_cap,
        .reply_cap_send_rights = BH_CAP_RIGHT_ENDPOINT_SEND, .recv_cap = asker->receive_cap,
        .send_timeout_ticks = ticks, .receive_timeout_ticks = ticks, .out_payload_ptr = (uintptr_t)out,
        .out_payload_capacity = sizeof(*out), .out_len_ptr = (uintptr_t)&length,
        .out_envelope_ptr = (uintptr_t)&envelope};
    if (ipc_endpoint_call(&args) != 0 || length != sizeof(*out)) return false;
    *out_sender = envelope.sender_pid;
    return true;
}

#endif
