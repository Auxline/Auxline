// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../track-view.h"
#include <stddef.h>
#include <stdint.h>
static constexpr size_t encoded_limit = 16U * 1024U;
typedef struct DecodedTrack DecodedTrack;
typedef enum codecrc : uint8_t { codec_ok = 0, codec_invalid, codec_nomem, codec_error } codecrc;
codecrc track_encode(const trackref *track, char **out, size_t *out_size);
codecrc track_decode(strview encoded, DecodedTrack **out);
[[nodiscard]] const trackref *decoded_view(const DecodedTrack *track);
bool track_range_ok(const trackref *track);
