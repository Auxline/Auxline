// SPDX-License-Identifier: Apache-2.0
#include "youtube.h"
#include <stdio.h>
jdoc *ytask(src *s, ytclient client, const char *endpoint, const char *key, strview value, const char *params, strview video) {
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
 jdoc *doc = pulljson(s, (fetchreq){.url = textfrom(url), .body = jsonview(&b), .headers = headers, .headercount = 2, .v6 = *endpoint == 's'}, nullptr);
 free(b.data);
 return doc;
}
strview ytartists(jval *runs, char out[1024]) {
 size_t used = 0, i, n;
 jval *run;
 jarr_foreach(runs, i, n, run) {
  const strview type = jsonfield(dig(run, "navigationEndpoint", "browseEndpoint", "browseEndpointContextSupportedConfigs", "browseEndpointContextMusicConfig"), "pageType");
  if(textis(type, "MUSIC_PAGE_TYPE_ARTIST") || textis(type, "MUSIC_PAGE_TYPE_USER_CHANNEL")) addname(out, &used, texttrim(jsonfield(run, "text")));
 }
 return (strview){out, used};
}
bool ytrow(jval *node, song *t) {
 static const char *const kinds[] = {"Song", "Video", "Album", "Single", "EP"};
 char text[1024];
 size_t i, n;
 jval *item, *columns = jget(node, "flexColumns"), *details = dig(jarrat(columns, 1), "musicResponsiveListItemFlexColumnRenderer", "text");
 *t = (song){.id = jsonfield(jget(node, "playlistItemData"), "videoId"), .artwork = ytimage(dig(node, "thumbnail", "musicThumbnailRenderer", "thumbnail")), .music = true};
 t->title = yttext(dig(jfirst(columns), "musicResponsiveListItemFlexColumnRenderer", "text"), t->titletext);
 t->author = ytartists(jget(details, "runs"), t->authortext);
 jarr_foreach(jget(node, "fixedColumns"), i, n, item)
  if(!t->length_ms) t->length_ms = ytclock(yttext(dig(item, "musicResponsiveListItemFixedColumnRenderer", "text"), text));
 for(strview rest = yttext(details, text); rest.size;) {
  const strview part = ytbullet(&rest);
  bool kind = false;
  for(i = 0; i < _Countof(kinds); ++i) kind |= textis(part, kinds[i]);
  if(memchr(part.data, ':', part.size) && ytclock(part)) t->length_ms = t->length_ms ? t->length_ms : ytclock(part);
  else if(!t->author.size && !kind) t->author = textcopyz(t->authortext, part);
 }
 return t->length_ms && ytisid(t->id) && !textis(jsonfield(node, "musicItemRendererDisplayPolicy"), "MUSIC_ITEM_RENDERER_DISPLAY_POLICY_GREY_OUT");
}
bool ytsongs(src *s, strview query) {
 jdoc *doc = ytask(s, ytremix, "search", "query", query, "EgWKAQIIAWoKEAoQAxAEEAkQBQ==", (strview){});
 jval *tab = yttab(dig(jroot(doc), "contents", "tabbedSearchResultsRenderer", "tabs")), *section, *item;
 bool ok = doc;
 size_t i, n, j, m;
 jarr_foreach(dig(tab, "sectionListRenderer", "contents"), i, n, section) {
  jarr_foreach(dig(section, "musicShelfRenderer", "contents"), j, m, item) {
   song t;
   if(!ok || (!s->all && s->list->count == searchmax) || !ytrow(jget(item, "musicResponsiveListItemRenderer"), &t) || hasid(s->list, t.id)) continue;
   if(!t.author.size) t.author = textfrom("unknown artist");
   ok = ytadd(s, &t);
  }
 }
 jfree(doc);
 return ok;
}
