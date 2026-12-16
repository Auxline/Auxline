// SPDX-License-Identifier: Apache-2.0
#include "control.h"
#include "../timing.h"
#include <string.h>
void backoff_attempt(reconnect_wait *backoff) {
 if(backoff->attempts_in_row < 5) ++backoff->attempts_in_row;
}
uint32_t retry_delay_s(const reconnect_wait *backoff) {
 const uint32_t attempts = backoff->attempts_in_row;
 if(attempts >= 5) return 30;
 return 3U << (attempts ? attempts - 1U : 0U);
}
void backoff_reset(reconnect_wait *backoff) { *backoff = (reconnect_wait){}; }
bool close_stops_retry(uint16_t code) { return code == 4004 || code == 4014 || code == 4021 || code == 4022; }
const char *voice_close_reason(uint16_t code) {
 switch(code) {
 case 4001: return "unknown opcode";
 case 4002: return "failed to decode payload";
 case 4003: return "not authenticated";
 case 4004: return "authentication failed";
 case 4005: return "already authenticated";
 case 4006: return "session no longer valid";
 case 4009: return "session timeout";
 case 4011: return "server not found";
 case 4012: return "unknown protocol";
 case 4014: return "disconnected from channel";
 case 4015: return "voice server crashed";
 case 4016: return "unknown encryption mode";
 case 4017: return "dave protocol required";
 case 4020: return "bad request";
 case 4021: return "rate limited";
 case 4022: return "call terminated";
 }
 return "closed";
}
void handshake_begin(handshake_end *deadline, int64_t now_ns) {
 deadline->expires_at_ns = time_add_sat(now_ns, INT64_C(30'000'000'000));
 deadline->active = true;
}
void handshake_reset(handshake_end *deadline) {
 deadline->expires_at_ns = 0;
 deadline->active = false;
}
bool handshake_late(const handshake_end *deadline, int64_t now_ns) { return deadline->active && now_ns >= deadline->expires_at_ns; }
bool heartbeat_ok(const heartbeat_watch *watchdog) { return watchdog->count < 2; }
int64_t heartbeat_nonce(const heartbeat_watch *watchdog, int64_t now_ms) {
 if(!watchdog->has_last_sent) return now_ms < 0 ? 0 : now_ms;
 if(watchdog->last_sent == INT64_MAX) return INT64_MAX;
 const int64_t next = watchdog->last_sent + 1;
 return now_ms > next ? now_ms : next;
}
bool heartbeat_sent(heartbeat_watch *watchdog, int64_t nonce, int64_t now_ns) {
 if(!heartbeat_ok(watchdog) || nonce < 0 || (watchdog->has_last_sent && nonce <= watchdog->last_sent)) return false;
 watchdog->pending[watchdog->count++] = (heartbeat_pending){nonce, now_ns};
 watchdog->last_sent = nonce;
 watchdog->has_last_sent = true;
 return true;
}
bool heartbeat_ack(heartbeat_watch *watchdog, int64_t nonce, int64_t now_ns, int64_t *rtt_ms) {
 size_t match = 0;
 while(match < watchdog->count && watchdog->pending[match].nonce != nonce) ++match;
 if(match == watchdog->count) return false;
 *rtt_ms = time_diff_sat(now_ns, watchdog->pending[match].sent_at_ns) / INT64_C(1'000'000);
 for(size_t i = match + 1; i < watchdog->count; ++i) watchdog->pending[i - 1] = watchdog->pending[i];
 watchdog->pending[watchdog->count - 1] = (heartbeat_pending){};
 --watchdog->count;
 return true;
}
void heartbeat_reset(heartbeat_watch *watchdog) { *watchdog = (typeof(*watchdog)){}; }
void seq_reset(seq_tracker *tracker) { *tracker = (seq_tracker){}; }
bool seq_observe(seq_tracker *tracker, uint16_t sequence, bool *gap) {
 *gap = false;
 if(!tracker->initialized) {
  tracker->last = sequence;
  tracker->initialized = true;
  return true;
 }
 const uint16_t delta = (uint16_t)(sequence - tracker->last);
 if(!delta || delta >= UINT16_C(0x8000)) return false;
 *gap = delta > 1;
 tracker->last = sequence;
 return true;
}
int sequence_ack(const seq_tracker *tracker) { return tracker->initialized ? (int)tracker->last : -1; }
