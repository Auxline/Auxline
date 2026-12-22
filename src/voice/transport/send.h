// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "state.h"
#include "../timing.h"
void voice_send_frames(voiceconn *transport, int64_t now_ns, int64_t *queued_by_ns);
bool queue_speaking(voiceconn *transport, bool speaking, gateway_control control);
void wake_serve(voiceconn *transport);
void voice_link_notify(voiceconn *transport);
void request_retry(voiceconn *transport, voiceretry failure);
