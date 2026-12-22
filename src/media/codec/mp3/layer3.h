// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct l3frame {
 int framebytes;
 int channels;
 int hz;
} l3frame;
typedef struct mp3layer {
 float mdctoverlap[2][9 * 32];
 float qmfstate[32][15 * 2];
 int reserv;
 unsigned char header[4];
 unsigned char reservbuf[511];
} mp3layer;
typedef struct l3head {
 uint32_t framebytes;
 uint32_t samples;
 uint32_t samplerate;
 uint32_t channels;
 uint32_t sidebytes;
 bool crc;
} l3head;
bool l3parse(const uint8_t header[4], l3head *parsed);
[[nodiscard]] const uint8_t *l3find(const uint8_t *input, int size, l3head *header);
bool headsmatch(const uint8_t first[4], const uint8_t second[4]);
void l3init(mp3layer *decoder);
int l3decode(mp3layer *decoder, const uint8_t *mp3, int mp3bytes, float *pcm, l3frame *info);
