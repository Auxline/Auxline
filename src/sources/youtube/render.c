// SPDX-License-Identifier: Apache-2.0
#include "shared.h"
static strview last_artwork(yyjson_val *list) {
 const size_t count = yyjson_arr_size(list);
 if(count > 1000) return (strview){};
 for(size_t i = count; i > 0; --i) {
  const strview url = json_field(yyjson_arr_get(list, i - 1), "url");
  if(yt_https_url(url)) return url;
 }
 return (strview){};
}
strview yt_thumbnail(yyjson_val *node) { return last_artwork(yyjson_obj_get(node, "thumbnails")); }
trackref yt_track(strview id, strview title, strview author, int64_t length, strview artwork, bool music, char uri[64]) {
 const strview prefix = music ? text_from("https://music.youtube.com/watch?v=") : text_from("https://www.youtube.com/watch?v=");
 memcpy(uri, prefix.data, prefix.size);
 memcpy(uri + prefix.size, id.data, id.size);
 const size_t size = prefix.size + id.size;
 uri[size] = 0;
 return (trackref){.source_name = text_from("youtube"),
                   .identifier = id,
                   .title = title,
                   .author = author,
                   .uri = {uri, size},
                   .artwork_url = artwork,
                   .has_artwork_url = artwork.size != 0,
                   .length_ms = length,
                   .seekable = true};
}
strview yt_render_text(yyjson_val *node, char buffer[1024]) {
 strview direct = json_field(node, "simpleText");
 if(label_valid(direct, 1024)) return direct;
 yyjson_val *runs = yyjson_obj_get(node, "runs");
 size_t used = 0;
 yyjson_arr_iter iter = yyjson_arr_iter_with(runs);
 yyjson_val *run;
 while((run = yyjson_arr_iter_next(&iter))) {
  const strview part = json_field(run, "text");
  if(!part.data || part.size > 1024U - used) return (strview){};
  memcpy(buffer + used, part.data, part.size);
  used += part.size;
 }
 return (strview){buffer, used};
}
int64_t yt_render_duration(strview v) {
 if(!v.size || v.size > 12) return 0;
 size_t i = 0;
 int64_t n = 0;
 while(i < v.size && ascii_digit((unsigned char)v.data[i])) n = n * 10 + v.data[i++] - '0';
 if(!i || i > 7) return 0;
 return yt_clock_tail(v, i, &n) && n <= yt_max_ms / 1000 ? n * 1000 : 0;
}
bool yt_clock_tail(strview v, size_t i, int64_t *seconds) {
 unsigned parts = 0;
 while(i < v.size) {
  if(++parts > 2 || v.size - i < 3 || v.data[i] != ':' || v.data[i + 1] < '0' || v.data[i + 1] > '5' || v.data[i + 2] < '0' || v.data[i + 2] > '9') return false;
  *seconds = *seconds * 60 + (v.data[i + 1] - '0') * 10 + v.data[i + 2] - '0';
  i += 3;
 }
 return true;
}
bool yt_finite_renderer(yyjson_val *node) {
 static const char *const flags[] = {"isLive", "isLiveNow", "isUpcoming", "isPostLiveDvr", "isLiveContent"};
 for(size_t i = 0; i < _Countof(flags); ++i) {
  yyjson_val *v = yyjson_obj_get(node, flags[i]);
  if(v && !yyjson_is_false(v)) return false;
 }
 yyjson_val *playable = yyjson_obj_get(node, "isPlayable");
 if((playable && !yyjson_is_true(playable)) || yyjson_obj_get(node, "upcomingEventData")) return false;
 yyjson_val *badges = yyjson_obj_get(node, "badges"), *overlays = yyjson_obj_get(node, "thumbnailOverlays");
 if((badges && !yyjson_is_arr(badges)) || (overlays && !yyjson_is_arr(overlays))) return false;
 for(size_t i = 0; i < yyjson_arr_size(badges); ++i) {
  const strview style = json_field(yyjson_obj_get(yyjson_arr_get(badges, i), "metadataBadgeRenderer"), "style");
  if(text_is(style, "BADGE_STYLE_TYPE_LIVE_NOW") || text_is(style, "BADGE_STYLE_TYPE_UPCOMING")) return false;
 }
 for(size_t i = 0; i < yyjson_arr_size(overlays); ++i) {
  const strview style = json_field(yyjson_obj_get(yyjson_arr_get(overlays, i), "thumbnailOverlayTimeStatusRenderer"), "style");
  if(text_is(style, "LIVE") || text_is(style, "UPCOMING")) return false;
 }
 return true;
}
bool yt_endpoint_matches(yyjson_val *endpoint, strview id) {
 if(!endpoint) return true;
 if(!yyjson_is_obj(endpoint)) return false;
 yyjson_val *watch = yyjson_obj_get(endpoint, "watchEndpoint");
 if(!watch) return true;
 return yyjson_is_obj(watch) && yt_identity_matches(watch, "videoId", id);
}
bool yt_video_renderer(yyjson_val *node, trackref *track, char title[1024], char author[1024], char uri[64]) {
 const strview id = json_field(node, "videoId");
 if(!yt_video_id_ok(id) || !yt_finite_renderer(node) || !yt_endpoint_matches(yyjson_obj_get(node, "navigationEndpoint"), id)) return false;
 yyjson_val *title_node = yyjson_obj_get(node, "title");
 yyjson_val *runs = yyjson_obj_get(title_node, "runs");
 for(size_t i = 0; i < yyjson_arr_size(runs); ++i)
  if(!yt_endpoint_matches(yyjson_obj_get(yyjson_arr_get(runs, i), "navigationEndpoint"), id)) return false;
 const strview t = yt_render_text(title_node, title);
 strview a = yt_render_text(yyjson_obj_get(node, "ownerText"), author);
 if(!label_valid(a, 1024)) a = yt_render_text(yyjson_obj_get(node, "shortBylineText"), author);
 if(!label_valid(a, 1024)) a = yt_render_text(yyjson_obj_get(node, "longBylineText"), author);
 char duration[1024];
 int64_t length = yt_render_duration(yt_render_text(yyjson_obj_get(node, "lengthText"), duration));
 if(!length) length = yt_seconds_ms(json_field(node, "lengthSeconds"));
 if(!length) {
  yyjson_val *overlays = yyjson_obj_get(node, "thumbnailOverlays");
  for(size_t i = 0; i < yyjson_arr_size(overlays) && !length; ++i) {
   yyjson_val *o = yyjson_obj_get(yyjson_arr_get(overlays, i), "thumbnailOverlayTimeStatusRenderer");
   strview style = json_field(o, "style");
   if(!style.size || text_is(style, "DEFAULT")) length = yt_render_duration(yt_render_text(yyjson_obj_get(o, "text"), duration));
  }
 }
 if(!label_valid(t, 1024) || !length) return false;
 if(!label_valid(a, 1024)) a = text_from("unknown artist");
 *track = yt_track(id, t, a, length, yt_thumbnail(yyjson_obj_get(node, "thumbnail")), false, uri);
 return true;
}
static strview channel_label(yyjson_val *text) {
 yyjson_val *commands = yyjson_obj_get(text, "commandRuns");
 for(size_t i = 0; i < yyjson_arr_size(commands); ++i) {
  yyjson_val *command = yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(commands, i), "onTap"), "innertubeCommand");
  strview channel = json_field(yyjson_obj_get(command, "browseEndpoint"), "browseId");
  if(channel.size == 24 && !memcmp(channel.data, "UC", 2)) return json_field(text, "content");
 }
 return (strview){};
}
bool yt_lockup_renderer(yyjson_val *node, trackref *track, char author[1024], char uri[64]) {
 const strview id = json_field(node, "contentId");
 if(!yt_video_id_ok(id) || !text_is(json_field(node, "contentType"), "LOCKUP_CONTENT_TYPE_VIDEO") || !yt_finite_renderer(node)) return false;
 yyjson_val *command = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(node, "rendererContext"), "commandContext"), "onTap"), "innertubeCommand");
 if(!yt_endpoint_matches(command, id)) return false;
 yyjson_val *meta = yyjson_obj_get(yyjson_obj_get(node, "metadata"), "lockupMetadataViewModel");
 yyjson_val *thumb = yyjson_obj_get(yyjson_obj_get(node, "contentImage"), "thumbnailViewModel");
 yyjson_val *overlays = yyjson_obj_get(thumb, "overlays");
 int64_t length = 0;
 for(size_t i = 0; i < yyjson_arr_size(overlays); ++i) {
  yyjson_val *o = yyjson_arr_get(overlays, i);
  yyjson_val *groups[] = {yyjson_obj_get(yyjson_obj_get(o, "thumbnailBottomOverlayViewModel"), "badges"),
                          yyjson_obj_get(yyjson_obj_get(o, "thumbnailOverlayBadgeViewModel"), "thumbnailBadges")};
  for(size_t g = 0; g < _Countof(groups); ++g) {
   for(size_t j = 0; j < yyjson_arr_size(groups[g]); ++j) {
    yyjson_val *badge = yyjson_obj_get(yyjson_arr_get(groups[g], j), "thumbnailBadgeViewModel");
    const strview style = json_field(badge, "badgeStyle"), label = json_field(badge, "text");
    if(text_is(style, "THUMBNAIL_OVERLAY_BADGE_STYLE_LIVE") || text_is(style, "THUMBNAIL_OVERLAY_BADGE_STYLE_UPCOMING") || text_is_ci(label, "upcoming")) return false;
    if(!length && label.size && memchr(label.data, ':', label.size)) length = yt_render_duration(label);
   }
  }
 }
 const strview title = json_field(yyjson_obj_get(meta, "title"), "content");
 if(!length || !label_valid(title, 1024)) return false;
 yyjson_val *rows = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(meta, "metadata"), "contentMetadataViewModel"), "metadataRows");
 strview a = {};
 for(size_t i = 0; i < yyjson_arr_size(rows) && !a.size; ++i) {
  yyjson_val *parts = yyjson_obj_get(yyjson_arr_get(rows, i), "metadataParts");
  for(size_t j = 0; j < yyjson_arr_size(parts); ++j) {
   a = channel_label(yyjson_obj_get(yyjson_arr_get(parts, j), "text"));
   if(label_valid(a, 1024)) break;
   a = (strview){};
  }
 }
 if(!a.size) {
  yyjson_val *parts = yyjson_obj_get(yyjson_arr_get(rows, 0), "metadataParts");
  size_t used = 0;
  if(yyjson_arr_size(parts) <= 1000) {
   for(size_t i = 0; i < yyjson_arr_size(parts); ++i) {
    strview part = json_field(yyjson_obj_get(yyjson_arr_get(parts, i), "text"), "content");
    if(!label_valid(part, 1024)) continue;
    if(part.size + (used ? 1 : 0) > 1024U - used) break;
    if(used) author[used++] = ' ';
    memcpy(author + used, part.data, part.size);
    used += part.size;
   }
  }
  a = (strview){author, used};
 }
 if(!label_valid(a, 1024)) a = text_from("unknown artist");
 *track = yt_track(id, title, a, length, last_artwork(yyjson_obj_get(yyjson_obj_get(thumb, "image"), "sources")), false, uri);
 return true;
}
bool yt_identity_matches(yyjson_val *node, const char *key, strview id) {
 yyjson_val *value = yyjson_obj_get(node, key);
 return !value || text_equal(json_text(value), id);
}
