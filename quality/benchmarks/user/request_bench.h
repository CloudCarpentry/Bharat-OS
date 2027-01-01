#ifndef BHARAT_REQUEST_BENCH_H
#define BHARAT_REQUEST_BENCH_H

#include <bharat/uapi/capability/rights.h>

/*
 * How long a program with a real-time priority waits for the answer of a service, which has a lower
 * one: alone, with a program between the two priorities on the CPU of the service, and with three
 * others that ask the same service all the time. Each time the service is on the CPU of the caller and
 * then on another. ADR-062 says what shall change. Part of response_bench.h, which includes this.
 */
#define REQUEST_SAMPLES 200U
#define REQUEST_OTHERS 3U
#define REQUEST_OTHERS_CPU 3U
#define REQUEST_CASES 6U
#define REQUEST_SERVICE_PRIORITY (RESPONSE_PRIORITY - 6U)
#define REQUEST_MIDDLE_PRIORITY (RESPONSE_PRIORITY - 3U)
/* In each period, where the system has budgets. Who pays for the requests gets the time for them, so that
 * the sum on the CPU of the service is the same either way. */
#define REQUEST_CALLER_US 2000U
#if defined(BH_RESPONSE_CALLER_PAYS)
#define REQUEST_LENT_US 4000U /* on the CPU of the service, which may also be that of the caller */
#define REQUEST_SERVICE_US 1000U
#else
#define REQUEST_LENT_US 2000U
#define REQUEST_SERVICE_US 3000U
#endif
#define REQUEST_MIDDLE_US 3000U
#define REQUEST_MIDDLE_STEPS 30U /* more than its budget, but not without a pause in a system that has none */

enum { REQUEST_ALONE, REQUEST_MIDDLE, REQUEST_MANY, REQUEST_KINDS };
static const char *const g_request_cases[REQUEST_CASES] = {
    "request.same_cpu.alone", "request.same_cpu.middle", "request.same_cpu.others",
    "request.other_cpu.alone", "request.other_cpu.middle", "request.other_cpu.others"};

static inline int32_t request_serve(uint32_t receive_cap) {
    uint32_t message = 0, length = 0;
    bh_ipc_receive_envelope_v1_t envelope = {0};
    long status = ipc_endpoint_receive_envelope(receive_cap, &message, sizeof(message), &length,
                                                UINT64_MAX, &envelope);
    for (;;) {
        /* The program that asked has ended, and the right to answer it with that */
        while (status == BH_ERR_INTERNAL)
            status = ipc_endpoint_receive_envelope(receive_cap, &message, sizeof(message), &length,
                                                   UINT64_MAX, &envelope);
        if (status != 0) return 251;
        if (length != sizeof(message) || envelope.reply_send_cap == 0U) return 252;
        response_compute();
        const uint32_t answer = message + 1U;
        bharat_sys_endpoint_call_args_t args = {.flags = BH_ENDPOINT_CALL_F_ANSWER,
            .send_cap = envelope.reply_send_cap, .payload_ptr = (uintptr_t)&answer,
            .payload_len = sizeof(answer), .recv_cap = receive_cap,
            .receive_timeout_ticks = UINT64_MAX, .out_payload_ptr = (uintptr_t)&message,
            .out_payload_capacity = sizeof(message), .out_len_ptr = (uintptr_t)&length,
            .out_envelope_ptr = (uintptr_t)&envelope};
        status = ipc_endpoint_call(&args);
    }
}

typedef struct {
    uint32_t service;
    uint32_t reply_send;
    uint32_t reply_receive;
} request_client_t;

static inline bool request_ask(const request_client_t *client, uint32_t number) {
    uint32_t answer = 0, length = 0;
    bh_ipc_receive_envelope_v1_t envelope = {0};
    bharat_sys_endpoint_call_args_t args = {.send_cap = client->service,
        .payload_ptr = (uintptr_t)&number, .payload_len = sizeof(number),
        .reply_cap_to_send = client->reply_send,
        .reply_cap_send_rights = BH_CAP_RIGHT_ENDPOINT_SEND,
        .recv_cap = client->reply_receive, .send_timeout_ticks = RESPONSE_TICKS,
        .receive_timeout_ticks = RESPONSE_TICKS, .out_payload_ptr = (uintptr_t)&answer,
        .out_payload_capacity = sizeof(answer), .out_len_ptr = (uintptr_t)&length,
        .out_envelope_ptr = (uintptr_t)&envelope};
    return ipc_endpoint_call(&args) == 0 && length == sizeof(answer) && answer == number + 1U;
}

