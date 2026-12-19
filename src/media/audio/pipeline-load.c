// SPDX-License-Identifier: Apache-2.0
#include "../internal/error.h"
#include "pipeline-control.h"
#include <stdlib.h>
static bool valid_track_view(const trackref *track, uint64_t *start) {
 if(track->length_ms < 0 || track->length_ms > pipe_max_ms || !sample_at_ms(track->position_ms, start) || (track->duration_verified && (track->length_ms <= 0 || track->stream)))
  return false;
 return (!track->length_ms || track->position_ms <= track->length_ms) && track_in_range(track, track->position_ms);
}
media_result pipeline_reset_pcm(media_pipeline *pipeline, media_error_view *error) {
 if(pipeline->encoder) {
  if(pipeline->decoder) opus_rewind(pipeline->decoder);
  opus_reset(pipeline->encoder);
  return result_ok;
 }
 const mediainfo *info = pipeline->info;
 if(info->codec == codec_opus) {
  pipeline->decoder = opus_decoder_create((uint8_t)info->channels, info->opus_streams, info->coupled_streams, info->opus_mapping, info->opus_gain_q8);
  if(!pipeline->decoder) return result_oom;
 }
 pipeline->encoder = opus_encoder_create(pipeline->opus_bitrate);
 if(!pipeline->encoder) return error_set(error, op_failed, error_encode, "opus encode failed");
 pipeline->enc_buffers = malloc(sizeof(*pipeline->enc_buffers));
 return pipeline->enc_buffers ? result_ok : result_oom;
}
media_result pipeline_create(int32_t bitrate, uint32_t fade_frames, media_pipeline **out) {
 *out = nullptr;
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
static media_result load_input(media_pipeline *pipeline, const trackref *track, uint64_t expected_size, int64_t play_end_ms, uint64_t start_sample, media_error_view *error) {
 const bool stream_source = track->stream;
 const bool has_source_range = track->has_source_range;
 uint64_t actual_size = 0;
 const iorc io_status = media_input_size(pipeline->input, &actual_size);
 if(expected_size && (io_status != io_ok || actual_size != expected_size))
  return io_status == io_ok ? error_set(error, op_failed, bad_media_err, "media input size does not match the expected size")
                            : pipeline_io_error(error, io_status, "media input size query failed");
 if(io_status != io_ok) return pipeline_io_error(error, io_status, "media input capability probe failed");
 const bool input_seekable = in_is_seekable(pipeline->input);
 const bool live_source = stream_source && track->length_ms == 0;
 if(live_source && (expected_size || play_end_ms)) return error_set(error, op_failed, error_no_source, "live media input must have unknown size and no finite playback end");
 if((!input_seekable || live_source) && start_sample) return error_set(error, op_failed, error_no_source, "non-seekable media must start at position zero");
 if(has_source_range && (!input_seekable || live_source)) return error_set(error, op_failed, error_no_source, "a bounded media source requires a seekable input");
 pipeline->seekable = input_seekable && !live_source;
 const int64_t checked_duration_ms = track->duration_verified ? track->length_ms : 0;
 mediastatus media_status = demux_open(pipeline->input, checked_duration_ms, &pipeline->demuxer);
 if(media_status != media_ok) return demux_error(error, media_status, "no supported media demuxer accepted the input", false);
 pipeline->info = demuxer_get_info(pipeline->demuxer);
 if(pipeline->info->duration_ms < 0 || pipeline->info->duration_ms > pipe_max_ms) return error_set(error, op_failed, bad_media_err, "demuxer returned invalid media information");
 pipeline->duration_ms = live_source ? 0 : (pipeline->info->duration_ms > 0 ? pipeline->info->duration_ms : track->length_ms);
 if(pipeline->duration_ms > 0 && track->position_ms > pipeline->duration_ms) return error_set(error, op_failed, bad_media_err, "track position exceeds media duration");
 if(has_source_range && (!sample_at_ms(track->source_start_ms, &pipeline->src_start_sample) || (pipeline->duration_ms > 0 && track->source_end_ms > pipeline->duration_ms)))
  return error_set(error, op_failed, bad_media_err, "track source interval exceeds media duration");
 if(!sample_at_ms(play_end_ms, &pipeline->src_end_sample)) return result_bad_arg;
 if(pipeline->src_end_sample && start_sample >= pipeline->src_end_sample) return error_set(error, op_failed, bad_media_err, "requested playback interval is empty");
 const media_result repos_status = pipeline_reposition(pipeline, start_sample, true, true, 0, error);
 if(repos_status == result_ok && stream_source && !pipeline->pending_frames && pipeline->eof)
  return error_set(error, op_failed, bad_media_err, "live stream ended before producing audio");
 return repos_status;
}
media_result pipeline_load(media_pipeline *pipeline, const trackref *track, const media_reference *media, int64_t play_end_ms, cancel_token *cancel, media_error_view *error) {
 clear_error(error);
 uint64_t start_sample;
 if(!valid_track_view(track, &start_sample) || play_end_ms < 0) return result_bad_arg;
 pipeline_clear(pipeline);
 const bool stream_source = track->stream;
 if(!media->content_length && !stream_source && !in_is_segmented(media->input))
  return error_set(error, op_failed, bad_media_err, "finite media input requires a known expected size");
 pipeline->input = media->input;
 input_retain(media->input);
 pipeline->cancel = cancel;
 cancel_retain(cancel);
 const media_result started = begin_input(pipeline, error, false, false);
 if(started != result_ok) return started;
 const media_result result = load_input(pipeline, track, media->content_length, play_end_ms, start_sample, error);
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
