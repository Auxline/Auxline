// SPDX-License-Identifier: Apache-2.0
#include "queue.h"
#include <stdlib.h>
#include <string.h>
bool queue_push_gw(gateway_queue *queue, int opcode, const uint8_t *payload, size_t payload_length, gateway_control control) {
 const size_t prefix = opcode >= 0;
 if(queue->count >= queue_cap_gw) return false;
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
 return true;
}
bool queue_pop_gw(gateway_queue *queue, gateway_message *message) {
 if(message->bytes || !queue->count) return false;
 *message = queue->messages[queue->head];
 queue->head = (queue->head + 1) % queue_cap_gw;
 --queue->count;
 return true;
}
bool queue_empty_gw(const gateway_queue *queue) { return queue->count == 0; }
void gateway_message_clear(gateway_message *message) {
 free(message->bytes);
 *message = (typeof(*message)){};
}
void queue_clear_gw(gateway_queue *queue) {
 for(size_t i = 0; i < queue->count; ++i) free(queue->messages[(queue->head + i) % queue_cap_gw].bytes);
 queue->head = queue->count = 0;
}
