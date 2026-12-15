// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "voice.h"
VoiceWakeSignal *wake_create(void (*ready)(VoiceWakeSignal *), void *context);
void *wake_ctx(const VoiceWakeSignal *signal);
void wake_unbind(VoiceWakeSignal *signal);
uint64_t wake_gen(const VoiceWakeSignal *signal);
bool wake_arm(VoiceWakeSignal *signal, uint64_t generation);
void wake_disarm(VoiceWakeSignal *signal);
bool wake_retain(VoiceWakeSignal *signal);
