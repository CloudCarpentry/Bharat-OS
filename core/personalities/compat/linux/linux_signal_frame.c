/* SPDX-License-Identifier: MIT */
#include "linux_signal_frame.h"

#include <stddef.h>

#include "lib/base/string.h"
#include "linux_errno.h"
#include "linux_thread.h"
#include "syscall/usercopy.h"
#include "trap/user_registers.h"

/* siginfo_t. Its parts begin at a multiple of the size of a pointer. */
typedef struct {
    int32_t number;
    int32_t error;
    int32_t code;
    union {
        struct { /* from a program */
            int32_t sender;
            uint32_t user;
            uintptr_t value;
        } sent;
        struct {
            int32_t sender;
            uint32_t user;
            int32_t status;
            uintptr_t user_time;
            uintptr_t system_time;
        } child;
        uintptr_t address;
    } of;
} user_siginfo_t;
_Static_assert(offsetof(user_siginfo_t, of) == (sizeof(uintptr_t) == 8U ? 16U : 12U), "siginfo_t");
_Static_assert(offsetof(user_siginfo_t, of.sent.value) == offsetof(user_siginfo_t, of) + 8U,
               "siginfo_t");

static bool is_fault(int32_t number) {
    return number == LINUX_SIGSEGV || number == LINUX_SIGBUS || number == LINUX_SIGILL ||
           number == LINUX_SIGFPE || number == LINUX_SIGTRAP;
}

void linux_siginfo_write(uint8_t out[LINUX_SIGINFO_BYTES], const linux_signal_info_t *info) {
    user_siginfo_t given;
    memset(&given, 0, sizeof(given));
    given.number = info->number;
    given.code = info->code;
    if (info->code > 0 && is_fault(info->number)) {
        given.of.address = (uintptr_t)info->value;
    } else if (info->code > 0 && info->number == LINUX_SIGCHLD) {
        given.of.child.sender = info->sender;
        given.of.child.status = info->status;
    } else {
        given.of.sent.sender = info->sender;
        given.of.sent.value = (uintptr_t)info->value;
    }
    memset(out, 0, LINUX_SIGINFO_BYTES);
    memcpy(out, &given, sizeof(given));
}

void linux_siginfo_read(const uint8_t in[LINUX_SIGINFO_BYTES], linux_signal_info_t *info) {
    user_siginfo_t given;
    memcpy(&given, in, sizeof(given));
    *info = (linux_signal_info_t){.number = given.number,
                                  .code = given.code,
                                  .sender = given.of.sent.sender,
                                  .value = given.of.sent.value};
}

#define STACK_ON 1
#define STACK_DISABLED 2
#if defined(__aarch64__)
#define STACK_LEAST 5120U
#else
#define STACK_LEAST 2048U
#endif

static bool is_on_stack(const bh_thread_t *thread, uintptr_t sp) {
    const uintptr_t base = (uintptr_t)thread->personality_data[LINUX_THREAD_STACK];
    return sp > base && sp - base <= (uintptr_t)thread->personality_data[LINUX_THREAD_STACK_SIZE];
}

linux_stack_t linux_signal_stack(const bh_thread_t *thread, uintptr_t sp) {
    linux_stack_t stack = {.base = (uintptr_t)thread->personality_data[LINUX_THREAD_STACK],
                           .size = (uintptr_t)thread->personality_data[LINUX_THREAD_STACK_SIZE]};
    stack.flags = stack.size == 0U ? STACK_DISABLED : is_on_stack(thread, sp) ? STACK_ON : 0;
    return stack;
}

long linux_signal_stack_set(bh_thread_t *thread, const linux_stack_t *stack) {
    if (stack->flags != 0 && stack->flags != STACK_ON && stack->flags != STACK_DISABLED)
        return -LINUX_EINVAL;
    const bool none = stack->flags == STACK_DISABLED;
    if (!none && (stack->size < STACK_LEAST || stack->size > UINTPTR_MAX - stack->base))
        return -LINUX_ENOMEM;
    thread->personality_data[LINUX_THREAD_STACK] = none ? 0U : stack->base;
    thread->personality_data[LINUX_THREAD_STACK_SIZE] = none ? 0U : stack->size;
    return 0;
}

