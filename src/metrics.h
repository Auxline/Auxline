// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media.h"
enum metric_phase { metric_resolve, metric_first_audio, metric_seek };
void metric_resolved(size_t source, media_result status);
void metric_load(size_t source, media_result status, load_kind kind, uint32_t error);
void metric_play(size_t source);
void metric_end(unsigned reason);
void metric_fault(unsigned domain, uint32_t error);
void metric_drop(void);
void metric_time(enum metric_phase phase, uint64_t elapsed_ms);
size_t metric_source(strview name);
bool metrics_write(char *body, size_t cap, size_t *len);
