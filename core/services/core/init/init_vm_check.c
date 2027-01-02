#include "init_vm_check.h"
#include <stdbool.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/bootstrap/vm_test_client.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/uapi/system/memory.h>
#include <bharat/vm/client.h>
#include <executable_check.h>
#include <libc_check.h>
#include <service_identity_check.h>
#include <thread_check.h>
#include <bharat/namesvc/client.h>
#include <ipc_user.h>
#if defined(BHARAT_RESPONSE_BENCHMARK)
#include "response_bench.h"
#endif
#if defined(BHARAT_SMP_BENCHMARK)
#include "program_bench.h"
#endif

/* Inside the user range of every build with address translation */
#define CHECK_ADDRESS 0x60000000ULL
#define CHECK_LENGTH 0x3000ULL
#define CHECK_ROUNDS 20U
/* More programs than vm_manager could serve, or one CPU could hold, if any left something
 * behind */
#define END_ROUNDS 40U
#define END_TICKS 5000U
#define MEMORY_ROUNDS 8U

#define EXPECT(step, condition)                                                        \
    do {                                                                               \
        if (!(condition)) return step;                                                 \
    } while (0)

/* One life of an address space. Returns NULL, or the step that went wrong. */
static const char *check_space(const bh_vm_client_t *client) {
    bh_vm_space_handle_t space = 0;
    bh_vm_region_handle_t region = 0;
    bh_vm_region_handle_t other = 0;
    uint32_t memory = 0;
    bh_vm_query_response_v1_t found = {0};

    EXPECT("MEMORY_CREATE", bh_memory_create(CHECK_LENGTH, &memory) == 0);
    EXPECT("CREATE", bh_vm_space_create(client, BH_VM_PROFILE_MMU, &space) == 0);
    EXPECT("MAP", bh_vm_region_map(client, space, CHECK_ADDRESS, CHECK_LENGTH,
                                   BH_VM_PROT_READ | BH_VM_PROT_WRITE, memory, &region) == 0);
    EXPECT("QUERY", bh_vm_region_query(client, space, region, &found) == 0 &&
                        found.vaddr == CHECK_ADDRESS && found.size == CHECK_LENGTH &&
                        found.protection == (BH_VM_PROT_READ | BH_VM_PROT_WRITE));
    EXPECT("MAP_MORE_THAN_THE_MEMORY",
           bh_vm_region_map(client, space, CHECK_ADDRESS + CHECK_LENGTH, CHECK_LENGTH + 0x1000U,
                            BH_VM_PROT_READ, memory, &other) != 0);
    EXPECT("MAP_AN_ENDPOINT",
           bh_vm_region_map(client, space, CHECK_ADDRESS + CHECK_LENGTH, 0x1000U,
                            BH_VM_PROT_READ, (uint32_t)client->service, &other) != 0);
    EXPECT("PROTECT", bh_vm_region_protect(client, space, region, BH_VM_PROT_READ) == 0 &&
                          bh_vm_region_query(client, space, region, &found) == 0 &&
                          found.protection == BH_VM_PROT_READ);
    EXPECT("UNMAP", bh_vm_region_unmap(client, space, region) == 0 &&
                        bh_vm_region_query(client, space, region, &found) != 0);

    /* Taking the memory back must end the mapping, whatever the service does */
    EXPECT("MAP_AGAIN", bh_vm_region_map(client, space, CHECK_ADDRESS, CHECK_LENGTH,
                                         BH_VM_PROT_READ, memory, &region) == 0);
    EXPECT("MEMORY_CLOSE", bh_memory_close(memory) == 0 && bh_memory_close(memory) != 0 &&
                               bh_vm_region_query(client, space, region, &found) != 0);
    EXPECT("DESTROY", bh_vm_space_destroy(client, space) == 0 &&
                          bh_vm_space_destroy(client, space) != 0);
    return NULL;
}

/* Whether the kernel accepts address as a buffer to write a result to */
static bool kernel_writes_to(uint64_t address) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    const bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
        .struct_size = sizeof(request), .length = 0x1000U};
    bharat_sys_cap_invoke_args_t args = {
        .cap_id = (uint32_t)startup->bootstrap.self_process_cap, .opcode = BH_MEMORY_OP_CREATE,
        .arg0 = (uintptr_t)&request, .arg1 = (uintptr_t)address};
    if (bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0) != 0)
        return false;
    const volatile bh_memory_result_t *result = (volatile bh_memory_result_t *)args.arg1;
    return bh_memory_close(result->memory_cap) == 0;
}