#if defined(__x86_64__) || defined(__aarch64__) || defined(__arm__) || \
    (defined(__riscv) && __riscv_xlen == 64)

/* The size of the mask that programs keep is larger than the 64 signals */
typedef struct {
    uintptr_t flags;
    uintptr_t link;
    linux_stack_t stack;
} context_head_t;

static bool is_multiple(uintptr_t address, uintptr_t size) { return address % size == 0U; }

/* Where the frame may end, going down */
static uintptr_t frame_top(const bh_thread_t *thread, uintptr_t sp, const linux_action_t *action) {
    const uintptr_t size = (uintptr_t)thread->personality_data[LINUX_THREAD_STACK_SIZE];
    if ((action->flags & LINUX_SA_ONSTACK) != 0U && size != 0U && !is_on_stack(thread, sp))
        return (uintptr_t)thread->personality_data[LINUX_THREAD_STACK] + size;
#if defined(__x86_64__)
    sp = sp > 128U ? sp - 128U : 0U; /* functions use so much without moving the pointer */
#endif
    return sp;
}

/* False also if a handler on its own stack would write below it */
static bool frame_fits(const bh_thread_t *thread, uintptr_t top, uintptr_t bottom,
                       uintptr_t needed) {
    if (top < needed || bottom > top) return false;
    return !is_on_stack(thread, top) ||
           bottom >= (uintptr_t)thread->personality_data[LINUX_THREAD_STACK];
}

static bool put(uintptr_t address, const void *data, size_t size) {
    return bh_copy_to_user((void *)address, data, size) == BH_OK;
}

static bool get(void *data, uintptr_t address, size_t size) {
    return bh_copy_from_user(data, (const void *)address, size) == BH_OK;
}

static void leave_stack(bh_thread_t *thread, const linux_stack_t *stack) {
    /* As Linux: a frame with a stack that sigaltstack() would refuse changes nothing */
    linux_stack_t wanted = *stack;
    if (wanted.flags == STACK_ON) wanted.flags = 0;
    (void)linux_signal_stack_set(thread, &wanted);
}
#endif

#if defined(__x86_64__)
/* struct rt_sigframe, with the vector registers above it */
enum { R8 = 5, R9 = 6, R10 = 4, R11 = 8, R12 = 11, R13 = 12, R14 = 13, R15 = 14,
       RDI = 1, RSI = 2, RBP = 10, RBX = 9, RDX = 3, RAX = 0, RCX = 7 }; /* trap_entry.S */
static const uint8_t REGISTER_ORDER[] = {R8,  R9,  R10, R11, R12, R13, R14, R15,
                                         RDI, RSI, RBP, RBX, RDX, RAX, RCX};
#define REGISTERS (sizeof(REGISTER_ORDER) / sizeof(REGISTER_ORDER[0]))

typedef struct {
    uint64_t return_address;
    context_head_t head;
    uint64_t registers[REGISTERS];
    uint64_t sp;
    uint64_t pc;
    uint64_t flags;
    uint16_t cs, gs, fs, ss;
    uint64_t error;
    uint64_t trap;
    uint64_t old_mask;
    uint64_t address;
    uint64_t vectors; /* where they are, or 0 */
    uint64_t reserved[8];
    uint64_t mask;
    uint8_t info[LINUX_SIGINFO_BYTES];
} frame_t;
_Static_assert(offsetof(frame_t, registers) == 48U && offsetof(frame_t, vectors) == 232U &&
                   offsetof(frame_t, mask) == 304U && offsetof(frame_t, info) == 312U,
               "x86_64 struct rt_sigframe");

/* In the unused end of the FXSAVE part: that more follows, and how much */
#define FXSAVE_BYTES 512U
#define VECTORS_NOTE 464U
#define VECTORS_BEGIN 0x46505853U
#define VECTORS_END 0x46505845U
typedef struct {
    uint32_t magic;
    uint32_t size_with_end;
    uint64_t features;
    uint32_t size;
} vectors_note_t;

