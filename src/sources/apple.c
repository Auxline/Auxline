// SPDX-License-Identifier: Apache-2.0
#include "sources/sources.h"
#define wanted "&fields[songs]=name,artistName,durationInMillis,url,isrc,artwork"
static token bearer;
static bool find(src *s, char *out) {
 char name[256], url[320];
 if(!scrape(s, "https://beta.music.apple.com/", "/assets/index", "\"", name, sizeof(name))) return false;
 snprintf(url, sizeof(url), "https://beta.music.apple.com/assets/index%s", name);
 if(!scrape(s, url, "=\"eyJ", "\"", out + 3, tokenmax - 3)) return false;
 memcpy(out, "eyJ", 3);
 return true;
}
static jdoc *ask(src *s, const char *url) {
 char text[tokenmax + 1], header[tokenmax + 32];
 for(bool renew= false;; renew= true) {
  if(!tokenget(s, &bearer, renew, text, find)) return nullptr;
  snprintf(header, sizeof(header), "Authorization: Bearer %s", text);
  const strview headers[]= {textfrom(header), textfrom("Origin: https://music.apple.com")};
  long code= 0;
  jdoc *doc= pulljson(s, (fetchreq){.url= textfrom(url), .headers= headers, .nheads= 2, .v6= true}, &code);
  if(doc || renew || (code != 401 && code != 403)) return doc;
 }
}
static strview artwork(jval *attributes, char out[1024]) {
 const strview url= jsonfield(jget(attributes, "artwork"), "url"), tail= after(url, "{w}x{h}");
 if(!tail.size) return (strview){};
 snprintf(out, 1024, "%.*s600x600%.*s", (int)(url.size - tail.size - 7), url.data, (int)tail.size, tail.data);
 return textfrom(out);
}
static void songs(src *s, jval *items) {
 char art[1024];
 uz i, n;
 jval *item;
 jarreach(items, i, n, item) {
  jval *a= jget(item, "attributes");
  addsong(s, (trackref){.ident= jsonfield(item, "id"),
                        .uri= jsonfield(a, "url"),
                        .title= jsonfield(a, "name"),
                        .author= jsonfield(a, "artistName"),
                        .lenms= jsonint(a, "durationInMillis"),
                        .arturl= artwork(a, art),
                        .isrc= jsonfield(a, "isrc")});
 }
}
bool appleload(src *s, strview id) {
 urlhost(&id);
 strview path= urlpath(&id);
 const strview store= textsplit(&path, '/'), kind= textsplit(&path, '/'), slug= textsplit(&path, '/'), picked= param(id, "i"), key= picked.size ? picked : path.size ? path : slug;
 const bool album= textis(kind, "album") && !picked.size, playlist= textis(kind, "playlist"), artist= textis(kind, "artist"), song= textis(kind, "song") || picked.size;
 if(!key.size || (!album && !playlist && !artist && !song)) return unsupported(s, "unsupported apple music link");
 const char *type= song ? "song" : album ? "album" : artist ? "artist" : "playlist";
 char url[1024], art[1024];
 snprintf(url, sizeof(url), "https://amp-api.music.apple.com/v1/catalog/%.*s/%ss/%.*s?limit[tracks]=300&views=top-songs&limit[artists:top-songs]=100" wanted, (int)store.size,
          store.data, type, (int)key.size, key.data);
 jdoc *doc= ask(s, url);
 jval *data= jget(jroot(doc), "data"), *item= jfirst(data), *a= jget(item, "attributes"), *tracks= artist ? dig(item, "views", "top-songs") : dig(item, "relationships", "tracks");
 jval *items= jget(tracks, "data"), *total= jget(a, "trackCount");
 const strview by= jsonfield(a, album ? "artistName" : artist ? "name" : "curatorName");
 begin(s, song ? loadtrack : loadlist);
 songs(s, song ? data : items);
 const listinfo info= {.kind= type, .hastotal= total, .alltracks= juintv(total), .ident= key, .uri= jsonfield(a, "url"), .arturl= artwork(a, art), .author= by};
 addlist(s, jsonfield(a, "name"), info, false);
 while(s->list->count < listmax && jget(tracks, "next")) {
  snprintf(url, sizeof(url), "https://amp-api.music.apple.com%s&limit=100" wanted, jstrv(jget(tracks, "next")));
  jfree(doc);
  tracks= jroot(doc= ask(s, url));
  songs(s, jget(tracks, "data"));
 }
 s->list->partial|= jget(tracks, "next") != nullptr;
 jfree(doc);
 return doc;
}
bool applefind(src *s, strview query) {
 char url[2048];
 uz n= (uz)snprintf(url, sizeof(url), "https://amp-api.music.apple.com/v1/catalog/us/search?types=songs&limit=%zu" wanted "&term=", searchmax < 50 ? searchmax : 50);
 if(!urlencode(url, sizeof(url), &n, query)) return unsupported(s, "search is too long");
 jdoc *doc= ask(s, url);
 songs(s, dig(jroot(doc), "results", "songs", "data"));
 jfree(doc);
 return doc;
}
