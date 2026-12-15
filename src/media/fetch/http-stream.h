// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../internal/media-input.h"
iorc stream_src_open(const char *url, size_t url_length, cancel_token *cancel, uint64_t deadline_mono_ns, size_t *meta_interval, media_input **out);
