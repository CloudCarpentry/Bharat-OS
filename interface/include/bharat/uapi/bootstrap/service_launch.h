#ifndef BHARAT_BOOTSTRAP_SERVICE_LAUNCH_H
#define BHARAT_BOOTSTRAP_SERVICE_LAUNCH_H
#include <stdint.h>
#include <stddef.h>

/* Operations of the existing CAPABILITY_INVOKE syscall, not syscall numbers. */
#define BH_BOOTSTRAP_OP_LAUNCH 1U
#define BH_BOOTSTRAP_OP_PROBE 2U
#define BH_BOOTSTRAP_OP_CREATE_IMAGE 3U
#define BH_PROCESS_OP_START 4U
#define BH_PROCESS_OP_QUERY 5U
#define BH_PROCESS_OP_REAP 6U
#define BH_PROCESS_OP_TERMINATE 7U
#define BH_BOOTSTRAP_OP_GET_MODULE 8U
/* Restricts a program to the CPUs in the mask arg0. arg1 is its new priority, or 0 to
 * keep it. A program may place its calling thread within the CPUs and the priority that its
 * launcher gave it, and gives no other program a higher priority than that one. */
#define BH_PROCESS_OP_PLACE 9U
/* Before START: gives the program arg0, an endpoint capability of the caller, as the
 * bootstrap.namesvc_endpoint of its startup information. */
#define BH_PROCESS_OP_BIND_NAMESVC 10U
/* The most memory that a program may use. It pays for its image, stacks, page tables,
 * capability table, address spaces and the memory that it creates, also while only others
 * still hold that. What would exceed the limit fails.
 *
 * SET_MEMORY_LIMIT: arg0 points to a bh_process_memory_t with used = 0. The caller cannot
 * give more than its own limit, and nobody sets the limit of itself. A limit below what
 * the program uses takes nothing away. A new program has the limit of its creator, but at
 * most a quarter of the memory (MPU builds: half of the RAM for programs).
 * QUERY_MEMORY: arg1 points to a bh_process_memory_t. Also for the caller itself. */
#define BH_PROCESS_OP_SET_MEMORY_LIMIT 23U
#define BH_PROCESS_OP_QUERY_MEMORY 24U
#define BH_PROCESS_MEMORY_ABI_VERSION 1U
/* How many endpoints a program may have created, how many programs it may have started and
 * not reaped, and how many threads it may have. They come from tables that all programs
 * share. What would exceed the limit fails. An endpoint counts until nobody has a
 * capability to it.
 *
 * SET_OBJECT_LIMITS: arg0 points to a bh_process_objects_t with the present numbers 0.
 * The same rules as for SET_MEMORY_LIMIT. A new program has the limits of its creator, but
 * at most a quarter of the table of one CPU. The first program has BH_PROCESS_NO_LIMIT.
 * QUERY_OBJECTS: arg1 points to a bh_process_objects_t. Also for the caller itself. */
#define BH_PROCESS_OP_SET_OBJECT_LIMITS 26U
#define BH_PROCESS_OP_QUERY_OBJECTS 27U
#define BH_PROCESS_OBJECTS_ABI_VERSION 2U
#define BH_PROCESS_NO_LIMIT UINT32_MAX
/* On the capability of a program to itself, with the right RESOURCE_ALLOC. The threads of a
 * program share its memory and capabilities. The program ends with its last thread, with EXIT,
 * and when any thread faults.
 *
 * START_THREAD: arg0 points to a bh_thread_request_t, arg1 to a bh_thread_result_t. The
 * thread runs entry(argument), which must not return, on a stack that the program supplies.
 * HAS_THREAD: succeeds while the thread with the id arg0 | arg1 << 32 exists. When it fails,
 * nobody uses the stack of the thread any more.
 * WAIT_THREAD: waits until HAS_THREAD would fail for the thread arg0 | arg1 << 32.
 * WAIT_WORD: arg0 points to a bh_wait_request_t. Waits until another thread of the program
 * wakes the word. Fails with BH_ERR_TRY_AGAIN if it does not have the expected value, and
 * with BH_ERR_TIMEOUT after so many ticks.
 * WAKE_WORD: wakes up to arg1 threads that wait for the word at arg0, longest wait first.
 * SET_THREAD_POINTER: arg0 is what the calling thread finds in the register for its own data:
 * the FS base on x86_64, TPIDR_EL0 on ARM64, TPIDRURO on ARM32. On RISC-V a thread sets tp
 * itself, and this fails with BH_ERR_NOT_SUPPORTED. */
