// SPDX-License-Identifier: Apache-2.0
#include "sources/sources.h"
typedef struct song {
 strview id, title, author, artwork;
 i64 lenms, posms;
 bool music;
 char titletext[1024], authorbuf[1024];
} song;
typedef enum ytclient { ytweb, ytremix, ytembed } ytclient;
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
static bool ytfinite(jval *node) {
 static const char *const flags[]= {"isLive", "isLiveNow", "isUpcoming", "isPostLiveDvr", "upcomingEventData"};
 for(uz i= 0; i < countof(flags); ++i) {
  jval *flag= jget(node, flags[i]);
  if(flag && !jisfalse(flag)) return false;
 }
 return !jisfalse(jget(node, "isPlayable"));
}
static bool ytvideo(jval *node, song *t) {
 char text[1024];
 *t= (song){.id= jsonfield(node, "videoId"), .artwork= ytimage(jget(node, "thumbnail"))};
 t->title= yttext(jget(node, "title"), t->titletext);
 t->author= yttext(jget(node, "shortBylineText"), t->authorbuf);
 if(!t->author.size) t->author= textfrom("unknown artist");
 t->lenms= ytclock(yttext(jget(node, "lengthText"), text));
 if(!t->lenms) t->lenms= ytclock(jsonfield(node, "lengthSeconds"));
 uz i, n;
 jval *item;
 jarreach(jget(node, "thumbnailOverlays"), i, n, item) if(!t->lenms) t->lenms= ytclock(yttext(dig(item, "thumbnailOverlayTimeStatusRenderer", "text"), text));
 return t->lenms && ytisid(t->id) && ytfinite(node);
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
 t->author= used ? (strview){t->authorbuf, used} : textfrom("unknown artist");
 return t->lenms && ytisid(t->id) && textis(jsonfield(node, "contentType"), "LOCKUP_CONTENT_TYPE_VIDEO");
}
static void ytadd(src *s, const song *t) {
 char uri[64];
 snprintf(uri, sizeof(uri), "https://%s.youtube.com/watch?v=%.*s", t->music ? "music" : "www", (int)t->id.size, t->id.data);
 addsong(s, (trackref){.ident= t->id, .uri= textfrom(uri), .title= t->title, .author= t->author, .lenms= t->lenms, .posms= t->posms, .arturl= t->artwork});
}
static jval *ytfind(jval *node, const char *key) {
 jval *hit= jget(node, key);
 const bool obj= jisobj(node);
 for(jval *at= jfirst(node); at && !hit; at= jnext(at + obj)) hit= ytfind(at + obj, key);
 return hit;
}
static jval *yttab(jval *tabs) {
 uz i, n;
 jval *item;
 jarreach(tabs, i, n, item) {
  jval *tab= jget(item, "tabRenderer");
  if(n == 1 || jistrue(jget(tab, "selected"))) return jget(tab, "content");
 }
 return nullptr;
}
static jdoc *ytask(src *s, ytclient client, const char *endpoint, const char *key, strview value, const char *params, strview video) {
 static const char *const names[]= {"WEB", "WEB_REMIX", "TVHTML5_SIMPLY_EMBEDDED_PLAYER"}, *const versions[]= {"2.20250101.00.00", "1.20261213.16.00", "2.0"};
 const strview headers[]= {textfrom("Content-Type: application/json"), textfrom("Accept-Language: en-US,en;q=0.9")};
 char url[96];
 json b= {};
 snprintf(url, sizeof(url), "https://%s.youtube.com/youtubei/v1/%s?prettyPrint=false", client == ytremix ? "music" : "www", endpoint);
 add(&b, "{\"context\":{\"client\":{\"clientName\":\"%s\",\"clientVersion\":\"%s\",\"hl\":\"en\"}},\"%s\":", names[client], versions[client], key);
 quote(&b, value);
 if(params && *params) add(&b, ",\"params\":\"%s\"", params);
 if(video.size) pair(&b, "videoId", video);
 add(&b, "}");
 jdoc *doc= pulljson(s, (fetchreq){.url= textfrom(url), .body= jsonview(&b), .headers= headers, .nheads= 2, .v6= *endpoint == 's'}, nullptr);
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
 return t->lenms && ytisid(t->id) && !textis(jsonfield(node, "musicItemRendererDisplayPolicy"), "MUSIC_ITEM_RENDERER_DISPLAY_POLICY_GREY_OUT");
}
bool ytsongs(src *s, strview query) {
 jdoc *doc= ytask(s, ytremix, "search", "query", query, "EgWKAQIIAWoKEAoQAxAEEAkQBQ==", (strview){});
 jval *tab= yttab(dig(jroot(doc), "contents", "tabbedSearchResultsRenderer", "tabs")), *section, *item;
 uz i, n, j, m;
 jarreach(dig(tab, "sectionListRenderer", "contents"), i, n, section) {
  jarreach(dig(section, "musicShelfRenderer", "contents"), j, m, item) {
   song t;
   if((!s->all && s->list->count == searchmax) || !ytrow(jget(item, "musicResponsiveListItemRenderer"), &t) || hasid(s->list, t.id)) continue;
   if(!t.author.size) t.author= textfrom("unknown artist");
   ytadd(s, &t);
  }
 }
 jfree(doc);
 return doc;
}
static void keep(strview *text, char out[1024]) {
 if(text->size > 1023) text->size= 1023;
 if(text->data != out) *text= textcopyz(out, *text);
}
typedef struct progress {
 strview video;
 i64 posms, lenms;
 bool mix, partial;
 char more[2048];
} progress;
static void oncommand(jval *command, progress *p) {
 const strview token= jsonfield(jget(command, "continuationCommand"), "token");
 uz i, n;
 jval *item;
 if(token.size < sizeof(p->more) && !*p->more) textcopyz(p->more, token);
 jarreach(dig(command, "commandExecutorCommand", "commands"), i, n, item) oncommand(item, p);
}
static void entries(src *s, jval *items, progress *p) {
 song t;
 uz i, n;
 jval *item;
 jarreach(items, i, n, item) {
  jval *next= jget(item, "continuationItemRenderer"), *section= dig(item, "itemSectionRenderer", "contents");
  entries(s, section, p);
  oncommand(jget(next, "continuationEndpoint"), p);
  oncommand(dig(next, "button", "buttonRenderer", "command"), p);
  oncommand(dig(item, "continuationItemViewModel", "continuationCommand", "innertubeCommand"), p);
  jval *video= jget(item, p->mix ? "playlistPanelVideoRenderer" : "playlistVideoRenderer"), *lockup= jget(item, "lockupViewModel");
  if(!video && !lockup) continue;
  const bool ok= ytvideo(video, &t) || ytlockup(lockup, &t);
  if(p->mix && ok && hasid(s->list, t.id)) continue;
  if(!ok || s->list->count == listmax) {
   p->partial= true;
   continue;
  }
  if(s->list->selected < 0 && textequal(t.id, p->video)) {
   s->list->selected= (i32)s->list->count;
   if(p->posms < t.lenms) t.posms= p->posms;
  }
  ytadd(s, &t);
  p->lenms+= t.lenms;
 }
}
static bool ytlist(src *s, strview id, strview video, i64 posms) {
 progress p= {.video= video, .posms= posms, .mix= begins(id, "RD") && !begins(id, "RDCL")};
 char browse[256], uri[256], nametext[1024], authorbuf[1024];
 snprintf(browse, sizeof(browse), "VL%.*s", (int)id.size, id.data);
 jdoc *doc= p.mix ? ytask(s, ytweb, "next", "playlistId", id, nullptr, video) : ytask(s, ytweb, "browse", "browseId", textfrom(browse), nullptr, (strview){});
 if(!doc) return false;
 jval *root= jroot(doc), *panel= dig(root, "contents", "twoColumnWatchNextResults", "playlist", "playlist"), *meta= dig(root, "metadata", "playlistMetadataRenderer");
 jval *tab= yttab(dig(root, "contents", "twoColumnBrowseResultsRenderer", "tabs")), *list= ytfind(tab, "playlistVideoListRenderer"),
      *header= dig(root, "header", "playlistHeaderRenderer");
 strview name= jsonfield(p.mix ? panel : meta, "title"), author= yttext(jget(header, "ownerText"), authorbuf);
 if(!name.size) name= yttext(jget(p.mix ? panel : header, "title"), nametext);
 if(!name.size) name= textfrom("youtube playlist");
 if(!author.size) author= jsonfield(meta, "ownerName");
 keep(&name, nametext);
 keep(&author, authorbuf);
 begin(s, loadlist);
 entries(s, p.mix ? jget(panel, "contents") : list ? jget(list, "contents") : dig(tab, "sectionListRenderer", "contents"), &p);
 for(int page= 0; doc && *p.more && page < 3 && s->list->count < listmax; ++page) {
  jfree(doc);
  doc= ytask(s, ytweb, "browse", "continuation", textfrom(p.more), nullptr, (strview){});
  *p.more= 0;
  entries(s, jget(ytfind(jroot(doc), "appendContinuationItemsAction"), "continuationItems"), &p);
 }
 jfree(doc);
 if(!doc) return false;
 if(!s->list->count) return unsupported(s, "no available youtube playlist tracks");
 if(p.mix) snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s&list=%.*s", (int)video.size, video.data, (int)id.size, id.data);
 else snprintf(uri, sizeof(uri), "https://www.youtube.com/playlist?list=%.*s", (int)id.size, id.data);
 addlist(s, name, (listinfo){.kind= p.mix ? "mix" : "playlist", .haslen= true, .knownms= (u64)p.lenms, .ident= id, .uri= textfrom(uri), .author= author}, p.partial || *p.more);
 return true;
}
static jval *shelfof(jval *content, const char *name) {
 uz i, n;
 jval *item;
 jarreach(dig(content, "sectionListRenderer", "contents"), i, n, item) if(jget(item, name)) return jget(item, name);
 return nullptr;
}
static bool ytalbum(src *s, strview id) {
 char nametext[1024], authorbuf[1024], label[1024], uri[256];
 jdoc *doc= ytask(s, ytremix, "browse", "browseId", id, nullptr, (strview){});
 if(!doc) return false;
 jval *layout= dig(jroot(doc), "contents", "twoColumnBrowseResultsRenderer"), *header= shelfof(yttab(jget(layout, "tabs")), "musicResponsiveHeaderRenderer");
 const strview name= yttext(jget(header, "title"), nametext), author= yttext(jget(header, "straplineTextOne"), authorbuf),
               art= ytimage(dig(header, "thumbnail", "musicThumbnailRenderer", "thumbnail"));
 strview type= yttext(jget(header, "subtitle"), label);
 uz seen, i;
 u64 length= 0;
 jval *item;
 begin(s, loadlist);
 jarreach(jget(shelfof(jget(layout, "secondaryContents"), "musicShelfRenderer"), "contents"), i, seen, item) {
  song t;
  if(s->list->count == listmax || !ytrow(jget(item, "musicResponsiveListItemRenderer"), &t)) continue;
  if(!t.author.size) t.author= author.size ? author : textfrom("unknown artist");
  if(!t.artwork.size) t.artwork= art;
  ytadd(s, &t);
  length+= (u64)t.lenms;
 }
 snprintf(uri, sizeof(uri), "https://music.youtube.com/browse/%.*s", (int)id.size, id.data);
 const char *kind= textis(ytbullet(&type), "Album") ? "album" : nullptr;
 addlist(s, name, (listinfo){.kind= kind, .haslen= true, .knownms= length, .ident= id, .uri= textfrom(uri), .arturl= art, .author= author}, s->list->count < seen);
 jfree(doc);
 return s->list->count || unsupported(s, "no available youtube music album tracks");
}
static void queueup(src *s, jval *panel, strview skip, strview author, strview art, uz max, bool *partial) {
 char text[1024];
 uz i, n;
 jval *item;
 jarreach(jget(panel, "contents"), i, n, item) {
  jval *node= jget(item, "playlistPanelVideoRenderer");
  song t;
  if(s->list->count == max || !ytvideo(node, &t) || jget(node, "unplayableText")) {
   *partial= true;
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
static bool queue(src *s, strview playlist, const char *params, strview video, strview skip, strview author, strview art, uz max, bool *partial) {
 char more[2048];
 jdoc *doc= ytask(s, ytremix, "next", "playlistId", playlist, params, video);
 jval *panel= ytfind(jroot(doc), "playlistPanelRenderer");
 for(int page= 0; doc; ++page) {
  queueup(s, panel, skip, author, art, max, partial);
  const strview token= jsonfield(jget(jfirst(jget(panel, "continuations")), "nextRadioContinuationData"), "continuation");
  if(!token.size || token.size >= sizeof(more) || page == 3 || s->list->count >= (skip.size ? 1 : max)) {
   *partial|= token.size;
   break;
  }
  textcopyz(more, token);
  jfree(doc);
  doc= ytask(s, ytremix, "next", "continuation", textfrom(more), nullptr, (strview){});
  panel= dig(jroot(doc), "continuationContents", "playlistPanelContinuation");
 }
 jfree(doc);
 return doc && (s->list->count || unsupported(s, "no available youtube music queue tracks"));
}
static bool ytrelated(src *s, strview video) {
 char list[32];
 bool partial;
 snprintf(list, sizeof(list), "RDAMVM%.11s", video.data);
 begin(s, loadfind);
 return queue(s, textfrom(list), "wAEB", video, video, (strview){}, (strview){}, searchmax, &partial);
}
static bool ytartist(src *s, strview channel, bool radio) {
 char nametext[1024], arttext[1024], idtext[1024], listtext[1024], paramstr[1024], vidtext[1024], uri[96], title[1100];
 jdoc *doc= ytask(s, ytremix, "browse", "browseId", channel, nullptr, (strview){});
 if(!doc) return false;
 jval *headers= jget(jroot(doc), "header"), *header= jget(headers, "musicImmersiveHeaderRenderer");
 if(!header) header= jget(headers, "musicResponsiveHeaderRenderer");
 jval *go= dig(header, radio ? "startRadioButton" : "playButton", "buttonRenderer", "navigationEndpoint"), *watch= jget(go, "watchEndpoint");
 if(!watch) watch= jget(go, "watchPlaylistEndpoint");
 strview name= yttext(jget(header, "title"), nametext), art= ytimage(dig(header, "thumbnail", "musicThumbnailRenderer", "thumbnail")),
         id= jsonfield(dig(header, "subscriptionButton", "subscribeButtonRenderer"), "channelId");
 strview list= jsonfield(watch, "playlistId"), params= jsonfield(watch, "params"), video= jsonfield(watch, "videoId");
 keep(&name, nametext);
 keep(&art, arttext);
 keep(&id, idtext);
 keep(&list, listtext);
 keep(&params, paramstr);
 keep(&video, vidtext);
 jfree(doc);
 if(!name.size || !list.size) return unsupported(s, "unsupported youtube music artist");
 bool partial= false;
 begin(s, loadlist);
 if(!queue(s, list, params.data, video, (strview){}, name, art, listmax, &partial)) return false;
 snprintf(uri, sizeof(uri), "https://music.youtube.com/channel/%.*s", (int)id.size, id.data);
 snprintf(title, sizeof(title), "%.*s%s", (int)name.size, name.data, radio ? " - radio" : " - top tracks");
 addlist(
 s, textfrom(title),
 (listinfo){.kind= radio ? "radio" : "artist", .ident= radio ? list : channel, .author= name, .arturl= art, .authorurl= textfrom(uri), .uri= radio ? (strview){} : textfrom(uri)},
 partial);
 return true;
}
static bool search(src *s, strview query) {
 jdoc *doc= ytask(s, ytembed, "search", "query", query, "EgIQAQ==", (strview){});
 jval *section, *item;
 uz i, n, j, m;
 begin(s, loadfind);
 jarreach(dig(jroot(doc), "contents", "sectionListRenderer", "contents"), i, n, section) {
  jarreach(dig(section, "itemSectionRenderer", "contents"), j, m, item) {
   song t;
   if(s->list->count < searchmax && ytvideo(jget(item, "compactVideoRenderer"), &t) && !hasid(s->list, t.id)) ytadd(s, &t);
  }
 }
 jfree(doc);
 return doc;
}
static void suggest(src *s, jval *items, strview video) {
 uz i, n;
 jval *item;
 jarreach(items, i, n, item) {
  jval *section= dig(item, "itemSectionRenderer", "contents");
  song t;
  suggest(s, section, video);
  if(section || s->list->count == 25 || (!ytvideo(jget(item, "compactVideoRenderer"), &t) && !ytlockup(jget(item, "lockupViewModel"), &t))) continue;
  if(!textequal(t.id, video) && !hasid(s->list, t.id)) ytadd(s, &t);
 }
}
static bool related(src *s, strview video) {
 jdoc *doc= ytask(s, ytweb, "next", "videoId", video, nullptr, (strview){});
 jval *side= dig(jroot(doc), "contents", "twoColumnWatchNextResults", "secondaryResults", "secondaryResults");
 begin(s, loadfind);
 suggest(s, jisarr(side) ? side : jget(side, "results"), video);
 jfree(doc);
 return doc;
}
static bool single(src *s, strview id, i64 posms) {
 jdoc *doc= ytplayer(s, id);
 if(!doc) return false;
 jval *root= jroot(doc), *v= jget(root, "videoDetails");
 const i64 length= ytclock(jsonfield(v, "lengthSeconds"));
 trackopt options[32];
 char uri[64];
 snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s", (int)id.size, id.data);
 const bool ok= length && ytfinite(v);
 begin(s, loadtrack);
 if(ok)
  addsong(s, (trackref){.ident= id,
                        .uri= textfrom(uri),
                        .title= jsonfield(v, "title"),
                        .author= jsonfield(v, "author"),
                        .lenms= length,
                        .posms= posms < length ? posms : 0,
                        .arturl= ytimage(jget(v, "thumbnail")),
                        .dubs= options,
                        .dubcount= ytoptions(root, options)});
 jfree(doc);
 return ok || unsupported(s, "unsupported youtube video");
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
 if(texttake(&id, "ytsearch:")) return search(s, id);
 const bool radio= texttake(&id, "ytmradio:"), music= texttake(&id, "ytmrec:"), more= music || texttake(&id, "ytrec:");
 const route r= parse(id);
 char query[512];
 uz size;
 if(radio && !r.channel.size) {
  texttake(&id, "MPLA");
  return begins(id, "UC") ? ytartist(s, id, true) : unsupported(s, "unsupported youtube music artist");
 }
 if(more) return !r.video.size ? unsupported(s, "unsupported youtube seed") : music ? ytrelated(s, r.video) : related(s, r.video);
 if(r.search) {
  if(!urldecode(r.query, query, sizeof(query), &size, true)) return unsupported(s, "search is too long");
  if(!r.music) return search(s, (strview){query, size});
  begin(s, loadfind);
  return ytsongs(s, (strview){query, size});
 }
 if(begins(r.list, "MPRE")) return ytalbum(s, r.list);
 if(r.list.size) return ytlist(s, r.list, r.video, r.posms);
 if(r.video.size) return single(s, r.video, r.posms);
 return r.channel.size ? ytartist(s, r.channel, radio) : unsupported(s, "unsupported youtube link");
}
