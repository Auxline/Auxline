// SPDX-License-Identifier: Apache-2.0
#include "status.h"
#include <string.h>
void status_init(voicestore *store) {
 *store = (typeof(*store)){.snapshot.ping_ms = -1};
 mtx_init(&store->mutex, mtx_plain);
 atomic_init(&store->revision, 1);
}
void status_free(voicestore *store) {
 mtx_destroy(&store->mutex);
 *store = (typeof(*store)){};
}
void status_start_conn(voicestore *store) {
 mtx_lock(&store->mutex);
 uint64_t generation = store->snapshot.generation;
 if(generation != UINT64_MAX) ++generation;
 store->snapshot = (typeof(store->snapshot)){.generation = generation, .ping_ms = -1};
 atomic_fetch_add_explicit(&store->revision, 1, memory_order_release);
 mtx_unlock(&store->mutex);
}
void publish_voice_status(voicestore *store, bool connected, bool ready, bool awaiting_dave, int64_t ping_ms, bool reconnecting, voice_retry_error last_failure,
                          uint16_t close_code) {
 mtx_lock(&store->mutex);
 store->snapshot.connected = connected;
 store->snapshot.ready = ready;
 store->snapshot.awaiting_dave = awaiting_dave;
 store->snapshot.ping_ms = ping_ms;
 store->snapshot.reconnecting = reconnecting;
 store->snapshot.last_failure = last_failure;
 store->snapshot.close_code = close_code;
 atomic_fetch_add_explicit(&store->revision, 1, memory_order_release);
 mtx_unlock(&store->mutex);
}
bool status_load(const voicestore *store, voice_status_snapshot *snapshot, uint64_t *revision) {
 if(revision && *revision == atomic_load_explicit(&store->revision, memory_order_acquire)) return false;
 voicestore *mutable_store = (voicestore *)store;
 mtx_lock(&mutable_store->mutex);
 *snapshot = store->snapshot;
 if(revision) *revision = atomic_load_explicit(&store->revision, memory_order_relaxed);
 mtx_unlock(&mutable_store->mutex);
 return true;
}