#define BH_PROCESS_OP_START_THREAD 28U
#define BH_PROCESS_OP_HAS_THREAD 29U
#define BH_PROCESS_OP_WAIT_THREAD 30U
#define BH_PROCESS_OP_WAIT_WORD 31U
#define BH_PROCESS_OP_WAKE_WORD 32U
#define BH_PROCESS_OP_SET_THREAD_POINTER 33U
/* Gives the memory of the boot screen to the caller, once until the next start. arg1 points
 * to a bh_boot_display_t. After that the kernel does not draw any more. Fails with
 * BH_ERR_NOT_FOUND if there is no screen. The memory can be mapped and passed on. */
#define BH_BOOTSTRAP_OP_TAKE_DISPLAY 34U
#define BH_BOOT_DISPLAY_ABI_VERSION 1U
/* Gives the next input device to the caller. Each one is given once until the next start.
 * arg1 points to a bh_boot_input_device_t. Fails with BH_ERR_NOT_FOUND if no device is left.
 *
 * Whoever may write the registers can make the device write to any physical memory, unless an
 * IOMMU limits the device. So pass registers_cap only to a driver that is trusted like that. */
#define BH_BOOTSTRAP_OP_TAKE_INPUT_DEVICE 35U
#define BH_BOOT_INPUT_ABI_VERSION 1U
/* On registers_cap. Tells a driver when its device has something for it. arg0 is an endpoint from
 * which the caller may receive, or 0 to stop. After the next interrupt of the device one receive
 * from the endpoint fails with BH_ERR_INTERRUPTED: the one that waits, or else the next one. No
 * message is lost by that. This happens once. So then read the interrupt status, take what the
 * device has, and call this again: an interrupt that came meanwhile is told at once. Fails with
 * BH_ERR_UNSUPPORTED if the device cannot interrupt here: then ask it from time to time. */
#define BH_DEVICE_OP_NOTIFY_INTERRUPT 48U
/* What a system monitor shows. These only read. arg1 points to the result.
 * QUERY_SYSTEM: bh_system_info_t. arg0 is the CPU whose busy_ticks are asked for.
 * QUERY_DEVICE: bh_system_device_t, the device number arg0 that the boot found on PCI. Builds
 * without a boot screen do not look for devices.
 * QUERY_BOOT_EVENT: bh_boot_event_record_t, number arg0 of the last ones that the kernel recorded.
 * All fail with BH_ERR_NOT_FOUND if there is no such number. */
#define BH_BOOTSTRAP_OP_QUERY_SYSTEM 36U
#define BH_BOOTSTRAP_OP_QUERY_DEVICE 37U
#define BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT 38U
#define BH_SYSTEM_INFO_ABI_VERSION 1U
/* The watchdog restarts the machine when nobody kicks it in time. Only the first program may
 * use these: the bootstrap authority that it passes on does not include them. They fail with
 * BH_ERR_NOT_FOUND if the kernel has no watchdog.
 *
 * ARM_WATCHDOG: arg0 is the time in milliseconds between two kicks, within the limits that
 * QUERY_WATCHDOG gives. There is no way to stop the watchdog or to change the time after
 * that, and a second ARM_WATCHDOG fails.
 * KICK_WATCHDOG: starts the time again.
 * QUERY_WATCHDOG: arg1 points to a bh_watchdog_info_t. */
#define BH_BOOTSTRAP_OP_ARM_WATCHDOG 39U
#define BH_BOOTSTRAP_OP_KICK_WATCHDOG 40U
#define BH_BOOTSTRAP_OP_QUERY_WATCHDOG 41U
#define BH_WATCHDOG_ABI_VERSION 1U
/* How a program ends.
 *
 * EXIT: on the capability of a program to itself. Ends all its threads and does not return.
 * arg0 is the status that QUERY_EXIT gives. THREAD_EXIT ends only the calling thread. If a
 * program ends that way, with its last thread, the status is the one of its first thread.
 * QUERY_EXIT: on the capability of its launcher. arg1 points to a bh_process_exit_t. The reason
 * is BH_PROCESS_RUNS until the last thread is gone. Ask before REAP, which forgets it. The
 * first reason counts, so a program that called EXIT was not terminated. */
