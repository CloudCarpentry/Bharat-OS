#ifndef BHARAT_INIT_VM_CHECK_H
#define BHARAT_INIT_VM_CHECK_H

/* Uses vm_manager the way any program does, and reports USER_INIT: VM_CLIENT_OK and
 * USER_INIT: OWN_SPACE_OK (it also lends the service its own address space), or
 * the step that failed. */
void init_check_vm_manager(void);

#endif /* BHARAT_INIT_VM_CHECK_H */
