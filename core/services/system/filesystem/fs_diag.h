#ifndef BHARAT_FS_DIAG_H
#define BHARAT_FS_DIAG_H

#include <stdint.h>

void fs_diag_note_mount(const char* target_path, int result);

#endif /* BHARAT_FS_DIAG_H */