// SPDX-License-Identifier: Apache-2.0
#include "youtube.h"
#include <stdio.h>
bool ytisid(strview id) {
 for(size_t i = 0; i < id.size; ++i)
  if(!asciialnum((unsigned char)id.data[i]) && id.data[i] != '_' && id.data[i] != '-') return false;
 return id.size == 11;
}
strview yttext(yyjson_val *node, char out[1024]) {
 const strview plain = jsonfield(node, "simpleText");
 size_t used = 0, i, n;
 yyjson_val *run;
 if(plain.size) return plain;
 yyjson_arr_foreach(yyjson_obj_get(node, "runs"), i, n, run) {
  const strview part = jsonfield(run, "text");
  if(part.size > 1024 - used) break;
  memcpy(out + used, part.data, part.size);
  used += part.size;
 }
 return (strview){out, used};
}
strview ytbullet(strview *rest) {
 const strview tail = after(*rest, "•"), part = tail.data ? (strview){rest->data, (size_t)(tail.data - rest->data) - 3} : *rest;
 *rest = tail;
 return texttrim(part);
}
strview ytimage(yyjson_val *node) { return jsonfield(yyjson_arr_get_last(yyjson_obj_get(node, "thumbnails")), "url"); }
int64_t ytclock(strview text) {
 int64_t total = 0;
 for(int i = 0; i < 3 && text.size; ++i) {
  const strview part = textsplit(&text, ':');
  uint64_t n;
  if(!asciiuint(part.data, part.size, 10, 1'000'000, &n)) return 0;
  total = total * 60 + (int64_t)n;
 }
 return total * 1000;
}
bool ytfinite(yyjson_val *node) {
 static const char *const flags[] = {"isLive", "isLiveNow", "isUpcoming", "isPostLiveDvr", "isLiveContent", "upcomingEventData"};
 for(size_t i = 0; i < _Countof(flags); ++i) {
  yyjson_val *flag = yyjson_obj_get(node, flags[i]);
  if(flag && !yyjson_is_false(flag)) return false;
 }
 return !yyjson_is_false(yyjson_obj_get(node, "isPlayable"));
}
bool ytvideo(yyjson_val *node, song *t) {
 char text[1024];
 *t = (song){.id = jsonfield(node, "videoId"), .artwork = ytimage(yyjson_obj_get(node, "thumbnail"))};
 t->title = yttext(yyjson_obj_get(node, "title"), t->titletext);
 t->author = yttext(yyjson_obj_get(node, "shortBylineText"), t->authortext);
 if(!t->author.size) t->author = textfrom("unknown artist");
 t->length_ms = ytclock(yttext(yyjson_obj_get(node, "lengthText"), text));
 if(!t->length_ms) t->length_ms = ytclock(jsonfield(node, "lengthSeconds"));
 size_t i, n;
 yyjson_val *item;
 yyjson_arr_foreach(yyjson_obj_get(node, "thumbnailOverlays"), i, n, item) if(!t->length_ms) t->length_ms =
 ytclock(yttext(dig(item, "thumbnailOverlayTimeStatusRenderer", "text"), text));
 return t->length_ms && ytisid(t->id) && ytfinite(node);
}
bool ytlockup(yyjson_val *node, song *t) {
 yyjson_val *meta = dig(node, "metadata", "lockupMetadataViewModel"), *thumb = dig(node, "contentImage", "thumbnailViewModel"), *item, *part;
 size_t i, n, j, m, used = 0;
 *t = (song){.id = jsonfield(node, "contentId"),
             .title = jsonfield(yyjson_obj_get(meta, "title"), "content"),
             .artwork = jsonfield(yyjson_arr_get_last(dig(thumb, "image", "sources")), "url")};
 yyjson_arr_foreach(yyjson_obj_get(thumb, "overlays"), i, n, item) {
  yyjson_val *badges = dig(item, "thumbnailBottomOverlayViewModel", "badges");
  if(!badges) badges = dig(item, "thumbnailOverlayBadgeViewModel", "thumbnailBadges");
  yyjson_arr_foreach(badges, j, m, part) if(!t->length_ms) t->length_ms = ytclock(jsonfield(yyjson_obj_get(part, "thumbnailBadgeViewModel"), "text"));
 }
 yyjson_val *first = yyjson_obj_get(yyjson_arr_get_first(dig(meta, "metadata", "contentMetadataViewModel", "metadataRows")), "metadataParts");
 yyjson_arr_foreach(first, i, n, item) addname(t->authortext, &used, jsonfield(yyjson_obj_get(item, "text"), "content"));
 t->author = used ? (strview){t->authortext, used} : textfrom("unknown artist");
 return t->length_ms && ytisid(t->id) && textis(jsonfield(node, "contentType"), "LOCKUP_CONTENT_TYPE_VIDEO");
}
bool ytadd(src *s, const song *t) {
 char uri[64];
 snprintf(uri, sizeof(uri), "https://%s.youtube.com/watch?v=%.*s", t->music ? "music" : "www", (int)t->id.size, t->id.data);
 return addsong(
 s,
 (trackref){.identifier = t->id, .uri = textfrom(uri), .title = t->title, .author = t->author, .length_ms = t->length_ms, .position_ms = t->position_ms, .artworkurl = t->artwork});
}
yyjson_val *ytfind(yyjson_val *node, const char *key) {
 yyjson_val *hit = yyjson_obj_get(node, key), *item, *name;
 size_t i, n;
 if(yyjson_is_arr(node)) {
  yyjson_arr_foreach(node, i, n, item) if(!hit) hit = ytfind(item, key);
 } else {
  yyjson_obj_foreach(node, i, n, name, item) if(!hit) hit = ytfind(item, key);
 }
 return hit;
}
yyjson_val *yttab(yyjson_val *tabs) {
 size_t i, n;
 yyjson_val *item;
 yyjson_arr_foreach(tabs, i, n, item) {
  yyjson_val *tab = yyjson_obj_get(item, "tabRenderer");
  if(n == 1 || yyjson_is_true(yyjson_obj_get(tab, "selected"))) return yyjson_obj_get(tab, "content");
 }
 return nullptr;
}
