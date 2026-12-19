// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr size_t mp3_frame_max = 1152;
typedef struct l3_frame_info {
 int frame_bytes;
 int frame_offset;
 int channels;
 int hz;
 int layer;
} l3_frame_info;
typedef struct mp3_layer3 {
 float mdct_overlap[2][9 * 32];
 float qmf_state[15 * 2 * 32];
 int reserv;
 int free_format_bytes;
 unsigned char header[4];
 unsigned char reserv_buf[511];
} mp3_layer3;
typedef struct l3_header {
 uint32_t frame_bytes;
 uint32_t frame_samples;
 uint32_t sample_rate;
 uint32_t channels;
 uint32_t side_info_bytes;
 bool crc;
} l3_header;
bool l3_parse_header(const uint8_t header[4], l3_header *parsed);
[[nodiscard]] const uint8_t *l3_find_header(const uint8_t *input, int size, l3_header *header);
bool headers_match(const uint8_t first[4], const uint8_t second[4]);
void l3_init(mp3_layer3 *decoder);
int l3_decode(mp3_layer3 *decoder, const uint8_t *mp3, int mp3_bytes, float *pcm, l3_frame_info *info);
