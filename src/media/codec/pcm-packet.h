// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "demux.h"
#include "../audio/resampler.h"
#include <stdlib.h>
static inline mediastatus pcm_buffer(bool needed, unsigned channels, float **packet) {
 if(!needed) return media_ok;
 *packet = malloc((size_t)framesamples * channels * sizeof(**packet));
 return *packet != nullptr ? media_ok : media_oom;
}
static inline void pcm_info_set(mediainfo *info, unsigned channels, int64_t duration) {
 info->codec = codec_pcm_f32;
 info->channels = channels;
 info->duration_ms = duration;
}
[[nodiscard, gnu::always_inline]] static inline bool pcm_render(const MediaResampler *resampler, const float **data, resampler_window range, uint64_t samples, unsigned channels,
                                                                uint64_t position, unsigned count, float *buffer) {
 if(!buffer) return true;
 const size_t input = (size_t)(range.last - range.first + 1) * channels;
 if(!resampler_render(resampler, *data, input, range, samples, channels, position, count, buffer, (size_t)count * channels)) return false;
 *data = buffer;
 return true;
}
static inline void pcm_packet(packet_view *packet, const float *data, unsigned channels, uint64_t *position, unsigned count) {
 *packet = (packet_view){.format = codec_pcm_f32, .data = data, .size_bytes = (size_t)count * channels * sizeof(*data), .timestamp_samples = (int64_t)*position};
 *position += count;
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
static inline mediastatus pcm_start(pcm_cursor *p, unsigned channels, unsigned rate, uint64_t input, uint64_t output) {
 p->channels = channels;
 p->input_samples = input;
 p->output_samples = output;
 return resampler_create(rate, &p->resampler);
}
static inline mediastatus pcm_slice(pcm_cursor *p, resampler_window *range, unsigned *count) {
 const uint64_t remaining = p->output_samples - p->position;
 *count = remaining < framesamples ? (unsigned)remaining : framesamples;
 const mediastatus status = get_window(p->resampler, p->input_samples, p->position, *count, range);
 return status == media_busy ? invalid_media : status;
}
static inline bool pcm_resample(pcm_cursor *p, const float **data, resampler_window range, unsigned count) {
 return pcm_render(p->resampler, data, range, p->input_samples, p->channels, p->position, count, p->packet);
}
static inline void pcm_finish(pcm_cursor *p, packet_view *packet, const float *data, unsigned count) { pcm_packet(packet, data, p->channels, &p->position, count); }
