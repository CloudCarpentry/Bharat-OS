/* SPDX-License-Identifier: MIT */
/* The programs that the desktop asks init to start after the boot */
#include "../../../core/services/core/init/init_runtime.h"
#include <bharat/uapi/syscall/bh_syscall_status.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>

#define SECOND UINT64_C(1000000000)

static uint64_t now;
static unsigned launched[INIT_SERVICE_ID_MAX], stopped;
static bool ended, launch_fails;
/* What the endpoint of each service holds */
static bh_bootstrap_service_event_t waiting[INIT_SERVICE_ID_MAX];

static void send(uint32_t from, uint32_t type, int32_t status) {
    assert(waiting[from].type == 0U);
    waiting[from] = (bh_bootstrap_service_event_t){
        .version = BH_BOOTSTRAP_SERVICE_ABI, .type = type, .service_id = from, .status = status};
}
static int launch(void *ctx) {
    init_service_runtime_t *sr = ctx;
    const uint32_t id = (uint32_t)sr->desc->id;
    ++launched[id];
    if (launch_fails) return -EIO;
    sr->launch.event_receive_cap = id;
    sr->process_handle = 100U + id;
    ended = false;
    waiting[id] = (bh_bootstrap_service_event_t){0};
    send(id, BH_BOOTSTRAP_EVENT_BOUND, 0);
    return 0;
}

#define SERVICE(service, kind, ...)                                                             \
    {.id = service, .name = #service, .boot_class = kind, .start_fn = launch,                   \
     .policy = INIT_SERVICE_OPTIONAL, .ready_deadline_ms = 5000,                                \
     .profile_mask = BHARAT_INIT_PROFILE_DESKTOP, .board_mask = BHARAT_INIT_BOARD_ANY,          \
     .personality_mask = BHARAT_INIT_PERSONALITY_ANY, __VA_ARGS__}
static const init_service_id_t after_desktop[] = {INIT_SVC_DESKTOP};
const init_service_desc_t g_init_manifest[] = {
    SERVICE(INIT_SVC_NAMESVC, BOOT_CLASS_CORE, .deps = NULL),
    SERVICE(INIT_SVC_DESKTOP, BOOT_CLASS_CORE, .deps = NULL),
    SERVICE(INIT_SVC_NOTES, BOOT_CLASS_ON_REQUEST, .deps = after_desktop, .dep_count = 1),
    SERVICE(INIT_SVC_UPTIME, BOOT_CLASS_ON_REQUEST, .deps = after_desktop, .dep_count = 1),
};
const size_t g_init_manifest_count = sizeof(g_init_manifest) / sizeof(g_init_manifest[0]);

void bharat_runtime_log(const char *msg) { (void)msg; }
int bharat_sched_yield(void) { return 0; }
int bharat_runtime_now_ns(uint64_t *out) { *out = now; return 0; }
int init_handoff_to_supervisor(const init_boot_context_t *ctx, struct init_runtime_s *rt) {
    (void)ctx; (void)rt; assert(0); return -EIO;
}
int bharat_bootstrap_poll(uint32_t cap, bh_bootstrap_service_event_t *event) {
    if (waiting[cap].type == 0U) return BH_ERR_TRY_AGAIN;
    *event = waiting[cap];
    waiting[cap].type = 0U;
    if (event->type == BH_BOOTSTRAP_EVENT_BOUND) send(cap, BH_BOOTSTRAP_EVENT_READY, 0);
    return 0;
}
bool init_program_has_ended(init_service_runtime_t *sr) {
    assert(sr->process_handle == 100U + (uint32_t)sr->desc->id);
    if (ended) sr->process_handle = 0;
    return ended;
}
void init_program_stop(const init_service_runtime_t *sr) {
    assert(sr->desc->id == INIT_SVC_NOTES);
    ++stopped;
}

static void serve(uint64_t duration) {
    for (const uint64_t end = now + duration; now < end;) {
        const uint32_t ms = init_runtime_serve_desktop();
        assert(ms == 100U);
        now += ms * UINT64_C(1000000);
    }
}
static void ask(int32_t program) {
    send(INIT_SVC_DESKTOP, BH_BOOTSTRAP_EVENT_START_PROGRAM, program);
    serve(SECOND / 5U);
}

