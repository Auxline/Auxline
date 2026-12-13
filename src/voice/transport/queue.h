// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../voice.h"
#include <stddef.h>
#include <stdint.h>
static constexpr size_t frameq_cap = 8;
typedef struct queuedframe {
 uint8_t *opus;
 uint32_t capacity;
 uint32_t opus_length;
 int64_t position_ms;
 bool observe;
} queuedframe;
typedef struct framequeue {
 queuedframe frames[frameq_cap];
 size_t head;
 size_t count;
 queuedframe spare;
 queuedframe *detached_slot;
} framequeue;
bool frameq_push(framequeue *queue, encoded_frame frame);
queuedframe frameq_pop(framequeue *queue);
void frameq_recycle(framequeue *queue, queuedframe frame);
bool frameq_drop(framequeue *queue);
void frameq_clear(framequeue *queue);
size_t frameq_count(const framequeue *queue);
