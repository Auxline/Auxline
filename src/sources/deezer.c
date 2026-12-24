// SPDX-License-Identifier: Apache-2.0
#include "form.h"
#include "log.h"
#include "sources.h"
#include <stdio.h>
static yyjson_doc *ask(src *s, const char *url) {
 yyjson_doc *doc = pulljson(s, (fetchreq){.url = textfrom(url)}, nullptr);
 if(jsonint(yyjson_obj_get(yyjson_doc_get_root(doc), "error"), "code") != 4) return doc;
 yyjson_doc_free(doc);
 refused(s, "deezer quota exceeded");
 return nullptr;
}
static bool song(src *s, yyjson_val *t, strview cover) {
 char id[24], uri[64];
 const strview artwork = jsonfield(yyjson_obj_get(t, "album"), "cover_xl"), author = jsonfield(yyjson_obj_get(t, "artist"), "name");
 if(yyjson_is_false(yyjson_obj_get(t, "readable"))) return true;
 snprintf(id, sizeof(id), "%" PRIu64, yyjson_get_uint(yyjson_obj_get(t, "id")));
 snprintf(uri, sizeof(uri), "https://www.deezer.com/track/%s", id);
 return addsong(s, (trackref){.identifier = textfrom(id),
                              .uri = textfrom(uri),
                              .title = jsonfield(t, "title"),
                              .author = author.size ? author : textfrom("unknown artist"),
                              .length_ms = jsonint(t, "duration") * 1000,
                              .artworkurl = artwork.size ? artwork : cover,
                              .isrc = jsonfield(t, "isrc")});
}
static bool songs(src *s, yyjson_val *items, strview cover, size_t max) {
 size_t i, n;
 yyjson_val *item;
 yyjson_arr_foreach(items, i, n, item)
  if(s->list->count < max && !song(s, item, cover)) return false;
 return true;
}
static bool list(src *s, yyjson_val *root, strview kind, strview id) {
 const bool album = textis(kind, "album"), artist = textis(kind, "artist");
 yyjson_val *items = album ? nullptr : dig(root, "tracks", "data"), *author = artist ? root : yyjson_obj_get(root, album ? "artist" : "creator");
 const strview cover = jsonfield(root, album ? "cover_xl" : "picture_xl");
 const uint64_t total = artist ? 50 : yyjson_get_uint(yyjson_obj_get(root, "nb_tracks"));
 const char *type = album ? "album" : artist ? "artist" : "playlist";
 char uri[128], url[256];
 snprintf(uri, sizeof(uri), "https://www.deezer.com/%.*s/%.*s", (int)kind.size, kind.data, (int)id.size, id.data);
 if(!songs(s, items, cover, listmax)) return false;
 for(size_t at = yyjson_arr_size(items), got = 1; got && at < total && at < listmax; at += got) {
  snprintf(url, sizeof(url), "https://api.deezer.com/%.*s/%.*s/%s?index=%zu&limit=%zu", (int)kind.size, kind.data, (int)id.size, id.data, artist ? "top" : "tracks", at,
           artist ? 50 : listmax - at);
  yyjson_doc *doc = ask(s, url);
  yyjson_val *page = yyjson_obj_get(yyjson_doc_get_root(doc), "data");
  got = yyjson_arr_size(page);
  const bool ok = doc && songs(s, page, cover, listmax);
  yyjson_doc_free(doc);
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
 yyjson_doc *doc = ask(s, url);
 yyjson_val *root = yyjson_doc_get_root(doc);
 bool ok = doc && begin(s, track ? loadtrack : loadlist);
 if(ok && track && yyjson_is_false(yyjson_obj_get(root, "readable"))) ok = lose(s, noaccess, "deezer track is unavailable");
 else if(ok && !yyjson_obj_get(root, "error")) ok = track ? song(s, root, (strview){}) : list(s, root, kind, id);
 yyjson_doc_free(doc);
 return ok;
}
bool deezersearch(src *s, strview query) {
 char url[1024];
 size_t n = (size_t)snprintf(url, sizeof(url), "https://api.deezer.com/search?limit=%zu&q=", searchmax);
 if(!urlencode(url, sizeof(url), &n, query)) return unsupported(s, "search is too long");
 yyjson_doc *doc = ask(s, url);
 const bool ok = doc && songs(s, yyjson_obj_get(yyjson_doc_get_root(doc), "data"), (strview){}, searchmax);
 yyjson_doc_free(doc);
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
 for(strview rest = (dzkey = key ? key : "", textfrom(arl ? arl : "")); rest.size && count < 8; count += cookies[count].size != 0) cookies[count] = textsplit(&rest, ',');
}
static void gwerror(yyjson_doc *doc, const char *method) {
 yyjson_val *error = yyjson_obj_get(yyjson_doc_get_root(doc), "error");
 if(!yyjson_obj_size(error) && !yyjson_arr_size(error) && !jsontext(error).size) return;
 char *text = yyjson_val_write(error, 0, nullptr);
 logline(logwarn, "deezer", "%s · %s", method, text ? text : ""), free(text);
}
static yyjson_doc *gw(src *s, size_t at, const char *method, strview body) {
 char url[512], header[1400], set[512] = {};
 snprintf(url, sizeof(url), "https://www.deezer.com/ajax/gw-light.php?method=%s&input=3&api_version=1.0&api_token=%s", method, sessions[at].api);
 snprintf(header, sizeof(header), "Cookie: arl=%.*s%s%s", (int)cookies[at].size, cookies[at].data, sessions[at].sid[0] ? "; sid=" : "", sessions[at].sid);
 const strview head[] = {textfrom(header), textfrom("Content-Type: application/json")};
 yyjson_doc *doc = pulljson(s, (fetchreq){.url = textfrom(url), .headers = head, .headercount = 2, .body = body, .want = "Set-Cookie", .got = set, .gotmax = sizeof(set)}, nullptr);
 if(between(textfrom(set), "sid=", ";").size) textcopyz(sessions[at].sid, between(textfrom(set), "sid=", ";"));
 return doc ? (gwerror(doc, method), doc) : nullptr;
}
static bool login(src *s, size_t at) {
 if(mono_ms() < sessions[at].until) return sessions[at].api[0] != 0;
 yyjson_doc *doc = (sessions[at] = (typeof(sessions[at])){}, gw(s, at, "deezer.getUserData", textfrom("{}")));
 yyjson_val *results = yyjson_obj_get(yyjson_doc_get_root(doc), "results"), *user = yyjson_obj_get(results, "USER");
 const strview api = jsonfield(results, "checkForm"), license = jsonfield(yyjson_obj_get(user, "OPTIONS"), "license_token");
 const bool ok = api.size && license.size;
 if(ok) textcopyz(sessions[at].api, api), textcopyz(sessions[at].license, license), sessions[at].until = mono_ms() + 3600000;
 else if(doc) lose(s, noaccess, "deezer arl rejected"), sessions[at].until = mono_ms() + 60000;
 return yyjson_doc_free(doc), ok;
}
static bool stream(src *s, size_t at, strview id) {
 char body[4096];
 yyjson_doc *doc = (snprintf(body, sizeof(body), "{\"sng_ids\":[\"%.*s\"]}", (int)id.size, id.data), gw(s, at, "song.getListData", textfrom(body)));
 yyjson_val *song = yyjson_arr_get_first(dig(yyjson_doc_get_root(doc), "results", "data"));
 const strview token = jsonfield(song, "TRACK_TOKEN"), fallback = jsonfield(yyjson_obj_get(song, "FALLBACK"), "SNG_ID");
 if(!token.size) return yyjson_doc_free(doc), doc ? lose(s, nomatch, "deezer track has no stream") : false;
 snprintf(body, sizeof(body),
          "{\"license_token\":\"%s\",\"media\":[{\"type\":\"FULL\",\"formats\":[{\"cipher\":\"BF_CBC_STRIPE\",\"format\":\"MP3_320\"},{\"cipher\":\"BF_CBC_STRIPE\",\"format\":"
          "\"MP3_128\"},{\"cipher\":\"BF_CBC_STRIPE\",\"format\":\"MP3_64\"}]}],\"track_tokens\":[\"%.*s\"]}",
          sessions[at].license, (int)token.size, token.data);
 textcopyz(s->media->stripe, fallback.size ? fallback : id), textcopyz(s->media->dzkey, textfrom(dzkey)), yyjson_doc_free(doc);
 const strview headers[] = {textfrom("Content-Type: application/json")};
 doc = pulljson(s, (fetchreq){.url = textfrom("https://media.deezer.com/v1/get_url"), .headers = headers, .headercount = 1, .body = textfrom(body)}, nullptr);
 yyjson_val *first = yyjson_arr_get_first(yyjson_obj_get(yyjson_doc_get_root(doc), "data")), *error = yyjson_arr_get_first(yyjson_obj_get(first, "errors"));
 const strview url = jsonfield(yyjson_arr_get_first(yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(first, "media"), 0), "sources")), "url");
 const bool ok = url.size && publish(s, url, false);
 if(error) logline(logwarn, "deezer", "get_url · %" PRId64 " · %.*s", jsonint(error, "code"), (int)jsonfield(error, "message").size, jsonfield(error, "message").data);
 return doc && !ok ? (lose(s, nomatch, "deezer track has no stream"), sessions[at].until = 0, yyjson_doc_free(doc), ok) : (yyjson_doc_free(doc), ok);
}
bool deezermedia(src *s, strview id, uint32_t, strview) {
 for(size_t at = (mtx_lock(&lock), 0); at < count && *dzkey; ++at)
  if(login(s, at) && stream(s, at, id)) return mtx_unlock(&lock), true;
 return mtx_unlock(&lock), false;
}
