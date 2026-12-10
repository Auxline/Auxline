// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "mp4-box.h"
#include "media-io.h"
#include <stddef.h>
#include <stdint.h>
typedef struct {
 mp4_bytes sample_description;
 mp4_bytes sample_sizes;
 mp4_bytes sample_to_chunk;
 mp4_bytes chunk_offsets;
 mp4_bytes wide_offsets;
 mp4_bytes sample_timing;
 mp4_bytes comp_offsets;
} mp4_tables;
enum { mp4_tables_invalid = 1 };
typedef struct {
 uint64_t data;
 uint64_t end;
} mp4_data_range;
typedef struct [[gnu::packed]] {
 uint64_t offset;
 uint32_t size;
} mp4_sample;
static constexpr size_t mp4_sample_cap = 1'000'000;
int mp4_tables_parse(const uint8_t *bytes, size_t size, mp4_tables *tables);
mediastatus mp4_build_samples(const mp4_tables *tables, const mp4_data_range *media, size_t regions, mp4_sample *samples, size_t sample_count, uint64_t *length);
