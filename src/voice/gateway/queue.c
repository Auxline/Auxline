// SPDX-License-Identifier: Apache-2.0
#include "queue.h"
#include <stdlib.h>
#include <string.h>
void queue_init_gw(gateway_queue *queue, uint32_t message_limit, size_t count_limit, size_t byte_limit) {
 queue->head = queue->count = queue->bytes = 0;
 queue->message_limit = message_limit;
 queue->count_limit = count_limit;
 queue->byte_limit = byte_limit;
}
bool queue_push_gw(gateway_queue *queue, int opcode, const uint8_t *payload, size_t payload_length, gateway_control control) {
 const size_t prefix = opcode >= 0;
 if(payload_length > queue->message_limit || prefix > queue->message_limit - payload_length || queue->count >= queue->count_limit || queue->bytes > queue->byte_limit ||
    payload_length + prefix > queue->byte_limit - queue->bytes)
  return false;
 uint8_t *copy = malloc(payload_length + prefix);
 if(!copy) return false;
 if(prefix) copy[0] = (uint8_t)opcode;
 memcpy(copy + prefix, payload, payload_length);
 payload_length += prefix;
 const size_t index = (queue->head + queue->count) % queue_cap_gw;
 queue->messages[index] = (gateway_message){
 .binary = prefix != 0,
 .control = control,
 .bytes = copy,
 .length = (uint32_t)payload_length,
 };
 ++queue->count;
 queue->bytes += payload_length;
 return true;
}
bool queue_pop_gw(gateway_queue *queue, gateway_message *message) {
 if(message->bytes || !queue->count) return false;
 *message = queue->messages[queue->head];
 queue->head = (queue->head + 1) % queue_cap_gw;
 --queue->count;
 queue->bytes -= message->length;
 return true;
}
bool queue_empty_gw(const gateway_queue *queue) { return queue->count == 0; }
void gateway_message_clear(gateway_message *message) {
 free(message->bytes);
 *message = (typeof(*message)){};
}
void queue_clear_gw(gateway_queue *queue) {
 for(size_t i = 0; i < queue->count; ++i) free(queue->messages[(queue->head + i) % queue_cap_gw].bytes);
 queue->head = queue->count = queue->bytes = 0;
}
