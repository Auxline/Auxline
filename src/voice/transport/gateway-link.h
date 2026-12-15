// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "transport-state.h"
#include "../gateway/payload.h"
bool queue_payload(VoiceTransport *transport, payload_status status, const uint8_t *payload, size_t payload_length, gateway_control control);
bool gateway_ctx_create(VoiceTransport *transport);
void gateway_ctx_free(VoiceTransport *transport);
void gateway_open(VoiceTransport *transport);
void gateway_serve(VoiceTransport *transport, bool *drain_pending);
void voice_publish(VoiceTransport *transport);
void reset_gateway(VoiceTransport *transport);
void reset_conn(VoiceTransport *transport);
void voice_schedule_retry(VoiceTransport *transport, voice_retry_error failure);
void gateway_on_json(VoiceTransport *transport, const uint8_t *bytes, size_t length);
void gateway_on_binary(VoiceTransport *transport, const uint8_t *bytes, size_t length);
