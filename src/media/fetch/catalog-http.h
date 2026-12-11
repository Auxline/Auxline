// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../internal/error.h"
#include "../internal/media-input.h"
bool http_scheme(strview identifier);
bool http_id_valid(strview identifier);
media_result http_open_error(media_error_view *error, iorc status, const char *detail);
media_result http_load_track(strview identifier, cancel_token *cancel, trackref *track, media_error_view *error);
