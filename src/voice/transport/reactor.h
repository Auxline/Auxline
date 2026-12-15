// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "voice.h"
bool on_reactor_thread(void);
bool reactor_submit(VoiceTransport *transport);
