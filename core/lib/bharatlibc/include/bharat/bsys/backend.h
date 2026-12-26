#ifndef BHARATLIBC_BSYS_BACKEND_H
#define BHARATLIBC_BSYS_BACKEND_H

#include <stddef.h>
#include <stdint.h>
#include <bharat/bsys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t abi_version;
    uint32_t structure_size;

    int32_t (*write)(
        uint32_t handle,
        const void *buffer,
        uint32_t length,
        uint32_t *written);

    int32_t (*read)(
        uint32_t handle,
        void *buffer,
        uint32_t capacity,
        uint32_t *received);

    int32_t (*close)(
        uint32_t handle);

    int32_t (*clock_gettime)(
        uint32_t clock_id,
        bh_bsys_timespec_t *out_time);

    int32_t (*sleep_until)(
        uint64_t deadline_ticks);

    int32_t (*heap_region)(
        uintptr_t *out_base,
        uint32_t *out_size);

    void (*process_exit)(
        int32_t status);

    /* Append-only ABI v1 extensions. Keep the original fields above stable. */
    int32_t (*nanosleep)(
        const bh_bsys_timespec_t *request,
        bh_bsys_timespec_t *remaining);

    int32_t (*process_id)(uint32_t *out_process_id);

    int32_t (*isatty)(uint32_t handle, uint32_t *out_is_tty);

    /* The next four may be NULL together. Then the heap is what heap_region gives, and the
     * program has only one thread. */

    /* Memory of at least minimum bytes, and if possible of wanted bytes */
    int32_t (*heap_grow)(size_t minimum, size_t wanted, void **out_base, size_t *out_size);
    /* Takes back exactly what heap_grow gave. If it fails, the memory stays usable. */
    int32_t (*heap_shrink)(void *base);

    /* Sleeps until wake() if the word has the expected value. It may also return early. */
    void (*wait)(const uint32_t *word, uint32_t expected);
    /* Wakes one thread. Change the word first. */
    void (*wake)(const uint32_t *word);
} bh_bsys_backend_ops_t;

/* All functions return 0 or a negative errno. A program on Bharat-OS has its backend from the
 * start. Registering another one is for tests and other systems. */
void bh_bsys_register_backend(const bh_bsys_backend_ops_t *ops);
const bh_bsys_backend_ops_t *bh_bsys_get_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* BHARATLIBC_BSYS_BACKEND_H */