/* The program lends its own address space, and uses the memory that is mapped into it. */
static const char *check_own_space(const bh_vm_client_t *client) {
    static volatile uint32_t in_image = 1U;
    bh_vm_space_handle_t space = 0;
    bh_vm_region_handle_t region = 0;
    bh_vm_region_handle_t other = 0;
    uint32_t memory = 0;
    bh_vm_query_response_v1_t found = {0};
    const uint64_t rw = BH_VM_PROT_READ | BH_VM_PROT_WRITE;
    volatile uint32_t *words = (volatile uint32_t *)(uintptr_t)CHECK_ADDRESS;
    const uint32_t count = (uint32_t)(CHECK_LENGTH / sizeof(uint32_t));

    EXPECT("OWN_MEMORY", bh_memory_create(CHECK_LENGTH, &memory) == 0);
    EXPECT("OWN_ATTACH", bh_vm_space_attach_own(client, &space) == 0);
    EXPECT("OWN_MAP", bh_vm_region_map(client, space, CHECK_ADDRESS, CHECK_LENGTH, rw, memory,
                                       &region) == 0);
    for (uint32_t i = 0; i < count; ++i) {
        EXPECT("OWN_ZEROED", words[i] == 0U);
        words[i] = i ^ 0xA5A50000U;
    }
    EXPECT("OWN_SYSCALL", kernel_writes_to(CHECK_ADDRESS + 0x2000U));

    /* The image is not the service's to replace or to change */
    const uint64_t image_page = (uint64_t)(uintptr_t)&in_image & ~0xFFFULL;
    EXPECT("OWN_IMAGE", bh_vm_region_map(client, space, image_page, 0x1000U, rw, memory,
                                         &other) != 0 && in_image == 1U);

    EXPECT("OWN_PROTECT", bh_vm_region_protect(client, space, region, BH_VM_PROT_READ) == 0 &&
                              bh_vm_region_query(client, space, region, &found) == 0 &&
                              found.protection == BH_VM_PROT_READ);
    for (uint32_t i = 0; i < 0x2000U / sizeof(uint32_t); ++i) EXPECT("OWN_KEPT", words[i] == (i ^ 0xA5A50000U));
    EXPECT("OWN_READ_ONLY", !kernel_writes_to(CHECK_ADDRESS));
    EXPECT("OWN_UNMAP", bh_vm_region_unmap(client, space, region) == 0 &&
                            bh_vm_region_query(client, space, region, &found) != 0);

    /* The same memory again: its contents belong to the capability, not to the mapping */
    EXPECT("OWN_MAP_AGAIN", bh_vm_region_map(client, space, CHECK_ADDRESS, CHECK_LENGTH, rw,
                                             memory, &region) == 0 &&
                                words[1] == (1U ^ 0xA5A50000U));
    EXPECT("OWN_MEMORY_CLOSE", bh_memory_close(memory) == 0 &&
                                   bh_vm_region_query(client, space, region, &found) != 0 &&
                                   !kernel_writes_to(CHECK_ADDRESS));

    /* Giving the space back ends what is still mapped, and nothing else */
    EXPECT("OWN_LAST", bh_memory_create(CHECK_LENGTH, &memory) == 0 &&
                           bh_vm_region_map(client, space, CHECK_ADDRESS + CHECK_LENGTH,
                                            CHECK_LENGTH, rw, memory, &region) == 0);
    EXPECT("OWN_DESTROY", bh_vm_space_destroy(client, space) == 0 &&
                              bh_vm_space_destroy(client, space) != 0 &&
                              !kernel_writes_to(CHECK_ADDRESS + CHECK_LENGTH) &&
                              in_image == 1U);
    EXPECT("OWN_CLOSE", bh_memory_close(memory) == 0);
    return NULL;
}

/* The service stops at its limit for one client, and serves it again below that. */
static const char *check_limit(const bh_vm_client_t *client) {
    bh_vm_space_handle_t spaces[CHECK_ROUNDS];
    uint32_t count = 0;
    while (count < CHECK_ROUNDS &&
           bh_vm_space_create(client, BH_VM_PROFILE_MMU, &spaces[count]) == 0) ++count;
    EXPECT("LIMIT", count > 0U && count < CHECK_ROUNDS);
    while (count > 0U) EXPECT("LIMIT_DESTROY",
                              bh_vm_space_destroy(client, spaces[--count]) == 0);
    EXPECT("LIMIT_CREATE", bh_vm_space_create(client, BH_VM_PROFILE_MMU, &spaces[0]) == 0 &&
                               bh_vm_space_destroy(client, spaces[0]) == 0);
    return NULL;
}

static void report(const char *failed, const char *passed) {
    if (!failed) {
        bharat_runtime_log(passed);
        return;
    }
    bharat_runtime_log("USER_INIT: VM_CLIENT_FAILED ");
    bharat_runtime_log(failed);
    bharat_runtime_log("\n");
}

