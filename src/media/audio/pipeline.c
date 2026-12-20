// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "../internal/error.h"
#include "opus-direct.h"
#include "../codec/speaker-layout.h"
#include "pcm.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static_assert(framesamples - 1u + 5760u <= 8192);
static_assert(8192 <= SIZE_MAX / pcm_channels / sizeof(float));
static_assert(5760u <= SIZE_MAX / 8 / sizeof(float));
media_result pipeline_io_error(media_error_view *error, iorc status, const char *context) { return demux_error(error, io_media_status(status), context, false); }
static void release_pcm(media_pipeline *pipeline) {
 opus_decoder_destroy(pipeline->decoder);
 pipeline->decoder = nullptr;
 free(pipeline->encoder);
 pipeline->encoder = nullptr;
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
 pipeline->dec_pos = INT64_MIN;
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
static bool pending_append(media_pipeline *pipeline, const float *samples, size_t frames) {
 const size_t required = pipeline->pending_frames + frames;
 if(required > pipeline->pending_cap) {
  const size_t capacity = grow_count(pipeline->pending_cap, required, 1024, 8192);
  const size_t alloc_bytes = capacity * pcm_channels * sizeof(float);
  float *pending = malloc(alloc_bytes);
  if(!pending) return false;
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
 if(frames > first_frames) memcpy(pipeline->pending, samples + first_frames * pcm_channels, (frames - first_frames) * pcm_channels * sizeof(*pipeline->pending));
 pipeline->pending_frames = required;
 return true;
}
static void pad_frame(encode_buffers *buffers, size_t frames) {
 if(frames < framesamples) memset(buffers->input + frames * pcm_channels, 0, (framesamples - frames) * pcm_channels * sizeof(*buffers->input));
}
static float *frame_pcm(media_pipeline *pipeline) {
 if(pipeline->pending_frames >= framesamples && pipeline->pending_cap - pipeline->pending_read >= framesamples) return pipeline->pending + pipeline->pending_read * pcm_channels;
 const size_t count = pipeline->pending_frames < framesamples ? pipeline->pending_frames : framesamples;
 ring_peek(pipeline, pipeline->enc_buffers->input, count);
 pad_frame(pipeline->enc_buffers, count);
 return pipeline->enc_buffers->input;
}
static int encode_frame(media_pipeline *pipeline, const float *pcm) {
 if(!finite_pcm(pcm, mixed_samples)) return 0;
 return opus_encode_float(pipeline->encoder, pcm, pipeline->enc_buffers->encoded);
}
bool warm_encoder(media_pipeline *pipeline) {
 if(encode_frame(pipeline, frame_pcm(pipeline)) <= 0) return false;
 pending_consume(pipeline, framesamples);
 return true;
}
static bool reserve_decoded(media_pipeline *pipeline, size_t required) {
 if(required <= pipeline->decoded_cap) return true;
 float *decoded = realloc(pipeline->decoded, required * sizeof(*decoded));
 if(!decoded) return false;
 pipeline->decoded = decoded;
 pipeline->decoded_cap = required;
 return true;
}
static void mark_ended(media_pipeline *pipeline) {
 pipeline->eof = true;
 pipeline->end_reached = true;
}
static media_result advance_packet_pos(media_pipeline *pipeline, int64_t *sample, size_t frames, media_error_view *error) {
 int64_t start = *sample;
 if(start < -(int64_t)65536 || start > pipe_max_ms * (pcm_rate / 1000U)) return error_set(error, op_failed, bad_media_err, "invalid media packet timestamp");
 if(pipeline->dec_pos != INT64_MIN) {
  const int64_t difference = start - pipeline->dec_pos;
  if(difference < -(int64_t)gap_tolerance || difference > (int64_t)gap_tolerance) return error_set(error, op_failed, error_no_source, "media packet timeline is discontinuous");
  start = pipeline->dec_pos;
 }
 pipeline->dec_pos = start + (int64_t)frames;
 *sample = start;
 return result_ok;
}
static media_result decode_packet(media_pipeline *pipeline, const packet_view *packet, float *scratch, media_error_view *error) {
 const uint32_t channels = pipeline->info->channels;
 const size_t frames = packet->frames;
 const bool opus = pipeline->info->codec == codec_opus;
 if(opus || channels == 1) {
  const size_t values = frames * (channels > pcm_channels ? channels : pcm_channels);
  if(!scratch || values > mixed_samples) {
   if(!reserve_decoded(pipeline, values)) return result_oom;
   scratch = pipeline->decoded;
  }
 }
 const float *samples;
 if(opus) {
  const int decoded = opus_decode_float(pipeline->decoder, packet->data, (int)packet->opus_bytes, scratch, (int)frames);
  if(decoded < 0) return error_set(error, op_failed, error_decode, opus_strerror(decoded));
  if(channels > pcm_channels) compact_stereo(scratch, frames, channels);
  samples = scratch;
 } else {
  samples = packet->data;
  if(!finite_pcm(samples, frames * channels)) return error_set(error, op_failed, bad_media_err, "pcm packet contains non-finite samples");
 }
 if(channels == 1) {
  expand_mono(scratch, samples, frames);
  samples = scratch;
 }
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
 if(pipeline->src_end_sample) {
  const int64_t source_end = (int64_t)pipeline->src_end_sample;
  const int64_t packet_start = start + (int64_t)begin;
  const int64_t packet_end = start + (int64_t)end;
  if(packet_start >= source_end) {
   if(pipeline->first_output) return error_set(error, op_failed, bad_media_err, "requested source interval has no audio");
   mark_ended(pipeline);
   return result_ok;
  }
  if(packet_end >= source_end) {
   end = (size_t)(source_end - start);
   reached_end = true;
  }
 }
 if(begin >= end) {
  if(reached_end) mark_ended(pipeline);
  return result_ok;
 }
 if(pipeline->first_output) {
  const int64_t first_sample = start + (int64_t)begin;
  if(first_sample > target + (int64_t)gap_tolerance) return error_set(error, op_failed, bad_media_err, "demuxer seek landed after requested position");
  pipeline->first_output = false;
 }
 if(!pending_append(pipeline, samples + begin * pcm_channels, end - begin)) return result_oom;
 if(reached_end) mark_ended(pipeline);
 return result_ok;
}
static media_result pipeline_fill(media_pipeline *pipeline, int64_t decode_from, float *scratch, media_error_view *error) {
 size_t budget = 100'000;
 while(pipeline->pending_frames < framesamples && !pipeline->eof) {
  if(pipeline->src_end_sample && pipeline->out_pos + pipeline->pending_frames >= pipeline->src_end_sample) {
   mark_ended(pipeline);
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
  if(status != media_ok) return demux_error(error, status, status == media_ioerr || status == media_timeout ? "media read failed" : "media demuxing failed", false);
  int64_t start = packet.timestamp_samples;
  const int64_t next = pipeline->dec_pos != INT64_MIN ? pipeline->dec_pos : start;
  if(decode_from && next >= 0 && next <= decode_from - framesamples && packet.opus_bytes >= 2 && packet.opus_bytes <= 1276 && (((const uint8_t *)packet.data)[0] & 0x87u) == 0x84 &&
     packet.frames == framesamples && !packet.trim_start && !packet.trim_end) {
   const media_result timeline = advance_packet_pos(pipeline, &start, framesamples, error);
   if(timeline != result_ok) return timeline;
   continue;
  }
  decode_from = 0;
  const media_result decoded = decode_packet(pipeline, &packet, scratch, error);
  if(decoded != result_ok) return decoded;
 }
 return pipeline->eof && !pipeline->pending_frames && !pipeline->end_reached ? premature_end(pipeline, error) : result_ok;
}
media_result pipeline_reposition(media_pipeline *pipeline, uint64_t sample, bool initial, bool allow_pass, uint64_t decode_lead, media_error_view *error) {
 if(pipeline->seekable) {
  const mediastatus seek_status = media_demuxer_seek(pipeline->demuxer, sample);
  if(seek_status != media_ok) return demux_error(error, seek_status, "media seek failed", false);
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
 pipeline->dec_pos = INT64_MIN;
 pipeline->first_output = true;
 pipeline->eof = false;
 pipeline->end_reached = false;
 reset_effects(pipeline);
 const int64_t decode_from = decode_lead != 0 && pipeline->target_sample > pcm_rate ? (int64_t)pipeline->target_sample - pcm_rate : 0;
 const media_result status = pipeline->passthrough ? result_ok : pipeline_fill(pipeline, decode_from, pipeline->enc_buffers->input, error);
 if(status != result_ok) return status;
 if(cancel_requested(pipeline)) return cancel_error(error);
 return result_ok;
}
static size_t ts_handoff(media_pipeline *pipeline, size_t produced) {
 const size_t wanted = framesamples - produced;
 const size_t count = pipeline->pending_frames < wanted ? pipeline->pending_frames : wanted;
 float *destination = pipeline->enc_buffers->input + produced * pcm_channels;
 ring_peek(pipeline, destination, count);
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
    const media_result status = pipeline_fill(pipeline, 0, nullptr, error);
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
   const media_result status = pipeline_fill(pipeline, 0, nullptr, error);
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
 pad_frame(pipeline->enc_buffers, produced);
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
 for(size_t index = 0; index < mixed_samples; ++index) pcm[index] = pcm_clamp_unit(pcm[index] * volume_gain);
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
 media_result status = begin_input(pipeline, error, true, false);
 if(status != result_ok) return status;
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
  status = pipeline_fill(pipeline, 0, pipeline->enc_buffers->input, error);
  if(status != result_ok) goto failed;
 }
 if(cancel_requested(pipeline)) {
  status = cancel_error(error);
  goto failed;
 }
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
 } else if(!pipeline->pending_frames && pipeline->eof) goto done;
 encode_buffers *const buffers = pipeline->enc_buffers;
 float *const processed_pcm = ts_active ? buffers->input : frame_pcm(pipeline);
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
 const int written = encode_frame(pipeline, processed_pcm);
 if(written <= 0) {
  status = error_set(error, op_failed, error_encode, written ? opus_strerror(written) : "opus encode failed");
  goto failed;
 }
 meter_push(&pipeline->visualization, processed_pcm);
 if(cancel_requested(pipeline)) {
  status = cancel_error(error);
  goto failed;
 }
 frame->data = pipeline->enc_buffers->encoded;
 frame->size = (size_t)written;
 frame->sample_pos = frame_position;
 if(!ts_active) {
  pending_consume(pipeline, framesamples);
  pipeline->out_pos += framesamples;
 }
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
