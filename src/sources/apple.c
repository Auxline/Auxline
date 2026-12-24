// SPDX-License-Identifier: Apache-2.0
#include "sources.h"
#include <stdio.h>
static token bearer;
static bool find(src *s, char *out) {
 char name[256], url[320];
 if(!scrape(s, "https://music.apple.com/us/new", "/assets/index", "\"", name, sizeof(name))) return false;
 snprintf(url, sizeof(url), "https://music.apple.com/assets/index%s", name);
 if(!scrape(s, url, "=\"eyJ", "\"", out + 3, tokenmax - 3)) return false;
 memcpy(out, "eyJ", 3);
 return true;
}
static jdoc *ask(src *s, const char *url) {
 char text[tokenmax + 1], header[tokenmax + 32];
 for(bool renew = false;; renew = true) {
  if(!tokenget(s, &bearer, renew, text, find)) return nullptr;
  snprintf(header, sizeof(header), "Authorization: Bearer %s", text);
  const strview headers[] = {textfrom(header), textfrom("Origin: https://music.apple.com")};
  long code = 0;
  jdoc *doc = pulljson(s, (fetchreq){.url = textfrom(url), .headers = headers, .headercount = 2, .v6 = true}, &code);
  if(doc || renew || (code != 401 && code != 403)) return doc;
 }
}
static strview artwork(jval *attributes, char out[1024]) {
 const strview url = jsonfield(jget(attributes, "artwork"), "url"), tail = after(url, "{w}x{h}");
 if(!tail.size) return (strview){};
 snprintf(out, 1024, "%.*s600x600%.*s", (int)(url.size - tail.size - 7), url.data, (int)tail.size, tail.data);
 return textfrom(out);
}
static bool songs(src *s, jval *items, size_t max) {
 char art[1024];
 size_t i, n;
 jval *item;
 jarr_foreach(items, i, n, item) {
  jval *a = jget(item, "attributes");
  if(s->list->count == max) break;
  if(!addsong(s, (trackref){.identifier = jsonfield(item, "id"),
                            .uri = jsonfield(a, "url"),
                            .title = jsonfield(a, "name"),
                            .author = jsonfield(a, "artistName"),
                            .length_ms = jsonint(a, "durationInMillis"),
                            .artworkurl = artwork(a, art),
                            .isrc = jsonfield(a, "isrc")}))
   return false;
 }
 return true;
}
bool appleload(src *s, strview id) {
 urlhost(&id);
 strview path = urlpath(&id);
 const strview store = textsplit(&path, '/'), kind = textsplit(&path, '/'), slug = textsplit(&path, '/'), picked = textstarts(id, "i=") ? id : after(id, "&i=");
 strview key = path.size ? path : slug, rest = picked;
 texttake(&rest, "i=");
 const bool album = textis(kind, "album") && !rest.size, playlist = textis(kind, "playlist"), artist = textis(kind, "artist"), song = textis(kind, "song") || rest.size;
 if(rest.size) key = textsplit(&rest, '&');
 if(!key.size || (!album && !playlist && !artist && !song)) return unsupported(s, "unsupported apple music link");
 const char *type = song ? "song" : album ? "album" : artist ? "artist" : "playlist";
 char url[1024], art[1024];
 snprintf(url, sizeof(url), "https://amp-api.music.apple.com/v1/catalog/%.*s/%ss/%.*s%s", (int)store.size, store.data, type, (int)key.size, key.data,
          artist ? "?views=top-songs&limit[artists:top-songs]=50" : "");
 jdoc *doc = ask(s, url);
 jval *data = jget(jroot(doc), "data"), *item = jfirst(data), *a = jget(item, "attributes"),
      *tracks = artist ? dig(item, "views", "top-songs") : dig(item, "relationships", "tracks");
 jval *items = jget(tracks, "data"), *total = jget(a, "trackCount");
 const strview by = jsonfield(a, album ? "artistName" : artist ? "name" : "curatorName");
 bool ok = doc && begin(s, song ? loadtrack : loadlist) && songs(s, song ? data : items, listmax);
 const listinfo info = {.kind = type, .hastotal = total, .totaltracks = juintv(total), .identifier = key, .uri = jsonfield(a, "url"), .artworkurl = artwork(a, art), .author = by};
 ok = ok && (song || addlist(s, jsonfield(a, "name"), info, s->list->count < jarrsize(items) || jget(tracks, "next")));
 jfree(doc);
 return ok;
}
bool applesearch(src *s, strview query) {
 char url[2048];
 size_t n = (size_t)snprintf(url, sizeof(url), "https://amp-api.music.apple.com/v1/catalog/us/search?types=songs&limit=%zu&term=", searchmax < 25 ? searchmax : 25);
 if(!urlencode(url, sizeof(url), &n, query)) return unsupported(s, "search is too long");
 jdoc *doc = ask(s, url);
 const bool ok = doc && songs(s, dig(jroot(doc), "results", "songs", "data"), searchmax);
 jfree(doc);
 return ok;
}
