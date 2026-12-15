// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr int voice_bad_udp = -1;
typedef enum udp_send_result : uint8_t { udp_send_sent, send_temp_error, send_fatal_error } udp_send_result;
typedef enum udp_recv_result : uint8_t { udp_recv_data, recv_interrupted, recv_would_block, recv_fatal_error } udp_recv_result;
typedef struct { unsigned failures_in_row; } udp_budget;
bool ipv4_is_global(const char *host, size_t host_length);
int udp_connect_ipv4(const char *host, size_t host_length, int port);
void voice_udp_close(int socket_handle);
udp_send_result udp_send_datagram(int socket_handle, const uint8_t *packet, size_t packet_length);
udp_recv_result udp_recv_datagram(int socket_handle, uint8_t *buffer, size_t capacity, size_t *recv_length);
bool send_budget_retry(udp_budget *budget, udp_send_result result);
void send_budget_reset(udp_budget *budget);
