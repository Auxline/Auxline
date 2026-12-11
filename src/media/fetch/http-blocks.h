// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../http/response.h"
typedef struct httpblock {
 HttpReply *body;
 uint64_t start;
} httpblock;
typedef struct httpblocks {
 httpblock blocks[16];
 size_t block_count;
 size_t cached_bytes;
} httpblocks;
void http_blocks_clear(httpblocks *ranges);
const uint8_t *http_blocks_find(httpblocks *ranges, uint64_t offset, size_t *available);
void http_blocks_reserve(httpblocks *ranges, size_t bytes);
void http_blocks_insert(httpblocks *ranges, HttpReply *body, uint64_t start);
