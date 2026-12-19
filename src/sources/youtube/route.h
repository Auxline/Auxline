// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
typedef struct sources_route {
 load_kind type;
 strview video, list, query, artist_id;
 int64_t position;
 bool has_position;
 bool valid;
 bool encoded_query;
 bool music;
 bool album;
 bool related;
 bool artist;
 bool radio;
} sources_route;
bool route_parse(strview identifier, sources_route *out);
bool route_decode_param(strview raw, char *buffer, size_t capacity, strview *out);
