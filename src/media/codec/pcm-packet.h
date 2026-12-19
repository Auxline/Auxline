// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "demux.h"
#include "../audio/resampler.h"
#include <stdlib.h>
static inline void pcm_info_set(mediainfo *info, unsigned channels, int64_t duration) {
 info->codec = codec_pcm_f32;
 info->channels = channels;
 info->duration_ms = duration;
}
typedef struct pcm_cursor {
 MediaResampler *resampler;
 float *packet;
 uint64_t input_samples, output_samples, position;
 unsigned channels;
} pcm_cursor;
static inline void pcm_clear(pcm_cursor *p) {
 resampler_free(p->resampler);
 free(p->packet);
}
static inline mediastatus pcm_start(pcm_cursor *p, unsigned channels, unsigned rate, uint64_t input) {
 p->channels = channels > 2 ? 2 : channels;
 p->input_samples = input;
 p->output_samples = (input * pcm_rate + rate - 1u) / rate;
 if(p->output_samples > INT64_MAX) return invalid_media;
 const mediastatus status = resampler_create(rate, &p->resampler);
 if(status != media_ok) return status;
 if(rate != pcm_rate || channels > 2) {
  p->packet = malloc((size_t)framesamples * p->channels * sizeof(*p->packet));
  if(!p->packet) return media_oom;
 }
 return media_ok;
}
static inline mediastatus pcm_slice(pcm_cursor *p, resampler_window *range, unsigned *count) {
 if(p->output_samples && p->position >= p->output_samples) return media_eof;
 const uint64_t remaining = p->output_samples ? p->output_samples - p->position : framesamples;
 *count = remaining < framesamples ? (unsigned)remaining : framesamples;
 return get_window(p->resampler, p->output_samples ? p->input_samples : UINT64_MAX, p->position, *count, range);
}
static inline void pcm_finish(pcm_cursor *p, packet_view *packet, const float *data, resampler_window range, unsigned count) {
 if(p->packet) {
  resampler_render(p->resampler, data, range, p->input_samples, p->channels, p->position, count, p->packet);
  data = p->packet;
 }
 *packet = (packet_view){.data = data, .timestamp_samples = (int64_t)p->position, .frames = count};
 p->position += count;
}