#define BH_PROCESS_OP_EXIT 43U
#define BH_PROCESS_OP_QUERY_EXIT 44U
/* NOTIFY_EXIT: on the capability of its launcher. arg0 is an endpoint from which the caller may
 * receive, or 0 to stop. When the last thread of the program is gone, one receive from the
 * endpoint fails with BH_ERR_INTERRUPTED: the one that waits, or else the next one. No message is
 * lost by that. It says neither which program ended nor how many, so ask each with QUERY_EXIT. If
 * the program has ended already, it happens at once. */
#define BH_PROCESS_OP_NOTIFY_EXIT 47U
#define BH_PROCESS_EXIT_ABI_VERSION 1U
#define BH_PROCESS_RUNS 0U
#define BH_PROCESS_EXITED 1U
#define BH_PROCESS_FAULTED 2U    /* status says which fault, for a person to read */
#define BH_PROCESS_TERMINATED 3U /* by TERMINATE */
/* A device that restarts the machine also when the kernel hangs */
#define BH_WATCHDOG_KIND_HARDWARE 1U
/* A timer of the kernel, for machines without such a device. It notices programs that hang,
 * but not a kernel that hangs. */
#define BH_WATCHDOG_KIND_VIRTUAL 2U
/* Why the machine started. UNKNOWN means that nothing recorded it. */
#define BH_RESET_REASON_UNKNOWN 0U
#define BH_RESET_REASON_NOT_WATCHDOG 1U
#define BH_RESET_REASON_WATCHDOG 2U
/* Gives a virtio GPU to the caller, once until the next start. arg1 points to a
 * bh_boot_input_device_t, and what is said there about registers_cap is true here as well.
 * dma_length has room for the queue and for the picture. Fails with BH_ERR_NOT_FOUND if there
 * is no GPU, or if TAKE_DISPLAY has a screen. */
#define BH_BOOTSTRAP_OP_TAKE_GPU 42U
#define BH_BOOT_GPU_MEMORY_MAX (8U * 1024U * 1024U) /* 1920 x 1080 and the queue */
/* An executable image is a checked program that the kernel keeps and that nobody can read or
 * change. A capability stands for it, with the rights to execute it and to pass it on. CLOSE ends
 * what was passed on too, but no program that runs already.
 *
 * CREATE_EXECUTABLE: on the bootstrap authority. arg0 points to a bh_executable_request_t, arg1 to
 * a bh_executable_result_t. An image from memory is copied, and the caller pays for the copy.
 * Fails with BH_ERR_INVALID_ARGUMENT if it is no program for this CPU, with BH_ERR_OVERFLOW if it
 * is larger than this build allows, and with BH_ERR_NOT_FOUND if there is no such module.
 * OFFER_EXECUTABLE: on the capability to a program that has not started. arg0 points to a
 * bh_executable_offer_t. The program can then start the image in its own place, under this path
 * and with its own means: execve() for a Linux program. So can the programs that it makes with
 * fork(). They get the right to execute the image and cannot pass it on. The image must have been
 * made for the same kind of program. Fails with BH_ERR_BAD_STATE if the program has started or
 * has this path already, with BH_ERR_RESOURCE_EXHAUSTED if it has too many, and with
 * BH_ERR_NOT_SUPPORTED if programs of this kind, like native ones, cannot start images.
 * START_EXECUTABLE: on the bootstrap authority. As CREATE_IMAGE, but arg0 points to a
 * bh_executable_start_t. The image says what kind of program it is. */
#define BH_BOOTSTRAP_OP_CREATE_EXECUTABLE 49U
#define BH_PROCESS_OP_OFFER_EXECUTABLE 50U
#define BH_BOOTSTRAP_OP_START_EXECUTABLE 51U
/* How fork() copies the memory of a program. Only programs of a kind that can copy themselves,
 * like Linux ones, have this. It never changes what the programs may use: both pay for every page
 * at the copy, whichever way it is made.
 *
 * SET_COPY_STRATEGY: on the capability to a program that has not started. arg0 is how the program
 * and its copies are copied, arg1 which ways they may choose themselves, as BH_COPY_MAY(strategy)
 * values, or 0 for none. Without this call it is BH_COPY_AUTOMATIC and they may not choose. Fails
 * with BH_ERR_BAD_STATE if the program has started, with BH_ERR_INVALID_ARGUMENT for other values,
 * and with BH_ERR_NOT_SUPPORTED if this build or this kind of program cannot do one of them. */
