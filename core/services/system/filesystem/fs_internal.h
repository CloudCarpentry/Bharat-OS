#ifndef BHARAT_FS_INTERNAL_H
#define BHARAT_FS_INTERNAL_H

#include <stdint.h>
#include <stddef.h>

/* Internal filesystem service helpers shared by implementation files. */
int fs_internal_validate_path(const char* path);

#endif /* BHARAT_FS_INTERNAL_H */