// SPDX-License-Identifier: Apache-2.0
#include "pipeline-control.h"
static bool interrupted(media_pipeline *pipeline) {
 if(!cancel_requested(pipeline)) return false;
 pipeline_clear(pipeline);
 return true;
}
static media_result finish_seek(media_pipeline *pipeline, uint64_t sample, media_error_view *error) {
 const media_result status = pipeline_reposition(pipeline, sample, false, true, 0, error);
 pipe_end_op(pipeline);
 if(status != result_ok) pipeline_clear(pipeline);
 return status;
}
static void set_end(media_pipeline *pipeline, uint64_t sample, bool explicit_end) {
 pipeline->src_end_sample = sample;
 pipeline->has_play_end = explicit_end;
}
static media_result seek_position(media_pipeline *pipeline, int64_t position_ms, media_error_view *error) {
 clear_error(error);
 uint64_t sample;
 if(!sample_at_ms(position_ms, &sample)) return result_bad_arg;
 if(!pipeline->demuxer) return error_set(error, op_failed, error_shutdown, "pipeline is not loaded");
 if(pipeline->duration_ms > 0 && position_ms > pipeline->duration_ms) return error_set(error, op_failed, bad_media_err, "seek position exceeds media duration");
 if((pipeline->own_end_sample && sample < pipeline->src_start_sample) || (pipeline->src_end_sample && sample >= pipeline->src_end_sample))
  return error_set(error, op_failed, bad_media_err, "seek position is outside the source interval");
 if(interrupted(pipeline)) return cancel_error(error);
 if(!pipeline->seekable) {
  const bool at_position = sample == pipeline->out_pos;
  if(interrupted(pipeline)) return cancel_error(error);
  if(!at_position) return error_set(error, op_failed, error_no_source, "media input is not seekable");
  return result_ok;
 }
 if(sample >= pipeline->out_pos) {
  const uint64_t delta = sample - pipeline->out_pos;
  if(delta <= pipeline->pending_frames && pipeline->pending_frames - (size_t)delta >= framesamples) {
   if(delta) {
    if(!pipeline->encoder) {
     pipeline_clear(pipeline);
     return error_set(error, op_failed, error_encode, "opus encoder reset failed");
    }
    opus_reset(pipeline->encoder);
    pending_consume(pipeline, (size_t)delta);
    pipeline->out_pos = sample;
   }
   if(interrupted(pipeline)) return cancel_error(error);
   reset_effects(pipeline);
   return result_ok;
  }
 }
 const media_result start = begin_input(pipeline, error, true, true);
 if(start != result_ok) return start;
 return finish_seek(pipeline, sample, error);
}
seek_outcome pipeline_seek(media_pipeline *pipeline, int64_t position_ms, media_error_view *error) {
 if(seek_position(pipeline, position_ms, error) == result_ok) return seek_completed;
 return !pipeline->demuxer ? seek_reset : seek_unchanged;
}
media_result pipeline_set_end(media_pipeline *pipeline, bool has_play_end_ms, int64_t play_end_ms, int64_t resume_ms, bool *continues, media_error_view *error) {
 clear_error(error);
 uint64_t resume_sample, requested_end;
 if(!sample_at_ms(resume_ms, &resume_sample) || (has_play_end_ms && !sample_at_ms(play_end_ms, &requested_end))) return result_bad_arg;
 *continues = false;
 if(!pipeline->demuxer) return error_set(error, op_failed, error_shutdown, "pipeline is not loaded");
 if(pipeline->duration_ms > 0 && resume_ms > pipeline->duration_ms) return result_ok;
 if(pipeline->own_end_sample && resume_sample < pipeline->src_start_sample) return error_set(error, op_failed, bad_media_err, "resume position precedes the source interval");
 if(interrupted(pipeline)) return cancel_error(error);
 const uint64_t end_sample = play_end_sample(pipeline, has_play_end_ms ? requested_end : 0, has_play_end_ms);
 if((pipeline->own_end_sample || has_play_end_ms) && resume_sample >= end_sample) {
  if(interrupted(pipeline)) return cancel_error(error);
  return result_ok;
 }
 if(pipeline->seekable && !pipeline->passthrough && !pipeline->eof && resume_sample == pipeline->out_pos &&
    (!end_sample || end_sample >= pipeline->out_pos + pipeline->pending_frames)) {
  set_end(pipeline, end_sample, has_play_end_ms);
  *continues = true;
  return result_ok;
 }
 if(!pipeline->seekable) {
  const bool at_position = resume_sample == pipeline->out_pos;
  if(interrupted(pipeline)) return cancel_error(error);
  if(!at_position) return error_set(error, op_failed, error_no_source, "non-seekable playback cannot be repositioned");
  if(pipeline->eof && !pipeline->pending_frames) return result_ok;
  set_end(pipeline, end_sample, has_play_end_ms);
  if(end_sample) {
   const uint64_t remaining = end_sample - resume_sample;
   if(remaining <= pipeline->pending_frames) {
    pipeline->pending_frames = (size_t)remaining;
    pipeline->eof = true;
    pipeline->end_reached = true;
   }
  }
  if(interrupted(pipeline)) return cancel_error(error);
  *continues = true;
  return result_ok;
 }
 const media_result start = begin_input(pipeline, error, true, true);
 if(start != result_ok) return start;
 set_end(pipeline, end_sample, has_play_end_ms);
 const media_result status = finish_seek(pipeline, resume_sample, error);
 *continues = status == result_ok;
 return status;
}
