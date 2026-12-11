// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
struct sources_entry;
media_result catalog_match(const media_catalog *catalog, strview identifier, const struct sources_entry **out);
media_result catalog_load(media_catalog *catalog, const struct sources_entry *source, strview identifier, cancel_token *cancel, media_load_result **out, media_error_view *error);
