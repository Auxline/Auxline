// SPDX-License-Identifier: Apache-2.0
#include "sources/sources.h"
static jdoc *ask(src *s, const char *url) {
 jdoc *doc= pulljson(s, (fetchreq){.url= textfrom(url)}, nullptr);
 jval *last= jlast(jget(jroot(doc), "batch_result"));
 if(jsonint(jget(last ? last : jroot(doc), "error"), "code") != 4) return doc;
 jfree(doc);
 refused(s, "deezer quota exceeded");
 return nullptr;
}
static void song(src *s, jval *t, strview cover) {
 char id[24], uri[64];
 const strview artwork= jsonfield(jget(t, "album"), "cover_xl");
 if(jisfalse(jget(t, "readable"))) return;
 snprintf(id, sizeof(id), "%lu", juintv(jget(t, "id")));
 snprintf(uri, sizeof(uri), "https://www.deezer.com/track/%s", id);
 addsong(s, (trackref){.ident= textfrom(id),
                       .uri= textfrom(uri),
                       .title= jsonfield(t, "title"),
                       .author= jsonfield(jget(t, "artist"), "name"),
                       .lenms= jsonint(t, "duration") * 1000,
                       .arturl= artwork.size ? artwork : cover,
                       .isrc= jsonfield(t, "isrc")});
}
static void songs(src *s, jval *items, strview cover) {
 uz i, n;
 jval *item;
 jarreach(items, i, n, item) song(s, item, cover);
}
static bool list(src *s, jval *root, strview kind, strview id) {
 const bool album= textis(kind, "album"), artist= textis(kind, "artist");
 jval *items= album || artist ? jget(jnext(root), "data") : dig(root, "tracks", "data"), *author= artist ? root : jget(root, album ? "artist" : "creator");
 const strview cover= jsonfield(root, album ? "cover_xl" : "picture_xl");
 const u64 total= artist ? jarrsize(items) : juintv(jget(root, "nb_tracks"));
 const char *type= album ? "album" : artist ? "artist" : "playlist";
 char uri[128], url[256];
 snprintf(uri, sizeof(uri), "https://www.deezer.com/%s/%.*s", type, (int)id.size, id.data);
 songs(s, items, cover);
 for(uz at= jarrsize(items), got= 1; got && at < total && s->list->count < listmax; at+= got) {
  snprintf(url, sizeof(url), "https://api.deezer.com/%s/%.*s/tracks?index=%zu&limit=%zu", type, (int)id.size, id.data, at, listmax - s->list->count);
  jdoc *doc= ask(s, url);
  jval *page= jget(jroot(doc), "data");
  got= jarrsize(page);
  songs(s, page, cover);
  jfree(doc);
  if(!doc) return false;
 }
 addlist(
 s, jsonfield(root, artist ? "name" : "title"),
 (listinfo){
 .kind= type, .hastotal= !artist, .alltracks= total, .ident= id, .uri= textfrom(uri), .arturl= cover, .author= jsonfield(author, "name"), .authorurl= jsonfield(author, "link")},
 artist || s->list->count < total);
 return true;
}
bool dzload(src *s, strview id) {
 char location[2048], path[64], url[512];
 const bool like= texttake(&id, "dzrec:");
 if(!texttake(&id, "deezer:")) {
  if(sameci(urlhost(&id), "link.deezer.com")) {
   long code;
   snprintf(location, sizeof(location), "https://link.deezer.com/%.*s", (int)id.size, id.data);
   httpreply *page= pull(s, (fetchreq){.url= textfrom(location), .want= "Location", .got= location, .gotmax= sizeof(location)}, &code);
   if(!page) return false;
   replyfree(page);
   strview dest= between(textfrom(location), "dest=", "&");
   if(!dest.size) dest= after(textfrom(location), "dest=");
   id= textfrom(location);
   if(dest.size && urldecode(dest, location, sizeof(location), &id.size, false)) id.data= location;
   urlhost(&id);
  }
  id= urlpath(&id);
  strview rest= id;
  textsplit(&rest, '/');
  if(memchr(rest.data, '/', rest.size)) id= rest;
 }
 strview kind= textsplit(&id, memchr(id.data, '/', id.size) ? '/' : ':');
 if(like && !id.size) id= kind, kind= textfrom("track");
 const bool track= textis(kind, "track"), album= textis(kind, "album"), artist= textis(kind, "artist");
 if(!id.size || (!track && !album && !artist && !textis(kind, "playlist"))) return unsupported(s, "unsupported deezer link");
 snprintf(path, sizeof(path), "%.*s/%.*s", (int)kind.size, kind.data, (int)id.size, id.data);
 const bool both= !like && (album || artist);
 if(both)
  snprintf(url, sizeof(url), "https://api.deezer.com/batch?methods=[{\"relative_url\":\"%s\"},{\"relative_url\":\"%s/%s\",\"params\":{\"limit\":%zu}}]", path, path,
           album ? "tracks" : "top", listmax);
 else snprintf(url, sizeof(url), "https://api.deezer.com/%s", path);
 jdoc *doc= ask(s, url);
 jval *root= both ? jfirst(jget(jroot(doc), "batch_result")) : jroot(doc);
 defer jfree(doc);
 if(!doc) return false;
 if(like) {
  snprintf(url, sizeof(url), "https://api.deezer.com/artist/%lu/radio?limit=100", juintv(jget(artist ? root : jget(root, "artist"), "id")));
  jdoc *radio= ask(s, url);
  begin(s, loadfind);
  songs(s, jget(jroot(radio), "data"), (strview){});
  jfree(radio);
  return radio;
 }
 begin(s, track ? loadtrack : loadlist);
 if(!track) return jget(root, "error") || list(s, root, kind, id);
 song(s, root, (strview){});
 return !jisfalse(jget(root, "readable")) || lose(s, noaccess, "deezer track is unavailable");
}
bool dzfind(src *s, strview query) {
 char url[1024];
 uz n= (uz)snprintf(url, sizeof(url), "https://api.deezer.com/search?limit=%zu&q=", searchmax);
 if(!urlencode(url, sizeof(url), &n, query)) return unsupported(s, "search is too long");
 jdoc *doc= ask(s, url);
 songs(s, jget(jroot(doc), "data"), (strview){});
 jfree(doc);
 return doc;
}
static strview cookies[8];
static struct {
 char api[128], license[1024], sid[128];
 i64 until;
} sessions[8];
uz dzcount;
static mutex lock;
static const char *dzkey= "";
void dzinit(const char *arl, const char *key) {
 for(strview rest= (dzkey= key, textfrom(arl)); rest.size && dzcount < 8; dzcount+= cookies[dzcount].size != 0) cookies[dzcount]= textsplit(&rest, ',');
}
static void gwerror(jdoc *doc, const char *method) {
 jval *error= jget(jroot(doc), "error");
 if(!jlen(error)) return;
 const strview text= jwrite(error);
 logline(logwarn, "deezer", "%s · %.*s", method, (int)text.size, text.data), textfree(text);
}
static jdoc *gw(src *s, uz at, const char *method, strview body) {
 char url[512], header[1400], set[512]= {};
 snprintf(url, sizeof(url), "https://www.deezer.com/ajax/gw-light.php?method=%s&input=3&api_version=1.0&api_token=%s", method, sessions[at].api);
 snprintf(header, sizeof(header), "Cookie: arl=%.*s%s%s", (int)cookies[at].size, cookies[at].data, sessions[at].sid[0] ? "; sid=" : "", sessions[at].sid);
 const strview head[]= {textfrom(header), textfrom("Content-Type: application/json")};
 const bool in= sessions[at].until;
 if(in) munlock(&lock);
 jdoc *doc= pulljson(s, (fetchreq){.url= textfrom(url), .headers= head, .nheads= 2, .body= body, .want= "Set-Cookie", .got= set, .gotmax= sizeof(set)}, nullptr);
 if(in) mlock(&lock);
 if(between(textfrom(set), "sid=", ";").size) textcopyz(sessions[at].sid, between(textfrom(set), "sid=", ";"));
 return doc ? (gwerror(doc, method), doc) : nullptr;
}
static bool login(src *s, uz at) {
 if(monoms() < sessions[at].until) return sessions[at].api[0] != 0;
 jdoc *doc= (sessions[at]= (typeof(sessions[at])){}, gw(s, at, "deezer.getUserData", textfrom("{}")));
 jval *results= jget(jroot(doc), "results"), *user= jget(results, "USER");
 const strview api= jsonfield(results, "checkForm"), license= jsonfield(jget(user, "OPTIONS"), "license_token");
 const bool ok= api.size && license.size;
 if(ok) textcopyz(sessions[at].api, api), textcopyz(sessions[at].license, license), sessions[at].until= monoms() + 3600000;
 else if(doc) lose(s, noaccess, "deezer arl rejected"), sessions[at].until= monoms() + 60000;
 return jfree(doc), ok;
}
static bool stream(src *s, uz at, strview id) {
 char body[4096];
 jdoc *doc= (snprintf(body, sizeof(body), "{\"sng_ids\":[\"%.*s\"]}", (int)id.size, id.data), gw(s, at, "song.getListData", textfrom(body)));
 jval *song= jfirst(dig(jroot(doc), "results", "data"));
 const strview token= jsonfield(song, "TRACK_TOKEN"), fallback= jsonfield(jget(song, "FALLBACK"), "SNG_ID");
 if(!token.size) return doc ? (sessions[at].until= 0, jfree(doc), lose(s, nomatch, "deezer track has no stream")) : false;
 snprintf(body, sizeof(body),
          "{\"license_token\":\"%s\",\"media\":[{\"type\":\"FULL\",\"formats\":[{\"cipher\":\"BF_CBC_STRIPE\",\"format\":\"MP3_320\"},{\"cipher\":\"BF_CBC_STRIPE\",\"format\":"
          "\"MP3_128\"}]}],\"track_tokens\":[\"%.*s\"]}",
          sessions[at].license, (int)token.size, token.data);
 textcopyz(s->media->stripe, fallback.size ? fallback : id), s->media->dzkey= dzkey, jfree(doc);
 const strview headers[]= {textfrom("Content-Type: application/json")};
 munlock(&lock);
 doc= pulljson(s, (fetchreq){.url= textfrom("https://media.deezer.com/v1/get_url"), .headers= headers, .nheads= 1, .body= textfrom(body)}, nullptr);
 mlock(&lock);
 jval *first= jfirst(jget(jroot(doc), "data")), *error= jfirst(jget(first, "errors"));
 const strview url= jsonfield(jfirst(jget(jfirst(jget(first, "media")), "sources")), "url");
 const bool ok= url.size && publish(s, url, false);
 if(error) logline(logwarn, "deezer", "get_url · %ld · %.*s", jsonint(error, "code"), (int)jsonfield(error, "message").size, jsonfield(error, "message").data);
 return doc && !ok ? (lose(s, nomatch, "deezer track has no stream"), sessions[at].until= 0, jfree(doc), ok) : (jfree(doc), ok);
}
bool dzmedia(src *s, strview id, u32, strview) {
 for(uz at= (mlock(&lock), 0); at < dzcount && *dzkey; ++at)
  if(login(s, at) && stream(s, at, id)) return munlock(&lock), true;
 return munlock(&lock), false;
}
