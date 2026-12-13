// SPDX-License-Identifier: Apache-2.0
#include "heartbeat.h"
#include "../timing.h"
#include <string.h>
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
