/* What linux_signal.c and linux_signal_frame.c need from the kernel, for tests without signals */
#include "mm/aspace.h"
#include "process/user_thread.h"
#include "sched/sched.h"
#include "trap/syscall_regs.h"
#include "trap/user_registers.h"

void thread_notify(bh_thread_t *thread) { (void)thread; }
kstatus_t sched_begin_kernel_work(void) { return K_OK; }
size_t arch_ext_state_read_user(void *buffer) { (void)buffer; return 0U; }
void arch_ext_state_write_user(void *buffer, size_t size) { (void)buffer; (void)size; }
uintptr_t arch_trap_get_syscall_return(const trap_frame_t *frame) { return frame->gpr[0]; }
void arch_trap_repeat_syscall(trap_frame_t *frame, uintptr_t value) { (void)frame; (void)value; }
bool arch_trap_accept_registers(trap_frame_t *frame) { (void)frame; return false; }
kstatus_t thread_raise_fault(bh_thread_t *t, thread_fault_t f) { (void)t; (void)f; return K_OK; }
vm_region_t *aspace_lookup_region(address_space_t *s, uintptr_t a) { (void)s; (void)a; return NULL; }
