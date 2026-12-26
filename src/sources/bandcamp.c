// SPDX-License-Identifier: Apache-2.0
#include "sources.h"
#include <stdio.h>
static strview artwork(uint64_t id, char out[64]) {
 snprintf(out, 64, "https://f4.bcbits.com/img/a%010" PRIu64 "_10.jpg", id);
 return id ? textfrom(out) : (strview){};
}
static void song(src *s, uint64_t band, uint64_t track, strview uri, strview title, strview author, double seconds, strview art) {
 char id[64];
 snprintf(id, sizeof(id), "bandcamp:track:%" PRIu64 ":%" PRIu64, band, track);
 addsong(s, (trackref){.ident = textfrom(id), .uri = uri, .title = title, .author = author, .lenms = (int64_t)(seconds * 1000), .arturl = art});
}
static jdoc *details(src *s, uint64_t track) {
 char body[64];
 snprintf(body, sizeof(body), "{\"item_type\":\"track\",\"item_id\":%" PRIu64 "}", track);
 return pulljson(s, (fetchreq){.url = textfrom("https://bandcamp.com/api/player/2/player_data_web"), .body = textfrom(body)}, nullptr);
}
static jval *found(const jdoc *doc) { return jfirst(dig(jroot(doc), "tracklist", "tracks")); }
static void addmore(src *s, const jdoc *doc) {
 jval *t = found(doc);
 char art[64];
 if(jsonfield(t, "streamUrl").size)
  song(s, juintv(jget(t, "bandId")), juintv(jget(t, "id")), jsonfield(t, "url"), jsonfield(t, "title"), jsonfield(t, "artistName"), jnum(jget(t, "duration")),
       artwork(juintv(jget(t, "artId")), art));
}
static bool parseid(strview id, uint64_t *track) { return texttake(&id, "bandcamp:track:") && textsplit(&id, ':').size && asciiuint(id.data, id.size, 10, UINT64_MAX, track); }
static jdoc *attribute(strview html, const char *open) {
 const strview raw = between(html, open, "\"");
 char *text = malloc(raw.size + 8);
 jdoc *doc = jsonparse(unhtml(raw, text, raw.size + 8));
 free(text);
 return doc;
}
static void release(src *s, strview url, bool album, jval *root, uint64_t band) {
 jval *items = jget(root, "trackinfo"), *current = jget(root, "current"), *t;
 const strview artist = jsonfield(root, "artist");
 char art[64], uri[2048];
 strview path = url;
 const strview host = urlhost(&path), image = artwork(juintv(jget(root, "art_id")), art);
 size_t i, n;
 jarreach(items, i, n, t) {
  const uint64_t id = juintv(jget(t, "track_id"));
  const strview link = jsonfield(t, "title_link");
  if((!album && n > 1 && id != juintv(jget(current, "id"))) || !jsonfield(jget(t, "file"), "mp3-128").size || s->list->count == listmax) continue;
  snprintf(uri, sizeof(uri), "https://%.*s%.*s", (int)host.size, host.data, (int)link.size, link.data);
  song(s, band, id, textfrom(uri), jsonfield(t, "title"), artist, jnum(jget(t, "duration")), image);
 }
 const size_t total = jarrsize(items);
 addlist(s, jsonfield(current, "title"), (listinfo){.kind = "album", .hastotal = true, .alltracks = total, .ident = url, .uri = url, .arturl = image, .author = artist},
         s->list->count < total);
}
bool bcload(src *s, strview id) {
 static const htmlpart parts[] = {{"data-band=\"", "\""}, {"data-tralbum=\"", "\""}};
 uint64_t track;
 if(parseid(id, &track)) {
  jdoc *doc = details(s, track);
  begin(s, loadtrack);
  addmore(s, doc);
  jfree(doc);
  return doc;
 }
 strview rest = id;
 urlhost(&rest);
 const strview path = urlpath(&rest), url = {id.data, (size_t)(path.data + path.size - id.data)};
 const bool album = begins(path, "album/");
 if(!album && !begins(path, "track/")) return unsupported(s, "unsupported bandcamp link");
 long code;
 httpreply *page = pull(s, (fetchreq){.url = url, .htmlparts = parts, .htmlcount = 2}, &code);
 if(!page) return false;
 jdoc *info = attribute(replytext(page), parts[0].open), *doc = attribute(replytext(page), parts[1].open);
 replyfree(page);
 begin(s, album ? loadlist : loadtrack);
 release(s, url, album, jroot(doc), juintv(jget(jroot(info), "id")));
 jfree(info);
 jfree(doc);
 return doc || lose(s, code == 404 ? nomatch : nonetwork, "bandcamp release unavailable");
}
typedef struct hit {
 uint64_t track;
 jdoc *doc;
} hit;
static void look(src *s, size_t i, void *data) {
 hit *h = (hit *)data + i;
 h->doc = details(s, h->track);
}
bool bcsearch(src *s, strview query) {
 const strview headers[] = {textfrom("Content-Type: application/json")};
 json b = {};
 add(&b, "{\"search_filter\":\"t\",\"full_page\":true,\"search_text\":");
 quote(&b, query);
 add(&b, "}");
 jdoc *doc =
 pulljson(s, (fetchreq){.url = textfrom("https://bandcamp.com/api/bcsearch_public_api/1/autocomplete_elastic"), .body = jsonview(&b), .headers = headers, .nheads = 1}, nullptr);
 free(b.data);
 if(!doc) return false;
 hit hits[50] = {};
 size_t used = 0, i, n;
 jval *item;
 jarreach(dig(jroot(doc), "auto", "results"), i, n, item) if(used < searchmax && textis(jsonfield(item, "type"), "t")) hits[used++].track = juintv(jget(item, "id"));
 jfree(doc);
 pullall(s, used, look, hits);
 bool any = !used;
 for(i = 0; i < used; ++i) {
  any = any || hits[i].doc;
  addmore(s, hits[i].doc);
  jfree(hits[i].doc);
 }
 return any || refused(s, "bandcamp refused every track");
}
bool bcmedia(src *s, strview id, uint32_t, strview) {
 uint64_t track;
 jdoc *doc = parseid(id, &track) ? details(s, track) : nullptr;
 const bool ok = doc && publish(s, jsonfield(found(doc), "streamUrl"), false);
 jfree(doc);
 return ok;
}