#define BH_PROCESS_OP_SET_COPY_STRATEGY 52U
#define BH_COPY_AUTOMATIC 0U /* the kernel decides */
#define BH_COPY_SHARED 1U    /* both use the same pages until one of them writes */
#define BH_COPY_AT_ONCE 2U   /* no write waits for a copy later */
#define BH_COPY_MAY(strategy) (1U << (strategy))
/* Real-time kernels can keep objects of 32, 64 ... 4096 bytes on each CPU for their own use, so
 * that the calls of real-time programs do not fail when others have used up the memory. All such
 * programs of a CPU share them, except those that got a part of their own.
 *
 * RESERVE_OBJECTS: on the capability to another program, best before it gets its priority. arg0
 * points to a bh_process_reserve_t. The calls that the program makes on that CPU then use its own
 * part, and nobody else can. If that is used up, a call that needs more fails, or, in kernels that
 * allow it, uses memory that all share. The calls run on the home CPU of the program, and some on
 * the CPU that it computes on. The first program can give what no program has. Each other one can
 * give only from its own part. The part goes back when the program is reaped.
 * Fails with BH_ERR_RESOURCE_EXHAUSTED if there are not so many free objects, and then changes
 * nothing, with BH_ERR_BAD_STATE if the program has a part on this CPU already, with
 * BH_ERR_ACCESS_DENIED if the caller has none to give from, and with BH_ERR_NOT_SUPPORTED if
 * the kernel keeps no such objects. */
#define BH_PROCESS_OP_RESERVE_OBJECTS 53U
#define BH_PROCESS_RESERVE_ABI_VERSION 1U
#define BH_PROCESS_RESERVE_SIZES 8U
/* SET_BUDGET: on the capability to another program, best before it gets its priority. arg0 points
 * to a bh_process_budget_t. The program then runs on that CPU for at most budget_us in every
 * period_us, all its threads there together. When it has used that up, it rests until the next
 * period, and programs of lower priority run. Time that it does not use is not saved. The kernel
 * looks at each tick and when a system call ends, so the program can run for a little longer, and
 * the next period then has less for it. On CPUs without a budget nothing limits it: choose its CPUs
 * with PLACE.
 * The first program can give what no program has. Each other one can give only from its own budget
 * on that CPU, which gets smaller by that. The time goes back when the program is reaped.
 * Fails with BH_ERR_RESOURCE_EXHAUSTED if the CPU has not so much time left or too many programs
 * have a budget there, and then changes nothing, with BH_ERR_BAD_STATE if the program has a budget
 * on this CPU already, with BH_ERR_ACCESS_DENIED if the caller has none to give from, with
 * BH_ERR_INVALID_ARGUMENT if the period is shorter than a tick or longer than 10 seconds, and with
 * BH_ERR_NOT_SUPPORTED if the kernel is not built for real-time programs. */
#define BH_PROCESS_OP_SET_BUDGET 54U
#define BH_PROCESS_BUDGET_ABI_VERSION 1U
/* END_PERIOD: for programs with a budget, and work that each period brings again.
 *
 * On the program's own capability, with arg0 and arg1 0: the work of this period is done, and the
 * calling thread sleeps until the next one. The end of a period is the deadline of its work. From
 * the first such call on, the kernel counts each period that ends without one. If that happened
 * since the last call, this one fails at once with BH_ERR_TIMEOUT: the new period runs already, and
 * its work can begin. One thread does this for the whole program. Where the program has a budget on
 * several CPUs, the first one where the thread may compute counts, so place it on one of them.
 * Fails with BH_ERR_BAD_STATE if there is none.
 *
 * On the capability to another program: arg0 points to a bh_process_periods_t, arg1 is 0. The
 * kernel fills in how often the program was late on that CPU, and how often it used up its budget.
 * If notify_cap is an endpoint from which the caller may receive, one receive from it fails with
 * BH_ERR_INTERRUPTED when one of the numbers grows, as with NOTIFY_EXIT. With 0 that stays as it
 * was. Fails with BH_ERR_NOT_FOUND if the program has no budget there.
 * With version 2, arg0 points to a bh_process_periods_v2_t. Its first fields are the same. It also says in
 * how many of those periods a service had the time when it ran out, because the program waited for its
 * answer. That is 0 if the kernel does not lend time to services. */
