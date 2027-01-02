#ifndef BHARAT_SERVICE_IDENTITY_CHECK_H
#define BHARAT_SERVICE_IDENTITY_CHECK_H

#include <bharat/uapi/capability/rights.h>
#include <shared_memory_check.h>

/*
 * Who a program is, as the kernel tells the ones that it writes to (ADR-056). Programs are
 * started two at a time on all CPUs, ended and started again. Each must be told apart from every
 * other one and from the one that it replaces, whatever it says about itself. Both sides are
 * here, because init and rt-supervisor each start another program for this. The programs also ask
 * the kernel whether a capability that they get names an object that they hold.
 */

#define BH_IDENTITY_MSG_GO 51U
#define BH_IDENTITY_PAIRS 4U

static BH_SHARE_CALL int bh_identity_invoke(uint32_t cap, uint32_t op, const void *in, void *out) {
    return bh_shared_invoke(cap, op, in, out);
}

/* Whether the presented capability names the object of the other one and has this right */
static BH_SHARE_CALL int bh_identity_same(uint32_t own, uint32_t presented, uint64_t right) {
    const bh_cap_same_object_t request = {.version = BH_CAP_SAME_OBJECT_VERSION,
        .struct_size = sizeof(request), .presented_cap = presented, .required_rights = right};
    return bh_identity_invoke(own, BH_CAP_OP_SAME_OBJECT, &request, 0);
}

static BH_SHARE_CALL bool bh_identity_send(uint32_t send_cap, uint32_t ticks, uint32_t cap, uint32_t rights) {
    const uint32_t word = BH_IDENTITY_MSG_GO;
    return ipc_endpoint_send(send_cap, &word, sizeof(word), ticks, cap, rights) == 0;
}

static BH_SHARE_CALL bool bh_identity_receive(uint32_t receive_cap, void *message, uint32_t size,
                                       bh_ipc_receive_envelope_v1_t *envelope) {
    uint32_t length = 0;
    return ipc_endpoint_receive_envelope(receive_cap, message, size, &length, 2U * BH_SHARE_TICKS,
                                         envelope) == 0 && length == size;
}

static inline bool bh_identity_has(const bh_ipc_receive_envelope_v1_t *envelope, uint64_t fields) {
    return (envelope->valid_fields & fields) == fields;
}

#define BH_IDENTITY_SENDER (BH_IPC_ENVELOPE_F_SENDER_PID | BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT | \
                            BH_IPC_ENVELOPE_F_BOOT_SESSION)

/* ---- The program that is started ---- */

/* Whether the program can learn its own identity without trusting anybody, and pass on the right
 * to receive only if it made the endpoint itself. Returns the step that failed, or 0. */
static inline int32_t bh_identity_ask_kernel(const bh_share_child_t *self, uint64_t boot_session) {
    uint32_t send = 0, receive = 0, word = 0;
    bh_ipc_receive_envelope_v1_t envelope = {0};
    if (ipc_endpoint_create(&send, &receive) != 0) return 110;
    if (!bh_identity_send(send, 0, 0, 0) ||
        !bh_identity_receive(receive, &word, sizeof(word), &envelope)) return 111;
    if (!bh_identity_has(&envelope, BH_IDENTITY_SENDER | BH_IPC_ENVELOPE_F_SERVICE_INCARNATION) ||
        envelope.service_incarnation_id != envelope.sender_process_object_id ||
        envelope.boot_session_id != boot_session) return 112;

    if (bh_identity_send(send, 0, self->receive_cap, BH_CAP_RIGHT_ENDPOINT_RECEIVE)) return 113;
    if (!bh_identity_send(send, 0, receive, BH_CAP_RIGHT_ENDPOINT_RECEIVE) ||
        !bh_identity_receive(receive, &word, sizeof(word), &envelope)) return 114;
    const uint32_t passed_on = envelope.authority_cap != 0U ? envelope.authority_cap : envelope.reply_send_cap;
    /* It arrived under another name, from a program that could have sent any capability */
    if (bh_identity_same(send, passed_on, BH_CAP_RIGHT_ENDPOINT_RECEIVE) != 0 ||
        bh_identity_same(receive, passed_on, BH_CAP_RIGHT_ENDPOINT_SEND) != BH_ERR_ACCESS_DENIED ||
        bh_identity_same(self->receive_cap, passed_on, BH_CAP_RIGHT_ENDPOINT_RECEIVE) !=
            BH_ERR_ACCESS_DENIED) return 117;
    if (passed_on == 0U || ipc_endpoint_close(passed_on) != 0) return 115;
    if (bh_identity_same(send, passed_on, BH_CAP_RIGHT_ENDPOINT_RECEIVE) != BH_ERR_ACCESS_DENIED ||
        bh_identity_same(passed_on, receive, BH_CAP_RIGHT_ENDPOINT_RECEIVE) != BH_ERR_BAD_CAPABILITY ||
        bh_identity_invoke(send, BH_CAP_OP_SAME_OBJECT, 0, 0) != BH_ERR_FAULT) return 118;
    if (ipc_endpoint_close(send) != 0 || ipc_endpoint_close(receive) != 0) return 116;
    return 0;
}

