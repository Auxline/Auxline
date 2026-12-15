// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
static constexpr size_t yt_auth_cap = 4096;
media_result yt_login(char **token, media_error_view *error);
bool yt_set_token(strview token);
media_result yt_authorization(char header[yt_auth_cap], media_error_view *error);
