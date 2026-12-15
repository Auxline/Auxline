// SPDX-License-Identifier: Apache-2.0
#include "mp3-stream-decoder.h"
#include "../audio/resampler.h"
#include "id3-smpb.h"
#include "mp3-layer3.h"
#include "mp3-input.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
typedef struct mp3_stream_decoder {
 ioref io;
 mp3_layer3 layer3;
 mp3_input input;
 uint8_t first_header[4];
 uint64_t audio_end;
 uint64_t id3_left;
 uint64_t trailing_tag_bytes;
 uint64_t tag_bytes;
 uint64_t junk_bytes;
 float pcm[(1152UL * 2UL)];
 size_t pcm_offset;
 size_t pcm_size;
 uint32_t sample_rate;
 uint32_t channels;
 bool format_ready;
 bool audio_end_known;
 bool header_ready;
 bool first_checked;
 bool eof;
} mp3_stream_decoder;
static iorc fill_input(mp3_stream_decoder *decoder, size_t wanted) {
 return mp3_fill(&decoder->input, &decoder->io, decoder->audio_end_known ? &decoder->audio_end : nullptr, wanted, false);
}
static bool account_id3_tag(mp3_stream_decoder *decoder, uint64_t bytes) {
 const uint64_t limit = 64ULL * 1024ULL * 1024ULL;
 uint64_t *count = decoder->format_ready ? &decoder->trailing_tag_bytes : &decoder->tag_bytes;
 if(*count > limit || bytes > limit - *count) return false;
 *count += bytes;
 return true;
}
static iorc skip_id3(mp3_stream_decoder *decoder) {
 for(;;) {
  if(decoder->id3_left) {
   if(!decoder->input.size) {
    const iorc status = fill_input(decoder, sizeof(decoder->input.bytes));
    if(status != io_ok) return status;
    if(!decoder->input.size) {
     decoder->id3_left = 0;
     return io_ok;
    }
   }
   const size_t skip = decoder->id3_left < decoder->input.size ? (size_t)decoder->id3_left : decoder->input.size;
   mp3_consume(&decoder->input, skip);
   decoder->id3_left -= skip;
   continue;
  }
  const iorc status = fill_input(decoder, 10);
  if(status != io_ok) return status;
  const uint8_t *data = decoder->input.bytes + decoder->input.start;
  if(decoder->input.size >= 3 && !memcmp(data, "TAG", 3)) {
   if(decoder->input.size < 128 && !decoder->input.eof) {
    const iorc fill_status = fill_input(decoder, 128);
    if(fill_status != io_ok) return fill_status;
    continue;
   }
   if(!account_id3_tag(decoder, 128)) return io_no_source;
   decoder->id3_left = 128;
   continue;
  }
  if(decoder->input.size >= 3 && !memcmp(data, "ID3", 3)) {
   if(decoder->input.size < 10) {
    if(decoder->input.eof) {
     mp3_consume(&decoder->input, decoder->input.size);
     return io_ok;
    }
    continue;
   }
   const uint32_t total = id3_tag_size(data);
   if(!total) {
    mp3_consume(&decoder->input, 3);
    continue;
   }
   if(!account_id3_tag(decoder, total)) return io_no_source;
   decoder->id3_left = total;
   continue;
  }
  return io_ok;
 }
}
static size_t input_limit(const mp3_stream_decoder *decoder) {
 if(!decoder->format_ready || !decoder->header_ready) return decoder->input.size;
 const uint8_t *data = decoder->input.bytes + decoder->input.start;
 size_t offset = 0;
 while(offset < decoder->input.size) {
  const size_t remaining = decoder->input.size - offset;
  const uint8_t *current = data + offset;
  if(remaining >= 3 && (!memcmp(current, "TAG", 3) || !memcmp(current, "ID3", 3))) return offset;
  if(remaining < 4) return decoder->input.size;
  l3_header header;
  if(!l3_parse_header(current, &header) || !headers_match(decoder->first_header, current) || header.frame_bytes > remaining) return decoder->input.size;
  if(!offset && decoder->layer3.header[0] == 0xff && headers_match(decoder->layer3.header, current)) {
   const size_t tail = remaining - header.frame_bytes;
   if(!tail || (tail >= 4 && headers_match(current, current + header.frame_bytes))) return header.frame_bytes;
  }
  offset += header.frame_bytes;
 }
 return decoder->input.size;
}
static bool is_info_frame(const uint8_t *frame, size_t size, const l3_header *header) {
 const size_t xing = 4U + (header->crc ? 2 : 0) + header->side_info_bytes;
 if(size >= xing + 4U && (!memcmp(frame + xing, "Xing", 4) || !memcmp(frame + xing, "Info", 4))) return true;
 return size >= 36U + 4U && memcmp(frame + 36U, "VBRI", 4) == 0;
}
static iorc decode_frame(mp3_stream_decoder *decoder) {
 for(unsigned attempt = 0; attempt < 64; ++attempt) {
  iorc status = skip_id3(decoder);
  if(status != io_ok) return status;
  status = fill_input(decoder, 8192);
  if(status != io_ok) return status;
  if(!decoder->input.size) {
   decoder->eof = true;
   return decoder->format_ready ? io_eof : io_no_source;
  }
  const size_t decode_size = input_limit(decoder);
  if(!decode_size) {
   status = skip_id3(decoder);
   if(status != io_ok) return status;
   continue;
  }
  const uint8_t *data = decoder->input.bytes + decoder->input.start;
  l3_frame_info info = {};
  const int samples = l3_decode(&decoder->layer3, data, (int)decode_size, decoder->pcm, &info);
  if(info.frame_bytes < 0 || (size_t)info.frame_bytes > decode_size) return io_failure;
  const size_t junk = info.hz == 0 ? (size_t)info.frame_bytes : (size_t)info.frame_offset;
  if(!info.hz && !info.frame_bytes) {
   if(decoder->input.eof) {
    decoder->eof = true;
    return decoder->format_ready ? io_eof : io_no_source;
   }
   if(decoder->input.size < sizeof(decoder->input.bytes)) {
    status = fill_input(decoder, sizeof(decoder->input.bytes));
    if(status != io_ok) return status;
    continue;
   }
  }
  const size_t discarded = info.hz == 0 && info.frame_bytes == 0 ? decode_size : junk;
  if(!decoder->format_ready) {
   if(discarded > 64ULL * 1024ULL - decoder->junk_bytes) return io_no_source;
   decoder->junk_bytes += discarded;
  } else if(discarded > 1024) {
   if(!decoder->input.eof || info.hz) return io_failure;
   decoder->eof = true;
   return io_eof;
  }
  if(!info.hz) {
   mp3_consume(&decoder->input, discarded);
   continue;
  }
  if(info.layer != 3 || info.hz < 8000 || info.hz > 48000 || info.channels < 1 || info.channels > 2) return io_no_source;
  if(decoder->format_ready && ((uint32_t)info.hz != decoder->sample_rate || (uint32_t)info.channels != decoder->channels)) return io_no_source;
  bool info_frame = false;
  if(!decoder->first_checked) {
   l3_header header;
   decoder->first_checked = true;
   const uint8_t *frame = data + info.frame_offset;
   const size_t frame_size = (size_t)(info.frame_bytes - info.frame_offset);
   if(l3_parse_header(frame, &header)) {
    memcpy(decoder->first_header, frame, sizeof(decoder->first_header));
    decoder->header_ready = true;
   }
   info_frame = decoder->header_ready && is_info_frame(frame, frame_size, &header);
  }
  mp3_consume(&decoder->input, (size_t)info.frame_bytes);
  decoder->sample_rate = (uint32_t)info.hz;
  decoder->channels = (uint32_t)info.channels;
  decoder->format_ready = true;
  if(info_frame) continue;
  size_t values = samples > 0 ? (size_t)samples * (size_t)info.channels : 0;
  if(!values) {
   l3_header header;
   if(!l3_parse_header(data + info.frame_offset, &header)) continue;
   values = (size_t)header.frame_samples * (size_t)info.channels;
   memset(decoder->pcm, 0, values * sizeof(*decoder->pcm));
  }
  const float scale = decoder->sample_rate == pcm_rate ? 1.0f : 32768.0f;
  for(size_t index = 0; index < values; ++index) {
   if(!isfinite(decoder->pcm[index])) return io_failure;
   decoder->pcm[index] *= scale;
  }
  decoder->pcm_offset = 0;
  decoder->pcm_size = values;
  return io_ok;
 }
 return io_failure;
}
iorc mp3_stream_dec_open(const ioref *io, mp3_stream_decoder **decoder_out) {
 *decoder_out = nullptr;
 mp3_stream_decoder *decoder = calloc(1, sizeof(*decoder));
 if(!decoder) return io_oom;
 decoder->io = *io;
 uint64_t origin = 0;
 uint64_t file_size = 0;
 bool size_known = false;
 iorc status = io_view_tell(io, &origin);
 if(status == io_ok) {
  status = io_view_size(io, &file_size, &size_known);
  if(status != io_ok && status != io_no_source) {
   free(decoder);
   return status;
  }
  if(status == io_ok && size_known) {
   if(file_size < origin) {
    free(decoder);
    return io_bad_arg;
   }
   decoder->audio_end = file_size - origin;
   decoder->audio_end_known = true;
   status = id3_audio_end(io, origin, decoder->audio_end, &decoder->audio_end);
   if(status != io_ok) {
    free(decoder);
    return status;
   }
  }
 } else if(status != io_no_source) {
  free(decoder);
  return status;
 }
 l3_init(&decoder->layer3);
 *decoder_out = decoder;
 return io_ok;
}
iorc mp3_stream_dec_read(mp3_stream_decoder *decoder, float *samples, size_t sample_capacity, size_t *samples_read) {
 *samples_read = 0;
 if(sample_capacity < 2 || sample_capacity % 2U != 0 || sample_capacity > SIZE_MAX / sizeof(*samples)) return io_bad_arg;
 if(decoder->pcm_offset == decoder->pcm_size && decoder->eof) return io_eof;
 const iorc check_status = io_view_check(&decoder->io);
 if(check_status != io_ok) return check_status;
 if(decoder->pcm_offset == decoder->pcm_size) {
  const iorc status = decode_frame(decoder);
  if(status != io_ok) return status;
 }
 size_t available = decoder->pcm_size - decoder->pcm_offset;
 size_t capacity = sample_capacity - sample_capacity % decoder->channels;
 const size_t count = available < capacity ? available : capacity;
 memcpy(samples, decoder->pcm + decoder->pcm_offset, count * sizeof(*samples));
 decoder->pcm_offset += count;
 *samples_read = count;
 return io_ok;
}
iorc mp3_stream_info(const mp3_stream_decoder *decoder, uint32_t *sample_rate, uint32_t *channels) {
 *sample_rate = 0;
 *channels = 0;
 if(!decoder->format_ready) return io_invalid_state;
 *sample_rate = decoder->sample_rate;
 *channels = decoder->channels;
 return io_ok;
}