/* Returns the step that failed, and never returns if all is well: the parent ends it. */
static inline int32_t bh_identity_run_child(const bh_share_child_t *self, uint64_t boot_session) {
    uint32_t message = 0;
    bh_ipc_receive_envelope_v1_t envelope = {0};
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    /* The first program is no service, whatever it starts */
    if (!bh_identity_receive(self->receive_cap, &message, sizeof(message), &envelope) ||
        message != BH_IDENTITY_MSG_GO) return 102;
    if (!bh_identity_has(&envelope, BH_IDENTITY_SENDER) || envelope.boot_session_id != boot_session ||
        bh_identity_has(&envelope, BH_IPC_ENVELOPE_F_SERVICE_INCARNATION)) return 103;
    const int32_t step = bh_identity_ask_kernel(self, boot_session);
    if (step != 0) return step;
    /* Nobody becomes another service by asking for it */
    if (bh_identity_invoke(self->process_cap, BH_PROCESS_OP_START, (const void *)(uintptr_t)self->event_cap,
                         (void *)1) == 0) return 104;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, (int32_t)BH_IDENTITY_MSG_GO)) return 105;
    for (;;) bh_share_sleep();
}

/* ---- The program that starts it ---- */

typedef struct {
    uint32_t bootstrap_cap;
    uint64_t boot_session;
    uint64_t online; /* CPUs that run programs */
    const char *module;
    uint32_t service_id; /* makes the module call bh_identity_run_child() */
} bh_identity_parent_t;

/* Counted around. Without a division, which a small ARM program does not have */
static inline uint32_t bh_identity_nth_cpu(uint64_t online, uint32_t n) {
    for (uint32_t cpu = 0; (uint32_t)online != 0U; cpu = (cpu + 1U) & 31U) {
        if ((online & (1ULL << cpu)) != 0U && n-- == 0U) return cpu;
    }
    return 0U;
}

static BH_SHARE_CALL bool bh_identity_launch(const bh_identity_parent_t *p, uint32_t cpu,
                                      bh_bootstrap_launch_result_t *out) {
    bh_bootstrap_launch_request_t request = {.version = BH_BOOTSTRAP_SERVICE_ABI,
        .service_id = p->service_id};
    for (uint32_t i = 0; i + 1U < sizeof(request.module_name) && p->module[i]; ++i)
        request.module_name[i] = p->module[i];
    return bh_identity_invoke(p->bootstrap_cap, BH_BOOTSTRAP_OP_LAUNCH | BH_BOOTSTRAP_ON_CPU(cpu),
                            &request, out) == 0;
}

static BH_SHARE_CALL bool bh_identity_is(uint32_t process_cap, uint64_t id) {
    return bh_identity_invoke(process_cap, BH_PROCESS_OP_IS, (const void *)(uintptr_t)(uint32_t)id,
                            (void *)(uintptr_t)(uint32_t)(id >> 32)) == 0;
}

