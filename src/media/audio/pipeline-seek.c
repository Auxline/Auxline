// SPDX-License-Identifier: Apache-2.0
#include "pipeline-control.h"
static bool interrupted(media_pipeline *pipeline) {
 if(!cancel_requested(pipeline)) return false;
 pipeline_clear(pipeline);
 return true;
}
static media_result start_seek(media_pipeline *pipeline, media_error_view *error) {
 const iorc status = pipe_begin_op(pipeline);
 if(status == io_ok) return result_ok;
 if(status != io_busy && status != io_timeout) pipeline_clear(pipeline);
 return pipeline_io_error(error, status, "media input operation could not start");
}
static media_result finish_seek(media_pipeline *pipeline, uint64_t sample, media_error_view *error) {
 const media_result status = pipeline_reposition(pipeline, sample, false, true, 0, error);
 pipe_end_op(pipeline);
 if(status != result_ok) pipeline_clear(pipeline);
 return status;
}
static void set_end(media_pipeline *pipeline, bool bounded, uint64_t sample, bool explicit_end) {
 pipeline->has_source_end = bounded;
 pipeline->src_end_sample = sample;
 pipeline->has_play_end = explicit_end;
}
static media_result seek_position(media_pipeline *pipeline, int64_t position_ms, media_error_view *error) {
 clear_error(error);
 if(position_ms < 0 || position_ms > pipe_max_ms) return result_bad_arg;
 if(!pipeline->demuxer) return error_set(error, op_failed, error_shutdown, "pipeline is not loaded");
 if(pipeline->duration_ms > 0 && position_ms > pipeline->duration_ms) return error_set(error, op_failed, bad_media_err, "seek position exceeds media duration");
 uint64_t sample = 0;
 if(!sample_at_ms(position_ms, &sample)) return result_bad_arg;
 if((pipeline->has_src_start && sample < pipeline->src_start_sample) || (pipeline->has_source_end && sample >= pipeline->src_end_sample))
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
    if(!writer_reset(&pipeline->encoder)) {
     pipeline_clear(pipeline);
     return error_set(error, op_failed, error_encode, "opus encoder reset failed");
    }
    pending_consume(pipeline, (size_t)delta);
    pipeline->out_pos = sample;
   }
   if(interrupted(pipeline)) return cancel_error(error);
   reset_effects(pipeline);
   return result_ok;
  }
 }
 const media_result start = start_seek(pipeline, error);
 if(start != result_ok) return start;
 return finish_seek(pipeline, sample, error);
}
seek_outcome pipeline_seek(media_pipeline *pipeline, int64_t position_ms, media_error_view *error) {
 if(seek_position(pipeline, position_ms, error) == result_ok) return seek_completed;
 return !pipeline->demuxer ? seek_reset : seek_unchanged;
}
media_result pipeline_set_end(media_pipeline *pipeline, bool has_play_end_ms, int64_t play_end_ms, int64_t resume_ms, bool *continues, media_error_view *error) {
 clear_error(error);
 if(resume_ms < 0 || resume_ms > pipe_max_ms || (has_play_end_ms && (play_end_ms < 0 || play_end_ms > pipe_max_ms))) return result_bad_arg;
 *continues = false;
 if(!pipeline->demuxer) return error_set(error, op_failed, error_shutdown, "pipeline is not loaded");
 uint64_t resume_sample = 0;
 if(!sample_at_ms(resume_ms, &resume_sample)) return result_bad_arg;
 if(pipeline->duration_ms > 0 && resume_ms > pipeline->duration_ms) return result_ok;
 if(pipeline->has_src_start && resume_sample < pipeline->src_start_sample) return error_set(error, op_failed, bad_media_err, "resume position precedes the source interval");
 if(interrupted(pipeline)) return cancel_error(error);
 bool has_end = pipeline->has_src_start;
 uint64_t end_sample = pipeline->own_end_sample;
 if(has_play_end_ms) {
  uint64_t requested_end = 0;
  if(!sample_at_ms(play_end_ms, &requested_end)) return result_bad_arg;
  if(!has_end || requested_end < end_sample) end_sample = requested_end;
  has_end = true;
 }
 if(has_end && resume_sample >= end_sample) {
  if(interrupted(pipeline)) return cancel_error(error);
  return result_ok;
 }
 if(has_end && pipeline->has_src_start && end_sample <= pipeline->src_start_sample) return error_set(error, op_failed, bad_media_err, "playback interval is empty");
 if(pipeline->seekable && !pipeline->passthrough && !pipeline->eof && resume_sample == pipeline->out_pos &&
    (!has_end || end_sample >= pipeline->out_pos + pipeline->pending_frames)) {
  set_end(pipeline, has_end, end_sample, has_play_end_ms);
  *continues = true;
  return result_ok;
 }
 if(!pipeline->seekable) {
  const bool at_position = resume_sample == pipeline->out_pos;
  if(interrupted(pipeline)) return cancel_error(error);
  if(!at_position) return error_set(error, op_failed, error_no_source, "non-seekable playback cannot be repositioned");
  if(pipeline->eof && !pipeline->pending_frames) return result_ok;
  set_end(pipeline, has_end, end_sample, has_play_end_ms);
  if(has_end) {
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
 const media_result start = start_seek(pipeline, error);
 if(start != result_ok) return start;
 set_end(pipeline, has_end, end_sample, has_play_end_ms);
 const media_result status = finish_seek(pipeline, resume_sample, error);
 *continues = status == result_ok;
 return status;
}
