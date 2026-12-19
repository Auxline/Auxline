// SPDX-License-Identifier: Apache-2.0
#include "mp3-stream-decoder.h"
#include "id3-smpb.h"
#include <math.h>
#include <string.h>
static iorc fill_input(mp3_stream_decoder *decoder, size_t wanted) { return mp3_fill(&decoder->input, decoder->io, nullptr, wanted); }
static bool account_id3_tag(mp3_stream_decoder *decoder, uint64_t bytes) {
 const uint64_t limit = 64ULL * 1024ULL * 1024ULL;
 uint64_t *count = decoder->sample_rate ? &decoder->trailing_tag_bytes : &decoder->tag_bytes;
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
  if(decoder->input.size < 3) return io_ok;
  size_t total;
  if(!memcmp(data, "TAG", 3)) {
   if(decoder->input.size < 128 && !decoder->input.eof) {
    const iorc fill_status = fill_input(decoder, 128);
    if(fill_status != io_ok) return fill_status;
    continue;
   }
   total = 128;
  } else if(!memcmp(data, "ID3", 3)) {
   if(decoder->input.size < 10) {
    if(decoder->input.eof) {
     mp3_consume(&decoder->input, decoder->input.size);
     return io_ok;
    }
    continue;
   }
   total = id3_tag_size(data);
   if(!total) {
    mp3_consume(&decoder->input, 3);
    continue;
   }
  } else return io_ok;
  if(!account_id3_tag(decoder, total)) return io_no_source;
  decoder->id3_left = total;
 }
}
static size_t input_limit(const mp3_stream_decoder *decoder) {
 if(!decoder->first_header[0]) return decoder->input.size;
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
iorc mp3_stream_dec_read(mp3_stream_decoder *decoder, float *pcm, size_t *frames) {
 const iorc check = media_input_check(decoder->io);
 if(check != io_ok) return check;
 for(unsigned attempt = 0; attempt < 64; ++attempt) {
  iorc status = skip_id3(decoder);
  if(status != io_ok) return status;
  status = fill_input(decoder, 8192);
  if(status != io_ok) return status;
  if(!decoder->input.size) return decoder->sample_rate ? io_eof : io_no_source;
  const size_t decode_size = input_limit(decoder);
  if(!decode_size) continue;
  const uint8_t *data = decoder->input.bytes + decoder->input.start;
  l3_frame_info info = {};
  const int samples = l3_decode(&decoder->layer3, data, (int)decode_size, pcm, &info);
  if((size_t)info.frame_bytes > decode_size) return io_failure;
  const size_t junk = info.hz == 0 ? (size_t)info.frame_bytes : (size_t)info.frame_offset;
  if(!info.hz && !info.frame_bytes) {
   if(decoder->input.eof) return decoder->sample_rate ? io_eof : io_no_source;
   if(decoder->input.size < sizeof(decoder->input.bytes)) {
    status = fill_input(decoder, sizeof(decoder->input.bytes));
    if(status != io_ok) return status;
    continue;
   }
  }
  const size_t discarded = info.hz == 0 && info.frame_bytes == 0 ? decode_size : junk;
  if(!decoder->sample_rate) {
   if(discarded > 64ULL * 1024ULL - decoder->junk_bytes) return io_no_source;
   decoder->junk_bytes += discarded;
  } else if(discarded > 1024) {
   if(!decoder->input.eof || info.hz) return io_failure;
   return io_eof;
  }
  if(!info.hz) {
   mp3_consume(&decoder->input, discarded);
   continue;
  }
  if(info.layer != 3 || info.hz < 8000 || info.hz > 48000 || info.channels < 1 || info.channels > 2) return io_no_source;
  if(decoder->sample_rate && ((uint32_t)info.hz != decoder->sample_rate || (uint32_t)info.channels != decoder->channels)) return io_no_source;
  bool info_frame = false;
  if(!decoder->sample_rate) {
   l3_header header;
   const uint8_t *frame = data + info.frame_offset;
   const size_t frame_size = (size_t)(info.frame_bytes - info.frame_offset);
   if(l3_parse_header(frame, &header)) {
    memcpy(decoder->first_header, frame, sizeof(decoder->first_header));
    info_frame = is_info_frame(frame, frame_size, &header);
   }
  }
  mp3_consume(&decoder->input, (size_t)info.frame_bytes);
  decoder->sample_rate = (uint32_t)info.hz;
  decoder->channels = (uint32_t)info.channels;
  if(info_frame) continue;
  if(samples <= 0) {
   l3_header header;
   if(!l3_parse_header(data + info.frame_offset, &header)) continue;
   *frames = header.frame_samples;
   memset(pcm, 0, *frames * decoder->channels * sizeof(*pcm));
   return io_ok;
  }
  *frames = (size_t)samples;
  const size_t values = *frames * decoder->channels;
  const float scale = decoder->sample_rate == pcm_rate ? 1.0f : 32768.0f;
  for(size_t index = 0; index < values; ++index) {
   if(!isfinite(pcm[index])) return io_failure;
   pcm[index] *= scale;
  }
  return io_ok;
 }
 return io_failure;
}