#define BH_PROCESS_OP_END_PERIOD 55U
#define BH_PROCESS_PERIODS_ABI_VERSION 1U
#define BH_PROCESS_PERIODS_ABI_VERSION_2 2U
/* A lock that says who holds it, so that the priority of a thread that waits for it counts for the
 * holder as well, and for whom that one waits. It is a word of the program: 0 while it is free, and
 * otherwise the number of the holder, with BH_LOCK_WAITERS if others wait. Without a wait, a thread
 * takes and frees it by itself, by exchanging 0 and its own number. Both are on the program's own
 * capability.
 *
 * LOCK_WORD: arg0 points to a bh_lock_request_t. With address 0 it writes the number of the calling
 * thread there. Otherwise it waits for the word at address: first set BH_LOCK_WAITERS in it, and
 * give the value it then has as expected. After BH_OK the caller holds the lock, and the word says
 * so. Fails with BH_ERR_TRY_AGAIN if the word has another value or the lock was freed, so look
 * again, with BH_ERR_TIMEOUT after so many ticks, with BH_ERR_BAD_STATE if the holder has ended
 * without freeing it, and with BH_ERR_INVALID_ARGUMENT if the holder is the caller or waits for it.
 *
 * UNLOCK_WORD: frees the word at arg0 if others wait, by giving it to the one of the highest
 * priority. arg1 is 0. Fails with BH_ERR_BAD_STATE if the caller does not hold it. */
#define BH_PROCESS_OP_LOCK_WORD 56U
#define BH_PROCESS_OP_UNLOCK_WORD 57U
#define BH_LOCK_ABI_VERSION 1U
#define BH_LOCK_WAITERS 0x80000000U
#define BH_LOCK_HOLDER 0x3FFFFFFFU /* the bits with the number, which is never 0 */
#define BH_EXECUTABLE_ABI_VERSION 1U
#define BH_EXECUTABLE_FROM_MODULE 1U /* name says which module of the boot image */
#define BH_EXECUTABLE_FROM_MEMORY 2U /* address and size, in the caller */
#define BH_EXECUTABLE_NATIVE 0U
#define BH_EXECUTABLE_LINUX 1U
#define BH_WAIT_ABI_VERSION 1U
#define BH_WAIT_FOREVER 0U
#define BH_THREAD_ABI_VERSION 1U
#define BH_THREAD_STACK_ALIGNMENT 16U
/* OR this into LAUNCH or CREATE_IMAGE to create the program on that CPU. The program's system
 * calls and IPC then run there, wherever it computes. Without it the program is created on the
 * caller's CPU, or on the next one where its priority may run if that one is reserved. */
#define BH_BOOTSTRAP_ON_CPU_SHIFT 16U
#define BH_BOOTSTRAP_ON_CPU(cpu) (((uint32_t)(cpu) + 1U) << BH_BOOTSTRAP_ON_CPU_SHIFT)
/* OR this into CREATE_IMAGE when the image is an unmodified Linux program. Its system calls
 * are then Linux system calls, and it cannot make native ones. Fails with
 * BH_ERR_NOT_SUPPORTED if the kernel was built without the Linux layer. */
#define BH_BOOTSTRAP_PERSONALITY_SHIFT 24U
#define BH_BOOTSTRAP_LINUX_PROGRAM (1U << BH_BOOTSTRAP_PERSONALITY_SHIFT)
/* LAUNCH gives the first, or less if the caller may not have it itself or the product does not name
 * the module as a system component (BHARAT_SCHED_SYSTEM_MODULES). Where CPUs are partitioned, system programs run on the first
 * CPU, tasks on the real-time CPUs, and background work also on best-effort CPUs. */
#define BH_PROCESS_PRIORITY_SYSTEM 24U
#define BH_PROCESS_PRIORITY_TASK 10U
#define BH_PROCESS_PRIORITY_BACKGROUND 4U
#define BH_BOOTSTRAP_IMAGE_MAX (1024U * 1024U)
#define BH_BOOTSTRAP_SERVICE_ABI 1U
#define BH_BOOTSTRAP_EVENT_BOUND 1U
#define BH_BOOTSTRAP_EVENT_READY 2U
#define BH_BOOTSTRAP_EVENT_FAILED 3U
/* From the desktop only: status is the service id of a program that init is to start. init
 * refuses every program that its manifest does not offer for this. */
