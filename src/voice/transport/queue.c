// SPDX-License-Identifier: Apache-2.0
#include "queue.h"
#include <stdlib.h>
#include <string.h>
bool frameq_push(framequeue *queue, encoded_frame frame) {
 if(queue->count >= frameq_cap) return false;
 const size_t opus_length = frame.opus_length;
 const size_t index = (queue->head + queue->count) % frameq_cap;
 if(opus_length > queue->frames[index].capacity) {
  size_t capacity = opus_length > 512 && opus_length <= 768 ? 768 : 512;
  while(capacity < opus_length) capacity *= 2;
  uint8_t *replacement = malloc(capacity);
  if(!replacement) return false;
  free(queue->frames[index].opus);
  queue->frames[index].opus = replacement;
  queue->frames[index].capacity = (uint32_t)capacity;
 }
 memcpy(queue->frames[index].opus, frame.opus, opus_length);
 queue->frames[index].opus_length = (uint32_t)opus_length;
 queue->frames[index].position_ms = frame.position_ms;
 queue->frames[index].observe = frame.observe;
 ++queue->count;
 return true;
}
queuedframe frameq_pop(framequeue *queue) {
 if(!queue->count) return (queuedframe){};
 queuedframe *slot = &queue->frames[queue->head];
 const queuedframe frame = *slot;
 *slot = queue->spare;
 queue->spare = (queuedframe){};
 queue->detached_slot = slot;
 queue->head = (queue->head + 1) % frameq_cap;
 --queue->count;
 return frame;
}
void frameq_recycle(framequeue *queue, queuedframe frame) {
 queuedframe *slot = queue->detached_slot;
 queue->detached_slot = nullptr;
 if(!slot) free(frame.opus);
 else if(!slot->opus) *slot = frame;
 else queue->spare = frame;
}
bool frameq_drop(framequeue *queue) {
 if(!queue->count) return false;
 queue->head = (queue->head + 1) % frameq_cap;
 --queue->count;
 return true;
}
void frameq_clear(framequeue *queue) {
 for(size_t i = 0; i < frameq_cap; ++i) free(queue->frames[i].opus);
 memset(queue->frames, 0, sizeof(queue->frames));
 free(queue->spare.opus);
 queue->spare = (queuedframe){};
 queue->detached_slot = nullptr;
 queue->head = queue->count = 0;
}
size_t frameq_count(const framequeue *queue) { return queue->count; }