/* init is no service, so it gets no name, whatever capability it has */
static bool name_is_refused(void) {
    uint32_t send = 0, receive = 0;
    if (ipc_endpoint_create(&send, &receive) != 0) return false;
    const bool refused = namesvc_register("init", 0U, send, 1U, 0U) == BHARAT_IPC_STATUS_ERR_PERM;
    return ipc_endpoint_close(send) == 0 && ipc_endpoint_close(receive) == 0 && refused;
}

void init_check_vm_manager(void) {
    bh_vm_client_t client;
    const char *failed = bh_vm_client_open(&client) == 0 ? NULL : "OPEN";
    if (!failed && !name_is_refused()) failed = "NAME_WITHOUT_SERVICE";
    /* Often enough to run out of capabilities or memory if a round leaves any behind */
    for (uint32_t round = 0; round < CHECK_ROUNDS && !failed; ++round) {
        failed = check_space(&client);
    }
    const char *own_failed = failed;
    for (uint32_t round = 0; round < CHECK_ROUNDS && !own_failed; ++round) {
        own_failed = check_own_space(&client);
    }
    if (!failed) failed = check_limit(&client);
    bh_vm_client_close(&client);
    report(failed, "USER_INIT: VM_CLIENT_OK\n");
    if (!failed) report(own_failed, "USER_INIT: OWN_SPACE_OK\n");
}

static long invoke_process(uint32_t cap, uint32_t op, uintptr_t arg0, void *result) {
    bharat_sys_cap_invoke_args_t args = {.cap_id = cap, .opcode = op, .arg0 = arg0,
                                         .arg1 = (uintptr_t)result};
    return bharat_syscall(BH_SYS_CAPABILITY_INVOKE, (uintptr_t)&args, 0, 0, 0, 0, 0);
}

static void sleep_ticks(uint32_t ticks) {
    bharat_syscall(BH_SYS_SCHED_SLEEP, ticks, 0, 0, 0, 0, 0);
}

/* The nth CPU that runs programs, counted around */
static uint32_t nth_cpu(uint64_t online, uint32_t n) {
    uint32_t count = 0;
    for (uint32_t cpu = 0; cpu < 32U; ++cpu) count += (uint32_t)((online >> cpu) & 1U);
    n = count != 0U ? n % count : 0U;
    for (uint32_t cpu = 0; cpu < 32U; ++cpu) {
        if ((online & (1ULL << cpu)) != 0U && n-- == 0U) return cpu;
    }
    return 0U;
}

/* Launches a program and waits until it reports READY */
static const char *start_program(uint32_t namesvc_cap, uint32_t mode, uint32_t cpu,
                                 uint64_t *last_id, bh_bootstrap_launch_result_t *program) {
    bh_bootstrap_service_event_t event = {0};
    uint32_t tick = 0;

    EXPECT("END_LAUNCH", bharat_bootstrap_launch(BH_VM_TEST_CLIENT_MODULE, mode, namesvc_cap, 0U,
                                                 BH_BOOTSTRAP_ON_CPU(cpu), program) == 0);
    EXPECT("END_ID_REUSED", program->process_id != *last_id);
    *last_id = program->process_id;
    const uint32_t limit = mode >= BH_VM_TEST_CLIENT_BENCHMARK ? 12U * END_TICKS : END_TICKS;
    while (bharat_bootstrap_poll(program->event_receive_cap, &event) != 0) {
        EXPECT("END_NO_REPORT", ++tick < limit);
        sleep_ticks(1U);
    }
    EXPECT("END_REPORT", event.type == BH_BOOTSTRAP_EVENT_READY);
    return NULL;
}

/* Ends a program that reported READY, or waits until it ended itself */
static const char *end_program(const bh_bootstrap_launch_result_t *program, uint32_t mode,
                               uint32_t delay) {
    bh_bootstrap_service_event_t event = {0};
    bh_process_image_result_t info = {0};
    uint32_t tick = 0;

    if (mode == BH_VM_TEST_CLIENT_EXIT || mode == BH_VM_TEST_CLIENT_CRASH ||
        mode == BH_VM_TEST_CLIENT_MANY) {
        while (invoke_process(program->process_cap, BH_PROCESS_OP_QUERY, 0U, &info) == 0) {
            EXPECT("END_BY_ITSELF", ++tick < END_TICKS);
            sleep_ticks(1U);
        }
    } else if (delay != 0U) {
        sleep_ticks(delay);
    }
    /* A report after READY says what went wrong */
    EXPECT("END_FAILED_STEP", bharat_bootstrap_poll(program->event_receive_cap, &event) != 0);

    EXPECT("END_CLOSE", ipc_endpoint_close(program->service_send_cap) == 0);
    while (invoke_process(program->process_cap, BH_PROCESS_OP_TERMINATE, 0U, NULL) != 0) {
        EXPECT("END_TERMINATE", ++tick < END_TICKS);
        sleep_ticks(1U);
    }
    while (invoke_process(program->process_cap, BH_PROCESS_OP_REAP, 0U, NULL) != 0) {
        EXPECT("END_REAP", ++tick < END_TICKS);
        sleep_ticks(1U);
    }
    EXPECT("END_STALE", invoke_process(program->process_cap, BH_PROCESS_OP_QUERY, 0U, &info) != 0 &&
                            invoke_process(program->process_cap, BH_ENDPOINT_OP_PROBE, 0U, NULL) != 0);
    EXPECT("END_EVENT_CLOSE", ipc_endpoint_close(program->event_receive_cap) == 0);
    return NULL;
}

