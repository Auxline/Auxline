// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
#include "../codec/media-io.h"
#include <stddef.h>
#include <stdint.h>
media_result error_set(media_error_view *view, media_result status, media_error_code code, const char *detail);
media_result error_bad_media(media_error_view *view, const char *detail);
media_result error_access_denied(media_error_view *view, const char *detail);
media_result error_oom(media_error_view *view);
media_result demux_error(media_error_view *error, mediastatus status, const char *detail, bool metadata);
