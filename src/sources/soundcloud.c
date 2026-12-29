// SPDX-License-Identifier: Apache-2.0
#include "sources/sources.h"
static token client;
static bool find(src *s, char *out) { return scrape(s, "https://soundcloud.com/", "\"apiClient\",\"data\":{\"id\":\"", "\"", out, 33); }
static jdoc *ask(src *s, const char *url) {
 char id[tokenmax + 1], full[4096];
 for(bool renew= false;; renew= true) {
  if(!tokenget(s, &client, renew, id, find)) return nullptr;
  snprintf(full, sizeof(full), "%s%cclient_id=%s", url, strchr(url, '?') ? '&' : '?', id);
  long code= 0;
  jdoc *doc= pulljson(s, (fetchreq){.url= textfrom(full)}, &code);
  if(doc || renew || (code != 401 && code != 403)) return doc;
 }
}
static void song(src *s, jval *t) {
 const strview artist= jsonfield(t, "metadata_artist");
 if(!textis(jsonfield(t, "sharing"), "public")) return;
 addsong(s, (trackref){.ident= jsonfield(t, "urn"),
                       .uri= jsonfield(t, "permalink_url"),
                       .title= jsonfield(t, "title"),
                       .author= artist.size ? artist : jsonfield(jget(t, "user"), "username"),
                       .lenms= jsonint(t, "duration"),
                       .arturl= jsonfield(t, "artwork_url"),
                       .isrc= jsonfield(jget(t, "publisher_metadata"), "isrc")});
}
typedef struct batch {
 u64 ids[50];
 uz count;
 jdoc *doc;
} batch;
static void look(src *s, uz i, void *data) {
 batch *b= (batch *)data + i;
 json url= {};
 add(&url, "https://api-v2.soundcloud.com/tracks?ids=");
 for(uz k= 0; k < b->count; ++k) add(&url, "%s%lu", k ? "," : "", b->ids[k]);
 b->doc= ask(s, url.data);
 free(url.data);
}
static void playlist(src *s, jval *p) {
 batch batches[10]= {};
 jval *items= jget(p, "tracks"), *item;
 const u64 total= juintv(jget(p, "track_count"));
 uz missing= 0, i, n;
 jarreach(items, i, n, item) {
  if(i >= listmax || jget(item, "title")) continue;
  batch *b= &batches[missing++ / 50];
  b->ids[b->count++]= juintv(jget(item, "id"));
 }
 pullall(s, (missing + 49) / 50, look, batches);
 missing= 0;
 jarreach(items, i, n, item) {
  if(i >= listmax) break;
  if(jget(item, "title")) {
   song(s, item);
   continue;
  }
  uz k, count;
  jval *found= jroot(batches[missing++ / 50].doc), *full;
  jarreach(found, k, count, full) if(juintv(jget(full, "id")) == juintv(jget(item, "id"))) song(s, full);
 }
 for(i= 0; i < countof(batches); ++i) jfree(batches[i].doc);
 char id[48];
 snprintf(id, sizeof(id), "soundcloud:playlists:%lu", juintv(jget(p, "id")));
 addlist(s, jsonfield(p, "title"),
         (listinfo){.kind= jistrue(jget(p, "is_album")) ? "album" : "playlist",
                    .hastotal= true,
                    .alltracks= total,
                    .ident= textfrom(id),
                    .uri= jsonfield(p, "permalink_url"),
                    .arturl= jsonfield(p, "artwork_url"),
                    .author= jsonfield(jget(p, "user"), "username")},
         s->list->count < total);
}
static void found(src *s, jdoc *doc) {
 uz i, n;
 jval *item;
 jarreach(jget(jroot(doc), "collection"), i, n, item) {
  const strview policy= jsonfield(item, "policy");
  if(textis(policy, "ALLOW") || textis(policy, "MONETIZE")) song(s, item);
 }
}
static bool pages(src *s, const char *kind, strview id, const char *what) {
 char url[2048];
 jdoc *doc;
 for(strview rest= id; rest.size;) id= textsplit(&rest, ':');
 snprintf(url, sizeof(url), "https://api-v2.soundcloud.com/%s/%.*s/%s?limit=200", kind, (int)id.size, id.data, what);
 do {
  doc= ask(s, url);
  found(s, doc);
  const strview next= jsonfield(jroot(doc), "next_href");
  snprintf(url, sizeof(url), "%.*s", (int)next.size, next.data);
  jfree(doc);
 } while(*url && s->list->count < listmax);
 return doc;
}
bool scload(src *s, strview id) {
 char location[2048], url[1024];
 long code;
 const bool like= texttake(&id, "screc:");
 strview rest= id;
 const strview host= urlhost(&rest);
 if(!host.size) return begin(s, loadfind), pages(s, "tracks", id, "related");
 if(sameci(host, "on.soundcloud.com")) {
  httpreply *page= pull(s, (fetchreq){.url= id, .want= "Location", .got= location, .gotmax= sizeof(location)}, &code);
  if(!page) return false;
  replyfree(page);
  rest= textfrom(location);
  urlhost(&rest);
 }
 const strview path= urlpath(&rest);
 snprintf(url, sizeof(url), "https://api-v2.soundcloud.com/resolve?url=https://soundcloud.com/%.*s", (int)path.size, path.data);
 jdoc *doc= ask(s, url);
 if(!doc) return false;
 jval *root= jroot(doc);
 const strview kind= jsonfield(root, "kind"), urn= jsonfield(root, "urn"), name= jsonfield(root, "username");
 const bool sound= textis(kind, "track");
 begin(s, !sound ? loadlist : like ? loadfind : loadtrack);
 if(like && sound) pages(s, "tracks", urn, "related");
 else if(textis(kind, "user")) {
  pages(s, "users", urn, "tracks");
  const u64 total= juintv(jget(root, "track_count"));
  addlist(
  s, name,
  (listinfo){.kind= "artist", .hastotal= true, .alltracks= total, .ident= urn, .uri= jsonfield(root, "permalink_url"), .arturl= jsonfield(root, "avatar_url"), .author= name},
  s->list->count < total);
 } else if(sound) song(s, root);
 else playlist(s, root);
 jfree(doc);
 return s->list->count || lose(s, nomatch, "soundcloud track or playlist not found");
}
bool scsearch(src *s, strview query) {
 char url[2048];
 uz n= (uz)snprintf(url, sizeof(url), "https://api-v2.soundcloud.com/search/tracks?limit=%zu&q=", searchmax + 45);
 if(!urlencode(url, sizeof(url), &n, query)) return unsupported(s, "search is too long");
 jdoc *doc= ask(s, url);
 found(s, doc);
 jfree(doc);
 return doc;
}
bool scmedia(src *s, strview id, u32, strview) {
 char url[2048];
 texttake(&id, "soundcloud:tracks:");
 snprintf(url, sizeof(url), "https://api-v2.soundcloud.com/tracks?ids=%.*s", (int)id.size, id.data);
 jdoc *doc= ask(s, url);
 if(!doc) return false;
 jval *track= jfirst(jroot(doc)), *item;
 strview best= {};
 bool drm= false, hls= false;
 uz i, n;
 jarreach(dig(track, "media", "transcodings"), i, n, item) {
  const strview preset= jsonfield(item, "preset"), protocol= jsonfield(jget(item, "format"), "protocol");
  drm= drm || textis(protocol, "cbc-encrypted-hls");
  if(jistrue(jget(item, "snipped"))) continue;
  const bool aac= textis(protocol, "hls") && (textis(preset, "aac_160k") || (!hls && textis(preset, "aac_96k")));
  if(!aac && (best.size || !textis(protocol, "progressive"))) continue;
  best= jsonfield(item, "url");
  hls= aac;
 }
 snprintf(url, sizeof(url), "%.*s", (int)best.size, best.data);
 const bool found= best.size;
 jfree(doc);
 if(!found) return unsupported(s, drm ? "soundcloud track is drm protected" : "no public soundcloud stream");
 doc= ask(s, url);
 const bool ok= doc && publish(s, jsonfield(jroot(doc), "url"), hls);
 jfree(doc);
 return ok;
}
