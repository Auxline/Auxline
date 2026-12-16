// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../internal/cancel.h"
#include "../internal/error.h"
#include "pipeline-state.h"
#include <stdlib.h>
#define pipe_max_ms INT64_C(8640000000)
static inline void clear_error(media_error_view *error) {
 if(error) *error = (media_error_view){};
}
static inline bool sample_at_ms(int64_t milliseconds, uint64_t *sample) {
 if(milliseconds < 0 || milliseconds > pipe_max_ms) return false;
 *sample = (uint64_t)milliseconds * (pcm_rate / 1000U);
 return true;
}
static inline void pipe_end_op(media_pipeline *pipeline) {
 if(!pipeline->input_active) return;
 pipeline->input_active = false;
 in_end_op(pipeline->input);
}
static inline iorc pipe_begin_op(media_pipeline *pipeline) {
 if(pipeline->input_active) return io_busy;
 const iorc status = in_begin_op(pipeline->input, pipeline->cancel, 0);
 pipeline->input_active = status == io_ok;
 return status;
}
media_result pipeline_io_error(media_error_view *error, iorc status, const char *context);
void pipeline_clear(media_pipeline *pipeline);
static inline media_result begin_input(media_pipeline *pipeline, media_error_view *error, bool keep_busy, bool keep_timeout) {
 const iorc status = pipe_begin_op(pipeline);
 if(status == io_ok) return result_ok;
 const media_result result = pipeline_io_error(error, status, "media input operation could not start");
 if(!(keep_busy && status == io_busy) && !(keep_timeout && status == io_timeout)) pipeline_clear(pipeline);
 return result;
}
static inline media_result premature_end(const media_pipeline *pipeline, media_error_view *error) {
 if(pipeline->duration_ms > 2000 && pipeline->out_pos / (pcm_rate / 1000U) < (uint64_t)(pipeline->duration_ms - 2000))
  return error_set(error, op_failed, error_network, "media input ended before the declared duration");
 return result_ok;
}
media_result pipe_decoder_error(media_error_view *error, opus_decoder_status status, int opus_error);
static inline bool cancel_requested(const media_pipeline *pipeline) { return pipeline != nullptr && cancel_wanted(pipeline->cancel); }
static inline media_result cancel_error(media_error_view *error) { return error_set(error, result_cancelled, error_cancelled, "pipeline operation was cancelled"); }
static inline void reset_effects(media_pipeline *pipeline) {
 eq_reset(&pipeline->effects.equalizer);
 lowpass_state_reset(&pipeline->effects.low_pass);
 reverb_reset(&pipeline->effects.reverb);
 if(pipeline->effects.reverb.mix == 0.0f) reverb_release(pipeline);
 pipeline->effects.rotation.phase = 0.0;
 pipeline->effects.tremolo.phase = 0.0;
 vibrato_state_reset(&pipeline->effects.vibrato);
 meter_reset(&pipeline->visualization);
 pipeline->fade_frames = 0;
 pipeline->fade_queued = false;
 if(pipeline->timescale) {
  pipeline->ts_glide = 0;
  pipeline->ts_draining = false;
  if(pipeline->ts_target_step == 1.0 && pipeline->ts_target_tempo == 1.0) {
   free(pipeline->timescale);
   pipeline->timescale = nullptr;
  } else {
   pipeline->timescale_step = pipeline->ts_target_step;
   pipeline->ts_tempo = pipeline->ts_target_tempo;
   ts_configure(pipeline->timescale, pipeline->timescale_step, pipeline->ts_tempo);
   ts_reset(pipeline->timescale);
  }
 }
}
static inline void pending_consume(media_pipeline *pipeline, size_t frames) {
 if(frames > pipeline->pending_frames) frames = pipeline->pending_frames;
 if(frames) {
  size_t next_read = pipeline->pending_read + frames;
  if(next_read >= pipeline->pending_cap) next_read -= pipeline->pending_cap;
  pipeline->pending_read = next_read;
 }
 pipeline->pending_frames -= frames;
 if(!pipeline->pending_frames) pipeline->pending_read = 0;
}
bool warm_encoder(media_pipeline *pipeline);
media_result pipeline_reset_pcm(media_pipeline *pipeline, media_error_view *error);
media_result pipeline_reposition(media_pipeline *pipeline, uint64_t sample, bool initial, bool allow_pass, uint64_t decode_lead, media_error_view *error);
