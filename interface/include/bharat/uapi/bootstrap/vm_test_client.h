#ifndef BHARAT_VM_TEST_CLIENT_H
#define BHARAT_VM_TEST_CLIENT_H

/* The program that init ends while vm_manager works in its address space. The service id
 * of the launch request says what the program does after it reported READY. */
#define BH_VM_TEST_CLIENT_MODULE "services/vm_test_client"

#define BH_VM_TEST_CLIENT_EXIT 0x5601U  /* returns from main() */
#define BH_VM_TEST_CLIENT_CRASH 0x5602U /* writes to a page that it made read-only */
#define BH_VM_TEST_CLIENT_WAIT 0x5603U  /* sleeps until it is ended */
#define BH_VM_TEST_CLIENT_BUSY 0x5604U  /* maps, protects and unmaps until it is ended */
#define BH_VM_TEST_CLIENT_MODES 4U
#define BH_VM_TEST_CLIENT_MANY 0x5608U /* holds many mappings at once, reports READY, returns */
/* Uses memory that init shares with it, see shared_memory_check.h. Needs no vm_manager. */
#define BH_VM_TEST_CLIENT_SHARE 0x5609U
/* Takes all the memory that it can get, see memory_limit_check.h. Needs no vm_manager. */
#define BH_VM_TEST_CLIENT_GREEDY 0x560AU
/* Uses memory that it only reserved, see private_memory_check.h. Needs no vm_manager. */
#define BH_VM_TEST_CLIENT_PRIVATE 0x560BU
/* Runs several threads, see thread_check.h. Needs no vm_manager. */
#define BH_VM_TEST_CLIENT_THREADS 0x560CU
/* Uses the C library, see libc_check.h. Needs no vm_manager. */
#define BH_VM_TEST_CLIENT_LIBC 0x560DU
/* Checks who the kernel says it is, see service_identity_check.h. Needs no vm_manager. */
#define BH_VM_TEST_CLIENT_IDENTITY 0x5613U

/* Benchmark builds: measures system calls and IPC, reports READY and returns */
#define BH_VM_TEST_CLIENT_BENCHMARK 0x5605U
/* Benchmark builds: report READY and keep the system busy until they are ended */
#define BH_VM_TEST_CLIENT_LOAD_ASK 0x5606U     /* calls namesvc all the time, also with the machine */
#define BH_VM_TEST_CLIENT_LOAD_COMPUTE 0x5607U /* computes and never enters the kernel */
#define BH_VM_TEST_CLIENT_NOTHING 0x560EU      /* reports READY and returns */
/* Benchmark builds: report READY and get a capability to memory that both use. One answers in
 * it until it is ended, the other measures that, reports READY again and returns. */
#define BH_VM_TEST_CLIENT_SHARED_ANSWER 0x560FU
#define BH_VM_TEST_CLIENT_SHARED_ASK 0x5610U /* the low bit says that the other CPU answers */
/* Benchmark builds: see quality/benchmarks/user/response_bench.h */
#define BH_VM_TEST_CLIENT_RESPONSE 0x5612U
/* Benchmark builds: measures one operation while such programs run. The low bits select
 * the operation and its name in smp_bench_user.c. */
#define BH_VM_TEST_CLIENT_UNDER_LOAD 0x5700U

#endif /* BHARAT_VM_TEST_CLIENT_H */
