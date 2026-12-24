// SPDX-License-Identifier: Apache-2.0
#include "form.h"
#include "log.h"
#include "sources.h"
#include <stdio.h>
static jdoc *ask(src *s, const char *url) {
 jdoc *doc = pulljson(s, (fetchreq){.url = textfrom(url)}, nullptr);
 if(jsonint(jget(jroot(doc), "error"), "code") != 4) return doc;
 jfree(doc);
 refused(s, "deezer quota exceeded");
 return nullptr;
}
static bool song(src *s, jval *t, strview cover) {
 char id[24], uri[64];
 const strview artwork = jsonfield(jget(t, "album"), "cover_xl"), author = jsonfield(jget(t, "artist"), "name");
 if(jisfalse(jget(t, "readable"))) return true;
 snprintf(id, sizeof(id), "%" PRIu64, juintv(jget(t, "id")));
 snprintf(uri, sizeof(uri), "https://www.deezer.com/track/%s", id);
 return addsong(s, (trackref){.identifier = textfrom(id),
                              .uri = textfrom(uri),
                              .title = jsonfield(t, "title"),
                              .author = author.size ? author : textfrom("unknown artist"),
                              .length_ms = jsonint(t, "duration") * 1000,
                              .artworkurl = artwork.size ? artwork : cover,
                              .isrc = jsonfield(t, "isrc")});
}
static bool songs(src *s, jval *items, strview cover, size_t max) {
 size_t i, n;
 jval *item;
 jarr_foreach(items, i, n, item)
  if(s->list->count < max && !song(s, item, cover)) return false;
 return true;
}
static bool list(src *s, jval *root, strview kind, strview id) {
 const bool album = textis(kind, "album"), artist = textis(kind, "artist");
 jval *items = album ? nullptr : dig(root, "tracks", "data"), *author = artist ? root : jget(root, album ? "artist" : "creator");
 const strview cover = jsonfield(root, album ? "cover_xl" : "picture_xl");
 const uint64_t total = artist ? 50 : juintv(jget(root, "nb_tracks"));
 const char *type = album ? "album" : artist ? "artist" : "playlist";
 char uri[128], url[256];
 snprintf(uri, sizeof(uri), "https://www.deezer.com/%.*s/%.*s", (int)kind.size, kind.data, (int)id.size, id.data);
 if(!songs(s, items, cover, listmax)) return false;
 for(size_t at = jarrsize(items), got = 1; got && at < total && at < listmax; at += got) {
  snprintf(url, sizeof(url), "https://api.deezer.com/%.*s/%.*s/%s?index=%zu&limit=%zu", (int)kind.size, kind.data, (int)id.size, id.data, artist ? "top" : "tracks", at,
           artist ? 50 : listmax - at);
  jdoc *doc = ask(s, url);
  jval *page = jget(jroot(doc), "data");
  got = jarrsize(page);
  const bool ok = doc && songs(s, page, cover, listmax);
  jfree(doc);
  if(!ok) return false;
 }
 return addlist(s, jsonfield(root, artist ? "name" : "title"),
                (listinfo){.kind = type,
                           .hastotal = !artist,
                           .totaltracks = total,
                           .identifier = id,
                           .uri = textfrom(uri),
                           .artworkurl = cover,
                           .author = jsonfield(author, "name"),
                           .authorurl = jsonfield(author, "link")},
                artist || s->list->count < total);
}
bool deezerload(src *s, strview id) {
 char location[2048], url[256];
 if(!texttake(&id, "deezer:")) {
  if(sameci(urlhost(&id), "link.deezer.com")) {
   long code;
   snprintf(location, sizeof(location), "https://link.deezer.com/%.*s", (int)id.size, id.data);
   httpreply *page = pull(s, (fetchreq){.url = textfrom(location), .want = "Location", .got = location, .gotmax = sizeof(location)}, &code);
   if(!page) return false;
   replyfree(page);
   strview dest = between(textfrom(location), "dest=", "&");
   if(!dest.size) dest = after(textfrom(location), "dest=");
   id = textfrom(location);
   if(dest.size && urldecode(dest, location, sizeof(location), &id.size, false)) id.data = location;
   urlhost(&id);
  }
  id = urlpath(&id);
  strview rest = id;
  textsplit(&rest, '/');
  if(memchr(rest.data, '/', rest.size)) id = rest;
 }
 const strview kind = textsplit(&id, memchr(id.data, '/', id.size) ? '/' : ':');
 const bool track = textis(kind, "track");
 if(!id.size || (!track && !textis(kind, "album") && !textis(kind, "artist") && !textis(kind, "playlist"))) return unsupported(s, "unsupported deezer link");
 snprintf(url, sizeof(url), "https://api.deezer.com/%.*s/%.*s", (int)kind.size, kind.data, (int)id.size, id.data);
 jdoc *doc = ask(s, url);
 jval *root = jroot(doc);
 bool ok = doc && begin(s, track ? loadtrack : loadlist);
 if(ok && track && jisfalse(jget(root, "readable"))) ok = lose(s, noaccess, "deezer track is unavailable");
 else if(ok && !jget(root, "error")) ok = track ? song(s, root, (strview){}) : list(s, root, kind, id);
 jfree(doc);
 return ok;
}
bool deezersearch(src *s, strview query) {
 char url[1024];
 size_t n = (size_t)snprintf(url, sizeof(url), "https://api.deezer.com/search?limit=%zu&q=", searchmax);
 if(!urlencode(url, sizeof(url), &n, query)) return unsupported(s, "search is too long");
 jdoc *doc = ask(s, url);
 const bool ok = doc && songs(s, jget(jroot(doc), "data"), (strview){}, searchmax);
 jfree(doc);
 return ok;
}
static strview cookies[8];
static struct {
 char api[128], license[1024], sid[128];
 int64_t until;
} sessions[8];
static size_t count;
static mtx_t lock;
static const char *dzkey = "";
void deezerinit(const char *arl, const char *key) {
 for(strview rest = (dzkey = key, textfrom(arl)); rest.size && count < 8; count += cookies[count].size != 0) cookies[count] = textsplit(&rest, ',');
}
static void gwerror(jdoc *doc, const char *method) {
 jval *error = jget(jroot(doc), "error");
 if(!jobjsize(error) && !jarrsize(error) && !jsontext(error).size) return;
 char *text = jwrite(error, nullptr);
 logline(logwarn, "deezer", "%s · %s", method, text ? text : ""), free(text);
}
static jdoc *gw(src *s, size_t at, const char *method, strview body) {
 char url[512], header[1400], set[512] = {};
 snprintf(url, sizeof(url), "https://www.deezer.com/ajax/gw-light.php?method=%s&input=3&api_version=1.0&api_token=%s", method, sessions[at].api);
 snprintf(header, sizeof(header), "Cookie: arl=%.*s%s%s", (int)cookies[at].size, cookies[at].data, sessions[at].sid[0] ? "; sid=" : "", sessions[at].sid);
 const strview head[] = {textfrom(header), textfrom("Content-Type: application/json")};
 jdoc *doc = pulljson(s, (fetchreq){.url = textfrom(url), .headers = head, .headercount = 2, .body = body, .want = "Set-Cookie", .got = set, .gotmax = sizeof(set)}, nullptr);
 if(between(textfrom(set), "sid=", ";").size) textcopyz(sessions[at].sid, between(textfrom(set), "sid=", ";"));
 return doc ? (gwerror(doc, method), doc) : nullptr;
}
static bool login(src *s, size_t at) {
 if(mono_ms() < sessions[at].until) return sessions[at].api[0] != 0;
 jdoc *doc = (sessions[at] = (typeof(sessions[at])){}, gw(s, at, "deezer.getUserData", textfrom("{}")));
 jval *results = jget(jroot(doc), "results"), *user = jget(results, "USER");
 const strview api = jsonfield(results, "checkForm"), license = jsonfield(jget(user, "OPTIONS"), "license_token");
 const bool ok = api.size && license.size;
 if(ok) textcopyz(sessions[at].api, api), textcopyz(sessions[at].license, license), sessions[at].until = mono_ms() + 3600000;
 else if(doc) lose(s, noaccess, "deezer arl rejected"), sessions[at].until = mono_ms() + 60000;
 return jfree(doc), ok;
}
static bool stream(src *s, size_t at, strview id) {
 char body[4096];
 jdoc *doc = (snprintf(body, sizeof(body), "{\"sng_ids\":[\"%.*s\"]}", (int)id.size, id.data), gw(s, at, "song.getListData", textfrom(body)));
 jval *song = jfirst(dig(jroot(doc), "results", "data"));
 const strview token = jsonfield(song, "TRACK_TOKEN"), fallback = jsonfield(jget(song, "FALLBACK"), "SNG_ID");
 if(!token.size) return jfree(doc), doc ? lose(s, nomatch, "deezer track has no stream") : false;
 snprintf(body, sizeof(body),
          "{\"license_token\":\"%s\",\"media\":[{\"type\":\"FULL\",\"formats\":[{\"cipher\":\"BF_CBC_STRIPE\",\"format\":\"MP3_320\"},{\"cipher\":\"BF_CBC_STRIPE\",\"format\":"
          "\"MP3_128\"},{\"cipher\":\"BF_CBC_STRIPE\",\"format\":\"MP3_64\"}]}],\"track_tokens\":[\"%.*s\"]}",
          sessions[at].license, (int)token.size, token.data);
 textcopyz(s->media->stripe, fallback.size ? fallback : id), textcopyz(s->media->dzkey, textfrom(dzkey)), jfree(doc);
 const strview headers[] = {textfrom("Content-Type: application/json")};
 doc = pulljson(s, (fetchreq){.url = textfrom("https://media.deezer.com/v1/get_url"), .headers = headers, .headercount = 1, .body = textfrom(body)}, nullptr);
 jval *first = jfirst(jget(jroot(doc), "data")), *error = jfirst(jget(first, "errors"));
 const strview url = jsonfield(jfirst(jget(jarrat(jget(first, "media"), 0), "sources")), "url");
 const bool ok = url.size && publish(s, url, false);
 if(error) logline(logwarn, "deezer", "get_url · %" PRId64 " · %.*s", jsonint(error, "code"), (int)jsonfield(error, "message").size, jsonfield(error, "message").data);
 return doc && !ok ? (lose(s, nomatch, "deezer track has no stream"), sessions[at].until = 0, jfree(doc), ok) : (jfree(doc), ok);
}
bool deezermedia(src *s, strview id, uint32_t, strview) {
 for(size_t at = (mtx_lock(&lock), 0); at < count && *dzkey; ++at)
  if(login(s, at) && stream(s, at, id)) return mtx_unlock(&lock), true;
 return mtx_unlock(&lock), false;
}
