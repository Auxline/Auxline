// SPDX-License-Identifier: Apache-2.0
#include "sources/sources.h"
#define only "X-Goog-FieldMask: "
#define queued "contents/playlistPanelVideoRenderer(videoId,title,shortBylineText,longBylineText,lengthText,thumbnail,unplayableText),continuations"
typedef struct song {
 strview id, title, author, artwork;
 i64 lenms, posms;
 bool music;
 char titletext[1024], authorbuf[1024];
} song;
typedef enum ytclient { ytweb, ytremix, ytembed } ytclient;
static const char *const masks[][3]= {
[ytweb]= {only "metadata/playlistMetadataRenderer/title,header/playlistHeaderRenderer/ownerText,contents/twoColumnBrowseResultsRenderer/tabs/tabRenderer/"
               "content/sectionListRenderer/contents/itemSectionRenderer/contents(continuationItemViewModel,lockupViewModel(contentId,contentType,"
               "contentImage/thumbnailViewModel(image,overlays(thumbnailBottomOverlayViewModel/badges/thumbnailBadgeViewModel/text,"
               "thumbnailOverlayBadgeViewModel/thumbnailBadges/thumbnailBadgeViewModel/text)),metadata/lockupMetadataViewModel(title/content,metadata/"
               "contentMetadataViewModel/metadataRows/metadataParts/text/content))),onResponseReceivedActions/appendContinuationItemsAction/"
               "continuationItems(continuationItemViewModel,lockupViewModel(contentId,contentType,contentImage/thumbnailViewModel(image,"
               "overlays(thumbnailBottomOverlayViewModel/badges/thumbnailBadgeViewModel/text,thumbnailOverlayBadgeViewModel/thumbnailBadges/"
               "thumbnailBadgeViewModel/text)),metadata/lockupMetadataViewModel(title/content,metadata/contentMetadataViewModel/metadataRows/metadataParts/"
               "text/content)))",
          only "contents/twoColumnWatchNextResults/secondaryResults/secondaryResults/results/lockupViewModel(contentId,contentType,contentImage,metadata)"},
[ytremix]= {only "header,contents/twoColumnBrowseResultsRenderer(tabs/tabRenderer/content/sectionListRenderer/contents/musicResponsiveHeaderRenderer,"
                 "secondaryContents/sectionListRenderer/contents/musicShelfRenderer/contents/musicResponsiveListItemRenderer(playlistItemData,"
                 "musicItemRendererDisplayPolicy,thumbnail,flexColumns,fixedColumns)),"
                 "contents/singleColumnBrowseResultsRenderer/tabs/tabRenderer/content/sectionListRenderer/contents/musicShelfRenderer/title",
            only "contents/singleColumnMusicWatchNextResultsRenderer/tabbedRenderer/watchNextTabbedResultsRenderer/tabs/tabRenderer/content/"
                 "musicQueueRenderer/content/playlistPanelRenderer(" queued "),continuationContents/playlistPanelContinuation(" queued ")",
            only "contents/tabbedSearchResultsRenderer/tabs/tabRenderer/content/sectionListRenderer/contents/musicShelfRenderer/contents/"
                 "musicResponsiveListItemRenderer(playlistItemData,musicItemRendererDisplayPolicy,thumbnail,flexColumns,fixedColumns,navigationEndpoint)"},
[ytembed]= {[1]= only "endpoint/browseEndpoint/browseId",
            [2]= only "contents/sectionListRenderer/contents/itemSectionRenderer/contents/compactVideoRenderer(videoId,title,shortBylineText,lengthText,thumbnail)"},
};
static jval *jarrat(const jval *v, uz index) {
 jval *child= jfirst(v);
 while(child && index--) child= jnext(child);
 return child;
}
static bool ytisid(strview id) {
 for(uz i= 0; i < id.size; ++i)
  if(!asciiword((unsigned char)id.data[i]) && id.data[i] != '_' && id.data[i] != '-') return false;
 return id.size == 11;
}
static strview yttext(jval *node, char out[1024]) {
 const strview plain= jsonfield(node, "simpleText");
 uz used= 0, i, n;
 jval *run;
 if(plain.size) return plain;
 jarreach(jget(node, "runs"), i, n, run) {
  const strview part= jsonfield(run, "text");
  if(part.size > 1024 - used) break;
  memcpy(out + used, part.data, part.size);
  used+= part.size;
 }
 return (strview){out, used};
}
static strview ytbullet(strview *rest) {
 const strview tail= after(*rest, "•"), part= tail.data ? (strview){rest->data, (uz)(tail.data - rest->data) - 3} : *rest;
 *rest= tail;
 return texttrim(part);
}
static strview ytimage(jval *node) { return jsonfield(jlast(jget(node, "thumbnails")), "url"); }
static i64 ytclock(strview text) {
 i64 total= 0;
 for(int i= 0; i < 3 && text.size; ++i) {
  const strview part= textsplit(&text, ':');
  u64 n;
  if(!asciiuint(part.data, part.size, 10, 1'000'000, &n)) return 0;
  total= total * 60 + (i64)n;
 }
 return total * 1000;
}
static bool ytvideo(jval *node, song *t) {
 char text[1024];
 *t= (song){.id= jsonfield(node, "videoId"), .artwork= ytimage(jget(node, "thumbnail"))};
 t->title= yttext(jget(node, "title"), t->titletext);
 t->author= yttext(jget(node, "shortBylineText"), t->authorbuf);
 t->lenms= ytclock(yttext(jget(node, "lengthText"), text));
 return t->id.size;
}
static bool ytlockup(jval *node, song *t) {
 jval *meta= dig(node, "metadata", "lockupMetadataViewModel"), *thumb= dig(node, "contentImage", "thumbnailViewModel"), *item, *part;
 uz i, n, j, m, used= 0;
 *t= (song){.id= jsonfield(node, "contentId"), .title= jsonfield(jget(meta, "title"), "content"), .artwork= jsonfield(jlast(dig(thumb, "image", "sources")), "url")};
 jarreach(jget(thumb, "overlays"), i, n, item) {
  jval *badges= dig(item, "thumbnailBottomOverlayViewModel", "badges");
  if(!badges) badges= dig(item, "thumbnailOverlayBadgeViewModel", "thumbnailBadges");
  jarreach(badges, j, m, part) if(!t->lenms) t->lenms= ytclock(jsonfield(jget(part, "thumbnailBadgeViewModel"), "text"));
 }
 jval *first= jget(jfirst(dig(meta, "metadata", "contentMetadataViewModel", "metadataRows")), "metadataParts");
 jarreach(first, i, n, item) addname(t->authorbuf, &used, jsonfield(jget(item, "text"), "content"));
 t->author= (strview){t->authorbuf, used};
 return textis(jsonfield(node, "contentType"), "LOCKUP_CONTENT_TYPE_VIDEO");
}
static void ytadd(src *s, const song *t) {
 char uri[64];
 snprintf(uri, sizeof(uri), "https://%s.youtube.com/watch?v=%.*s", t->music ? "music" : "www", (int)t->id.size, t->id.data);
 addsong(s, (trackref){.ident= t->id, .uri= textfrom(uri), .title= t->title, .author= t->author, .lenms= t->lenms ? t->lenms : i64max, .posms= t->posms, .arturl= t->artwork});
}
static jval *ytfind(jval *node, const char *key) {
 jval *hit= jget(node, key);
 const bool obj= jisobj(node);
 for(jval *at= jfirst(node); at && !hit; at= jnext(at + obj)) hit= ytfind(at + obj, key);
 return hit;
}
static jdoc *ytask(src *s, ytclient client, const char *endpoint, const char *key, strview value, const char *params, strview video) {
 static const char *const names[]= {"WEB", "WEB_REMIX", "TVHTML5_SIMPLY_EMBEDDED_PLAYER"}, *const versions[]= {"2.20250101.00.00", "1.20261213.16.00", "2.0"};
 const strview headers[]= {textfrom("Content-Type: application/json"), textfrom("Accept-Language: en-US,en;q=0.9"),
                           textfrom(masks[client][*endpoint == 's' ? 2 : *endpoint == 'n'])};
 char url[96];
 json b= {};
 snprintf(url, sizeof(url), "https://www.youtube.com/youtubei/v1/%s?prettyPrint=false", endpoint);
 add(&b, "{\"context\":{\"client\":{\"clientName\":\"%s\",\"clientVersion\":\"%s\",\"hl\":\"en\"}},\"%s\":", names[client], versions[client], key);
 quote(&b, value);
 if(params && *params) add(&b, ",\"params\":\"%s\"", params);
 if(video.size) pair(&b, "videoId", video);
 add(&b, "}");
 jdoc *doc= pulljson(s, (fetchreq){.url= textfrom(url), .body= jsonview(&b), .headers= headers, .nheads= 3, .v6= *endpoint == 's'}, nullptr);
 free(b.data);
 return doc;
}
static strview ytartists(jval *runs, char out[1024]) {
 uz used= 0, i, n;
 jval *run;
 jarreach(runs, i, n, run) {
  const strview type= jsonfield(dig(run, "navigationEndpoint", "browseEndpoint", "browseEndpointContextSupportedConfigs", "browseEndpointContextMusicConfig"), "pageType");
  if(textis(type, "MUSIC_PAGE_TYPE_ARTIST") || textis(type, "MUSIC_PAGE_TYPE_USER_CHANNEL")) addname(out, &used, texttrim(jsonfield(run, "text")));
 }
 return (strview){out, used};
}
static bool ytrow(jval *node, song *t) {
 static const char *const kinds[]= {"Song", "Video", "Album", "Single", "EP"};
 char text[1024];
 uz i, n;
 jval *item, *columns= jget(node, "flexColumns"), *details= dig(jarrat(columns, 1), "musicResponsiveListItemFlexColumnRenderer", "text");
 *t= (song){.id= jsonfield(jget(node, "playlistItemData"), "videoId"), .artwork= ytimage(dig(node, "thumbnail", "musicThumbnailRenderer", "thumbnail")), .music= true};
 t->title= yttext(dig(jfirst(columns), "musicResponsiveListItemFlexColumnRenderer", "text"), t->titletext);
 t->author= ytartists(jget(details, "runs"), t->authorbuf);
 jarreach(jget(node, "fixedColumns"), i, n, item) if(!t->lenms) t->lenms= ytclock(yttext(dig(item, "musicResponsiveListItemFixedColumnRenderer", "text"), text));
 for(strview rest= yttext(details, text); rest.size;) {
  const strview part= ytbullet(&rest);
  bool kind= false;
  for(i= 0; i < countof(kinds); ++i) kind|= textis(part, kinds[i]);
  if(memchr(part.data, ':', part.size) && ytclock(part)) t->lenms= t->lenms ? t->lenms : ytclock(part);
  else if(!t->author.size && !kind) t->author= textcopyz(t->authorbuf, part);
 }
 return t->lenms && !textis(jsonfield(node, "musicItemRendererDisplayPolicy"), "MUSIC_ITEM_RENDERER_DISPLAY_POLICY_GREY_OUT");
}
bool ytsongs(src *s, strview query) {
 jdoc *doc= ytask(s, ytremix, "search", "query", query, "EgWKAQIIAWoKEAoQAxAEEAkQBQ==", (strview){});
 uz i, n;
 jval *item;
 jarreach(jget(ytfind(jroot(doc), "musicShelfRenderer"), "contents"), i, n, item) {
  song t;
  if(ytrow(jget(item, "musicResponsiveListItemRenderer"), &t)) ytadd(s, &t);
 }
 jfree(doc);
 return doc;
}
typedef struct progress {
 strview video;
 i64 posms;
 strview more;
} progress;
static void entries(src *s, jval *items, progress *p) {
 song t;
 uz i, n;
 jval *item;
 jarreach(items, i, n, item) {
  const strview token= jsonfield(dig(item, "continuationItemViewModel", "continuationCommand", "innertubeCommand", "continuationCommand"), "token");
  if(token.size) p->more= token;
  jval *video= jget(item, "playlistPanelVideoRenderer"), *lockup= jget(item, "lockupViewModel");
  if(!video && !lockup) continue;
  const bool ok= ytvideo(video, &t) || ytlockup(lockup, &t);
  if(!ok || s->list->count == s->most) {
   s->list->partial= true;
   continue;
  }
  if(s->list->selected < 0 && textequal(t.id, p->video)) {
   s->list->selected= (i32)s->list->count;
   if(p->posms < t.lenms) t.posms= p->posms;
  }
  ytadd(s, &t);
 }
}
static bool ytlist(src *s, strview id, strview video, i64 posms) {
 progress p= {.video= video, .posms= posms};
 const bool mix= begins(id, "RD") && !begins(id, "RDCL");
 char browse[256], uri[256], authorbuf[1024], title[1100];
 if(texttake(&id, "RDMM") && video.size) id= video;
 snprintf(browse, sizeof(browse), "%s%.*s", !mix ? "VL" : begins(id, "RD") ? "" : "RD", (int)id.size, id.data);
 jdoc *doc= mix ? ytask(s, ytremix, "next", "playlistId", textfrom(browse), nullptr, video) : ytask(s, ytweb, "browse", "browseId", textfrom(browse), nullptr, (strview){});
 jdoc *page= nullptr;
 defer jfree(page);
 defer jfree(doc);
 if(!doc) return false;
 jval *root= jroot(doc), *panel= ytfind(root, "playlistPanelRenderer"), *meta= dig(root, "metadata", "playlistMetadataRenderer");
 const strview author= yttext(dig(root, "header", "playlistHeaderRenderer", "ownerText"), authorbuf);
 begin(s, loadlist);
 entries(s, jget(mix ? panel : ytfind(root, "itemSectionRenderer"), "contents"), &p);
 while(p.more.size && s->list->count < listmax) {
  jdoc *old= page;
  page= ytask(s, ytweb, "browse", "continuation", p.more, nullptr, (strview){});
  jfree(old);
  if(!page) return false;
  p.more= (strview){};
  entries(s, jget(ytfind(jroot(page), "appendContinuationItemsAction"), "continuationItems"), &p);
 }
 if(!s->list->count) return unsupported(s, "no available youtube playlist tracks");
 if(mix) {
  const strview first= s->list->tracks->title;
  snprintf(title, sizeof(title), "Mix - %.*s", (int)first.size, first.data);
  id= textfrom(browse);
  snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s&list=%s", (int)video.size, video.data, browse);
 } else snprintf(uri, sizeof(uri), "https://www.youtube.com/playlist?list=%.*s", (int)id.size, id.data);
 addlist(s, mix ? textfrom(title) : jsonfield(meta, "title"), (listinfo){.kind= mix ? "mix" : "playlist", .haslen= true, .ident= id, .uri= textfrom(uri), .author= author},
         p.more.size);
 return true;
}
static bool ytalbum(src *s, strview id) {
 char nametext[1024], authorbuf[1024], label[1024], uri[256];
 jdoc *doc= ytask(s, ytremix, "browse", "browseId", id, nullptr, (strview){});
 if(!doc) return false;
 jval *root= jroot(doc), *header= ytfind(root, "musicResponsiveHeaderRenderer"), *item;
 const strview name= yttext(jget(header, "title"), nametext), author= yttext(jget(header, "straplineTextOne"), authorbuf),
               art= ytimage(dig(header, "thumbnail", "musicThumbnailRenderer", "thumbnail"));
 strview type= yttext(jget(header, "subtitle"), label);
 uz seen, i;
 begin(s, loadlist);
 jarreach(jget(ytfind(root, "musicShelfRenderer"), "contents"), i, seen, item) {
  song t;
  if(!ytrow(jget(item, "musicResponsiveListItemRenderer"), &t)) continue;
  if(!t.author.size) t.author= author;
  if(!t.artwork.size) t.artwork= art;
  ytadd(s, &t);
 }
 snprintf(uri, sizeof(uri), "https://music.youtube.com/browse/%.*s", (int)id.size, id.data);
 const char *kind= textis(ytbullet(&type), "Album") ? "album" : nullptr;
 addlist(s, name, (listinfo){.kind= kind, .haslen= true, .ident= id, .uri= textfrom(uri), .arturl= art, .author= author}, s->list->count < seen);
 jfree(doc);
 return s->list->count || unsupported(s, "no available youtube music album tracks");
}
static void queueup(src *s, jval *panel, strview skip, strview author, strview art) {
 char text[1024];
 uz i, n;
 jval *item;
 jarreach(jget(panel, "contents"), i, n, item) {
  jval *node= jget(item, "playlistPanelVideoRenderer");
  song t;
  if(!ytvideo(node, &t) || jget(node, "unplayableText")) {
   s->list->partial= true;
   continue;
  }
  if(textequal(t.id, skip) || hasid(s->list, t.id)) continue;
  const strview named= ytartists(dig(node, "longBylineText", "runs"), text);
  strview byline= t.author;
  t.author= named.size ? named : ytbullet(&byline);
  if(!t.author.size) t.author= author;
  if(!t.artwork.size) t.artwork= art;
  t.music= true;
  ytadd(s, &t);
 }
}
static bool queue(src *s, strview playlist, const char *params, strview video, strview skip, strview author, strview art) {
 jdoc *doc= ytask(s, ytremix, "next", "playlistId", playlist, params, video);
 jval *panel= ytfind(jroot(doc), "playlistPanelRenderer");
 begin(s, skip.size ? loadfind : loadlist);
 for(int page= 0; doc; ++page) {
  queueup(s, panel, skip, author, art);
  const strview token= jsonfield(jget(jfirst(jget(panel, "continuations")), "nextRadioContinuationData"), "continuation");
  if(!token.size || page == 3 || s->list->count >= (skip.size ? 1 : s->most)) {
   s->list->partial|= token.size;
   break;
  }
  jdoc *old= doc;
  doc= ytask(s, ytremix, "next", "continuation", token, nullptr, (strview){});
  jfree(old);
  panel= dig(jroot(doc), "continuationContents", "playlistPanelContinuation");
 }
 jfree(doc);
 return doc && (s->list->count || unsupported(s, "no available youtube music queue tracks"));
}
static bool ytrelated(src *s, strview video) {
 char list[32];
 snprintf(list, sizeof(list), "RDAMVM%.11s", video.data);
 return queue(s, textfrom(list), "wAEB", video, video, (strview){}, (strview){});
}
static bool ytartist(src *s, strview channel, bool radio) {
 char nametext[1024], uri[96], title[1100];
 jdoc *found= begins(channel, "UC") && channel.size == 24 ? nullptr : ytask(s, ytremix, "search", "query", channel, "EgWKAQIgAWoKEAoQAxAEEAkQBQ==", (strview){});
 defer jfree(found);
 if(found) channel= jsonfield(ytfind(jget(ytfind(jroot(found), "musicResponsiveListItemRenderer"), "navigationEndpoint"), "browseEndpoint"), "browseId");
 if(!channel.size) return unsupported(s, "no youtube music artist");
 jdoc *doc= ytask(s, ytremix, "browse", "browseId", channel, nullptr, (strview){});
 defer jfree(doc);
 if(!doc) return false;
 jval *root= jroot(doc), *header= jget(root, "header"), *watch= ytfind(ytfind(header, "startRadioButton"), "watchEndpoint");
 strview top= jsonfield(ytfind(ytfind(root, "musicShelfRenderer"), "browseEndpoint"), "browseId");
 texttake(&top, "VL");
 const strview name= yttext(ytfind(header, "title"), nametext), art= ytimage(jget(ytfind(header, "musicThumbnailRenderer"), "thumbnail")),
               id= jsonfield(ytfind(header, "subscribeButtonRenderer"), "channelId");
 const strview list= radio ? jsonfield(watch, "playlistId") : top, params= jsonfield(watch, "params"), video= jsonfield(watch, "videoId");
 if(!name.size || !list.size) return unsupported(s, "unsupported youtube music artist");
 if(!(radio ? queue(s, list, params.data, video, (strview){}, name, art) : ytlist(s, list, (strview){}, 0))) return false;
 snprintf(uri, sizeof(uri), "https://music.youtube.com/channel/%.*s", (int)id.size, id.data);
 snprintf(title, sizeof(title), "%.*s%s", (int)name.size, name.data, radio ? " - radio" : " - top tracks");
 addlist(
 s, textfrom(title),
 (listinfo){.kind= radio ? "radio" : "artist", .ident= radio ? list : channel, .author= name, .arturl= art, .authorurl= textfrom(uri), .uri= radio ? (strview){} : textfrom(uri)},
 false);
 return true;
}
static bool search(src *s, strview query, bool more) {
 jdoc *doc= more ? ytask(s, ytweb, "next", "videoId", query, nullptr, (strview){}) : ytask(s, ytembed, "search", "query", query, "EgIQAQ==", (strview){});
 uz i, n;
 jval *item;
 begin(s, loadfind);
 jarreach(more ? ytfind(jroot(doc), "results") : jget(ytfind(jroot(doc), "itemSectionRenderer"), "contents"), i, n, item) {
  song t;
  if(more ? ytlockup(jget(item, "lockupViewModel"), &t) : ytvideo(jget(item, "compactVideoRenderer"), &t)) ytadd(s, &t);
 }
 jfree(doc);
 return doc;
}
static bool single(src *s, strview id, i64 posms) {
 begin(s, loadtrack);
 jdoc *doc= ytplayer(s, id), *next= doc ? nullptr : ytask(s, ytremix, "next", "videoId", id, nullptr, (strview){});
 entries(s, jget(ytfind(jroot(next), "playlistPanelRenderer"), "contents"), &(progress){.video= id, .posms= posms});
 jval *root= jroot(doc), *v= jget(root, "videoDetails");
 const i64 length= ytclock(jsonfield(v, "lengthSeconds"));
 trackopt options[32];
 char uri[64];
 snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s", (int)id.size, id.data);
 addsong(s, (trackref){.ident= id,
                       .uri= textfrom(uri),
                       .title= jsonfield(v, "title"),
                       .author= jsonfield(v, "author"),
                       .lenms= length ? length : i64max,
                       .posms= posms < length ? posms : 0,
                       .arturl= ytimage(jget(v, "thumbnail")),
                       .dubs= options,
                       .dubcount= ytoptions(root, options)});
 jfree(next);
 jfree(doc);
 return s->list->count || (next && lose(s, noaccess, "player denied"));
}
typedef struct route {
 strview video, list, channel, query;
 i64 posms;
 bool music, search;
} route;
static route parse(strview url) {
 route r= {.video= ytisid(url) ? url : (strview){}};
 const strview host= urlhost(&url);
 if(!host.size) return r;
 strview path= urlpath(&url);
 const strview head= textsplit(&path, '/'), start= param(url, "t").size ? param(url, "t") : param(url, "start");
 r.music= sameci(host, "music.youtube.com");
 r.posms= clockms(start);
 r.search= textis(head, "search") || textis(head, "results");
 if(r.search) {
  r.query= param(url, "search_query").size ? param(url, "search_query") : param(url, "q");
  return r;
 }
 r.list= param(url, "list");
 r.video= textis(head, "watch") ? param(url, "v") : sameci(host, "youtu.be") ? head : path;
 if(r.music && (textis(head, "browse") || textis(head, "channel"))) {
  texttake(&path, "MPLA");
  if(begins(path, "UC")) r.channel= path;
  else if(texttake(&path, "VL") || begins(path, "MPRE")) r.list= path;
 }
 if(!ytisid(r.video)) r.video= (strview){};
 if(r.video.size && (textis(r.list, "LM") || textis(r.list, "LL"))) r.list= (strview){};
 return r;
}
bool ytload(src *s, strview id) {
 if(texttake(&id, "ytsearch:")) return s->most= searchmax, search(s, id, false);
 const bool radio= texttake(&id, "ytmradio:"), music= texttake(&id, "ytmrec:"), more= music || texttake(&id, "ytrec:");
 const route r= parse(id);
 char query[512];
 uz size;
 if(radio && !r.channel.size) {
  texttake(&id, "MPLA");
  return ytartist(s, id, true);
 }
 if(more) return !r.video.size ? unsupported(s, "unsupported youtube seed") : music ? ytrelated(s, r.video) : search(s, r.video, true);
 if(r.search) {
  s->most= searchmax;
  if(!urldecode(r.query, query, sizeof(query), &size, true)) return unsupported(s, "search is too long");
  if(!r.music) return search(s, (strview){query, size}, false);
  begin(s, loadfind);
  return ytsongs(s, (strview){query, size});
 }
 if(begins(r.list, "MPRE")) return ytalbum(s, r.list);
 if(r.list.size) return ytlist(s, r.list, r.video, r.posms);
 if(r.video.size) return single(s, r.video, r.posms);
 if(r.channel.size) return ytartist(s, r.channel, radio);
 jdoc *doc= ytask(s, ytembed, "navigation/resolve_url", "url", id, nullptr, (strview){});
 defer jfree(doc);
 strview channel= jsonfield(ytfind(jroot(doc), "browseEndpoint"), "browseId");
 const bool ours= texttake(&channel, "UC");
 snprintf(query, sizeof(query), "UU%.*s", (int)channel.size, channel.data);
 return ours ? ytlist(s, textfrom(query), (strview){}, 0) : unsupported(s, "unsupported youtube link");
}
