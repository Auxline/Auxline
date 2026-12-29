// SPDX-License-Identifier: Apache-2.0
#include "sources/sources.h"
static token access;
static bool findaccess(src *s, char *out) { return scrape(s, "https://open.spotify.com/embed/track/4cOdK2wGLETKBW3PvgPWqT", "\"accessToken\":\"", "\"", out, tokenmax); }
static jdoc *ask(src *s, const char *url, strview body) {
 char bearer[tokenmax + 1], header[tokenmax + 32];
 jdoc *doc= nullptr;
 for(int tries= 0; !doc && tries < 2 && tokenget(s, &access, tries, bearer, findaccess); ++tries) {
  snprintf(header, sizeof(header), "Authorization: Bearer %s", bearer);
  const strview headers[]= {textfrom(header), textfrom("Accept: application/json"), textfrom("Content-Type: application/json")};
  doc= pulljson(s, (fetchreq){.url= textfrom(url), .headers= headers, .nheads= 3, .body= body}, nullptr);
 }
 return doc;
}
static jdoc *query(src *s, json b, const char *name, const char *sha) {
 add(&b, "},\"operationName\":\"%s\",\"extensions\":{\"persistedQuery\":{\"version\":1,\"sha256Hash\":\"%s\"}}}", name, sha);
 jdoc *doc= ask(s, "https://api-partner.spotify.com/pathfinder/v2/query", jsonview(&b));
 free(b.data);
 return doc;
}
static strview artists(jval *t, char names[1024]) {
 uz used= 0, i, n;
 jval *artist;
 jarreach(dig(t, "artists", "items"), i, n, artist) addname(names, &used, jsonfield(jget(artist, "profile"), "name"));
 return (strview){names, used};
}
static void song(src *s, jval *t, strview art) {
 char names[1024], uri[96];
 strview id= jsonfield(t, "uri");
 const strview own= biggest(dig(t, "albumOfTrack", "coverArt", "sources"), "width");
 jval *time= jget(t, "duration");
 if(!texttake(&id, "spotify:track:")) return;
 snprintf(uri, sizeof(uri), "https://open.spotify.com/track/%.*s", (int)id.size, id.data);
 addsong(s, (trackref){.ident= id,
                       .uri= textfrom(uri),
                       .title= jsonfield(t, "name"),
                       .author= artists(t, names),
                       .lenms= jsonint(time ? time : jget(t, "trackDuration"), "totalMilliseconds"),
                       .arturl= own.size ? own : art});
}
bool spotload(src *s, strview id) {
 char sep= ':', url[256], link[384], names[1024];
 const bool like= texttake(&id, "sprec:");
 if(!texttake(&id, "spotify:")) {
  urlhost(&id);
  id= urlpath(&id);
  sep= '/';
  if(begins(id, "intl-")) textsplit(&id, sep);
 }
 strview kind= textsplit(&id, sep);
 if(like && !id.size) id= kind, kind= textfrom("track");
 const bool track= textis(kind, "track"), album= textis(kind, "album"), artist= textis(kind, "artist");
 if(!id.size || (!track && !album && !artist && !textis(kind, "playlist"))) return unsupported(s, "unsupported spotify link");
 const char *type= album ? "album" : artist ? "artist" : "playlist";
 snprintf(url, sizeof(url), "spotify:%.*s:%.*s", (int)kind.size, kind.data, (int)id.size, id.data);
 if(like) {
  snprintf(link, sizeof(link), "https://spclient.wg.spotify.com/inspiredby-mix/v2/seed_to_playlist/%s?response-format=json", url);
  jdoc *mix= ask(s, link, (strview){});
  const strview uri= jsonfield(jfirst(jget(jroot(mix), "mediaItems")), "uri");
  snprintf(url, sizeof(url), "%.*s", (int)uri.size, uri.data);
  jfree(mix);
  return spotload(s, textfrom(url));
 }
 json b= {};
 add(&b, "{\"variables\":{\"uri\":\"%s\",\"uris\":[\"%s\"],\"offset\":0,\"limit\":%zu,\"includePrerelease\":false", url, url, listmax);
 jdoc *doc= track      ? query(s, b, "decorateContextTracks", "383de00240775c39a6afe0b1055dc562b2a3930894201f9762f3fc32a74971c7")
            : album    ? query(s, b, "getAlbum", "97dd13a1f28c80d66115a13697a7ffd94fe3bebdb94da42159456e1d82bfee76")
              : artist ? query(s, b, "queryArtistOverview", "da986392124383827dc03cbb3d66c1de81225244b6e20f8d78f9f802cc43df6e")
                       : query(s, b, "fetchPlaylist", "19ff1327c29e99c208c86d7a9d8f1929cfdf3d3202a0ff4253c821f1901aa94d");
 if(!doc) return false;
 jval *data= jget(jroot(doc), "data"), *list= jget(data, album ? "albumUnion" : artist ? "artistUnion" : "playlistV2"), *item;
 jval *songs= track ? data : artist ? dig(list, "discography", "topTracks") : jget(list, album ? "tracksV2" : "content");
 jval *image= album ? jget(list, "coverArt") : artist ? dig(list, "visuals", "avatarImage") : jfirst(dig(list, "images", "items"));
 const strview name= jsonfield(artist ? jget(list, "profile") : list, "name"), art= biggest(jget(image, "sources"), "width");
 begin(s, track ? loadtrack : loadlist);
 uz i, n;
 jarreach(jget(songs, track ? "tracks" : "items"), i, n, item) song(s, track ? item : album || artist ? jget(item, "track") : dig(item, "itemV2", "data"), art);
 snprintf(url, sizeof(url), "https://open.spotify.com/%s/%.*s", type, (int)id.size, id.data);
 addlist(s, name,
         (listinfo){.kind= type,
                    .ident= id,
                    .uri= textfrom(url),
                    .arturl= art,
                    .author= artist  ? name
                             : album ? artists(list, names)
                                     : jsonfield(dig(list, "ownerV2", "data"), "name")},
         artist || (i64)s->list->count < jsonint(songs, "totalCount"));
 jfree(doc);
 return s->list->count || lose(s, nomatch, "spotify resource unavailable");
}
bool spotfind(src *s, strview text) {
 json b= {};
 add(&b, "{\"variables\":{\"limit\":%zu,\"searchTerm\":", searchmax);
 quote(&b, text);
 jdoc *doc= query(s, b, "searchTracks", "bc1ca2fcd0ba1013a0fc88e6cc4f190af501851e3dafd3e1ef85840297694428");
 uz i, n;
 jval *item;
 jarreach(dig(jroot(doc), "data", "searchV2", "tracksV2", "items"), i, n, item) song(s, dig(item, "item", "data"), (strview){});
 jfree(doc);
 return doc;
}
strview spotisrc(strview id, stopflag *cancel, char isrc[13]) {
 static const char digits[]= "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
 const char *why;
 src s= {.entry= &allsrc[1], .cancel= cancel, .until= monoms() + 5000, .why= &why};
 char url[128];
 unsigned _BitInt(128) gid= 0;
 for(uz i= 0; i < id.size; ++i) gid= gid * 62 + (unsigned)(strchr(digits, id.data[i]) - digits);
 snprintf(url, sizeof(url), "https://spclient.wg.spotify.com/metadata/4/track/%016lx%016lx", (u64)(gid >> 64), (u64)gid);
 jdoc *doc= ask(&s, url, (strview){});
 const strview own= jsonfield(jfirst(jget(jroot(doc), "external_id")), "id");
 const strview found= own.size == 12 ? textcopyz(isrc, own) : (strview){};
 jfree(doc);
 return found;
}