#define BH_BOOTSTRAP_EVENT_START_PROGRAM 4U

/* The programs that the desktop may ask for */
#define BH_PROGRAM_NOTES 15
#define BH_PROGRAM_UPTIME 16
#define BH_PROGRAM_PICTURES 17
#define BH_PROGRAM_MONITOR 18
#define BH_PROGRAM_TERMINAL 19

/* A virtio input device or GPU. The offsets are in the registers, see "PCI Device Layout" in the
 * virtio specification. */
typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t registers_cap;
    uint32_t dma_cap; /* zeroed memory for the queue of the device */
    uint64_t registers_length;
    uint64_t dma_address; /* where the device finds the memory of dma_cap */
    uint32_t dma_length;
    uint32_t common_offset;
    uint32_t notify_offset;
    uint32_t notify_multiplier;
    uint32_t config_offset;
    union {
        uint32_t reserved;
        uint32_t status_offset; /* of the interrupt status, or 0: do not ask for interrupts */
    };
} bh_boot_input_device_t;

_Static_assert(sizeof(bh_boot_input_device_t) == 56, "boot input device ABI size");

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t total_memory; /* bytes that the page allocator manages */
    uint64_t free_memory;
    uint32_t cpus;         /* online, numbered from 0 */
    uint32_t tick_hz;
    uint32_t busy_ticks;   /* ticks at which the CPU did not idle. Starts at 0 again after 2^32 */
    uint32_t reserved;     /* BH_CPU_RUNS_*; read it with bh_system_info_cpu_runs() */
} bh_system_info_t;

/* Which priorities may run on the CPU. It never changes after the start and grants nothing,
 * because the kernel checks every placement itself. If it is 0 for every CPU, the kernel does
 * not say. If it is 0 only for some, those take none of the three. */
#define BH_CPU_RUNS_SYSTEM 1U     /* BH_PROCESS_PRIORITY_SYSTEM */
#define BH_CPU_RUNS_TASK 2U       /* BH_PROCESS_PRIORITY_TASK */
#define BH_CPU_RUNS_BACKGROUND 4U /* BH_PROCESS_PRIORITY_BACKGROUND */

static inline uint32_t bh_system_info_cpu_runs(const bh_system_info_t *info) {
    return info->reserved; /* the ABI lock keeps the name */
}

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint16_t vendor;
    uint16_t device;
    uint8_t class_code; /* these three as in the PCI specification */
    uint8_t subclass;
    uint8_t interface;
    uint8_t reserved;
} bh_system_device_t;

_Static_assert(sizeof(bh_system_info_t) == 40, "system info ABI size");
_Static_assert(offsetof(bh_system_info_t, busy_ticks) == 32, "system info busy ticks offset");
_Static_assert(sizeof(bh_system_device_t) == 16, "system device ABI size");

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t kind;         /* BH_WATCHDOG_KIND_* */
    uint32_t reset_reason; /* BH_RESET_REASON_* */
    uint32_t min_timeout_ms;
    uint32_t max_timeout_ms;
    uint32_t timeout_ms;   /* 0 until it is armed */
    uint32_t reserved;
} bh_watchdog_info_t;

_Static_assert(sizeof(bh_watchdog_info_t) == 32, "watchdog information ABI size");

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t source;  /* BH_EXECUTABLE_FROM_* */
    uint32_t kind;    /* BH_EXECUTABLE_NATIVE or BH_EXECUTABLE_LINUX: whose system calls it makes */
    uint64_t address; /* 0 for a module */
    uint64_t size;    /* 0 for a module */
    char name[32];
} bh_executable_request_t;

typedef struct {
    uint32_t executable_cap;
    uint32_t reserved;
} bh_executable_result_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t executable_cap;
    uint32_t reserved;
    char path[112]; /* ends with 0. For a Linux program absolute, without "." and ".." */
} bh_executable_offer_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t executable_cap;
    uint32_t priority;
    char name[32];
} bh_executable_start_t;

