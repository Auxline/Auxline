// SPDX-License-Identifier: Apache-2.0
#include "../metadata.h"
#include "fields.h"
#include "../search-internal.h"
#include <inttypes.h>
#include <stdio.h>
strview deezer_artwork(yyjson_val *metadata, bool album) {
 static const char *const covers[] = {"cover_xl", "cover_big", "cover_medium", "cover_small", "cover"};
 static const char *const pictures[] = {"picture_xl", "picture_big", "picture_medium", "picture_small", "picture"};
 const char *const *fields = album ? covers : pictures;
 for(size_t index = 0; index < _Countof(covers); ++index) {
  strview candidate;
  if(json_string_view(yyjson_obj_get(metadata, fields[index]), &candidate) && artwork_ok(candidate)) return candidate;
 }
 return text_view(nullptr, 0);
}
bool deezer_kind_matches(yyjson_val *metadata, strview expected) {
 yyjson_val *type = yyjson_obj_get(metadata, "type");
 return !type || text_equal(json_text(type), expected);
}
bool deezer_valid_id(strview id) {
 if(!id.size || id.size > 20 || id.data[0] == '0') return false;
 uint64_t value;
 return ascii_uint(id.data, id.size, 10, UINT64_MAX, &value);
}
bool deezer_item_id(yyjson_val *item, char buffer[21], strview *id) {
 yyjson_val *value = yyjson_obj_get(item, "id");
 const uint64_t number = yyjson_is_uint(value) ? yyjson_get_uint(value) : yyjson_get_sint(value) > 0 ? (uint64_t)yyjson_get_sint(value) : 0;
 if(!number) return false;
 const int written = snprintf(buffer, 21, "%" PRIu64, number);
 if(written <= 0 || written >= 21) return false;
 *id = text_view(buffer, (size_t)written);
 return true;
}
bool deezer_parse_track(yyjson_val *metadata, strview id, trackref *track, char uri[64], char isrc[13]) {
 if(!yyjson_is_obj(metadata) || !deezer_kind_matches(metadata, text_view("track", 5)) || yyjson_obj_get(metadata, "error")) return false;
 yyjson_val *readable = yyjson_obj_get(metadata, "readable");
 if(readable && !yyjson_is_true(readable)) return false;
 strview title;
 if(!search_label(yyjson_obj_get(metadata, "title"), &title)) return false;
 int64_t seconds = 0;
 if(!json_integer(yyjson_obj_get(metadata, "duration"), 1, INT64_C(8'640'000), &seconds)) return false;
 const int uri_length = snprintf(uri, 64, "https://www.deezer.com/track/%.*s", (int)id.size, id.data);
 if(uri_length <= 0 || uri_length >= 64) return false;
 *track = (trackref){.seekable = true,
                     .identifier = id,
                     .source_name = text_view("deezer", 6),
                     .title = title,
                     .author = text_view("unknown artist", sizeof("unknown artist") - 1),
                     .uri = text_view(uri, (size_t)uri_length),
                     .length_ms = seconds * 1000};
 strview name;
 if(search_label(yyjson_obj_get(yyjson_obj_get(metadata, "artist"), "name"), &name)) track->author = name;
 track->artwork_url = deezer_artwork(yyjson_obj_get(metadata, "album"), true);
 track->has_artwork_url = track->artwork_url.size != 0;
 search_set_isrc(track, yyjson_obj_get(metadata, "isrc"), isrc);
 return true;
}
