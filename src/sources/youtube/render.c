// SPDX-License-Identifier: Apache-2.0
#include "youtube.h"
#include <stdio.h>
bool ytisid(strview id) {
 for(size_t i = 0; i < id.size; ++i)
  if(!asciiword((unsigned char)id.data[i]) && id.data[i] != '_' && id.data[i] != '-') return false;
 return id.size == 11;
}
strview yttext(jval *node, char out[1024]) {
 const strview plain = jsonfield(node, "simpleText");
 size_t used = 0, i, n;
 jval *run;
 if(plain.size) return plain;
 jarreach(jget(node, "runs"), i, n, run) {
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
 t->author = yttext(jget(node, "shortBylineText"), t->authorbuf);
 if(!t->author.size) t->author = textfrom("unknown artist");
 t->lenms = ytclock(yttext(jget(node, "lengthText"), text));
 if(!t->lenms) t->lenms = ytclock(jsonfield(node, "lengthSeconds"));
 size_t i, n;
 jval *item;
 jarreach(jget(node, "thumbnailOverlays"), i, n, item) if(!t->lenms) t->lenms = ytclock(yttext(dig(item, "thumbnailOverlayTimeStatusRenderer", "text"), text));
 return t->lenms && ytisid(t->id) && ytfinite(node);
}
bool ytlockup(jval *node, song *t) {
 jval *meta = dig(node, "metadata", "lockupMetadataViewModel"), *thumb = dig(node, "contentImage", "thumbnailViewModel"), *item, *part;
 size_t i, n, j, m, used = 0;
 *t = (song){.id = jsonfield(node, "contentId"), .title = jsonfield(jget(meta, "title"), "content"), .artwork = jsonfield(jlast(dig(thumb, "image", "sources")), "url")};
 jarreach(jget(thumb, "overlays"), i, n, item) {
  jval *badges = dig(item, "thumbnailBottomOverlayViewModel", "badges");
  if(!badges) badges = dig(item, "thumbnailOverlayBadgeViewModel", "thumbnailBadges");
  jarreach(badges, j, m, part) if(!t->lenms) t->lenms = ytclock(jsonfield(jget(part, "thumbnailBadgeViewModel"), "text"));
 }
 jval *first = jget(jfirst(dig(meta, "metadata", "contentMetadataViewModel", "metadataRows")), "metadataParts");
 jarreach(first, i, n, item) addname(t->authorbuf, &used, jsonfield(jget(item, "text"), "content"));
 t->author = used ? (strview){t->authorbuf, used} : textfrom("unknown artist");
 return t->lenms && ytisid(t->id) && textis(jsonfield(node, "contentType"), "LOCKUP_CONTENT_TYPE_VIDEO");
}
void ytadd(src *s, const song *t) {
 char uri[64];
 snprintf(uri, sizeof(uri), "https://%s.youtube.com/watch?v=%.*s", t->music ? "music" : "www", (int)t->id.size, t->id.data);
 addsong(s, (trackref){.ident = t->id, .uri = textfrom(uri), .title = t->title, .author = t->author, .lenms = t->lenms, .posms = t->posms, .arturl = t->artwork});
}
jval *ytfind(jval *node, const char *key) {
 jval *hit = jget(node, key);
 const bool obj = jisobj(node);
 for(jval *at = jfirst(node); at && !hit; at = jnext(at + obj)) hit = ytfind(at + obj, key);
 return hit;
}
jval *yttab(jval *tabs) {
 size_t i, n;
 jval *item;
 jarreach(tabs, i, n, item) {
  jval *tab = jget(item, "tabRenderer");
  if(n == 1 || jistrue(jget(tab, "selected"))) return jget(tab, "content");
 }
 return nullptr;
}