/* One program that lends its space and is ended, or ends itself, meanwhile */
static const char *end_one_program(uint32_t namesvc_cap, uint32_t mode, uint32_t cpu,
                                   uint32_t delay, uint64_t *last_id) {
    bh_bootstrap_launch_result_t program = {0};
    const char *failed = start_program(namesvc_cap, mode, cpu, last_id, &program);
    return failed ? failed : end_program(&program, mode, delay);
}

static void log_step(int32_t step) {
    char text[] = "USER_INIT: MEMORY_FAILED step 000\n";
    char *digits = &text[sizeof(text) - 5U];
    for (uint32_t i = 3U; i > 0U; --i, step /= 10) digits[i - 1U] = (char)('0' + step % 10);
    bharat_runtime_log(text);
}

/* Returns the step that failed, or NULL */
static const char *check_memory_once(uint32_t namesvc_cap, uint32_t mode, uint32_t cpu,
                                     int32_t (*run_parent)(const bh_share_parent_t *)) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    bh_bootstrap_launch_result_t program = {0};
    bh_bootstrap_service_event_t event = {0};
    uint32_t tick = 0;

    EXPECT("SHARE_LAUNCH", bharat_bootstrap_launch(BH_VM_TEST_CLIENT_MODULE,
                                                   mode, namesvc_cap,
                                                   /* it starts programs itself */
                                                   mode == BH_VM_TEST_CLIENT_GREEDY ? 1U : 0U,
                                                   BH_BOOTSTRAP_ON_CPU(cpu), &program) == 0);
    const bh_share_parent_t parent = {
        .self_process_cap = (uint32_t)startup->bootstrap.self_process_cap,
        .process_cap = program.process_cap, .event_cap = program.event_receive_cap,
        .send_cap = program.service_send_cap, .online = startup->bootstrap.online_core_mask,
        .child_home = cpu};
    const int32_t step = run_parent(&parent);
    if (step != 0) {
        log_step(step);
        if (bharat_bootstrap_poll(program.event_receive_cap, &event) == 0)
            bh_share_child_failed_step = event.status;
        if (bh_share_child_failed_step != 0) log_step(bh_share_child_failed_step);
        return "MEMORY";
    }
    EXPECT("SHARE_CLOSE", ipc_endpoint_close(program.service_send_cap) == 0);
    while (invoke_process(program.process_cap, BH_PROCESS_OP_REAP, 0U, NULL) != 0) {
        EXPECT("SHARE_REAP", ++tick < END_TICKS);
        sleep_ticks(1U);
    }
    EXPECT("SHARE_EVENT_CLOSE", ipc_endpoint_close(program.event_receive_cap) == 0);
    return NULL;
}

static const char *check_memory(uint32_t namesvc_cap, uint32_t mode,
                                int32_t (*run_parent)(const bh_share_parent_t *)) {
    const uint64_t online = bharat_runtime_get_startup()->bootstrap.online_core_mask;
    const char *failed = NULL;
    for (uint32_t round = 0; round < MEMORY_ROUNDS && !failed; ++round)
        failed = check_memory_once(namesvc_cap, mode, nth_cpu(online, round), run_parent);
    return failed;
}

void init_check_shared_memory(uint32_t namesvc_cap) {
    report(check_memory(namesvc_cap, BH_VM_TEST_CLIENT_SHARE, bh_share_run_parent),
           "USER_INIT: SHARED_MEMORY_OK\n");
}

void init_check_memory_limit(uint32_t namesvc_cap) {
    report(check_memory(namesvc_cap, BH_VM_TEST_CLIENT_GREEDY, bh_limit_run_parent),
           "USER_INIT: MEMORY_LIMIT_OK\n");
}

void init_check_private_memory(uint32_t namesvc_cap) {
    report(check_memory(namesvc_cap, BH_VM_TEST_CLIENT_PRIVATE, bh_private_run_parent),
           "USER_INIT: PRIVATE_MEMORY_OK\n");
}

