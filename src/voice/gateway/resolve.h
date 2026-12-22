// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webcurl.h"
typedef struct voicedns voicedns;
[[nodiscard]] voicedns *resolve_start(const webcurl_url *url, webcurl_loop *loop);
webcurl_result resolve_poll(const voicedns *resolution, const webcurl_address **addresses, size_t *count);
void resolve_release(voicedns *resolution);
