#ifndef BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_COMMON_H
#define BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Shared status codes for the portable audio foundation (BH-MEDIA-P1-003A).
 * Negative values are errors, zero is success, positive values are progress
 * indications. The scalar processing path uses no floating point and no
 * dynamic allocation.
 */
typedef enum {
    BH_AUDIO_OK = 0,
    BH_AUDIO_ERR_INVALID_ARGUMENT = -1,
    BH_AUDIO_ERR_INVALID_FORMAT = -2,
    BH_AUDIO_ERR_UNSUPPORTED = -3,
    BH_AUDIO_ERR_TRUNCATED = -4,
    BH_AUDIO_ERR_OVERFLOW = -5,
    BH_AUDIO_ERR_STATE = -6,
    BH_AUDIO_ERR_CAPACITY = -7,
    BH_AUDIO_ERR_AGAIN = -8,
    BH_AUDIO_ERR_UNDERRUN = -9,
    BH_AUDIO_ERR_EOF = 1,
    BH_AUDIO_ERR_BACKEND = -10,
    BH_AUDIO_ERR_CANCELLED = -11
} bh_audio_status_t;

/* Optional processing features; override to 0 for constrained builds. */
#ifndef BH_AUDIO_ENABLE_MIX
#define BH_AUDIO_ENABLE_MIX 1
#endif

#ifndef BH_AUDIO_ENABLE_RESAMPLE
#define BH_AUDIO_ENABLE_RESAMPLE 1
#endif

#define BH_AUDIO_MIN_SAMPLE_RATE 8000u
#define BH_AUDIO_MAX_SAMPLE_RATE 192000u

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_COMMON_H */