void init_check_threads(uint32_t namesvc_cap) {
    report(check_memory(namesvc_cap, BH_VM_TEST_CLIENT_THREADS, bh_thread_run_parent),
           "USER_INIT: THREADS_OK\n");
}

void init_check_libc(uint32_t namesvc_cap) {
    report(check_memory(namesvc_cap, BH_VM_TEST_CLIENT_LIBC, bh_libc_run_parent),
           "USER_INIT: LIBC_OK\n");
}

void init_check_service_identity(void) {
    const bharat_bootstrap_info_t *boot = &bharat_runtime_get_startup()->bootstrap;
    const bh_identity_parent_t self = {.bootstrap_cap = (uint32_t)boot->bootstrap_cap,
        .boot_session = boot->boot_session_id, .online = boot->online_core_mask,
        .module = BH_VM_TEST_CLIENT_MODULE, .service_id = BH_VM_TEST_CLIENT_IDENTITY};
    const int32_t step = bh_identity_check(&self);
    if (step != 0) {
        log_step(step);
        if (bh_share_child_failed_step != 0) log_step(bh_share_child_failed_step);
    }
    report(step == 0 ? NULL : "SERVICE_IDENTITY", "USER_INIT: SERVICE_IDENTITY_OK\n");
}

void init_check_executables(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    const int32_t step = bh_executable_check((uint32_t)startup->bootstrap.bootstrap_cap,
                                             (uint32_t)startup->bootstrap.self_process_cap,
                                             BH_VM_TEST_CLIENT_MODULE);
    if (step != 0) log_step(step);
    report(step == 0 ? NULL : "EXECUTABLES", "USER_INIT: EXECUTABLES_OK\n");
}

#if defined(BHARAT_INIT_CHECK_LINUX_PROGRAM)
#if defined(BHARAT_LINUX_BENCHMARK)
#define LINUX_ROUNDS 1U
#define LINUX_HOME(online, round) 0U /* as a launcher that does not care */
#define LINUX_HELLO_SUCCESS 42
#define LINUX_PROGRAMS_AT_ONCE 1U
#else
#define LINUX_ROUNDS 4U
#define LINUX_HOME(online, round) BH_BOOTSTRAP_ON_CPU(nth_cpu(online, round)) /* also reserved ones */
#define LINUX_HELLO_SUCCESS 42 /* SUCCESS in linux_hello/main.c */
#define LINUX_PROGRAMS_AT_ONCE 2U /* on one CPU, so that it switches between them */
#endif

#if defined(BHARAT_LINUX_BENCHMARK)
#define LINUX_END_TICKS (48U * END_TICKS) /* it takes 110 seconds on a slow machine */
#else
/* Two programs with many checks take 8 seconds, and 20 if the machine has much else to do */
#define LINUX_END_TICKS (12U * END_TICKS)
#endif

#define LINUX_MODULE "services/linux_hello"

static long create_executable(uint32_t kind, const char *module, uint32_t *cap) {
    bh_executable_request_t request = {.version = BH_EXECUTABLE_ABI_VERSION,
        .struct_size = sizeof(request), .source = BH_EXECUTABLE_FROM_MODULE, .kind = kind};
    for (uint32_t i = 0; module[i] != 0; ++i) request.name[i] = module[i];
    return bh_executable_create((uint32_t)bharat_runtime_get_startup()->bootstrap.bootstrap_cap,
                                &request, cap);
}

/* The program under two paths. The capability for the second one is taken back. */
static const char *offer_to_linux_program(uint32_t image, uint32_t program) {
    static const char *const bad_paths[] = {"", "bin/x", "/bin/../x", "/bin/"};
    uint32_t other = 0;
    EXPECT("LINUX_OFFER", bh_executable_offer(program, image, "/bin/linux_hello") == 0);
    EXPECT("LINUX_OFFER_TWICE",
           bh_executable_offer(program, image, "/bin/linux_hello") == BH_ERR_BAD_STATE);
    for (uint32_t i = 0; i < sizeof(bad_paths) / sizeof(bad_paths[0]); ++i)
        EXPECT("LINUX_OFFER_PATH",
               bh_executable_offer(program, image, bad_paths[i]) == BH_ERR_INVALID_ARGUMENT);
    EXPECT("LINUX_NATIVE", create_executable(BH_EXECUTABLE_NATIVE, BH_VM_TEST_CLIENT_MODULE,
                                             &other) == 0 &&
                               bh_executable_offer(program, other, "/bin/native") ==
                                   BH_ERR_INVALID_ARGUMENT &&
                               invoke_process(other, BH_CAP_OP_CLOSE, 0U, NULL) == 0);
    EXPECT("LINUX_OTHER_IMAGE",
           create_executable(BH_EXECUTABLE_LINUX, LINUX_MODULE, &other) == 0 &&
               bh_executable_offer(program, other, "/bin/taken-back") == 0 &&
               invoke_process(other, BH_CAP_OP_CLOSE, 0U, NULL) == 0);
    EXPECT("LINUX_CLOSED", bh_executable_offer(program, other, "/bin/closed") != 0);
    return NULL;
}