#define CONTEXT_HAS_XSAVE 1U
#define CONTEXT_HAS_SS 6U /* UC_SIGCONTEXT_SS and UC_STRICT_RESTORE_SS */
#define USER_CS 0x33U /* as programs know them from Linux; they cannot choose */
#define USER_SS 0x2BU

static bool put_vectors(uintptr_t address, uint8_t *vectors, size_t size) {
    static const uint32_t end = VECTORS_END;
    if (size == FXSAVE_BYTES) return put(address, vectors, size);
    vectors_note_t note = {.magic = VECTORS_BEGIN, .size_with_end = (uint32_t)(size + sizeof(end)),
                           .features = 7U, .size = (uint32_t)size};
    memcpy(vectors + VECTORS_NOTE, &note, sizeof(note));
    return put(address, vectors, size) && put(address + size, &end, sizeof(end));
}

bool linux_frame_enter(bh_thread_t *thread, trap_frame_t *frame, const linux_action_t *action,
                       const linux_signal_info_t *info, uint64_t mask, uintptr_t trampoline) {
    uint8_t vectors[ARCH_EXT_USER_BYTES];
    (void)trampoline;
    if ((action->flags & LINUX_SA_RESTORER) == 0U) return false; /* as Linux */
    const size_t size = arch_ext_state_read_user(vectors);
    const uintptr_t top = frame_top(thread, frame->sp, action);
    const uintptr_t above = (top - size - sizeof(uint32_t)) & ~(uintptr_t)63U;
    /* As after a CALL */
    const uintptr_t sp = ((above - sizeof(frame_t)) & ~(uintptr_t)15U) - sizeof(uint64_t);
    if (!frame_fits(thread, top, sp, size + sizeof(frame_t) + 128U)) return false;

    frame_t out;
    memset(&out, 0, sizeof(out));
    out.return_address = action->restorer;
    out.head.flags = CONTEXT_HAS_SS | (size > FXSAVE_BYTES ? CONTEXT_HAS_XSAVE : 0U);
    out.head.stack = linux_signal_stack(thread, frame->sp);
    for (size_t i = 0U; i < REGISTERS; ++i) out.registers[i] = frame->gpr[REGISTER_ORDER[i]];
    out.sp = frame->sp;
    out.pc = frame->pc;
    out.flags = frame->status;
    out.cs = USER_CS;
    out.ss = USER_SS;
    out.trap = frame->cause;
    out.old_mask = mask;
    out.address = info->value;
    out.vectors = above;
    out.mask = mask;
    linux_siginfo_write(out.info, info);
    if (!put_vectors(above, vectors, size) || !put(sp, &out, sizeof(out))) return false;

    frame->gpr[RDI] = (uintptr_t)info->number;
    frame->gpr[RSI] = sp + offsetof(frame_t, info);
    frame->gpr[RDX] = sp + offsetof(frame_t, head);
    frame->gpr[RAX] = 0U; /* a function without a prototype looks here */
    frame->sp = sp;
    frame->pc = action->handler;
    frame->status &= ~(uintptr_t)0x400U; /* strings go up */
    return arch_trap_accept_registers(frame);
}

static bool get_vectors(uintptr_t address) {
    uint8_t vectors[ARCH_EXT_USER_BYTES];
    uint8_t own[ARCH_EXT_USER_BYTES];
    size_t size = FXSAVE_BYTES;
    vectors_note_t note;
    uint32_t end = 0U;
    if (!is_multiple(address, 64U) || !get(vectors, address, FXSAVE_BYTES)) return false;
    memcpy(&note, vectors + VECTORS_NOTE, sizeof(note));
    const size_t full = arch_ext_state_read_user(own);
    if (full > FXSAVE_BYTES && note.magic == VECTORS_BEGIN && note.size == full &&
        get(&end, address + full, sizeof(end)) && end == VECTORS_END) {
        size = full;
        if (!get(vectors + FXSAVE_BYTES, address + FXSAVE_BYTES, full - FXSAVE_BYTES))
            return false;
    }
    arch_ext_state_write_user(vectors, size);
    return true;
}

