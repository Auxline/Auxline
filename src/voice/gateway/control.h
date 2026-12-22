// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include <stddef.h>
typedef struct { uint32_t attempts_in_row; } reconnect_wait;
void backoff_attempt(reconnect_wait *backoff);
uint32_t retry_delay_s(const reconnect_wait *backoff);
void backoff_reset(reconnect_wait *backoff);
bool close_stops_retry(uint16_t code);
[[nodiscard]] const char *voice_close_reason(uint16_t code);
typedef struct {
 int64_t expires_at_ns;
 bool active;
} handshake_end;
typedef struct {
 int64_t nonce;
 int64_t sent_at_ns;
} heartbeat_pending;
typedef struct {
 heartbeat_pending pending[2];
 size_t count;
 int64_t last_sent;
 bool has_last_sent;
} heartbeat_watch;
void handshake_begin(handshake_end *deadline, int64_t now_ns);
void handshake_reset(handshake_end *deadline);
bool handshake_late(const handshake_end *deadline, int64_t now_ns);
bool heartbeat_ok(const heartbeat_watch *watchdog);
int64_t heartbeat_nonce(const heartbeat_watch *watchdog, int64_t now_ms);
void heartbeat_sent(heartbeat_watch *watchdog, int64_t nonce, int64_t now_ns);
bool heartbeat_ack(heartbeat_watch *watchdog, int64_t nonce, int64_t now_ns, int64_t *rtt_ms);
void heartbeat_reset(heartbeat_watch *watchdog);
typedef struct {
 uint16_t last;
 bool initialized;
} seq_tracker;
void seq_reset(seq_tracker *tracker);
bool seq_observe(seq_tracker *tracker, uint16_t sequence, bool *gap);
int sequence_ack(const seq_tracker *tracker);
