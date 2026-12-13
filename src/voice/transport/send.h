// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "transport-state.h"
#include "../timing.h"
void voice_send_frames(VoiceTransport *transport, int64_t now_ns, int64_t *queued_by_ns);
bool queue_speaking(VoiceTransport *transport, bool speaking, gateway_control control);
void wake_serve(VoiceTransport *transport);
void voice_link_notify(VoiceTransport *transport);
void request_retry(VoiceTransport *transport, voice_retry_error failure);
