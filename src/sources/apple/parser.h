// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/results.h"
#include <yyjson.h>
typedef enum apple_kind : uint8_t { apple_song = 1, apple_album = 2, apple_playlist = 3 } apple_kind;
typedef struct apple_resource {
 uint32_t kind;
 strview storefront;
 strview identifier;
} apple_resource;
bool apple_parse_resource(strview identifier, apple_resource *resource);
media_result apple_parse_catalog(yyjson_doc *document, const apple_resource *resource, results_builder **out, media_error_view *error);
