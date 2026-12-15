// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "transport-state.h"
[[gnu::visibility("hidden")]] void send_heartbeat(VoiceTransport *transport);
[[gnu::visibility("hidden")]] void voice_sync_ready(VoiceTransport *transport);
[[gnu::visibility("hidden")]] void refresh_speaking(VoiceTransport *transport);
[[gnu::visibility("hidden")]] bool voice_start_udp(VoiceTransport *transport, const char *host, size_t host_length, int port);
