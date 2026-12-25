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

/* Benchmark builds: measures system calls and IPC, reports READY and returns */
#define BH_VM_TEST_CLIENT_BENCHMARK 0x5605U

#endif /* BHARAT_VM_TEST_CLIENT_H */
