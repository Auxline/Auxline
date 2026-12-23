// SPDX-License-Identifier: Apache-2.0
#include "form.h"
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
 yyjson_arr_foreach(items, i, n, item) if(s->list->count < max && !song(s, item, cover)) return false;
 return true;
}
static bool list(src *s, yyjson_val *root, strview kind, strview id) {
 const bool album = textis(kind, "album");
 yyjson_val *items = dig(root, "tracks", "data"), *author = yyjson_obj_get(root, album ? "artist" : "creator");
 const strview cover = jsonfield(root, album ? "cover_xl" : "picture_xl");
 const uint64_t total = yyjson_get_uint(yyjson_obj_get(root, "nb_tracks"));
 char uri[128], url[256];
 snprintf(uri, sizeof(uri), "https://www.deezer.com/%.*s/%.*s", (int)kind.size, kind.data, (int)id.size, id.data);
 if(!songs(s, items, cover, listmax)) return false;
 for(size_t at = yyjson_arr_size(items), got = at; got && at < total && at < listmax; at += got) {
  snprintf(url, sizeof(url), "https://api.deezer.com/%.*s/%.*s/tracks?index=%zu&limit=%zu", (int)kind.size, kind.data, (int)id.size, id.data, at, listmax - at);
  yyjson_doc *doc = ask(s, url);
  yyjson_val *page = yyjson_obj_get(yyjson_doc_get_root(doc), "data");
  got = yyjson_arr_size(page);
  const bool ok = doc && songs(s, page, cover, listmax);
  yyjson_doc_free(doc);
  if(!ok) return false;
 }
 return addlist(s, jsonfield(root, "title"),
                (listinfo){.kind = album ? "album" : "playlist",
                           .hastotal = true,
                           .totaltracks = total,
                           .identifier = id,
                           .uri = textfrom(uri),
                           .artworkurl = cover,
                           .author = jsonfield(author, "name"),
                           .authorurl = jsonfield(author, "link")},
                s->list->count < total);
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
 if(!id.size || (!track && !textis(kind, "album") && !textis(kind, "playlist"))) return unsupported(s, "unsupported deezer link");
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
