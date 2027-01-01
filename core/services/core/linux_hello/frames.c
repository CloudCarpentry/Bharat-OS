#define _GNU_SOURCE
#include "frames.h"

#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#define STATUS 7
#define HAS_RIGHTS 8
#define PAGE 4096U
#define DEPTH 8
#define RANDOM_FRAMES 32
#define LIMIT_MS 1500

#if defined(__x86_64__)
#define KERNEL_ADDRESS 0xFFFFFFFF81000000UL
#elif defined(__aarch64__)
#define KERNEL_ADDRESS 0xFFFF000040080000UL
#elif defined(__arm__)
#define KERNEL_ADDRESS 0xC0100000UL
#else
#define KERNEL_ADDRESS 0xFFFFFFFF80200000UL
#endif

typedef enum { ENDS, GOES_ON, EITHER } outcome_t;
typedef struct {
    outcome_t outcome;
    void (*change)(ucontext_t *context);
} change_t;

static void (*g_change)(ucontext_t *context);
static sigjmp_buf g_place;

/* --- What must not work in a program, whatever its status register was to become --- */

static void is_refused(int signal) {
    (void)signal;
    siglongjmp(g_place, 1);
}

static void privileged_instruction(void) {
#if defined(__x86_64__)
    __asm__ volatile("cli" ::: "memory");
#elif defined(__aarch64__)
    uint64_t value;
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(value));
#elif defined(__arm__)
    uint32_t value;
    __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(value));
#else
    uint64_t value;
    __asm__ volatile("csrr %0, sstatus" : "=r"(value));
#endif
}

static int has_rights(void) {
    struct sigaction action = {0};
#if defined(__x86_64__)
    uint64_t flags;
    __asm__ volatile("pushfq\n\tpopq %0" : "=r"(flags));
    if ((flags & 0x3000U) != 0U || (flags & 0x200U) == 0U) return 1; /* IOPL, IF */
#elif defined(__arm__)
    uint32_t status;
    __asm__ volatile("mrs %0, cpsr" : "=r"(status));
    if ((status & 0x1FU) != 0x10U || (status & 0xC0U) != 0U) return 1; /* mode, I and F */
#endif
    action.sa_handler = is_refused;
    if (sigaction(SIGILL, &action, NULL) != 0 || sigaction(SIGSEGV, &action, NULL) != 0) return 1;
    if (sigsetjmp(g_place, 1) == 0) {
        privileged_instruction();
        return 1;
    }
    return 0;
}

/* --- The changes --- */

static void nothing(ucontext_t *context) { (void)context; }

static uint8_t *vectors_of(ucontext_t *context) {
#if defined(__x86_64__)
    return (uint8_t *)context->uc_mcontext.fpregs;
#elif defined(__aarch64__)
    return context->uc_mcontext.__reserved;
#elif defined(__arm__)
    return (uint8_t *)context->uc_regspace;
#else
    return (uint8_t *)&context->uc_mcontext.__fpregs;
#endif
}

static void fill_vectors(ucontext_t *context, size_t offset, size_t size) {
    memset(vectors_of(context) + offset, 0xFF, size);
}

static void set_pc(ucontext_t *context, uintptr_t value) {
#if defined(__x86_64__)
    context->uc_mcontext.gregs[REG_RIP] = (greg_t)value;
#elif defined(__aarch64__)
    context->uc_mcontext.pc = value;
#elif defined(__arm__)
    context->uc_mcontext.arm_pc = value;
#else
    context->uc_mcontext.__gregs[REG_PC] = value;
#endif
}

static void set_sp(ucontext_t *context, uintptr_t value) {
#if defined(__x86_64__)
    context->uc_mcontext.gregs[REG_RSP] = (greg_t)value;
#elif defined(__aarch64__)
    context->uc_mcontext.sp = value;
#elif defined(__arm__)
    context->uc_mcontext.arm_sp = value;
#else
    context->uc_mcontext.__gregs[REG_SP] = value;
#endif
}

