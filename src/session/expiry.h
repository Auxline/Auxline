// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "store.h"
#include <string.h>
typedef struct sess {
 strview id;
 strview user_id;
 sess_settings settings;
 bool connected;
 uint64_t dropped_at;
 uint64_t deadline;
 size_t heap_index;
 plr **players;
 size_t player_count;
 size_t player_capacity;
 struct sess *next;
 char keys[];
} sess;
struct Registry {
 size_t capacity;
 size_t bucket_count;
 sess **expiries;
 size_t expiry_count;
 size_t session_count;
 size_t player_count;
 size_t playing_count;
 uint64_t next_track_gen;
 uint64_t next_src_rev;
 uint64_t next_voice_gen;
 sess *buckets[];
};
static inline int text_compare(strview a, strview b) {
 size_t common = a.size < b.size ? a.size : b.size;
 int result = common != 0 ? memcmp(a.data, b.data, common) : 0;
 return result != 0 ? result : a.size < b.size ? -1 : a.size > b.size ? 1 : 0;
}
uint64_t expires_at(uint64_t dropped_at, int64_t timeout_seconds);
void expiry_remove(Registry *registry, sess *session);
void expiry_insert(Registry *registry, sess *session);
