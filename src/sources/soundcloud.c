// SPDX-License-Identifier: Apache-2.0
#include "sources.h"
#include <stdio.h>
static token client;
static bool find(src *s, char *out) {
 long code;
 httpreply *page = pull(s, (fetchreq){.url = textfrom("https://soundcloud.com/")}, &code);
 if(!page) return false;
 char urls[16][256];
 size_t n = 0;
 static const char open[] = "src=\"https://a-v2.sndcdn.com/assets/";
 for(strview rest = after(replytext(page), open); n < _Countof(urls) && rest.size; rest = after(rest, open)) {
  const strview name = textsplit(&(strview){rest.data, rest.size}, '"');
  snprintf(urls[n++], sizeof(*urls), "%s%.*s", open + 5, (int)name.size, name.data);
 }
 replyfree(page);
 while(n)
  if(scrape(s, urls[--n], ",client_id:\"", "\"", out, 33)) return true;
 return refused(s, "soundcloud client id was not found");
}
static jdoc *ask(src *s, const char *url) {
 char id[tokenmax + 1], full[4096];
 for(bool renew = false;; renew = true) {
  if(!tokenget(s, &client, renew, id, find)) return nullptr;
  snprintf(full, sizeof(full), "%s%cclient_id=%s", url, strchr(url, '?') ? '&' : '?', id);
  long code = 0;
  jdoc *doc = pulljson(s, (fetchreq){.url = textfrom(full)}, &code);
  if(doc || renew || (code != 401 && code != 403)) return doc;
 }
}
static bool playable(const jval *t) {
 const strview policy = jsonfield(t, "policy");
 return textis(policy, "ALLOW") || textis(policy, "MONETIZE");
}
static bool song(src *s, jval *t) {
 const strview artist = jsonfield(t, "metadata_artist");
 if(!textis(jsonfield(t, "sharing"), "public")) return true;
 return addsong(s, (trackref){.identifier = jsonfield(t, "urn"),
                              .uri = jsonfield(t, "permalink_url"),
                              .title = jsonfield(t, "title"),
                              .author = artist.size ? artist : jsonfield(jget(t, "user"), "username"),
                              .length_ms = jsonint(t, "duration"),
                              .artworkurl = jsonfield(t, "artwork_url"),
                              .isrc = jsonfield(jget(t, "publisher_metadata"), "isrc")});
}
typedef struct batch {
 uint64_t ids[50];
 size_t count;
 jdoc *doc;
} batch;
static void look(src *s, size_t i, void *data) {
 batch *b = (batch *)data + i;
 json url = {};
 add(&url, "https://api-v2.soundcloud.com/tracks?ids=");
 for(size_t k = 0; k < b->count; ++k) add(&url, "%s%" PRIu64, k ? "," : "", b->ids[k]);
 b->doc = ask(s, url.data);
 free(url.data);
}
static bool playlist(src *s, jval *p) {
 batch batches[6] = {};
 jval *items = jget(p, "tracks"), *item;
 const uint64_t have = jarrsize(items), told = juintv(jget(p, "track_count")), total = told > have ? told : have;
 size_t missing = 0, i, n;
 jarr_foreach(items, i, n, item) {
  if(i >= listmax || jget(item, "title")) continue;
  batch *b = &batches[missing++ / 50];
  b->ids[b->count++] = juintv(jget(item, "id"));
 }
 pullall(s, (missing + 49) / 50, look, batches);
 bool ok = true;
 missing = 0;
 jarr_foreach(items, i, n, item) {
  if(!ok || i >= listmax) break;
  if(jget(item, "title")) {
   ok = song(s, item);
   continue;
  }
  size_t k, count;
  jval *found = jroot(batches[missing++ / 50].doc), *full;
  jarr_foreach(found, k, count, full)
   if(jeq(jget(full, "id"), jget(item, "id"))) ok = song(s, full);
 }
 for(i = 0; i < _Countof(batches); ++i) jfree(batches[i].doc);
 char id[48];
 snprintf(id, sizeof(id), "soundcloud:playlists:%" PRIu64, juintv(jget(p, "id")));
 return ok && addlist(s, jsonfield(p, "title"),
                      (listinfo){.kind = jistrue(jget(p, "is_album")) ? "album" : "playlist",
                                 .hastotal = true,
                                 .totaltracks = total,
                                 .identifier = textfrom(id),
                                 .uri = jsonfield(p, "permalink_url"),
                                 .artworkurl = jsonfield(p, "artwork_url"),
                                 .author = jsonfield(jget(p, "user"), "username")},
                      s->list->count < total);
}
bool scload(src *s, strview id) {
 char location[2048], url[1024];
 long code;
 strview rest = id;
 if(sameci(urlhost(&rest), "on.soundcloud.com")) {
  httpreply *page = pull(s, (fetchreq){.url = id, .want = "Location", .got = location, .gotmax = sizeof(location)}, &code);
  if(!page) return false;
  replyfree(page);
  rest = textfrom(location);
  urlhost(&rest);
 }
 const strview path = urlpath(&rest);
 snprintf(url, sizeof(url), "https://soundcloud.com/%.*s", (int)path.size, path.data);
 httpreply *page = pull(s, (fetchreq){.url = textfrom(url), .htmlparts = &(htmlpart){"window.__sc_hydration = ", "</script>"}, .htmlcount = 1}, &code);
 if(!page) return false;
 jdoc *doc = jsonparse(after(replytext(page), "window.__sc_hydration = "));
 replyfree(page);
 bool ok = doc || lose(s, code == 404 ? nomatch : nonetwork, "soundcloud page unavailable");
 size_t i, n;
 jval *entry;
 jarr_foreach(jroot(doc), i, n, entry) {
  const strview kind = jsonfield(entry, "hydratable");
  jval *data = jget(entry, "data");
  if(!ok || s->list) break;
  if(textis(kind, "sound")) ok = begin(s, loadtrack) && song(s, data);
  if(textis(kind, "playlist")) ok = begin(s, loadlist) && playlist(s, data);
 }
 jfree(doc);
 return ok && (s->list || lose(s, nomatch, "soundcloud track or playlist not found"));
}
bool scsearch(src *s, strview query) {
 char url[2048];
 size_t n = (size_t)snprintf(url, sizeof(url), "https://api-v2.soundcloud.com/search/tracks?limit=%zu&q=", searchmax), i;
 if(!urlencode(url, sizeof(url), &n, query)) return unsupported(s, "search is too long");
 jdoc *doc = ask(s, url);
 bool ok = doc;
 jval *item;
 jarr_foreach(jget(jroot(doc), "collection"), i, n, item)
  if(playable(item)) ok = ok && song(s, item);
 jfree(doc);
 return ok;
}
bool scmedia(src *s, strview id, uint32_t, strview) {
 char url[2048];
 texttake(&id, "soundcloud:tracks:");
 snprintf(url, sizeof(url), "https://api-v2.soundcloud.com/tracks?ids=%.*s", (int)id.size, id.data);
 jdoc *doc = ask(s, url);
 if(!doc) return false;
 jval *track = jfirst(jroot(doc)), *item;
 strview best = {};
 bool drm = false, hls = false;
 size_t i, n;
 jarr_foreach(dig(track, "media", "transcodings"), i, n, item) {
  const strview preset = jsonfield(item, "preset"), protocol = jsonfield(jget(item, "format"), "protocol");
  drm = drm || textis(protocol, "cbc-encrypted-hls");
  if(jistrue(jget(item, "snipped"))) continue;
  const bool aac = textis(protocol, "hls") && (textis(preset, "aac_160k") || (!hls && textis(preset, "aac_96k")));
  if(!aac && (best.size || !textis(protocol, "progressive"))) continue;
  best = jsonfield(item, "url");
  hls = aac;
 }
 snprintf(url, sizeof(url), "%.*s", (int)best.size, best.data);
 const bool found = best.size;
 jfree(doc);
 if(!found) return unsupported(s, drm ? "soundcloud track is drm protected" : "no public soundcloud stream");
 doc = ask(s, url);
 const bool ok = doc && publish(s, jsonfield(jroot(doc), "url"), hls);
 jfree(doc);
 return ok;
}