/* Every second program is copied at once and may not change it. The others may choose. */
static const char *choose_copies(uint32_t program, uint32_t number) {
    const uint32_t self = (uint32_t)bharat_runtime_get_startup()->bootstrap.self_process_cap;
    uint32_t choices = BH_COPY_MAY(BH_COPY_AUTOMATIC) | BH_COPY_MAY(BH_COPY_AT_ONCE);
    EXPECT("LINUX_COPY_VALUE",
           bh_executable_copied_by(program, 3U, 0U) == BH_ERR_INVALID_ARGUMENT &&
               bh_executable_copied_by(program, BH_COPY_SHARED, 8U) == BH_ERR_INVALID_ARGUMENT);
    EXPECT("LINUX_COPY_SELF", bh_executable_copied_by(self, BH_COPY_AT_ONCE, 0U) != 0);
    /* A build without copy-on-write refuses to share, also as a choice */
    const long shares = bh_executable_copied_by(program, BH_COPY_SHARED, 0U);
    EXPECT("LINUX_COPY_SHARED", shares == 0 || shares == BH_ERR_NOT_SUPPORTED);
    if (shares == 0) choices |= BH_COPY_MAY(BH_COPY_SHARED);
    EXPECT("LINUX_COPY_CHOICE",
           bh_executable_copied_by(program, BH_COPY_AUTOMATIC, BH_COPY_MAY(BH_COPY_SHARED)) == shares);
    EXPECT("LINUX_COPY", number % 2U == 0U
                             ? bh_executable_copied_by(program, BH_COPY_AUTOMATIC, choices) == 0
                             : bh_executable_copied_by(program, BH_COPY_AT_ONCE, 0U) == 0);
    return NULL;
}

/* on_cpu is BH_BOOTSTRAP_ON_CPU(), or 0 to let the kernel choose */
static const char *start_linux_program(uint32_t authority, uint32_t image, uint32_t on_cpu,
                                       uint32_t number, bh_process_image_result_t *program) {
    bh_executable_start_t request = {
        .version = BH_EXECUTABLE_ABI_VERSION, .struct_size = sizeof(request),
        .executable_cap = image, .priority = BH_PROGRAM_PRIORITY, .name = "linux_hello_0"};
    request.name[sizeof("linux_hello_0") - 2U] = (char)('0' + number);
    /* More than for a normal program is what it may choose itself: here SCHED_FIFO 1 to 3 */
    if (number % 2U != 0U && !BH_BUDGET_REQUIRED) request.priority += 3U;
    EXPECT("LINUX_CREATE", invoke_process(authority, BH_BOOTSTRAP_OP_START_EXECUTABLE | on_cpu,
                                          (uintptr_t)&request, program) == 0);
    const char *failed = offer_to_linux_program(image, program->process_cap);
    if (!failed) failed = choose_copies(program->process_cap, number);
    if (failed) return failed;
    EXPECT("LINUX_START",
           invoke_process(program->process_cap, BH_PROCESS_OP_START, 0U, NULL) == 0);
    EXPECT("LINUX_COPY_LATE", bh_executable_copied_by(program->process_cap, BH_COPY_AUTOMATIC, 0U) ==
                                  BH_ERR_BAD_STATE);
    return NULL;
}

static const char *run_linux_programs(uint32_t authority, uint32_t image,
                                      uint32_t on_cpu, uint32_t round) {
    bh_process_image_result_t programs[LINUX_PROGRAMS_AT_ONCE] = {0};
    const char *failed = NULL;
    uint32_t tick = 0;
    for (uint32_t i = 0; i < LINUX_PROGRAMS_AT_ONCE && !failed; ++i)
        failed = start_linux_program(authority, image, on_cpu,
                                     round * LINUX_PROGRAMS_AT_ONCE + i, &programs[i]);
    for (uint32_t i = 0; i < LINUX_PROGRAMS_AT_ONCE && !failed; ++i) {
        bh_process_exit_t ended = {0};
        while (invoke_process(programs[i].process_cap, BH_PROCESS_OP_QUERY_EXIT, 0U, &ended) == 0 &&
               ended.reason == BH_PROCESS_RUNS) {
            EXPECT("LINUX_END", ++tick < LINUX_END_TICKS);
            sleep_ticks(1U);
        }
        EXPECT("LINUX_STATUS", ended.reason == BH_PROCESS_EXITED &&
                               ended.status == LINUX_HELLO_SUCCESS);
        EXPECT("LINUX_REAP",
               invoke_process(programs[i].process_cap, BH_PROCESS_OP_REAP, 0U, NULL) == 0);
    }
    return failed;
}

