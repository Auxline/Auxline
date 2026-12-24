// SPDX-License-Identifier: Apache-2.0
#include "youtube.h"
#include <stdio.h>
bool ytisid(strview id) {
 for(size_t i = 0; i < id.size; ++i)
  if(!asciialnum((unsigned char)id.data[i]) && id.data[i] != '_' && id.data[i] != '-') return false;
 return id.size == 11;
}
strview yttext(jval *node, char out[1024]) {
 const strview plain = jsonfield(node, "simpleText");
 size_t used = 0, i, n;
 jval *run;
 if(plain.size) return plain;
 jarr_foreach(jget(node, "runs"), i, n, run) {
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
strview ytimage(jval *node) { return jsonfield(jlast(jget(node, "thumbnails")), "url"); }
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
bool ytfinite(jval *node) {
 static const char *const flags[] = {"isLive", "isLiveNow", "isUpcoming", "isPostLiveDvr", "upcomingEventData"};
 for(size_t i = 0; i < _Countof(flags); ++i) {
  jval *flag = jget(node, flags[i]);
  if(flag && !jisfalse(flag)) return false;
 }
 return !jisfalse(jget(node, "isPlayable"));
}
bool ytvideo(jval *node, song *t) {
 char text[1024];
 *t = (song){.id = jsonfield(node, "videoId"), .artwork = ytimage(jget(node, "thumbnail"))};
 t->title = yttext(jget(node, "title"), t->titletext);
 t->author = yttext(jget(node, "shortBylineText"), t->authortext);
 if(!t->author.size) t->author = textfrom("unknown artist");
 t->length_ms = ytclock(yttext(jget(node, "lengthText"), text));
 if(!t->length_ms) t->length_ms = ytclock(jsonfield(node, "lengthSeconds"));
 size_t i, n;
 jval *item;
 jarr_foreach(jget(node, "thumbnailOverlays"), i, n, item)
  if(!t->length_ms) t->length_ms = ytclock(yttext(dig(item, "thumbnailOverlayTimeStatusRenderer", "text"), text));
 return t->length_ms && ytisid(t->id) && ytfinite(node);
}
bool ytlockup(jval *node, song *t) {
 jval *meta = dig(node, "metadata", "lockupMetadataViewModel"), *thumb = dig(node, "contentImage", "thumbnailViewModel"), *item, *part;
 size_t i, n, j, m, used = 0;
 *t = (song){.id = jsonfield(node, "contentId"), .title = jsonfield(jget(meta, "title"), "content"), .artwork = jsonfield(jlast(dig(thumb, "image", "sources")), "url")};
 jarr_foreach(jget(thumb, "overlays"), i, n, item) {
  jval *badges = dig(item, "thumbnailBottomOverlayViewModel", "badges");
  if(!badges) badges = dig(item, "thumbnailOverlayBadgeViewModel", "thumbnailBadges");
  jarr_foreach(badges, j, m, part)
   if(!t->length_ms) t->length_ms = ytclock(jsonfield(jget(part, "thumbnailBadgeViewModel"), "text"));
 }
 jval *first = jget(jfirst(dig(meta, "metadata", "contentMetadataViewModel", "metadataRows")), "metadataParts");
 jarr_foreach(first, i, n, item) addname(t->authortext, &used, jsonfield(jget(item, "text"), "content"));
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
jval *ytfind(jval *node, const char *key) {
 jval *hit = jget(node, key), *item, *name;
 size_t i, n;
 if(jisarr(node)) {
  jarr_foreach(node, i, n, item)
   if(!hit) hit = ytfind(item, key);
 } else {
  jobj_foreach(node, i, n, name, item)
   if(!hit) hit = ytfind(item, key);
 }
 return hit;
}
jval *yttab(jval *tabs) {
 size_t i, n;
 jval *item;
 jarr_foreach(tabs, i, n, item) {
  jval *tab = jget(item, "tabRenderer");
  if(n == 1 || jistrue(jget(tab, "selected"))) return jget(tab, "content");
 }
 return nullptr;
}
