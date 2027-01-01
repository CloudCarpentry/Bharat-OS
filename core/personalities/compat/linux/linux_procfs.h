/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_PROCFS_H
#define BHARAT_LINUX_PROCFS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define LINUX_PROCFS_MAX_CONTENT 2048

struct bh_process;

/* Returns 0 or the error. The bytes are in the kernel, with a 0 behind them. */
typedef long (*linux_procfs_write_t)(struct bh_process *proc, const char *text);

typedef struct linux_procfs_file {
    char data[LINUX_PROCFS_MAX_CONTENT];
    size_t size;
    int ref_count;
    int in_use;
    linux_procfs_write_t write; /* or NULL: only for reading */
} linux_procfs_file_t;

linux_procfs_file_t *linux_procfs_generate(const char *path, struct bh_process *proc);
void linux_procfs_file_ref(linux_procfs_file_t *pf);
void linux_procfs_file_unref(linux_procfs_file_t *pf);
long linux_procfs_read(linux_procfs_file_t *pf, uint64_t *offset, void *buf, size_t count);
/* All of a short text at once, for the program that writes. Open the file again to read it. */
long linux_procfs_write(const linux_procfs_file_t *pf, struct bh_process *proc, const void *buf,
                        size_t count);

#endif /* BHARAT_LINUX_PROCFS_H */