bool linux_frame_leave(bh_thread_t *thread, trap_frame_t *frame, bool with_info, uint64_t *mask) {
    frame_t in;
    (void)with_info;
    /* The handler has returned to restorer, which took the first word */
    if (!get(&in, frame->sp - sizeof(uint64_t), sizeof(in))) return false;
    trap_frame_t next = *frame;
    for (size_t i = 0U; i < REGISTERS; ++i) next.gpr[REGISTER_ORDER[i]] = in.registers[i];
    next.sp = in.sp;
    next.pc = in.pc;
    next.status = in.flags;
    if (!arch_trap_accept_registers(&next)) return false;
    if (in.vectors != 0U && !get_vectors(in.vectors)) return false;
    *frame = next;
    *mask = in.mask;
    leave_stack(thread, &in.head.stack);
    return true;
}

size_t linux_trampoline_code(const void **code) {
    *code = NULL;
    return 0U;
}

#elif defined(__aarch64__)
/* struct rt_sigframe. The registers of the vector unit are a record in reserved. */
typedef struct {
    uint8_t info[LINUX_SIGINFO_BYTES];
    context_head_t head;
    uint64_t mask;
    uint8_t unused[120];
    uint64_t address __attribute__((aligned(16)));
    uint64_t registers[31];
    uint64_t sp;
    uint64_t pc;
    uint64_t status;
} frame_t;
#define RESERVED_BYTES 4096U
_Static_assert(offsetof(frame_t, address) == 304U && sizeof(frame_t) == 592U,
               "ARM64 struct rt_sigframe");

typedef struct {
    uint32_t magic;
    uint32_t size;
} record_t;
#define RECORD_VECTORS 0x46508001U
/* A record has FPSR and FPCR after its head, and arch_ext_state_read_user() has 8 bytes of zero
 * between them and the registers. */
#define VECTORS_BYTES 528U

typedef struct {
    uint64_t caller_frame;
    uint64_t return_address;
} frame_record_t;

bool linux_frame_enter(bh_thread_t *thread, trap_frame_t *frame, const linux_action_t *action,
                       const linux_signal_info_t *info, uint64_t mask, uintptr_t trampoline) {
    uint8_t vectors[ARCH_EXT_USER_BYTES];
    const uintptr_t returns =
        (action->flags & LINUX_SA_RESTORER) != 0U ? action->restorer : trampoline;
    if (returns == 0U || arch_ext_state_read_user(vectors) != VECTORS_BYTES) return false;
    const uintptr_t top = frame_top(thread, frame->sp, action);
    const uintptr_t record = (top & ~(uintptr_t)15U) - sizeof(frame_record_t);
    const uintptr_t sp = record - RESERVED_BYTES - sizeof(frame_t);
    if (!frame_fits(thread, top, sp, RESERVED_BYTES + sizeof(frame_t) + 64U)) return false;

    frame_t out;
    memset(&out, 0, sizeof(out));
    linux_siginfo_write(out.info, info);
    out.head.stack = linux_signal_stack(thread, frame->sp);
    out.mask = mask;
    out.address = info->value;
    for (uint32_t i = 0U; i < 31U; ++i) out.registers[i] = frame->gpr[i];
    out.sp = frame->sp;
    out.pc = frame->pc;
    out.status = frame->status;
    const frame_record_t link = {.caller_frame = frame->gpr[29], .return_address = frame->gpr[30]};
    const record_t head = {.magic = RECORD_VECTORS, .size = VECTORS_BYTES};
    const record_t end = {0};
    const uintptr_t reserved = sp + sizeof(frame_t);
    memcpy(vectors + 8U, vectors, 8U);
    memcpy(vectors, &head, sizeof(head));
    if (!put(sp, &out, sizeof(out)) || !put(reserved, vectors, VECTORS_BYTES) ||
        !put(reserved + VECTORS_BYTES, &end, sizeof(end)) || !put(record, &link, sizeof(link)))
        return false;

    frame->gpr[0] = (uintptr_t)info->number;
    frame->gpr[1] = sp;
    frame->gpr[2] = sp + offsetof(frame_t, head);
    frame->gpr[29] = record;
    frame->gpr[30] = returns;
    frame->sp = sp;
    frame->pc = action->handler;
    return arch_trap_accept_registers(frame);
}

