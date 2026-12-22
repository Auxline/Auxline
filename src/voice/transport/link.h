// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "state.h"
bool queue_payload(voiceconn *transport, const char *payload, int length, gateway_control control);
bool gateway_ctx_create(voiceconn *transport);
void gateway_ctx_free(voiceconn *transport);
void gateway_open(voiceconn *transport);
void gateway_serve(voiceconn *transport, bool *drain_pending);
void voice_publish(voiceconn *transport);
void reset_gateway(voiceconn *transport);
void reset_conn(voiceconn *transport);
void voice_retry(voiceconn *transport, voiceretry failure);
void gateway_on_json(voiceconn *transport, const uint8_t *bytes, size_t length);
void gateway_on_binary(voiceconn *transport, const uint8_t *bytes, size_t length);
