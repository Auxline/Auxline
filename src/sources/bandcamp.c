// SPDX-License-Identifier: Apache-2.0
#include "sources.h"
#include <stdio.h>
static strview artwork(const jval *root, char out[64]) {
 const uint64_t id = juintv(jget(root, "art_id"));
 snprintf(out, 64, "https://f4.bcbits.com/img/a%010" PRIu64 "_10.jpg", id);
 return id ? textfrom(out) : (strview){};
}
static bool song(src *s, uint64_t band, uint64_t track, strview uri, strview title, strview author, double seconds, strview art) {
 char id[64];
 snprintf(id, sizeof(id), "bandcamp:track:%" PRIu64 ":%" PRIu64, band, track);
 return addsong(s, (trackref){.identifier = textfrom(id), .uri = uri, .title = title, .author = author, .length_ms = (int64_t)(seconds * 1000), .artworkurl = art});
}
static jdoc *details(src *s, uint64_t band, uint64_t track) {
 char url[192];
 snprintf(url, sizeof(url), "https://bandcamp.com/api/mobile/24/tralbum_details?band_id=%" PRIu64 "&tralbum_id=%" PRIu64 "&tralbum_type=t", band, track);
 return pulljson(s, (fetchreq){.url = textfrom(url)}, nullptr);
}
static jval *find(jval *root, uint64_t track) {
 size_t i, n;
 jval *item;
 jarr_foreach(jget(root, "tracks"), i, n, item)
  if(juintv(jget(item, "track_id")) == track && jistrue(jget(item, "is_streamable"))) return item;
 return nullptr;
}
static bool adddetails(src *s, const jdoc *doc, uint64_t band, uint64_t track) {
 jval *root = jroot(doc), *t = find(root, track);
 char art[64];
 return !jsonfield(jget(t, "streaming_url"), "mp3-128").size ||
        song(s, band, track, jsonfield(root, "bandcamp_url"), jsonfield(t, "title"), jsonfield(root, "tralbum_artist"), jnum(jget(t, "duration")), artwork(root, art));
}
static bool parseid(strview id, uint64_t *band, uint64_t *track) {
 const strview first = texttake(&id, "bandcamp:track:") ? textsplit(&id, ':') : (strview){};
 return asciiuint(first.data, first.size, 10, UINT64_MAX, band) && asciiuint(id.data, id.size, 10, UINT64_MAX, track);
}
static jdoc *attribute(strview html, const char *open) {
 const strview raw = between(html, open, "\"");
 char *text = malloc(raw.size + 8);
 jdoc *doc = text ? jsonparse(htmldecode(raw, text, raw.size + 8)) : nullptr;
 free(text);
 return doc;
}
static bool release(src *s, strview url, bool album, jval *root, uint64_t band) {
 jval *items = jget(root, "trackinfo"), *current = jget(root, "current"), *t;
 const strview artist = jsonfield(root, "artist");
 char art[64], uri[2048];
 strview path = url;
 const strview host = urlhost(&path), image = artwork(root, art);
 size_t i, n;
 jarr_foreach(items, i, n, t) {
  const uint64_t id = juintv(jget(t, "track_id"));
  const strview link = jsonfield(t, "title_link");
  if((!album && n > 1 && id != juintv(jget(current, "id"))) || !jsonfield(jget(t, "file"), "mp3-128").size || s->list->count == listmax) continue;
  snprintf(uri, sizeof(uri), "https://%.*s%.*s", (int)host.size, host.data, (int)link.size, link.data);
  if(!song(s, band, id, textfrom(uri), jsonfield(t, "title"), artist, jnum(jget(t, "duration")), image)) return false;
 }
 const size_t total = jarrsize(items);
 return !album ||
        addlist(s, jsonfield(current, "title"),
                (listinfo){.kind = "album", .hastotal = true, .totaltracks = total, .identifier = url, .uri = url, .artworkurl = image, .author = artist}, s->list->count < total);
}
bool bcload(src *s, strview id) {
 static const htmlpart parts[] = {{"data-band=\"", "\""}, {"data-tralbum=\"", "\""}};
 uint64_t band, track;
 if(parseid(id, &band, &track)) {
  jdoc *doc = details(s, band, track);
  const bool ok = doc && begin(s, loadtrack) && adddetails(s, doc, band, track);
  jfree(doc);
  return ok;
 }
 strview rest = id;
 urlhost(&rest);
 const strview path = urlpath(&rest), url = {id.data, (size_t)(path.data + path.size - id.data)};
 const bool album = textstarts(path, "album/");
 if(!album && !textstarts(path, "track/")) return unsupported(s, "unsupported bandcamp link");
 long code;
 httpreply *page = pull(s, (fetchreq){.url = url, .htmlparts = parts, .htmlcount = 2}, &code);
 if(!page) return false;
 jdoc *info = attribute(replytext(page), parts[0].open), *doc = attribute(replytext(page), parts[1].open);
 replyfree(page);
 const bool ok = doc ? begin(s, album ? loadlist : loadtrack) && release(s, url, album, jroot(doc), juintv(jget(jroot(info), "id")))
                     : lose(s, code == 404 ? nomatch : nonetwork, "bandcamp release unavailable");
 jfree(info);
 jfree(doc);
 return ok;
}
typedef struct hit {
 uint64_t band, track;
 jdoc *doc;
} hit;
static void look(src *s, size_t i, void *data) {
 hit *h = (hit *)data + i;
 h->doc = details(s, h->band, h->track);
}
bool bcsearch(src *s, strview query) {
 const strview headers[] = {textfrom("Content-Type: application/json")};
 json b = {};
 add(&b, "{\"search_filter\":\"t\",\"full_page\":true,\"search_text\":");
 quote(&b, query);
 add(&b, "}");
 jdoc *doc = pulljson(
 s, (fetchreq){.url = textfrom("https://bandcamp.com/api/bcsearch_public_api/1/autocomplete_elastic"), .body = jsonview(&b), .headers = headers, .headercount = 1}, nullptr);
 free(b.data);
 if(!doc) return false;
 hit hits[50] = {};
 size_t used = 0, i, n;
 jval *item;
 jarr_foreach(dig(jroot(doc), "auto", "results"), i, n, item)
  if(used < searchmax && textis(jsonfield(item, "type"), "t")) hits[used++] = (hit){.band = juintv(jget(item, "band_id")), .track = juintv(jget(item, "id"))};
 jfree(doc);
 pullall(s, used, look, hits);
 bool ok = true, any = !used;
 for(i = 0; i < used; ++i) {
  any = any || hits[i].doc;
  ok = ok && (!hits[i].doc || adddetails(s, hits[i].doc, hits[i].band, hits[i].track));
  jfree(hits[i].doc);
 }
 return any ? ok : refused(s, "bandcamp refused every track");
}
bool bcmedia(src *s, strview id, uint32_t, strview) {
 uint64_t band, track;
 jdoc *doc = parseid(id, &band, &track) ? details(s, band, track) : nullptr;
 const bool ok = doc && publish(s, jsonfield(jget(find(jroot(doc), track), "streaming_url"), "mp3-128"), false);
 jfree(doc);
 return ok;
}