static bool get_vectors(uintptr_t address) {
    uint8_t vectors[ARCH_EXT_USER_BYTES];
    uintptr_t at = address;
    for (;;) {
        record_t record;
        if (at - address > RESERVED_BYTES - sizeof(record) || !get(&record, at, sizeof(record)))
            return false;
        if (record.magic == RECORD_VECTORS && record.size == VECTORS_BYTES) break;
        if (record.magic == 0U || record.size < 16U || record.size % 16U != 0U ||
            record.size > RESERVED_BYTES)
            return false; /* Linux has no frame without them either */
        at += record.size;
    }
    if (at - address > RESERVED_BYTES - VECTORS_BYTES || !get(vectors, at, VECTORS_BYTES))
        return false;
    memcpy(vectors, vectors + 8U, 8U);
    arch_ext_state_write_user(vectors, VECTORS_BYTES);
    return true;
}

bool linux_frame_leave(bh_thread_t *thread, trap_frame_t *frame, bool with_info, uint64_t *mask) {
    frame_t in;
    (void)with_info;
    if (!is_multiple(frame->sp, 16U) || !get(&in, frame->sp, sizeof(in))) return false;
    trap_frame_t next = *frame;
    for (uint32_t i = 0U; i < 31U; ++i) next.gpr[i] = in.registers[i];
    next.sp = in.sp;
    next.pc = in.pc;
    next.status = in.status;
    if (!arch_trap_accept_registers(&next) || !get_vectors(frame->sp + sizeof(in))) return false;
    *frame = next;
    *mask = in.mask;
    leave_stack(thread, &in.head.stack);
    return true;
}

size_t linux_trampoline_code(const void **code) {
    /* mov x8, #139; svc #0. Debuggers and C++ exceptions know a handler's caller by this. */
    static const uint32_t instructions[] = {0xD2801168U, 0xD4000001U};
    *code = instructions;
    return sizeof(instructions);
}

#elif defined(__arm__)
/* struct sigframe, which struct rt_sigframe has after siginfo_t */
typedef struct {
    context_head_t head;
    uint32_t trap;
    uint32_t error;
    uint32_t old_mask;
    uint32_t registers[16]; /* with SP, LR and PC */
    uint32_t status;
    uint32_t address;
    uint32_t mask[2];
    uint32_t unused[30];
    /* uc_regspace, which begins at a multiple of 8 */
} frame_t;
#define VECTORS_AT ((sizeof(frame_t) + 7U) & ~7U)
#define REGSPACE_BYTES 512U
#define CONTEXT_BYTES (VECTORS_AT + REGSPACE_BYTES)
#define FRAME_BYTES (CONTEXT_BYTES + 16U) /* and code, which nobody uses */
_Static_assert(offsetof(frame_t, trap) == 20U && offsetof(frame_t, mask) == 104U &&
                   VECTORS_AT == 232U, "ARM32 struct ucontext");
#define WITHOUT_INFO 0x5AC3C35AU /* in flags */

#define RECORD_VFP 0x56465001U
#define VFP_BYTES 288U
#define VFP_REGISTERS 264U /* D0 to D31, FPSCR and 4 bytes */
enum { SP = 13, LR = 14, PC = 15 };
#define STATUS_THUMB 0x20U
#define STATUS_IT 0x0600FC00U

