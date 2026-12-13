// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webcurl.h"
typedef struct VoiceResolve VoiceResolve;
[[nodiscard]] VoiceResolve *resolve_start(const webcurl_url *url, webcurl_loop *loop);
webcurl_result resolve_poll(const VoiceResolve *resolution, const webcurl_address **addresses, size_t *count);
void resolve_release(VoiceResolve *resolution);
