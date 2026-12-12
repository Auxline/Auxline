// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "client.h"
#include "../json.h"
#include "internal/error.h"
#include <string.h>
typedef enum amazon_kind { amazon_track, amazon_album, amazon_playlist, amazon_user_list } amazon_kind;
typedef struct amazon_resource {
 strview host;
 strview id;
 amazon_kind kind;
} amazon_resource;
bool amazon_valid_id(strview id, bool community);
bool amazon_parse(strview input, amazon_resource *r);
bool amazon_make_url(char *buffer, size_t capacity, const amazon_resource *r, strview *out);
strview amazon_artwork(strview value);
media_result amazon_append(results_builder *builder, const amazon_resource *r, strview title, strview author, int64_t length, strview image, strview isrc);
media_result amazon_parse_page(strview html, const amazon_resource *requested, results_builder **out, media_error_view *error);