bool linux_frame_enter(bh_thread_t *thread, trap_frame_t *frame, const linux_action_t *action,
                       const linux_signal_info_t *info, uint64_t mask, uintptr_t trampoline) {
    struct {
        uint32_t magic;
        uint32_t size;
        uint8_t registers[ARCH_EXT_USER_BYTES];
    } vectors;
    const bool with_info = (action->flags & LINUX_SA_SIGINFO) != 0U;
    memset(&vectors, 0, VFP_BYTES);
    const size_t size = arch_ext_state_read_user(vectors.registers);
    const uintptr_t top = frame_top(thread, frame->sp, action);
    const uintptr_t needed = FRAME_BYTES + (with_info ? LINUX_SIGINFO_BYTES : 0U);
    const uintptr_t sp = (top - needed) & ~(uintptr_t)7U;
    if (!frame_fits(thread, top, sp, needed + 8U)) return false;
    /* The trampoline has the code for frames with siginfo_t first */
    const uintptr_t returns = (action->flags & LINUX_SA_RESTORER) != 0U ? action->restorer
                              : trampoline == 0U || with_info          ? trampoline
                                                                       : trampoline + 8U;
    if (returns == 0U) return false;

    frame_t out;
    memset(&out, 0, sizeof(out));
    out.head.flags = with_info ? 0U : WITHOUT_INFO;
    out.head.stack = linux_signal_stack(thread, frame->sp);
    out.trap = frame->cause;
    out.old_mask = (uint32_t)mask;
    for (uint32_t i = 0U; i < SP; ++i) out.registers[i] = frame->gpr[i];
    out.registers[SP] = frame->sp;
    out.registers[LR] = frame->gpr[LR];
    out.registers[PC] = frame->pc;
    out.status = frame->status;
    out.address = (uint32_t)info->value;
    out.mask[0] = (uint32_t)mask;
    out.mask[1] = (uint32_t)(mask >> 32);
    uintptr_t context = sp;
    if (with_info) {
        uint8_t given[LINUX_SIGINFO_BYTES];
        linux_siginfo_write(given, info);
        if (!put(sp, given, sizeof(given))) return false;
        context += LINUX_SIGINFO_BYTES;
    }
    if (size != 0U) {
        vectors.magic = RECORD_VFP;
        vectors.size = VFP_BYTES;
    }
    if (!put(context, &out, sizeof(out)) || !put(context + VECTORS_AT, &vectors, VFP_BYTES))
        return false;

    const bool thumb = (action->handler & 1U) != 0U;
    frame->gpr[0] = (uintptr_t)info->number;
    if (with_info) {
        frame->gpr[1] = sp;
        frame->gpr[2] = context;
    }
    frame->gpr[LR] = returns;
    frame->sp = sp;
    frame->pc = action->handler;
    frame->status &= ~(uintptr_t)(STATUS_IT | STATUS_THUMB);
    if (thumb) frame->status |= STATUS_THUMB;
    return arch_trap_accept_registers(frame);
}

static bool get_vectors(uintptr_t address) {
    struct {
        uint32_t magic;
        uint32_t size;
        uint8_t registers[VFP_REGISTERS];
    } vectors;
    if (!get(&vectors, address, sizeof(vectors))) return false;
    if (vectors.magic != RECORD_VFP || vectors.size != VFP_BYTES)
        return arch_ext_state_read_user(vectors.registers) == 0U; /* it has none */
    arch_ext_state_write_user(vectors.registers, sizeof(vectors.registers));
    return true;
}

bool linux_frame_leave(bh_thread_t *thread, trap_frame_t *frame, bool with_info, uint64_t *mask) {
    frame_t in;
    const uintptr_t context = frame->sp + (with_info ? LINUX_SIGINFO_BYTES : 0U);
    if (!is_multiple(frame->sp, 8U) || !get(&in, context, sizeof(in))) return false;
    trap_frame_t next = *frame;
    for (uint32_t i = 0U; i < SP; ++i) next.gpr[i] = in.registers[i];
    next.sp = in.registers[SP];
    next.gpr[LR] = in.registers[LR];
    next.pc = in.registers[PC];
    next.status = in.status;
    if (!arch_trap_accept_registers(&next) || !get_vectors(context + VECTORS_AT)) return false;
    *frame = next;
    *mask = in.mask[0] | (uint64_t)in.mask[1] << 32;
    leave_stack(thread, &in.head.stack);
    return true;
}

size_t linux_trampoline_code(const void **code) {
    /* mov r7, #173; svc 0 for frames with siginfo_t, and mov r7, #119; svc 0 for the others */
    static const uint32_t instructions[] = {0xE3A070ADU, 0xEF000000U, 0xE3A07077U, 0xEF000000U};
    *code = instructions;
    return sizeof(instructions);
}

