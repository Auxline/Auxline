// SPDX-License-Identifier: Apache-2.0
#include "sources.h"
#include <stdio.h>
#include <stdlib.h>
#define songfields "id title duration isrc images{url height} contributingArtists{edges{role node{name}}}"
static token device;
static bool find(src *s, char *out) {
 long code;
 httpreply *page = pull(s, (fetchreq){.url = textfrom("https://music.amazon.com/config.json?clientApplication=hornet")}, &code);
 if(!page) return false;
 const strview text = replytext(page);
 const bool ok = code == 200 && text.size <= tokenmax;
 if(ok) textcopyz(out, text);
 replyfree(page);
 return ok || refused(s, "amazon music config unavailable");
}
static yyjson_doc *ask(src *s, strview host, strview body) {
 static const char *const fields[][2] = {
 {"deviceId", "x-amzn-device-id"}, {"deviceType", "x-amzn-device-type"}, {"sessionId", "x-amzn-session-id"}, {"musicTerritory", "music-territory"}};
 char text[tokenmax + 1], values[_Countof(fields)][256];
 strview headers[3 + _Countof(fields)] = {textfrom("Content-Type: application/json"), textfrom("Accept: application/graphql-response+json, application/json"),
                                          textfrom("x-api-key: amzn1.application.0358fbc02a0f449698f433a15e1f8712")};
 const char *end = host.data + host.size;
 const char land[] = {(char)(end[-2] & 0x5f), (char)(end[-1] & 0x5f), 0};
 for(bool renew = false;; renew = true) {
  if(!tokenget(s, &device, renew, text, find)) return nullptr;
  yyjson_doc *doc = jsonparse(textfrom(text));
  for(size_t i = 0; i < _Countof(fields); ++i) {
   strview value = jsonfield(yyjson_doc_get_root(doc), fields[i][0]);
   if(i == 3 && !textis(textfrom(land), "OM")) value = textfrom(textis(textfrom(land), "UK") ? "GB" : land);
   snprintf(values[i], sizeof(*values), "%s: %.*s", fields[i][1], (int)value.size, value.data);
   headers[i + 3] = textfrom(values[i]);
  }
  yyjson_doc_free(doc);
  long code = 0;
  doc = pulljson(s, (fetchreq){.url = textfrom("https://gql.music.amazon.com/"), .headers = headers, .headercount = _Countof(headers), .body = body}, &code);
  if(doc || renew || (code != 401 && code != 403)) return doc;
 }
}
static strview artists(yyjson_val *t, char names[1024]) {
 size_t used = 0, i, n;
 yyjson_val *artist;
 yyjson_arr_foreach(dig(t, "contributingArtists", "edges"), i, n, artist)
  if(textis(jsonfield(artist, "role"), "PRIMARY")) addname(names, &used, jsonfield(yyjson_obj_get(artist, "node"), "name"));
 return (strview){names, used};
}
static bool song(src *s, strview host, yyjson_val *t) {
 const strview id = jsonfield(t, "id");
 char names[1024], uri[256];
 snprintf(uri, sizeof(uri), "https://%.*s/tracks/%.*s", (int)host.size, host.data, (int)id.size, id.data);
 return addsong(s, (trackref){.identifier = id,
                              .uri = textfrom(uri),
                              .title = jsonfield(t, "title"),
                              .author = artists(t, names),
                              .length_ms = jsonint(t, "duration") * 1000,
                              .artworkurl = biggest(yyjson_obj_get(t, "images"), "height"),
                              .isrc = jsonfield(t, "isrc")});
}
bool amazonload(src *s, strview id) {
 const strview host = urlhost(&id);
 strview path = urlpath(&id), asin = after(id, "trackAsin=");
 const strview word = textsplit(&path, '/');
 const bool one = asin.size || textis(word, "tracks"), album = textis(word, "albums"), artist = textis(word, "artists");
 id = asin.size ? textsplit(&asin, '&') : textsplit(&path, '/');
 if(!id.size || (!one && !album && !artist && !textis(word, "playlists"))) return unsupported(s, "unsupported amazon music link");
 const char *kind = one ? "track" : album ? "album" : artist ? "artist" : "playlist";
 char last[64] = "", names[1024], url[256];
 bool ok = begin(s, one ? loadtrack : loadlist), more = true;
 snprintf(url, sizeof(url), "https://%.*s/%ss/%.*s", (int)host.size, host.data, kind, (int)id.size, id.data);
 while(ok && more) {
  json b = {};
  add(&b, "{\"query\":\"query($id:String!%s){%s(id:$id){%s}}\",\"variables\":{\"last\":", one || album || artist ? "" : ",$last:String", kind,
      one        ? songfields
      : album    ? "title trackCount images{url height} contributingArtists{edges{role node{name}}} tracks{" songfields "}"
        : artist ? "name title:name images{url height} tracks(limit:50){edges{node{" songfields "}}}"
                 : "title trackCount images{url height} curator{name} tracks(first:200,after:$last){pageInfo{hasNextPage} edges{cursor node{" songfields "}}}");
  quote(&b, textfrom(last));
  add(&b, ",\"id\":");
  quote(&b, id);
  add(&b, "}}");
  yyjson_doc *doc = ask(s, host, jsonview(&b));
  free(b.data);
  yyjson_val *root = dig(yyjson_doc_get_root(doc), "data", kind), *items = yyjson_obj_get(root, "tracks"), *item;
  if(!album) items = yyjson_obj_get(items, "edges");
  size_t i, n;
  if(!root) ok = doc && lose(s, nomatch, "amazon music resource unavailable");
  else if(one) ok = song(s, host, root);
  yyjson_arr_foreach(items, i, n, item)
   if(ok && (i || !*last) && s->list->count < listmax) ok = song(s, host, album ? item : yyjson_obj_get(item, "node"));
  if(ok && !one) {
   const uint64_t total = yyjson_get_uint(yyjson_obj_get(root, "trackCount"));
   ok = addlist(s, jsonfield(root, "title"),
                (listinfo){.kind = kind,
                           .hastotal = !artist,
                           .totaltracks = total,
                           .identifier = id,
                           .uri = textfrom(url),
                           .artworkurl = biggest(yyjson_obj_get(root, "images"), "height"),
                           .author = album ? artists(root, names) : jsonfield(artist ? root : yyjson_obj_get(root, "curator"), "name")},
                artist || s->list->count < total);
  }
  const strview cursor = jsonfield(yyjson_arr_get_last(items), "cursor");
  more = yyjson_is_true(dig(root, "tracks", "pageInfo", "hasNextPage")) && s->list->count < listmax;
  snprintf(last, sizeof(last), "%.*s", (int)cursor.size, cursor.data);
  yyjson_doc_free(doc);
 }
 return ok;
}
bool amazonsearch(src *s, strview query) {
 json b = {};
 add(&b,
     "{\"query\":\"query "
     "SpecSearchSongResults($q:String!){specificationSearch(specificationSearchInput:{searchText:$q,specifications:[{label:\\\"TopResults\\\",types:[\\\"track\\\"],limit:%zu}]})"
     "{result{edges{node{... on Track{" songfields "}}}}}}\",\"variables\":{\"q\":",
     searchmax);
 quote(&b, query);
 add(&b, "}}");
 yyjson_doc *doc = ask(s, textfrom("music.amazon.com"), jsonview(&b));
 free(b.data);
 bool ok = doc;
 size_t i, n, j, m;
 yyjson_val *result, *edge;
 yyjson_arr_foreach(dig(yyjson_doc_get_root(doc), "data", "specificationSearch", "result"), i, n, result) {
  yyjson_arr_foreach(yyjson_obj_get(result, "edges"), j, m, edge) {
   if(ok && s->list->count < searchmax) ok = song(s, textfrom("music.amazon.com"), yyjson_obj_get(edge, "node"));
  }
 }
 yyjson_doc_free(doc);
 return ok;
}
