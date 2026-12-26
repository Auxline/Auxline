// SPDX-License-Identifier: Apache-2.0
#include "sources/sources.h"
static strview unhtml(strview in, char *out, uz cap) {
 static const struct {
  const char *name;
  char code;
 } names[]= {{"amp", '&'}, {"quot", '"'}, {"apos", '\''}, {"lt", '<'}, {"gt", '>'}, {"nbsp", ' '}};
 uz n= 0;
 for(uz i= 0; i < in.size && n + 4 < cap; ++i) {
  const char *end= in.data[i] == '&' ? memchr(in.data + i, ';', in.size - i < 12 ? in.size - i : 12) : nullptr;
  u64 code= 0;
  if(end) {
   strview name= {in.data + i + 1, (uz)(end - in.data) - i - 1};
   for(uz k= 0; k < countof(names); ++k)
    if(textis(name, names[k].name)) code= (u64)names[k].code;
   if(texttake(&name, "#")) {
    const bool hex= takeci(&name, "x");
    asciiuint(name.data, name.size, hex ? 16 : 10, 0x10ffff, &code);
   }
  }
  if(!code) {
   out[n++]= in.data[i];
   continue;
  }
  i= (uz)(end - in.data);
  n= (uz)(utf8(out + n, (u32)code) - out);
 }
 return (strview){out, n};
}
static strview artwork(u64 id, char out[64]) {
 snprintf(out, 64, "https://f4.bcbits.com/img/a%010lu_10.jpg", id);
 return id ? textfrom(out) : (strview){};
}
static void song(src *s, u64 band, u64 track, strview uri, strview title, strview author, double seconds, strview art) {
 char id[64];
 snprintf(id, sizeof(id), "bandcamp:track:%lu:%lu", band, track);
 addsong(s, (trackref){.ident= textfrom(id), .uri= uri, .title= title, .author= author, .lenms= (i64)(seconds * 1000), .arturl= art});
}
static jdoc *details(src *s, u64 track) {
 char body[64];
 snprintf(body, sizeof(body), "{\"item_type\":\"track\",\"item_id\":%lu}", track);
 return pulljson(s, (fetchreq){.url= textfrom("https://bandcamp.com/api/player/2/player_data_web"), .body= textfrom(body)}, nullptr);
}
static jval *found(const jdoc *doc) { return jfirst(dig(jroot(doc), "tracklist", "tracks")); }
static void addmore(src *s, const jdoc *doc) {
 jval *t= found(doc);
 char art[64];
 if(jsonfield(t, "streamUrl").size)
  song(s, juintv(jget(t, "bandId")), juintv(jget(t, "id")), jsonfield(t, "url"), jsonfield(t, "title"), jsonfield(t, "artistName"), jnum(jget(t, "duration")),
       artwork(juintv(jget(t, "artId")), art));
}
static bool parseid(strview id, u64 *track) { return texttake(&id, "bandcamp:track:") && textsplit(&id, ':').size && asciiuint(id.data, id.size, 10, u64max, track); }
static jdoc *attribute(strview html, const char *open) {
 const strview raw= between(html, open, "\"");
 char *text= malloc(raw.size + 72);
 return jparseown(text, unhtml(raw, text, raw.size + 8).size, raw.size + 72);
}
static void release(src *s, strview url, bool album, jval *root, u64 band) {
 jval *items= jget(root, "trackinfo"), *current= jget(root, "current"), *t;
 const strview artist= jsonfield(root, "artist");
 char art[64], uri[2048];
 strview path= url;
 const strview host= urlhost(&path), image= artwork(juintv(jget(root, "art_id")), art);
 uz i, n;
 jarreach(items, i, n, t) {
  const u64 id= juintv(jget(t, "track_id"));
  const strview link= jsonfield(t, "title_link");
  if((!album && n > 1 && id != juintv(jget(current, "id"))) || !jsonfield(jget(t, "file"), "mp3-128").size || s->list->count == listmax) continue;
  snprintf(uri, sizeof(uri), "https://%.*s%.*s", (int)host.size, host.data, (int)link.size, link.data);
  song(s, band, id, textfrom(uri), jsonfield(t, "title"), artist, jnum(jget(t, "duration")), image);
 }
 const uz total= jarrsize(items);
 addlist(s, jsonfield(current, "title"), (listinfo){.kind= "album", .hastotal= true, .alltracks= total, .ident= url, .uri= url, .arturl= image, .author= artist},
         s->list->count < total);
}
bool bcload(src *s, strview id) {
 static const htmlpart parts[]= {{"data-band=\"", "\""}, {"data-tralbum=\"", "\""}};
 u64 track;
 if(parseid(id, &track)) {
  jdoc *doc= details(s, track);
  begin(s, loadtrack);
  addmore(s, doc);
  jfree(doc);
  return doc;
 }
 strview rest= id;
 urlhost(&rest);
 const strview path= urlpath(&rest), url= {id.data, (uz)(path.data + path.size - id.data)};
 const bool album= begins(path, "album/");
 if(!album && !begins(path, "track/")) return unsupported(s, "unsupported bandcamp link");
 long code;
 httpreply *page= pull(s, (fetchreq){.url= url, .htmlparts= parts, .htmlcount= 2}, &code);
 if(!page) return false;
 jdoc *info= attribute(replytext(page), parts[0].open), *doc= attribute(replytext(page), parts[1].open);
 replyfree(page);
 begin(s, album ? loadlist : loadtrack);
 release(s, url, album, jroot(doc), juintv(jget(jroot(info), "id")));
 jfree(info);
 jfree(doc);
 return doc || lose(s, code == 404 ? nomatch : nonetwork, "bandcamp release unavailable");
}
typedef struct hit {
 u64 track;
 jdoc *doc;
} hit;
static void look(src *s, uz i, void *data) {
 hit *h= (hit *)data + i;
 h->doc= details(s, h->track);
}
bool bcsearch(src *s, strview query) {
 const strview headers[]= {textfrom("Content-Type: application/json")};
 json b= {};
 add(&b, "{\"search_filter\":\"t\",\"full_page\":true,\"search_text\":");
 quote(&b, query);
 add(&b, "}");
 jdoc *doc=
 pulljson(s, (fetchreq){.url= textfrom("https://bandcamp.com/api/bcsearch_public_api/1/autocomplete_elastic"), .body= jsonview(&b), .headers= headers, .nheads= 1}, nullptr);
 free(b.data);
 if(!doc) return false;
 hit hits[50]= {};
 uz used= 0, i, n;
 jval *item;
 jarreach(dig(jroot(doc), "auto", "results"), i, n, item) if(used < searchmax && textis(jsonfield(item, "type"), "t")) hits[used++].track= juintv(jget(item, "id"));
 jfree(doc);
 pullall(s, used, look, hits);
 bool any= !used;
 for(i= 0; i < used; ++i) {
  any= any || hits[i].doc;
  addmore(s, hits[i].doc);
  jfree(hits[i].doc);
 }
 return any || refused(s, "bandcamp refused every track");
}
bool bcmedia(src *s, strview id, u32, strview) {
 u64 track;
 jdoc *doc= parseid(id, &track) ? details(s, track) : nullptr;
 const bool ok= doc && publish(s, jsonfield(found(doc), "streamUrl"), false);
 jfree(doc);
 return ok;
}
