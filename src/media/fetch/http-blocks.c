// SPDX-License-Identifier: Apache-2.0
#include "http-blocks.h"
#include <string.h>
void http_blocks_clear(httpblocks *ranges) {
 for(size_t i = 0; i < ranges->block_count; ++i) reply_free(ranges->blocks[i].body);
 *ranges = (httpblocks){};
}
static void cache_evict_last(httpblocks *ranges) {
 httpblock *last = &ranges->blocks[--ranges->block_count];
 ranges->cached_bytes -= last->body->capacity;
 reply_free(last->body);
}
static void promote(httpblocks *ranges, size_t index, httpblock block) {
 if(index) memmove(&ranges->blocks[1], ranges->blocks, index * sizeof(*ranges->blocks));
 ranges->blocks[0] = block;
}
const uint8_t *http_blocks_find(httpblocks *ranges, uint64_t offset, size_t *available) {
 for(size_t index = 0; index < ranges->block_count; ++index) {
  const httpblock found = ranges->blocks[index];
  if(offset < found.start) continue;
  const uint64_t relative = offset - found.start;
  const size_t block_size = found.body->size;
  if(relative < block_size) {
   *available = block_size - (size_t)relative;
   promote(ranges, index, found);
   return found.body->data + (size_t)relative;
  }
 }
 return nullptr;
}
void http_blocks_reserve(httpblocks *ranges, size_t bytes) {
 while(ranges->block_count && (ranges->block_count >= 16 || bytes > 320U * 1024U || ranges->cached_bytes > 320U * 1024U - bytes)) cache_evict_last(ranges);
}
void http_blocks_insert(httpblocks *ranges, HttpReply *body, uint64_t start) {
 const size_t bytes = body->capacity;
 http_blocks_reserve(ranges, bytes);
 promote(ranges, ranges->block_count, (httpblock){.body = body, .start = start});
 ++ranges->block_count;
 ranges->cached_bytes += bytes;
}
