// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media/fetch/results.h"
#include "protocol/writer.h"
enum metricphase { metricresolve, metricfirst, metricseek };
void metricload(size_t source, mediastatus status, loadkind kind);
void metricplay(size_t source);
void metricend(unsigned reason);
void metricfault(bool voice, mediastatus why);
void metricdrop(void);
void metrictime(enum metricphase phase, int64_t ms);
size_t metricsrc(strview name);
void putmetrics(json *b);
