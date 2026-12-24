// SPDX-License-Identifier: Apache-2.0
#include "youtube.h"
#include <stdio.h>
yyjson_doc *ytask(src *s, ytclient client, const char *endpoint, const char *key, strview value, const char *params, strview video) {
 static const char *const names[] = {"WEB", "WEB_REMIX", "TVHTML5_SIMPLY_EMBEDDED_PLAYER"}, *const versions[] = {"2.20250101.00.00", "1.20261213.16.00", "2.0"};
 const strview headers[] = {textfrom("Content-Type: application/json"), textfrom("Accept-Language: en-US,en;q=0.9")};
 char url[96];
 json b = {};
 snprintf(url, sizeof(url), "https://%s.youtube.com/youtubei/v1/%s?prettyPrint=false", client == ytremix ? "music" : "www", endpoint);
 add(&b, "{\"context\":{\"client\":{\"clientName\":\"%s\",\"clientVersion\":\"%s\",\"hl\":\"en\"}},\"%s\":", names[client], versions[client], key);
 quote(&b, value);
 if(params && *params) add(&b, ",\"params\":\"%s\"", params);
 if(video.size) {
  add(&b, ",\"videoId\":");
  quote(&b, video);
 }
 add(&b, "}");
 yyjson_doc *doc = pulljson(s, (fetchreq){.url = textfrom(url), .body = jsonview(&b), .headers = headers, .headercount = 2, .v6 = *endpoint == 's'}, nullptr);
 free(b.data);
 return doc;
}
strview ytartists(yyjson_val *runs, char out[1024]) {
 size_t used = 0, i, n;
 yyjson_val *run;
 yyjson_arr_foreach(runs, i, n, run) {
  const strview type = jsonfield(dig(run, "navigationEndpoint", "browseEndpoint", "browseEndpointContextSupportedConfigs", "browseEndpointContextMusicConfig"), "pageType");
  if(textis(type, "MUSIC_PAGE_TYPE_ARTIST") || textis(type, "MUSIC_PAGE_TYPE_USER_CHANNEL")) addname(out, &used, texttrim(jsonfield(run, "text")));
 }
 return (strview){out, used};
}
bool ytrow(yyjson_val *node, song *t) {
 static const char *const kinds[] = {"Song", "Video", "Album", "Single", "EP"};
 char text[1024];
 size_t i, n;
 yyjson_val *item, *columns = yyjson_obj_get(node, "flexColumns"), *details = dig(yyjson_arr_get(columns, 1), "musicResponsiveListItemFlexColumnRenderer", "text");
 *t =
 (song){.id = jsonfield(yyjson_obj_get(node, "playlistItemData"), "videoId"), .artwork = ytimage(dig(node, "thumbnail", "musicThumbnailRenderer", "thumbnail")), .music = true};
 t->title = yttext(dig(yyjson_arr_get_first(columns), "musicResponsiveListItemFlexColumnRenderer", "text"), t->titletext);
 t->author = ytartists(yyjson_obj_get(details, "runs"), t->authortext);
 yyjson_arr_foreach(yyjson_obj_get(node, "fixedColumns"), i, n, item)
  if(!t->length_ms) t->length_ms = ytclock(yttext(dig(item, "musicResponsiveListItemFixedColumnRenderer", "text"), text));
 for(strview rest = yttext(details, text); rest.size;) {
  const strview part = ytbullet(&rest);
  bool kind = false;
  for(i = 0; i < _Countof(kinds); ++i) kind |= textis(part, kinds[i]);
  if(part.size && memchr(part.data, ':', part.size) && ytclock(part)) t->length_ms = t->length_ms ? t->length_ms : ytclock(part);
  else if(!t->author.size && part.size && !kind) t->author = textcopyz(t->authortext, part);
 }
 return t->length_ms && ytisid(t->id) && !textis(jsonfield(node, "musicItemRendererDisplayPolicy"), "MUSIC_ITEM_RENDERER_DISPLAY_POLICY_GREY_OUT");
}
bool ytsongs(src *s, strview query) {
 yyjson_doc *doc = ytask(s, ytremix, "search", "query", query, "EgWKAQIIAWoKEAoQAxAEEAkQBQ==", (strview){});
 yyjson_val *tab = yttab(dig(yyjson_doc_get_root(doc), "contents", "tabbedSearchResultsRenderer", "tabs")), *section, *item;
 bool ok = doc;
 size_t i, n, j, m;
 yyjson_arr_foreach(dig(tab, "sectionListRenderer", "contents"), i, n, section) {
  yyjson_arr_foreach(dig(section, "musicShelfRenderer", "contents"), j, m, item) {
   song t;
   if(!ok || (!s->all && s->list->count == searchmax) || !ytrow(yyjson_obj_get(item, "musicResponsiveListItemRenderer"), &t) || hasid(s->list, t.id)) continue;
   if(!t.author.size) t.author = textfrom("unknown artist");
   ok = ytadd(s, &t);
  }
 }
 yyjson_doc_free(doc);
 return ok;
}
