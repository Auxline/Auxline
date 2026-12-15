// SPDX-License-Identifier: Apache-2.0
#include "opus-direct.h"
static media_result pass_stop(media_pipeline *p, media_error_view *error) {
 p->passthrough = false;
 if(!p->pass_started) return pipeline_reset_pcm(p, error);
 const uint64_t position = p->out_pos;
 const uint64_t next = (uint64_t)p->pass_next;
 const bool warm = next > framesamples;
 const uint64_t anchor = warm ? next - framesamples : 0;
 const uint64_t lead = next - anchor + 120;
 const uint64_t target = anchor + lead;
 const uint32_t fade_frames = p->fade_frames;
 const uint32_t glide = p->ts_glide;
 const double step = p->timescale_step;
 const double tempo = p->ts_tempo;
 media_result status = pipeline_reposition(p, anchor, false, false, warm ? lead - framesamples : lead, error);
 p->fade_frames = fade_frames;
 if(glide && p->timescale) {
  p->ts_glide = glide;
  p->timescale_step = step;
  p->ts_tempo = tempo;
  ts_configure(p->timescale, step, tempo);
 }
 if(status == result_ok && warm && !warm_encoder(p)) status = error_set(error, op_failed, error_encode, "opus encoder warm-up failed");
 p->out_pos = position;
 p->pcm_src_offset = (int64_t)target - (int64_t)position;
 return status;
}
media_result pass_frame(media_pipeline *p, media_frame_view *frame, bool *handled, media_error_view *error) {
 *handled = false;
 if(!pass_dry(p)) return pass_stop(p, error);
 for(unsigned budget = 100'000; budget != 0; --budget) {
  if(cancel_requested(p)) return cancel_error(error);
  packet_view packet;
  const mediastatus media_status = media_demuxer_next(p->demuxer, &packet);
  if(media_status == media_eof) {
   p->eof = true;
   *handled = true;
   if(p->duration_ms > 2000 && p->out_pos / (pcm_rate / 1000U) < (uint64_t)(p->duration_ms - 2000))
    return error_set(error, op_failed, error_network, "media input ended before the declared duration");
   return result_ok;
  }
  if(media_status != media_ok) return pipe_media_error(error, media_status, "media demuxing failed");
  const int64_t start = packet.timestamp_samples;
  const int64_t target = (int64_t)p->target_sample;
  const int64_t sample = p->pass_started ? p->pass_next : start;
  const bool timed = start >= -(int64_t)65536 && start <= pipe_max_ms * (pcm_rate / 1000U);
  const int64_t diff = timed ? start - sample : 0;
  const bool valid = timed && packet.format == codec_opus && packet.size_bytes > 0 && packet.size_bytes <= opus_enc_max && (((const uint8_t *)packet.data)[0] & 0x04u) &&
                     packet.opus_samples == framesamples && diff >= -gap_tolerance && diff <= gap_tolerance && packet.trim_start + (uint64_t)packet.trim_end < framesamples &&
                     (!packet.trim_start || (!p->pass_started && !target && start < 0 && (uint64_t)packet.trim_start <= (uint64_t)(-start)));
  if(!valid) {
   p->pass_blocked = true;
   if(p->pass_started) return pass_stop(p, error);
   p->passthrough = false;
   return pipeline_reposition(p, p->target_sample, false, false, 0, error);
  }
  const int64_t end = sample + framesamples;
  if(!p->pass_started && (target == 0 ? end <= 0 : sample + packet.trim_start < target && end - packet.trim_end <= (int64_t)p->out_pos)) continue;
  frame->data = packet.data;
  frame->size = packet.size_bytes;
  frame->sample_pos = p->out_pos;
  p->pass_next = end;
  p->out_pos += framesamples;
  p->pass_started = true;
  p->effects_primed = true;
  *handled = true;
  return result_ok;
 }
 return error_set(error, op_failed, bad_media_err, "media packet scan budget exhausted");
}
