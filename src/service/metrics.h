// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/fetch/results.h"
#include "../protocol/writer.h"
enum metphase { metresolve, metfirst, metseek };
void metload(size_t source, mstatus status, loadkind kind);
void metplay(strview source);
void metend(unsigned reason);
void metfault(mstatus why);
void metdrop(void);
void mettime(enum metphase phase, int64_t ms);
void putmet(json *b);
