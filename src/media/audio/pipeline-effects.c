// SPDX-License-Identifier: Apache-2.0
#include "pipeline-state.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
void pipeline_set_volume(media_pipeline *pipeline, int32_t volume_percent) {
 const int32_t clamped = volume_percent < 0 ? 0 : (volume_percent > 1000 ? 1000 : volume_percent);
 if(clamped != pipeline->effects.volume_percent) fade_capture(pipeline);
 pipeline->effects.volume_percent = clamped;
}
media_result pipeline_set_bitrate(media_pipeline *pipeline, int32_t bitrate) {
 if(bitrate < opus_min_bps || bitrate > opus_max_bps) return result_bad_arg;
 if(bitrate == pipeline->opus_bitrate) return result_ok;
 if(pipeline->encoder && !writer_set_bitrate(pipeline->encoder, bitrate)) return op_failed;
 pipeline->opus_bitrate = bitrate;
 return result_ok;
}
media_result pipeline_set_smoothing(media_pipeline *pipeline, uint32_t frames) {
 if(frames > 100) return result_bad_arg;
 if(pipeline->fade_frames) pipeline->fade_frames = (pipeline->fade_frames * frames + pipeline->fade_length - 1U) / pipeline->fade_length;
 if(!pipeline->fade_frames) {
  pipeline->fade_queued = false;
  if(pipeline->effects.reverb.mix == 0.0f) reverb_release(pipeline);
 }
 pipeline->fade_length = frames;
 if(pipeline->ts_glide > frames) pipeline->ts_glide = frames != 0 ? frames : 1;
 return result_ok;
}
static void set_lowpass(media_pipeline *pipeline, float smoothing) {
 low_pass_state *state = &pipeline->effects.low_pass;
 if(smoothing != state->smoothing) {
  fade_capture(pipeline);
  const bool reset = (state->smoothing > 1.0f) != (smoothing > 1.0f);
  state->smoothing = smoothing;
  if(reset) lowpass_state_reset(state);
 }
}
static media_result set_timescale(media_pipeline *pipeline, media_timescale timescale) {
 const bool identity = timescale.speed == 1.0f && timescale.pitch == 1.0f && timescale.rate == 1.0f;
 const double step = identity ? 1.0 : (double)timescale.pitch * (double)timescale.rate;
 const double tempo = identity ? 1.0 : (double)timescale.speed / (double)timescale.pitch;
 if(!pipeline->timescale) {
  if(identity) return result_ok;
  pipeline->timescale = ts_create();
  if(!pipeline->timescale) return result_oom;
  pipeline->timescale_step = 1.0;
  pipeline->ts_tempo = 1.0;
 }
 pipeline->ts_target_step = step;
 pipeline->ts_target_tempo = tempo;
 pipeline->ts_draining = false;
 if(pipeline->effects_primed && pipeline->fade_length && (pipeline->timescale_step != step || pipeline->ts_tempo != tempo)) {
  pipeline->ts_glide = pipeline->fade_length;
  return result_ok;
 }
 pipeline->ts_glide = 0;
 pipeline->timescale_step = step;
 pipeline->ts_tempo = tempo;
 ts_configure(pipeline->timescale, step, tempo);
 pipeline->ts_draining = identity;
 return result_ok;
}
static media_result set_reverb(media_pipeline *pipeline, media_reverb reverb) {
 reverb_state *state = &pipeline->effects.reverb;
 if(state->mix == reverb.mix && state->decay == reverb.decay && state->damping == reverb.damping) return result_ok;
 if(reverb.mix > 0.0f && !pipeline->reverb_history) {
  pipeline->reverb_history = calloc(3, sizeof(*pipeline->reverb_history));
  if(!pipeline->reverb_history) return result_oom;
  state->history = &pipeline->reverb_history[0];
  pipeline->fade_from.reverb.history = &pipeline->reverb_history[1];
 }
 fade_capture(pipeline);
 reverb_set(state, reverb.mix, reverb.decay, reverb.damping);
 if(state->mix == 0.0f && !pipeline->fade_frames) reverb_release(pipeline);
 return result_ok;
}
static void set_rotation(media_pipeline *pipeline, float rotation_hz) {
 if(rotation_hz != pipeline->effects.rotation.rotation_hz) {
  fade_capture(pipeline);
  pipeline->effects.rotation.rotation_hz = rotation_hz;
 }
}
static void set_tremolo(media_pipeline *pipeline, media_tremolo tremolo) {
 if(tremolo.frequency != pipeline->effects.tremolo.frequency || tremolo.depth != pipeline->effects.tremolo.depth) {
  fade_capture(pipeline);
  pipeline->effects.tremolo.frequency = tremolo.frequency;
  pipeline->effects.tremolo.depth = tremolo.depth;
 }
}
static bool distortion_equal(const media_distortion *left, const media_distortion *right) {
 return left->sin_offset == right->sin_offset && left->sin_scale == right->sin_scale && left->cos_offset == right->cos_offset && left->cos_scale == right->cos_scale &&
        left->tan_offset == right->tan_offset && left->tan_scale == right->tan_scale && left->offset == right->offset && left->scale == right->scale;
}
static void set_distortion(media_pipeline *pipeline, media_distortion distortion) {
 if(!distortion_equal(&distortion, &pipeline->effects.distortion)) {
  fade_capture(pipeline);
  pipeline->effects.distortion = distortion;
 }
}
static void set_vibrato(media_pipeline *pipeline, media_vibrato vibrato) {
 vibrato_state *state = &pipeline->effects.vibrato;
 if(vibrato.enabled != state->enabled || vibrato.frequency != state->frequency || vibrato.depth != state->depth) {
  fade_capture(pipeline);
  if(!state->enabled && vibrato.enabled) vibrato_state_reset(state);
  state->enabled = vibrato.enabled;
  state->frequency = vibrato.frequency;
  state->depth = vibrato.depth;
 }
}
static void set_channelmix(media_pipeline *pipeline, stereomix mix) {
 if(mix.left_to_left != pipeline->effects.channel_mix.left_to_left || mix.left_to_right != pipeline->effects.channel_mix.left_to_right ||
    mix.right_to_left != pipeline->effects.channel_mix.right_to_left || mix.right_to_right != pipeline->effects.channel_mix.right_to_right)
  fade_capture(pipeline);
 pipeline->effects.channel_mix = mix;
}
static void set_equalizer(media_pipeline *pipeline, const float gains[static eq_bands]) {
 if(memcmp(gains, pipeline->effects.equalizer.gains, sizeof(pipeline->effects.equalizer.gains))) {
  fade_capture(pipeline);
  eq_set_gains(&pipeline->effects.equalizer, gains);
 }
}
bool pipeline_filters(media_pipeline *pipeline, const filter_values *v) {
 const unsigned enabled = v->present;
 const bool vibrato = (enabled & (1U << vib_filter)) != 0;
 set_lowpass(pipeline, enabled & (1U << low_filter) ? v->smoothing : 1.0f);
 if(set_reverb(pipeline, enabled & (1U << verb_filter) ? v->reverb : (media_reverb){0, 1.5f, 0.5f}) != result_ok) return false;
 set_channelmix(pipeline, enabled & (1U << mix_filter) ? v->channel_mix : (stereomix){1, 0, 0, 1});
 set_rotation(pipeline, enabled & (1U << rot_filter) ? v->rotation : 0.0f);
 set_distortion(pipeline, enabled & (1U << dist_filter) ? v->distortion : (media_distortion){0, 1, 0, 1, 0, 1, 0, 1});
 set_vibrato(pipeline, vibrato ? (media_vibrato){v->vibrato.depth > 0, v->vibrato.frequency, v->vibrato.depth} : (media_vibrato){false, 2, 0});
 set_tremolo(pipeline, enabled & (1U << trem_filter) ? v->tremolo : (media_tremolo){2, 0});
 set_equalizer(pipeline, v->gains);
 return set_timescale(pipeline, enabled & (1U << time_filter) ? v->timescale : (media_timescale){1, 1, 1}) == result_ok;
}
