// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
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
bool heartbeat_sent(heartbeat_watch *watchdog, int64_t nonce, int64_t now_ns);
bool heartbeat_ack(heartbeat_watch *watchdog, int64_t nonce, int64_t now_ns, int64_t *rtt_ms);
void heartbeat_reset(heartbeat_watch *watchdog);
