// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../audio.h"
#include "../internal/media-input.h"
#include "../codec/demux.h"
#include "effects/effects.h"
#include "effects/low-pass.h"
#include "effects/timescale.h"
#include "../media.h"
#include "meter.h"
#include "opus-decoder.h"
#include "opus-writer.h"
#include <stdlib.h>
typedef struct audio_fx {
 eq_state equalizer;
 low_pass_state low_pass;
 rotation_state rotation;
 tremolo_state tremolo;
 media_distortion distortion;
 vibrato_state vibrato;
 reverb_state reverb;
 stereomix channel_mix;
 int32_t volume_percent;
} audio_fx;
typedef struct encode_buffers {
 float input[mixed_samples];
 uint8_t encoded[opus_enc_max];
 audio_fx fade_to;
} encode_buffers;
struct media_pipeline {
 bool input_active;
 media_input *input;
 cancel_token *cancel;
 MediaDemuxer *demuxer;
 const mediainfo *info;
 opus_reader decoder;
 OpusEncoder *encoder;
 audio_fx effects;
 audio_fx fade_from;
 uint32_t fade_frames;
 int seek_ramp;
 int seek_samples;
 int pause_ramp;
 int pause_samples;
 bool fade_queued;
 bool effects_primed;
 meter visualization;
 reverb_hist *reverb_history;
 MediaTimescale *timescale;
 double timescale_step;
 double ts_tempo;
 double ts_target_step;
 double ts_target_tempo;
 uint32_t ts_glide;
 bool ts_draining;
 float last_input[pcm_channels];
 int32_t opus_bitrate;
 uint32_t fade_length;
 float *decoded;
 size_t decoded_cap;
 float *pending;
 size_t pending_cap;
 encode_buffers *enc_buffers;
 size_t pending_read;
 size_t pending_frames;
 int64_t duration_ms;
 uint64_t target_sample;
 uint64_t out_pos;
 uint64_t src_start_sample;
 uint64_t src_end_sample;
 uint64_t own_end_sample;
 bool has_play_end;
 int64_t dec_pos;
 bool first_output;
 bool eof;
 bool end_reached;
 bool seekable;
 bool passthrough;
 bool pass_started;
 bool pass_blocked;
 int64_t pass_next;
 int64_t pcm_src_offset;
};
static inline uint64_t play_end_sample(const media_pipeline *pipeline, uint64_t requested, bool explicit_end) {
 const uint64_t bound = pipeline->own_end_sample;
 return explicit_end && (!bound || requested < bound) ? requested : bound;
}
static inline void effects_copy(audio_fx *destination, const audio_fx *source) {
 reverb_hist *history = destination->reverb.history;
 *destination = *source;
 destination->reverb.history = history;
 if(history && source->reverb.mix > 0.0f) *history = *source->reverb.history;
}
static inline void reverb_release(media_pipeline *pipeline) {
 free(pipeline->reverb_history);
 pipeline->reverb_history = nullptr;
 pipeline->effects.reverb.history = nullptr;
 pipeline->fade_from.reverb.history = nullptr;
}
static inline void fade_capture(media_pipeline *pipeline) {
 if(!pipeline->effects_primed || !pipeline->fade_length || pipeline->fade_queued || pipeline->fade_frames == pipeline->fade_length) return;
 if(pipeline->fade_frames) {
  audio_fx *fade_to = &pipeline->enc_buffers->fade_to;
  fade_to->reverb.history = pipeline->reverb_history ? &pipeline->reverb_history[2] : nullptr;
  effects_copy(fade_to, &pipeline->effects);
  pipeline->fade_queued = true;
  return;
 }
 effects_copy(&pipeline->fade_from, &pipeline->effects);
 pipeline->fade_frames = pipeline->fade_length;
}