/* Whether the next report is from this program, as the kernel says and not the report */
static BH_SHARE_CALL bool bh_identity_reports(const bh_identity_parent_t *p,
                                       const bh_bootstrap_launch_result_t *program, int32_t step) {
    bh_bootstrap_service_event_t event = {0};
    bh_ipc_receive_envelope_v1_t envelope = {0};
    if (!bh_identity_receive(program->event_receive_cap, &event, sizeof(event), &envelope)) return false;
    if (event.type != BH_BOOTSTRAP_EVENT_READY) bh_share_child_failed_step = event.status;
    return event.type == BH_BOOTSTRAP_EVENT_READY && event.status == step &&
           bh_identity_has(&envelope, BH_IDENTITY_SENDER | BH_IPC_ENVELOPE_F_SERVICE_INCARNATION) &&
           envelope.sender_process_object_id == program->process_id &&
           envelope.service_incarnation_id == program->process_id &&
           envelope.boot_session_id == p->boot_session;
}

/* Ends the program and keeps the capability to its endpoint, as a client would */
static BH_SHARE_CALL bool bh_identity_end(const bh_bootstrap_launch_result_t *program) {
    if (bh_identity_invoke(program->process_cap, BH_PROCESS_OP_TERMINATE, 0, 0) != 0) return false;
    for (uint32_t tick = 0; bh_identity_invoke(program->process_cap, BH_PROCESS_OP_REAP, 0, 0) != 0; ++tick) {
        if (tick == BH_SHARE_TICKS) return false;
        bh_share_sleep();
    }
    const bool gone = !bh_identity_send(program->service_send_cap, 0, 0, 0) &&
                      !bh_identity_is(program->process_cap, program->process_id);
    (void)ipc_endpoint_close(program->service_send_cap); /* mostly it went with the program */
    return gone && ipc_endpoint_close(program->event_receive_cap) == 0;
}

/* Returns 0, or the step that failed */
static inline int32_t bh_identity_check(const bh_identity_parent_t *p) {
    uint64_t last = 0;
    if (p->boot_session == 0U) return 131;
    for (uint32_t pair = 0; pair < BH_IDENTITY_PAIRS; ++pair) {
        bh_bootstrap_launch_result_t programs[2] = {0};
        for (uint32_t i = 0; i < 2U; ++i) {
            if (!bh_identity_launch(p, bh_identity_nth_cpu(p->online, pair + i), &programs[i])) return 132;
            /* It grows, so it was never that of an earlier program */
            if (programs[i].process_id <= last) return 133;
            if (!bh_identity_is(programs[i].process_cap, programs[i].process_id) ||
                bh_identity_is(programs[i].process_cap, last)) return 134;
            last = programs[i].process_id;
            /* It runs as what it was launched as */
            if (bh_identity_invoke(programs[i].process_cap, BH_PROCESS_OP_START,
                                 (const void *)(uintptr_t)programs[i].service_send_cap, (void *)1) == 0 ||
                bh_identity_invoke(programs[i].process_cap, BH_PROCESS_OP_START, 0, (void *)1) !=
                    BH_ERR_INVALID_ARGUMENT) return 135;
        }
        /* Two programs of one module are two objects */
        if (bh_identity_same(programs[0].process_cap, programs[0].process_cap,
                             BH_CAP_RIGHT_PROCESS_MANAGE) != 0 ||
            bh_identity_same(programs[0].process_cap, programs[1].process_cap,
                             BH_CAP_RIGHT_PROCESS_MANAGE) != BH_ERR_ACCESS_DENIED) return 140;
        for (uint32_t i = 0; i < 2U; ++i) {
            if (!bh_identity_reports(p, &programs[i], 0)) return 136;
            if (!bh_identity_send(programs[i].service_send_cap, BH_SHARE_TICKS, 0, 0)) return 137;
            if (!bh_identity_reports(p, &programs[i], (int32_t)BH_IDENTITY_MSG_GO)) return 138;
        }
        if (!bh_identity_end(&programs[0]) || !bh_identity_end(&programs[1])) return 139;
    }
    return 0;
}

#endif /* BHARAT_SERVICE_IDENTITY_CHECK_H */
