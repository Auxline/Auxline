// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr size_t keepalive_size = 8;
typedef struct {
 int64_t next_due_ns;
 uint32_t counter;
 bool active;
} pingtimer;
void keepalive_start(pingtimer *schedule, int64_t now_ns);
void keepalive_reset(pingtimer *schedule);
bool keepalive_left(const pingtimer *schedule, int64_t now_ns, int64_t *remaining_ns);
bool next_keepalive(pingtimer *schedule, int64_t now_ns, uint8_t packet[keepalive_size]);
int64_t voice_idle_ns(int64_t now_ns, int64_t normal_by_ns, bool haspingleft, int64_t pingleft);
static constexpr int voice_bad_udp = -1;
typedef enum udp_send_result : uint8_t { udp_send_sent, send_temp_error, send_fatal_error } udp_send_result;
typedef enum udp_recv_result : uint8_t { udp_recv_data, recv_would_block, recv_fatal_error } udp_recv_result;
typedef struct { unsigned failures_in_row; } udp_budget;
int udp_connect_ipv4(const char *host, size_t host_length, int port);
udp_send_result udp_send_datagram(int socket_handle, const uint8_t *packet, size_t packet_length);
udp_recv_result udp_recv_datagram(int socket_handle, uint8_t *buffer, size_t capacity, size_t *recv_length);
bool send_budget_retry(udp_budget *budget, udp_send_result result);
void send_budget_reset(udp_budget *budget);
