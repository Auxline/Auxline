// SPDX-License-Identifier: Apache-2.0
#include "sources.h"
#include <stdio.h>
static token access, hash;
static bool findaccess(src *s, char *out) { return scrape(s, "https://open.spotify.com/embed/track/4cOdK2wGLETKBW3PvgPWqT", "\"accessToken\":\"", "\"", out, tokenmax); }
static bool findhash(src *s, char *out) {
 char name[256], url[512], key[32];
 long code;
 if(!scrape(s, "https://open.spotify.com/", "src=\"https://open.spotifycdn.com/cdn/build/web-player/web-player.", "\"", name, sizeof(name))) return false;
 snprintf(url, sizeof(url), "https://open.spotifycdn.com/cdn/build/web-player/web-player.%s", name);
 httpreply *page = pull(s, (fetchreq){.url = textfrom(url)}, &code);
 if(!page) return false;
 strview js = replytext(page);
 const char *end = htmlfind(js, ":\"xpui-routes-search\""), *id = end;
 while(id && id > js.data && asciidigit((unsigned char)id[-1])) --id;
 snprintf(key, sizeof(key), "%.*s:\"", (int)(end - id), id ? id : "");
 bool found = false;
 while(id && !found && (js = after(js, key)).size) {
  strview rest = js;
  const strview chunk = textsplit(&rest, '"');
  if(chunk.size != 8) continue;
  snprintf(url, sizeof(url), "https://open.spotifycdn.com/cdn/build/web-player/xpui-routes-search.%.*s.js", (int)chunk.size, chunk.data);
  found = scrape(s, url, "\"searchTracks\",\"query\",\"", "\"", out, tokenmax);
 }
 replyfree(page);
 return found || refused(s, "spotify search hash was not found");
}
static bool embedsong(src *s, yyjson_val *t, strview id, strview artwork) {
 char names[1024], uri[96];
 size_t used = 0, i, n;
 yyjson_val *artist;
 if(!yyjson_is_true(yyjson_obj_get(t, "isPlayable"))) return true;
 yyjson_arr_foreach(yyjson_obj_get(t, "artists"), i, n, artist) addname(names, &used, jsonfield(artist, "name"));
 snprintf(uri, sizeof(uri), "https://open.spotify.com/track/%.*s", (int)id.size, id.data);
 return addsong(s, (trackref){.identifier = id,
                              .uri = textfrom(uri),
                              .title = jsonfield(t, "title"),
                              .author = used ? (strview){names, used} : jsonfield(t, "subtitle"),
                              .length_ms = jsonint(t, "duration"),
                              .artworkurl = artwork});
}
bool spotifyload(src *s, strview id) {
 static const htmlpart state = {"<script id=\"__NEXT_DATA__\" type=\"application/json\">", "</script>"};
 char sep = ':', url[256];
 if(!texttake(&id, "spotify:")) {
  urlhost(&id);
  id = urlpath(&id);
  sep = '/';
  if(textstarts(id, "intl-")) textsplit(&id, sep);
 }
 const strview kind = textsplit(&id, sep);
 const bool track = textis(kind, "track"), album = textis(kind, "album"), artist = textis(kind, "artist");
 if(!id.size || (!track && !album && !artist && !textis(kind, "playlist"))) return unsupported(s, "unsupported spotify link");
 const char *type = album ? "album" : artist ? "artist" : "playlist";
 snprintf(url, sizeof(url), "https://open.spotify.com/embed/%.*s/%.*s", (int)kind.size, kind.data, (int)id.size, id.data);
 long code;
 httpreply *page = pull(s, (fetchreq){.url = textfrom(url), .htmlparts = &state, .htmlcount = 1}, &code);
 if(!page) return false;
 yyjson_doc *doc = jsonparse(after(replytext(page), state.open));
 yyjson_val *entity = dig(yyjson_doc_get_root(doc), "props", "pageProps", "state", "data", "entity"), *items = yyjson_obj_get(entity, "trackList"), *item;
 const strview artwork = biggest(dig(entity, "visualIdentity", "image"), "maxWidth");
 bool ok = entity ? begin(s, track ? loadtrack : loadlist) : lose(s, code == 404 ? nomatch : nonetwork, "spotify resource unavailable");
 if(ok && track) ok = embedsong(s, entity, id, artwork);
 size_t i, n;
 yyjson_arr_foreach(items, i, n, item) {
  strview uri = jsonfield(item, "uri");
  if(!ok || track || !texttake(&uri, "spotify:track:") || s->list->count == listmax) continue;
  ok = embedsong(s, item, uri, artwork);
 }
 snprintf(url, sizeof(url), "https://open.spotify.com/%.*s/%.*s", (int)kind.size, kind.data, (int)id.size, id.data);
 ok = ok && (track || addlist(s, jsonfield(entity, "title"),
                              (listinfo){.kind = type, .identifier = id, .uri = textfrom(url), .artworkurl = artwork, .author = jsonfield(entity, artist ? "title" : "subtitle")},
                              !album || s->list->count < yyjson_arr_size(items)));
 yyjson_doc_free(doc);
 replyfree(page);
 return ok;
}
static bool song(src *s, yyjson_val *t) {
 char names[1024], uri[96];
 size_t used = 0, i, n;
 yyjson_val *artist;
 const strview id = jsonfield(t, "id");
 if(!textis(jsonfield(t, "__typename"), "Track")) return true;
 yyjson_arr_foreach(dig(t, "artists", "items"), i, n, artist) addname(names, &used, jsonfield(yyjson_obj_get(artist, "profile"), "name"));
 snprintf(uri, sizeof(uri), "https://open.spotify.com/track/%.*s", (int)id.size, id.data);
 return addsong(s, (trackref){.identifier = id,
                              .uri = textfrom(uri),
                              .title = jsonfield(t, "name"),
                              .author = {names, used},
                              .length_ms = jsonint(yyjson_obj_get(t, "duration"), "totalMilliseconds"),
                              .artworkurl = jsonfield(yyjson_arr_get_first(dig(t, "albumOfTrack", "coverArt", "sources")), "url")});
}
bool spotifysearch(src *s, strview query) {
 char bearer[tokenmax + 1], sha[tokenmax + 1], header[tokenmax + 32];
 for(bool renew = false, rehash = false;;) {
  if(!tokenget(s, &access, renew, bearer, findaccess) || !tokenget(s, &hash, rehash, sha, findhash)) return false;
  json b = {};
  add(
  &b,
  "{\"operationName\":\"searchTracks\",\"variables\":{\"offset\":0,\"limit\":%zu,\"numberOfTopResults\":3,\"includeAudiobooks\":true,\"includePreReleases\":false,\"searchTerm\":",
  searchmax);
  quote(&b, query);
  add(&b, "},\"extensions\":{\"persistedQuery\":{\"version\":1,\"sha256Hash\":\"%s\"}}}", sha);
  snprintf(header, sizeof(header), "Authorization: Bearer %s", bearer);
  const strview headers[] = {textfrom(header), textfrom("Accept: application/json"), textfrom("Content-Type: application/json")};
  long code = 0;
  yyjson_doc *doc =
  pulljson(s, (fetchreq){.url = textfrom("https://api-partner.spotify.com/pathfinder/v2/query"), .headers = headers, .headercount = 3, .body = jsonview(&b)}, &code);
  free(b.data);
  if(!doc && (code == 401 || code == 403) && !renew) renew = true;
  else if(!doc && code == 412 && !rehash) rehash = true;
  else {
   bool ok = doc;
   size_t i, n;
   yyjson_val *item;
   yyjson_arr_foreach(dig(yyjson_doc_get_root(doc), "data", "searchV2", "tracksV2", "items"), i, n, item) ok = ok && song(s, dig(item, "item", "data"));
   yyjson_doc_free(doc);
   return ok;
  }
 }
}
strview spotifyisrc(strview id, stopflag *cancel, char isrc[13]) {
 static const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
 const char *why;
 src s = {.entry = &allsources[1], .cancel = cancel, .until = mono_ms() + 5000, .why = &why};
 char bearer[tokenmax + 1], url[128], header[tokenmax + 32];
 unsigned _BitInt(128) gid = 0;
 for(size_t i = 0; i < id.size; ++i) gid = gid * 62 + (unsigned)(strchr(digits, id.data[i]) - digits);
 snprintf(url, sizeof(url), "https://spclient.wg.spotify.com/metadata/4/track/%016" PRIx64 "%016" PRIx64, (uint64_t)(gid >> 64), (uint64_t)gid);
 yyjson_doc *doc = nullptr;
 long code;
 for(int tries = 0; !doc && tries < 2 && tokenget(&s, &access, tries, bearer, findaccess); ++tries) {
  snprintf(header, sizeof(header), "Authorization: Bearer %s", bearer);
  const strview headers[] = {textfrom(header), textfrom("Accept: application/json")};
  doc = pulljson(&s, (fetchreq){.url = textfrom(url), .headers = headers, .headercount = 2}, &code);
 }
 const strview own = jsonfield(yyjson_arr_get_first(yyjson_obj_get(yyjson_doc_get_root(doc), "external_id")), "id");
 const strview found = own.size == 12 ? textcopyz(isrc, own) : (strview){};
 yyjson_doc_free(doc);
 return found;
}