/* Returns the step that failed, or 0 when the urgent caller has all its samples */
static inline int32_t request_run_child(uint32_t task, uint32_t which, uint32_t cap, uint32_t home) {
    if (task == RESPONSE_MSG_MIDDLE) {
        for (;;) {
            for (uint32_t i = 0; i < REQUEST_MIDDLE_STEPS; ++i) response_compute();
            bh_share_sleep();
        }
    }
    if (cap == 0U || which >= REQUEST_CASES) return 254;
    if (task == RESPONSE_MSG_SERVICE) return request_serve(cap);
    request_client_t client = {.service = cap};
    if (ipc_endpoint_create(&client.reply_send, &client.reply_receive) != 0) return 255;
    if (task == RESPONSE_MSG_ASKS_ALWAYS) {
        for (uint32_t i = 0;; ++i) {
            if (!request_ask(&client, i)) return 256;
        }
    }
    for (uint32_t i = 0; i < REQUEST_SAMPLES; ++i) {
        /* Not always at the same place in the periods of the others */
        (void)bh_syscall(SYSCALL_SCHED_SLEEP, 1 + (long)(i * 5U % 7U), 0, 0, 0, 0, 0);
        const uint64_t begin = response_now();
        if (!request_ask(&client, i)) return 257;
        g_response_samples[i] = response_now() - begin;
    }
    bench_report(g_request_cases[which], home, g_response_samples, REQUEST_SAMPLES);
    bench_report_tail(g_request_cases[which], home, g_response_samples, REQUEST_SAMPLES);
    return 0;
}

/* ---- The program that starts the others ---- */

static inline bool request_start(const response_parent_t *parent, uint32_t cpu, uint32_t priority,
                                 uint32_t budget_us, bh_share_parent_t *out) {
    if (!parent->launch(cpu, out)) return false;
    const long given = response_give_budget(out, budget_us);
    if (given != 0 && (BH_BUDGET_REQUIRED || given != BH_ERR_NOT_SUPPORTED)) return false;
    return response_place(out, priority) && bh_share_child_says(out, 0U);
}

static inline bool request_tell(const bh_share_parent_t *to, uint32_t task, uint32_t which,
                                uint32_t cap, uint32_t rights) {
    const uint32_t message = RESPONSE_IN_PHASE(task, which);
    return ipc_endpoint_send(to->send_cap, &message, sizeof(message), BH_SHARE_TICKS, cap, rights) == 0;
}

static inline int32_t request_measure(const response_parent_t *parent, uint32_t which) {
    const uint32_t cpu = which < REQUEST_KINDS ? RESPONSE_CPU : RESPONSE_CPU + 1U;
    const uint32_t kind = which % REQUEST_KINDS;
    const uint32_t may_ask = BH_CAP_RIGHT_ENDPOINT_SEND;
    bh_share_parent_t service, caller, others[REQUEST_OTHERS];
    uint32_t send_cap = 0, receive_cap = 0, count = 0;
    if (ipc_endpoint_create(&send_cap, &receive_cap) != 0) return 1;
    if (!request_start(parent, cpu, REQUEST_SERVICE_PRIORITY, REQUEST_SERVICE_US, &service)) return 2;
    if (!request_tell(&service, RESPONSE_MSG_SERVICE, which, receive_cap,
                      BH_CAP_RIGHT_ENDPOINT_RECEIVE)) return 3;
    const bool same_cpu = cpu == RESPONSE_CPU;
    if (!request_start(parent, RESPONSE_CPU, RESPONSE_PRIORITY,
                       same_cpu ? REQUEST_LENT_US : REQUEST_CALLER_US, &caller)) return 4;
    /* So much it can lend the service there, if the system has that */
    const long given = same_cpu ? 0 : response_give_budget_on(&caller, cpu, REQUEST_LENT_US);
    if (given != 0 && given != BH_ERR_NOT_SUPPORTED) return 15;
    if (kind == REQUEST_MIDDLE) {
        if (!request_start(parent, cpu, REQUEST_MIDDLE_PRIORITY, REQUEST_MIDDLE_US, &others[count])) return 5;
        if (!request_tell(&others[count++], RESPONSE_MSG_MIDDLE, which, 0U, 0U)) return 6;
    }
    while (kind == REQUEST_MANY && count < REQUEST_OTHERS) {
        if (!parent->launch(REQUEST_OTHERS_CPU, &others[count]) ||
            !bh_share_child_says(&others[count], 0U)) return 7;
        if (!response_place(&others[count], RESPONSE_LOAD_PRIORITY) &&
            !response_place(&others[count], BH_PROCESS_PRIORITY_BACKGROUND)) return 8;
        if (!request_tell(&others[count++], RESPONSE_MSG_ASKS_ALWAYS, which, send_cap, may_ask)) return 9;
    }
    if (!request_tell(&caller, RESPONSE_MSG_CALLER, which, send_cap, may_ask)) return 10;
    if (!response_done(&caller, RESPONSE_IN_PHASE(RESPONSE_MSG_CALLER, which))) return 11;
    while (count != 0U) {
        bh_bootstrap_service_event_t event = {0};
        uint32_t length = 0;
        --count;
        if (ipc_endpoint_receive(others[count].event_cap, &event, sizeof(event), &length, 0, 0) == 0) {
            bh_share_child_failed_step = event.status;
            return 12; /* it gave up, so the caller was not disturbed all the time */
        }
        if (!parent->end(&others[count])) return 13;
    }
    return parent->end(&caller) && parent->end(&service) && ipc_endpoint_close(send_cap) == 0 &&
           ipc_endpoint_close(receive_cap) == 0 ? 0 : 14;
}

static inline int32_t request_measure_all(const response_parent_t *parent) {
    for (uint32_t which = 0; which < REQUEST_CASES; ++which) {
        const int32_t step = request_measure(parent, which);
        if (step != 0) return 20 * (int32_t)which + step;
    }
    return 0;
}

#endif