_Static_assert(sizeof(bh_executable_request_t) == 64, "executable request ABI size");
_Static_assert(offsetof(bh_executable_request_t, address) == 16, "executable address offset");
_Static_assert(offsetof(bh_executable_request_t, name) == 32, "executable name offset");
_Static_assert(sizeof(bh_executable_result_t) == 8, "executable result ABI size");
_Static_assert(sizeof(bh_executable_offer_t) == 128, "executable offer ABI size");
_Static_assert(offsetof(bh_executable_offer_t, path) == 16, "executable offer path offset");
_Static_assert(sizeof(bh_executable_start_t) == 48, "executable start ABI size");
_Static_assert(offsetof(bh_executable_start_t, name) == 16, "executable start name offset");

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t limit; /* bytes */
    uint64_t used;  /* bytes */
} bh_process_memory_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t endpoint_limit;
    uint32_t endpoints;
    uint32_t process_limit;
    uint32_t processes;
    uint32_t thread_limit;
    uint32_t threads;
} bh_process_objects_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t cpu;
    uint32_t reserved; /* 0 */
    uint16_t objects[BH_PROCESS_RESERVE_SIZES]; /* how many of 32, 64, 128 ... 4096 bytes */
} bh_process_reserve_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t cpu;
    uint32_t flags; /* 0 */
    uint32_t budget_us;
    uint32_t period_us;
} bh_process_budget_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t cpu;
    uint32_t notify_cap;       /* or 0 */
    uint32_t missed_deadlines; /* these two are set by the kernel */
    uint32_t budgets_used_up;
} bh_process_periods_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t cpu;
    uint32_t notify_cap;       /* or 0 */
    uint32_t missed_deadlines; /* the rest is set by the kernel */
    uint32_t budgets_used_up;
    uint32_t loans_used_up;    /* how many of these while a service worked with it */
    uint32_t reserved;         /* 0 */
} bh_process_periods_v2_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t reason;  /* BH_PROCESS_RUNS and so on */
    int32_t status;
    uint32_t threads; /* that still exist */
    uint32_t reserved;
} bh_process_exit_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t entry;
    uint64_t stack_top; /* the end of the stack, a multiple of BH_THREAD_STACK_ALIGNMENT */
    uint64_t argument;
    uint32_t cpus;      /* mask of the CPUs that may run it, or 0 for those of the caller */
    uint32_t priority;  /* or 0 for that of the caller */
} bh_thread_request_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t address;  /* of a uint32_t in the program */
    uint32_t expected; /* do not wait if it has another value */
    uint32_t ticks;    /* the longest time to wait, or BH_WAIT_FOREVER */
} bh_wait_request_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t address;  /* of a 32-bit word, or 0 to ask for the number */
    uint32_t expected; /* with BH_LOCK_WAITERS */
    uint32_t ticks;    /* the longest time to wait, or BH_WAIT_FOREVER */
    uint32_t number;   /* out, if address is 0 */
    uint32_t reserved; /* 0 */
} bh_lock_request_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t thread_id;
} bh_thread_result_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint32_t width;      /* pixels */
    uint32_t height;
    uint32_t stride;     /* bytes from one row to the next */
    uint32_t format;     /* BH_DISPLAY_FORMAT_* */
    uint64_t length;     /* whole pages */
    uint32_t memory_cap;
    uint32_t reserved;
} bh_boot_display_t;

typedef struct {
    uint32_t version;
    uint32_t service_id;
    uint32_t namesvc_cap;
    uint32_t delegate_launch;
    char module_name[32];
} bh_bootstrap_launch_request_t;

typedef struct {
    uint64_t process_id;
    uint32_t process_cap;
    uint32_t event_receive_cap;
    uint32_t service_send_cap;
    uint32_t reserved; /* the home CPU, where its system calls run; the ABI lock keeps the name */
} bh_bootstrap_launch_result_t;

static inline uint32_t bh_bootstrap_launch_home_cpu(const bh_bootstrap_launch_result_t* result) {
    return result->reserved;
}

typedef struct {
    uint32_t version;
    uint32_t type;
    uint32_t service_id;
    int32_t status;
} bh_bootstrap_service_event_t;

