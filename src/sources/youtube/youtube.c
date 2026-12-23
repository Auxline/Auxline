// SPDX-License-Identifier: Apache-2.0
#include "form.h"
#include "youtube.h"
#include <stdio.h>
static bool search(src *s, strview query) {
 yyjson_doc *doc = ytask(s, ytembedded, "search", "query", query, "EgIQAQ==", (strview){});
 yyjson_val *section, *item;
 bool ok = doc && begin(s, loadsearch);
 size_t i, n, j, m;
 yyjson_arr_foreach(dig(yyjson_doc_get_root(doc), "contents", "sectionListRenderer", "contents"), i, n, section) {
  yyjson_arr_foreach(dig(section, "itemSectionRenderer", "contents"), j, m, item) {
   song t;
   if(ok && s->list->count < searchmax && ytvideo(yyjson_obj_get(item, "compactVideoRenderer"), &t) && !hasid(s->list, t.id)) ok = ytadd(s, &t);
  }
 }
 yyjson_doc_free(doc);
 return ok;
}
static bool suggest(src *s, yyjson_val *items, strview video) {
 size_t i, n;
 yyjson_val *item;
 yyjson_arr_foreach(items, i, n, item) {
  yyjson_val *section = dig(item, "itemSectionRenderer", "contents");
  song t;
  if(section ? !suggest(s, section, video) : false) return false;
  if(section || s->list->count == 25 || (!ytvideo(yyjson_obj_get(item, "compactVideoRenderer"), &t) && !ytlockup(yyjson_obj_get(item, "lockupViewModel"), &t))) continue;
  if(!textequal(t.id, video) && !hasid(s->list, t.id) && !ytadd(s, &t)) return false;
 }
 return true;
}
static bool related(src *s, strview video) {
 yyjson_doc *doc = ytask(s, ytweb, "next", "videoId", video, nullptr, (strview){});
 yyjson_val *side = dig(yyjson_doc_get_root(doc), "contents", "twoColumnWatchNextResults", "secondaryResults", "secondaryResults");
 const bool ok = doc && begin(s, loadsearch) && suggest(s, yyjson_is_arr(side) ? side : yyjson_obj_get(side, "results"), video);
 yyjson_doc_free(doc);
 return ok;
}
static bool single(src *s, strview id, int64_t position_ms) {
 yyjson_doc *doc = ytplayer(s, id);
 if(!doc) return false;
 yyjson_val *root = yyjson_doc_get_root(doc), *v = yyjson_obj_get(root, "videoDetails");
 const int64_t length = ytclock(jsonfield(v, "lengthSeconds"));
 trackopt options[32];
 char uri[64];
 snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s", (int)id.size, id.data);
 const bool ok = !length || !ytfinite(v) ? unsupported(s, "unsupported youtube video")
                                         : begin(s, loadtrack) && addsong(s, (trackref){.identifier = id,
                                                                                        .uri = textfrom(uri),
                                                                                        .title = jsonfield(v, "title"),
                                                                                        .author = jsonfield(v, "author"),
                                                                                        .length_ms = length,
                                                                                        .position_ms = position_ms < length ? position_ms : 0,
                                                                                        .artworkurl = ytimage(yyjson_obj_get(v, "thumbnail")),
                                                                                        .audiotracks = options,
                                                                                        .trackcount = ytoptions(root, options)});
 yyjson_doc_free(doc);
 return ok;
}
static strview param(strview query, const char *name) {
 while(query.size) {
  strview value = textsplit(&query, '&');
  if(textis(textsplit(&value, '='), name)) return value;
 }
 return (strview){};
}
typedef struct route {
 strview video, list, channel, query;
 int64_t position_ms;
 bool music, search;
} route;
static route parse(strview url) {
 route r = {.video = ytisid(url) ? url : (strview){}};
 const strview host = urlhost(&url);
 if(!host.size) return r;
 strview path = urlpath(&url);
 const strview head = textsplit(&path, '/'), start = param(url, "t").size ? param(url, "t") : param(url, "start");
 r.music = sameci(host, "music.youtube.com");
 r.position_ms = clock_ms(start);
 r.search = textis(head, "search") || textis(head, "results");
 if(r.search) {
  r.query = param(url, "search_query").size ? param(url, "search_query") : param(url, "q");
  return r;
 }
 r.list = param(url, "list");
 r.video = textis(head, "watch") ? param(url, "v") : sameci(host, "youtu.be") ? head : path;
 if(r.music && (textis(head, "browse") || textis(head, "channel"))) {
  texttake(&path, "MPLA");
  if(textstarts(path, "UC")) r.channel = path;
  else if(texttake(&path, "VL") || textstarts(path, "MPRE")) r.list = path;
 }
 if(!ytisid(r.video)) r.video = (strview){};
 if(r.video.size && (textis(r.list, "LM") || textis(r.list, "LL"))) r.list = (strview){};
 return r;
}
bool ytload(src *s, strview id) {
 if(texttake(&id, "ytsearch:")) return search(s, id);
 const bool radio = texttake(&id, "ytmradio:"), artist = radio || texttake(&id, "ytmartist:"), music = texttake(&id, "ytmrec:"), more = music || texttake(&id, "ytrec:");
 const route r = parse(id);
 char query[512];
 size_t size;
 if(artist && !r.channel.size) {
  texttake(&id, "MPLA");
  return textstarts(id, "UC") ? ytartist(s, id, radio) : unsupported(s, "unsupported youtube music artist");
 }
 if(more) return !r.video.size ? unsupported(s, "unsupported youtube seed") : music ? ytrelated(s, r.video) : related(s, r.video);
 if(r.search) {
  if(!urldecode(r.query, query, sizeof(query), &size, true)) return unsupported(s, "search is too long");
  return r.music ? begin(s, loadsearch) && ytsongs(s, (strview){query, size}) : search(s, (strview){query, size});
 }
 if(textstarts(r.list, "MPRE")) return ytalbum(s, r.list);
 if(r.list.size) return ytplaylist(s, r.list, r.video, r.position_ms);
 if(r.video.size) return single(s, r.video, r.position_ms);
 return r.channel.size ? ytartist(s, r.channel, radio) : unsupported(s, "unsupported youtube link");
}
