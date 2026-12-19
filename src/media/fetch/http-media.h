// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../internal/media-input.h"
#include "text.h"
#include <stddef.h>
#include <stdint.h>
iorc http_source_open(strview url, uint64_t expected_size, bool immutable, bool progressive, media_input **out);
iorc http_stream_open(const char *url, size_t url_length, cancel_token *cancel, uint64_t deadline_mono_ns, media_input **out);
