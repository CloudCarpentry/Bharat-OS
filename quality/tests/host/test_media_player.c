#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "bharat/stacks/media/player.h"

#define FIXTURE_CAPACITY 512u

static uint8_t fixture[FIXTURE_CAPACITY];

static void put_le16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void put_le32(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value >> 16);
    out[3] = (uint8_t)(value >> 24);
}

static void put_le64(uint8_t *out, uint64_t value) {
    put_le32(out, (uint32_t)value);
    put_le32(out + 4, (uint32_t)(value >> 32));
}

static size_t add_chunk(size_t offset, uint8_t track, uint64_t pts_ns,
                        uint32_t duration_ns, const uint8_t *payload,
                        uint16_t payload_size) {
    fixture[offset] = track;
    fixture[offset + 1u] = 0u;
    put_le16(fixture + offset + 2u, payload_size);
    put_le64(fixture + offset + 4u, pts_ns);
    put_le32(fixture + offset + 12u, duration_ns);
    offset += BH_MEDIA_BHM1_CHUNK_HEADER_SIZE;
    for (uint16_t i = 0u; i < payload_size; i++) {
        fixture[offset + i] = payload[i];
    }
    return offset + payload_size;
}

static size_t make_fixture(uint8_t chunk_count) {
    static const uint8_t video[32] = {0x11u, 0x22u, 0x33u, 0x44u};
    static const uint8_t audio[8] = {0x00u, 0x00u, 0x10u, 0x00u,
                                     0xF0u, 0xFFu, 0x20u, 0x00u};
    fixture[0] = 'B';
    fixture[1] = 'H';
    fixture[2] = 'M';
    fixture[3] = '1';
    put_le16(fixture + 4u, 1u);
    put_le16(fixture + 6u, 4u);
    put_le16(fixture + 8u, 4u);
    put_le32(fixture + 10u, 48000u);
    fixture[14] = 1u;
    fixture[15] = 0u;

    size_t offset = BH_MEDIA_BHM1_HEADER_SIZE;
    for (uint8_t i = 0u; i < chunk_count; i++) {
        if (i == 0u) {
            offset = add_chunk(offset, BH_MEDIA_TRACK_VIDEO, 0u, 16666667u,
                               video, sizeof(video));
        } else if (i == 1u) {
            offset = add_chunk(offset, BH_MEDIA_TRACK_AUDIO, 0u, 83333u,
                               audio, sizeof(audio));
        } else if (i == 2u) {
            offset = add_chunk(offset, BH_MEDIA_TRACK_AUDIO, 10000000u, 83333u,
                               audio, sizeof(audio));
        } else {
            offset = add_chunk(offset, BH_MEDIA_TRACK_VIDEO,
                               (uint64_t)(i - 1u) * 10000000u, 16666667u,
                               video, sizeof(video));
        }
    }
    return offset;
}

static void test_playback_timestamps_and_controls(void) {
    bh_media_player_t player;
    bh_media_event_t event;
    size_t fixture_size = make_fixture(4u);
    assert(bh_media_player_init(&player) == BH_MEDIA_RESULT_OK);
    assert(bh_media_player_load(&player, fixture, fixture_size) ==
           BH_MEDIA_RESULT_OK);
    assert(player.state == BH_MEDIA_PLAYER_READY);
    assert(player.event_count == 4u);
    assert(bh_media_player_next(&player, 0u, &event) == BH_MEDIA_RESULT_STATE);
    assert(bh_media_player_play(&player) == BH_MEDIA_RESULT_OK);

    assert(bh_media_player_next(&player, 0u, &event) == BH_MEDIA_RESULT_EVENT);
    assert(event.track == BH_MEDIA_TRACK_VIDEO && event.payload_size == 32u);
    assert(bh_media_player_next(&player, 0u, &event) == BH_MEDIA_RESULT_EVENT);
    assert(event.track == BH_MEDIA_TRACK_AUDIO && event.payload_size == 8u);
    assert(bh_media_player_next(&player, 9999999u, &event) == BH_MEDIA_RESULT_AGAIN);
    assert(bh_media_player_pause(&player) == BH_MEDIA_RESULT_OK);
    assert(bh_media_player_next(&player, 10000000u, &event) ==
           BH_MEDIA_RESULT_STATE);
    assert(bh_media_player_play(&player) == BH_MEDIA_RESULT_OK);
    assert(bh_media_player_next(&player, 10000000u, &event) ==
           BH_MEDIA_RESULT_EVENT);
    assert(event.track == BH_MEDIA_TRACK_AUDIO && event.pts_ns == 10000000u);
    assert(bh_media_player_next(&player, 19999999u, &event) ==
           BH_MEDIA_RESULT_AGAIN);
    assert(bh_media_player_next(&player, 20000000u, &event) ==
           BH_MEDIA_RESULT_EVENT);
    assert(event.track == BH_MEDIA_TRACK_VIDEO && event.pts_ns == 20000000u);
    assert(bh_media_player_next(&player, 30000000u, &event) == BH_MEDIA_RESULT_EOF);

    assert(bh_media_player_stop(&player) == BH_MEDIA_RESULT_OK);
    assert(bh_media_player_play(&player) == BH_MEDIA_RESULT_OK);
    assert(bh_media_player_next(&player, 0u, &event) == BH_MEDIA_RESULT_EVENT);
}

static void test_rejects_malformed_and_oversized_streams(void) {
    bh_media_player_t player;
    size_t fixture_size = make_fixture(1u);
    assert(bh_media_player_load(&player, fixture, fixture_size - 1u) ==
           BH_MEDIA_RESULT_INVALID);
    assert(player.state == BH_MEDIA_PLAYER_ERROR);
    assert(bh_media_player_next(&player, 0u, &(bh_media_event_t){0}) ==
           BH_MEDIA_RESULT_INVALID);

    fixture_size = make_fixture(BH_MEDIA_PLAYER_MAX_EVENTS + 1u);
    assert(bh_media_player_load(&player, fixture, fixture_size) ==
           BH_MEDIA_RESULT_CAPACITY);
    assert(player.state == BH_MEDIA_PLAYER_ERROR);
}

static void test_rejects_bad_video_shape_and_timestamp_order(void) {
    bh_media_player_t player;
    size_t fixture_size = make_fixture(1u);
    put_le16(fixture + BH_MEDIA_BHM1_HEADER_SIZE + 2u, 30u);
    assert(bh_media_player_load(&player, fixture, fixture_size) ==
           BH_MEDIA_RESULT_INVALID);

    fixture_size = make_fixture(3u);
    put_le64(fixture + BH_MEDIA_BHM1_HEADER_SIZE +
                 BH_MEDIA_BHM1_CHUNK_HEADER_SIZE + 32u + 4u,
             30000000u);
    assert(bh_media_player_load(&player, fixture, fixture_size) ==
           BH_MEDIA_RESULT_INVALID);
}

int main(void) {
    assert(bh_media_player_init(NULL) == BH_MEDIA_RESULT_INVALID);
    test_playback_timestamps_and_controls();
    test_rejects_malformed_and_oversized_streams();
    test_rejects_bad_video_shape_and_timestamp_order();
    puts("PASS: native media player bounded BHM1 playback");
    return 0;
}
