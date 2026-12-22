// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "state.h"
[[gnu::visibility("hidden")]] void send_heartbeat(voiceconn *transport);
[[gnu::visibility("hidden")]] void voice_sync_ready(voiceconn *transport);
[[gnu::visibility("hidden")]] void refresh_speaking(voiceconn *transport);
[[gnu::visibility("hidden")]] bool voice_start_udp(voiceconn *transport, const char *host, size_t host_length, int port);
