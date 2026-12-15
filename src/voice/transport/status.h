// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "voice.h"
#include <stdatomic.h>
#include <threads.h>
typedef struct voicestore {
 mtx_t mutex;
 atomic_uint_fast64_t revision;
 voice_status_snapshot snapshot;
} voicestore;
void status_init(voicestore *store);
void status_free(voicestore *store);
void status_start_conn(voicestore *store);
void publish_voice_status(voicestore *store, bool connected, bool ready, bool awaiting_dave, int64_t ping_ms, bool reconnecting, voice_retry_error last_failure,
                          uint16_t close_code);
bool status_load(const voicestore *store, voice_status_snapshot *snapshot, uint64_t *revision);
