// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "ascii.h"
#include "resource.h"
#include "catalog-limits.h"
#include "../html.h"
#include "../../media/fetch/labels.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
static strview next_tag(strview *body, const char *opening) {
 const char *p = html_find(*body, opening);
 if(!p) return (strview){};
 const char *end = body->data + body->size;
 const char *q = p;
 char quote = 0;
 for(; q < end; ++q) {
  if(quote) {
   if(*q == quote) quote = 0;
  } else if(*q == '"' || *q == '\'') quote = *q;
  else if(*q == '>') break;
 }
 if(q == end) return (strview){};
 *body = (strview){q + 1, (size_t)(end - q - 1)};
 return (strview){p, (size_t)(q - p + 1)};
}
static strview attribute(strview tag, const char *key) {
 if(!tag.size) return (strview){};
 const char *p = tag.data + 1, *end = tag.data + tag.size - 1;
 while(p < end && !isspace((unsigned char)*p)) ++p;
 while(p < end) {
  while(p < end && isspace((unsigned char)*p)) ++p;
  const char *name = p;
  while(p < end && !isspace((unsigned char)*p) && *p != '=') ++p;
  strview n = {name, (size_t)(p - name)};
  while(p < end && isspace((unsigned char)*p)) ++p;
  if(p == end || *p != '=') continue;
  ++p;
  while(p < end && isspace((unsigned char)*p)) ++p;
  if(p == end || (*p != '"' && *p != '\'')) return (strview){};
  char quote = *p++;
  const char *value = p;
  while(p < end && *p != quote) ++p;
  if(p == end) return (strview){};
  if(text_is(n, key)) return (strview){value, (size_t)(p - value)};
  ++p;
 }
 return (strview){};
}
static int64_t duration(strview v, bool iso) {
 size_t i = iso ? 2 : 0;
 if(iso && !text_starts(v, "PT")) return 0;
 int64_t seconds = 0, part = 0;
 bool digits = false;
 for(; i < v.size; ++i) {
  char c = v.data[i];
  if(ascii_digit((unsigned char)c)) {
   if(part > 8'640'000) return 0;
   part = part * 10 + c - '0';
   digits = true;
   continue;
  }
  if(!digits) return 0;
  if(iso) {
   int64_t multiplier = c == 'H' ? 3600 : c == 'M' ? 60 : c == 'S' ? 1 : 0;
   if(!multiplier) return 0;
   seconds += part * multiplier;
  } else {
   if(c != ':' || part > 8'640'000) return 0;
   seconds = (seconds + part) * 60;
  }
  if(seconds > 8'640'000) return 0;
  part = 0;
  digits = false;
 }
 if(iso ? digits : !digits) return 0;
 if(!iso) seconds += part;
 return seconds > 0 && seconds <= 8'640'000 ? seconds * 1000 : 0;
}
typedef struct album_artist {
 strview id;
 strview name;
} album_artist;
static constexpr size_t amazon_image_bytes = 8192;
static size_t album_artists(strview html, album_artist *artists, size_t capacity) {
 strview tag;
 size_t count = 0;
 while(count < capacity && (tag = next_tag(&html, "<music-text-row ")).size) {
  const strview href = attribute(tag, "primary-href");
  strview name = attribute(tag, "secondary-text-2");
  if(!text_starts(href, "/tracks/") || href.size != 18 || !name.size) continue;
  strview id = {href.data + 8, 10};
  if(amazon_valid_id(id, false)) artists[count++] = (album_artist){id, name};
 }
 return count;
}
static bool public_vis(strview value) {
 static const char *const labels[] = {"PUBLIC", "PÚBLICO", "ÖFFENTLICH", "公開", "PUBBLICA", "PÚBLICA"};
 for(size_t i = 0; i < _Countof(labels); ++i)
  if(text_is(value, labels[i])) return true;
 return false;
}
static bool playlist_total(strview value, uint64_t *total) {
 size_t i = 0;
 uint64_t n = 0;
 while(i < value.size && ascii_digit((unsigned char)value.data[i])) {
  if(n > 1'000'000) return false;
  n = n * 10U + (unsigned)(value.data[i] - '0');
  ++i;
 }
 strview suffix = {value.data ? value.data + i : nullptr, value.size - i};
 if(!i || !text_starts(suffix, " SONG")) return false;
 *total = n;
 return true;
}
static bool read_track(yyjson_val *node, const amazon_resource *requested, amazon_resource *track) {
 return text_is(json_field(node, "@type"), "MusicRecording") && amazon_parse(json_field(node, "url"), track) && track->kind == amazon_track &&
        text_equal(track->host, requested->host);
}
static media_result append_song(results_builder *builder, yyjson_val *node, const amazon_resource *track, strview artist, strview fallback, strview image) {
 if(!artist.size && !text_is(fallback, "VARIOUS ARTISTS") && !text_is(fallback, "Various Artists")) artist = fallback;
 char title[1024];
 return amazon_append(builder, track, html_decode(json_field(node, "name"), title, sizeof(title)), artist, duration(json_field(node, "duration"), true), image,
                      json_field(node, "isrcCode"));
}
[[gnu::noinline]] static media_result parse_album_tracks(strview html, const amazon_resource *requested, yyjson_val *root, strview default_author, strview image,
                                                         results_builder *builder, size_t *scanned, uint64_t *total, bool *has_total) {
 yyjson_val *tracks = yyjson_obj_get(root, "track");
 const size_t size = yyjson_arr_size(tracks);
 if(!json_uint(yyjson_obj_get(root, "numTracks"), total)) *total = size;
 *has_total = true;
 const size_t collection_limit = collection_max < collection_cap ? collection_max : collection_cap;
 album_artist *artists = nullptr;
 size_t artist_count = 0;
 media_result status = result_ok;
 for(size_t i = 0; i < size && i < collection_limit && status == result_ok; ++i) {
  ++*scanned;
  yyjson_val *node = yyjson_arr_get(tracks, i);
  amazon_resource track;
  if(!read_track(node, requested, &track)) continue;
  strview artist = json_field(yyjson_obj_get(node, "byArtist"), "name");
  char row_artist[1024];
  if(!artist.size) {
   if(!artists) {
    artists = malloc(sizeof(*artists) * collection_limit);
    if(!artists) {
     status = result_oom;
     break;
    }
    artist_count = album_artists(html, artists, collection_limit);
   }
   for(size_t j = 0; j < artist_count; ++j) {
    if(text_equal(track.id, artists[j].id)) {
     artist = html_decode(artists[j].name, row_artist, sizeof(row_artist));
     break;
    }
   }
  }
  status = append_song(builder, node, &track, artist, default_author, image);
 }
 free(artists);
 return status;
}
[[gnu::noinline]] static media_result parse_playlist_tracks(strview html, strview header, const amazon_resource *requested, results_builder *builder, char *row_image,
                                                            size_t *scanned, uint64_t *total, bool *has_total) {
 media_result status = result_ok;
 const strview tertiary = attribute(header, "tertiary-text");
 if(requested->kind == amazon_user_list && !public_vis(tertiary)) return media_unsupported;
 if(requested->kind == amazon_playlist) *has_total = playlist_total(tertiary, total);
 strview cursor = html;
 strview tag;
 char row_title[1024], row_author[1024], href[512], url[768];
 while(status == result_ok && *scanned < collection_max && (tag = next_tag(&cursor, "<music-image-row ")).size) {
  strview link = html_decode(attribute(tag, "primary-href"), href, sizeof(href));
  if(!text_starts(link, "/albums/") && !text_starts(link, "/tracks/")) continue;
  const strview row_duration = attribute(tag, "duration");
  if(!row_duration.size) continue;
  ++*scanned;
  if(text_is(attribute(tag, "aria-disabled"), "true")) continue;
  const int n = snprintf(url, sizeof(url), "https://%.*s%.*s", (int)requested->host.size, requested->host.data, (int)link.size, link.data);
  amazon_resource track;
  if(n <= 0 || (size_t)n >= sizeof(url) || !amazon_parse((strview){url, (size_t)n}, &track) || track.kind != amazon_track) continue;
  status = amazon_append(builder, &track, html_decode(attribute(tag, "primary-text"), row_title, sizeof(row_title)),
                         html_decode(attribute(tag, "secondary-text-1"), row_author, sizeof(row_author)), duration(row_duration, false),
                         amazon_artwork(html_decode(attribute(tag, "image-src"), row_image, amazon_image_bytes)), (strview){});
 }
 return status;
}
[[gnu::noinline]] media_result amazon_parse_page(strview html, const amazon_resource *requested, results_builder **out, media_error_view *error) {
 strview cursor = html;
 strview tag;
 bool canonical = false;
 while((tag = next_tag(&cursor, "<link ")).size) {
  if(!text_is(attribute(tag, "rel"), "canonical")) continue;
  amazon_resource actual;
  canonical = amazon_parse(attribute(tag, "href"), &actual) && actual.kind == requested->kind && text_equal(actual.host, requested->host) && text_equal(actual.id, requested->id);
  break;
 }
 if(!canonical) return error_set(error, media_unsupported, error_no_source, "amazon music public resource is missing");
 char title_buffer[1024], author_buffer[1024];
 cursor = html;
 strview header = {};
 while((tag = next_tag(&cursor, "<music-detail-header ")).size)
  if(attribute(tag, "headline").size) {
   header = tag;
   break;
  }
 strview name = html_decode(attribute(header, "headline"), title_buffer, sizeof(title_buffer));
 strview author = html_decode(attribute(header, "primary-text"), author_buffer, sizeof(author_buffer));
 const bool single = requested->kind == amazon_track;
 const bool album = requested->kind == amazon_album;
 const strview image_attr = attribute(header, "image-src");
 const bool needs_image_buf = (!single && !album) || image_attr.size != 0;
 char *image_buffer = needs_image_buf ? malloc(amazon_image_bytes) : nullptr;
 if(needs_image_buf && !image_buffer) return result_oom;
 defer free(image_buffer);
 strview image = {};
 if((single || album) && image_attr.size) image = amazon_artwork(html_decode(image_attr, image_buffer, amazon_image_bytes));
 results_builder *builder = results_create(single ? load_track : load_playlist);
 if(!builder) return result_oom;
 media_result status = result_ok;
 size_t scanned = 0;
 uint64_t total = 0;
 bool has_total = false;
 if(single || album) {
  yyjson_doc *doc = json_parse(html_script_json(html, "type=\"application/ld+json\">"));
  yyjson_val *root = yyjson_doc_get_root(doc);
  amazon_resource identity;
  if(!text_is(json_field(root, "@type"), single ? "MusicRecording" : "MusicAlbum") || !amazon_parse(json_field(root, "url"), &identity) || identity.kind != requested->kind ||
     !text_equal(identity.host, requested->host) || !text_equal(identity.id, requested->id)) {
   status = media_unsupported;
  } else {
   strview default_author = json_field(yyjson_obj_get(root, "byArtist"), "name");
   if(!default_author.size) default_author = author;
   if(single) {
    ++scanned;
    amazon_resource track;
    if(read_track(root, requested, &track)) status = append_song(builder, root, &track, json_field(yyjson_obj_get(root, "byArtist"), "name"), default_author, image);
   } else {
    name = html_decode(json_field(root, "name"), title_buffer, sizeof(title_buffer));
    author = html_decode(json_field(yyjson_obj_get(root, "byArtist"), "name"), author_buffer, sizeof(author_buffer));
    status = parse_album_tracks(html, requested, root, default_author, image, builder, &scanned, &total, &has_total);
   }
  }
  yyjson_doc_free(doc);
 } else {
  status = parse_playlist_tracks(html, header, requested, builder, image_buffer, &scanned, &total, &has_total);
  if(status == result_ok && image_attr.size) image = amazon_artwork(html_decode(image_attr, image_buffer, amazon_image_bytes));
 }
 const size_t count = results_count(builder);
 if(status == result_ok && count && !single) {
  char url[256];
  collection_view collection = {.kind = album ? collection_album : collection_playlist, .source_name = {"amazonmusic", 11}, .identifier = requested->id};
  collection.artwork_url = image;
  if(label_valid(author, 1024)) collection.author = author;
  if(has_total) {
   collection.total_tracks = total;
   collection.has_total = true;
  }
  if(!label_valid(name, 1024) || !amazon_make_url(url, sizeof(url), requested, &collection.uri)) status = media_unsupported;
  else if(!results_set_collection(builder, name, &collection)) status = result_oom;
  else results_set_partial(builder, count < scanned || (has_total ? count < total : true));
 }
 if(status != result_ok || !count) {
  results_free(builder);
  return status == result_oom ? status : error_set(error, media_unsupported, error_no_matches, "amazon music public metadata is unavailable");
 }
 *out = builder;
 return result_ok;
}