int main(void) {
    assert(init_runtime_serve_desktop() == 1000U); /* there is no desktop yet */
    init_boot_context_t ctx = {.profile = INIT_PROFILE_DESKTOP};
    assert(init_runtime_run(&ctx) == INIT_RUNTIME_RETAINED);
    assert(launched[INIT_SVC_DESKTOP] == 1U && launched[INIT_SVC_NOTES] == 0U);
    serve(5U * SECOND);
    assert(launched[INIT_SVC_NOTES] == 0U);

    /* Only programs of the manifest that are marked for it, and only in this way */
    static const int32_t refused[] = {0, -1, INIT_SVC_NAMESVC, INIT_SVC_DESKTOP, INIT_SVC_PICTURES,
                                      INIT_SERVICE_ID_MAX, INT32_MAX, INT32_MIN};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) ask(refused[i]);
    send(INIT_SVC_DESKTOP, BH_BOOTSTRAP_EVENT_READY, INIT_SVC_NOTES);
    serve(SECOND);
    send(INIT_SVC_DESKTOP, BH_BOOTSTRAP_EVENT_START_PROGRAM, INIT_SVC_NOTES);
    waiting[INIT_SVC_DESKTOP].service_id = INIT_SVC_UPTIME;
    serve(SECOND);
    for (size_t i = 0; i < INIT_SERVICE_ID_MAX; ++i)
        assert(launched[i] == (i == INIT_SVC_NAMESVC || i == INIT_SVC_DESKTOP ? 1U : 0U));

    ask(INIT_SVC_NOTES);
    assert(launched[INIT_SVC_NOTES] == 1U && launched[INIT_SVC_UPTIME] == 0U);
    serve(10U * SECOND);
    assert(launched[INIT_SVC_NOTES] == 1U && stopped == 0U);

    /* It ends, by itself or by a fault, and can be started again as often as the user likes */
    for (unsigned i = 0; i < 100U; ++i) {
        ended = true;
        serve(SECOND);
        assert(launched[INIT_SVC_NOTES] == 1U + i);
        ask(INIT_SVC_NOTES);
        assert(launched[INIT_SVC_NOTES] == 2U + i);
    }
    /* The user starts it again before the old one has quite ended */
    serve(SECOND);
    ask(INIT_SVC_NOTES);
    serve(SECOND);
    assert(launched[INIT_SVC_NOTES] == 101U && stopped == 0U);
    ended = true;
    serve(SECOND);
    assert(launched[INIT_SVC_NOTES] == 102U && stopped == 0U);
    /* An old one that does not end is stopped, and then replaced */
    serve(SECOND);
    ask(INIT_SVC_NOTES);
    serve(2U * SECOND);
    assert(stopped == 0U);
    serve(2U * SECOND);
    assert(stopped != 0U && launched[INIT_SVC_NOTES] == 102U);
    ended = true;
    serve(SECOND);
    assert(launched[INIT_SVC_NOTES] == 103U);

    /* A failed start is forgotten, and the next request tries again */
    ended = true;
    serve(SECOND);
    launch_fails = true;
    ask(INIT_SVC_NOTES);
    serve(5U * SECOND);
    assert(launched[INIT_SVC_NOTES] == 104U);
    launch_fails = false;
    ask(INIT_SVC_NOTES);
    assert(launched[INIT_SVC_NOTES] == 105U);

    /* One that never says that it is ready is stopped after its deadline */
    ended = true;
    serve(SECOND);
    stopped = 0U;
    send(INIT_SVC_DESKTOP, BH_BOOTSTRAP_EVENT_START_PROGRAM, INIT_SVC_NOTES);
    while (launched[INIT_SVC_NOTES] == 105U) serve(SECOND / 10U);
    waiting[INIT_SVC_NOTES].type = 0U;
    serve(4U * SECOND);
    assert(stopped == 0U);
    serve(2U * SECOND);
    assert(stopped != 0U);
    ended = true;
    serve(SECOND);
    ask(INIT_SVC_NOTES);
    assert(launched[INIT_SVC_NOTES] == 107U);
    puts("Program start tests passed");
    return 0;
}
