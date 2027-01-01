#include "bharat/stacks/media/player.h"

static uint16_t media_get_le16(const uint8_t *data) {
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static uint32_t media_get_le32(const uint8_t *data) {
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static uint64_t media_get_le64(const uint8_t *data) {
    return (uint64_t)media_get_le32(data) |
           ((uint64_t)media_get_le32(data + 4) << 32);
}

static bh_media_result_t media_fail(bh_media_player_t *player,
                                    bh_media_result_t error) {
    player->event_count = 0u;
    player->next_event = 0u;
    player->state = BH_MEDIA_PLAYER_ERROR;
    player->error = error;
    return error;
}

bh_media_result_t bh_media_player_init(bh_media_player_t *player) {
    if (player == NULL) {
        return BH_MEDIA_RESULT_INVALID;
    }

    *player = (bh_media_player_t){0};
    player->state = BH_MEDIA_PLAYER_EMPTY;
    player->error = BH_MEDIA_RESULT_OK;
    return BH_MEDIA_RESULT_OK;
}

bh_media_result_t bh_media_player_load(bh_media_player_t *player,
                                       const uint8_t *stream,
                                       size_t stream_size) {
    if (player == NULL) {
        return BH_MEDIA_RESULT_INVALID;
    }
    (void)bh_media_player_init(player);
    if (stream == NULL || stream_size < BH_MEDIA_BHM1_HEADER_SIZE ||
        stream[0] != 'B' || stream[1] != 'H' ||
        stream[2] != 'M' || stream[3] != '1' ||
        media_get_le16(stream + 4) != 1u || stream[15] != 0u) {
        return media_fail(player, BH_MEDIA_RESULT_INVALID);
    }

    player->width = media_get_le16(stream + 6);
    player->height = media_get_le16(stream + 8);
    player->sample_rate = media_get_le32(stream + 10);
    player->channels = stream[14];
    if (player->width == 0u || player->height == 0u ||
        player->sample_rate < 8000u || player->sample_rate > 192000u ||
        (player->channels != 1u && player->channels != 2u)) {
        return media_fail(player, BH_MEDIA_RESULT_INVALID);
    }

    const uint64_t video_size =
        (uint64_t)player->width * (uint64_t)player->height * 2u;
    if (video_size > BH_MEDIA_PLAYER_MAX_PAYLOAD) {
        return media_fail(player, BH_MEDIA_RESULT_CAPACITY);
    }

    size_t offset = BH_MEDIA_BHM1_HEADER_SIZE;
    uint64_t last_pts_ns = 0u;
    bool have_last_pts = false;
    while (offset < stream_size) {
        if (stream_size - offset < BH_MEDIA_BHM1_CHUNK_HEADER_SIZE) {
            return media_fail(player, BH_MEDIA_RESULT_INVALID);
        }
        const uint8_t *header = stream + offset;
        const uint8_t track = header[0];
        const uint16_t payload_size = media_get_le16(header + 2);
        const uint64_t pts_ns = media_get_le64(header + 4);
        const uint32_t duration_ns = media_get_le32(header + 12);
        offset += BH_MEDIA_BHM1_CHUNK_HEADER_SIZE;

        if (header[1] != 0u || payload_size == 0u || duration_ns == 0u ||
            payload_size > BH_MEDIA_PLAYER_MAX_PAYLOAD ||
            (size_t)payload_size > stream_size - offset ||
            (have_last_pts && pts_ns < last_pts_ns) ||
            UINT64_MAX - pts_ns < duration_ns) {
            return media_fail(player, BH_MEDIA_RESULT_INVALID);
        }
        if (player->event_count == BH_MEDIA_PLAYER_MAX_EVENTS) {
            return media_fail(player, BH_MEDIA_RESULT_CAPACITY);
        }

        if ((track == BH_MEDIA_TRACK_VIDEO &&
             payload_size != (uint16_t)video_size) ||
            (track == BH_MEDIA_TRACK_AUDIO &&
             payload_size % (uint16_t)(player->channels * 2u) != 0u) ||
            (track != BH_MEDIA_TRACK_VIDEO && track != BH_MEDIA_TRACK_AUDIO)) {
            return media_fail(player, BH_MEDIA_RESULT_INVALID);
        }

        bh_media_event_t *event = &player->events[player->event_count];
        event->track = (bh_media_track_t)track;
        event->pts_ns = pts_ns;
        event->duration_ns = duration_ns;
        event->payload_size = payload_size;
        for (uint16_t i = 0u; i < payload_size; i++) {
            event->payload[i] = stream[offset + i];
        }
        player->event_count++;
        last_pts_ns = pts_ns;
        have_last_pts = true;
        offset += payload_size;
    }

    if (player->event_count == 0u) {
        return media_fail(player, BH_MEDIA_RESULT_INVALID);
    }
    player->state = BH_MEDIA_PLAYER_READY;
    return BH_MEDIA_RESULT_OK;
}

bh_media_result_t bh_media_player_play(bh_media_player_t *player) {
    if (player == NULL || player->state == BH_MEDIA_PLAYER_ERROR) {
        return player == NULL ? BH_MEDIA_RESULT_INVALID : player->error;
    }
    if (player->state == BH_MEDIA_PLAYER_EMPTY ||
        player->state == BH_MEDIA_PLAYER_PLAYING) {
        return BH_MEDIA_RESULT_STATE;
    }
    if (player->state == BH_MEDIA_PLAYER_STOPPED) {
        player->next_event = 0u;
    }
    player->state = BH_MEDIA_PLAYER_PLAYING;
    return BH_MEDIA_RESULT_OK;
}

bh_media_result_t bh_media_player_pause(bh_media_player_t *player) {
    if (player == NULL) {
        return BH_MEDIA_RESULT_INVALID;
    }
    if (player->state != BH_MEDIA_PLAYER_PLAYING) {
        return player->state == BH_MEDIA_PLAYER_ERROR
                   ? player->error
                   : BH_MEDIA_RESULT_STATE;
    }
    player->state = BH_MEDIA_PLAYER_PAUSED;
    return BH_MEDIA_RESULT_OK;
}

bh_media_result_t bh_media_player_stop(bh_media_player_t *player) {
    if (player == NULL) {
        return BH_MEDIA_RESULT_INVALID;
    }
    if (player->state == BH_MEDIA_PLAYER_EMPTY ||
        player->state == BH_MEDIA_PLAYER_ERROR) {
        return player->state == BH_MEDIA_PLAYER_ERROR
                   ? player->error
                   : BH_MEDIA_RESULT_STATE;
    }
    player->next_event = 0u;
    player->state = BH_MEDIA_PLAYER_STOPPED;
    return BH_MEDIA_RESULT_OK;
}

bh_media_result_t bh_media_player_next(bh_media_player_t *player,
                                       uint64_t media_time_ns,
                                       bh_media_event_t *out_event) {
    if (player == NULL || out_event == NULL) {
        return BH_MEDIA_RESULT_INVALID;
    }
    if (player->state == BH_MEDIA_PLAYER_ERROR) {
        return player->error;
    }
    if (player->state != BH_MEDIA_PLAYER_PLAYING) {
        return BH_MEDIA_RESULT_STATE;
    }
    if (player->next_event >= player->event_count) {
        return BH_MEDIA_RESULT_EOF;
    }
    const bh_media_event_t *event = &player->events[player->next_event];
    if (event->pts_ns > media_time_ns) {
        return BH_MEDIA_RESULT_AGAIN;
    }
    *out_event = *event;
    player->next_event++;
    return BH_MEDIA_RESULT_EVENT;
}
