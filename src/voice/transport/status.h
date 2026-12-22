// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "voice.h"
#include <stdatomic.h>
#include <threads.h>
typedef struct voicestore {
 mtx_t mutex;
 atomic_uint_fast64_t revision;
 voicesnap snapshot;
} voicestore;
void status_init(voicestore *store);
void status_free(voicestore *store);
void status_start_conn(voicestore *store);
void pushvoice(voicestore *store, bool connected, bool ready, bool awaiting_dave, int64_t ping_ms, bool reconnecting, voiceretry last_failure, uint16_t close_code);
bool status_load(voicestore *store, voicesnap *snapshot, uint64_t *revision);