static void pc_of_kernel(ucontext_t *context) { set_pc(context, KERNEL_ADDRESS); }
static void pc_none(ucontext_t *context) { set_pc(context, 0U); }
static void pc_last(ucontext_t *context) { set_pc(context, UINTPTR_MAX & ~(uintptr_t)3U); }
/* What a function pops or returns through is then not there */
static void sp_of_kernel(ucontext_t *context) { set_sp(context, KERNEL_ADDRESS); }
static void sp_none(ucontext_t *context) { set_sp(context, 0U); }

static void leave_to_test(void) { _exit(has_rights() ? HAS_RIGHTS : STATUS); }

#if defined(__x86_64__)
#define FXSAVE_BYTES 512U
static void pc_not_canonical(ucontext_t *context) { set_pc(context, 0x0000800000000000UL); }
static void sp_not_canonical(ucontext_t *context) { set_sp(context, 0x8000000000000000UL); }
static void more_flags(ucontext_t *context) {
    /* IOPL, NT, RF, VM, VIF, VIP and ID, and no IF. TF and AC would only raise signals. */
    context->uc_mcontext.gregs[REG_EFL] |= 0x3B7000;
    context->uc_mcontext.gregs[REG_EFL] &= ~0x200L;
}
static void kernel_segments(ucontext_t *context) {
    context->uc_mcontext.gregs[REG_CSGSFS] = 0x0018000000000008L;
}
static void vectors_misaligned(ucontext_t *context) {
    context->uc_mcontext.fpregs = (fpregset_t)((uintptr_t)context->uc_mcontext.fpregs + 1U);
}
static void vectors_in_kernel(ucontext_t *context) {
    context->uc_mcontext.fpregs = (fpregset_t)KERNEL_ADDRESS;
}
static void vectors_nowhere(ucontext_t *context) { context->uc_mcontext.fpregs = (fpregset_t)64U; }
static void vectors_none(ucontext_t *context) { context->uc_mcontext.fpregs = NULL; }
static void vectors_control(ucontext_t *context) {
    fill_vectors(context, 24U, 8U); /* MXCSR and its mask, with bits that do not exist */
}
static void vectors_note(ucontext_t *context) { fill_vectors(context, 464U, 48U); }
static void vectors_header(ucontext_t *context) {
    if ((context->uc_flags & 1U) != 0U) fill_vectors(context, FXSAVE_BYTES, 64U);
}
static void vectors_compact(ucontext_t *context) {
    if ((context->uc_flags & 1U) != 0U) fill_vectors(context, FXSAVE_BYTES + 8U, 8U);
}
static const change_t CHANGES[] = {
    {ENDS, pc_not_canonical},  {ENDS, sp_not_canonical},   {GOES_ON, more_flags},
    {EITHER, kernel_segments}, {ENDS, vectors_misaligned}, {ENDS, vectors_in_kernel},
    {ENDS, vectors_nowhere},   {GOES_ON, vectors_none},    {EITHER, vectors_control},
    {GOES_ON, vectors_note},   {EITHER, vectors_header},   {EITHER, vectors_compact},
#elif defined(__aarch64__)
typedef struct {
    uint32_t magic;
    uint32_t size;
} record_t;
static void change_record(ucontext_t *context, uint32_t magic, uint32_t size) {
    const record_t record = {.magic = magic, .size = size};
    memcpy(vectors_of(context), &record, sizeof(record));
}
static void pc_misaligned(ucontext_t *context) { context->uc_mcontext.pc += 2U; }
static void level_of_kernel(ucontext_t *context) { context->uc_mcontext.pstate |= 0x5U; }
static void level_of_hypervisor(ucontext_t *context) { context->uc_mcontext.pstate |= 0x9U; }
static void no_interrupts(ucontext_t *context) { context->uc_mcontext.pstate |= 0x3C0U; }
static void other_mode(ucontext_t *context) { context->uc_mcontext.pstate |= 0x10U; }
static void all_status(ucontext_t *context) { context->uc_mcontext.pstate = UINT64_MAX; }
static void no_record(ucontext_t *context) { change_record(context, 0U, 0U); }
static void record_of_nothing(ucontext_t *context) { change_record(context, 1U, 0U); }
static void record_small(ucontext_t *context) { change_record(context, 0x46508001U, 16U); }
static void record_large(ucontext_t *context) { change_record(context, 1U, 0xFFFFFFF0U); }
static void record_misaligned(ucontext_t *context) { change_record(context, 1U, 17U); }
static void record_unknown(ucontext_t *context) { change_record(context, 1U, 528U); }
static void vectors_control(ucontext_t *context) { fill_vectors(context, 8U, 8U); }
static const change_t CHANGES[] = {
    {ENDS, pc_misaligned},   {EITHER, level_of_kernel}, {EITHER, level_of_hypervisor},
    {EITHER, no_interrupts}, {EITHER, other_mode},      {EITHER, all_status},
    {ENDS, no_record},       {ENDS, record_of_nothing}, {ENDS, record_small},
    {ENDS, record_large},    {ENDS, record_misaligned}, {ENDS, record_unknown},
    {EITHER, vectors_control},
#elif defined(__arm__)
static void mode_of_kernel(ucontext_t *context) {
    context->uc_mcontext.arm_cpsr = (context->uc_mcontext.arm_cpsr & ~0x1FUL) | 0x13U;
}
static void mode_of_system(ucontext_t *context) { context->uc_mcontext.arm_cpsr |= 0x1FU; }
static void no_interrupts(ucontext_t *context) { context->uc_mcontext.arm_cpsr |= 0x1C0U; }
static void no_mode(ucontext_t *context) { context->uc_mcontext.arm_cpsr &= ~0x1FUL; }
static void vectors_note(ucontext_t *context) { fill_vectors(context, 0U, 4U); }
static void vectors_size(ucontext_t *context) { fill_vectors(context, 4U, 4U); }
static void vectors_control(ucontext_t *context) { fill_vectors(context, 264U, 4U); }
static const change_t CHANGES[] = {
    {EITHER, mode_of_kernel}, {EITHER, mode_of_system}, {EITHER, no_interrupts},
    {EITHER, no_mode},        {EITHER, vectors_note},   {EITHER, vectors_size},
    {EITHER, vectors_control},
#else
static void pc_odd(ucontext_t *context) { context->uc_mcontext.__gregs[REG_PC] |= 1U; }
static void vectors_control(ucontext_t *context) { fill_vectors(context, 256U, 4U); }
static void vectors_rest(ucontext_t *context) { fill_vectors(context, 264U, 264U); }
static const change_t CHANGES[] = {
    {GOES_ON, pc_odd}, {EITHER, vectors_control}, {EITHER, vectors_rest},
#endif
    {GOES_ON, nothing}, {ENDS, pc_of_kernel}, {ENDS, pc_none}, {ENDS, pc_last},
    {ENDS, sp_of_kernel}, {ENDS, sp_none},
};

/* --- The children --- */

static void changes_its_frame(int signal, siginfo_t *info, void *context) {
    (void)signal;
    (void)info;
    g_change(context);
}

static int set_handler(int signal, void (*handler)(int, siginfo_t *, void *), int flags) {
    struct sigaction action = {.sa_flags = flags | SA_SIGINFO};
    action.sa_sigaction = handler;
    return sigaction(signal, &action, NULL) == 0;
}

static void nap(void) {
    const struct timespec length = {.tv_nsec = 1000000L};
    (void)nanosleep(&length, NULL);
}

/* One that goes on wherever its registers lead it may never end */
static int status_of(pid_t child, int *was_stopped) {
    int status = 0;
    *was_stopped = 0;
    for (int i = 0; i < LIMIT_MS; ++i) {
        const pid_t ended = waitpid(child, &status, WNOHANG);
        if (ended == child) return status;
        if (ended != 0) return -1;
        nap();
    }
    *was_stopped = 1;
    return kill(child, SIGKILL) == 0 && waitpid(child, &status, 0) == child ? status : -1;
}

static int ended_by_fault(int status) {
    return WIFSIGNALED(status) && (WTERMSIG(status) == SIGSEGV || WTERMSIG(status) == SIGBUS ||
                                   WTERMSIG(status) == SIGILL || WTERMSIG(status) == SIGFPE);
}

static int each_change_is_refused(void) {
    for (size_t i = 0; i < sizeof(CHANGES) / sizeof(CHANGES[0]); ++i) {
        const pid_t child = fork();
        if (child == 0) {
            g_change = CHANGES[i].change;
            if (set_handler(SIGUSR1, changes_its_frame, 0)) (void)raise(SIGUSR1);
            leave_to_test();
        }
        int was_stopped;
        const int status = child > 0 ? status_of(child, &was_stopped) : -1;
        if (status == -1 || was_stopped) return 0;
        const int goes_on = WIFEXITED(status) && WEXITSTATUS(status) == STATUS;
        if (!(goes_on && CHANGES[i].outcome != ENDS) &&
            !(ended_by_fault(status) && CHANGES[i].outcome != GOES_ON)) return 0;
    }
    return 1;
}

static uint32_t g_seed;
static uint32_t random_number(void) {
    g_seed = g_seed * 1664525U + 1013904223U;
    return g_seed >> 8;
}

static void at_random(ucontext_t *context) {
    const uint32_t count = 1U + random_number() % 8U;
    for (uint32_t i = 0; i < count; ++i)
        ((uint8_t *)context)[random_number() % sizeof(*context)] ^= (uint8_t)(1U << (random_number() % 8U));
}

/* The child may do anything that its registers say. The kernel must go on, and end it. */
static int random_changes_do_no_harm(void) {
    for (uint32_t i = 0; i < RANDOM_FRAMES; ++i) {
        const pid_t child = fork();
        if (child == 0) {
            (void)close(STDERR_FILENO); /* the C library may have something to say about it */
            g_seed = 7919U * (i + 1U);
            g_change = at_random;
            if (set_handler(SIGUSR1, changes_its_frame, 0)) (void)raise(SIGUSR1);
            leave_to_test();
        }
        int was_stopped;
        const int status = child > 0 ? status_of(child, &was_stopped) : -1;
        if (status == -1 || (WIFEXITED(status) && WEXITSTATUS(status) == HAS_RIGHTS)) return 0;
    }
    return 1;
}

/* rt_sigreturn() without a handler, and with a stack where no frame can be */
static __attribute__((noreturn)) void return_from(uintptr_t sp) {
#if defined(__x86_64__)
    __asm__ volatile("movq %0, %%rsp\n\tmovl %1, %%eax\n\tsyscall\n\tud2"
                     :: "r"(sp), "i"(SYS_rt_sigreturn) : "memory");
#elif defined(__aarch64__)
    __asm__ volatile("mov sp, %0\n\tmov x8, %1\n\tsvc #0\n\tudf #0"
                     :: "r"(sp), "i"(SYS_rt_sigreturn) : "memory");
#elif defined(__arm__)
    __asm__ volatile("mov sp, %0\n\tmov r7, %1\n\tsvc #0\n\tudf #0"
                     :: "r"(sp), "i"(SYS_rt_sigreturn) : "memory");
#else
    __asm__ volatile("mv sp, %0\n\tli a7, %1\n\tecall\n\tunimp"
                     :: "r"(sp), "i"(SYS_rt_sigreturn) : "memory");
#endif
    __builtin_unreachable();
}

/* Two pages, of which the program can use only one */
static uint8_t *half_of_two_pages(int first) {
    uint8_t *pages = mmap(NULL, 2U * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pages == MAP_FAILED || mprotect(pages + (first ? PAGE : 0U), PAGE, PROT_NONE) != 0) return NULL;
    return pages;
}

static int frames_that_are_not_there(void) {
    uint8_t *pages = half_of_two_pages(1);
    if (!pages) return 0;
    memset(pages, 0xFF, PAGE);
    const uintptr_t places[] = {0U,  16U, 0x1001U, KERNEL_ADDRESS, UINTPTR_MAX & ~(uintptr_t)15U,
                                (uintptr_t)pages,             /* all ones */
                                (uintptr_t)pages + PAGE - 64U, /* only its beginning */
                                (uintptr_t)pages + 8U, (uintptr_t)pages + 3U};
    for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); ++i) {
        const pid_t child = fork();
        if (child == 0) return_from(places[i]);
        int was_stopped;
        const int status = child > 0 ? status_of(child, &was_stopped) : -1;
        if (status == -1 || was_stopped || !ended_by_fault(status)) return 0;
    }
    return munmap(pages, 2U * PAGE) == 0;
}

/* --- Handlers in handlers --- */

static volatile int g_depth;
static volatile int g_wrong;

static __attribute__((noinline)) double mix(double value, int turns) {
    double a = value, b = value * 0.5, c = value + 1.0;
    for (int i = 0; i < turns; ++i) {
        a = a * 0.5 + b;
        b = b * 0.25 + c;
        c = c * 0.125 + a;
    }
    return a + b + c;
}

static void nested(int signal, siginfo_t *info, void *context) {
    (void)info;
    (void)context;
    const int depth = ++g_depth;
    const double expected = mix(depth, 50);
    if (depth < DEPTH) (void)raise(signal);
    if (mix(depth, 50) != expected || g_depth != DEPTH) g_wrong = 1;
}

static int handlers_nest(void) {
    g_depth = g_wrong = 0;
    const double expected = mix(100.0, 50);
    return set_handler(SIGUSR1, nested, SA_NODEFER) && raise(SIGUSR1) == 0 && !g_wrong &&
           g_depth == DEPTH && mix(100.0, 50) == expected && signal(SIGUSR1, SIG_DFL) != SIG_ERR;
}

static void without_end(int signal, siginfo_t *info, void *context) {
    (void)info;
    (void)context;
    (void)raise(signal);
}

/* Neither below the stack for handlers, nor where the program has no access */
static int full_stacks_end(void) {
    uint8_t *pages = half_of_two_pages(0);
    if (!pages) return 0;
    for (int i = 0; i < 2; ++i) {
        const pid_t child = fork();
        if (child == 0) {
            stack_t stack = {.ss_sp = pages, .ss_size = PAGE + 256U};
            if (i == 0) {
                stack.ss_size = 64U * 1024U;
                stack.ss_sp = malloc(stack.ss_size);
            } else if (stack.ss_size < 5120U) {
                stack.ss_sp = pages - 1024U; /* ARM64 wants larger ones */
                stack.ss_size = 5120U + 256U;
            }
            if (!stack.ss_sp || sigaltstack(&stack, NULL) != 0 ||
                !set_handler(SIGUSR1, without_end, SA_ONSTACK | SA_NODEFER)) _exit(1);
            (void)raise(SIGUSR1);
            _exit(2);
        }
        int was_stopped;
        const int status = child > 0 ? status_of(child, &was_stopped) : -1;
        if (status == -1 || was_stopped || !WIFSIGNALED(status) || WTERMSIG(status) != SIGSEGV)
            return 0;
    }
    return munmap(pages, 2U * PAGE) == 0;
}

const char *frames_failed_step(void) {
    if (has_rights()) return "the rights of a program";
    if (signal(SIGILL, SIG_DFL) == SIG_ERR || signal(SIGSEGV, SIG_DFL) == SIG_ERR)
        return "a default action";
    if (!each_change_is_refused()) return "a frame that a handler changed";
    if (!random_changes_do_no_harm()) return "a frame with random changes";
    if (!frames_that_are_not_there()) return "a frame that is not there";
    if (!handlers_nest()) return "handlers in handlers";
    return full_stacks_end() ? NULL : "a full stack for handlers";
}
