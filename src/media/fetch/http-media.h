// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../internal/media-input.h"
#include <stddef.h>
#include <stdint.h>
iorc http_source_open(const char *url, size_t url_length, bool want_size_known, uint64_t expected_size, bool immutable, bool progressive, media_input **out);
iorc hls_src_open(const char *url, size_t url_length, cancel_token *cancel, uint64_t deadline_mono_ns, media_input **out);
