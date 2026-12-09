// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
#include <stddef.h>
#include <stdint.h>
void error_view_set(media_error_view *view, uint32_t code, const char *detail);
media_result error_set(media_error_view *view, media_result status, uint32_t code, const char *detail);
media_result error_bad_media(media_error_view *view, const char *detail);
media_result error_access_denied(media_error_view *view, const char *detail);
media_result error_oom(media_error_view *view);
