// SPDX-License-Identifier: Apache-2.0
#include "../internal/cancel.h"
#include "../internal/error.h"
#include "pipeline-control.h"
#include <stdlib.h>
static bool valid_track_view(const trackref *track) {
 if(track->length_ms < 0 || track->length_ms > pipe_max_ms || track->position_ms < 0 || track->position_ms > pipe_max_ms ||
    (track->duration_verified && (track->length_ms <= 0 || track->stream)))
  return false;
 const bool has_start = track->has_source_range;
 if(track->length_ms > 0 && track->position_ms > track->length_ms) return false;
 if(has_start) {
  if(track->stream || track->length_ms <= 0 || track->source_start_ms < 0 || track->source_end_ms <= track->source_start_ms || track->source_end_ms > track->length_ms ||
     track->position_ms < track->source_start_ms || track->position_ms >= track->source_end_ms)
   return false;
 }
 return true;
}
static media_result new_opus_decoder(media_pipeline *pipeline, media_error_view *error) {
 if(pipeline->info->codec != codec_opus) return result_ok;
 if(!pipeline->info->mapping_family && pipeline->info->channels > 2) return error_set(error, op_failed, error_no_source, "unsupported opus mapping family 0 layout");
 if(pipeline->info->mapping_family && pipeline->info->mapping_family != 1) return error_set(error, op_failed, error_no_source, "unsupported opus mapping family");
 int opus_error = opus_ok;
 const opus_decoder_status status = opus_decoder_create(pipeline->info, &pipeline->decoder, &opus_error);
 if(status != opus_decoder_ok) return pipe_decoder_error(error, status, opus_error);
 return result_ok;
}
media_result pipeline_reset_pcm(media_pipeline *pipeline, media_error_view *error) {
 if(!pipeline->encoder) {
  const media_result status = new_opus_decoder(pipeline, error);
  if(status != result_ok) return status;
  const opus_writer_status writer_status = opus_writer_start(&pipeline->encoder, pipeline->opus_bitrate);
  if(writer_status != opus_writer_ok) return pipe_writer_error(error, writer_status, opus_ok);
  pipeline->enc_buffers = malloc(sizeof(*pipeline->enc_buffers));
  if(!pipeline->enc_buffers) return result_oom;
 }
 if(pipeline->info->codec == codec_opus) {
  int opus_error = opus_ok;
  const opus_decoder_status reset_status = opus_decoder_reset(&pipeline->decoder, pipeline->info->opus_gain_q8, &opus_error);
  if(reset_status != opus_decoder_ok) return pipe_decoder_error(error, reset_status, opus_error);
 }
 if(!writer_reset(&pipeline->encoder)) return error_set(error, op_failed, error_encode, "opus encoder reset failed");
 return result_ok;
}
media_result pipeline_create(int32_t bitrate, uint32_t fade_frames, media_pipeline **out) {
 *out = nullptr;
 if(bitrate < opus_min_bps || bitrate > opus_max_bps || fade_frames > 100) return result_bad_arg;
 media_pipeline *pipeline = calloc(1, sizeof(*pipeline));
 if(!pipeline) return result_oom;
 pipeline->opus_bitrate = bitrate;
 pipeline->fade_length = fade_frames;
 pipeline->effects.volume_percent = 100;
 pipeline->effects.channel_mix.left_to_left = 1.0f;
 pipeline->effects.channel_mix.right_to_right = 1.0f;
 equalizer_init();
 pipeline->effects.low_pass.smoothing = 1.0f;
 pipeline->effects.tremolo.frequency = 2.0f;
 pipeline->effects.distortion.sin_scale = 1.0f;
 pipeline->effects.distortion.cos_scale = 1.0f;
 pipeline->effects.distortion.tan_scale = 1.0f;
 pipeline->effects.distortion.scale = 1.0f;
 pipeline->effects.vibrato.frequency = 2.0f;
 pipeline->effects.vibrato.depth = 0.5f;
 pipeline->effects.reverb.decay = 1.5f;
 pipeline->effects.reverb.damping = 0.5f;
 *out = pipeline;
 return result_ok;
}
static media_result load_input(media_pipeline *pipeline, const trackref *track, bool has_expected_size, uint64_t expected_size, bool has_play_end_ms, int64_t play_end_ms,
                               uint64_t start_sample, media_error_view *error) {
 const bool stream_source = track->stream;
 const bool has_source_range = track->has_source_range;
 uint64_t actual_size = 0;
 bool size_known = false;
 const iorc io_status = media_input_size(pipeline->input, &actual_size, &size_known);
 if(has_expected_size && (io_status != io_ok || !size_known || actual_size != expected_size))
  return io_status == io_ok ? error_set(error, op_failed, bad_media_err, "media input size does not match the expected size")
                            : pipeline_io_error(error, io_status, "media input size query failed");
 if(io_status != io_ok) return pipeline_io_error(error, io_status, "media input capability probe failed");
 const bool input_seekable = in_is_seekable(pipeline->input);
 const bool live_source = stream_source && track->length_ms == 0;
 if(live_source && (has_expected_size || has_play_end_ms))
  return error_set(error, op_failed, error_no_source, "live media input must have unknown size and no finite playback end");
 if((!input_seekable || live_source) && start_sample) return error_set(error, op_failed, error_no_source, "non-seekable media must start at position zero");
 if(has_source_range && (!input_seekable || live_source)) return error_set(error, op_failed, error_no_source, "a bounded media source requires a seekable input");
 pipeline->seekable = input_seekable && !live_source;
 const ioref io = in_borrow_io(pipeline->input);
 const int64_t checked_duration_ms = track->duration_verified ? track->length_ms : 0;
 mediastatus media_status = demux_open(&io, checked_duration_ms, &pipeline->demuxer);
 if(media_status != media_ok) return pipe_media_error(error, media_status, "no supported media demuxer accepted the input");
 pipeline->info = demuxer_get_info(pipeline->demuxer);
 if(pipeline->info->duration_ms < 0 || pipeline->info->duration_ms > pipe_max_ms) return error_set(error, op_failed, bad_media_err, "demuxer returned invalid media information");
 pipeline->duration_ms = live_source ? 0 : (pipeline->info->duration_ms > 0 ? pipeline->info->duration_ms : track->length_ms);
 if(pipeline->duration_ms > 0 && track->position_ms > pipeline->duration_ms) return error_set(error, op_failed, bad_media_err, "track position exceeds media duration");
 if(track->has_source_range) {
  if(!sample_at_ms(track->source_start_ms, &pipeline->src_start_sample) || !sample_at_ms(track->source_end_ms, &pipeline->src_end_sample) ||
     (pipeline->duration_ms > 0 && track->source_end_ms > pipeline->duration_ms))
   return error_set(error, op_failed, bad_media_err, "track source interval exceeds media duration");
  pipeline->has_src_start = true;
  pipeline->has_source_end = true;
  pipeline->own_end_sample = pipeline->src_end_sample;
 }
 if(has_play_end_ms) {
  uint64_t playback_end = 0;
  if(!sample_at_ms(play_end_ms, &playback_end)) return result_bad_arg;
  if(!pipeline->has_source_end || playback_end < pipeline->src_end_sample) pipeline->src_end_sample = playback_end;
  pipeline->has_source_end = true;
  pipeline->has_play_end = true;
 }
 if(pipeline->has_source_end && ((pipeline->has_src_start && pipeline->src_end_sample <= pipeline->src_start_sample) || start_sample >= pipeline->src_end_sample))
  return error_set(error, op_failed, bad_media_err, "requested playback interval is empty");
 if(pipeline->has_src_start && start_sample < pipeline->src_start_sample) return error_set(error, op_failed, bad_media_err, "track position precedes the source interval");
 const media_result repos_status = pipeline_reposition(pipeline, start_sample, true, true, 0, error);
 if(repos_status == result_ok && stream_source && !pipeline->pending_frames && pipeline->eof)
  return error_set(error, op_failed, bad_media_err, "live stream ended before producing audio");
 return repos_status;
}
media_result pipeline_load(media_pipeline *pipeline, const trackref *track, bool has_expected_size, uint64_t expected_size, bool has_play_end_ms, int64_t play_end_ms,
                           media_input *input, cancel_token *cancel, media_error_view *error) {
 clear_error(error);
 if(!valid_track_view(track) || (has_play_end_ms && play_end_ms < 0)) return result_bad_arg;
 pipeline_clear(pipeline);
 const bool stream_source = track->stream;
 if(!has_expected_size && !stream_source && !in_is_segmented(input)) return error_set(error, op_failed, bad_media_err, "finite media input requires a known expected size");
 uint64_t start_sample = 0;
 if(!sample_at_ms(track->position_ms, &start_sample)) return result_bad_arg;
 pipeline->input = input;
 input_retain(input);
 pipeline->cancel = cancel;
 cancel_retain(cancel);
 const iorc io_status = pipe_begin_op(pipeline);
 if(io_status != io_ok) {
  const media_result result = pipeline_io_error(error, io_status, "media input operation could not start");
  pipeline_clear(pipeline);
  return result;
 }
 const media_result result = load_input(pipeline, track, has_expected_size, expected_size, has_play_end_ms, play_end_ms, start_sample, error);
 pipe_end_op(pipeline);
 if(result != result_ok) pipeline_clear(pipeline);
 return result;
}
void pipeline_release(media_pipeline *pipeline) {
 if(!pipeline) return;
 pipeline_clear(pipeline);
 free(pipeline->timescale);
 reverb_release(pipeline);
 free(pipeline);
}