void init_check_linux_program(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    const uint32_t authority = (uint32_t)startup->bootstrap.bootstrap_cap;
    uint32_t image = 0;
    const char *failed = create_executable(BH_EXECUTABLE_LINUX, LINUX_MODULE, &image) == 0 ? NULL : "LINUX_IMAGE";
    for (uint32_t round = 0; round < LINUX_ROUNDS && !failed; ++round)
        failed = run_linux_programs(authority, image,
                                    LINUX_HOME(startup->bootstrap.online_core_mask, round), round);
    if (!failed && invoke_process(image, BH_CAP_OP_CLOSE, 0U, NULL) != 0) failed = "LINUX_CLOSE";
    report(failed, "USER_INIT: LINUX_PROGRAM_OK\n");
}
#endif

#if defined(BHARAT_SMP_BENCHMARK)
/* The program that measures has its home on CPU 1, and namesvc on CPU 0 */
static const struct {
    uint32_t load; /* what the other programs do */
    uint32_t cpus; /* one of them on each of these CPUs */
} g_load_cases[] = {
    /* in the order of g_under_load in smp_bench_user.c */
    {BH_VM_TEST_CLIENT_LOAD_ASK, 0x0U},     {BH_VM_TEST_CLIENT_LOAD_ASK, 0x4U},
    {BH_VM_TEST_CLIENT_LOAD_ASK, 0xCU},     {BH_VM_TEST_CLIENT_LOAD_ASK, 0xDU},
    {BH_VM_TEST_CLIENT_LOAD_COMPUTE, 0x1U}, {BH_VM_TEST_CLIENT_LOAD_COMPUTE, 0x2U},
    {BH_VM_TEST_CLIENT_LOAD_COMPUTE, 0x0U}, {BH_VM_TEST_CLIENT_LOAD_COMPUTE, 0x2U},
    {BH_VM_TEST_CLIENT_LOAD_COMPUTE, 0x4U},
};
#define LOAD_CPUS 4U

static const char *measure_under_load(uint32_t namesvc_cap, uint32_t number, uint64_t *last_id) {
    bh_bootstrap_launch_result_t programs[LOAD_CPUS] = {0};
    const uint32_t load = g_load_cases[number].load;
    const uint32_t cpus = g_load_cases[number].cpus;
    const char *failed = NULL;

    for (uint32_t cpu = 0; cpu < LOAD_CPUS && !failed; ++cpu) {
        if ((cpus & (1U << cpu)) != 0U)
            failed = start_program(namesvc_cap, load, cpu, last_id, &programs[cpu]);
    }
    if (!failed)
        failed = end_one_program(namesvc_cap, BH_VM_TEST_CLIENT_UNDER_LOAD + number, 1U, 0U,
                                 last_id);
    for (uint32_t cpu = 0; cpu < LOAD_CPUS && !failed; ++cpu) {
        if ((cpus & (1U << cpu)) != 0U) failed = end_program(&programs[cpu], load, 0U);
    }
    return failed;
}

/* The program that measures runs on CPU 1, and the one that answers it there or on CPU 2 */
static const char *measure_shared_word(uint32_t namesvc_cap, uint32_t other_cpu,
                                       uint64_t *last_id) {
    const uint32_t self = (uint32_t)bharat_runtime_get_startup()->bootstrap.self_process_cap;
    const uint32_t modes[2] = {BH_VM_TEST_CLIENT_SHARED_ANSWER,
                               BH_VM_TEST_CLIENT_SHARED_ASK + other_cpu};
    bh_bootstrap_launch_result_t programs[2] = {0};
    bh_bootstrap_service_event_t event = {0};
    const uint32_t word = 0U;
    uint32_t memory = 0U;
    uint32_t length = 0U;
    const char *failed = NULL;
    EXPECT("BENCH_MEMORY", bh_shared_create(self, 0x1000U, &memory) == 0);
    for (uint32_t i = 0; i < 2U && !failed; ++i) {
        uint32_t lent = 0U;
        failed = start_program(namesvc_cap, modes[i], i == 0U ? 1U + other_cpu : 1U, last_id,
                               &programs[i]);
        if (failed) return failed;
        EXPECT("BENCH_DERIVE", bh_shared_derive(memory, 0U, &lent) == 0);
        EXPECT("BENCH_SEND", bh_shared_send(programs[i].service_send_cap, lent, &word,
                                            sizeof(word), END_TICKS) == 0);
    }
    EXPECT("BENCH_SHARED", ipc_endpoint_receive(programs[1].event_receive_cap, &event, sizeof(event),
                                                &length, 12U * END_TICKS, NULL) == 0 &&
                               event.type == BH_BOOTSTRAP_EVENT_READY);
    /* The one that answers still waits, and may report that this ended */
    EXPECT("BENCH_CLOSE", bh_shared_close(memory) == 0);
    failed = end_program(&programs[1], modes[1], 0U);
    if (failed) return failed;
    EXPECT("BENCH_LAST_WAIT", ipc_endpoint_receive(programs[0].event_receive_cap, &event,
                                                   sizeof(event), &length, END_TICKS, NULL) == 0);
    return end_program(&programs[0], modes[0], 0U);
}