/* User addresses here are syscall-only carriers, never IPC/wire pointers. */
typedef struct {
    uint64_t image_address;
    uint64_t image_size;
    uint32_t version;
    uint32_t priority;
    char name[32];
} bh_process_image_request_t;
typedef struct {
    uint64_t process_id;
    uint64_t thread_id;
    uint64_t entry_point;
    uint32_t process_cap;
    uint32_t reserved; /* the home CPU, where its system calls run; the ABI lock keeps the name */
} bh_process_image_result_t;

static inline uint32_t bh_process_image_home_cpu(const bh_process_image_result_t* result) {
    return result->reserved;
}

typedef struct {
    uint32_t version;
    uint32_t reserved;
    char module_name[32];
} bh_bootstrap_module_request_t;

typedef struct {
    uint64_t image_address;
    uint64_t image_size;
    uint32_t module_id;
    uint32_t reserved;
} bh_bootstrap_module_result_t;

_Static_assert(sizeof(bh_process_image_request_t) == 56, "image request ABI");
_Static_assert(sizeof(bh_process_image_result_t) == 32, "image result ABI");
_Static_assert(sizeof(bh_bootstrap_module_request_t) == 40, "module request ABI size");
_Static_assert(sizeof(bh_bootstrap_module_result_t) == 24, "module result ABI size");

_Static_assert(sizeof(bh_bootstrap_launch_request_t) == 48, "launch ABI size");
_Static_assert(sizeof(bh_bootstrap_launch_result_t) == 24, "result ABI size");
_Static_assert(sizeof(bh_bootstrap_service_event_t) == 16, "event ABI size");
_Static_assert(sizeof(bh_boot_display_t) == 40, "boot display ABI size");
_Static_assert(offsetof(bh_boot_display_t, length) == 24, "boot display length offset");
_Static_assert(offsetof(bh_boot_display_t, memory_cap) == 32, "boot display cap offset");
_Static_assert(sizeof(bh_process_memory_t) == 24, "process memory ABI size");
_Static_assert(sizeof(bh_process_objects_t) == 32, "process objects ABI size");
_Static_assert(sizeof(bh_process_reserve_t) == 32, "process reserve ABI size");
_Static_assert(offsetof(bh_process_reserve_t, objects) == 16, "process reserve objects offset");
_Static_assert(sizeof(bh_process_budget_t) == 24, "process budget ABI size");
_Static_assert(offsetof(bh_process_budget_t, budget_us) == 16, "process budget time offset");
_Static_assert(sizeof(bh_process_periods_t) == 24, "process periods ABI size");
_Static_assert(offsetof(bh_process_periods_t, missed_deadlines) == 16, "process periods count offset");
_Static_assert(sizeof(bh_process_periods_v2_t) == 32, "process periods 2 ABI size");
_Static_assert(offsetof(bh_process_periods_v2_t, loans_used_up) == sizeof(bh_process_periods_t),
               "process periods 2 starts with version 1");
_Static_assert(sizeof(bh_lock_request_t) == 32, "lock request ABI size");
_Static_assert(offsetof(bh_lock_request_t, number) == 24, "lock request number offset");
_Static_assert(sizeof(bh_process_exit_t) == 24, "process exit ABI size");
_Static_assert(offsetof(bh_process_exit_t, status) == 12, "process exit status offset");
_Static_assert(sizeof(bh_thread_request_t) == 40, "thread request ABI size");
_Static_assert(offsetof(bh_thread_request_t, cpus) == 32, "thread cpus offset");
_Static_assert(sizeof(bh_thread_result_t) == 16, "thread result ABI size");
_Static_assert(offsetof(bh_thread_result_t, thread_id) == 8, "thread id offset");
_Static_assert(offsetof(bh_bootstrap_launch_request_t, module_name) == 16, "launch name offset");
_Static_assert(offsetof(bh_bootstrap_launch_result_t, process_cap) == 8, "process cap offset");
_Static_assert(offsetof(bh_bootstrap_launch_result_t, event_receive_cap) == 12, "event cap offset");
_Static_assert(offsetof(bh_bootstrap_service_event_t, service_id) == 8, "event sender offset");
_Static_assert(offsetof(bh_bootstrap_service_event_t, status) == 12, "event status offset");
_Static_assert(offsetof(bh_process_image_request_t, version) == 16, "image version offset");
_Static_assert(offsetof(bh_process_image_request_t, name) == 24, "image name offset");
_Static_assert(offsetof(bh_process_image_result_t, process_cap) == 24, "image cap offset");
#endif
