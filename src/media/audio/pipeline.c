// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "../internal/cancel.h"
#include "../internal/error.h"
#include "opus-direct.h"
#include "../codec/speaker-layout.h"
#include "pcm.h"
#include <math.h>
#include <stdckdint.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static_assert(8192 <= SIZE_MAX / pcm_channels / sizeof(float));
static_assert(framesamples <= SIZE_MAX / pcm_channels / sizeof(float));
media_result pipe_media_error(media_error_view *error, mediastatus status, const char *context) {
 switch(status) {
 case invalid_argument: return result_bad_arg;
 case media_oom: return result_oom;
 case no_source: return error_set(error, op_failed, error_no_source, context);
 case invalid_media: return error_set(error, op_failed, bad_media_err, context);
 case decode_failure: return error_set(error, op_failed, error_decode, context);
 case media_ioerr: return error_set(error, op_failed, error_network, context);
 case media_timeout: return error_set(error, result_timeout, error_timeout, context);
 case media_cancelled: return error_set(error, result_cancelled, error_cancelled, context);
 case media_busy: return error_set(error, op_failed, error_congested, context);
 case invalid_state:
 default: return error_set(error, internal_error, error_internal, context);
 }
}
media_result pipeline_io_error(media_error_view *error, iorc status, const char *context) { return pipe_media_error(error, io_media_status(status), context); }
static void release_pcm(media_pipeline *pipeline) {
 opus_decoder_clear(&pipeline->decoder);
 opus_writer_stop(&pipeline->encoder);
 free(pipeline->enc_buffers);
 pipeline->enc_buffers = nullptr;
 free(pipeline->decoded);
 pipeline->decoded = nullptr;
 pipeline->decoded_cap = 0;
 free(pipeline->pending);
 pipeline->pending = nullptr;
 pipeline->pending_cap = 0;
}
void pipeline_clear(media_pipeline *pipeline) {
 pipe_end_op(pipeline);
 media_demuxer_close(pipeline->demuxer);
 pipeline->demuxer = nullptr;
 release_pcm(pipeline);
 input_release(pipeline->input);
 pipeline->input = nullptr;
 cancel_release(pipeline->cancel);
 pipeline->cancel = nullptr;
 pipeline->info = nullptr;
 pipeline->pending_read = 0;
 pipeline->pending_frames = 0;
 pipeline->duration_ms = 0;
 pipeline->target_sample = 0;
 pipeline->out_pos = 0;
 pipeline->src_start_sample = 0;
 pipeline->src_end_sample = 0;
 pipeline->has_src_start = false;
 pipeline->has_source_end = false;
 pipeline->own_end_sample = 0;
 pipeline->has_play_end = false;
 pipeline->decode_pos_valid = false;
 pipeline->dec_pos = 0;
 pipeline->first_output = false;
 pipeline->eof = false;
 pipeline->end_reached = false;
 pipeline->seekable = false;
 pipeline->passthrough = false;
 pipeline->pass_started = false;
 pipeline->pass_blocked = false;
 pipeline->pcm_src_offset = 0;
 pipeline->seek_ramp = 0;
 pipeline->pause_ramp = 0;
 reset_effects(pipeline);
}
static void ring_peek(const media_pipeline *pipeline, float *out, size_t frames) {
 if(!frames) return;
 const size_t read = pipeline->pending_read;
 const size_t contiguous = pipeline->pending_cap - read;
 const size_t first = frames < contiguous ? frames : contiguous;
 memcpy(out, pipeline->pending + read * pcm_channels, first * pcm_channels * sizeof(*out));
 if(frames > first) memcpy(out + first * pcm_channels, pipeline->pending, (frames - first) * pcm_channels * sizeof(*out));
}
static media_result pending_append(media_pipeline *pipeline, const float *samples, size_t frames) {
 size_t required;
 if(ckd_add(&required, pipeline->pending_frames, frames) || required > 8192) return result_bad_arg;
 if(!frames) return result_ok;
 if(required > pipeline->pending_cap) {
  const size_t capacity = grow_count(pipeline->pending_cap, required, 1024, 8192);
  const size_t alloc_bytes = capacity * pcm_channels * sizeof(float);
  float *pending = malloc(alloc_bytes);
  if(!pending) return result_oom;
  ring_peek(pipeline, pending, pipeline->pending_frames);
  free(pipeline->pending);
  pipeline->pending = pending;
  pipeline->pending_cap = capacity;
  pipeline->pending_read = 0;
 }
 size_t destination = pipeline->pending_read + pipeline->pending_frames;
 if(destination >= pipeline->pending_cap) destination -= pipeline->pending_cap;
 const size_t contiguous = pipeline->pending_cap - destination;
 const size_t first_frames = frames < contiguous ? frames : contiguous;
 const size_t first_bytes = first_frames * pcm_channels * sizeof(*pipeline->pending);
 memcpy(pipeline->pending + destination * pcm_channels, samples, first_bytes);
 const size_t frames_left = frames - first_frames;
 if(frames_left) {
  const size_t left_bytes = frames_left * pcm_channels * sizeof(*pipeline->pending);
  memcpy(pipeline->pending, samples + first_frames * pcm_channels, left_bytes);
 }
 pipeline->pending_frames = required;
 return result_ok;
}
static size_t copy_frame(media_pipeline *pipeline) {
 const size_t count = pipeline->pending_frames < framesamples ? pipeline->pending_frames : framesamples;
 ring_peek(pipeline, pipeline->enc_buffers->input, count);
 const size_t samples_left = (framesamples - count) * pcm_channels;
 if(samples_left) memset(pipeline->enc_buffers->input + count * pcm_channels, 0, samples_left * sizeof(*pipeline->enc_buffers->input));
 return count;
}
bool warm_encoder(media_pipeline *pipeline) {
 const size_t copied_frames = copy_frame(pipeline);
 size_t written = 0;
 int opus_error = opus_ok;
 if(opus_writer_encode(pipeline->encoder, pipeline->enc_buffers->input, pipeline->enc_buffers->encoded, &written, &opus_error) != opus_writer_ok) return false;
 pending_consume(pipeline, copied_frames);
 return true;
}
media_result pipe_decoder_error(media_error_view *error, opus_decoder_status status, int opus_error) {
 if(status == opus_decode_nomem) return result_oom;
 if(status == opus_bad_mapping) return error_set(error, op_failed, error_no_source, "unsupported opus channel mapping");
 if(status == opus_dec_badarg) return result_bad_arg;
 return error_set(error, op_failed, error_decode, opus_error == opus_ok ? "opus decode failed" : opus_strerror(opus_error));
}
media_result pipe_writer_error(media_error_view *error, opus_writer_status status, int opus_error) {
 if(status == opus_bad_bitrate) return result_bad_arg;
 return error_set(error, op_failed, error_encode, opus_error == opus_ok ? "opus encode failed" : opus_strerror(opus_error));
}
static bool reserve_decoded(media_pipeline *pipeline, size_t required) {
 size_t alloc_size = 0;
 if(required <= pipeline->decoded_cap) return true;
 if(ckd_mul(&alloc_size, required, sizeof(*pipeline->decoded))) return false;
 float *decoded = realloc(pipeline->decoded, alloc_size);
 if(!decoded) return false;
 pipeline->decoded = decoded;
 pipeline->decoded_cap = required;
 return true;
}
static media_result advance_packet_pos(media_pipeline *pipeline, int64_t *sample, size_t frames, media_error_view *error) {
 int64_t start = *sample;
 if(start < -(int64_t)65536 || start > pipe_max_ms * (pcm_rate / 1000U) || frames > (size_t)INT64_MAX || start > INT64_MAX - (int64_t)frames)
  return error_set(error, op_failed, bad_media_err, "invalid media packet timestamp");
 if(pipeline->decode_pos_valid) {
  const int64_t difference = start - pipeline->dec_pos;
  if(difference < -(int64_t)gap_tolerance || difference > (int64_t)gap_tolerance) return error_set(error, op_failed, error_no_source, "media packet timeline is discontinuous");
  start = pipeline->dec_pos;
 }
 pipeline->dec_pos = start + (int64_t)frames;
 pipeline->decode_pos_valid = true;
 *sample = start;
 return result_ok;
}
static media_result decode_packet(media_pipeline *pipeline, const packet_view *packet, media_error_view *error) {
 size_t frames = 0;
 const float *samples = nullptr;
 if(packet->format == codec_opus) {
  const size_t channels = pipeline->info->channels > 2 ? pipeline->info->channels : 2;
  const int frame_capacity = (int)packet->opus_samples;
  const size_t samples_needed = (size_t)frame_capacity * channels;
  const size_t capacity = samples_needed < mixed_samples ? mixed_samples : samples_needed;
  if(!reserve_decoded(pipeline, capacity)) return result_oom;
  samples = pipeline->decoded;
  int decoded_frames = 0;
  int opus_error = opus_ok;
  const opus_decoder_status status =
  opus_dec_float(&pipeline->decoder, packet->data, packet->size_bytes, pipeline->decoded, pipeline->decoded_cap, frame_capacity, &decoded_frames, &opus_error);
  if(status != opus_decoder_ok) return pipe_decoder_error(error, status, opus_error);
  if(decoded_frames <= 0) return error_set(error, op_failed, bad_media_err, "invalid decoded opus frame count");
  frames = (size_t)decoded_frames;
  if(pipeline->info->mapping_family == 1) {
   if(!compact_stereo(pipeline->decoded, pipeline->decoded_cap, frames, pipeline->info->channels)) return error_set(error, op_failed, error_decode, "opus channel downmix failed");
  } else if(pipeline->info->channels == 1) {
   for(size_t frame = frames; frame != 0; --frame) {
    const float value = pipeline->decoded[frame - 1u];
    pipeline->decoded[(frame - 1u) * 2u] = value;
    pipeline->decoded[(frame - 1u) * 2u + 1u] = value;
   }
  }
 } else if(packet->format == codec_pcm_f32) {
  if(!packet->data || !pipeline->info->channels || pipeline->info->channels > 2) return error_set(error, op_failed, bad_media_err, "invalid pcm packet layout");
  const size_t stride = (size_t)pipeline->info->channels * sizeof(float);
  if(!packet->size_bytes || packet->size_bytes % stride != 0) return error_set(error, op_failed, bad_media_err, "misaligned pcm packet size");
  frames = packet->size_bytes / stride;
  if(!frames || frames > 5760) return error_set(error, op_failed, bad_media_err, "pcm packet exceeds frame capacity");
  if(pipeline->info->channels == 2) {
   samples = (const float *)packet->data;
   if(!finite_pcm(samples, frames * 2U)) return error_set(error, op_failed, bad_media_err, "pcm packet contains non-finite samples");
  } else {
   if(!reserve_decoded(pipeline, frames * 2U)) return result_oom;
   samples = pipeline->decoded;
   const float *source = packet->data;
   if(!finite_pcm(source, frames)) return error_set(error, op_failed, bad_media_err, "pcm packet contains non-finite samples");
   for(size_t frame = 0; frame < frames; ++frame) {
    pipeline->decoded[frame * 2u] = source[frame];
    pipeline->decoded[frame * 2u + 1u] = source[frame];
   }
  }
 } else {
  return error_set(error, op_failed, error_no_source, "unsupported decoded media packet format");
 }
 if(packet->trim_start > frames || packet->trim_end > frames - packet->trim_start) return error_set(error, op_failed, bad_media_err, "invalid packet trim metadata");
 int64_t start = packet->timestamp_samples;
 const media_result timeline = advance_packet_pos(pipeline, &start, frames, error);
 if(timeline != result_ok) return timeline;
 const int64_t target = (int64_t)pipeline->target_sample;
 const int64_t target_delta = target - start;
 size_t begin = packet->trim_start;
 if(target_delta > 0) {
  const size_t dropped = (uint64_t)target_delta >= frames ? frames : (size_t)target_delta;
  if(dropped > begin) begin = dropped;
 }
 size_t end = frames - packet->trim_end;
 bool reached_end = false;
 if(pipeline->has_source_end) {
  const int64_t source_end = (int64_t)pipeline->src_end_sample;
  const int64_t packet_start = start + (int64_t)begin;
  const int64_t packet_end = start + (int64_t)end;
  if(start >= source_end || packet_start >= source_end) {
   if(pipeline->first_output) return error_set(error, op_failed, bad_media_err, "requested source interval has no audio");
   pipeline->eof = true;
   pipeline->end_reached = true;
   return result_ok;
  }
  if(packet_end >= source_end) {
   const int64_t allowed = source_end - start;
   if(allowed < 0) end = begin;
   else if((uint64_t)allowed < end) end = (size_t)allowed;
   reached_end = true;
  }
 }
 if(begin >= end) {
  if(reached_end) {
   pipeline->eof = true;
   pipeline->end_reached = true;
  }
  return result_ok;
 }
 if(pipeline->first_output) {
  const int64_t first_sample = start + (int64_t)begin;
  if(first_sample > target + (int64_t)gap_tolerance) return error_set(error, op_failed, bad_media_err, "demuxer seek landed after requested position");
  pipeline->first_output = false;
 }
 const media_result appended = pending_append(pipeline, samples + begin * 2u, end - begin);
 if(appended == result_oom) return appended;
 if(appended != result_ok) return error_set(error, op_failed, bad_media_err, "decoded media exceeded pending pcm capacity");
 if(reached_end) {
  pipeline->eof = true;
  pipeline->end_reached = true;
 }
 return result_ok;
}
static media_result pipeline_fill(media_pipeline *pipeline, int64_t decode_from, media_error_view *error) {
 size_t budget = 100'000;
 while(pipeline->pending_frames < framesamples && !pipeline->eof) {
  if(pipeline->has_source_end && pipeline->out_pos + pipeline->pending_frames >= pipeline->src_end_sample) {
   pipeline->eof = true;
   pipeline->end_reached = true;
   break;
  }
  if(cancel_requested(pipeline)) return cancel_error(error);
  if(!budget) return error_set(error, op_failed, bad_media_err, "media packet scan budget exhausted");
  --budget;
  packet_view packet;
  const mediastatus status = media_demuxer_next(pipeline->demuxer, &packet);
  if(status == media_eof) {
   pipeline->eof = true;
   break;
  }
  if(status != media_ok) return pipe_media_error(error, status, "media demuxing failed");
  int64_t start = packet.timestamp_samples;
  const int64_t next = pipeline->decode_pos_valid ? pipeline->dec_pos : start;
  if(decode_from && next >= 0 && next <= decode_from - framesamples && packet.format == codec_opus && packet.size_bytes >= 2 && packet.size_bytes <= 1276 &&
     (((const uint8_t *)packet.data)[0] & 0x87u) == 0x84 && packet.opus_samples == framesamples && !packet.trim_start && !packet.trim_end) {
   const media_result timeline = advance_packet_pos(pipeline, &start, framesamples, error);
   if(timeline != result_ok) return timeline;
   continue;
  }
  decode_from = 0;
  const media_result decoded = decode_packet(pipeline, &packet, error);
  if(decoded != result_ok) return decoded;
 }
 if(pipeline->eof && !pipeline->pending_frames && !pipeline->end_reached && pipeline->duration_ms > 2000 &&
    pipeline->out_pos / UINT64_C(48) < (uint64_t)(pipeline->duration_ms - 2000))
  return error_set(error, op_failed, error_network, "media input ended before the declared duration");
 return result_ok;
}
media_result pipeline_reposition(media_pipeline *pipeline, uint64_t sample, bool initial, bool allow_pass, uint64_t decode_lead, media_error_view *error) {
 if(pipeline->seekable) {
  const mediastatus seek_status = media_demuxer_seek(pipeline->demuxer, sample);
  if(seek_status != media_ok) return pipe_media_error(error, seek_status, "media seek failed");
 } else if(!initial || sample) {
  return error_set(error, op_failed, error_no_source, "media input is not seekable");
 }
 pipeline->passthrough = allow_pass && can_pass(pipeline) && pass_dry(pipeline);
 pipeline->pass_started = false;
 if(allow_pass) pipeline->pass_blocked = false;
 if(pipeline->passthrough) {
  release_pcm(pipeline);
 } else {
  const media_result status = pipeline_reset_pcm(pipeline, error);
  if(status != result_ok) return status;
 }
 pipeline->pending_read = 0;
 pipeline->pending_frames = 0;
 pipeline->target_sample = sample + decode_lead;
 pipeline->out_pos = pipeline->target_sample;
 pipeline->pcm_src_offset = 0;
 pipeline->decode_pos_valid = false;
 pipeline->dec_pos = 0;
 pipeline->first_output = true;
 pipeline->eof = false;
 pipeline->end_reached = false;
 reset_effects(pipeline);
 const int64_t decode_from = decode_lead != 0 && pipeline->target_sample > pcm_rate ? (int64_t)pipeline->target_sample - pcm_rate : 0;
 const media_result status = pipeline->passthrough ? result_ok : pipeline_fill(pipeline, decode_from, error);
 if(status != result_ok) return status;
 if(cancel_requested(pipeline)) return cancel_error(error);
 return result_ok;
}
static size_t ts_handoff(media_pipeline *pipeline, size_t produced) {
 const size_t wanted = framesamples - produced;
 const size_t count = pipeline->pending_frames < wanted ? pipeline->pending_frames : wanted;
 float *destination = pipeline->enc_buffers->input + produced * pcm_channels;
 for(size_t frame = 0; frame < count; ++frame) {
  size_t index = pipeline->pending_read + frame;
  if(index >= pipeline->pending_cap) index -= pipeline->pending_cap;
  destination[frame * 2U] = pipeline->pending[index * 2U];
  destination[frame * 2U + 1U] = pipeline->pending[index * 2U + 1U];
 }
 pending_consume(pipeline, count);
 pipeline->out_pos += count;
 if(count) {
  const float *previous = produced != 0 ? destination - pcm_channels : pipeline->last_input;
  const float delta[2] = {previous[0] - destination[0], previous[1] - destination[1]};
  const size_t ramp = count < 96 ? count : 96;
  for(size_t frame = 0; frame < ramp; ++frame) {
   const float weight = 1.0f - (float)frame / (float)ramp;
   destination[frame * 2U] += delta[0] * weight;
   destination[frame * 2U + 1U] += delta[1] * weight;
  }
 }
 return count;
}
static media_result ts_frame(media_pipeline *pipeline, bool *ended, media_error_view *error) {
 size_t produced = 0;
 while(produced < framesamples) {
  produced += timescale_pull(pipeline->timescale, pipeline->enc_buffers->input + produced * 2U, framesamples - produced);
  if(produced == framesamples) break;
  if(pipeline->ts_draining) {
   if(!ts_drained(pipeline->timescale)) {
    ts_flush(pipeline->timescale);
    continue;
   }
   free(pipeline->timescale);
   pipeline->timescale = nullptr;
   pipeline->ts_draining = false;
   if(pipeline->pending_frames < framesamples - produced && !pipeline->eof) {
    const media_result status = pipeline_fill(pipeline, 0, error);
    if(status != result_ok) return status;
   }
   produced += ts_handoff(pipeline, produced);
   break;
  }
  if(!pipeline->pending_frames) {
   if(pipeline->eof) {
    if(ts_drained(pipeline->timescale)) break;
    ts_flush(pipeline->timescale);
    continue;
   }
   const media_result status = pipeline_fill(pipeline, 0, error);
   if(status != result_ok) return status;
   if(cancel_requested(pipeline)) return cancel_error(error);
   continue;
  }
  const size_t contiguous = pipeline->pending_cap - pipeline->pending_read;
  const size_t available = pipeline->pending_frames < contiguous ? pipeline->pending_frames : contiguous;
  const size_t used = timescale_push(pipeline->timescale, pipeline->pending + pipeline->pending_read * 2U, available);
  pending_consume(pipeline, used);
  pipeline->out_pos += used;
 }
 *ended = produced == 0;
 for(size_t index = produced * 2U; index < mixed_samples; ++index) pipeline->enc_buffers->input[index] = 0.0f;
 return result_ok;
}
static void apply_effects(audio_fx *effects, float *pcm) {
 apply_lowpass(pcm, &effects->low_pass);
 if(!mix_identity(&effects->channel_mix)) mix_stereo(pcm, pcm, &effects->channel_mix);
 apply_rotation(pcm, &effects->rotation);
 apply_distortion(pcm, &effects->distortion);
 apply_vibrato(pcm, &effects->vibrato);
 apply_tremolo(pcm, &effects->tremolo);
 apply_equalizer(pcm, &effects->equalizer);
 apply_reverb(pcm, &effects->reverb);
 const float volume_gain = (float)effects->volume_percent / 100.0f;
 for(size_t index = 0; index < mixed_samples; ++index) {
  const float scaled = pcm[index] * volume_gain;
  pcm[index] = scaled < -1.0f ? -1.0f : (scaled > 1.0f ? 1.0f : scaled);
 }
}
void pipeline_seek_ramp(media_pipeline *pipeline, uint32_t duration_ms, bool fade_in) {
 const int samples = (int)(duration_ms * (pcm_rate / 1000U));
 if(fade_in) {
  const int remaining = pipeline->seek_ramp;
  pipeline->seek_ramp = samples;
  if(remaining < 0) pipeline->seek_ramp -= (int)((int64_t)(-remaining) * samples / pipeline->seek_samples);
 } else if(pipeline->seek_ramp >= 0) {
  const int remaining = pipeline->seek_ramp;
  pipeline->seek_ramp = -samples;
  if(remaining > 0) pipeline->seek_ramp += (int)((int64_t)remaining * samples / pipeline->seek_samples);
 } else {
  return;
 }
 pipeline->seek_samples = samples;
}
bool pipeline_seek_faded(const media_pipeline *pipeline) { return pipeline->seek_ramp >= 0; }
void pipeline_pause_ramp(media_pipeline *pipeline, uint32_t duration_ms, bool fade_in) {
 const int samples = (int)(duration_ms * (pcm_rate / 1000U));
 const int previous = pipeline->pause_ramp;
 int remaining = samples;
 if(previous) {
  const int gain_samples = previous < 0 ? -previous : pipeline->pause_samples - previous;
  const int gain = (int)((int64_t)gain_samples * samples / pipeline->pause_samples);
  remaining = fade_in ? samples - gain : gain;
 }
 pipeline->pause_ramp = fade_in ? remaining : -remaining;
 pipeline->pause_samples = samples;
}
bool pipeline_pause_faded(const media_pipeline *pipeline) { return pipeline->pause_ramp == 0; }
static void apply_ramp(int *ramp, int samples, float *pcm) {
 int remaining = *ramp;
 const bool fade_in = remaining > 0;
 if(!fade_in) remaining = -remaining;
 const float step = 1.0f / (float)samples;
 for(size_t i = 0; i < mixed_samples; i += pcm_channels) {
  const float gain = (float)(fade_in ? samples - remaining : remaining) * step;
  for(size_t channel = 0; channel < pcm_channels; ++channel) pcm[i + channel] *= gain;
  if(remaining > 0) --remaining;
 }
 *ramp = fade_in ? remaining : -remaining;
}
media_result pipeline_next_frame(media_pipeline *pipeline, media_frame_view *frame, media_error_view *error) {
 clear_error(error);
 *frame = (typeof(*frame)){};
 if(!pipeline->demuxer) return error_set(error, op_failed, error_shutdown, "pipeline is not loaded");
 const iorc begin_status = pipe_begin_op(pipeline);
 if(begin_status != io_ok) {
  const media_result status = pipeline_io_error(error, begin_status, "media input operation could not start");
  if(begin_status != io_busy) pipeline_clear(pipeline);
  return status;
 }
 media_result status = result_ok;
 if(!pipeline->passthrough && !pipeline->pass_blocked && !pipeline->eof && can_pass(pipeline) && pass_dry(pipeline)) {
  const uint64_t position = pipeline->out_pos;
  const int64_t audible = (int64_t)position + pipeline->pcm_src_offset - 120;
  status = pipeline_reposition(pipeline, audible > 0 ? (uint64_t)audible : 0, false, true, 0, error);
  if(status != result_ok) goto failed;
  pipeline->out_pos = position;
 }
 if(pipeline->passthrough) {
  bool handled = false;
  status = pass_frame(pipeline, frame, &handled, error);
  if(status != result_ok) goto failed;
  if(handled) goto done;
 }
 if(!pipeline->timescale) {
  status = pipeline_fill(pipeline, 0, error);
  if(status != result_ok) goto failed;
 }
 if(cancel_requested(pipeline)) {
  status = cancel_error(error);
  goto failed;
 }
 size_t copied_frames = 0;
 const uint64_t frame_position = pipeline->out_pos;
 const bool ts_active = pipeline->timescale != nullptr;
 if(ts_active && pipeline->ts_glide) {
  const double remaining = (double)pipeline->ts_glide;
  pipeline->timescale_step += (pipeline->ts_target_step - pipeline->timescale_step) / remaining;
  pipeline->ts_tempo += (pipeline->ts_target_tempo - pipeline->ts_tempo) / remaining;
  ts_configure(pipeline->timescale, pipeline->timescale_step, pipeline->ts_tempo);
  pipeline->ts_draining = --pipeline->ts_glide == 0 && pipeline->ts_target_step == 1.0 && pipeline->ts_target_tempo == 1.0;
 }
 if(ts_active) {
  bool ended = false;
  status = ts_frame(pipeline, &ended, error);
  if(status != result_ok) goto failed;
  if(ended) goto done;
 } else {
  if(!pipeline->pending_frames && pipeline->eof) goto done;
  copied_frames = copy_frame(pipeline);
 }
 encode_buffers *const buffers = pipeline->enc_buffers;
 float *const processed_pcm = buffers->input;
 pipeline->last_input[0] = processed_pcm[mixed_samples - 2U];
 pipeline->last_input[1] = processed_pcm[mixed_samples - 1U];
 const bool fading = pipeline->fade_frames > 0;
 if(fading) {
  if(!reserve_decoded(pipeline, mixed_samples)) {
   status = result_oom;
   goto failed;
  }
  memcpy(pipeline->decoded, processed_pcm, sizeof(buffers->input));
 }
 apply_effects(pipeline->fade_queued ? &buffers->fade_to : &pipeline->effects, processed_pcm);
 if(fading) {
  float *previous = pipeline->decoded;
  apply_effects(&pipeline->fade_from, previous);
  const float total = (float)(pipeline->fade_length * framesamples);
  const float done = (float)((pipeline->fade_length - pipeline->fade_frames) * framesamples);
  for(size_t index = 0; index < mixed_samples; ++index) {
   const float weight = (done + (float)(index / pcm_channels + 1U)) / total;
   processed_pcm[index] = previous[index] + (processed_pcm[index] - previous[index]) * weight;
  }
  if(--pipeline->fade_frames == 0) {
   if(pipeline->fade_queued) {
    effects_copy(&pipeline->fade_from, &buffers->fade_to);
    pipeline->fade_queued = false;
    pipeline->fade_frames = pipeline->fade_length;
   } else if(pipeline->effects.reverb.mix == 0.0f) {
    reverb_release(pipeline);
   }
  }
 }
 pipeline->effects_primed = true;
 if(pipeline->seek_ramp) apply_ramp(&pipeline->seek_ramp, pipeline->seek_samples, processed_pcm);
 if(pipeline->pause_ramp) apply_ramp(&pipeline->pause_ramp, pipeline->pause_samples, processed_pcm);
 size_t written = 0;
 int opus_error = opus_ok;
 const opus_writer_status writer_status = opus_writer_encode(pipeline->encoder, processed_pcm, pipeline->enc_buffers->encoded, &written, &opus_error);
 if(writer_status != opus_writer_ok) {
  status = pipe_writer_error(error, writer_status, opus_error);
  goto failed;
 }
 meter_push(&pipeline->visualization, processed_pcm);
 if(cancel_requested(pipeline)) {
  status = cancel_error(error);
  goto failed;
 }
 pending_consume(pipeline, copied_frames);
 frame->data = pipeline->enc_buffers->encoded;
 frame->size = written;
 frame->sample_pos = frame_position;
 if(!ts_active) pipeline->out_pos += framesamples;
done:
 pipe_end_op(pipeline);
 return result_ok;
failed:
 pipeline_clear(pipeline);
 return status;
}
media_result pipeline_set_cancel(media_pipeline *pipeline, cancel_token *cancel) {
 if(pipeline->input_active) return op_failed;
 cancel_retain(cancel);
 cancel_token *previous = pipeline->cancel;
 pipeline->cancel = cancel;
 cancel_release(previous);
 return result_ok;
}
void pipeline_enable_levels(media_pipeline *pipeline, bool enabled) { meter_enable(&pipeline->visualization, enabled); }
void pipeline_reset_levels(media_pipeline *pipeline) { meter_reset(&pipeline->visualization); }
const metersnap *pipeline_take_levels(media_pipeline *pipeline) { return meter_take(&pipeline->visualization); }
