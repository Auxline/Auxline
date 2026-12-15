// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr size_t queue_cap_gw = 64;
typedef enum voice_gateway_control : uint8_t { control_none, control_heartbeat, speaking_start, speaking_refresh } gateway_control;
typedef struct gateway_message {
 uint8_t *bytes;
 uint32_t length;
 gateway_control control;
 bool binary;
} gateway_message;
typedef struct gateway_queue {
 gateway_message messages[queue_cap_gw];
 size_t head;
 size_t count;
 size_t bytes;
 uint32_t message_limit;
 size_t count_limit;
 size_t byte_limit;
} gateway_queue;
void queue_init_gw(gateway_queue *queue, uint32_t message_limit, size_t count_limit, size_t byte_limit);
bool queue_push_gw(gateway_queue *queue, int opcode, const uint8_t *payload, size_t payload_length, gateway_control control);
bool queue_pop_gw(gateway_queue *queue, gateway_message *message);
bool queue_empty_gw(const gateway_queue *queue);
void gateway_message_clear(gateway_message *message);
void queue_clear_gw(gateway_queue *queue);
