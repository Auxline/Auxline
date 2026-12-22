// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "voice.h"
voicewake *wake_create(void (*ready)(voicewake *, bool), void *context);
void *wake_ctx(const voicewake *signal);
void wake_unbind(voicewake *signal);
uint64_t wake_gen(const voicewake *signal);
bool wake_arm(voicewake *signal, uint64_t generation);
void wake_disarm(voicewake *signal);
void wake_retain(voicewake *signal);
