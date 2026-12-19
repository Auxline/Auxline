// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct {
 size_t frame_count;
 size_t header_size;
 size_t frame_sizes[UINT8_MAX + 1u];
} webm_lacing;
bool webm_lacing_decode(const uint8_t *payload, size_t payload_size, unsigned mode, size_t max_block, webm_lacing *result);
