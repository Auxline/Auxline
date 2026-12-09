// SPDX-License-Identifier: Apache-2.0
#include "mp3-state.h"
#include "grow.h"
#include "../audio/resampler.h"
#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
static constexpr uint64_t mp3_index_stride = 16;
static mediastatus seek_relative(MediaMp3Decoder *decoder, uint64_t offset) {
 uint64_t absolute;
 if(offset > decoder->stream_size || ckd_add(&absolute, decoder->io_origin, offset)) return invalid_media;
 return packet_status(io_view_seek(&decoder->io_view, absolute));
}
mediastatus mp3_read_at(MediaMp3Decoder *decoder, uint64_t offset, uint8_t *buffer, size_t size, size_t *received) {
 *received = 0;
 if(offset > decoder->stream_size) return media_ok;
 if((uint64_t)size > decoder->stream_size - offset) size = (size_t)(decoder->stream_size - offset);
 mediastatus status = seek_relative(decoder, offset);
 if(status != media_ok) return status;
 while(*received < size) {
  size_t amount = 0;
  const iorc io_status = io_view_read(&decoder->io_view, buffer + *received, size - *received, &amount);
  if(io_status == io_eof || (io_status == io_ok && !amount)) break;
  if(io_status != io_ok) return packet_status(io_status);
  *received += amount;
 }
 return media_ok;
}
static mediastatus index_push(MediaMp3Decoder *decoder, uint64_t offset) {
 if(decoder->index_count == decoder->index_capacity) {
  uint64_t *replacement = grow_array(decoder->frame_index, &decoder->index_capacity, decoder->index_count + 1U, 256, SIZE_MAX, sizeof(*decoder->frame_index));
  if(!replacement) return media_oom;
  decoder->frame_index = replacement;
 }
 decoder->frame_index[decoder->index_count++] = offset;
 return media_ok;
}
mediastatus mp3_walk(MediaMp3Decoder *decoder, uint64_t target) {
 uint8_t window[4096];
 uint64_t window_offset = decoder->walk_offset;
 size_t window_size = 0;
 while(!decoder->walk_complete && decoder->walked_frames <= target) {
  l3_header parsed;
  if(decoder->walk_offset >= decoder->audio_end || decoder->audio_end - decoder->walk_offset < 4) {
   decoder->walk_complete = true;
   break;
  }
  mediastatus status;
  if(window_size < 4 || decoder->walk_offset - window_offset > window_size - 4U) {
   size_t capacity = target == decoder->walked_frames ? 4 : sizeof(window);
   const uint64_t remaining = decoder->audio_end - decoder->walk_offset;
   if(remaining < capacity) capacity = (size_t)remaining;
   window_offset = decoder->walk_offset;
   status = seek_relative(decoder, window_offset);
   if(status != media_ok) return status;
   window_size = 0;
   while(window_size < 4) {
    size_t amount = 0;
    const iorc io_status = io_view_read(&decoder->io_view, window + window_size, capacity - window_size, &amount);
    if(io_status == io_eof) break;
    if(io_status != io_ok) return packet_status(io_status);
    window_size += amount;
    capacity = 4;
   }
   if(window_size < 4) {
    decoder->walk_complete = true;
    break;
   }
  } else {
   status = packet_status(io_view_check(&decoder->io_view));
   if(status != media_ok) return status;
  }
  const uint8_t *header = window + (size_t)(decoder->walk_offset - window_offset);
  if(!l3_parse_header(header, &parsed) || !headers_match(decoder->first_header, header) || parsed.frame_bytes > decoder->audio_end - decoder->walk_offset) {
   decoder->walk_complete = true;
   break;
  }
  if(decoder->walked_frames % mp3_index_stride == 0) {
   status = index_push(decoder, decoder->walk_offset);
   if(status != media_ok) return status;
  }
  decoder->walk_offset += parsed.frame_bytes;
  decoder->walked_frames++;
 }
 return media_ok;
}
static mediastatus record_frame(MediaMp3Decoder *decoder, uint64_t offset, size_t frame_bytes) {
 const uint64_t frame = decoder->next_frame;
 if(frame % mp3_index_stride == 0 && frame / mp3_index_stride == decoder->index_count) {
  const mediastatus status = index_push(decoder, offset);
  if(status != media_ok) return status;
 }
 if(frame >= decoder->walked_frames) {
  if(frame == UINT64_MAX || ckd_add(&decoder->walk_offset, offset, (uint64_t)frame_bytes)) return invalid_media;
  decoder->walked_frames = frame + 1U;
  decoder->walk_complete = false;
 }
 return media_ok;
}
static mediastatus frame_offset(MediaMp3Decoder *decoder, uint64_t frame, uint64_t *offset) {
 mediastatus status = mp3_walk(decoder, frame);
 if(status != media_ok) return status;
 if(frame >= decoder->walked_frames) return invalid_media;
 uint64_t current = decoder->frame_index[frame / mp3_index_stride];
 for(uint64_t index = frame - frame % mp3_index_stride; index < frame; ++index) {
  uint8_t header[4];
  size_t received = 0;
  l3_header parsed;
  if(current > decoder->audio_end || decoder->audio_end - current < sizeof(header)) return invalid_media;
  status = mp3_read_at(decoder, current, header, sizeof(header), &received);
  if(status != media_ok) return status;
  if(received < sizeof(header) || !l3_parse_header(header, &parsed) || parsed.frame_bytes > decoder->audio_end - current) return invalid_media;
  current += parsed.frame_bytes;
 }
 *offset = current;
 return media_ok;
}
static mediastatus finish_input(MediaMp3Decoder *decoder) {
 decoder->ended = true;
 decoder->walk_complete = true;
 decoder->walk_offset = decoder->audio_end;
 if(decoder->walked_frames < decoder->next_frame) decoder->walked_frames = decoder->next_frame;
 return media_ok;
}
static mediastatus decode_next_frame(MediaMp3Decoder *decoder, bool *produced) {
 *produced = false;
 for(unsigned skipped = 0; skipped < 64; ++skipped) {
  if(decoder->input.size < 4096) {
   const mediastatus status = packet_status(mp3_fill(&decoder->input, &decoder->io_view, &decoder->audio_end, 4096, true));
   if(status != media_ok) return status;
  }
  if(!decoder->input.size) return finish_input(decoder);
  if(decoder->input.offset < decoder->input.size) return invalid_media;
  const uint64_t cur_frame_offset = decoder->input.offset - decoder->input.size;
  l3_frame_info info = {};
  const int samples = l3_decode(&decoder->layer3, decoder->input.bytes + decoder->input.start, (int)decoder->input.size, decoder->pcm, &info);
  if(info.frame_bytes < 0 || (size_t)info.frame_bytes > decoder->input.size) return decode_failure;
  if(!info.hz) {
   if(!info.frame_bytes && decoder->input.eof) return finish_input(decoder);
   const size_t consumed = info.frame_bytes == 0 ? decoder->input.size : (size_t)info.frame_bytes;
   decoder->input.start += consumed;
   decoder->input.size -= consumed;
   continue;
  }
  if(info.frame_bytes <= 0) return decode_failure;
  if(info.layer != 3 || (unsigned)info.hz != decoder->sample_rate || (unsigned)info.channels != decoder->channels) return no_source;
  const mediastatus index_status = record_frame(decoder, cur_frame_offset, (size_t)info.frame_bytes);
  if(index_status != media_ok) return index_status;
  decoder->input.start += (size_t)info.frame_bytes;
  decoder->input.size -= (size_t)info.frame_bytes;
  size_t values;
  size_t pcm_bytes;
  if(ckd_mul(&values, (size_t)decoder->frame_samples, (size_t)decoder->channels) || values > sizeof(decoder->pcm) / sizeof(*decoder->pcm) ||
     ckd_mul(&pcm_bytes, values, sizeof(*decoder->pcm)))
   return invalid_media;
  if(!samples) memset(decoder->pcm, 0, pcm_bytes);
  else if((uint32_t)samples != decoder->frame_samples) return decode_failure;
  *produced = true;
  return media_ok;
 }
 return invalid_media;
}
static mediastatus reserve_cache(MediaMp3Decoder *decoder, size_t needed) {
 if(needed > (8192UL * 16UL)) return invalid_media;
 if(needed <= decoder->cache_capacity) return media_ok;
 float *cache = grow_array(decoder->cache, &decoder->cache_capacity, needed, 8192, (8192UL * 16UL), sizeof(*cache));
 if(!cache) return media_oom;
 decoder->cache = cache;
 return media_ok;
}
static uint64_t cache_end(const MediaMp3Decoder *decoder) {
 uint64_t end;
 if(!decoder->channels || decoder->cache_offset > decoder->cache_size ||
    ckd_add(&end, decoder->cache_start, (uint64_t)((decoder->cache_size - decoder->cache_offset) / decoder->channels)))
  return UINT64_MAX;
 return end;
}
mediastatus mp3_reposition(MediaMp3Decoder *decoder, uint64_t sample) {
 uint64_t raw;
 uint64_t offset;
 if(sample > decoder->source_samples || ckd_add(&raw, decoder->raw_begin, sample)) return invalid_media;
 const uint64_t target = raw / decoder->frame_samples;
 const uint64_t start = target > 8 ? target - UINT64_C(8) : 0;
 mediastatus status = frame_offset(decoder, start, &offset);
 if(status != media_ok) return status;
 status = seek_relative(decoder, offset);
 if(status != media_ok) return status;
 decoder->input.offset = offset;
 l3_init(&decoder->layer3);
 decoder->input.start = 0;
 decoder->input.size = 0;
 decoder->input.eof = false;
 decoder->cache_size = 0;
 decoder->cache_offset = 0;
 decoder->next_frame = start;
 decoder->cache_start = sample;
 decoder->ended = false;
 return media_ok;
}
static mediastatus append_frame(MediaMp3Decoder *decoder, uint64_t frame) {
 uint64_t raw_first;
 uint64_t raw_end;
 if(ckd_mul(&raw_first, frame, (uint64_t)decoder->frame_samples) || ckd_add(&raw_end, raw_first, (uint64_t)decoder->frame_samples)) return invalid_media;
 uint64_t wanted_raw;
 uint64_t limit_raw;
 const uint64_t cached_end = cache_end(decoder);
 if(cached_end == UINT64_MAX || ckd_add(&wanted_raw, decoder->raw_begin, cached_end) || ckd_add(&limit_raw, decoder->raw_begin, decoder->source_samples)) return invalid_media;
 if(raw_end <= wanted_raw || raw_first >= limit_raw) return media_ok;
 if(raw_first > wanted_raw) return decode_failure;
 const uint64_t copy_end = raw_end < limit_raw ? raw_end : limit_raw;
 size_t skip;
 size_t values;
 size_t needed;
 if(ckd_mul(&skip, (size_t)(wanted_raw - raw_first), (size_t)decoder->channels) || ckd_mul(&values, (size_t)(copy_end - wanted_raw), (size_t)decoder->channels) ||
    ckd_add(&needed, decoder->cache_size, values))
  return invalid_media;
 const mediastatus status = reserve_cache(decoder, needed);
 if(status != media_ok) return status;
 const float *source = decoder->pcm + skip;
 float *destination = decoder->cache + decoder->cache_size;
 const float scale = decoder->sample_rate == pcm_rate ? 1.0f : 32768.0f;
 unsigned int invalid = 0;
 for(size_t index = 0; index < values; ++index) {
  const float value = source[index];
  destination[index] = value * scale;
  invalid |= (unsigned int)!isfinite(value);
 }
 if(invalid) return decode_failure;
 decoder->cache_size = needed;
 return media_ok;
}
mediastatus mp3_decoder_ensure(MediaMp3Decoder *decoder, uint64_t first_sample, uint64_t last_sample, const float **samples) {
 *samples = nullptr;
 if(first_sample > last_sample || last_sample >= decoder->source_samples) return invalid_media;
 if(first_sample < decoder->cache_start || first_sample > cache_end(decoder)) {
  const mediastatus status = mp3_reposition(decoder, first_sample);
  if(status != media_ok) return status;
 }
 if(first_sample > decoder->cache_start) {
  uint64_t drop_values64;
  size_t drop_values;
  size_t next_offset;
  if(decoder->cache_offset > decoder->cache_size || ckd_mul(&drop_values64, first_sample - decoder->cache_start, (uint64_t)decoder->channels) || drop_values64 > SIZE_MAX)
   return invalid_media;
  drop_values = (size_t)drop_values64;
  const size_t valid_values = decoder->cache_size - decoder->cache_offset;
  if(drop_values > valid_values || ckd_add(&next_offset, decoder->cache_offset, drop_values) || next_offset > decoder->cache_size) return invalid_media;
  decoder->cache_offset = next_offset;
  decoder->cache_start = first_sample;
  if(decoder->cache_offset >= decoder->cache_size - decoder->cache_offset) {
   const size_t remaining = decoder->cache_size - decoder->cache_offset;
   size_t left_bytes;
   if(ckd_mul(&left_bytes, remaining, sizeof(*decoder->cache))) return invalid_media;
   if(left_bytes) memmove(decoder->cache, decoder->cache + decoder->cache_offset, left_bytes);
   decoder->cache_size = remaining;
   decoder->cache_offset = 0;
  }
 }
 uint64_t frame_values;
 uint64_t frame_budget;
 if(!decoder->frame_samples || !decoder->channels || ckd_mul(&frame_values, (uint64_t)decoder->frame_samples, (uint64_t)decoder->channels) || !frame_values ||
    ckd_add(&frame_budget, (uint64_t)((8192UL * 16UL) / frame_values), UINT64_C(8) + 1U))
  return invalid_media;
 for(uint64_t decoded = 0; cache_end(decoder) <= last_sample; ++decoded) {
  bool produced = false;
  if(decoder->ended || decoded >= frame_budget) return invalid_media;
  mediastatus status = decode_next_frame(decoder, &produced);
  if(status != media_ok) return status;
  if(!produced) continue;
  status = append_frame(decoder, decoder->next_frame);
  if(status != media_ok) return status;
  decoder->next_frame++;
 }
 if(cache_end(decoder) > decoder->source_samples) return invalid_media;
 if(!decoder->cache || decoder->cache_start > first_sample || decoder->cache_offset > decoder->cache_size || !decoder->channels) return invalid_media;
 const size_t values = decoder->cache_size - decoder->cache_offset;
 const uint64_t offset = first_sample - decoder->cache_start;
 const uint64_t frames = last_sample - first_sample + 1;
 if(values % decoder->channels != 0 || offset > values / decoder->channels || frames > values / decoder->channels - offset) return invalid_media;
 *samples = decoder->cache + decoder->cache_offset + (size_t)offset * decoder->channels;
 return media_ok;
}
void mp3_decoder_close(MediaMp3Decoder *decoder) {
 if(!decoder) return;
 free(decoder->frame_index);
 free(decoder->cache);
 free(decoder);
}
