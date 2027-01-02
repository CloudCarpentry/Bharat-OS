#ifndef BHARAT_INIT_VM_CHECK_H
#define BHARAT_INIT_VM_CHECK_H

#include <stdint.h>

/* Uses vm_manager the way any program does, and reports USER_INIT: VM_CLIENT_OK and
 * USER_INIT: OWN_SPACE_OK (it also lends the service its own address space), or
 * the step that failed. */
void init_check_vm_manager(void);

/* Ends programs in every way while vm_manager works in their address spaces, and checks
 * that nothing of them is left. Reports USER_INIT: LENT_SPACE_ENDED_OK or the step that
 * failed. */
void init_check_lent_space_ends(uint32_t namesvc_cap);

/* Starts another program on each CPU in turn, and shares memory with it. Needs no
 * vm_manager. */
void init_check_shared_memory(uint32_t namesvc_cap);

/* Starts a program on each CPU in turn that takes all the memory that it can get. Needs no
 * vm_manager. */
void init_check_memory_limit(uint32_t namesvc_cap);

/* Starts a program on each CPU in turn that reserves memory and then touches it. Needs no
 * vm_manager. */
void init_check_private_memory(uint32_t namesvc_cap);
/* Runs a program with several threads on each CPU in turn. */
void init_check_threads(uint32_t namesvc_cap);
/* Runs a program that uses the C library on each CPU in turn. */
void init_check_libc(uint32_t namesvc_cap);
/* Starts programs as services, and checks that the kernel tells them apart. */
void init_check_service_identity(void);
/* Creates executable images, starts one, and checks what the kernel must refuse. */
void init_check_executables(void);
#if defined(BHARAT_INIT_CHECK_LINUX_PROGRAM)
/* Runs an unmodified Linux program four times, on each CPU in turn, until it ends. Each
 * prints itself whether it worked, because a launcher does not learn the exit status. */
void init_check_linux_program(void);
#endif

#if defined(BHARAT_SMP_BENCHMARK)
/* Lets a program on each of the first two CPUs measure system calls and IPC. With four CPUs
 * it then measures again while other programs work. Reports USER_INIT: BENCHMARK_OK. */
void init_run_benchmark(uint32_t namesvc_cap);
#endif

#if defined(BHARAT_RESPONSE_BENCHMARK)
/* Measures how soon a real-time program runs, see quality/benchmarks/user/response_bench.h */
void init_run_response_benchmark(void);
#endif

#endif /* BHARAT_INIT_VM_CHECK_H */
