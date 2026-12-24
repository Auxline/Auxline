// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media/fetch/results.h"
#include "protocol/writer.h"
enum metricphase { metricresolve, metricfirst, metricseek };
void metricload(size_t source, mediastatus status, loadkind kind);
void metricplay(strview source);
void metricend(unsigned reason);
void metricfault(mediastatus why);
void metricdrop(void);
void metrictime(enum metricphase phase, int64_t ms);
void putmetrics(json *b);
