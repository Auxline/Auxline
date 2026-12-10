// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct {
 uint32_t type;
 uint64_t size;
 uint8_t header_size;
} mp4_box_header;
typedef struct mp4_aac_desc {
 uint32_t sample_rate;
 uint32_t channels;
 uint8_t config[64];
 size_t config_size;
} mp4_aac_desc;
enum { mp4aac_desc_ok = 0, mp4_aac_unsupported = 1, mp4_bad_aac = 2 };
typedef struct {
 const uint8_t *data;
 size_t size;
} mp4_bytes;
int mp4_uint(mp4_bytes bytes, size_t offset, unsigned width, uint64_t *value);
int mp4_box_decode(const uint8_t *bytes, size_t has_header, uint64_t total_available, mp4_box_header *result);
static inline bool mp4_next_box(mp4_bytes bytes, size_t *offset, mp4_box_header *box, mp4_bytes *payload) {
 const size_t available = bytes.size - *offset;
 const uint8_t *start = bytes.data + *offset;
 if(!mp4_box_decode(start, available, available, box)) return false;
 *payload = (mp4_bytes){start + box->header_size, (size_t)box->size - box->header_size};
 *offset += (size_t)box->size;
 return true;
}
int mp4_child_view(mp4_bytes parent, uint32_t type, mp4_bytes *child);
enum { mp4_edits_unsupported = 1, mp4_edits_invalid = 2 };
int mp4_edits_decode(const uint8_t *bytes, size_t length, uint32_t movie_rate, uint32_t audio_rate, uint64_t current_length, uint64_t timeline_limit, uint64_t *sample_start,
                     uint64_t *sample_length);
int mp4_aac_decode(const uint8_t *stsd, size_t stsd_size, const uint8_t *minf, size_t minf_size, mp4_aac_desc *result);
