#ifndef BHARAT_STACKS_MEDIA_PLAYER_H
#define BHARAT_STACKS_MEDIA_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BH_MEDIA_PLAYER_MAX_EVENTS 8u
#define BH_MEDIA_PLAYER_MAX_PAYLOAD 4096u
#define BH_MEDIA_BHM1_HEADER_SIZE 16u
#define BH_MEDIA_BHM1_CHUNK_HEADER_SIZE 16u

typedef enum {
    BH_MEDIA_RESULT_OK = 0,
    BH_MEDIA_RESULT_EVENT = 1,
    BH_MEDIA_RESULT_AGAIN = 2,
    BH_MEDIA_RESULT_EOF = 3,
    BH_MEDIA_RESULT_INVALID = -1,
    BH_MEDIA_RESULT_CAPACITY = -2,
    BH_MEDIA_RESULT_STATE = -3
} bh_media_result_t;

typedef enum {
    BH_MEDIA_TRACK_VIDEO = 1,
    BH_MEDIA_TRACK_AUDIO = 2
} bh_media_track_t;

typedef enum {
    BH_MEDIA_PLAYER_EMPTY = 0,
    BH_MEDIA_PLAYER_READY,
    BH_MEDIA_PLAYER_PLAYING,
    BH_MEDIA_PLAYER_PAUSED,
    BH_MEDIA_PLAYER_STOPPED,
    BH_MEDIA_PLAYER_ERROR
} bh_media_player_state_t;

typedef struct {
    bh_media_track_t track;
    uint64_t pts_ns;
    uint32_t duration_ns;
    uint16_t payload_size;
    uint8_t payload[BH_MEDIA_PLAYER_MAX_PAYLOAD];
} bh_media_event_t;

typedef struct {
    bh_media_player_state_t state;
    bh_media_result_t error;
    uint16_t width;
    uint16_t height;
    uint32_t sample_rate;
    uint8_t channels;
    uint8_t event_count;
    uint8_t next_event;
    bh_media_event_t events[BH_MEDIA_PLAYER_MAX_EVENTS];
} bh_media_player_t;

/*
 * BHM1 uses a 16-byte header: magic, version u16, width u16, height u16,
 * sample rate u32, channels u8, and a reserved zero byte (all integers LE).
 * Each 16-byte chunk header contains track u8, flags u8, payload size u16,
 * PTS ns u64, and duration ns u32, followed by its payload. Video is one
 * tightly packed RGB565 frame; audio is interleaved PCM S16LE.
 */
bh_media_result_t bh_media_player_init(bh_media_player_t *player);
bh_media_result_t bh_media_player_load(bh_media_player_t *player,
                                       const uint8_t *stream,
                                       size_t stream_size);
bh_media_result_t bh_media_player_play(bh_media_player_t *player);
bh_media_result_t bh_media_player_pause(bh_media_player_t *player);
bh_media_result_t bh_media_player_stop(bh_media_player_t *player);

/*
 * Delivers the next event when its PTS is at or before media_time_ns.
 * The caller supplies the playback clock and owns the returned event copy.
 */
bh_media_result_t bh_media_player_next(bh_media_player_t *player,
                                       uint64_t media_time_ns,
                                       bh_media_event_t *out_event);

#endif
