// SPDX-License-Identifier: Apache-2.0
#include "youtube.h"
#include <stdio.h>
static void keep(strview *text, char out[1024]) {
 if(text->size > 1023) text->size = 1023;
 if(text->data != out) *text = textcopyz(out, *text);
}
typedef struct progress {
 strview video;
 int64_t position_ms, length_ms;
 int32_t picked;
 bool mix, partial;
 char more[2048];
} progress;
static void oncommand(jval *command, progress *p) {
 const strview token = jsonfield(jget(command, "continuationCommand"), "token");
 size_t i, n;
 jval *item;
 if(token.size < sizeof(p->more) && !*p->more) textcopyz(p->more, token);
 jarr_foreach(dig(command, "commandExecutorCommand", "commands"), i, n, item) oncommand(item, p);
}
static bool entries(src *s, jval *items, progress *p) {
 song t;
 size_t i, n;
 jval *item;
 jarr_foreach(items, i, n, item) {
  jval *next = jget(item, "continuationItemRenderer"), *section = dig(item, "itemSectionRenderer", "contents");
  if(!entries(s, section, p)) return false;
  oncommand(jget(next, "continuationEndpoint"), p);
  oncommand(dig(next, "button", "buttonRenderer", "command"), p);
  oncommand(dig(item, "continuationItemViewModel", "continuationCommand", "innertubeCommand"), p);
  jval *video = jget(item, p->mix ? "playlistPanelVideoRenderer" : "playlistVideoRenderer"), *lockup = jget(item, "lockupViewModel");
  if(!video && !lockup) continue;
  const bool ok = ytvideo(video, &t) || ytlockup(lockup, &t);
  if(p->mix && ok && hasid(s->list, t.id)) continue;
  if(!ok || s->list->count == listmax) {
   p->partial = true;
   continue;
  }
  if(p->picked < 0 && textequal(t.id, p->video)) {
   p->picked = (int32_t)s->list->count;
   if(p->position_ms < t.length_ms) t.position_ms = p->position_ms;
  }
  if(!ytadd(s, &t)) return false;
  p->length_ms += t.length_ms;
 }
 return true;
}
bool ytplaylist(src *s, strview id, strview video, int64_t position_ms) {
 progress p = {.video = video, .position_ms = position_ms, .picked = -1, .mix = textstarts(id, "RD") && !textstarts(id, "RDCL")};
 char browse[256], uri[256], nametext[1024], authortext[1024];
 snprintf(browse, sizeof(browse), "VL%.*s", (int)id.size, id.data);
 jdoc *doc = p.mix ? ytask(s, ytweb, "next", "playlistId", id, nullptr, video) : ytask(s, ytweb, "browse", "browseId", textfrom(browse), nullptr, (strview){});
 if(!doc) return false;
 jval *root = jroot(doc), *panel = dig(root, "contents", "twoColumnWatchNextResults", "playlist", "playlist"), *meta = dig(root, "metadata", "playlistMetadataRenderer");
 jval *tab = yttab(dig(root, "contents", "twoColumnBrowseResultsRenderer", "tabs")), *list = ytfind(tab, "playlistVideoListRenderer"),
      *header = dig(root, "header", "playlistHeaderRenderer");
 strview name = jsonfield(p.mix ? panel : meta, "title"), author = yttext(jget(header, "ownerText"), authortext);
 if(!name.size) name = yttext(jget(p.mix ? panel : header, "title"), nametext);
 if(!name.size) name = textfrom("youtube playlist");
 if(!author.size) author = jsonfield(meta, "ownerName");
 keep(&name, nametext);
 keep(&author, authortext);
 bool ok = begin(s, loadlist) && entries(s, p.mix ? jget(panel, "contents") : list ? jget(list, "contents") : dig(tab, "sectionListRenderer", "contents"), &p);
 for(int page = 0; ok && *p.more && page < 3 && s->list->count < listmax; ++page) {
  jfree(doc);
  doc = ytask(s, ytweb, "browse", "continuation", textfrom(p.more), nullptr, (strview){});
  *p.more = 0;
  ok = doc && entries(s, jget(ytfind(jroot(doc), "appendContinuationItemsAction"), "continuationItems"), &p);
 }
 jfree(doc);
 if(!ok) return false;
 if(!s->list->count) return unsupported(s, "no available youtube playlist tracks");
 if(p.mix) snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s&list=%.*s", (int)video.size, video.data, (int)id.size, id.data);
 else snprintf(uri, sizeof(uri), "https://www.youtube.com/playlist?list=%.*s", (int)id.size, id.data);
 s->list->selected = p.picked;
 return addlist(s, name,
                (listinfo){.kind = p.mix ? "mix" : "playlist", .haslen = true, .known_ms = (uint64_t)p.length_ms, .identifier = id, .uri = textfrom(uri), .author = author},
                p.partial || *p.more);
}
static jval *shelfof(jval *content, const char *name) {
 size_t i, n;
 jval *item;
 jarr_foreach(dig(content, "sectionListRenderer", "contents"), i, n, item)
  if(jget(item, name)) return jget(item, name);
 return nullptr;
}
bool ytalbum(src *s, strview id) {
 char nametext[1024], authortext[1024], label[1024], uri[256];
 jdoc *doc = ytask(s, ytremix, "browse", "browseId", id, nullptr, (strview){});
 if(!doc) return false;
 jval *layout = dig(jroot(doc), "contents", "twoColumnBrowseResultsRenderer"), *header = shelfof(yttab(jget(layout, "tabs")), "musicResponsiveHeaderRenderer");
 const strview name = yttext(jget(header, "title"), nametext), author = yttext(jget(header, "straplineTextOne"), authortext),
               art = ytimage(dig(header, "thumbnail", "musicThumbnailRenderer", "thumbnail"));
 strview type = yttext(jget(header, "subtitle"), label);
 size_t seen, i;
 uint64_t length = 0;
 jval *item;
 bool ok = begin(s, loadlist);
 jarr_foreach(jget(shelfof(jget(layout, "secondaryContents"), "musicShelfRenderer"), "contents"), i, seen, item) {
  song t;
  if(!ok || s->list->count == listmax || !ytrow(jget(item, "musicResponsiveListItemRenderer"), &t)) continue;
  if(!t.author.size) t.author = author.size ? author : textfrom("unknown artist");
  if(!t.artwork.size) t.artwork = art;
  ok = ytadd(s, &t);
  length += (uint64_t)t.length_ms;
 }
 snprintf(uri, sizeof(uri), "https://music.youtube.com/browse/%.*s", (int)id.size, id.data);
 const char *kind = textis(ytbullet(&type), "Album") ? "album" : nullptr;
 ok =
 ok && (s->list->count || unsupported(s, "no available youtube music album tracks")) &&
 addlist(s, name, (listinfo){.kind = kind, .haslen = true, .known_ms = length, .identifier = id, .uri = textfrom(uri), .artworkurl = art, .author = author}, s->list->count < seen);
 jfree(doc);
 return ok;
}
static bool queuesongs(src *s, jval *panel, strview skip, strview author, strview art, size_t max, bool *partial) {
 char text[1024];
 size_t i, n;
 jval *item;
 jarr_foreach(jget(panel, "contents"), i, n, item) {
  jval *node = jget(item, "playlistPanelVideoRenderer");
  song t;
  if(s->list->count == max || !ytvideo(node, &t) || jget(node, "unplayableText")) {
   *partial = true;
   continue;
  }
  if(textequal(t.id, skip) || hasid(s->list, t.id)) continue;
  const strview named = ytartists(dig(node, "longBylineText", "runs"), text);
  strview byline = t.author;
  t.author = named.size ? named : ytbullet(&byline);
  if(!t.author.size) t.author = author;
  if(!t.artwork.size) t.artwork = art;
  t.music = true;
  if(!ytadd(s, &t)) return false;
 }
 return true;
}
static bool queue(src *s, strview playlist, const char *params, strview video, strview skip, strview author, strview art, size_t max, bool *partial) {
 char more[2048];
 jdoc *doc = ytask(s, ytremix, "next", "playlistId", playlist, params, video);
 jval *panel = ytfind(jroot(doc), "playlistPanelRenderer");
 bool ok = doc;
 for(int page = 0; ok; ++page) {
  ok = queuesongs(s, panel, skip, author, art, max, partial);
  const strview token = jsonfield(jget(jfirst(jget(panel, "continuations")), "nextRadioContinuationData"), "continuation");
  if(!ok || !token.size || token.size >= sizeof(more) || page == 3 || s->list->count >= (skip.size ? 1 : max)) {
   *partial |= token.size;
   break;
  }
  textcopyz(more, token);
  jfree(doc);
  doc = ytask(s, ytremix, "next", "continuation", textfrom(more), nullptr, (strview){});
  ok = doc;
  panel = dig(jroot(doc), "continuationContents", "playlistPanelContinuation");
 }
 jfree(doc);
 return ok && (s->list->count || unsupported(s, "no available youtube music queue tracks"));
}
bool ytrelated(src *s, strview video) {
 char list[32];
 bool partial;
 snprintf(list, sizeof(list), "RDAMVM%.11s", video.data);
 return begin(s, loadsearch) && queue(s, textfrom(list), "wAEB", video, video, (strview){}, (strview){}, searchmax, &partial);
}
bool ytartist(src *s, strview channel, bool radio) {
 char nametext[1024], arttext[1024], idtext[1024], listtext[1024], paramstext[1024], vidtext[1024], uri[96], title[1100];
 jdoc *doc = ytask(s, ytremix, "browse", "browseId", channel, nullptr, (strview){});
 if(!doc) return false;
 jval *headers = jget(jroot(doc), "header"), *header = jget(headers, "musicImmersiveHeaderRenderer");
 if(!header) header = jget(headers, "musicResponsiveHeaderRenderer");
 jval *go = dig(header, radio ? "startRadioButton" : "playButton", "buttonRenderer", "navigationEndpoint"), *watch = jget(go, "watchEndpoint");
 if(!watch) watch = jget(go, "watchPlaylistEndpoint");
 strview name = yttext(jget(header, "title"), nametext), art = ytimage(dig(header, "thumbnail", "musicThumbnailRenderer", "thumbnail")),
         id = jsonfield(dig(header, "subscriptionButton", "subscribeButtonRenderer"), "channelId");
 strview list = jsonfield(watch, "playlistId"), params = jsonfield(watch, "params"), video = jsonfield(watch, "videoId");
 keep(&name, nametext);
 keep(&art, arttext);
 keep(&id, idtext);
 keep(&list, listtext);
 keep(&params, paramstext);
 keep(&video, vidtext);
 jfree(doc);
 if(!name.size || !list.size) return unsupported(s, "unsupported youtube music artist");
 bool partial = false;
 if(!begin(s, loadlist) || !queue(s, list, params.data, video, (strview){}, name, art, listmax, &partial)) return false;
 snprintf(uri, sizeof(uri), "https://music.youtube.com/channel/%.*s", (int)id.size, id.data);
 snprintf(title, sizeof(title), "%.*s%s", (int)name.size, name.data, radio ? " - radio" : " - top tracks");
 return addlist(s, textfrom(title),
                (listinfo){.kind = radio ? "radio" : "artist",
                           .identifier = radio ? list : channel,
                           .author = name,
                           .artworkurl = art,
                           .authorurl = textfrom(uri),
                           .uri = radio ? (strview){} : textfrom(uri)},
                partial);
}