#elif defined(__riscv) && __riscv_xlen == 64
/* struct rt_sigframe */
typedef struct {
    uint8_t info[LINUX_SIGINFO_BYTES];
    context_head_t head;
    uint64_t mask;
    uint8_t unused[120];
    uint64_t pc __attribute__((aligned(16)));
    uint64_t registers[31]; /* x1 to x31, as in the trap frame */
    uint8_t vectors[528] __attribute__((aligned(16)));
} frame_t;
#define VECTORS_BYTES 264U
_Static_assert(offsetof(frame_t, pc) == 304U && offsetof(frame_t, vectors) == 560U &&
                   sizeof(frame_t) == 1088U, "RISC-V struct rt_sigframe");
enum { RA = 0, X_SP = 1, A0 = 9, A1 = 10, A2 = 11 };

bool linux_frame_enter(bh_thread_t *thread, trap_frame_t *frame, const linux_action_t *action,
                       const linux_signal_info_t *info, uint64_t mask, uintptr_t trampoline) {
    uint8_t vectors[ARCH_EXT_USER_BYTES];
    if (trampoline == 0U || arch_ext_state_read_user(vectors) != VECTORS_BYTES) return false;
    const uintptr_t top = frame_top(thread, frame->sp, action);
    const uintptr_t sp = (top - sizeof(frame_t)) & ~(uintptr_t)15U;
    if (!frame_fits(thread, top, sp, sizeof(frame_t) + 16U)) return false;

    frame_t out;
    memset(&out, 0, sizeof(out));
    linux_siginfo_write(out.info, info);
    out.head.stack = linux_signal_stack(thread, frame->sp);
    out.mask = mask;
    out.pc = frame->pc;
    for (uint32_t i = 0U; i < 31U; ++i) out.registers[i] = frame->gpr[i];
    out.registers[X_SP] = frame->sp;
    memcpy(out.vectors, vectors, VECTORS_BYTES); /* zeros after it: no further records */
    if (!put(sp, &out, sizeof(out))) return false;

    frame->gpr[RA] = trampoline;
    frame->gpr[A0] = (uintptr_t)info->number;
    frame->gpr[A1] = sp;
    frame->gpr[A2] = sp + offsetof(frame_t, head);
    frame->sp = sp;
    frame->pc = action->handler;
    return arch_trap_accept_registers(frame);
}

bool linux_frame_leave(bh_thread_t *thread, trap_frame_t *frame, bool with_info, uint64_t *mask) {
    frame_t in;
    (void)with_info;
    if (!is_multiple(frame->sp, 16U) || !get(&in, frame->sp, sizeof(in))) return false;
    trap_frame_t next = *frame;
    for (uint32_t i = 0U; i < 31U; ++i) next.gpr[i] = in.registers[i];
    next.sp = in.registers[X_SP];
    next.pc = in.pc;
    if (!arch_trap_accept_registers(&next)) return false;
    arch_ext_state_write_user(in.vectors, VECTORS_BYTES);
    *frame = next;
    *mask = in.mask;
    leave_stack(thread, &in.head.stack);
    return true;
}

size_t linux_trampoline_code(const void **code) {
    static const uint32_t instructions[] = {0x08B00893U, 0x00000073U}; /* li a7, 139; ecall */
    *code = instructions;
    return sizeof(instructions);
}

#else /* a CPU for which no Linux program is built */
bool linux_frame_enter(bh_thread_t *thread, trap_frame_t *frame, const linux_action_t *action,
                       const linux_signal_info_t *info, uint64_t mask, uintptr_t trampoline) {
    (void)thread; (void)frame; (void)action; (void)info; (void)mask; (void)trampoline;
    return false;
}

bool linux_frame_leave(bh_thread_t *thread, trap_frame_t *frame, bool with_info, uint64_t *mask) {
    (void)thread; (void)frame; (void)with_info; (void)mask;
    return false;
}

size_t linux_trampoline_code(const void **code) {
    *code = NULL;
    return 0U;
}
#endif
