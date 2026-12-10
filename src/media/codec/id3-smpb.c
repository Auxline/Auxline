// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "id3-smpb.h"
#include "byte-order.h"
#include <stdckdint.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef struct id3decoder {
 uint8_t encoding;
 int endian;
} id3decoder;
typedef struct id3_text_result {
 bool matched;
 bool valid;
 itunes_gapless value;
} id3_text_result;
static bool id3_syncsafe(const uint8_t *bytes, uint32_t *result) {
 for(size_t index = 0; index < 4; ++index) {
  if(bytes[index] >= 0x80) return false;
 }
 *result = ((uint32_t)bytes[0] << 21) | ((uint32_t)bytes[1] << 14) | ((uint32_t)bytes[2] << 7) | (uint32_t)bytes[3];
 return true;
}
static bool id3_all_zero(const uint8_t *bytes, size_t size) {
 for(size_t index = 0; index < size; ++index) {
  if(bytes[index]) return false;
 }
 return true;
}
uint32_t id3_tag_size(const uint8_t header[static 10]) {
 const uint8_t version = header[3];
 if(memcmp(header, "ID3", 3) || version < 2 || version > 4 || header[4] == 0xff) return 0;
 const uint8_t reserved = version == 2 ? 0x3f : version == 3 ? 0x1f : 0x0f;
 if(header[5] & reserved) return 0;
 uint32_t body;
 if(!id3_syncsafe(header + 6, &body)) return 0;
 return 10U + body + (version == 4 && (header[5] & 0x10) ? 10 : 0);
}
static iorc id3_read_at(const ioref *view, uint64_t origin, uint64_t stream_size, uint64_t offset, uint8_t *buffer, size_t size, bool *seek_attempted) {
 uint64_t absolute = 0;
 if(offset > stream_size || (uint64_t)size > stream_size - offset || ckd_add(&absolute, origin, offset)) return io_bad_arg;
 *seek_attempted = true;
 const iorc status = io_view_seek(view, absolute);
 if(status != io_ok) return status;
 return view_read_exact(view, buffer, size);
}
iorc id3_audio_end(const ioref *view, uint64_t origin, uint64_t stream_size, uint64_t *audio_end) {
 *audio_end = stream_size;
 uint64_t end = stream_size;
 bool seek_attempted = false;
 iorc status = io_ok;
 uint8_t tail[138];
 const size_t tail_size = stream_size < sizeof(tail) ? (size_t)stream_size : sizeof(tail);
 if(tail_size >= 10) {
  status = id3_read_at(view, origin, stream_size, stream_size - tail_size, tail, tail_size, &seek_attempted);
  if(status != io_ok) goto restore;
  if(tail_size >= 128 && !memcmp(tail + tail_size - 128U, "TAG", 3)) end -= 128;
 }
 uint64_t trailer_bytes = stream_size - end;
 bool tail_footer = tail_size >= trailer_bytes + 10U;
 while(end >= 10) {
  uint8_t footer[10];
  if(tail_footer) {
   memcpy(footer, tail + tail_size - trailer_bytes - sizeof(footer), sizeof(footer));
   tail_footer = false;
  } else {
   status = id3_read_at(view, origin, stream_size, end - sizeof(footer), footer, sizeof(footer), &seek_attempted);
   if(status != io_ok) goto restore;
  }
  if(memcmp(footer, "3DI", 3) || footer[3] != 4 || footer[4] == 0xff || (footer[5] & 0x0fU) || !(footer[5] & 0x10U)) break;
  uint32_t body_size = 0;
  if(!id3_syncsafe(footer + 6U, &body_size)) break;
  const uint64_t total = 20ULL + body_size;
  if(total > end) break;
  const uint64_t start = end - total;
  uint8_t header[10];
  status = id3_read_at(view, origin, stream_size, start, header, sizeof(header), &seek_attempted);
  if(status != io_ok) goto restore;
  if(memcmp(header, "ID3", 3) || memcmp(header + 3U, footer + 3U, 7)) break;
  if(trailer_bytes > 64ULL * 1024ULL * 1024ULL || total > 64ULL * 1024ULL * 1024ULL - trailer_bytes) {
   status = io_no_source;
   goto restore;
  }
  end = start;
  trailer_bytes += total;
 }
 *audio_end = end;
restore:
 if(seek_attempted) {
  const iorc restore_status = io_view_seek(view, origin);
  if(status == io_ok && restore_status != io_ok) status = restore_status;
 }
 return status;
}
static bool id3_begin_text(id3decoder *decoder, const uint8_t *data, size_t size, size_t *offset) {
 if(*offset > size) return false;
 if(decoder->encoding != 1) return true;
 if(size - *offset >= 2) {
  int endian = 0;
  if(data[*offset] == 0xff && data[*offset + 1] == 0xfe) endian = 1;
  else if(data[*offset] == 0xfe && data[*offset + 1] == 0xff) endian = 2;
  if(endian) {
   if(decoder->endian && decoder->endian != endian) return false;
   decoder->endian = endian;
   *offset += 2;
   return true;
  }
 }
 return decoder->endian != 0;
}
static int id3_next_char(const id3decoder *decoder, const uint8_t *data, size_t size, size_t *offset, uint16_t *result) {
 if(*offset > size) return -1;
 if(*offset == size) return 0;
 uint16_t value = data[(*offset)++];
 if(decoder->encoding == 1 || decoder->encoding == 2) {
  if(*offset == size || !decoder->endian) return -1;
  const uint16_t second = data[(*offset)++];
  value = decoder->endian == 1 ? (uint16_t)(value | (second << 8)) : (uint16_t)((value << 8) | second);
 }
 if(!value) return 2;
 if(value >= 0x80) return -1;
 *result = value;
 return 1;
}
static bool id3_read_desc(id3decoder *decoder, const uint8_t *data, size_t size, size_t offset, size_t *next_offset) {
 if(!id3_begin_text(decoder, data, size, &offset)) return false;
 uint16_t character;
 for(const char *expected = "iTunSMPB"; *expected; ++expected)
  if(id3_next_char(decoder, data, size, &offset, &character) != 1 || character != (uint8_t)*expected) return false;
 if(id3_next_char(decoder, data, size, &offset, &character) != 2) return false;
 *next_offset = offset;
 return true;
}
static bool id3_whitespace(uint16_t character) { return character == ' ' || character == '\t' || character == '\r' || character == '\n'; }
static bool id3_smpb(id3decoder *decoder, const uint8_t *data, size_t size, size_t offset, itunes_gapless *result) {
 if(!id3_begin_text(decoder, data, size, &offset)) return false;
 uint64_t fields[4] = {};
 uint16_t character = 0;
 int status = id3_next_char(decoder, data, size, &offset, &character);
 for(size_t field = 0; field < 4; ++field) {
  while(status == 1 && id3_whitespace(character)) status = id3_next_char(decoder, data, size, &offset, &character);
  size_t digits = 0;
  while(status == 1) {
   const int digit = ascii_hex((unsigned char)character);
   if(digit < 0) break;
   if(++digits > 16) return false;
   fields[field] = (fields[field] << 4) | (uint64_t)digit;
   status = id3_next_char(decoder, data, size, &offset, &character);
  }
  if(!digits || status < 0 || (status == 1 && !id3_whitespace(character))) return false;
 }
 while(status == 1 && (id3_whitespace(character) || ascii_hex((unsigned char)character) >= 0)) status = id3_next_char(decoder, data, size, &offset, &character);
 if(status < 0 || status == 1 || fields[0] || !fields[3]) return false;
 result->priming = fields[1];
 result->padding = fields[2];
 result->content = fields[3];
 return true;
}
static id3_text_result id3_text_frame(const uint8_t *payload, size_t payload_size, bool comment) {
 id3_text_result result = {};
 if(!payload_size || (comment && payload_size < 4) || payload[0] > 3) return result;
 id3decoder decoder = {.encoding = payload[0], .endian = payload[0] == 2 ? 2 : 0};
 size_t next_offset = 0;
 if(!id3_read_desc(&decoder, payload, payload_size, comment ? 4 : 1, &next_offset)) return result;
 result.matched = true;
 result.valid = id3_smpb(&decoder, payload, payload_size, next_offset, &result.value);
 return result;
}
int parse_id3_smpb(const uint8_t *raw, size_t raw_size, itunes_gapless *result) {
 *result = (itunes_gapless){};
 if(raw_size < 10 || raw_size > 256UL * 1024UL || raw[3] < 3 || (raw[5] & 0x80) || id3_tag_size(raw) != raw_size) return 0;
 const uint8_t version = raw[3];
 const uint8_t flags = raw[5];
 const bool footer = version == 4 && (flags & 0x10);
 const size_t body_length = raw_size - (footer ? 20 : 10);
 if(footer) {
  const uint8_t *footer_data = raw + raw_size - 10;
  if(memcmp(footer_data, "3DI", 3) || memcmp(raw + 3, footer_data + 3, 7)) return 0;
 }
 const uint8_t *body = raw + 10;
 size_t offset = 0;
 if(flags & 0x40) {
  if(body_length < 4) return 0;
  uint64_t extended_size = 0;
  if(version == 3) extended_size = 4ULL + (uint64_t)read_be32(body);
  else {
   uint32_t syncsafe_size = 0;
   if(!id3_syncsafe(body, &syncsafe_size)) return 0;
   extended_size = syncsafe_size;
  }
  if(extended_size < 6 || extended_size > body_length) return 0;
  offset = (size_t)extended_size;
 }
 bool has_comment = false;
 bool has_user_text = false;
 id3_text_result comment_value = {};
 id3_text_result user_text_value = {};
 while(offset < body_length) {
  const size_t remaining_size = body_length - offset;
  const uint8_t *remaining = body + offset;
  if(remaining_size < 10) {
   if(id3_all_zero(remaining, remaining_size)) break;
   return 0;
  }
  const uint8_t *header = remaining;
  if(id3_all_zero(header, 4)) {
   if(!id3_all_zero(remaining, remaining_size)) return 0;
   break;
  }
  for(size_t index = 0; index < 4; ++index) {
   const uint8_t character = header[index];
   if(!((character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9'))) return 0;
  }
  uint32_t frame_size = 0;
  if(version == 3) frame_size = read_be32(header + 4);
  else if(!id3_syncsafe(header + 4, &frame_size)) return 0;
  if((uint64_t)frame_size > (uint64_t)remaining_size - 10ULL) return 0;
  const uint8_t status_mask = version == 3 ? 0xe0 : 0x70;
  const uint8_t format_mask = version == 3 ? 0xe0 : 0x4f;
  if((header[8] & (uint8_t)~status_mask) || (header[9] & (uint8_t)~format_mask)) return 0;
  const bool is_comment = header[0] == 'C' && header[1] == 'O' && header[2] == 'M' && header[3] == 'M';
  const bool is_user_text = header[0] == 'T' && header[1] == 'X' && header[2] == 'X' && header[3] == 'X';
  if((is_comment && !has_comment) || (is_user_text && !has_user_text)) {
   const uint8_t *payload = remaining + 10;
   size_t payload_size = (size_t)frame_size;
   const uint8_t format_flags = header[9];
   if((version == 3 && format_flags) || (version == 4 && (format_flags & (uint8_t)~0x01))) return 0;
   if(version == 4 && (format_flags & 0x01)) {
    uint32_t data_length = 0;
    if(payload_size < 4 || !id3_syncsafe(payload, &data_length) || (uint64_t)data_length != (uint64_t)payload_size - 4ULL) return 0;
    payload += 4;
    payload_size -= 4;
   }
   const id3_text_result found = id3_text_frame(payload, payload_size, is_comment);
   if(found.matched) {
    if(is_comment) {
     has_comment = true;
     comment_value = found;
    } else {
     has_user_text = true;
     user_text_value = found;
    }
   }
  }
  offset += 10 + (size_t)frame_size;
 }
 if(has_comment) {
  if(!comment_value.valid) return 0;
  *result = comment_value.value;
  return 1;
 }
 if(has_user_text) {
  if(!user_text_value.valid) return 0;
  *result = user_text_value.value;
  return 1;
 }
 return 0;
}