void init_run_benchmark(uint32_t namesvc_cap) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    const uint64_t online = startup ? startup->bootstrap.online_core_mask : 1U;
    const char *failed = NULL;
    uint64_t last_id = 0;
    /* namesvc has its home on the first CPU */
    for (uint32_t cpu = 0; cpu < 2U && ((online >> cpu) & 1U) != 0U && !failed; ++cpu) {
        failed = end_one_program(namesvc_cap, BH_VM_TEST_CLIENT_BENCHMARK, cpu, 0U, &last_id);
        if (!failed) failed = program_bench_run(namesvc_cap, cpu);
    }
    if ((online & 0xFU) == 0xFU) {
        for (uint32_t i = 0; i < sizeof(g_load_cases) / sizeof(g_load_cases[0]) && !failed; ++i)
            failed = measure_under_load(namesvc_cap, i, &last_id);
        for (uint32_t i = 0; i < 2U && !failed; ++i)
            failed = measure_shared_word(namesvc_cap, i, &last_id);
    }
    report(failed, "USER_INIT: BENCHMARK_OK\n");
}
#endif

#if defined(BHARAT_RESPONSE_BENCHMARK)
static bool launch_response(uint32_t cpu, bh_share_parent_t *out) {
    bh_bootstrap_launch_result_t program = {0};
    if (bharat_bootstrap_launch(BH_VM_TEST_CLIENT_MODULE, BH_VM_TEST_CLIENT_RESPONSE, 0U, 0U,
                                BH_BOOTSTRAP_ON_CPU(cpu), &program) != 0) return false;
    *out = (bh_share_parent_t){.process_cap = program.process_cap,
        .event_cap = program.event_receive_cap, .send_cap = program.service_send_cap,
        .child_home = cpu};
    return true;
}

static bool end_response(const bh_share_parent_t *parent) {
    const bh_bootstrap_launch_result_t program = {.process_cap = parent->process_cap,
        .event_receive_cap = parent->event_cap, .service_send_cap = parent->send_cap};
    return end_program(&program, BH_VM_TEST_CLIENT_RESPONSE, 0U) == NULL;
}

void init_run_response_benchmark(void) {
    const bharat_bootstrap_info_t *boot = &bharat_runtime_get_startup()->bootstrap;
    const response_parent_t parent = {.self_process_cap = (uint32_t)boot->self_process_cap,
        .bootstrap_cap = (uint32_t)boot->bootstrap_cap, .online = boot->online_core_mask,
        .launch = launch_response, .end = end_response};
    response_run_parent(&parent);
}
#endif

void init_check_lent_space_ends(uint32_t namesvc_cap) {
    static const uint32_t modes[BH_VM_TEST_CLIENT_MODES] = {
        BH_VM_TEST_CLIENT_EXIT, BH_VM_TEST_CLIENT_BUSY, BH_VM_TEST_CLIENT_CRASH,
        BH_VM_TEST_CLIENT_WAIT};
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    const uint64_t online = startup ? startup->bootstrap.online_core_mask : 0U;
    const char *failed = online != 0U ? NULL : "END_STARTUP";
    uint64_t last_id = 0;
    for (uint32_t round = 0; round < END_ROUNDS && !failed; ++round) {
        const uint32_t turn = round / BH_VM_TEST_CLIENT_MODES;
        failed = end_one_program(namesvc_cap, modes[round % BH_VM_TEST_CLIENT_MODES],
                                 nth_cpu(online, turn), turn, &last_id);
    }
    /* Programs that need more capabilities than a table has at first, on two CPUs */
    for (uint32_t turn = 0; turn < 2U && !failed; ++turn)
        failed = end_one_program(namesvc_cap, BH_VM_TEST_CLIENT_MANY, nth_cpu(online, turn), 0U,
                                 &last_id);
    /* The service has given up what it held for them, and still works */
    bh_vm_client_t client;
    if (!failed && bh_vm_client_open(&client) != 0) failed = "END_OPEN";
    if (!failed) {
        failed = check_limit(&client);
        if (!failed) failed = check_own_space(&client);
        bh_vm_client_close(&client);
    }
    report(failed, "USER_INIT: LENT_SPACE_ENDED_OK\n");
}
